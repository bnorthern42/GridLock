cmake_minimum_required(VERSION 3.25)

project(GridLock
  VERSION 0.18.1
  LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# Build options (mirroring meson_options.txt)
# ---------------------------------------------------------------------------
include(CTest)
option(GRIDLOCK_BUILD_TESTS "Build and register GridLock CTest suites" ${BUILD_TESTING})
option(GRIDLOCK_SHARED_INTERNAL_LIBS
  "Build internal GridLock libraries as shared objects (avoids duplicating DWARF/code across test binaries)"
  ${GRIDLOCK_BUILD_TESTS}
)
if(GRIDLOCK_SHARED_INTERNAL_LIBS)
  set(GRIDLOCK_INTERNAL_LIB_TYPE SHARED)
else()
  set(GRIDLOCK_INTERNAL_LIB_TYPE STATIC)
endif()
set(GRIDLOCK_ENABLE_QTERMWIDGET "AUTO" CACHE STRING "Use external qtermwidget6 (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_SVG "AUTO" CACHE STRING "Enable optional Qt6::Svg export support (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_SQL "AUTO" CACHE STRING "Enable optional Qt6::Sql docset support (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_CAPSTONE "AUTO" CACHE STRING "Enable optional Capstone disassembler (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_ELFUTILS "AUTO" CACHE STRING "Enable optional elfutils libdw DWARF reader (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_TREESITTER "AUTO" CACHE STRING "Enable optional Tree-sitter syntax engine (AUTO/ON/OFF)")
set(GRIDLOCK_ENABLE_LUA "AUTO" CACHE STRING "Enable optional LuaJIT / Lua 5.4 plugin host (AUTO/ON/OFF)")
option(GRIDLOCK_PLUGIN_PLAYGROUND "Include live Plugin Playground sidebar tab" OFF)

# ---------------------------------------------------------------------------
# Compiler warning flags (matching meson.build)
# ---------------------------------------------------------------------------
include(CheckCXXCompilerFlag)
set(GRIDLOCK_CXX_WARNINGS -Wall -Wextra -Wpedantic -Wunused-variable -Wunused-parameter)
check_cxx_compiler_flag(-Wno-sfinae-incomplete HAVE_WNO_SFINAE_INCOMPLETE)
if(HAVE_WNO_SFINAE_INCOMPLETE)
  list(APPEND GRIDLOCK_CXX_WARNINGS -Wno-sfinae-incomplete)
endif()
check_cxx_compiler_flag(-Wno-c++26-extensions HAVE_WNO_CXX26_EXTENSIONS)
if(HAVE_WNO_CXX26_EXTENSIONS)
  list(APPEND GRIDLOCK_CXX_WARNINGS -Wno-c++26-extensions)
endif()

# Compress DWARF debug sections when supported by the toolchain to keep Debug/RelWithDebInfo builds compact
set(GRIDLOCK_DEBUG_COMPRESS_FLAGS "")
check_cxx_compiler_flag(-gz=zstd HAVE_GZ_ZSTD)
if(HAVE_GZ_ZSTD)
  set(GRIDLOCK_DEBUG_COMPRESS_FLAGS -gz=zstd)
else()
  check_cxx_compiler_flag(-gz HAVE_GZ_ZLIB)
  if(HAVE_GZ_ZLIB)
    set(GRIDLOCK_DEBUG_COMPRESS_FLAGS -gz)
  endif()
endif()

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
find_package(PkgConfig REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets Gui Network Concurrent)

set(GRIDLOCK_QT6_APP_LIBS
  Qt6::Core
  Qt6::Widgets
  Qt6::Gui
  Qt6::Network
  Qt6::Concurrent
)

# Optional Qt6::Svg
set(HAVE_QT6_SVG OFF)
if(NOT GRIDLOCK_ENABLE_SVG STREQUAL "OFF")
  if(GRIDLOCK_ENABLE_SVG STREQUAL "ON")
    find_package(Qt6 REQUIRED COMPONENTS Svg)
  else()
    find_package(Qt6 QUIET COMPONENTS Svg)
  endif()
  if(TARGET Qt6::Svg)
    set(HAVE_QT6_SVG ON)
    list(APPEND GRIDLOCK_QT6_APP_LIBS Qt6::Svg)
  endif()
endif()

# Optional Qt6::Sql
set(HAVE_QT6_SQL OFF)
if(NOT GRIDLOCK_ENABLE_SQL STREQUAL "OFF")
  if(GRIDLOCK_ENABLE_SQL STREQUAL "ON")
    find_package(Qt6 REQUIRED COMPONENTS Sql)
  else()
    find_package(Qt6 QUIET COMPONENTS Sql)
  endif()
  if(TARGET Qt6::Sql)
    set(HAVE_QT6_SQL ON)
    list(APPEND GRIDLOCK_QT6_APP_LIBS Qt6::Sql)
  endif()
endif()

# Optional Qt6::Test
set(HAVE_QT6_TEST OFF)
if(GRIDLOCK_BUILD_TESTS)
  find_package(Qt6 QUIET COMPONENTS Test)
  if(TARGET Qt6::Test)
    set(HAVE_QT6_TEST ON)
  endif()
endif()

# tomlplusplus (system pkg-config or bundled external/tomlplusplus-3.4.0)
pkg_check_modules(TOMLPLUSPLUS QUIET IMPORTED_TARGET tomlplusplus)
if(TARGET PkgConfig::TOMLPLUSPLUS)
  set(GRIDLOCK_TOML_DEP PkgConfig::TOMLPLUSPLUS)
elseif(EXISTS "${CMAKE_SOURCE_DIR}/external/tomlplusplus-3.4.0/include/toml++/toml.hpp")
  add_library(gridlock_tomlplusplus INTERFACE)
  target_include_directories(gridlock_tomlplusplus SYSTEM INTERFACE
    "${CMAKE_SOURCE_DIR}/external/tomlplusplus-3.4.0/include"
  )
  set(GRIDLOCK_TOML_DEP gridlock_tomlplusplus)
else()
  message(FATAL_ERROR "tomlplusplus not found via pkg-config or external/tomlplusplus-3.4.0")
endif()

# Optional qtermwidget6
set(HAVE_QTERMWIDGET6 OFF)
set(GRIDLOCK_QTERMWIDGET_DEP "")
if(NOT GRIDLOCK_ENABLE_QTERMWIDGET STREQUAL "OFF")
  pkg_check_modules(QTERMWIDGET6 QUIET IMPORTED_TARGET qtermwidget6)
  if(NOT TARGET PkgConfig::QTERMWIDGET6)
    pkg_check_modules(QTERMWIDGET6 QUIET IMPORTED_TARGET qtermwidget-qt6)
  endif()
  if(TARGET PkgConfig::QTERMWIDGET6)
    set(HAVE_QTERMWIDGET6 ON)
    set(GRIDLOCK_QTERMWIDGET_DEP PkgConfig::QTERMWIDGET6)
  elseif(GRIDLOCK_ENABLE_QTERMWIDGET STREQUAL "ON")
    message(FATAL_ERROR "qtermwidget6 requested (GRIDLOCK_ENABLE_QTERMWIDGET=ON) but not found")
  endif()
endif()

# Optional Capstone (system pkg-config or bundled external/capstone-5.0.6)
set(HAVE_CAPSTONE OFF)
set(GRIDLOCK_CAPSTONE_DEP "")
if(NOT GRIDLOCK_ENABLE_CAPSTONE STREQUAL "OFF")
  pkg_check_modules(CAPSTONE QUIET IMPORTED_TARGET capstone)
  if(TARGET PkgConfig::CAPSTONE)
    set(HAVE_CAPSTONE ON)
    set(GRIDLOCK_CAPSTONE_DEP PkgConfig::CAPSTONE)
  elseif(EXISTS "${CMAKE_SOURCE_DIR}/external/capstone-5.0.6/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
    set(CAPSTONE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_BUILD_CSTOOL OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_BUILD_CSTEST OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_INSTALL OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_ARCHITECTURE_DEFAULT OFF CACHE BOOL "" FORCE)
    set(CAPSTONE_X86_SUPPORT ON CACHE BOOL "" FORCE)
    set(CAPSTONE_ARM64_SUPPORT ON CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_SOURCE_DIR}/external/capstone-5.0.6" "${CMAKE_BINARY_DIR}/external/capstone" EXCLUDE_FROM_ALL)
    if(TARGET capstone)
      set(HAVE_CAPSTONE ON)
      set(GRIDLOCK_CAPSTONE_DEP capstone)
    elseif(TARGET capstone_static)
      set(HAVE_CAPSTONE ON)
      set(GRIDLOCK_CAPSTONE_DEP capstone_static)
    endif()
  elseif(GRIDLOCK_ENABLE_CAPSTONE STREQUAL "ON")
    message(FATAL_ERROR "Capstone requested (GRIDLOCK_ENABLE_CAPSTONE=ON) but not found")
  endif()
endif()

# Optional elfutils libdw
set(HAVE_LIBDW OFF)
set(GRIDLOCK_LIBDW_DEP "")
if(NOT GRIDLOCK_ENABLE_ELFUTILS STREQUAL "OFF")
  pkg_check_modules(LIBDW QUIET IMPORTED_TARGET libdw)
  if(TARGET PkgConfig::LIBDW)
    set(HAVE_LIBDW ON)
    set(GRIDLOCK_LIBDW_DEP PkgConfig::LIBDW)
  elseif(GRIDLOCK_ENABLE_ELFUTILS STREQUAL "ON")
    message(FATAL_ERROR "elfutils libdw requested (GRIDLOCK_ENABLE_ELFUTILS=ON) but not found")
  endif()
endif()

# Optional Tree-sitter
set(HAVE_TREESITTER OFF)
set(GRIDLOCK_TREESITTER_DEP "")
if(NOT GRIDLOCK_ENABLE_TREESITTER STREQUAL "OFF")
  pkg_check_modules(TREESITTER QUIET IMPORTED_TARGET tree-sitter)
  if(TARGET PkgConfig::TREESITTER)
    set(HAVE_TREESITTER ON)
    set(GRIDLOCK_TREESITTER_DEP PkgConfig::TREESITTER)
  elseif(GRIDLOCK_ENABLE_TREESITTER STREQUAL "ON")
    message(FATAL_ERROR "tree-sitter requested (GRIDLOCK_ENABLE_TREESITTER=ON) but not found")
  endif()
endif()

# Optional LuaJIT / Lua 5.4
set(HAVE_LUA OFF)
set(GRIDLOCK_LUA_DEP "")
set(GRIDLOCK_LUA_PROVIDER "disabled")
if(NOT GRIDLOCK_ENABLE_LUA STREQUAL "OFF")
  pkg_check_modules(LUA_HOST QUIET IMPORTED_TARGET luajit)
  if(TARGET PkgConfig::LUA_HOST)
    set(HAVE_LUA ON)
    set(GRIDLOCK_LUA_DEP PkgConfig::LUA_HOST)
    set(GRIDLOCK_LUA_PROVIDER "LuaJIT")
  else()
    foreach(_lua_cand lua-5.4 lua5.4 lua)
      if(NOT HAVE_LUA)
        pkg_check_modules(LUA_HOST QUIET IMPORTED_TARGET ${_lua_cand})
        if(TARGET PkgConfig::LUA_HOST)
          set(HAVE_LUA ON)
          set(GRIDLOCK_LUA_DEP PkgConfig::LUA_HOST)
          set(GRIDLOCK_LUA_PROVIDER "${_lua_cand}")
        endif()
      endif()
    endforeach()
  endif()
  if(NOT HAVE_LUA AND GRIDLOCK_ENABLE_LUA STREQUAL "ON")
    message(FATAL_ERROR "Lua scripting bridge requested (GRIDLOCK_ENABLE_LUA=ON) but neither luajit nor lua-5.4/lua was found")
  endif()
endif()

# Qt-Advanced-Stylesheets (installed CMake config or bundled submodule build)
# Quietly locate Qml/Svg so an installed QtAdvancedStylesheetsConfig.cmake can satisfy its
# transitive link interface even when GRIDLOCK_ENABLE_SVG=OFF (HAVE_QT6_SVG stays OFF).
find_package(Qt6 QUIET COMPONENTS Qml Svg)
set(GRIDLOCK_ACSS_LIB_DIR "${CMAKE_SOURCE_DIR}/external/Qt-Advanced-Stylesheets/build/lib")
find_package(QtAdvancedStylesheets QUIET)
if(TARGET QtAdvancedStylesheets::qtadvancedcss)
  set(GRIDLOCK_ACSS_DEP QtAdvancedStylesheets::qtadvancedcss)
else()
  find_library(GRIDLOCK_ACSS_LIBRARY
    NAMES qtadvancedcss
    HINTS "${GRIDLOCK_ACSS_LIB_DIR}"
    REQUIRED
  )
  add_library(gridlock_acss INTERFACE)
  target_link_libraries(gridlock_acss INTERFACE "${GRIDLOCK_ACSS_LIBRARY}")
  target_include_directories(gridlock_acss SYSTEM INTERFACE
    "${CMAKE_SOURCE_DIR}/external/Qt-Advanced-Stylesheets/src"
  )
  set(GRIDLOCK_ACSS_DEP gridlock_acss)
endif()

# Ensure locally built executables and tests locate internal shared libraries and libqtadvancedcss.so
set(CMAKE_BUILD_RPATH "$ORIGIN;$ORIGIN/../lib;${GRIDLOCK_ACSS_LIB_DIR}")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")

# Common host interface target carrying project-wide defines, warnings, and includes
add_library(gridlock_host_opts INTERFACE)
target_include_directories(gridlock_host_opts INTERFACE
  "${CMAKE_SOURCE_DIR}/src"
  "${CMAKE_SOURCE_DIR}/include"
  "${CMAKE_BINARY_DIR}"
)
target_compile_options(gridlock_host_opts INTERFACE
  $<$<COMPILE_LANGUAGE:CXX>:${GRIDLOCK_CXX_WARNINGS}>
  $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:${GRIDLOCK_DEBUG_COMPRESS_FLAGS}>
)
target_link_options(gridlock_host_opts INTERFACE
  $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:${GRIDLOCK_DEBUG_COMPRESS_FLAGS}>
)
target_compile_definitions(gridlock_host_opts INTERFACE
  GRIDLOCK_BUILDING_HOST
  $<$<BOOL:${HAVE_QT6_SVG}>:GRIDLOCK_HAS_QT_SVG=1>
  $<$<BOOL:${HAVE_QT6_SQL}>:GRIDLOCK_HAS_QT_SQL=1>
  HAVE_QTERMWIDGET6=$<IF:$<BOOL:${HAVE_QTERMWIDGET6}>,1,0>
  GRIDLOCK_HAS_CAPSTONE=$<IF:$<BOOL:${HAVE_CAPSTONE}>,1,0>
  GRIDLOCK_HAS_LIBDW=$<IF:$<BOOL:${HAVE_LIBDW}>,1,0>
  GRIDLOCK_HAS_TREESITTER=$<IF:$<BOOL:${HAVE_TREESITTER}>,1,0>
  GRIDLOCK_HAS_LUA=$<IF:$<BOOL:${HAVE_LUA}>,1,0>
)

# VersionConfig.hpp generation
set(GRIDLOCK_VERSION "${PROJECT_VERSION}")
configure_file(
  "${CMAKE_SOURCE_DIR}/src/core/VersionConfig.hpp.in"
  "${CMAKE_BINARY_DIR}/VersionConfig.hpp"
  @ONLY
)

# ---------------------------------------------------------------------------
# Optional Lua plugin host (`libgridlock_lua.so`) & reference C99 plugin
# ---------------------------------------------------------------------------
if(HAVE_LUA)
  add_library(gridlock_lua MODULE
    plugins/gridlock_lua/LuaPluginMain.cpp
    plugins/gridlock_lua/LuaSandbox.cpp
    plugins/gridlock_lua/LuaVmRuntime.cpp
    plugins/gridlock_lua/LuaBindingsCore.cpp
    plugins/gridlock_lua/LuaBindingsBuffers.cpp
    plugins/gridlock_lua/LuaBindingsMarks.cpp
    plugins/gridlock_lua/LuaBindingsEditor.cpp
    plugins/gridlock_lua/LuaBindingsDbgUi.cpp
    plugins/gridlock_lua/LuaBindingsUi.cpp
    plugins/gridlock_lua/LuaBindingsDbgHelpers.cpp
    plugins/gridlock_lua/LuaBindingsCanvas.cpp
    plugins/gridlock_lua/LuaBindingsMcp.cpp
    plugins/gridlock_lua/LuaBindingsGitPatchEmail.cpp
    plugins/gridlock_lua/LuaBindingsColors.cpp
    plugins/gridlock_lua/LuaBindingsLayout.cpp
    src/core/git/GitCommandSafety.cpp
    src/core/git/GitCommandSafety.hpp
    src/core/git/GitPatchEmailService.cpp
    src/core/git/GitPatchEmailService.hpp
  )
  set_target_properties(gridlock_lua PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "gridlock_lua"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/gridlock_lua"
  )
  target_include_directories(gridlock_lua PRIVATE "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/src")
  target_compile_options(gridlock_lua PRIVATE -Wall -Wextra -Wpedantic)
  target_link_libraries(gridlock_lua PRIVATE ${GRIDLOCK_LUA_DEP} Qt6::Core Qt6::Widgets)
endif()

if(GRIDLOCK_PLUGIN_PLAYGROUND)
  target_compile_definitions(gridlock_host_opts INTERFACE
    GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND=1
    GRIDLOCK_PLAYGROUND_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
  )
  if(HAVE_LUA)
    target_compile_definitions(gridlock_host_opts INTERFACE
      GRIDLOCK_PLAYGROUND_LUA_SO="$<TARGET_FILE:gridlock_lua>"
    )
  endif()
endif()

add_library(sparse_matrix_viz MODULE
  plugins/examples/sparse_matrix_viz/sparse_matrix_viz.c
)
set_target_properties(sparse_matrix_viz PROPERTIES
  PREFIX "lib"
  OUTPUT_NAME "sparse_matrix_viz"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/examples"
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
)
target_include_directories(sparse_matrix_viz PRIVATE "${CMAKE_SOURCE_DIR}/include")
target_compile_options(sparse_matrix_viz PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_library(lang_pack_template MODULE
  plugins/examples/lang_pack_template/lang_pack_template.c
)
set_target_properties(lang_pack_template PROPERTIES
  PREFIX "lib"
  OUTPUT_NAME "lang_pack_template"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/examples"
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
)
target_include_directories(lang_pack_template PRIVATE "${CMAKE_SOURCE_DIR}/include")
target_compile_options(lang_pack_template PRIVATE -Wall -Wextra -Wpedantic -Werror)

# ---------------------------------------------------------------------------
# Optional lightweight PMPI shared-memory sidecar (`libgridlock_pmpi.so`)
# ---------------------------------------------------------------------------
set(HAVE_PMPI_SIDECAR OFF)
find_package(MPI COMPONENTS C QUIET)
if(MPI_C_FOUND)
  set(HAVE_PMPI_SIDECAR ON)
  set(GRIDLOCK_MPI_C_DEP MPI::MPI_C)
else()
  pkg_check_modules(OMPI_C QUIET IMPORTED_TARGET ompi-c)
  if(TARGET PkgConfig::OMPI_C)
    set(HAVE_PMPI_SIDECAR ON)
    set(GRIDLOCK_MPI_C_DEP PkgConfig::OMPI_C)
  else()
    pkg_check_modules(MPICH_C QUIET IMPORTED_TARGET mpich)
    if(TARGET PkgConfig::MPICH_C)
      set(HAVE_PMPI_SIDECAR ON)
      set(GRIDLOCK_MPI_C_DEP PkgConfig::MPICH_C)
    endif()
  endif()
endif()

if(HAVE_PMPI_SIDECAR)
  add_library(gridlock_pmpi SHARED
    src/core/hpc/pmpi/gridlock_pmpi.c
    src/core/hpc/pmpi/gridlock_pmpi_types.c
    src/core/hpc/pmpi/gridlock_pmpi_rma.c
    src/core/hpc/pmpi/gridlock_pmpi_replay.c
  )
  set_target_properties(gridlock_pmpi PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "gridlock_pmpi"
  )
  target_include_directories(gridlock_pmpi PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/include"
  )
  target_compile_options(gridlock_pmpi PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_libraries(gridlock_pmpi PRIVATE ${GRIDLOCK_MPI_C_DEP} ${CMAKE_DL_LIBS} rt)
endif()

# Lightweight LD_PRELOAD pthread lifecycle & lock contention sidecar (`libgridlock_pthread.so`)
set(HAVE_PTHREAD_SIDECAR OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(Threads REQUIRED)
  set(HAVE_PTHREAD_SIDECAR ON)
  add_library(gridlock_pthread SHARED src/core/hpc/threads/gridlock_pthread.c)
  set_target_properties(gridlock_pthread PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "gridlock_pthread"
  )
  target_include_directories(gridlock_pthread PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/include"
  )
  target_compile_options(gridlock_pthread PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_link_libraries(gridlock_pthread PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()

# Vendored Kitpp logging & systems utilities
add_library(kitpp ${GRIDLOCK_INTERNAL_LIB_TYPE}
  third_party/kitpp/src/kitpp.cpp
)
target_include_directories(kitpp SYSTEM PUBLIC
  "${CMAKE_SOURCE_DIR}/third_party/kitpp/include"
)
target_compile_options(kitpp PRIVATE -w)

# Vendored QtAwesome icon provider
add_library(qtawesome ${GRIDLOCK_INTERNAL_LIB_TYPE}
  third_party/QtAwesome/QtAwesome.cpp
  third_party/QtAwesome/QtAwesomeAnim.cpp
  third_party/QtAwesome/QtAwesome.h
  third_party/QtAwesome/QtAwesomeAnim.h
  third_party/QtAwesome/QtAwesomeFree.qrc
)
target_include_directories(qtawesome SYSTEM PUBLIC
  "${CMAKE_SOURCE_DIR}/third_party/QtAwesome"
)
target_compile_options(qtawesome PRIVATE -w)
target_link_libraries(qtawesome PUBLIC ${GRIDLOCK_QT6_APP_LIBS})

# ---------------------------------------------------------------------------
# Layered internal libraries (SHARED when tests enabled, STATIC otherwise)
# ---------------------------------------------------------------------------

# 0. Headless Qt-free C++23 Editor Core
add_library(gridlock_editor_core ${GRIDLOCK_INTERNAL_LIB_TYPE}
  src/core/editor/PieceTable.cpp
  src/core/editor/SelectionSet.cpp
  src/core/editor/AnchorStore.cpp
  src/core/editor/EditHistory.cpp
  src/core/editor/FoldRangeEngine.cpp
  src/core/editor/FoldTree.cpp
  src/core/editor/BufferEngine.cpp
  src/core/editor/AstOutline.cpp
  src/core/editor/StickyScopeResolver.cpp
  src/core/editor/VimMotionEngine.cpp
  src/core/editor/VimTextObjectResolver.cpp
  src/core/editor/SnippetEngine.cpp
  src/core/editor/CursorJumpHistory.cpp
)
target_link_libraries(gridlock_editor_core PUBLIC gridlock_host_opts)

# 1. Core library
add_library(gridlock_core ${GRIDLOCK_INTERNAL_LIB_TYPE}
  src/core/Version.cpp
  src/core/editor/SnippetRegistry.cpp
  src/core/editor/SnippetRegistryToml.cpp
  src/core/editor/SnippetPackImporter.cpp
  src/core/editor/SnippetPackTreeFetcher.cpp
  src/core/input/KeyChordTrie.cpp
  src/core/keybindings/KeyStroke.cpp
  src/core/keybindings/KeyBindingTrie.cpp
  src/core/keybindings/KeyBindingSerializer.cpp
  src/core/keybindings/KeyBindingManager.cpp
  src/core/git/GitCommandSafety.cpp
  src/core/process/TrustedProcessRunner.cpp
  src/core/git/GitGutterWorker.cpp
  src/core/git/GitNotesService.cpp
  src/core/git/GitPowerOpsService.cpp
  src/core/git/GitSetupConfigService.cpp
  src/core/git/GitWorkflowService.cpp
  src/core/git/GitWorkflowRemotesTags.cpp
  src/core/git/GitPatchEmailService.cpp
  src/core/git/GitAdminService.cpp
  src/core/git/GitPlumbingService.cpp
  src/core/git/GitCommitGraph.cpp
  src/core/git/GitConflictResolver.cpp
  src/core/git/GitRepoLocator.cpp
  src/core/git/GitPowerOpsHistoryExtras.cpp
  src/core/FileColorHighlightService.cpp
  src/core/refactor/RefactorValidator.cpp
  src/core/refactor/RefactorRegistry.cpp
  src/core/refactor/RefactorService.cpp
  src/core/refactor/LspRefactorAdapter.cpp
  src/core/refactor/ExtractRefactorEngine.cpp
  src/core/refactor/ExtractRefactorSyntax.cpp
  src/core/refactor/ConstructorGenerator.cpp
  src/core/refactor/SpecialMembersGenerator.cpp
  src/core/refactor/ComparisonOperatorGenerator.cpp
  src/core/refactor/HeaderSourceMover.cpp
  src/core/refactor/HeaderSourceSyntax.cpp
  src/core/refactor/WorkspaceEditTransaction.cpp
  src/core/refactor/ast/SyntaxSpan.cpp
  src/core/refactor/ast/AstTextUtils.cpp
  src/core/refactor/ast/AstArena.cpp
  src/core/refactor/ast/ScopeGraph.cpp
  src/core/refactor/ast/InlineSafetyAnalyzer.cpp
  src/core/refactor/ast/PatchSet.cpp
  src/core/refactor/ast/CodeFormatHelpers.cpp
  src/core/refactor/rust/RustParser.cpp
  src/core/refactor/rust/RustParserBodies.cpp
  src/core/refactor/rust/RustRenameAndVarRefactors.cpp
  src/core/refactor/rust/RustExtractAndInlineRefactors.cpp
  src/core/refactor/rust/RustSignatureAndMove.cpp
  src/core/refactor/rust/RustImportsAndVisibility.cpp
  src/core/refactor/rust/RustControlFlowAndIdioms.cpp
  src/core/refactor/rust/RustRefactorProvider.cpp
  src/core/refactor/zig/ZigParser.cpp
  src/core/refactor/zig/ZigParserBodies.cpp
  src/core/refactor/zig/ZigRenameAndVarRefactors.cpp
  src/core/refactor/zig/ZigExtractAndInlineRefactors.cpp
  src/core/refactor/zig/ZigSignatureAndMove.cpp
  src/core/refactor/zig/ZigImportsAndControlFlow.cpp
  src/core/refactor/zig/ZigIdiomsAndGenerators.cpp
  src/core/refactor/zig/ZigRefactorProvider.cpp
  src/core/refactor/makefile/MakefileParser.cpp
  src/core/org/OrgDocumentParser.cpp
  src/core/org/OrgActions.cpp
  src/core/refactor/makefile/MakefileCoreRefactors.cpp
  src/core/refactor/makefile/MakefileStructuralRefactors.cpp
  src/core/refactor/makefile/MakefileRefactorProvider.cpp
  src/core/refactor/odin/OdinParser.cpp
  src/core/refactor/odin/OdinParserBodies.cpp
  src/core/refactor/odin/OdinRenameAndVarRefactors.cpp
  src/core/refactor/odin/OdinExtractAndInlineRefactors.cpp
  src/core/refactor/odin/OdinSignatureAndMove.cpp
  src/core/refactor/odin/OdinImportsAndControlFlow.cpp
  src/core/refactor/odin/OdinIdiomsAndGenerators.cpp
  src/core/refactor/odin/OdinRefactorProvider.cpp
  src/core/refactor/asm/AsmLexer.cpp
  src/core/refactor/asm/AsmParser.cpp
  src/core/refactor/asm/AsmParserOperands.cpp
  src/core/refactor/asm/AsmDialectProfile.cpp
  src/core/refactor/asm/AsmProfilesX86.cpp
  src/core/refactor/asm/AsmProfilesArm.cpp
  src/core/refactor/asm/AsmIsaTables.cpp
  src/core/refactor/asm/AsmCfgLiveness.cpp
  src/core/refactor/asm/AsmRefactorRenameData.cpp
  src/core/refactor/asm/AsmRefactorDataAndMove.cpp
  src/core/refactor/asm/AsmRefactorControlAbi.cpp
  src/core/refactor/asm/AsmRefactorAbiAndMacros.cpp
  src/core/refactor/asm/AsmRefactorSyntaxAndFormat.cpp
  src/core/refactor/languages/LineCommentAction.cpp
  src/core/refactor/languages/BlockCommentAction.cpp
  src/core/refactor/languages/ScopedRefactorAction.cpp
  src/core/refactor/languages/CppGeneratorActions.cpp
  src/core/refactor/languages/CRefactorProvider.cpp
  src/core/refactor/languages/CppRefactorProvider.cpp
  src/core/refactor/languages/FortranRefactorProvider.cpp
  src/core/refactor/languages/ShellRefactorProvider.cpp
  src/core/refactor/languages/AsmRefactorActions.cpp
  src/core/refactor/languages/AsmRefactorProvider.cpp
  src/core/refactor/languages/BuiltinRefactorProviders.cpp
  src/core/managers/ConfigAutoReloader.cpp
  src/core/managers/ConfigManager.cpp
  src/core/managers/ConfigManagerPreferences.cpp
  src/core/managers/ConfigManagerToml.cpp
  src/core/managers/ConfigManagerTomlAccessors.cpp
  src/core/managers/ConfigManagerState.cpp
  src/core/managers/ConfigManagerTreeSitter.cpp
  src/core/managers/ConfigManagerTomlTools.cpp
  src/core/managers/ConfigManagerLayoutProfiles.cpp
  src/core/managers/ConfigManagerWorkspace.cpp
  src/core/execution/ContainerExecutionTarget.cpp
  src/core/execution/ExecutionTargetRegistry.cpp
  src/core/execution/ExecutionTargetSecurity.cpp
  src/core/execution/LocalExecutionTarget.cpp
  src/core/execution/LxdLxcExecutionTarget.cpp
  src/core/execution/RemoteExecutionTarget.cpp
  src/core/managers/LaunchConfigManager.cpp
  src/core/managers/LaunchConfigParallel.cpp
  src/core/managers/LaunchConfigTemplates.cpp
  src/core/managers/SessionManager.cpp
  src/core/managers/ShortcutManager.cpp
  src/core/managers/DocsetManager.cpp
  src/core/managers/DocsetManagerIndex.cpp
  src/core/docs/TldrProvider.cpp
  src/core/text/AnsiColorParser.cpp
  src/core/utils/CliParser.cpp
  src/core/utils/SafeFileLoader.cpp
  src/core/utils/BufferRecoveryJournal.cpp
  src/core/utils/WorkspaceSecurityGuard.cpp
  src/core/binary/CapstoneDecoder.cpp
  src/core/binary/ElfBinaryInspector.cpp
  src/core/binary/ElfBinaryParser.cpp
  src/core/hpc/dwarf/LibdwDwarfReader.cpp
  src/core/utils/SearchEverywhereEngine.cpp
  src/core/utils/SourceCodeFoldEngine.cpp
  src/core/utils/SourceFileDialogFilters.cpp
  src/core/utils/SourcePathMapper.cpp
  src/core/utils/WorkspaceGitBranchProbe.cpp
  src/core/utils/WorkspaceReplaceEngine.cpp
  src/core/lsp/ClangdConfigGenerator.cpp
  src/core/lsp/ClangdLspClient.cpp
  src/core/lsp/ClangdLspClientLifecycle.cpp
  src/core/lsp/ClangdLspRequests.cpp
  src/core/lsp/ClangdLspCodeActions.cpp
  src/core/lsp/ClangdLspSemanticTokens.cpp
  src/core/lsp/FortlsLspClient.cpp
  src/core/lsp/FortlsLspRequests.cpp
  src/core/lsp/FortlsLspCodeActions.cpp
  src/core/lsp/LspClientRegistry.cpp
  src/core/lsp/PolyglotLspClient.cpp
  src/core/lsp/PolyglotLspRequests.cpp
  src/core/lsp/ClangdLspNavigation.cpp
  src/core/lsp/ClangdLspWorkspaceSync.cpp
  src/core/lsp/GpuSdkDetector.cpp
  src/core/lsp/LspInlayHintTypes.cpp
  src/core/lsp/LspHierarchyTypes.cpp
  src/core/lsp/LspSemanticTokenTypes.cpp
  src/core/lsp/LspSignatureHelpTypes.cpp
  src/core/lsp/WorkspaceEditApplier.cpp
  src/core/lsp/WorkspaceEditResourceOps.cpp
  src/core/lsp/WorkspaceEditParser.cpp
  src/core/project/BuildProfileManager.cpp
  src/core/project/providers/ProjectFileSnapshot.cpp
  src/core/project/providers/MesonCMakeBuildProviders.cpp
  src/core/project/providers/BazelBuildProvider.cpp
  src/core/project/providers/MakeAutotoolsBuildProviders.cpp
  src/core/project/providers/SingleFileMpiBuildProvider.cpp
  src/core/project/providers/EcosystemBuildProviders.cpp
  src/core/project/providers/GenericScriptBuildProvider.cpp
  src/core/project/providers/CargoBuildProvider.cpp
  src/core/project/providers/OdinBuildProvider.cpp
  src/core/project/providers/ZigBuildProvider.cpp
  src/core/project/providers/BuildSystemRegistry.cpp
  src/core/project/ProjectBuildFileResolver.cpp
  src/core/project/MakeAutotoolsDetector.cpp
  src/core/project/MakeAutotoolsRunner.cpp
  src/core/project/ToolchainProjectDetector.cpp
  src/core/project/ToolchainWorkspaceSettings.cpp
  src/core/project/ZigZonParser.cpp
  src/core/project/ToolchainOutputParsers.cpp
  src/core/project/ToolchainRunnerCommon.cpp
  src/core/project/CargoBuildRunner.cpp
  src/core/project/OdinBuildRunner.cpp
  src/core/project/ZigBuildRunner.cpp
  src/core/project/CompilerDiagnosticParser.cpp
  src/core/project/CustomProjectTemplateLoader.cpp
  src/core/project/ProjectScaffolder.cpp
  src/core/project/ProjectScaffolderCatalog.cpp
  src/core/project/ProjectScaffolderRunEnvTemplates.cpp
  src/core/project/ProjectScaffolderTemplates.cpp
  src/core/project/ProjectScaffolderToolchainTemplates.cpp
  src/core/hpc/system/CaliperEnv.cpp
  src/core/hpc/analysis/CaliperQueryParser.cpp
  src/core/hpc/analysis/CaliperQueryRunner.cpp
  src/core/config/InitLuaLoader.cpp
  src/core/config/InitLuaSettings.cpp
  src/core/plugins/PluginIdeBridgeStores.cpp
  src/core/plugins/PluginLanguagePackStores.cpp
  # Headers with Q_OBJECT for AUTOMOC
  src/core/editor/SnippetRegistry.hpp
  src/core/editor/SnippetPackImporter.hpp
  src/core/managers/ShortcutManager.hpp
  src/core/keybindings/KeyBindingManager.hpp
  src/core/managers/ConfigAutoReloader.hpp
  src/core/managers/DocsetManager.hpp
  src/core/managers/SessionManager.hpp
  src/core/lsp/ILspClient.hpp
  src/core/lsp/LspClientRegistry.hpp
  src/core/lsp/ClangdLspClient.hpp
  src/core/lsp/FortlsLspClient.hpp
  src/core/lsp/PolyglotLspClient.hpp
  src/core/utils/WorkspaceGitBranchProbe.hpp
  src/core/FileColorHighlightService.hpp
  src/core/git/GitNotesService.hpp
  src/core/git/GitPowerOpsService.hpp
  src/core/git/GitSetupConfigService.hpp
  src/core/git/GitWorkflowService.hpp
  src/core/git/GitPatchEmailService.hpp
  src/core/git/GitAdminService.hpp
  src/core/git/GitPlumbingService.hpp
  src/core/git/GitCommitGraph.hpp
  src/core/refactor/LspRefactorAdapter.hpp
)
target_link_libraries(gridlock_core PUBLIC
  gridlock_editor_core
  kitpp
  ${GRIDLOCK_QT6_APP_LIBS}
  ${GRIDLOCK_TOML_DEP}
  ${GRIDLOCK_CAPSTONE_DEP}
  ${GRIDLOCK_LIBDW_DEP}
  ${GRIDLOCK_LUA_DEP}
)

# 2. HPC library
add_library(gridlock_hpc ${GRIDLOCK_INTERNAL_LIB_TYPE}
  src/core/hpc/memory/NativeMemoryReader.cpp
  src/core/hpc/memory/MemoryBoundsValidator.cpp
  src/core/hpc/memory/MemoryExporter.cpp
  src/core/hpc/memory/MemoryDiffer.cpp
  src/core/hpc/gdb/GdbRankCoordinator.cpp
  src/core/hpc/gdb/GdbRankLaunch.cpp
  src/core/hpc/gdb/GdbMiParser.cpp
  src/core/hpc/gdb/GdbRankInspection.cpp
  src/core/hpc/gdb/GdbRankCommands.cpp
  src/core/hpc/gdb/GdbRankBreakpoints.cpp
  src/core/hpc/gdb/GdbRankMiRecords.cpp
  src/core/hpc/gdb/GdbRankSymbolicBreakpoints.cpp
  src/core/hpc/gdb/MiSanitizer.cpp
  src/core/hpc/dap/DapCoordinator.cpp
  src/core/hpc/dap/DapCoordinatorEvents.cpp
  src/core/hpc/dap/DapCoordinatorRequests.cpp
  src/core/hpc/analysis/DeadlockAnalyzer.cpp
  src/core/hpc/analysis/MpiCollectiveAnalyzer.cpp
  src/core/hpc/analysis/MpiQueueAnalyzer.cpp
  src/core/hpc/analysis/MpiCollectiveMatcher.cpp
  src/core/hpc/analysis/RegisterCatalog.cpp
  src/core/hpc/analysis/FortranArrayDescriptorResolver.cpp
  src/core/hpc/topology/HardwareTopologyProbe.cpp
  src/core/hpc/mpir/MpirMessageQueueAdapter.cpp
  src/core/hpc/analysis/MockHpcBackend.cpp
  src/core/hpc/analysis/ParallelStackTrie.cpp
  src/core/hpc/analysis/ProcSmapsCollector.cpp
  src/core/hpc/analysis/SysVAmd64AbiDecoder.cpp
  src/core/hpc/DebugStepModeController.cpp
  src/core/hpc/dwarf/DwarfStructLayoutAnalyzer.cpp
  src/core/hpc/openmp/OmpdInspector.cpp
  src/core/hpc/openmp/OmpdThreadFallback.cpp
  src/core/hpc/threads/DeadlockDetector.cpp
  src/core/hpc/threads/OsThreadTracker.cpp
  src/core/hpc/openmp/OmpdHierarchyTraversal.cpp
  src/core/hpc/openmp/LibgompFallbackInspector.cpp
  src/core/hpc/openmp/OmpConcurrencyAnalyzer.cpp
  src/core/hpc/openmp/ThreadAffinityProbe.cpp
  src/core/mpi/MpiCommunicatorRegistry.cpp
  src/core/mpi/MpiDatatypeRegistry.cpp
  src/core/mpi/MpiCollectiveValidator.cpp
  src/core/mpi/MpiRmaTracker.cpp
  src/core/mpi/MpiDeterministicReplay.cpp
  src/core/analyzers/HybridMpiOmpAnalyzer.cpp
  src/core/analyzers/FloatingPointDiagnostics.cpp
  src/core/hpc/system/ProcessScanner.cpp
  src/core/hpc/system/RemoteTargetConfig.cpp
  src/core/hpc/system/SlurmScriptBuilder.cpp
  src/core/hpc/system/TelemetryObfuscator.cpp
  src/core/hpc/system/LocalSlurmBackend.cpp
  src/core/commands/DebugCommands.cpp
  src/core/managers/BreakpointManager.cpp
  src/core/execution_control/BackendCapabilities.cpp
  src/core/execution_control/EventPointRegistry.cpp
  src/core/execution_control/EventPointSerializer.cpp
  src/core/execution_control/TriggerEvaluator.cpp
  src/core/execution_control/ActionPipeline.cpp
  src/core/execution_control/ActionPipelineLua.cpp
  src/core/execution_control/CheckpointManager.cpp
  src/core/execution_control/TimepointTracker.cpp
  src/core/models/AssemblyVariableProvider.cpp
  src/core/models/VariableTreeModel.cpp
  src/core/models/VariableTreeFormatting.cpp
  src/core/models/VariableTreeModelOmp.cpp
  src/cli/BatchReportExporter.cpp
  src/cli/BatchRunner.cpp
  src/cli/BatchRunnerExecution.cpp
  src/cli/BatchLuaSession.cpp
  src/cli/BatchLuaInspection.cpp
  src/cli/BatchLuaContextBindings.cpp
  src/cli/BatchLuaRunner.cpp
  src/core/mcp/McpPluginBridge.cpp
  src/core/mcp/McpToolRegistry.cpp
  src/core/mcp/McpBuiltinToolSchemas.cpp
  src/core/mcp/McpServerHost.cpp
  # Headers with Q_OBJECT for AUTOMOC
  src/cli/BatchRunner.hpp
  src/cli/BatchLuaRunner.hpp
  src/core/mcp/McpPluginBridge.hpp
  src/core/mcp/McpToolRegistry.hpp
  src/core/mcp/McpServerHost.hpp
  src/core/hpc/IBackendCoordinator.hpp
  src/core/hpc/HpcBackend.hpp
  src/core/hpc/gdb/GdbRankCoordinator.hpp
  src/core/hpc/dap/DapCoordinator.hpp
  src/core/hpc/system/TelemetryObfuscator.hpp
  src/core/hpc/analysis/DeadlockAnalyzer.hpp
  src/core/hpc/analysis/MpiCollectiveAnalyzer.hpp
  src/core/hpc/analysis/MpiQueueAnalyzer.hpp
  src/core/mpi/MpiCommunicatorRegistry.hpp
  src/core/hpc/analysis/MockHpcBackend.hpp
  src/core/hpc/system/LocalSlurmBackend.hpp
  src/core/managers/BreakpointManager.hpp
  src/core/execution_control/EventPointRegistry.hpp
  src/core/execution_control/ActionPipeline.hpp
  src/core/execution_control/CheckpointManager.hpp
  src/core/execution_control/TimepointTracker.hpp
  src/core/models/VariableTreeModel.hpp
)
target_link_libraries(gridlock_hpc PUBLIC
  gridlock_core
  ${GRIDLOCK_LUA_DEP}
)
if(HAVE_PMPI_SIDECAR)
  target_compile_definitions(gridlock_hpc PRIVATE
    GRIDLOCK_PMPI_BUILD_SO="$<TARGET_FILE:gridlock_pmpi>"
  )
endif()
if(HAVE_PTHREAD_SIDECAR)
  target_compile_definitions(gridlock_hpc PRIVATE
    GRIDLOCK_PTHREAD_BUILD_SO="$<TARGET_FILE:gridlock_pthread>"
  )
endif()

# 3. Plugins library
set(GRIDLOCK_PLUGINS_SOURCES
  src/core/plugins/PluginHostBridge.cpp
  src/core/plugins/PluginInstaller.cpp
  src/core/plugins/PluginInstallerLua.cpp
  src/core/plugins/PluginVerifier.cpp
  src/core/plugins/loader/PluginManifestParser.cpp
  src/core/plugins/loader/PluginManager.cpp
  src/core/plugins/loader/PluginDiscovery.cpp
  src/core/plugins/core_api/CoreApiSubSystem.cpp
  src/core/plugins/buffers/BufferExtensionStoreOps.cpp
  src/core/plugins/buffers/BufferExtensionStore.cpp
  src/core/plugins/keymaps/CommandRegistry.cpp
  src/core/plugins/keymaps/KeymapTrieEngine.cpp
  src/core/plugins/keymaps/KeymapTrieDispatch.cpp
  src/core/plugins/autocmds/AutocmdDispatcher.cpp
  src/core/plugins/debugger/TypeVisualizerBridge.cpp
  src/core/plugins/debugger/DebuggerExtensionRegistry.cpp
  src/core/plugins/debugger/DebuggerExtensionExecution.cpp
  src/core/plugins/ui_surfaces/PluginPanelModel.cpp
  src/core/plugins/ui_surfaces/DeclarativeUiRegistry.cpp
  src/core/plugins/ui_surfaces/DeclarativeUiCanvas.cpp
  src/core/plugins/extras/MarksAndRegistersStore.cpp
  src/core/plugins/extras/PluginDiagnosticsStore.cpp
  src/core/plugins/language/LanguageProviderRegistry.cpp
  src/core/plugins/ide/PluginIdeBuildAndRefactorAdapters.cpp
  src/core/plugins/ide/PluginIdeLangMetadataAndDiag.cpp
  src/core/plugins/ide/PluginIdeProviderRegistry.cpp
  # Headers with Q_OBJECT for AUTOMOC
  src/core/plugins/PluginHostBridge.hpp
  src/core/plugins/PluginInstaller.hpp
  src/core/plugins/loader/PluginManager.hpp
  src/core/plugins/core_api/CoreApiSubSystem.hpp
  src/core/plugins/buffers/BufferExtensionStore.hpp
  src/core/plugins/keymaps/CommandRegistry.hpp
  src/core/plugins/keymaps/KeymapTrieEngine.hpp
  src/core/plugins/autocmds/AutocmdDispatcher.hpp
  src/core/plugins/debugger/TypeVisualizerBridge.hpp
  src/core/plugins/debugger/DebuggerExtensionRegistry.hpp
  src/core/plugins/ui_surfaces/PluginPanelModel.hpp
  src/core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp
  src/core/plugins/extras/MarksAndRegistersStore.hpp
  src/core/plugins/extras/PluginDiagnosticsStore.hpp
  src/core/plugins/language/LanguageProviderRegistry.hpp
  src/core/plugins/ide/PluginIdeProviderRegistry.hpp
)
if(GRIDLOCK_PLUGIN_PLAYGROUND)
  list(APPEND GRIDLOCK_PLUGINS_SOURCES
    src/core/plugins/playground/PluginPlaygroundRunner.cpp
    src/core/plugins/playground/PluginPlaygroundRunner.hpp
  )
endif()
add_library(gridlock_plugins ${GRIDLOCK_INTERNAL_LIB_TYPE} ${GRIDLOCK_PLUGINS_SOURCES})
target_link_libraries(gridlock_plugins PUBLIC gridlock_hpc)

# 3b. Editor UI library
add_library(gridlock_editor_ui ${GRIDLOCK_INTERNAL_LIB_TYPE}
  src/ui/editor/TextLayoutCache.cpp
  src/ui/editor/EditorViewport.cpp
  src/ui/editor/EditorViewportSync.cpp
  src/ui/editor/EditorViewportInlayHints.cpp
  src/ui/editor/EditorViewportSemanticTokens.cpp
  src/ui/editor/EditorController.cpp
  src/ui/editor/EditorGutter.cpp
  src/ui/editor/VimRegisterBank.cpp
  src/ui/editor/VimOperatorExecutor.cpp
  src/ui/editor/VimInputHandler.cpp
  src/ui/editor/VimInputHandlerDispatch.cpp
  src/ui/editor/EmacsInputHandler.cpp
  # Headers with Q_OBJECT for AUTOMOC
  src/ui/editor/EditorViewport.hpp
  src/ui/editor/EditorController.hpp
  src/ui/editor/EditorGutter.hpp
)
target_link_libraries(gridlock_editor_ui PUBLIC
  gridlock_editor_core
  qtawesome
  kitpp
  ${GRIDLOCK_QT6_APP_LIBS}
)

# 3c. Editor Services library
add_library(gridlock_editor_services ${GRIDLOCK_INTERNAL_LIB_TYPE}
  src/services/editor/TreeSitterService.cpp
  src/services/editor/LanguageAstOutlineProviders.cpp
  src/services/editor/MakefileAstOutlineProvider.cpp
  src/services/editor/OrgAstOutlineProvider.cpp
  src/services/editor/TreeSitterLexer.cpp
  src/services/editor/LexerLanguageRegistry.cpp
  src/services/editor/TreeSitterNasmLexer.cpp
  src/services/editor/TreeSitterShellLexer.cpp
  src/services/editor/TreeSitterMakefileLexer.cpp
  src/services/editor/TreeSitterOrgLexer.cpp
  src/services/editor/CudaHipSyntaxOverlay.cpp
  src/services/editor/InlineRankLensService.cpp
  src/services/editor/MappedFileLoader.cpp
  src/services/editor/CodeFormatterService.cpp
  src/services/editor/HeaderSourceSwitcher.cpp
  src/services/editor/TreeSitterService.hpp
)
target_link_libraries(gridlock_editor_services PUBLIC
  gridlock_core
  gridlock_editor_ui
  ${GRIDLOCK_TREESITTER_DEP}
)

# 4. UI library
set(GRIDLOCK_UI_SOURCES
  src/ui/mainwindow/MainWindow.cpp
  src/ui/mainwindow/MainWindowActions.cpp
  src/ui/mainwindow/MainWindowLifecycle.cpp
  src/ui/mainwindow/MainWindowSessionRestore.cpp
  src/ui/mainwindow/MainWindowWorkspace.cpp
  src/ui/mainwindow/MainWindowBottomTabs.cpp
  src/ui/mainwindow/MainWindowLazyViews.cpp
  src/ui/mainwindow/MainWindowLazyBinaryViews.cpp
  src/ui/mainwindow/MainWindowLazyRegistry.cpp
  src/ui/mainwindow/MainWindowZenController.cpp
  src/ui/mainwindow/MainWindowBuildLauncher.cpp
  src/ui/mainwindow/MainWindowToolbar.cpp
  src/ui/mainwindow/MainWindowToolbarLayout.cpp
  src/ui/mainwindow/MainWindowViewMenu.cpp
  src/ui/mainwindow/MainWindowNavigation.cpp
  src/ui/mainwindow/MainWindowSessions.cpp
  src/ui/mainwindow/MainWindowBinaryNav.cpp
  src/ui/mainwindow/MainWindowAddressNavBar.cpp
  src/ui/mainwindow/MainWindowCohesion.cpp
  src/ui/mainwindow/MainWindowPerspectives.cpp
  src/ui/mainwindow/MainWindowPerspectiveLayout.cpp
  src/ui/mainwindow/MainWindowDocCapture.cpp
  src/ui/mainwindow/DockOwnershipGuard.cpp
  src/ui/mainwindow/MainWindowDocks.cpp
  src/ui/mainwindow/MainWindowStatusAndConsole.cpp
  src/ui/mainwindow/MainWindowDockHeaders.cpp
  src/ui/mainwindow/MainWindowEventPoints.cpp
  src/ui/mainwindow/MainWindowDocksPanelsMenu.cpp
  src/ui/mainwindow/MainWindowPanelVisibility.cpp
  src/ui/mainwindow/MainWindowDebugger.cpp
  src/ui/mainwindow/MainWindowVcsMenu.cpp
  src/ui/mainwindow/MainWindowWindowMenus.cpp
  src/ui/utils/DockPanelIcons.cpp
  src/ui/widgets/DocksAndPanelsGridWidget.cpp
  src/ui/mainwindow/MainWindowExecution.cpp
  src/ui/mainwindow/MainWindowRankSync.cpp
  src/ui/mainwindow/MainWindowLaunch.cpp
  src/ui/mainwindow/MainWindowInspection.cpp
  src/ui/mainwindow/MainWindowBuild.cpp
  src/ui/mainwindow/MainWindowPlugins.cpp
  src/ui/mainwindow/MainWindowPluginLifecycle.cpp
  src/ui/mainwindow/MainWindowPluginMenuBuilder.cpp
  src/ui/mainwindow/MainWindowPluginSurfaces.cpp
  src/ui/mainwindow/MainWindowPluginPanels.cpp
  src/ui/views/mpi/ServerRackView.cpp
  src/ui/views/mpi/ServerRackViewRendering.cpp
  src/ui/views/mpi/MpiCartesianGridWidget.cpp
  src/ui/views/editor/SourceCodeView.cpp
  src/ui/views/editor/SourceCodeViewTheme.cpp
  src/ui/views/editor/CodeMinimapWidget.cpp
  src/ui/views/editor/SourceCodeViewPluginLang.cpp
  src/ui/views/editor/PluginLanguageHighlighter.cpp
  src/ui/views/editor/AstOutlineWidget.cpp
  src/ui/views/editor/SourceCodeViewCodeActions.cpp
  src/ui/views/editor/LspCodeActionPopup.cpp
  src/ui/views/editor/LspDiagnosticHoverCard.cpp
  src/ui/views/editor/LspSymbolHoverCard.cpp
  src/ui/views/editor/LspSignaturePopup.cpp
  src/ui/views/editor/GitGutterPopovers.cpp
  src/ui/views/editor/SourceCodeViewGitMenu.cpp
  src/ui/views/editor/SourceCodeViewOrgActions.cpp
  src/ui/views/editor/SnippetHoverCard.cpp
  src/ui/views/editor/SnippetSyntaxHighlighter.cpp
  src/ui/widgets/WhichKeyPopup.cpp
  src/ui/widgets/PerfHudOverlay.cpp
  src/ui/input/KeySequenceDispatcher.cpp
  src/ui/views/editor/EventPointVisuals.cpp
  src/ui/views/editor/SourceCodeViewGutter.cpp
  src/ui/views/editor/SourceCodeViewGutterPaint.cpp
  src/ui/views/editor/SourceCodeViewOverlays.cpp
  src/ui/views/editor/SourceCodeViewBufferSync.cpp
  src/ui/views/editor/EditorRefactorController.cpp
  src/ui/views/editor/EditorRefactorActions.cpp
  src/ui/views/editor/RefactorMenuBuilder.cpp
  src/ui/dialogs/RefactorPreviewDialog.cpp
  src/ui/dialogs/FieldMethodPickerDialog.cpp
  src/ui/dialogs/ExtractDialog.cpp
  src/ui/views/editor/SourceCodeViewInteraction.cpp
  src/ui/views/editor/SourceCodeViewInputEvents.cpp
  src/ui/views/editor/SourceCodeViewHover.cpp
  src/ui/views/editor/SourceCodeViewCompletion.cpp
  src/ui/views/editor/SourceCodeEditingHelpers.cpp
  src/ui/views/editor/EditorBreadcrumbBar.cpp
  src/ui/views/editor/CsvTablePreviewWidget.cpp
  src/ui/dialogs/plotter/ArrayPlotCanvas.cpp
  src/ui/dialogs/plotter/ArrayPlotCanvasInput.cpp
  src/ui/dialogs/plotter/ArrayPlotDialog.cpp
  src/ui/dialogs/plotter/ArrayPlotExport.cpp
  src/ui/dialogs/plotter/TensorSliceTableModel.cpp
  src/ui/dialogs/plotter/TimingPlotDataset.cpp
  src/ui/dialogs/plotter/TimingPlotCanvasWidget.cpp
  src/ui/dialogs/plotter/TimingPlotterDialog.cpp
  src/ui/dialogs/graph/PointerGraphDialog.cpp
  src/ui/dialogs/graph/PointerGraphEvaluator.cpp
  src/ui/dialogs/graph/PointerGraphLayout.cpp
  src/ui/dialogs/graph/PointerGraphNodeItem.cpp
  src/ui/dialogs/calculator/CalculatorEngine.cpp
  src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp
  src/ui/dialogs/memory/StructLayoutDialog.cpp
  src/ui/dialogs/debugger/AttachProcessDialog.cpp
  src/ui/dialogs/debugger/CheckpointDialog.cpp
  src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp
  src/ui/dialogs/debugger/ConditionalBreakpointDialogActions.cpp
  src/ui/dialogs/debugger/CompletionDocFormatter.cpp
  src/ui/dialogs/debugger/LspCompletionPopup.cpp
  src/ui/dialogs/debugger/SignalCatchpointDialog.cpp
  src/ui/dialogs/debugger/EventPointEditorDialog.cpp
  src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp
  src/ui/widgets/debugger/ActionPipelineEditorWidget.cpp
  src/ui/dialogs/debugger/XrefInspectorDialog.cpp
  src/ui/dialogs/project/ProjectSettingsDialog.cpp
  src/ui/dialogs/project/OpenProjectWindowDialog.cpp
  src/ui/dialogs/project/BeforeLaunchStepsWidget.cpp
  src/ui/dialogs/project/ContainerTargetSettingsWidget.cpp
  src/ui/dialogs/project/LaunchConfigDialog.cpp
  src/ui/dialogs/project/LaunchConfigDialogActions.cpp
  src/ui/dialogs/project/LxdLxcTargetSettingsWidget.cpp
  src/ui/dialogs/project/MakeAutotoolsProviderSettingsWidget.cpp
  src/ui/dialogs/project/NativeProviderSettingsWidget.cpp
  src/ui/dialogs/project/RemoteTargetSettingsWidget.cpp
  src/ui/dialogs/project/RunConfigParallelSections.cpp
  src/ui/dialogs/project/ToolchainProviderSettingsActions.cpp
  src/ui/dialogs/project/ToolchainProviderSettingsWidget.cpp
  src/ui/dialogs/project/WorkspaceTrustBannerWidget.cpp
  src/ui/dialogs/project/EnvVarsEditorWidget.cpp
  src/ui/dialogs/project/AboutDialog.cpp
  src/ui/dialogs/project/ProjectWizard.cpp
  src/ui/dialogs/project/ProjectWizardIcons.cpp
  src/ui/dialogs/project/ProjectWizardMpi.cpp
  src/ui/dialogs/project/ProjectWizardRunEnvWidget.cpp
  src/ui/dialogs/project/ProjectWizardTemplates.cpp
  src/ui/dialogs/project/ProjectWizardState.cpp
  src/ui/dialogs/project/UiShowcaseDialog.cpp
  src/ui/style/WorkstationProxyStyle.cpp
  src/ui/dialogs/search/CommandPaletteDialog.cpp
  src/ui/dialogs/search/CommandPaletteCatalog.cpp
  src/ui/dialogs/search/CommandPaletteMatcher.cpp
  src/ui/dialogs/search/CommandPaletteRender.cpp
  src/ui/EditorTabManager.cpp
  src/ui/EditorTabManagerTabs.cpp
  src/ui/EditorTabManagerSplits.cpp
  src/ui/EditorTabManagerActions.cpp
  src/ui/EditorTabManagerPlugins.cpp
  src/ui/widgets/explorer/ProjectExplorerWidget.cpp
  src/ui/widgets/explorer/ProjectExplorerActions.cpp
  src/ui/widgets/explorer/ProjectExplorerFiltering.cpp
  src/ui/widgets/explorer/ProjectLanguageDetector.cpp
  src/ui/utils/FileColorHighlightUi.cpp
  src/ui/widgets/explorer/FileIconProvider.cpp
  src/ui/widgets/ExpressionEvaluatorWidget.cpp
  src/ui/widgets/explorer/InlineFindBar.cpp
  src/ui/widgets/explorer/InlineFindBarSearch.cpp
  src/ui/widgets/console/HpcConsoleWidget.cpp
  src/ui/widgets/console/HpcConsoleFormatting.cpp
  src/ui/widgets/explorer/SpackManager.cpp
  src/ui/views/disassembly/DisassemblyView.cpp
  src/ui/views/disassembly/DisassemblyViewActions.cpp
  src/ui/views/disassembly/DisassemblyAnalysis.cpp
  src/ui/views/disassembly/DisassemblyCfgBuilder.cpp
  src/ui/views/disassembly/DisassemblyDecompiler.cpp
  src/ui/views/disassembly/DisassemblyDecompilerPasses.cpp
  src/ui/widgets/HtmlDocBrowser.cpp
  src/ui/widgets/DocsetViewerWidget.cpp
  src/ui/widgets/ManPageViewerWidget.cpp
  src/ui/widgets/ReferenceManualWidget.cpp
  src/ui/widgets/mpi/DifferentialGrid.cpp
  src/ui/widgets/mpi/MpiNetworkLogWidget.cpp
  src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp
  src/ui/widgets/mpi/MpiRmaAuditWidget.cpp
  src/ui/widgets/mpi/CollectiveAlignmentWidget.cpp
  src/ui/widgets/mpi/MpiMessageQueueWidget.cpp
  src/ui/widgets/OpenMpInspectorWidget.cpp
  src/ui/views/threads/OsThreadsView.cpp
  src/ui/widgets/DetachablePaneHost.cpp
  src/ui/widgets/DetachablePaneHostChrome.cpp
  src/ui/widgets/PaneLayoutController.cpp
  src/ui/docks/git/GitDockWidget.cpp
  src/ui/docks/git/GitAdminMaintenancePanel.cpp
  src/ui/docks/git/GitBisectTab.cpp
  src/ui/docks/git/GitBranchesTagsRemotesTab.cpp
  src/ui/docks/git/GitCommitGraphDelegate.cpp
  src/ui/docks/git/GitCommitInspectorWidget.cpp
  src/ui/docks/git/GitCommitGraphView.cpp
  src/ui/docks/git/GitConflictResolverDialog.cpp
  src/ui/docks/git/GitDiffHighlighter.cpp
  src/ui/docks/git/GitHistoryBisectTab.cpp
  src/ui/docks/git/GitNotesTab.cpp
  src/ui/docks/git/GitPatchEmailDialog.cpp
  src/ui/docks/git/GitPlumbingInspectorDialog.cpp
  src/ui/docks/git/GitStagingTab.cpp
  src/ui/docks/git/GitStagingTabOperations.cpp
  src/ui/docks/git/GitStashesTab.cpp
  src/ui/docks/git/GitSetupConfigDialog.cpp
  src/ui/docks/git/GitWorktreesMaintenanceTab.cpp
  src/ui/widgets/CaliperReportWidget.cpp
  src/ui/widgets/caliper/CaliperProfileModel.cpp
  src/ui/widgets/caliper/CaliperFlamegraphWidget.cpp
  src/ui/widgets/caliper/CaliperTimelineWidget.cpp
  src/ui/widgets/caliper/CaliperProfilerView.cpp
  src/ui/widgets/openmp/OpenMpInspectorTabs.cpp
  src/ui/widgets/openmp/OpenMpTaskWidget.cpp
  src/ui/widgets/openmp/OpenMpTaskGraphView.cpp
  src/ui/docks/BuildDiagnosticsDockWidget.cpp
  src/ui/docks/BuildDiagnosticsStyling.cpp
  src/ui/views/CodeDiagnosticsPanel.cpp
  src/ui/docks/BreakpointsDockWidget.cpp
  src/ui/docks/ExecutionControlDock.cpp
  src/ui/docks/ExecutionControlDockPages.cpp
  src/ui/docks/ExecutionControlDockPresets.cpp
  src/ui/docks/ExecutionControlDockMenus.cpp
  src/ui/docks/ExecutionControlDockCaliperPage.cpp
  src/ui/docks/FindInFilesDockWidget.cpp
  src/ui/docks/TerminalDockWidget.cpp
  src/ui/docks/TerminalThemeBridge.cpp
  src/ui/docks/TerminalSessionContainer.cpp
  src/ui/docks/CallStackDockWidget.cpp
  src/ui/docks/CallStackDockModel.cpp
  src/ui/docks/PluginReportDockWidget.cpp
  src/ui/docks/HierarchyExplorerWidget.cpp
  src/ui/docks/ReferencesResultsWidget.cpp
  src/ui/docks/SymbolsDockWidget.cpp
  src/ui/docks/VariablesDockWidget.cpp
  src/ui/widgets/console/GdbConsoleWidget.cpp
  src/ui/widgets/console/GdbOutputColorizer.cpp
  src/ui/views/memory/MemView.cpp
  src/ui/views/memory/MemViewRender.cpp
  src/ui/views/memory/MemoryRankDiffCoordinator.cpp
  src/ui/views/memory/MemoryProfilerWidget.cpp
  src/ui/views/memory/MemoryProfilerChart.cpp
  src/ui/views/memory/RegisterView.cpp
  src/ui/views/memory/RegisterViewLayout.cpp
  src/ui/views/memory/RegisterViewSimdTree.cpp
  src/ui/dialogs/preferences/PreferencesDialog.cpp
  src/ui/dialogs/preferences/PreferencesDialogChrome.cpp
  src/ui/dialogs/preferences/AppearanceSettingsPage.cpp
  src/ui/dialogs/preferences/EditingBehaviorPages.cpp
  src/ui/dialogs/preferences/ShortcutItemDelegate.cpp
  src/ui/dialogs/preferences/KeyCaptureDialog.cpp
  src/ui/dialogs/preferences/KeybindingsSettingsPage.cpp
  src/ui/dialogs/preferences/KeybindingsSettingsPageWhatKey.cpp
  src/ui/dialogs/preferences/KeyBindingTreeModel.cpp
  src/ui/dialogs/preferences/KeySequenceRecorder.cpp
  src/ui/dialogs/preferences/AddKeyBindingDialog.cpp
  src/ui/dialogs/preferences/KeyBindingPreferencesPage.cpp
  src/ui/dialogs/preferences/KeyBindingPreferencesBehaviorTab.cpp
  src/ui/dialogs/preferences/DebuggerSettingsPage.cpp
  src/ui/dialogs/preferences/HpcSettingsPages.cpp
  src/ui/dialogs/preferences/SlurmBatchParser.cpp
  src/ui/dialogs/preferences/TerminalDocsetsPages.cpp
  src/ui/dialogs/preferences/ToolbarSettingsPage.cpp
  src/ui/dialogs/preferences/DocksPanelsSettingsPage.cpp
  src/ui/dialogs/preferences/PluginSettingsPage.cpp
  src/ui/dialogs/preferences/SnippetSettingsPage.cpp
  src/ui/dialogs/preferences/SnippetSettingsImportTab.cpp
  src/ui/dialogs/preferences/SnippetSettingsImportActions.cpp
  src/ui/dialogs/preferences/PreferencesGitPage.cpp
  src/ui/dialogs/preferences/PreferencesRefactorPage.cpp
  src/core/managers/ThemeManager.cpp
  src/core/managers/ThemePalettes.cpp
  src/core/managers/ThemeImporter.cpp
  src/core/managers/ThemeImporterParsers.cpp
  src/core/plugins/ui_surfaces/PluginCanvasWidget.cpp
  src/ui/dialogs/tutorial/TutorialDialog.cpp
  src/ui/widgets/editor/VimExCommandBar.cpp
  src/ui/views/editor/SourceCodeViewExCommands.cpp
  src/ui/views/editor/SourceCodeViewEventPoints.cpp
  # Headers with Q_OBJECT / Q_GADGET for AUTOMOC
  src/ui/mainwindow/MainWindow.hpp
  src/ui/views/mpi/ServerRackView.hpp
  src/ui/views/mpi/MpiCartesianGridWidget.hpp
  src/ui/views/editor/SourceCodeView.hpp
  src/ui/views/editor/CodeMinimapWidget.hpp
  src/ui/views/editor/LspCodeActionPopup.hpp
  src/ui/views/editor/LspDiagnosticHoverCard.hpp
  src/ui/views/editor/LspSymbolHoverCard.hpp
  src/ui/views/editor/LspSignaturePopup.hpp
  src/ui/views/editor/GitGutterPopovers.hpp
  src/ui/views/editor/SnippetHoverCard.hpp
  src/ui/views/editor/SnippetSyntaxHighlighter.hpp
  src/ui/widgets/WhichKeyPopup.hpp
  src/ui/widgets/PerfHudOverlay.hpp
  src/ui/mainwindow/DockOwnershipGuard.hpp
  src/ui/input/KeySequenceDispatcher.hpp
  src/ui/views/editor/CsvTablePreviewWidget.hpp
  src/ui/views/editor/EditorBreadcrumbBar.hpp
  src/ui/views/editor/AstOutlineWidget.hpp
  src/ui/dialogs/plotter/ArrayPlotCanvas.hpp
  src/ui/dialogs/plotter/ArrayPlotDialog.hpp
  src/ui/dialogs/plotter/TensorSliceTableModel.hpp
  src/ui/dialogs/plotter/TimingPlotCanvasWidget.hpp
  src/ui/dialogs/plotter/TimingPlotterDialog.hpp
  src/ui/dialogs/graph/PointerGraphDialog.hpp
  src/ui/dialogs/graph/PointerGraphNodeItem.hpp
  src/ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp
  src/ui/dialogs/memory/StructLayoutDialog.hpp
  src/ui/dialogs/debugger/AttachProcessDialog.hpp
  src/ui/dialogs/debugger/CheckpointDialog.hpp
  src/ui/dialogs/RefactorPreviewDialog.hpp
  src/ui/dialogs/FieldMethodPickerDialog.hpp
  src/ui/dialogs/ExtractDialog.hpp
  src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp
  src/ui/dialogs/debugger/EventPointEditorDialog.hpp
  src/ui/widgets/debugger/ActionPipelineEditorWidget.hpp
  src/ui/dialogs/debugger/SignalCatchpointDialog.hpp
  src/ui/dialogs/debugger/XrefInspectorDialog.hpp
  src/ui/dialogs/project/AboutDialog.hpp
  src/ui/dialogs/project/UiShowcaseDialog.hpp
  src/ui/dialogs/project/ProjectSettingsDialog.hpp
  src/ui/dialogs/project/OpenProjectWindowDialog.hpp
  src/ui/dialogs/project/BeforeLaunchStepsWidget.hpp
  src/ui/dialogs/project/ContainerTargetSettingsWidget.hpp
  src/ui/dialogs/project/ExecutionTargetSettingsWidget.hpp
  src/ui/dialogs/project/LaunchConfigDialog.hpp
  src/ui/dialogs/project/LxdLxcTargetSettingsWidget.hpp
  src/ui/dialogs/project/MakeAutotoolsProviderSettingsWidget.hpp
  src/ui/dialogs/project/NativeProviderSettingsWidget.hpp
  src/ui/dialogs/project/RemoteTargetSettingsWidget.hpp
  src/ui/dialogs/project/RunConfigParallelSections.hpp
  src/ui/dialogs/project/ToolchainProviderSettingsWidget.hpp
  src/ui/dialogs/project/WorkspaceTrustBannerWidget.hpp
  src/ui/dialogs/project/EnvVarsEditorWidget.hpp
  src/ui/dialogs/project/ProjectWizard.hpp
  src/ui/dialogs/project/ProjectWizardRunEnvWidget.hpp
  src/ui/style/WorkstationProxyStyle.hpp
  src/ui/dialogs/search/CommandPaletteDialog.hpp
  src/ui/EditorTabManager.hpp
  src/ui/utils/FileColorHighlightUi.hpp
  src/ui/utils/FileDialogHelper.hpp
  src/ui/views/editor/SourceCodeTypes.hpp
  src/ui/widgets/console/HpcConsoleWidget.hpp
  src/ui/widgets/explorer/ProjectExplorerWidget.hpp
  src/ui/widgets/ExpressionEvaluatorWidget.hpp
  src/ui/widgets/explorer/InlineFindBar.hpp
  src/ui/views/disassembly/DisassemblyView.hpp
  src/ui/widgets/HtmlDocBrowser.hpp
  src/ui/widgets/ReferenceManualWidget.hpp
  src/ui/widgets/mpi/DifferentialGrid.hpp
  src/ui/widgets/mpi/MpiNetworkLogWidget.hpp
  src/ui/docks/BuildDiagnosticsDockWidget.hpp
  src/ui/views/CodeDiagnosticsPanel.hpp
  src/ui/docks/BreakpointsDockWidget.hpp
  src/ui/docks/ExecutionControlDock.hpp
  src/ui/docks/FindInFilesDockWidget.hpp
  src/ui/docks/TerminalDockWidget.hpp
  src/ui/docks/TerminalSessionContainer.hpp
  src/ui/docks/CallStackDockWidget.hpp
  src/ui/docks/PluginReportDockWidget.hpp
  src/ui/docks/HierarchyExplorerWidget.hpp
  src/ui/docks/ReferencesResultsWidget.hpp
  src/ui/docks/SymbolsDockWidget.hpp
  src/ui/docks/VariablesDockWidget.hpp
  src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp
  src/ui/widgets/mpi/CollectiveAlignmentWidget.hpp
  src/ui/widgets/mpi/MpiMessageQueueWidget.hpp
  src/ui/widgets/mpi/MpiRmaAuditWidget.hpp
  src/ui/widgets/OpenMpInspectorWidget.hpp
  src/ui/views/threads/OsThreadsView.hpp
  src/ui/widgets/DetachablePaneHost.hpp
  src/ui/widgets/PaneLayoutController.hpp
  src/ui/docks/git/GitDockWidget.hpp
  src/ui/docks/git/GitAdminMaintenancePanel.hpp
  src/ui/docks/git/GitBisectTab.hpp
  src/ui/docks/git/GitBranchesTagsRemotesTab.hpp
  src/ui/docks/git/GitCommitGraphDelegate.hpp
  src/ui/docks/git/GitCommitInspectorWidget.hpp
  src/ui/docks/git/GitCommitGraphView.hpp
  src/ui/docks/git/GitConflictResolverDialog.hpp
  src/ui/docks/git/GitDiffHighlighter.hpp
  src/ui/docks/git/GitHistoryBisectTab.hpp
  src/ui/docks/git/GitNotesTab.hpp
  src/ui/docks/git/GitPatchEmailDialog.hpp
  src/ui/docks/git/GitPlumbingInspectorDialog.hpp
  src/ui/docks/git/GitStagingTab.hpp
  src/ui/docks/git/GitStashesTab.hpp
  src/ui/docks/git/GitSetupConfigDialog.hpp
  src/ui/docks/git/GitWorktreesMaintenanceTab.hpp
  src/ui/widgets/CaliperReportWidget.hpp
  src/ui/widgets/caliper/CaliperFlamegraphWidget.hpp
  src/ui/widgets/caliper/CaliperTimelineWidget.hpp
  src/ui/widgets/caliper/CaliperProfilerView.hpp
  src/ui/widgets/openmp/OpenMpTaskWidget.hpp
  src/ui/widgets/DocksAndPanelsGridWidget.hpp
  src/ui/widgets/console/GdbConsoleWidget.hpp
  src/ui/views/memory/MemView.hpp
  src/ui/views/memory/MemoryRankDiffCoordinator.hpp
  src/ui/views/memory/MemoryProfilerWidget.hpp
  src/ui/views/memory/RegisterView.hpp
  src/ui/dialogs/preferences/PreferencesDialog.hpp
  src/ui/dialogs/preferences/AppearanceSettingsPage.hpp
  src/ui/dialogs/preferences/EditingBehaviorPages.hpp
  src/ui/dialogs/preferences/KeybindingsSettingsPage.hpp
  src/ui/dialogs/preferences/KeyCaptureDialog.hpp
  src/ui/dialogs/preferences/KeyBindingTreeModel.hpp
  src/ui/dialogs/preferences/KeySequenceRecorder.hpp
  src/ui/dialogs/preferences/AddKeyBindingDialog.hpp
  src/ui/dialogs/preferences/KeyBindingPreferencesPage.hpp
  src/ui/dialogs/preferences/DebuggerSettingsPage.hpp
  src/ui/dialogs/preferences/HpcSettingsPages.hpp
  src/ui/dialogs/preferences/TerminalDocsetsPages.hpp
  src/ui/dialogs/preferences/ToolbarSettingsPage.hpp
  src/ui/dialogs/preferences/DocksPanelsSettingsPage.hpp
  src/ui/dialogs/preferences/PluginSettingsPage.hpp
  src/ui/dialogs/preferences/SnippetSettingsPage.hpp
  src/ui/dialogs/preferences/PreferencesGitPage.hpp
  src/ui/dialogs/preferences/PreferencesRefactorPage.hpp
  src/ui/widgets/explorer/SpackManager.hpp
  src/core/managers/ThemeManager.hpp
  src/core/plugins/ui_surfaces/PluginCanvasWidget.hpp
  src/ui/dialogs/tutorial/TutorialDialog.hpp
  src/ui/widgets/editor/VimExCommandBar.hpp
)
if(GRIDLOCK_PLUGIN_PLAYGROUND)
  list(APPEND GRIDLOCK_UI_SOURCES
    src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.cpp
    src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.hpp
  )
endif()

add_library(gridlock_ui ${GRIDLOCK_INTERNAL_LIB_TYPE} ${GRIDLOCK_UI_SOURCES})
target_link_libraries(gridlock_ui PUBLIC
  gridlock_editor_services
  gridlock_editor_ui
  gridlock_plugins
  qtawesome
  ${GRIDLOCK_ACSS_DEP}
  ${GRIDLOCK_QTERMWIDGET_DEP}
)

# ---------------------------------------------------------------------------
# Main application executable
# ---------------------------------------------------------------------------
# Compile Qt resource bundles once and reuse the compiled objects across gridlock and UI tests
add_library(gridlock_resources OBJECT
  resources/gridlock.qrc
  resources/styles.qrc
)
target_link_libraries(gridlock_resources PRIVATE Qt6::Core)
set(GRIDLOCK_QRC_FILES $<TARGET_OBJECTS:gridlock_resources>)

add_executable(gridlock
  src/main.cpp
  src/GridLockApp.cpp
  src/GridLockApp.hpp
  src/automation/TestGenerator.cpp
  src/automation/GridLockAutomationRunner.cpp
  src/automation/GridLockAutomationRunner.hpp
  ${GRIDLOCK_QRC_FILES}
)
target_link_libraries(gridlock PRIVATE gridlock_ui)

include(GNUInstallDirs)
install(TARGETS gridlock RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
if(GRIDLOCK_SHARED_INTERNAL_LIBS)
  install(TARGETS
    kitpp
    qtawesome
    gridlock_editor_core
    gridlock_core
    gridlock_hpc
    gridlock_plugins
    gridlock_editor_ui
    gridlock_editor_services
    gridlock_ui
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  )
endif()
install(FILES data/gridlock.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
foreach(_icon_size IN ITEMS 16 32 48 64 128 256 512)
  install(FILES "resources/icons/hicolor/${_icon_size}x${_icon_size}/apps/gridlock.png"
          DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_icon_size}x${_icon_size}/apps")
endforeach()
install(FILES "resources/icons/hicolor/128x128/apps/gridlock.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/pixmaps")
install(DIRECTORY docs/reference
        DESTINATION "${CMAKE_INSTALL_DATADIR}/gridlock/docs")

# ---------------------------------------------------------------------------
# Headless CTest suites (mirroring meson.build)
# ---------------------------------------------------------------------------
if(GRIDLOCK_BUILD_TESTS)
  enable_testing()

  add_executable(test_editor_core tests/core/test_editor_core.cpp)
  target_link_libraries(test_editor_core PRIVATE gridlock_editor_core)
  add_test(NAME test_editor_core COMMAND test_editor_core)
endif()

if(GRIDLOCK_BUILD_TESTS AND HAVE_QT6_TEST)
  function(gridlock_register_offscreen_test test_name target_name)
    add_test(NAME ${test_name} COMMAND ${target_name} ${ARGN} WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(${test_name} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
  endfunction()

  add_library(test_dummy_plugin MODULE tests/core/test_dummy_plugin.c)
  set_target_properties(test_dummy_plugin PROPERTIES PREFIX "lib" C_STANDARD 99 C_STANDARD_REQUIRED ON)
  target_include_directories(test_dummy_plugin PRIVATE "${CMAKE_SOURCE_DIR}/include")
  target_compile_options(test_dummy_plugin PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_compile_definitions(test_dummy_plugin PRIVATE GRIDLOCK_MESON_PLUGIN_BUILD=1)

  add_library(test_bad_abi_plugin MODULE tests/core/test_dummy_plugin.c)
  set_target_properties(test_bad_abi_plugin PROPERTIES PREFIX "lib" C_STANDARD 99 C_STANDARD_REQUIRED ON)
  target_include_directories(test_bad_abi_plugin PRIVATE "${CMAKE_SOURCE_DIR}/include")
  target_compile_options(test_bad_abi_plugin PRIVATE -Wall -Wextra -Wpedantic -Werror)
  target_compile_definitions(test_bad_abi_plugin PRIVATE GRIDLOCK_MESON_PLUGIN_BUILD=1 GRIDLOCK_TEST_BAD_ABI_PLUGIN=1)

  add_executable(gridlock_tests
    tests/hpc/test_coordinator.cpp
    tests/hpc/test_coordinator.hpp
    tests/hpc/test_gdb_hardening.cpp
  )
  target_link_libraries(gridlock_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(coordinator_tests gridlock_tests)

  add_executable(gridlock_lsp_tests
    tests/hpc/test_lsp.cpp
    tests/hpc/test_lsp.hpp
  )
  target_link_libraries(gridlock_lsp_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_tests gridlock_lsp_tests)

  add_executable(gridlock_ui_tests
    tests/ui/test_ui_main.cpp
    tests/ui/test_ui.hpp
    tests/ui/test_ui.cpp
    tests/ui/test_ui_aux.cpp
    tests/ui/test_ui_aux_ext.cpp
    tests/ui/test_ui_workflows.cpp
    tests/ui/test_ui_plugins.cpp
    tests/ui/test_ui_cohesion.cpp
    tests/ui/test_ui_cohesion_ext.cpp
    tests/ui/test_ui_lazy_startup.cpp
    tests/ui/test_ui_debugger.cpp
    tests/ui/test_ui_viz_and_ux.cpp
    tests/ui/test_ui_viz_and_ux_ext.cpp
    tests/ui/test_ui_splits.cpp
    tests/ui/test_ui_docks_dialogs.cpp
    tests/ui/test_ui_dialog_chrome.cpp
    tests/ui/test_ui_showcase.cpp
    tests/ui/test_ui_terminal_tabs.cpp
    tests/ui/test_ui_launch_configs.cpp
    tests/ui/test_ui_build_diagnostics.cpp
    tests/ui/test_ui_workstation_polish.cpp
    tests/ui/test_ui_find_replace.cpp
    tests/ui/test_ui_editor_ergonomics.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_compile_definitions(gridlock_ui_tests PRIVATE
    GRIDLOCK_TEST_DUMMY_PLUGIN_SO="$<TARGET_FILE:test_dummy_plugin>"
    GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="$<TARGET_FILE:test_bad_abi_plugin>"
    GRIDLOCK_TEST_DUMMY_PLUGIN_SRC="${CMAKE_SOURCE_DIR}/tests/core/test_dummy_plugin.c"
    GRIDLOCK_TEST_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
    GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO="$<TARGET_FILE:sparse_matrix_viz>"
  )
  target_link_libraries(gridlock_ui_tests PRIVATE gridlock_ui Qt6::Test)
  add_dependencies(gridlock_ui_tests test_dummy_plugin test_bad_abi_plugin sparse_matrix_viz)

  gridlock_register_offscreen_test(ui_tests_part1 gridlock_ui_tests
    testRealCompiledTargetDwarfMappingBreakpointRunAndLatchedToolbar
    testDialogCancelRollbackAndApplyStaging
    testDynamicSourceMappingLoopBranchSteppingAndRankContext
    testSplitTabBarsTabContextActionsAndProjectExplorerSplits
    testBuildDiagnosticsDockJumpAndSquiggles
    testAsyncSearchCancellationLspCancelAndProjectBinaries
    testFortranFrameDetectionAndColumnMajorPlotter
    testStructLayoutInspectorAndMemViewOverlay
    testStructLayoutDialogChromeCloseAndAutocomplete
    testMergedParallelStackAndRankSubGroups
  )
  gridlock_register_offscreen_test(ui_tests_part2 gridlock_ui_tests
    testArrayPlotterAndPersistentPointerGraph
    testElfBinaryInspectorAndStaticTargetLoad
    testRemoteTargetPersistenceAndExitedRankGuard
    testWorkstationProxyStyleAndUiShowcaseCapture
    testSimultaneousSourceAndDisassemblySplitSync
    testCutterHexdumpDiffAndRegisterSeekSync
    testRemoteTomlImportAndValidation
    testSessionTransitionDifferentialGridAndVariablesReset
    testGdbMiNestedBraceLocalsAndStoppedFrame
  )
  gridlock_register_offscreen_test(ui_tests_part3 gridlock_ui_tests
    testCfgRankDivergenceMinimapAndRackSync
    testCowCheckpointsAndProcSafety
    testPatchedElfExportWorkspaceSearchAndDeadlockPropagation
    testMpiFinalizeBadgeAndDiagnosticsTable
    testCommandPaletteFuzzyAndNavigation
    testProjectExplorerFileCrudAndBuildRegistration
    testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart
    testVirtualBufferFocusKeymapConsumptionAndGroupedMenus
    testMidSessionTabSplitSignalBindingAndCallStackMenu
    testBreakpointLifecycleAndCommands
  )
  gridlock_register_offscreen_test(ui_tests_part4 gridlock_ui_tests
    testCoordinatorSwitchDialogSafetyAndSplitPreviewCleanup
    testSlurmParserPersistenceAndLocalBackendWorkflow
    testOpenMpInspectorAndCallStackCollapsing
    testOpenMpNestedHierarchyAndIcvTable
    testLibgompFallbackUnpackedVarsAndHideOmp
    testOpenMpStragglerJumpAndDeadlockDetection
    testOpenMpTaskDependGraphAndCpuNumaAffinity
    testMpiCommunicatorFilterAndCartesianOverlay
    testMpiDatatypePreviewAndCollectiveValidation
    testMpiRmaEpochsAndPersistentRequestAudit
    testMpiDeterministicReplayControlsAndPersistence
    testHybridMpiOmpTeamDiffAndBreakpointFilters
    testViewDocksPanelsIconsAndOpenMpSubTabs
    testStartupBreakpointRestoreNoWriteStormAndThemeQssCache
    testLazyDocksBottomTabsAndDeferredDlopen
    testStartupThemeDeduplicationAndDeferredPostShowInit
    testStartupStateV9PerspectiveAndSplitterPersistence
    testMultiTabTerminalCreateSwitchRenameAndClose
    testPluginAbiFirewallReclaimAndMiTraceExport
    testCutterDisassemblyCfgAndBranchFlow
    testProgressiveDisclosurePerspectivesAndSingleRank
    testLaunchConfigDialogEnvEditorAndRunWithoutDebugger
    testManagePluginsDialogCleanCloseNoUaf
    testSignalDispositionAndCatchpoints
    testBuildPreflightValidatedPatchingAndSafetyGuards
    testClangdLspBreakpointExpressionCompletion
    testSecurityPersistenceSqlNewOnlyAndFramerBounds
    testEditorAutoIndentBracketCloseAndBreadcrumbNavigation
    testInlineFindReplaceAndFindInFilesDockSync
    testCrossViewHandoffsWatchLifecycleAndMemCursor
    testEndToEndStepDebuggingWorkflowAndToolbarState
    testGdbConsoleRingBufferCapAndDebouncedFilter
    testModalShortcutIsolationEditRoutingMnemonicsAndFocusRings
    testAddressSpaceNavBarReducedMotionAndRunFeedback
  )
  set_tests_properties(lsp_tests ui_tests_part1 ui_tests_part2 ui_tests_part3 PROPERTIES
    RUN_SERIAL TRUE
    TIMEOUT 120
  )
  set_tests_properties(ui_tests_part4 PROPERTIES
    RUN_SERIAL TRUE
    TIMEOUT 240
  )

  add_executable(gridlock_config_tests tests/core/test_config.cpp tests/core/test_config_autoreload.cpp tests/core/test_config_profiles.cpp tests/core/test_config.hpp)
  target_link_libraries(gridlock_config_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(config_tests gridlock_config_tests)

  add_executable(gridlock_layout_profiles_tests tests/core/test_layout_profiles.cpp)
  target_link_libraries(gridlock_layout_profiles_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(layout_profiles_tests gridlock_layout_profiles_tests)

  add_executable(gridlock_docset_tests tests/core/test_docset.cpp tests/core/test_docset.hpp)
  target_link_libraries(gridlock_docset_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(docset_tests gridlock_docset_tests)

  add_executable(test_dap_suite
    tests/dap/test_dap_suite_main.cpp
    tests/dap/test_dap_parser.cpp
    tests/dap/test_dap_parser.hpp
    tests/dap/test_dap_variables.cpp
    tests/dap/test_dap_variables.hpp
    tests/dap/test_dap_lifecycle.cpp
    tests/dap/test_dap_lifecycle.hpp
    tests/dap/test_dap_native_bridge.cpp
    tests/dap/test_dap_native_bridge.hpp
  )
  target_link_libraries(test_dap_suite PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_dap_suite test_dap_suite)

  add_executable(test_hpc_core_suite
    tests/hpc/test_hpc_core_suite_main.cpp
    tests/core/test_sysv_abi_decoder.cpp
    tests/core/test_source_path_mapper.cpp
    tests/core/test_debug_step_mode_controller.cpp
    tests/core/test_stride_security.cpp
    tests/core/test_stride_security.hpp
    tests/hpc/test_sanitizer.cpp
    tests/hpc/test_sanitizer.hpp
    tests/hpc/test_memory_export.cpp
    tests/hpc/test_memory_export.hpp
    tests/hpc/test_memory_differ.cpp
    tests/hpc/test_finalize_wait_detection.cpp
    tests/hpc/test_adversarial_parsers.cpp
    tests/hpc/test_ompd_hierarchy.cpp
    tests/hpc/test_omp_concurrency.cpp
    tests/hpc/test_omp_task_affinity.cpp
    tests/hpc/test_mpi_communicator_registry.cpp
    tests/hpc/test_mpi_datatype_and_collectives.cpp
    tests/hpc/test_mpi_rma_and_persistent.cpp
    tests/hpc/test_mpi_deterministic_replay.cpp
    tests/hpc/test_hybrid_mpi_omp_analyzer.cpp
  )
  target_link_libraries(test_hpc_core_suite PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_hpc_core_suite test_hpc_core_suite)

  add_executable(gridlock_advanced_features_tests
    tests/core/test_advanced_features.cpp
    tests/core/test_advanced_features.hpp
  )
  target_link_libraries(gridlock_advanced_features_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(advanced_features_tests gridlock_advanced_features_tests)

  add_executable(gridlock_mi_parser_tests tests/hpc/test_mi_parser.cpp)
  target_compile_definitions(gridlock_mi_parser_tests PRIVATE
    GRIDLOCK_MI_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/hpc/fixtures"
  )
  target_link_libraries(gridlock_mi_parser_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(mi_parser_tests gridlock_mi_parser_tests)

  add_executable(gridlock_cliparser_tests tests/core/test_cliparser.cpp)
  target_compile_definitions(gridlock_cliparser_tests PRIVATE
    GRIDLOCK_BIN_PATH="$<TARGET_FILE:gridlock>"
    GRIDLOCK_TEST_DUMMY_PLUGIN_SO="$<TARGET_FILE:test_dummy_plugin>"
    GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="$<TARGET_FILE:test_bad_abi_plugin>"
  )
  target_link_libraries(gridlock_cliparser_tests PRIVATE gridlock_plugins Qt6::Test)
  add_dependencies(gridlock_cliparser_tests gridlock test_dummy_plugin test_bad_abi_plugin)
  gridlock_register_offscreen_test(cliparser_tests gridlock_cliparser_tests)

  add_executable(gridlock_perf_hud_tests tests/ui/test_perf_hud.cpp)
  target_link_libraries(gridlock_perf_hud_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(perf_hud_tests gridlock_perf_hud_tests)

  add_executable(gridlock_mpi_diag_ts_tests tests/ui/test_mpi_diagnostics_timestamps.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(gridlock_mpi_diag_ts_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(mpi_diagnostics_timestamp_tests gridlock_mpi_diag_ts_tests)
  set_tests_properties(mpi_diagnostics_timestamp_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_caliper_preset_tests tests/core/test_caliper_presets.cpp)
  target_link_libraries(gridlock_caliper_preset_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(caliper_preset_tests gridlock_caliper_preset_tests)

  add_executable(gridlock_caliper_report_tests tests/ui/test_caliper_report_widget.cpp)
  target_link_libraries(gridlock_caliper_report_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(caliper_report_tests gridlock_caliper_report_tests)

  add_executable(gridlock_html_doc_browser_tests
    tests/ui/test_html_doc_browser.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_html_doc_browser_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(html_doc_browser_tests gridlock_html_doc_browser_tests)

  add_executable(gridlock_ui_helpers_and_dialogs_tests
    tests/ui/test_ui_helpers_and_dialogs.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_ui_helpers_and_dialogs_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(ui_helpers_and_dialogs_tests gridlock_ui_helpers_and_dialogs_tests)
  set_tests_properties(ui_helpers_and_dialogs_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_project_wizard_templates_and_lsp_log_tests
    tests/ui/test_project_wizard_templates_and_lsp_log.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_project_wizard_templates_and_lsp_log_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(project_wizard_templates_and_lsp_log_tests gridlock_project_wizard_templates_and_lsp_log_tests)
  set_tests_properties(project_wizard_templates_and_lsp_log_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_refactor_menu_submenus
    tests/ui/test_refactor_menu_submenus.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_refactor_menu_submenus PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_menu_submenus test_refactor_menu_submenus)

  add_executable(test_context_menu_submenus
    tests/ui/test_context_menu_submenus.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_context_menu_submenus PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_context_menu_submenus test_context_menu_submenus)

  add_executable(test_code_minimap
    tests/ui/test_code_minimap.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_code_minimap PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_code_minimap test_code_minimap)

  add_executable(test_tldr_viewer
    tests/ui/test_tldr_viewer.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_tldr_viewer PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_tldr_viewer test_tldr_viewer)

  add_executable(test_keybind_whatkey_preferences
    tests/ui/test_keybind_whatkey_preferences.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_keybind_whatkey_preferences PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_keybind_whatkey_preferences test_keybind_whatkey_preferences)

  add_executable(test_open_project_window_choice
    tests/ui/test_open_project_window_choice.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_open_project_window_choice PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_open_project_window_choice test_open_project_window_choice)

  add_executable(test_output_colorization
    tests/ui/test_output_colorization.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_output_colorization PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_output_colorization test_output_colorization)

  add_executable(test_new_project_wizard_ux
    tests/ui/test_new_project_wizard_ux.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_new_project_wizard_ux PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_new_project_wizard_ux test_new_project_wizard_ux)

  add_executable(test_which_key_dispatcher
    tests/ui/test_which_key_dispatcher.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_which_key_dispatcher PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_which_key_dispatcher test_which_key_dispatcher)

  add_executable(test_which_key_preferences_page
    tests/ui/test_which_key_preferences_page.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_which_key_preferences_page PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_which_key_preferences_page test_which_key_preferences_page)

  add_executable(test_full_ui_visual_audit
    tests/ui/test_full_ui_visual_audit.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_full_ui_visual_audit PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_full_ui_visual_audit test_full_ui_visual_audit)

  add_executable(test_menu_bar_submenus
    tests/ui/test_menu_bar_submenus.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_menu_bar_submenus PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_menu_bar_submenus test_menu_bar_submenus)

  add_executable(test_dynamic_menu_caps
    tests/ui/test_dynamic_menu_caps.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_dynamic_menu_caps PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_dynamic_menu_caps test_dynamic_menu_caps)

  add_executable(test_file_trust_workspace
    tests/ui/test_file_trust_workspace.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_file_trust_workspace PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_file_trust_workspace test_file_trust_workspace)

  add_executable(test_execution_target_ui
    tests/ui/test_execution_target_ui.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_execution_target_ui PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_execution_target_ui test_execution_target_ui)

  add_executable(test_open_source_file_filters
    tests/ui/test_open_source_file_filters.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_open_source_file_filters PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_open_source_file_filters test_open_source_file_filters)

  add_executable(test_run_config_parallel_templates
    tests/ui/test_run_config_parallel_templates.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_run_config_parallel_templates PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_run_config_parallel_templates test_run_config_parallel_templates)

  add_executable(test_launch_config_style_and_a11y
    tests/ui/test_launch_config_style_and_a11y.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_launch_config_style_and_a11y PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_launch_config_style_and_a11y test_launch_config_style_and_a11y)

  add_executable(test_launch_config_async_probes_and_a11y
    tests/ui/test_launch_config_async_probes_and_a11y.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_launch_config_async_probes_and_a11y PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_launch_config_async_probes_and_a11y test_launch_config_async_probes_and_a11y)

  add_executable(test_launch_config_workflow_fixes
    tests/ui/test_launch_config_workflow_fixes.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_launch_config_workflow_fixes PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_launch_config_workflow_fixes test_launch_config_workflow_fixes)

  add_executable(test_launch_config_ux_upgrades
    tests/ui/test_launch_config_ux_upgrades.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_launch_config_ux_upgrades PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_launch_config_ux_upgrades test_launch_config_ux_upgrades)

  add_executable(test_alt_b_shortcut_collision
    tests/ui/test_alt_b_shortcut_collision.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_alt_b_shortcut_collision PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_alt_b_shortcut_collision test_alt_b_shortcut_collision)

  add_executable(test_testbed_e2e_regressions
    tests/ui/test_testbed_e2e_regressions.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_testbed_e2e_regressions PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_testbed_e2e_regressions test_testbed_e2e_regressions)

  add_executable(test_recovery_journal_discard_and_virtual
    tests/ui/test_recovery_journal_discard_and_virtual.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_recovery_journal_discard_and_virtual PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_recovery_journal_discard_and_virtual test_recovery_journal_discard_and_virtual)

  add_executable(test_multiwindow_popout_ownership
    tests/ui/test_multiwindow_popout_ownership.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_multiwindow_popout_ownership PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_multiwindow_popout_ownership test_multiwindow_popout_ownership)

  add_executable(test_tutorial_breakpoint_injection
    tests/ui/test_tutorial_breakpoint_injection.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_tutorial_breakpoint_injection PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_tutorial_breakpoint_injection test_tutorial_breakpoint_injection)

  add_executable(test_simd_register_view_layout
    tests/ui/test_simd_register_view_layout.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_simd_register_view_layout PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_simd_register_view_layout test_simd_register_view_layout)

  add_executable(test_preferences_icons
    tests/ui/test_preferences_icons.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_preferences_icons PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_preferences_icons test_preferences_icons)

  add_executable(test_open_project_from_build_file
    tests/ui/test_open_project_from_build_file.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_open_project_from_build_file PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_open_project_from_build_file test_open_project_from_build_file)

  add_executable(gridlock_file_icon_registry_tests
    tests/ui/test_file_icon_registry.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_file_icon_registry_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(file_icon_registry_tests gridlock_file_icon_registry_tests)

  add_executable(gridlock_lexer_registry_and_open_closed_tests
    tests/ui/test_lexer_registry_and_open_closed.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_lexer_registry_and_open_closed_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lexer_registry_and_open_closed_tests gridlock_lexer_registry_and_open_closed_tests)

  add_executable(gridlock_ui_docks_and_terminal_tests
    tests/ui/test_ui_docks_and_terminal.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_ui_docks_and_terminal_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(ui_docks_and_terminal_tests gridlock_ui_docks_and_terminal_tests)
  set_tests_properties(ui_docks_and_terminal_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_automation_harness_tests
    tests/ui/test_automation_harness.cpp
    src/automation/TestGenerator.cpp
    src/automation/GridLockAutomationRunner.cpp
    src/automation/GridLockAutomationRunner.hpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_automation_harness_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(automation_harness_tests gridlock_automation_harness_tests)
  set_tests_properties(automation_harness_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_pointer_graph_and_decompiler_tests
    tests/ui/test_pointer_graph_and_decompiler.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_pointer_graph_and_decompiler_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(pointer_graph_and_decompiler_tests gridlock_pointer_graph_and_decompiler_tests)
  set_tests_properties(pointer_graph_and_decompiler_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_mem_reg_watch_hardening_tests
    tests/ui/test_mem_reg_watch_hardening.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(gridlock_mem_reg_watch_hardening_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(mem_reg_watch_hardening_tests gridlock_mem_reg_watch_hardening_tests)
  set_tests_properties(mem_reg_watch_hardening_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_batch_mode_tests tests/core/test_batch_mode.cpp)
  target_compile_definitions(gridlock_batch_mode_tests PRIVATE
    GRIDLOCK_BIN_PATH="$<TARGET_FILE:gridlock>"
  )
  target_link_libraries(gridlock_batch_mode_tests PRIVATE gridlock_hpc Qt6::Test)
  add_dependencies(gridlock_batch_mode_tests gridlock)
  gridlock_register_offscreen_test(batch_mode_tests gridlock_batch_mode_tests)

  add_executable(gridlock_batch_lua_tests tests/core/test_batch_lua_runner.cpp)
  target_compile_definitions(gridlock_batch_lua_tests PRIVATE
    GRIDLOCK_BIN_PATH="$<TARGET_FILE:gridlock>"
  )
  target_link_libraries(gridlock_batch_lua_tests PRIVATE gridlock_hpc Qt6::Test)
  add_dependencies(gridlock_batch_lua_tests gridlock)
  gridlock_register_offscreen_test(batch_lua_runner_tests gridlock_batch_lua_tests)

  add_executable(gridlock_slurm_and_remote_target_tests tests/core/test_slurm_and_remote_target.cpp)
  target_link_libraries(gridlock_slurm_and_remote_target_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(slurm_and_remote_target_tests gridlock_slurm_and_remote_target_tests)
  set_tests_properties(slurm_and_remote_target_tests PROPERTIES RUN_SERIAL TRUE)

  add_executable(gridlock_mcp_tests tests/mcp/test_mcp_server.cpp)
  target_link_libraries(gridlock_mcp_tests PRIVATE gridlock_hpc gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(mcp_server_tests gridlock_mcp_tests)

  add_executable(gridlock_mcp_plugins_and_e2e_tests tests/mcp/test_mcp_plugins_and_e2e.cpp)
  target_compile_definitions(gridlock_mcp_plugins_and_e2e_tests PRIVATE
    GRIDLOCK_BIN_PATH="$<TARGET_FILE:gridlock>"
    GRIDLOCK_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    GRIDLOCK_PLAYGROUND_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
  )
  target_link_libraries(gridlock_mcp_plugins_and_e2e_tests PRIVATE gridlock_hpc gridlock_plugins Qt6::Test)
  add_dependencies(gridlock_mcp_plugins_and_e2e_tests gridlock)
  if(HAVE_LUA)
    target_compile_definitions(gridlock_mcp_plugins_and_e2e_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(gridlock_mcp_plugins_and_e2e_tests gridlock_lua)
  endif()
  gridlock_register_offscreen_test(mcp_plugins_and_e2e_tests gridlock_mcp_plugins_and_e2e_tests)

  add_executable(gridlock_project_scaffolder_tests tests/core/test_project_scaffolder.cpp)
  target_link_libraries(gridlock_project_scaffolder_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(project_scaffolder_tests gridlock_project_scaffolder_tests)

  add_executable(test_keybinding_trie_manager tests/core/test_keybinding_trie_manager.cpp)
  target_link_libraries(test_keybinding_trie_manager PRIVATE gridlock_core gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(test_keybinding_trie_manager test_keybinding_trie_manager)

  add_executable(gridlock_code_folding_tests tests/core/test_code_folding.cpp)
  target_link_libraries(gridlock_code_folding_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(code_folding_tests gridlock_code_folding_tests)

  add_executable(gridlock_workspace_replace_tests tests/core/test_workspace_replace.cpp)
  target_link_libraries(gridlock_workspace_replace_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(workspace_replace_tests gridlock_workspace_replace_tests)

  add_executable(gridlock_lsp_code_actions_tests tests/core/test_lsp_code_actions.cpp)
  target_link_libraries(gridlock_lsp_code_actions_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_code_actions_tests gridlock_lsp_code_actions_tests)

  add_executable(gridlock_polyglot_lsp_client_tests tests/core/test_polyglot_lsp_client.cpp)
  target_link_libraries(gridlock_polyglot_lsp_client_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_polyglot_lsp_client gridlock_polyglot_lsp_client_tests)

  add_executable(gridlock_lsp_client_registry_tests tests/core/test_lsp_client_registry.cpp)
  target_link_libraries(gridlock_lsp_client_registry_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_lsp_client_registry gridlock_lsp_client_registry_tests)

  add_executable(gridlock_lsp_symbol_hover_tests tests/ui/test_lsp_symbol_hover.cpp)
  target_link_libraries(gridlock_lsp_symbol_hover_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_lsp_symbol_hover gridlock_lsp_symbol_hover_tests)

  add_executable(gridlock_lsp_find_references_tests tests/ui/test_lsp_find_references.cpp)
  target_link_libraries(gridlock_lsp_find_references_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_lsp_find_references gridlock_lsp_find_references_tests)

  add_executable(gridlock_lsp_code_actions_ui_tests tests/core/test_lsp_code_actions_ui.cpp)
  target_link_libraries(gridlock_lsp_code_actions_ui_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_code_actions_ui_tests gridlock_lsp_code_actions_ui_tests)

  add_executable(gridlock_lsp_inlay_hints_tests tests/core/test_lsp_inlay_hints.cpp)
  target_link_libraries(gridlock_lsp_inlay_hints_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_inlay_hints_tests gridlock_lsp_inlay_hints_tests)

  add_executable(gridlock_lsp_completion_popup_tests tests/core/test_lsp_completion_popup.cpp)
  target_link_libraries(gridlock_lsp_completion_popup_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_completion_popup_tests gridlock_lsp_completion_popup_tests)

  add_executable(gridlock_lsp_signature_help_tests tests/core/test_lsp_signature_help.cpp)
  target_link_libraries(gridlock_lsp_signature_help_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_signature_help_tests gridlock_lsp_signature_help_tests)

  add_executable(gridlock_lsp_hierarchy_tests tests/core/test_lsp_hierarchy.cpp)
  target_link_libraries(gridlock_lsp_hierarchy_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_hierarchy_tests gridlock_lsp_hierarchy_tests)

  add_executable(gridlock_lsp_semantic_tokens_tests tests/core/test_lsp_semantic_tokens.cpp)
  target_link_libraries(gridlock_lsp_semantic_tokens_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(lsp_semantic_tokens_tests gridlock_lsp_semantic_tokens_tests)

  add_executable(gridlock_launch_config_tests tests/core/test_launch_config.cpp)
  target_link_libraries(gridlock_launch_config_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(launch_config_tests gridlock_launch_config_tests)

  add_executable(gridlock_execution_targets_tests tests/core/test_execution_targets.cpp)
  target_link_libraries(gridlock_execution_targets_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(execution_targets_tests gridlock_execution_targets_tests)

  add_executable(gridlock_build_profiles_tests tests/core/test_build_profiles.cpp)
  target_link_libraries(gridlock_build_profiles_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(build_profiles_tests gridlock_build_profiles_tests)

  add_executable(gridlock_make_autotools_tests tests/core/test_make_autotools.cpp)
  target_link_libraries(gridlock_make_autotools_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(make_autotools_tests gridlock_make_autotools_tests)

  add_executable(gridlock_toolchain_builds_tests tests/core/test_toolchain_builds.cpp)
  target_link_libraries(gridlock_toolchain_builds_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(toolchain_builds_tests gridlock_toolchain_builds_tests)

  add_executable(gridlock_build_trust_and_shell_safety_tests tests/core/test_build_trust_and_shell_safety.cpp)
  target_link_libraries(gridlock_build_trust_and_shell_safety_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(build_trust_and_shell_safety_tests gridlock_build_trust_and_shell_safety_tests)

  add_executable(gridlock_git_and_plugin_security_tests tests/core/test_git_and_plugin_security.cpp)
  target_link_libraries(gridlock_git_and_plugin_security_tests PRIVATE gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(git_and_plugin_security_tests gridlock_git_and_plugin_security_tests)

  add_executable(gridlock_debugger_safe_init_and_fifo_tests tests/core/test_debugger_safe_init_and_fifo.cpp)
  target_link_libraries(gridlock_debugger_safe_init_and_fifo_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(debugger_safe_init_and_fifo_tests gridlock_debugger_safe_init_and_fifo_tests)

  add_executable(test_debugger_autoload_console_and_stop tests/core/test_debugger_autoload_console_and_stop.cpp)
  target_link_libraries(test_debugger_autoload_console_and_stop PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_debugger_autoload_console_and_stop test_debugger_autoload_console_and_stop)

  add_executable(gridlock_rust_odin_zig_dialog_security_tests tests/ui/test_rust_odin_zig_dialog_security.cpp)
  target_link_libraries(gridlock_rust_odin_zig_dialog_security_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(rust_odin_zig_dialog_security_tests gridlock_rust_odin_zig_dialog_security_tests)

  add_executable(gridlock_plugin_abi_tests tests/core/test_plugin_abi.cpp)
  target_compile_definitions(gridlock_plugin_abi_tests PRIVATE GRIDLOCK_PLUGIN_ABI_STANDALONE_MAIN)
  target_link_libraries(gridlock_plugin_abi_tests PRIVATE gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(plugin_abi_tests gridlock_plugin_abi_tests)

  add_executable(gridlock_plugin_abi_v2_tests tests/core/test_plugin_abi_v2.cpp)
  target_link_libraries(gridlock_plugin_abi_v2_tests PRIVATE gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(plugin_abi_v2_tests gridlock_plugin_abi_v2_tests)

  add_executable(gridlock_plugin_lang_providers_tests tests/ui/test_plugin_lang_providers.cpp)
  target_compile_definitions(gridlock_plugin_lang_providers_tests PRIVATE
    GRIDLOCK_TEST_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
  )
  target_link_libraries(gridlock_plugin_lang_providers_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(plugin_lang_providers_tests gridlock_plugin_lang_providers_tests)

  add_executable(test_plugin_abi_v22_ide_hooks tests/core/test_plugin_abi_v22_ide_hooks.cpp)
  target_compile_definitions(test_plugin_abi_v22_ide_hooks PRIVATE
    GRIDLOCK_TEST_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
  )
  target_link_libraries(test_plugin_abi_v22_ide_hooks PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_plugin_abi_v22_ide_hooks test_plugin_abi_v22_ide_hooks)

  add_executable(test_plugin_language_pack_c99 tests/core/test_plugin_language_pack_c99.cpp)
  target_compile_definitions(test_plugin_language_pack_c99 PRIVATE
    GRIDLOCK_TEST_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
    GRIDLOCK_LANG_PACK_TEMPLATE_SRC="${CMAKE_SOURCE_DIR}/plugins/examples/lang_pack_template/lang_pack_template.c"
    GRIDLOCK_EXAMPLE_LANG_PACK_SO="$<TARGET_FILE:lang_pack_template>"
  )
  target_link_libraries(test_plugin_language_pack_c99 PRIVATE gridlock_ui Qt6::Test)
  add_dependencies(test_plugin_language_pack_c99 lang_pack_template)
  gridlock_register_offscreen_test(test_plugin_language_pack_c99 test_plugin_language_pack_c99)

  add_executable(gridlock_struct_layouts_tests tests/core/test_struct_layouts.cpp)
  target_link_libraries(gridlock_struct_layouts_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(struct_layouts_tests gridlock_struct_layouts_tests)

  add_executable(gridlock_plugin_manager_tests tests/core/test_plugin_manager.cpp)
  target_compile_definitions(gridlock_plugin_manager_tests PRIVATE
    GRIDLOCK_TEST_DUMMY_PLUGIN_SO="$<TARGET_FILE:test_dummy_plugin>"
    GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="$<TARGET_FILE:test_bad_abi_plugin>"
    GRIDLOCK_TEST_DUMMY_PLUGIN_SRC="${CMAKE_SOURCE_DIR}/tests/core/test_dummy_plugin.c"
    GRIDLOCK_TEST_INCLUDE_DIR="${CMAKE_SOURCE_DIR}/include"
    GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO="$<TARGET_FILE:sparse_matrix_viz>"
  )
  target_link_libraries(gridlock_plugin_manager_tests PRIVATE gridlock_plugins Qt6::Test)
  add_dependencies(gridlock_plugin_manager_tests test_dummy_plugin test_bad_abi_plugin sparse_matrix_viz)
  if(HAVE_LUA)
    target_compile_definitions(gridlock_plugin_manager_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(gridlock_plugin_manager_tests gridlock_lua)
  endif()
  gridlock_register_offscreen_test(plugin_manager_tests gridlock_plugin_manager_tests)

  add_executable(gridlock_capstone_decoder_tests tests/core/test_capstone_decoder.cpp)
  target_link_libraries(gridlock_capstone_decoder_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(capstone_decoder_tests gridlock_capstone_decoder_tests)

  add_executable(gridlock_libdw_dwarf_tests tests/hpc/test_libdw_dwarf.cpp)
  target_link_libraries(gridlock_libdw_dwarf_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(libdw_dwarf_tests gridlock_libdw_dwarf_tests)

  add_executable(gridlock_gdb_crash_tests tests/hpc/test_gdb_crash_resilience.cpp)
  target_link_libraries(gridlock_gdb_crash_tests PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(gdb_crash_resilience_tests gridlock_gdb_crash_tests)

  add_executable(gridlock_fs_resilience_tests tests/core/test_filesystem_resilience.cpp)
  target_link_libraries(gridlock_fs_resilience_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(filesystem_resilience_tests gridlock_fs_resilience_tests)

  add_executable(gridlock_state_recovery_tests tests/core/test_state_recovery.cpp)
  target_link_libraries(gridlock_state_recovery_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(state_recovery_tests gridlock_state_recovery_tests)

  add_executable(test_search_everywhere_extensions tests/core/test_search_everywhere_extensions.cpp)
  target_link_libraries(test_search_everywhere_extensions PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_search_everywhere_extensions test_search_everywhere_extensions)

  add_executable(gridlock_ws_security_tests tests/core/test_workspace_security.cpp)
  target_link_libraries(gridlock_ws_security_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(workspace_security_tests gridlock_ws_security_tests)

  add_executable(gridlock_debugger_lifetimes_tests tests/core/test_debugger_lifetimes.cpp)
  target_link_libraries(gridlock_debugger_lifetimes_tests PRIVATE gridlock_plugins gridlock_hpc gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(debugger_lifetimes_tests gridlock_debugger_lifetimes_tests)

  add_executable(gridlock_tier1_leaf_tests tests/core/test_tier1_leaf_modules.cpp)
  target_link_libraries(gridlock_tier1_leaf_tests PRIVATE gridlock_hpc gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(tier1_leaf_modules_tests gridlock_tier1_leaf_tests)

  add_executable(gridlock_calculator_engine_tests tests/core/test_calculator_engine.cpp)
  target_link_libraries(gridlock_calculator_engine_tests PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(calculator_engine_tests gridlock_calculator_engine_tests)

  add_executable(gridlock_init_lua_loader_tests tests/core/test_init_lua_loader.cpp)
  target_link_libraries(gridlock_init_lua_loader_tests PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(init_lua_loader_tests gridlock_init_lua_loader_tests)

  if(HAVE_LUA)
    add_executable(gridlock_lua_plugin_tests tests/core/test_lua_plugin_host.cpp)
    target_compile_definitions(gridlock_lua_plugin_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
      GRIDLOCK_MPI_WORKFLOW_LUA_SRC="${CMAKE_SOURCE_DIR}/plugins/examples/mpi_workflow_lua/init.lua"
    )
    target_link_libraries(gridlock_lua_plugin_tests PRIVATE gridlock_plugins Qt6::Test)
    add_dependencies(gridlock_lua_plugin_tests gridlock_lua)
    gridlock_register_offscreen_test(lua_plugin_tests gridlock_lua_plugin_tests)

    add_executable(test_lua_git_patch_email tests/core/test_lua_git_patch_email.cpp)
    target_compile_definitions(test_lua_git_patch_email PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    target_link_libraries(test_lua_git_patch_email PRIVATE gridlock_plugins Qt6::Test)
    add_dependencies(test_lua_git_patch_email gridlock_lua)
    gridlock_register_offscreen_test(test_lua_git_patch_email test_lua_git_patch_email)

    add_executable(test_lua_file_color_highlight tests/core/test_lua_file_color_highlight.cpp)
    target_compile_definitions(test_lua_file_color_highlight PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    target_link_libraries(test_lua_file_color_highlight PRIVATE gridlock_plugins Qt6::Test)
    add_dependencies(test_lua_file_color_highlight gridlock_lua)
    gridlock_register_offscreen_test(test_lua_file_color_highlight test_lua_file_color_highlight)

    add_executable(gridlock_lua_vm_lifetimes_tests tests/core/test_lua_vm_lifetimes.cpp)
    target_include_directories(gridlock_lua_vm_lifetimes_tests PRIVATE "${CMAKE_SOURCE_DIR}/include")
    target_compile_definitions(gridlock_lua_vm_lifetimes_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    target_link_libraries(gridlock_lua_vm_lifetimes_tests PRIVATE Qt6::Core Qt6::Test)
    add_dependencies(gridlock_lua_vm_lifetimes_tests gridlock_lua)
    gridlock_register_offscreen_test(lua_vm_lifetimes_tests gridlock_lua_vm_lifetimes_tests)
  endif()

  add_executable(gridlock_symbolic_breakpoints_tests tests/core/test_symbolic_breakpoints.cpp)
  target_link_libraries(gridlock_symbolic_breakpoints_tests PRIVATE gridlock_plugins gridlock_hpc Qt6::Test)
  if(HAVE_LUA)
    target_compile_definitions(gridlock_symbolic_breakpoints_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(gridlock_symbolic_breakpoints_tests gridlock_lua)
  endif()
  gridlock_register_offscreen_test(symbolic_breakpoints_tests gridlock_symbolic_breakpoints_tests)

  if(GRIDLOCK_PLUGIN_PLAYGROUND)
    add_executable(gridlock_plugin_playground_tests
      tests/ui/test_ui_plugin_playground.cpp
      ${GRIDLOCK_QRC_FILES}
    )
    target_link_libraries(gridlock_plugin_playground_tests PRIVATE gridlock_ui Qt6::Test)
    if(HAVE_LUA)
      add_dependencies(gridlock_plugin_playground_tests gridlock_lua)
    endif()
    gridlock_register_offscreen_test(plugin_playground_tests gridlock_plugin_playground_tests)
  endif()

  add_executable(test_editor_ui_suite
    tests/ui/test_editor_ui_suite_main.cpp
    tests/ui/test_editor_viewport.cpp
    tests/ui/test_editor_controller.cpp
    tests/ui/test_editor_gutter.cpp
    tests/core/test_box_selection_and_batch_edits.cpp
    tests/ui/test_anchor_virt_lines.cpp
  )
  target_link_libraries(test_editor_ui_suite PRIVATE gridlock_editor_ui gridlock_plugins Qt6::Test)
  if(HAVE_LUA)
    target_compile_definitions(test_editor_ui_suite PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(test_editor_ui_suite gridlock_lua)
  endif()
  gridlock_register_offscreen_test(test_editor_ui_suite test_editor_ui_suite)

  add_executable(test_editor_services_suite
    tests/services/test_editor_services_suite_main.cpp
    tests/services/test_treesitter_service.cpp
    tests/services/test_ast_outline_and_selection.cpp
    tests/services/test_sticky_scope_headers.cpp
    tests/services/test_inline_rank_lens.cpp
    tests/services/test_large_file_performance.cpp
  )
  target_link_libraries(test_editor_services_suite PRIVATE gridlock_editor_services Qt6::Test)
  gridlock_register_offscreen_test(test_editor_services_suite test_editor_services_suite)

  add_executable(test_vim_suite
    tests/ui/test_vim_suite_main.cpp
    tests/ui/test_vim_motions.cpp
    tests/ui/test_vim_operators_textobjects.cpp
    tests/ui/test_vim_repeat_macros_ex.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_vim_suite PRIVATE gridlock_ui gridlock_plugins gridlock_hpc Qt6::Test)
  if(HAVE_LUA)
    target_compile_definitions(test_vim_suite PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(test_vim_suite gridlock_lua)
  endif()
  gridlock_register_offscreen_test(test_vim_suite test_vim_suite)

  add_executable(test_emacs_mode tests/ui/test_emacs_mode.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_emacs_mode PRIVATE gridlock_ui gridlock_plugins gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_emacs_mode test_emacs_mode)

  add_executable(test_split_syntax_highlighting tests/ui/test_split_syntax_highlighting.cpp)
  target_link_libraries(test_split_syntax_highlighting PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_split_syntax_highlighting test_split_syntax_highlighting)

  add_executable(test_qtawesome_icons tests/ui/test_qtawesome_icons.cpp)
  target_link_libraries(test_qtawesome_icons PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_qtawesome_icons test_qtawesome_icons)

  add_executable(test_theme_icon_search_path tests/ui/test_theme_icon_search_path.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_theme_icon_search_path PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_theme_icon_search_path test_theme_icon_search_path)
  set_tests_properties(test_theme_icon_search_path PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_theme_importer_and_prefs_rollback tests/ui/test_theme_importer_and_prefs_rollback.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_theme_importer_and_prefs_rollback PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_theme_importer_and_prefs_rollback test_theme_importer_and_prefs_rollback)
  set_tests_properties(test_theme_importer_and_prefs_rollback PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_layout_profile_state_persistence tests/ui/test_layout_profile_state_persistence.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_layout_profile_state_persistence PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_layout_profile_state_persistence test_layout_profile_state_persistence)
  set_tests_properties(test_layout_profile_state_persistence PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_disasm_header_arch_and_symbol
    tests/ui/test_disasm_header_arch_and_symbol.cpp
    tests/support/FakeBackendCoordinator.cpp
    tests/support/FakeBackendCoordinator.hpp
    ${GRIDLOCK_QRC_FILES})
  target_include_directories(test_disasm_header_arch_and_symbol PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_link_libraries(test_disasm_header_arch_and_symbol PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_disasm_header_arch_and_symbol test_disasm_header_arch_and_symbol)
  set_tests_properties(test_disasm_header_arch_and_symbol PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_explorer_build_reg_and_highlight_root
    tests/ui/test_explorer_build_reg_and_highlight_root.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_explorer_build_reg_and_highlight_root PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_explorer_build_reg_and_highlight_root test_explorer_build_reg_and_highlight_root)
  set_tests_properties(test_explorer_build_reg_and_highlight_root PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_chrome_button_weights
    tests/ui/test_chrome_button_weights.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_chrome_button_weights PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_chrome_button_weights test_chrome_button_weights)
  set_tests_properties(test_chrome_button_weights PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_memview_theme_colors
    tests/ui/test_memview_theme_colors.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_memview_theme_colors PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_memview_theme_colors test_memview_theme_colors)
  set_tests_properties(test_memview_theme_colors PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_input_vertical_alignment
    tests/ui/test_input_vertical_alignment.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_input_vertical_alignment PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_input_vertical_alignment test_input_vertical_alignment)
  set_tests_properties(test_input_vertical_alignment PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_minimap_scrollbar_modes
    tests/ui/test_minimap_scrollbar_modes.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_minimap_scrollbar_modes PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_minimap_scrollbar_modes test_minimap_scrollbar_modes)
  set_tests_properties(test_minimap_scrollbar_modes PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_keybindings_ux_polish
    tests/ui/test_keybindings_ux_polish.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_keybindings_ux_polish PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_keybindings_ux_polish test_keybindings_ux_polish)
  set_tests_properties(test_keybindings_ux_polish PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_review_724_fixes
    tests/ui/test_review_724_fixes.cpp
    ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_review_724_fixes PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_review_724_fixes test_review_724_fixes)
  set_tests_properties(test_review_724_fixes PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_plugin_settings_page tests/ui/test_plugin_settings_page.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_plugin_settings_page PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_plugin_settings_page test_plugin_settings_page)
  set_tests_properties(test_plugin_settings_page PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_appearance_and_terminal_theme tests/ui/test_appearance_and_terminal_theme.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_appearance_and_terminal_theme PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_appearance_and_terminal_theme test_appearance_and_terminal_theme)
  set_tests_properties(test_appearance_and_terminal_theme PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_light_themes_and_importer tests/ui/test_light_themes_and_importer.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_light_themes_and_importer PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_light_themes_and_importer test_light_themes_and_importer)
  set_tests_properties(test_light_themes_and_importer PROPERTIES RUN_SERIAL TRUE)

  add_executable(test_disasm_breakpoint_gutter tests/ui/test_disasm_breakpoint_gutter.cpp ${GRIDLOCK_QRC_FILES})
  target_compile_definitions(test_disasm_breakpoint_gutter PRIVATE
    GRIDLOCK_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  )
  target_link_libraries(test_disasm_breakpoint_gutter PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_disasm_breakpoint_gutter test_disasm_breakpoint_gutter)

  add_executable(test_ui_bottom_dock_rail tests/ui/test_ui_bottom_dock_rail.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_ui_bottom_dock_rail PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_ui_bottom_dock_rail test_ui_bottom_dock_rail)

  add_executable(test_code_formatter tests/core/test_code_formatter.cpp)
  target_link_libraries(test_code_formatter PRIVATE gridlock_editor_services Qt6::Test)
  gridlock_register_offscreen_test(test_code_formatter test_code_formatter)

  add_executable(test_header_source_switcher tests/core/test_header_source_switcher.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_header_source_switcher PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_header_source_switcher test_header_source_switcher)

  add_executable(test_snippets tests/core/test_snippets.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_snippets PRIVATE gridlock_ui gridlock_core gridlock_editor_core Qt6::Test)
  gridlock_register_offscreen_test(test_snippets test_snippets)

  add_executable(test_git_gutter tests/core/test_git_gutter.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_git_gutter PRIVATE gridlock_ui gridlock_core gridlock_editor_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_gutter test_git_gutter)

  add_executable(test_split_and_jump_history tests/core/test_split_and_jump_history.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_split_and_jump_history PRIVATE gridlock_ui gridlock_editor_core Qt6::Test)
  gridlock_register_offscreen_test(test_split_and_jump_history test_split_and_jump_history)

  add_executable(test_what_key_and_previews tests/core/test_what_key_and_previews.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_what_key_and_previews PRIVATE gridlock_ui gridlock_plugins gridlock_core gridlock_editor_core Qt6::Test)
  gridlock_register_offscreen_test(test_what_key_and_previews test_what_key_and_previews)

  add_executable(test_view_modes tests/ui/test_view_modes.cpp)
  target_link_libraries(test_view_modes PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_view_modes test_view_modes)

  add_executable(test_execution_control_ui
    tests/ui/test_execution_control_ui_main.cpp
    tests/ui/test_execution_control_dock.cpp
    tests/ui/test_event_point_dialog.cpp
    tests/ui/test_event_point_actions_ui.cpp
    tests/ui/test_timepoints.cpp
    tests/ui/test_execution_control_integration.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_execution_control_ui PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_execution_control_ui test_execution_control_ui)

  add_executable(test_source_code_view_cutover
    tests/ui/test_source_code_view_cutover.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_source_code_view_cutover PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_source_code_view_cutover test_source_code_view_cutover)

  add_executable(test_models_and_teardown
    tests/ui/test_ui_models_and_teardown.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_models_and_teardown PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_models_and_teardown test_models_and_teardown)

  add_executable(test_mainwindow_chrome_and_lifecycle
    tests/ui/test_ui_mainwindow_chrome_and_lifecycle.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_mainwindow_chrome_and_lifecycle PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_mainwindow_chrome_and_lifecycle test_mainwindow_chrome_and_lifecycle)

  add_executable(test_lazy_view_binding_contracts
    tests/ui/test_lazy_view_binding_contracts.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_lazy_view_binding_contracts PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_lazy_view_binding_contracts test_lazy_view_binding_contracts)

  add_executable(test_plugin_buf_engine_bridge
    tests/ui/test_plugin_buf_engine_bridge.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_plugin_buf_engine_bridge PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_plugin_buf_engine_bridge test_plugin_buf_engine_bridge)

  add_executable(gridlock_mpi_collective_analyzer_tests tests/core/test_mpi_collective_analyzer.cpp)
  target_link_libraries(gridlock_mpi_collective_analyzer_tests PRIVATE gridlock_ui gridlock_plugins gridlock_hpc Qt6::Test)
  if(HAVE_LUA)
    target_compile_definitions(gridlock_mpi_collective_analyzer_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(gridlock_mpi_collective_analyzer_tests gridlock_lua)
  endif()
  gridlock_register_offscreen_test(mpi_collective_analyzer_tests gridlock_mpi_collective_analyzer_tests)

  add_executable(gridlock_mpi_queue_analyzer_tests tests/core/test_mpi_queue_analyzer.cpp)
  target_compile_definitions(gridlock_mpi_queue_analyzer_tests PRIVATE
    GRIDLOCK_MPI_PINGPONG_SRC="${CMAKE_SOURCE_DIR}/tests/scripts/mpi_pingpong.cpp"
  )
  target_link_libraries(gridlock_mpi_queue_analyzer_tests PRIVATE gridlock_ui gridlock_plugins gridlock_hpc Qt6::Test)
  if(HAVE_LUA)
    target_compile_definitions(gridlock_mpi_queue_analyzer_tests PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(gridlock_mpi_queue_analyzer_tests gridlock_lua)
  endif()
  if(HAVE_PMPI_SIDECAR)
    target_compile_definitions(gridlock_mpi_queue_analyzer_tests PRIVATE
      GRIDLOCK_PMPI_BUILD_SO="$<TARGET_FILE:gridlock_pmpi>"
    )
    add_dependencies(gridlock_mpi_queue_analyzer_tests gridlock_pmpi)
  endif()
  gridlock_register_offscreen_test(mpi_queue_analyzer_tests gridlock_mpi_queue_analyzer_tests)

  add_executable(gridlock_os_threads_and_deadlock_tests tests/hpc/test_os_threads_and_deadlock.cpp)
  target_link_libraries(gridlock_os_threads_and_deadlock_tests PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  if(HAVE_PTHREAD_SIDECAR)
    add_executable(pthread_contention_smoke tests/scripts/pthread_contention_smoke.c)
    target_link_libraries(pthread_contention_smoke PRIVATE Threads::Threads)
    target_compile_definitions(gridlock_os_threads_and_deadlock_tests PRIVATE
      GRIDLOCK_PTHREAD_BUILD_SO="$<TARGET_FILE:gridlock_pthread>"
      GRIDLOCK_PTHREAD_SMOKE_BIN="$<TARGET_FILE:pthread_contention_smoke>"
    )
    add_dependencies(gridlock_os_threads_and_deadlock_tests gridlock_pthread pthread_contention_smoke)
  endif()
  gridlock_register_offscreen_test(os_threads_and_deadlock_tests gridlock_os_threads_and_deadlock_tests)

  add_executable(test_git_notes_service tests/core/test_git_notes_service.cpp)
  target_link_libraries(test_git_notes_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_notes_service test_git_notes_service)

  add_executable(test_file_color_highlight tests/core/test_file_color_highlight.cpp)
  target_link_libraries(test_file_color_highlight PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_file_color_highlight test_file_color_highlight)

  add_executable(test_git_power_ops_service tests/core/test_git_power_ops_service.cpp)
  target_link_libraries(test_git_power_ops_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_power_ops_service test_git_power_ops_service)

  add_executable(test_git_setup_config_service tests/core/test_git_setup_config_service.cpp)
  target_link_libraries(test_git_setup_config_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_setup_config_service test_git_setup_config_service)

  add_executable(test_git_workflow_service tests/core/test_git_workflow_service.cpp)
  target_link_libraries(test_git_workflow_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_workflow_service test_git_workflow_service)

  add_executable(test_git_patch_email_service tests/core/test_git_patch_email_service.cpp)
  target_link_libraries(test_git_patch_email_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_patch_email_service test_git_patch_email_service)

  add_executable(test_git_admin_service tests/core/test_git_admin_service.cpp)
  target_link_libraries(test_git_admin_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_admin_service test_git_admin_service)

  add_executable(test_git_plumbing_service tests/core/test_git_plumbing_service.cpp)
  target_link_libraries(test_git_plumbing_service PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_plumbing_service test_git_plumbing_service)

  add_executable(test_git_commit_graph tests/core/test_git_commit_graph.cpp)
  target_link_libraries(test_git_commit_graph PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_commit_graph test_git_commit_graph)

  add_executable(test_git_dock_ui tests/ui/test_git_dock_ui.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_git_dock_ui PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_dock_ui test_git_dock_ui)

  add_executable(test_git_diff_and_conflicts tests/ui/test_git_diff_and_conflicts.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_git_diff_and_conflicts PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_git_diff_and_conflicts test_git_diff_and_conflicts)

  add_executable(test_git_detachable_panes tests/ui/test_git_detachable_panes.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_git_detachable_panes PRIVATE gridlock_ui gridlock_plugins gridlock_core Qt6::Test)
  if(TARGET gridlock_lua)
    target_compile_definitions(test_git_detachable_panes PRIVATE
      GRIDLOCK_LUA_PLUGIN_SO="$<TARGET_FILE:gridlock_lua>"
    )
    add_dependencies(test_git_detachable_panes gridlock_lua)
  endif()
  gridlock_register_offscreen_test(test_git_detachable_panes test_git_detachable_panes)

  add_executable(test_refactor_validator tests/core/test_refactor_validator.cpp)
  target_link_libraries(test_refactor_validator PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_validator test_refactor_validator)

  add_executable(test_structural_ast_refactor_core tests/core/test_structural_ast_refactor_core.cpp)
  target_link_libraries(test_structural_ast_refactor_core PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_structural_ast_refactor_core test_structural_ast_refactor_core)

  add_executable(test_rust_refactor_engine tests/core/test_rust_refactor_engine.cpp)
  target_link_libraries(test_rust_refactor_engine PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_rust_refactor_engine test_rust_refactor_engine)

  add_executable(test_zig_refactor_engine tests/core/test_zig_refactor_engine.cpp)
  target_link_libraries(test_zig_refactor_engine PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_zig_refactor_engine test_zig_refactor_engine)

  add_executable(test_clangd_gpu_sdk_gating tests/core/test_clangd_gpu_sdk_gating.cpp)
  target_link_libraries(test_clangd_gpu_sdk_gating PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_clangd_gpu_sdk_gating test_clangd_gpu_sdk_gating)

  add_executable(test_odin_refactor_engine tests/core/test_odin_refactor_engine.cpp)
  target_link_libraries(test_odin_refactor_engine PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_odin_refactor_engine test_odin_refactor_engine)

  add_executable(test_asm_refactor_engine tests/core/test_asm_refactor_engine.cpp)
  target_link_libraries(test_asm_refactor_engine PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_asm_refactor_engine test_asm_refactor_engine)

  add_executable(test_asm_refactor_gates tests/core/test_asm_refactor_gates.cpp)
  target_link_libraries(test_asm_refactor_gates PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_asm_refactor_gates test_asm_refactor_gates)

  add_executable(test_refactor_registry tests/core/test_refactor_registry.cpp)
  target_link_libraries(test_refactor_registry PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_registry test_refactor_registry)

  add_executable(test_refactor_languages tests/core/test_refactor_languages.cpp)
  target_link_libraries(test_refactor_languages PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_languages test_refactor_languages)

  add_executable(test_lsp_refactor_adapter tests/core/test_lsp_refactor_adapter.cpp)
  target_link_libraries(test_lsp_refactor_adapter PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_lsp_refactor_adapter test_lsp_refactor_adapter)

  add_executable(test_extract_refactor_engine tests/core/test_extract_refactor_engine.cpp)
  target_link_libraries(test_extract_refactor_engine PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_extract_refactor_engine test_extract_refactor_engine)

  add_executable(test_constructor_generator tests/core/test_constructor_generator.cpp)
  target_link_libraries(test_constructor_generator PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_constructor_generator test_constructor_generator)

  add_executable(test_special_members_generator tests/core/test_special_members_generator.cpp)
  target_link_libraries(test_special_members_generator PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_special_members_generator test_special_members_generator)

  add_executable(test_comparison_operator_generator tests/core/test_comparison_operator_generator.cpp)
  target_link_libraries(test_comparison_operator_generator PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_comparison_operator_generator test_comparison_operator_generator)

  add_executable(test_header_source_mover tests/core/test_header_source_mover.cpp)
  target_link_libraries(test_header_source_mover PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_header_source_mover test_header_source_mover)

  add_executable(test_refactor_editor_integration tests/ui/test_refactor_editor_integration.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_refactor_editor_integration PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_editor_integration test_refactor_editor_integration)

  add_executable(test_refactor_dialogs tests/ui/test_refactor_dialogs.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_refactor_dialogs PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_dialogs test_refactor_dialogs)

  add_executable(test_refactor_e2e tests/ui/test_refactor_e2e.cpp ${GRIDLOCK_QRC_FILES})
  target_link_libraries(test_refactor_e2e PRIVATE gridlock_ui gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_refactor_e2e test_refactor_e2e)

  add_executable(test_execution_control_core tests/core/test_execution_control_core.cpp)
  target_link_libraries(test_execution_control_core PRIVATE gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_execution_control_core test_execution_control_core)

  add_executable(test_dap_eventpoints_and_checkpoints tests/core/test_dap_eventpoints_and_checkpoints.cpp)
  target_link_libraries(test_dap_eventpoints_and_checkpoints PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_dap_eventpoints_and_checkpoints test_dap_eventpoints_and_checkpoints)

  add_executable(test_register_simd_and_mpir tests/core/test_register_simd_and_mpir.cpp)
  target_link_libraries(test_register_simd_and_mpir PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_register_simd_and_mpir test_register_simd_and_mpir)

  add_executable(test_elf_assembly_variables tests/core/test_elf_assembly_variables.cpp)
  target_link_libraries(test_elf_assembly_variables PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_elf_assembly_variables test_elf_assembly_variables)

  add_executable(test_process_runner tests/core/test_process_runner.cpp)
  target_link_libraries(test_process_runner PRIVATE gridlock_core gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_process_runner test_process_runner)

  add_executable(test_build_system_registry tests/core/test_build_system_registry.cpp)
  target_link_libraries(test_build_system_registry PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_build_system_registry test_build_system_registry)

  add_executable(test_extra_core_build_providers tests/core/test_extra_core_build_providers.cpp)
  target_link_libraries(test_extra_core_build_providers PRIVATE gridlock_core Qt6::Test)
  gridlock_register_offscreen_test(test_extra_core_build_providers test_extra_core_build_providers)

  add_executable(test_backend_coordinator_polymorphism
    tests/core/test_backend_coordinator_polymorphism.cpp
    tests/support/FakeBackendCoordinator.cpp
    tests/support/FakeBackendCoordinator.hpp
  )
  target_include_directories(test_backend_coordinator_polymorphism PRIVATE ${CMAKE_SOURCE_DIR}/tests)
  target_link_libraries(test_backend_coordinator_polymorphism PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_backend_coordinator_polymorphism test_backend_coordinator_polymorphism)

  add_executable(test_cleanup_wiring
    tests/core/test_cleanup_wiring.cpp
    tests/support/FakeBackendCoordinator.cpp
    tests/support/FakeBackendCoordinator.hpp
  )
  target_include_directories(test_cleanup_wiring PRIVATE ${CMAKE_SOURCE_DIR}/tests)
  target_link_libraries(test_cleanup_wiring PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_cleanup_wiring test_cleanup_wiring)

  add_executable(test_fp_diagnostics tests/core/test_fp_diagnostics.cpp)
  target_link_libraries(test_fp_diagnostics PRIVATE gridlock_ui gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(test_fp_diagnostics test_fp_diagnostics)

  add_executable(test_fortran_toolchain tests/core/test_fortran_toolchain.cpp)
  target_compile_definitions(test_fortran_toolchain PRIVATE
    GRIDLOCK_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
  )
  target_link_libraries(test_fortran_toolchain PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_fortran_toolchain test_fortran_toolchain)

  add_executable(test_hardware_topology tests/core/test_hardware_topology.cpp)
  target_link_libraries(test_hardware_topology PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_hardware_topology test_hardware_topology)

  add_executable(gridlock_concurrency_and_marshaling_tests tests/core/test_concurrency_and_marshaling.cpp)
  target_link_libraries(gridlock_concurrency_and_marshaling_tests PRIVATE gridlock_ui gridlock_plugins gridlock_hpc Qt6::Test)
  gridlock_register_offscreen_test(concurrency_and_marshaling_tests gridlock_concurrency_and_marshaling_tests)

  add_executable(gridlock_editor_vim_correctness_tests tests/ui/test_editor_vim_correctness.cpp)
  target_link_libraries(gridlock_editor_vim_correctness_tests PRIVATE gridlock_ui gridlock_plugins Qt6::Test)
  gridlock_register_offscreen_test(editor_vim_correctness_tests gridlock_editor_vim_correctness_tests)

  add_executable(test_shell_syntax_highlighting tests/core/test_shell_syntax_highlighting.cpp)
  target_link_libraries(test_shell_syntax_highlighting PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_shell_syntax_highlighting test_shell_syntax_highlighting)

  add_executable(test_makefile_syntax_highlighting tests/core/test_makefile_syntax_highlighting.cpp)
  target_link_libraries(test_makefile_syntax_highlighting PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_makefile_syntax_highlighting test_makefile_syntax_highlighting)

  add_executable(test_org_mode_core
    tests/core/test_org_mode_core.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_org_mode_core PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_org_mode_core test_org_mode_core)

  add_executable(test_org_mode_actions
    tests/core/test_org_mode_actions.cpp
    ${GRIDLOCK_QRC_FILES}
  )
  target_link_libraries(test_org_mode_actions PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_org_mode_actions test_org_mode_actions)

  add_executable(test_makefile_refactor_engine tests/core/test_makefile_refactor_engine.cpp)
  target_link_libraries(test_makefile_refactor_engine PRIVATE gridlock_editor_services Qt6::Test)
  gridlock_register_offscreen_test(test_makefile_refactor_engine test_makefile_refactor_engine)

  add_executable(test_cuda_hip_syntax_highlighting tests/core/test_cuda_hip_syntax_highlighting.cpp)
  target_link_libraries(test_cuda_hip_syntax_highlighting PRIVATE gridlock_ui Qt6::Test)
  gridlock_register_offscreen_test(test_cuda_hip_syntax_highlighting test_cuda_hip_syntax_highlighting)
endif()

message(STATUS "GridLock ${PROJECT_VERSION} (CMake) summary:")
message(STATUS "  Terminal backend    : HAVE_QTERMWIDGET6=${HAVE_QTERMWIDGET6}")
message(STATUS "  Disassembly backend : HAVE_CAPSTONE=${HAVE_CAPSTONE}")
message(STATUS "  DWARF backend       : HAVE_LIBDW=${HAVE_LIBDW}")
message(STATUS "  Syntax engine       : HAVE_TREESITTER=${HAVE_TREESITTER}")
message(STATUS "  Lua plugin host     : ${GRIDLOCK_LUA_PROVIDER} (HAVE_LUA=${HAVE_LUA})")
message(STATUS "  PMPI sidecar        : HAVE_PMPI_SIDECAR=${HAVE_PMPI_SIDECAR}")
message(STATUS "  Qt6::Svg / Qt6::Sql : ${HAVE_QT6_SVG} / ${HAVE_QT6_SQL}")
message(STATUS "  Internal libraries  : ${GRIDLOCK_INTERNAL_LIB_TYPE} (debug compress: ${GRIDLOCK_DEBUG_COMPRESS_FLAGS})")
message(STATUS "  CTest suites        : ${GRIDLOCK_BUILD_TESTS} (Qt6::Test=${HAVE_QT6_TEST})")
