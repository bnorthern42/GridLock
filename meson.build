project('GridLock', 'cpp', 'c',
  version : '0.18.1',
  meson_version : '>= 1.3.0',
  default_options : ['warning_level=3', 'cpp_std=c++23'],
  subproject_dir : 'external')

cpp_compiler = meson.get_compiler('cpp')
add_project_arguments(
  ['-DGRIDLOCK_BUILDING_HOST', '-Wall', '-Wextra', '-Wpedantic', '-Wunused-variable', '-Wunused-parameter'] +
  cpp_compiler.get_supported_arguments('-Wno-sfinae-incomplete', '-Wno-c++26-extensions'),
  language: 'cpp',
)

# Dependencies
qt6 = import('qt6')
qt6_core_dep = dependency('qt6', modules: ['Core', 'Widgets', 'Gui', 'Network', 'Concurrent'])
qt6_svg_dep = dependency('qt6', modules: ['Svg'], required: get_option('svg'))
have_qt6_svg = qt6_svg_dep.found()
if have_qt6_svg
  add_project_arguments('-DGRIDLOCK_HAS_QT_SVG=1', language: 'cpp')
endif
qt6_sql_dep = dependency('qt6', modules: ['Sql'], required: get_option('sql'))
have_qt6_sql = qt6_sql_dep.found()
if have_qt6_sql
  add_project_arguments('-DGRIDLOCK_HAS_QT_SQL=1', language: 'cpp')
endif
qt6_app_deps = [qt6_core_dep] + (have_qt6_svg ? [qt6_svg_dep] : []) + (have_qt6_sql ? [qt6_sql_dep] : [])
qt6_test_dep = dependency('qt6', modules: ['Test'], required: false)
tomlplusplus_dep = dependency('tomlplusplus', fallback: ['tomlplusplus', 'tomlplusplus_dep'])
qterm_opt = get_option('qtermwidget')
qtermwidget_deps = []
have_qtermwidget6 = false
if not qterm_opt.disabled()
  qtermwidget_dep = dependency('qtermwidget6', required: false)
  if not qtermwidget_dep.found()
    qtermwidget_dep = dependency('qtermwidget-qt6', required: qterm_opt)
  endif
  if qtermwidget_dep.found()
    qtermwidget_deps = [qtermwidget_dep]
    have_qtermwidget6 = true
  endif
endif
add_project_arguments(have_qtermwidget6 ? '-DHAVE_QTERMWIDGET6=1' : '-DHAVE_QTERMWIDGET6=0', language: 'cpp')
capstone_opt = get_option('capstone')
capstone_deps = []
have_capstone = false
if not capstone_opt.disabled()
  capstone_dep = dependency('capstone', required: false)
  if not capstone_dep.found()
    cmake_mod = import('cmake')
    cs_opts = cmake_mod.subproject_options()
    cs_opts.add_cmake_defines({
      'BUILD_SHARED_LIBS': 'OFF',
      'BUILD_STATIC_LIBS': 'ON',
      'CAPSTONE_BUILD_TESTS': 'OFF',
      'CAPSTONE_BUILD_CSTOOL': 'OFF',
      'CAPSTONE_BUILD_CSTEST': 'OFF',
      'CAPSTONE_INSTALL': 'OFF',
      'CAPSTONE_ARCHITECTURE_DEFAULT': 'OFF',
      'CAPSTONE_X86_SUPPORT': 'ON',
      'CAPSTONE_ARM64_SUPPORT': 'ON',
      'CMAKE_C_FLAGS': '-w',
    })
    cs_opts.set_override_option('warning_level', '0')
    cs_opts.append_compile_args('c', ['-w'])
    cs_subproj = cmake_mod.subproject('capstone', options: cs_opts, required: capstone_opt)
    if cs_subproj.found()
      capstone_dep = cs_subproj.dependency('capstone_static')
    endif
  endif
  if capstone_dep.found()
    capstone_deps = [capstone_dep]
    have_capstone = true
  endif
endif
add_project_arguments(have_capstone ? '-DGRIDLOCK_HAS_CAPSTONE=1' : '-DGRIDLOCK_HAS_CAPSTONE=0', language: 'cpp')
libdw_opt = get_option('libdw')
libdw_deps = []
have_libdw = false
if not libdw_opt.disabled()
  libdw_dep = dependency('libdw', required: libdw_opt)
  if libdw_dep.found()
    libdw_deps = [libdw_dep]
    have_libdw = true
  endif
endif
add_project_arguments(have_libdw ? '-DGRIDLOCK_HAS_LIBDW=1' : '-DGRIDLOCK_HAS_LIBDW=0', language: 'cpp')
hwloc_dep = dependency('hwloc', required: false)
have_hwloc = hwloc_dep.found()
hwloc_deps = have_hwloc ? [hwloc_dep] : []
add_project_arguments(have_hwloc ? '-DGRIDLOCK_HAS_HWLOC=1' : '-DGRIDLOCK_HAS_HWLOC=0', language: 'cpp')
treesitter_opt = get_option('treesitter')
treesitter_deps = []
have_treesitter = false
if not treesitter_opt.disabled()
  treesitter_dep = dependency('tree-sitter', required : treesitter_opt)
  if treesitter_dep.found()
    treesitter_deps = [treesitter_dep]
    have_treesitter = true
  endif
endif
add_project_arguments(have_treesitter ? '-DGRIDLOCK_HAS_TREESITTER=1' : '-DGRIDLOCK_HAS_TREESITTER=0', language: 'cpp')
lua_opt = get_option('lua')
lua_dep = dependency('', required: false)
have_lua = false
lua_provider_name = 'disabled'
if not lua_opt.disabled()
  lua_dep = dependency('luajit', required: false)
  if lua_dep.found()
    lua_provider_name = 'LuaJIT'
  else
    foreach cand : ['lua-5.4', 'lua5.4', 'lua']
      if not lua_dep.found()
        lua_dep = dependency(cand, required: false)
        if lua_dep.found()
          lua_provider_name = cand
        endif
      endif
    endforeach
  endif
  if lua_dep.found()
    have_lua = true
  elif lua_opt.enabled()
    error('Lua scripting bridge requested (-Dlua=enabled), but neither luajit nor lua-5.4/lua was found via pkg-config')
  endif
endif
add_project_arguments(have_lua ? '-DGRIDLOCK_HAS_LUA=1' : '-DGRIDLOCK_HAS_LUA=0', language: 'cpp')
have_plugin_playground = get_option('plugin_playground')
if have_plugin_playground
  playground_proj_args = [
    '-DGRIDLOCK_ENABLE_PLUGIN_PLAYGROUND=1',
    '-DGRIDLOCK_PLAYGROUND_INCLUDE_DIR="' + meson.current_source_dir() + '/include"',
  ]
  if have_lua
    playground_proj_args += ['-DGRIDLOCK_PLAYGROUND_LUA_SO="' + meson.current_build_dir() + '/plugins/gridlock_lua/libgridlock_lua.so"']
  endif
  add_project_arguments(playground_proj_args, language: 'cpp')
endif
summary({
  'Terminal backend': have_qtermwidget6 ? 'qtermwidget6 (PTY)' : 'Qt6 built-in fallback',
  'Disassembly backend': have_capstone ? 'Capstone (x86_64/AArch64) + objdump fallback' : 'objdump fallback',
  'DWARF backend': have_libdw ? 'elfutils libdw (DWARF 4/5) + objdump/GDB fallback' : 'objdump/GDB fallback',
  'Topology backend': have_hwloc ? 'libhwloc + Linux sysfs/proc fallback' : 'Linux sysfs/proc native probe',
  'Syntax engine': have_treesitter ? 'tree-sitter + lexical fallback' : 'built-in lexical fallback',
  'Lua plugin host': have_lua ? 'enabled (' + lua_provider_name + ', optional Tier-2 plugin)' : 'disabled',
  'Plugin Playground': have_plugin_playground,
  'Qt6::Svg export': have_qt6_svg,
  'Qt6::Sql docsets': have_qt6_sql,
  'Qt6::Test suites': qt6_test_dep.found(),
}, section: 'Features')
acss_dep = dependency('QtAdvancedStylesheets', method: 'cmake', modules: 'QtAdvancedStylesheets::qtadvancedcss', required: false)
if not acss_dep.found()
  cpp = meson.get_compiler('cpp')
  acss_lib = cpp.find_library('qtadvancedcss', dirs: [meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib'])
  acss_dep = declare_dependency(
    dependencies: acss_lib,
    compile_args: ['-isystem', meson.current_source_dir() / 'external/Qt-Advanced-Stylesheets/src'])
endif

# Version generation
conf_data = configuration_data()
conf_data.set('GRIDLOCK_VERSION', meson.project_version())
configure_file(input : 'src/core/VersionConfig.hpp.in',
               output : 'VersionConfig.hpp',
               configuration : conf_data)

if have_lua
  subdir('plugins/gridlock_lua')
endif
subdir('plugins/examples')

# Include directories
inc = include_directories('src', 'include')

# Vendored Kitpp logging & systems utilities
kitpp_lib = static_library('kitpp',
  ['third_party/kitpp/src/kitpp.cpp'],
  include_directories : include_directories('third_party/kitpp/include'),
  override_options : ['warning_level=0'],
  cpp_args : ['-w'],
)

kitpp_dep = declare_dependency(
  link_with : kitpp_lib,
  include_directories : include_directories('third_party/kitpp/include', is_system: true),
)

# Optional lightweight PMPI shared-memory queue/request sidecar (`libgridlock_pmpi.so`)
c_compiler = meson.get_compiler('c')
mpi_c_dep = dependency('mpi', language: 'c', required: false)
if not mpi_c_dep.found()
  mpi_c_dep = dependency('ompi-c', required: false)
endif
if not mpi_c_dep.found()
  mpi_c_dep = dependency('mpich', required: false)
endif
have_pmpi_sidecar = mpi_c_dep.found()
pmpi_build_cpp_args = []
if have_pmpi_sidecar
  c_dl_dep = c_compiler.find_library('dl', required: false)
  c_rt_dep = c_compiler.find_library('rt', required: false)
  c_threads_dep = dependency('threads', required: false)
  gridlock_pmpi_sidecar = shared_library('gridlock_pmpi',
    ['src/core/hpc/pmpi/gridlock_pmpi.c',
     'src/core/hpc/pmpi/gridlock_pmpi_types.c',
     'src/core/hpc/pmpi/gridlock_pmpi_rma.c',
     'src/core/hpc/pmpi/gridlock_pmpi_replay.c'],
    include_directories : inc,
    dependencies : [mpi_c_dep, c_dl_dep, c_rt_dep, c_threads_dep],
    c_args : ['-Wall', '-Wextra', '-Wpedantic', '-Werror'],
    build_by_default : true,
    install : true,
    install_dir : get_option('libdir') / 'gridlock',
  )
  pmpi_build_cpp_args = ['-DGRIDLOCK_PMPI_BUILD_SO="' + gridlock_pmpi_sidecar.full_path() + '"']
endif

# Lightweight LD_PRELOAD pthread lifecycle & lock contention sidecar (`libgridlock_pthread.so`)
have_pthread_sidecar = host_machine.system() == 'linux'
pthread_build_cpp_args = []
if have_pthread_sidecar
  pt_dl_dep = c_compiler.find_library('dl', required: false)
  pt_threads_dep = dependency('threads', required: true)
  gridlock_pthread_sidecar = shared_library('gridlock_pthread',
    ['src/core/hpc/threads/gridlock_pthread.c'],
    include_directories : inc,
    dependencies : [pt_dl_dep, pt_threads_dep],
    c_args : ['-Wall', '-Wextra', '-Wpedantic', '-Werror'],
    build_by_default : true,
    install : true,
    install_dir : get_option('libdir') / 'gridlock',
  )
  pthread_build_cpp_args = ['-DGRIDLOCK_PTHREAD_BUILD_SO="' + gridlock_pthread_sidecar.full_path() + '"']
endif

# ---------------------------------------------------------------------------
# Layered internal static libraries (compiled and MOC'd once, shared across
# the gridlock binary and all test suites)
# ---------------------------------------------------------------------------

# 0. Headless Qt-free C++23 Editor Core (`src/core/editor/`)
editor_core_src_files = [
  'src/core/editor/PieceTable.cpp',
  'src/core/editor/SelectionSet.cpp',
  'src/core/editor/AnchorStore.cpp',
  'src/core/editor/EditHistory.cpp',
  'src/core/editor/FoldRangeEngine.cpp',
  'src/core/editor/FoldTree.cpp',
  'src/core/editor/BufferEngine.cpp',
  'src/core/editor/AstOutline.cpp',
  'src/core/editor/StickyScopeResolver.cpp',
  'src/core/editor/VimMotionEngine.cpp',
  'src/core/editor/VimTextObjectResolver.cpp',
  'src/core/editor/SnippetEngine.cpp',
  'src/core/editor/CursorJumpHistory.cpp',
]

gridlock_editor_core_lib = static_library('gridlock_editor_core',
  editor_core_src_files,
  include_directories : inc,
)

gridlock_editor_core_dep = declare_dependency(
  link_with : gridlock_editor_core_lib,
  include_directories : inc,
)

test_editor_core = executable('test_editor_core',
  ['tests/core/test_editor_core.cpp'],
  include_directories : inc,
  dependencies : [gridlock_editor_core_dep],
  build_by_default : false,
)
test('test_editor_core', test_editor_core)

# 1. Core library: configuration, sessions, shortcuts, docsets, themes, CLI, ELF, LSP
core_src_files = [
  'src/core/Version.cpp',
  'src/core/editor/SnippetRegistry.cpp',
  'src/core/editor/SnippetRegistryToml.cpp',
  'src/core/editor/SnippetPackImporter.cpp',
  'src/core/editor/SnippetPackTreeFetcher.cpp',
  'src/core/input/KeyChordTrie.cpp',
  'src/core/keybindings/KeyStroke.cpp',
  'src/core/keybindings/KeyBindingTrie.cpp',
  'src/core/keybindings/KeyBindingSerializer.cpp',
  'src/core/keybindings/KeyBindingManager.cpp',
  'src/core/git/GitCommandSafety.cpp',
  'src/core/process/TrustedProcessRunner.cpp',
  'src/core/git/GitGutterWorker.cpp',
  'src/core/git/GitNotesService.cpp',
  'src/core/git/GitPowerOpsService.cpp',
  'src/core/git/GitSetupConfigService.cpp',
  'src/core/git/GitWorkflowService.cpp',
  'src/core/git/GitWorkflowRemotesTags.cpp',
  'src/core/git/GitPatchEmailService.cpp',
  'src/core/git/GitAdminService.cpp',
  'src/core/git/GitPlumbingService.cpp',
  'src/core/git/GitCommitGraph.cpp',
  'src/core/git/GitConflictResolver.cpp',
  'src/core/git/GitRepoLocator.cpp',
  'src/core/git/GitPowerOpsHistoryExtras.cpp',
  'src/core/FileColorHighlightService.cpp',
  'src/core/refactor/RefactorValidator.cpp',
  'src/core/refactor/RefactorRegistry.cpp',
  'src/core/refactor/RefactorService.cpp',
  'src/core/refactor/LspRefactorAdapter.cpp',
  'src/core/refactor/ExtractRefactorEngine.cpp',
  'src/core/refactor/ExtractRefactorSyntax.cpp',
  'src/core/refactor/ConstructorGenerator.cpp',
  'src/core/refactor/SpecialMembersGenerator.cpp',
  'src/core/refactor/ComparisonOperatorGenerator.cpp',
  'src/core/refactor/HeaderSourceMover.cpp',
  'src/core/refactor/HeaderSourceSyntax.cpp',
  'src/core/refactor/WorkspaceEditTransaction.cpp',
  'src/core/refactor/ast/SyntaxSpan.cpp',
  'src/core/refactor/ast/AstTextUtils.cpp',
  'src/core/refactor/ast/AstArena.cpp',
  'src/core/refactor/ast/ScopeGraph.cpp',
  'src/core/refactor/ast/InlineSafetyAnalyzer.cpp',
  'src/core/refactor/ast/PatchSet.cpp',
  'src/core/refactor/ast/CodeFormatHelpers.cpp',
  'src/core/refactor/rust/RustParser.cpp',
  'src/core/refactor/rust/RustParserBodies.cpp',
  'src/core/refactor/rust/RustRenameAndVarRefactors.cpp',
  'src/core/refactor/rust/RustExtractAndInlineRefactors.cpp',
  'src/core/refactor/rust/RustSignatureAndMove.cpp',
  'src/core/refactor/rust/RustImportsAndVisibility.cpp',
  'src/core/refactor/rust/RustControlFlowAndIdioms.cpp',
  'src/core/refactor/rust/RustRefactorProvider.cpp',
  'src/core/refactor/zig/ZigParser.cpp',
  'src/core/refactor/zig/ZigParserBodies.cpp',
  'src/core/refactor/zig/ZigRenameAndVarRefactors.cpp',
  'src/core/refactor/zig/ZigExtractAndInlineRefactors.cpp',
  'src/core/refactor/zig/ZigSignatureAndMove.cpp',
  'src/core/refactor/zig/ZigImportsAndControlFlow.cpp',
  'src/core/refactor/zig/ZigIdiomsAndGenerators.cpp',
  'src/core/refactor/zig/ZigRefactorProvider.cpp',
  'src/core/refactor/makefile/MakefileParser.cpp',
  'src/core/org/OrgDocumentParser.cpp',
  'src/core/org/OrgActions.cpp',
  'src/core/refactor/makefile/MakefileCoreRefactors.cpp',
  'src/core/refactor/makefile/MakefileStructuralRefactors.cpp',
  'src/core/refactor/makefile/MakefileRefactorProvider.cpp',
  'src/core/refactor/odin/OdinParser.cpp',
  'src/core/refactor/odin/OdinParserBodies.cpp',
  'src/core/refactor/odin/OdinRenameAndVarRefactors.cpp',
  'src/core/refactor/odin/OdinExtractAndInlineRefactors.cpp',
  'src/core/refactor/odin/OdinSignatureAndMove.cpp',
  'src/core/refactor/odin/OdinImportsAndControlFlow.cpp',
  'src/core/refactor/odin/OdinIdiomsAndGenerators.cpp',
  'src/core/refactor/odin/OdinRefactorProvider.cpp',
  'src/core/refactor/asm/AsmLexer.cpp',
  'src/core/refactor/asm/AsmParser.cpp',
  'src/core/refactor/asm/AsmParserOperands.cpp',
  'src/core/refactor/asm/AsmDialectProfile.cpp',
  'src/core/refactor/asm/AsmProfilesX86.cpp',
  'src/core/refactor/asm/AsmProfilesArm.cpp',
  'src/core/refactor/asm/AsmIsaTables.cpp',
  'src/core/refactor/asm/AsmCfgLiveness.cpp',
  'src/core/refactor/asm/AsmRefactorRenameData.cpp',
  'src/core/refactor/asm/AsmRefactorDataAndMove.cpp',
  'src/core/refactor/asm/AsmRefactorControlAbi.cpp',
  'src/core/refactor/asm/AsmRefactorAbiAndMacros.cpp',
  'src/core/refactor/asm/AsmRefactorSyntaxAndFormat.cpp',
  'src/core/refactor/languages/LineCommentAction.cpp',
  'src/core/refactor/languages/BlockCommentAction.cpp',
  'src/core/refactor/languages/ScopedRefactorAction.cpp',
  'src/core/refactor/languages/CppGeneratorActions.cpp',
  'src/core/refactor/languages/CRefactorProvider.cpp',
  'src/core/refactor/languages/CppRefactorProvider.cpp',
  'src/core/refactor/languages/FortranRefactorProvider.cpp',
  'src/core/refactor/languages/ShellRefactorProvider.cpp',
  'src/core/refactor/languages/AsmRefactorActions.cpp',
  'src/core/refactor/languages/AsmRefactorProvider.cpp',
  'src/core/refactor/languages/BuiltinRefactorProviders.cpp',
  'src/core/managers/ConfigAutoReloader.cpp',
  'src/core/managers/ConfigManager.cpp',
  'src/core/managers/ConfigManagerPreferences.cpp',
  'src/core/managers/ConfigManagerToml.cpp',
  'src/core/managers/ConfigManagerTomlAccessors.cpp',
  'src/core/managers/ConfigManagerState.cpp',
  'src/core/managers/ConfigManagerTreeSitter.cpp',
  'src/core/managers/ConfigManagerTomlTools.cpp',
  'src/core/managers/ConfigManagerLayoutProfiles.cpp',
  'src/core/managers/ConfigManagerWorkspace.cpp',
  'src/core/execution/ContainerExecutionTarget.cpp',
  'src/core/execution/ExecutionTargetRegistry.cpp',
  'src/core/execution/ExecutionTargetSecurity.cpp',
  'src/core/execution/LocalExecutionTarget.cpp',
  'src/core/execution/LxdLxcExecutionTarget.cpp',
  'src/core/execution/RemoteExecutionTarget.cpp',
  'src/core/managers/LaunchConfigManager.cpp',
  'src/core/managers/LaunchConfigParallel.cpp',
  'src/core/managers/LaunchConfigTemplates.cpp',
  'src/core/managers/SessionManager.cpp',
  'src/core/managers/ShortcutManager.cpp',
  'src/core/managers/DocsetManager.cpp',
  'src/core/managers/DocsetManagerIndex.cpp',
  'src/core/docs/TldrProvider.cpp',
  'src/core/text/AnsiColorParser.cpp',
  'src/core/utils/CliParser.cpp',
  'src/core/utils/SafeFileLoader.cpp',
  'src/core/utils/BufferRecoveryJournal.cpp',
  'src/core/utils/WorkspaceSecurityGuard.cpp',
  'src/core/binary/CapstoneDecoder.cpp',
  'src/core/binary/ElfBinaryInspector.cpp',
  'src/core/binary/ElfBinaryParser.cpp',
  'src/core/hpc/dwarf/LibdwDwarfReader.cpp',
  'src/core/utils/SearchEverywhereEngine.cpp',
  'src/core/utils/SourceCodeFoldEngine.cpp',
  'src/core/utils/SourceFileDialogFilters.cpp',
  'src/core/utils/SourcePathMapper.cpp',
  'src/core/utils/WorkspaceGitBranchProbe.cpp',
  'src/core/utils/WorkspaceReplaceEngine.cpp',
  'src/core/lsp/ClangdConfigGenerator.cpp',
  'src/core/lsp/ClangdLspClient.cpp',
  'src/core/lsp/ClangdLspClientLifecycle.cpp',
  'src/core/lsp/ClangdLspRequests.cpp',
  'src/core/lsp/ClangdLspCodeActions.cpp',
  'src/core/lsp/ClangdLspSemanticTokens.cpp',
  'src/core/lsp/FortlsLspClient.cpp',
  'src/core/lsp/FortlsLspRequests.cpp',
  'src/core/lsp/FortlsLspCodeActions.cpp',
  'src/core/lsp/LspClientRegistry.cpp',
  'src/core/lsp/PolyglotLspClient.cpp',
  'src/core/lsp/PolyglotLspRequests.cpp',
  'src/core/lsp/ClangdLspNavigation.cpp',
  'src/core/lsp/ClangdLspWorkspaceSync.cpp',
  'src/core/lsp/GpuSdkDetector.cpp',
  'src/core/lsp/LspInlayHintTypes.cpp',
  'src/core/lsp/LspHierarchyTypes.cpp',
  'src/core/lsp/LspSemanticTokenTypes.cpp',
  'src/core/lsp/LspSignatureHelpTypes.cpp',
  'src/core/lsp/WorkspaceEditApplier.cpp',
  'src/core/lsp/WorkspaceEditResourceOps.cpp',
  'src/core/lsp/WorkspaceEditParser.cpp',
  'src/core/project/BuildProfileManager.cpp',
  'src/core/project/providers/ProjectFileSnapshot.cpp',
  'src/core/project/providers/MesonCMakeBuildProviders.cpp',
  'src/core/project/providers/BazelBuildProvider.cpp',
  'src/core/project/providers/MakeAutotoolsBuildProviders.cpp',
  'src/core/project/providers/SingleFileMpiBuildProvider.cpp',
  'src/core/project/providers/EcosystemBuildProviders.cpp',
  'src/core/project/providers/GenericScriptBuildProvider.cpp',
  'src/core/project/providers/CargoBuildProvider.cpp',
  'src/core/project/providers/OdinBuildProvider.cpp',
  'src/core/project/providers/ZigBuildProvider.cpp',
  'src/core/project/providers/BuildSystemRegistry.cpp',
  'src/core/project/ProjectBuildFileResolver.cpp',
  'src/core/project/MakeAutotoolsDetector.cpp',
  'src/core/project/MakeAutotoolsRunner.cpp',
  'src/core/project/ToolchainProjectDetector.cpp',
  'src/core/project/ToolchainWorkspaceSettings.cpp',
  'src/core/project/ZigZonParser.cpp',
  'src/core/project/ToolchainOutputParsers.cpp',
  'src/core/project/ToolchainRunnerCommon.cpp',
  'src/core/project/CargoBuildRunner.cpp',
  'src/core/project/OdinBuildRunner.cpp',
  'src/core/project/ZigBuildRunner.cpp',
  'src/core/project/CompilerDiagnosticParser.cpp',
  'src/core/project/CustomProjectTemplateLoader.cpp',
  'src/core/project/ProjectScaffolder.cpp',
  'src/core/project/ProjectScaffolderCatalog.cpp',
  'src/core/project/ProjectScaffolderRunEnvTemplates.cpp',
  'src/core/project/ProjectScaffolderTemplates.cpp',
  'src/core/project/ProjectScaffolderToolchainTemplates.cpp',
  'src/core/hpc/system/CaliperEnv.cpp',
  'src/core/hpc/analysis/CaliperQueryParser.cpp',
  'src/core/hpc/analysis/CaliperQueryRunner.cpp',
  'src/core/config/InitLuaLoader.cpp',
  'src/core/config/InitLuaSettings.cpp',
  'src/core/plugins/PluginIdeBridgeStores.cpp',
  'src/core/plugins/PluginLanguagePackStores.cpp',
]

core_moc_headers = [
  'src/core/editor/SnippetRegistry.hpp',
  'src/core/editor/SnippetPackImporter.hpp',
  'src/core/managers/ShortcutManager.hpp',
  'src/core/keybindings/KeyBindingManager.hpp',
  'src/core/managers/ConfigAutoReloader.hpp',
  'src/core/managers/DocsetManager.hpp',
  'src/core/managers/SessionManager.hpp',
  'src/core/lsp/ILspClient.hpp',
  'src/core/lsp/LspClientRegistry.hpp',
  'src/core/lsp/ClangdLspClient.hpp',
  'src/core/lsp/FortlsLspClient.hpp',
  'src/core/lsp/PolyglotLspClient.hpp',
  'src/core/utils/WorkspaceGitBranchProbe.hpp',
  'src/core/FileColorHighlightService.hpp',
  'src/core/git/GitNotesService.hpp',
  'src/core/git/GitPowerOpsService.hpp',
  'src/core/git/GitSetupConfigService.hpp',
  'src/core/git/GitWorkflowService.hpp',
  'src/core/git/GitPatchEmailService.hpp',
  'src/core/git/GitAdminService.hpp',
  'src/core/git/GitPlumbingService.hpp',
  'src/core/git/GitCommitGraph.hpp',
  'src/core/refactor/LspRefactorAdapter.hpp',
]

core_moc_files = qt6.compile_moc(
  headers : core_moc_headers,
  dependencies : qt6_app_deps,
)

core_deps = [gridlock_editor_core_dep, kitpp_dep] + qt6_app_deps + [tomlplusplus_dep] + capstone_deps + libdw_deps + (have_lua ? [lua_dep] : [])

gridlock_core_lib = static_library('gridlock_core',
  core_src_files,
  core_moc_files,
  include_directories : inc,
  dependencies : core_deps,
)

gridlock_core_dep = declare_dependency(
  link_with : gridlock_core_lib,
  include_directories : inc,
  dependencies : core_deps,
)

# 2. HPC library: GDB/MI, LLDB-DAP, Slurm, /proc scanner, memory readers, deadlock, commands, variable model
hpc_src_files = [
  'src/core/hpc/memory/NativeMemoryReader.cpp',
  'src/core/hpc/memory/MemoryBoundsValidator.cpp',
  'src/core/hpc/memory/MemoryExporter.cpp',
  'src/core/hpc/memory/MemoryDiffer.cpp',
  'src/core/hpc/gdb/GdbRankCoordinator.cpp',
  'src/core/hpc/gdb/GdbRankLaunch.cpp',
  'src/core/hpc/gdb/GdbMiParser.cpp',
  'src/core/hpc/gdb/GdbRankInspection.cpp',
  'src/core/hpc/gdb/GdbRankCommands.cpp',
  'src/core/hpc/gdb/GdbRankBreakpoints.cpp',
  'src/core/hpc/gdb/GdbRankMiRecords.cpp',
  'src/core/hpc/gdb/GdbRankSymbolicBreakpoints.cpp',
  'src/core/hpc/gdb/MiSanitizer.cpp',
  'src/core/hpc/dap/DapCoordinator.cpp',
  'src/core/hpc/dap/DapCoordinatorEvents.cpp',
  'src/core/hpc/dap/DapCoordinatorRequests.cpp',
  'src/core/hpc/analysis/DeadlockAnalyzer.cpp',
  'src/core/hpc/analysis/MpiCollectiveAnalyzer.cpp',
  'src/core/hpc/analysis/MpiQueueAnalyzer.cpp',
  'src/core/hpc/analysis/MpiCollectiveMatcher.cpp',
  'src/core/hpc/analysis/RegisterCatalog.cpp',
  'src/core/hpc/analysis/FortranArrayDescriptorResolver.cpp',
  'src/core/hpc/topology/HardwareTopologyProbe.cpp',
  'src/core/hpc/mpir/MpirMessageQueueAdapter.cpp',
  'src/core/hpc/analysis/MockHpcBackend.cpp',
  'src/core/hpc/analysis/ParallelStackTrie.cpp',
  'src/core/hpc/analysis/ProcSmapsCollector.cpp',
  'src/core/hpc/analysis/SysVAmd64AbiDecoder.cpp',
  'src/core/hpc/DebugStepModeController.cpp',
  'src/core/hpc/dwarf/DwarfStructLayoutAnalyzer.cpp',
  'src/core/hpc/openmp/OmpdInspector.cpp',
  'src/core/hpc/openmp/OmpdThreadFallback.cpp',
  'src/core/hpc/threads/DeadlockDetector.cpp',
  'src/core/hpc/threads/OsThreadTracker.cpp',
  'src/core/hpc/openmp/OmpdHierarchyTraversal.cpp',
  'src/core/hpc/openmp/LibgompFallbackInspector.cpp',
  'src/core/hpc/openmp/OmpConcurrencyAnalyzer.cpp',
  'src/core/hpc/openmp/ThreadAffinityProbe.cpp',
  'src/core/mpi/MpiCommunicatorRegistry.cpp',
  'src/core/mpi/MpiDatatypeRegistry.cpp',
  'src/core/mpi/MpiCollectiveValidator.cpp',
  'src/core/mpi/MpiRmaTracker.cpp',
  'src/core/mpi/MpiDeterministicReplay.cpp',
  'src/core/analyzers/HybridMpiOmpAnalyzer.cpp',
  'src/core/analyzers/FloatingPointDiagnostics.cpp',
  'src/core/hpc/system/ProcessScanner.cpp',
  'src/core/hpc/system/RemoteTargetConfig.cpp',
  'src/core/hpc/system/SlurmScriptBuilder.cpp',
  'src/core/hpc/system/TelemetryObfuscator.cpp',
  'src/core/hpc/system/LocalSlurmBackend.cpp',
  'src/core/commands/DebugCommands.cpp',
  'src/core/managers/BreakpointManager.cpp',
  'src/core/execution_control/BackendCapabilities.cpp',
  'src/core/execution_control/EventPointRegistry.cpp',
  'src/core/execution_control/EventPointSerializer.cpp',
  'src/core/execution_control/TriggerEvaluator.cpp',
  'src/core/execution_control/ActionPipeline.cpp',
  'src/core/execution_control/ActionPipelineLua.cpp',
  'src/core/execution_control/CheckpointManager.cpp',
  'src/core/execution_control/TimepointTracker.cpp',
  'src/core/models/AssemblyVariableProvider.cpp',
  'src/core/models/VariableTreeModel.cpp',
  'src/core/models/VariableTreeFormatting.cpp',
  'src/core/models/VariableTreeModelOmp.cpp',
  'src/cli/BatchReportExporter.cpp',
  'src/cli/BatchRunner.cpp',
  'src/cli/BatchRunnerExecution.cpp',
  'src/cli/BatchLuaSession.cpp',
  'src/cli/BatchLuaInspection.cpp',
  'src/cli/BatchLuaContextBindings.cpp',
  'src/cli/BatchLuaRunner.cpp',
  'src/core/mcp/McpPluginBridge.cpp',
  'src/core/mcp/McpToolRegistry.cpp',
  'src/core/mcp/McpBuiltinToolSchemas.cpp',
  'src/core/mcp/McpServerHost.cpp',
]

hpc_moc_headers = [
  'src/cli/BatchRunner.hpp',
  'src/cli/BatchLuaRunner.hpp',
  'src/core/mcp/McpPluginBridge.hpp',
  'src/core/mcp/McpToolRegistry.hpp',
  'src/core/mcp/McpServerHost.hpp',
  'src/core/hpc/IBackendCoordinator.hpp',
  'src/core/hpc/HpcBackend.hpp',
  'src/core/hpc/gdb/GdbRankCoordinator.hpp',
  'src/core/hpc/dap/DapCoordinator.hpp',
  'src/core/hpc/system/TelemetryObfuscator.hpp',
  'src/core/hpc/analysis/DeadlockAnalyzer.hpp',
  'src/core/hpc/analysis/MpiCollectiveAnalyzer.hpp',
  'src/core/hpc/analysis/MpiQueueAnalyzer.hpp',
  'src/core/mpi/MpiCommunicatorRegistry.hpp',
  'src/core/hpc/analysis/MockHpcBackend.hpp',
  'src/core/hpc/system/LocalSlurmBackend.hpp',
  'src/core/managers/BreakpointManager.hpp',
  'src/core/execution_control/EventPointRegistry.hpp',
  'src/core/execution_control/ActionPipeline.hpp',
  'src/core/execution_control/CheckpointManager.hpp',
  'src/core/execution_control/TimepointTracker.hpp',
  'src/core/models/VariableTreeModel.hpp',
]

hpc_moc_files = qt6.compile_moc(
  headers : hpc_moc_headers,
  dependencies : qt6_app_deps,
)

hpc_deps = (have_lua ? [gridlock_core_dep, lua_dep] : [gridlock_core_dep]) + hwloc_deps

gridlock_hpc_lib = static_library('gridlock_hpc',
  hpc_src_files,
  hpc_moc_files,
  include_directories : inc,
  cpp_args : pmpi_build_cpp_args + pthread_build_cpp_args,
  dependencies : hpc_deps,
)

gridlock_hpc_dep = declare_dependency(
  link_with : gridlock_hpc_lib,
  include_directories : inc,
  dependencies : hpc_deps,
)

# 3. Plugins library: C99 ABI v2.0 host bridge, subsystems, SHA-256 trust loader, installer, verifier
plugins_src_files = [
  'src/core/plugins/PluginHostBridge.cpp',
  'src/core/plugins/PluginInstaller.cpp',
  'src/core/plugins/PluginInstallerLua.cpp',
  'src/core/plugins/PluginVerifier.cpp',
  'src/core/plugins/loader/PluginManifestParser.cpp',
  'src/core/plugins/loader/PluginManager.cpp',
  'src/core/plugins/loader/PluginDiscovery.cpp',
  'src/core/plugins/core_api/CoreApiSubSystem.cpp',
  'src/core/plugins/buffers/BufferExtensionStoreOps.cpp',
  'src/core/plugins/buffers/BufferExtensionStore.cpp',
  'src/core/plugins/keymaps/CommandRegistry.cpp',
  'src/core/plugins/keymaps/KeymapTrieEngine.cpp',
  'src/core/plugins/keymaps/KeymapTrieDispatch.cpp',
  'src/core/plugins/autocmds/AutocmdDispatcher.cpp',
  'src/core/plugins/debugger/TypeVisualizerBridge.cpp',
  'src/core/plugins/debugger/DebuggerExtensionRegistry.cpp',
  'src/core/plugins/debugger/DebuggerExtensionExecution.cpp',
  'src/core/plugins/ui_surfaces/PluginPanelModel.cpp',
  'src/core/plugins/ui_surfaces/DeclarativeUiRegistry.cpp',
  'src/core/plugins/ui_surfaces/DeclarativeUiCanvas.cpp',
  'src/core/plugins/extras/MarksAndRegistersStore.cpp',
  'src/core/plugins/extras/PluginDiagnosticsStore.cpp',
  'src/core/plugins/language/LanguageProviderRegistry.cpp',
  'src/core/plugins/ide/PluginIdeBuildAndRefactorAdapters.cpp',
  'src/core/plugins/ide/PluginIdeLangMetadataAndDiag.cpp',
  'src/core/plugins/ide/PluginIdeProviderRegistry.cpp',
] + (have_plugin_playground ? ['src/core/plugins/playground/PluginPlaygroundRunner.cpp'] : [])

plugins_moc_headers = [
  'src/core/plugins/PluginHostBridge.hpp',
  'src/core/plugins/PluginInstaller.hpp',
  'src/core/plugins/loader/PluginManager.hpp',
  'src/core/plugins/core_api/CoreApiSubSystem.hpp',
  'src/core/plugins/buffers/BufferExtensionStore.hpp',
  'src/core/plugins/keymaps/CommandRegistry.hpp',
  'src/core/plugins/keymaps/KeymapTrieEngine.hpp',
  'src/core/plugins/autocmds/AutocmdDispatcher.hpp',
  'src/core/plugins/debugger/TypeVisualizerBridge.hpp',
  'src/core/plugins/debugger/DebuggerExtensionRegistry.hpp',
  'src/core/plugins/ui_surfaces/PluginPanelModel.hpp',
  'src/core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp',
  'src/core/plugins/extras/MarksAndRegistersStore.hpp',
  'src/core/plugins/extras/PluginDiagnosticsStore.hpp',
  'src/core/plugins/language/LanguageProviderRegistry.hpp',
  'src/core/plugins/ide/PluginIdeProviderRegistry.hpp',
] + (have_plugin_playground ? ['src/core/plugins/playground/PluginPlaygroundRunner.hpp'] : [])

plugins_moc_files = qt6.compile_moc(
  headers : plugins_moc_headers,
  dependencies : qt6_app_deps,
)

gridlock_plugins_lib = static_library('gridlock_plugins',
  plugins_src_files,
  plugins_moc_files,
  include_directories : inc,
  dependencies : [gridlock_hpc_dep],
)

gridlock_plugins_dep = declare_dependency(
  link_with : gridlock_plugins_lib,
  include_directories : inc,
  dependencies : [gridlock_hpc_dep],
)

# 3b. Editor UI library: TextLayoutCache, EditorViewport, EditorController & EditorGutter (`src/ui/editor/`)
editor_ui_moc_files = qt6.compile_moc(
  headers : [
    'src/ui/editor/EditorViewport.hpp',
    'src/ui/editor/EditorController.hpp',
    'src/ui/editor/EditorGutter.hpp',
  ],
  dependencies : qt6_app_deps,
)

qtawesome_moc_files = qt6.compile_moc(
  headers : ['third_party/QtAwesome/QtAwesome.h', 'third_party/QtAwesome/QtAwesomeAnim.h'],
  dependencies : qt6_app_deps,
)

qtawesome_res_files = qt6.compile_resources(
  sources : ['third_party/QtAwesome/QtAwesomeFree.qrc'],
)

qtawesome_lib = static_library('qtawesome',
  ['third_party/QtAwesome/QtAwesome.cpp', 'third_party/QtAwesome/QtAwesomeAnim.cpp'],
  qtawesome_moc_files,
  qtawesome_res_files,
  include_directories : include_directories('third_party/QtAwesome'),
  dependencies : qt6_app_deps,
  override_options : ['warning_level=0'],
  cpp_args : ['-w'],
)

qtawesome_dep = declare_dependency(
  link_with : qtawesome_lib,
  include_directories : include_directories('third_party/QtAwesome'),
)

gridlock_editor_ui_lib = static_library('gridlock_editor_ui',
  [
    'src/ui/editor/TextLayoutCache.cpp',
    'src/ui/editor/EditorViewport.cpp',
    'src/ui/editor/EditorViewportSync.cpp',
    'src/ui/editor/EditorViewportInlayHints.cpp',
    'src/ui/editor/EditorViewportSemanticTokens.cpp',
    'src/ui/editor/EditorController.cpp',
    'src/ui/editor/EditorGutter.cpp',
    'src/ui/editor/VimRegisterBank.cpp',
    'src/ui/editor/VimOperatorExecutor.cpp',
    'src/ui/editor/VimInputHandler.cpp',
    'src/ui/editor/VimInputHandlerDispatch.cpp',
    'src/ui/editor/EmacsInputHandler.cpp',
  ],
  editor_ui_moc_files,
  include_directories : inc,
  dependencies : [gridlock_editor_core_dep, qtawesome_dep, kitpp_dep] + qt6_app_deps,
)

gridlock_editor_ui_dep = declare_dependency(
  link_with : gridlock_editor_ui_lib,
  include_directories : inc,
  dependencies : [gridlock_editor_core_dep, qtawesome_dep, kitpp_dep] + qt6_app_deps,
)

# 3c. Editor Services library: asynchronous TreeSitterService + lexical fallback (`src/services/editor/`)
editor_services_moc_files = qt6.compile_moc(
  headers : ['src/services/editor/TreeSitterService.hpp'],
  dependencies : qt6_app_deps,
)

gridlock_editor_services_lib = static_library('gridlock_editor_services',
  ['src/services/editor/TreeSitterService.cpp', 'src/services/editor/LanguageAstOutlineProviders.cpp', 'src/services/editor/MakefileAstOutlineProvider.cpp', 'src/services/editor/OrgAstOutlineProvider.cpp', 'src/services/editor/TreeSitterLexer.cpp', 'src/services/editor/LexerLanguageRegistry.cpp', 'src/services/editor/TreeSitterNasmLexer.cpp', 'src/services/editor/TreeSitterShellLexer.cpp', 'src/services/editor/TreeSitterMakefileLexer.cpp', 'src/services/editor/TreeSitterOrgLexer.cpp', 'src/services/editor/CudaHipSyntaxOverlay.cpp', 'src/services/editor/InlineRankLensService.cpp', 'src/services/editor/MappedFileLoader.cpp', 'src/services/editor/CodeFormatterService.cpp', 'src/services/editor/HeaderSourceSwitcher.cpp'],
  editor_services_moc_files,
  include_directories : inc,
  dependencies : [gridlock_core_dep, gridlock_editor_ui_dep] + treesitter_deps,
)

gridlock_editor_services_dep = declare_dependency(
  link_with : gridlock_editor_services_lib,
  include_directories : inc,
  dependencies : [gridlock_core_dep, gridlock_editor_ui_dep] + treesitter_deps,
)

# 4. UI library: MainWindow shell, views, docks, dialogs, widgets, Spack console widget
ui_src_files = [
  'src/ui/mainwindow/MainWindow.cpp', 'src/ui/mainwindow/MainWindowActions.cpp', 'src/ui/mainwindow/MainWindowLifecycle.cpp', 'src/ui/mainwindow/MainWindowSessionRestore.cpp', 'src/ui/mainwindow/MainWindowWorkspace.cpp', 'src/ui/mainwindow/MainWindowBottomTabs.cpp',
  'src/ui/mainwindow/MainWindowLazyViews.cpp', 'src/ui/mainwindow/MainWindowLazyBinaryViews.cpp',
  'src/ui/mainwindow/MainWindowLazyRegistry.cpp', 'src/ui/mainwindow/MainWindowZenController.cpp', 'src/ui/mainwindow/MainWindowBuildLauncher.cpp',
  'src/ui/mainwindow/MainWindowToolbar.cpp', 'src/ui/mainwindow/MainWindowToolbarLayout.cpp', 'src/ui/mainwindow/MainWindowViewMenu.cpp',
  'src/ui/mainwindow/MainWindowNavigation.cpp', 'src/ui/mainwindow/MainWindowSessions.cpp', 'src/ui/mainwindow/MainWindowBinaryNav.cpp', 'src/ui/mainwindow/MainWindowAddressNavBar.cpp',
  'src/ui/mainwindow/MainWindowCohesion.cpp', 'src/ui/mainwindow/MainWindowPerspectives.cpp', 'src/ui/mainwindow/MainWindowPerspectiveLayout.cpp',
  'src/ui/mainwindow/MainWindowDocCapture.cpp',
  'src/ui/mainwindow/DockOwnershipGuard.cpp', 'src/ui/mainwindow/MainWindowDocks.cpp', 'src/ui/mainwindow/MainWindowStatusAndConsole.cpp', 'src/ui/mainwindow/MainWindowDockHeaders.cpp', 'src/ui/mainwindow/MainWindowEventPoints.cpp', 'src/ui/mainwindow/MainWindowDocksPanelsMenu.cpp', 'src/ui/mainwindow/MainWindowPanelVisibility.cpp', 'src/ui/mainwindow/MainWindowDebugger.cpp', 'src/ui/mainwindow/MainWindowVcsMenu.cpp', 'src/ui/mainwindow/MainWindowWindowMenus.cpp',
  'src/ui/utils/DockPanelIcons.cpp',
  'src/ui/widgets/DocksAndPanelsGridWidget.cpp',
  'src/ui/mainwindow/MainWindowExecution.cpp', 'src/ui/mainwindow/MainWindowRankSync.cpp', 'src/ui/mainwindow/MainWindowLaunch.cpp', 'src/ui/mainwindow/MainWindowInspection.cpp',
  'src/ui/mainwindow/MainWindowBuild.cpp', 'src/ui/mainwindow/MainWindowPlugins.cpp', 'src/ui/mainwindow/MainWindowPluginLifecycle.cpp', 'src/ui/mainwindow/MainWindowPluginMenuBuilder.cpp', 'src/ui/mainwindow/MainWindowPluginSurfaces.cpp', 'src/ui/mainwindow/MainWindowPluginPanels.cpp',
  'src/ui/views/mpi/ServerRackView.cpp',
  'src/ui/views/mpi/ServerRackViewRendering.cpp',
  'src/ui/views/mpi/MpiCartesianGridWidget.cpp', 'src/ui/views/editor/SourceCodeView.cpp', 'src/ui/views/editor/SourceCodeViewTheme.cpp', 'src/ui/views/editor/CodeMinimapWidget.cpp', 'src/ui/views/editor/SourceCodeViewPluginLang.cpp', 'src/ui/views/editor/PluginLanguageHighlighter.cpp', 'src/ui/views/editor/AstOutlineWidget.cpp', 'src/ui/views/editor/SourceCodeViewCodeActions.cpp', 'src/ui/views/editor/LspCodeActionPopup.cpp', 'src/ui/views/editor/LspDiagnosticHoverCard.cpp', 'src/ui/views/editor/LspSymbolHoverCard.cpp', 'src/ui/views/editor/LspSignaturePopup.cpp', 'src/ui/views/editor/GitGutterPopovers.cpp', 'src/ui/views/editor/SourceCodeViewGitMenu.cpp', 'src/ui/views/editor/SourceCodeViewOrgActions.cpp', 'src/ui/views/editor/SnippetHoverCard.cpp', 'src/ui/views/editor/SnippetSyntaxHighlighter.cpp', 'src/ui/widgets/WhichKeyPopup.cpp', 'src/ui/widgets/PerfHudOverlay.cpp', 'src/ui/input/KeySequenceDispatcher.cpp', 'src/ui/views/editor/EventPointVisuals.cpp', 'src/ui/views/editor/SourceCodeViewGutter.cpp', 'src/ui/views/editor/SourceCodeViewGutterPaint.cpp', 'src/ui/views/editor/SourceCodeViewOverlays.cpp', 'src/ui/views/editor/SourceCodeViewBufferSync.cpp', 'src/ui/views/editor/EditorRefactorController.cpp', 'src/ui/views/editor/EditorRefactorActions.cpp', 'src/ui/views/editor/RefactorMenuBuilder.cpp', 'src/ui/dialogs/RefactorPreviewDialog.cpp', 'src/ui/dialogs/FieldMethodPickerDialog.cpp', 'src/ui/dialogs/ExtractDialog.cpp', 'src/ui/views/editor/SourceCodeViewInteraction.cpp', 'src/ui/views/editor/SourceCodeViewInputEvents.cpp', 'src/ui/views/editor/SourceCodeViewHover.cpp', 'src/ui/views/editor/SourceCodeViewCompletion.cpp', 'src/ui/views/editor/SourceCodeEditingHelpers.cpp', 'src/ui/views/editor/EditorBreadcrumbBar.cpp',
  'src/ui/views/editor/CsvTablePreviewWidget.cpp',
  'src/ui/dialogs/plotter/ArrayPlotCanvas.cpp', 'src/ui/dialogs/plotter/ArrayPlotCanvasInput.cpp', 'src/ui/dialogs/plotter/ArrayPlotDialog.cpp',
  'src/ui/dialogs/plotter/ArrayPlotExport.cpp', 'src/ui/dialogs/plotter/TensorSliceTableModel.cpp',
  'src/ui/dialogs/plotter/TimingPlotDataset.cpp', 'src/ui/dialogs/plotter/TimingPlotCanvasWidget.cpp', 'src/ui/dialogs/plotter/TimingPlotterDialog.cpp',
  'src/ui/dialogs/graph/PointerGraphDialog.cpp', 'src/ui/dialogs/graph/PointerGraphEvaluator.cpp', 'src/ui/dialogs/graph/PointerGraphLayout.cpp', 'src/ui/dialogs/graph/PointerGraphNodeItem.cpp',
  'src/ui/dialogs/calculator/CalculatorEngine.cpp', 'src/ui/dialogs/calculator/ProgrammerCalculatorDialog.cpp',
  'src/ui/dialogs/memory/StructLayoutDialog.cpp',
  'src/ui/dialogs/debugger/AttachProcessDialog.cpp', 'src/ui/dialogs/debugger/CheckpointDialog.cpp',
  'src/ui/dialogs/debugger/ConditionalBreakpointDialog.cpp', 'src/ui/dialogs/debugger/ConditionalBreakpointDialogActions.cpp', 'src/ui/dialogs/debugger/CompletionDocFormatter.cpp', 'src/ui/dialogs/debugger/LspCompletionPopup.cpp',
  'src/ui/dialogs/debugger/SignalCatchpointDialog.cpp',
  'src/ui/dialogs/debugger/EventPointEditorDialog.cpp', 'src/ui/dialogs/debugger/EventPointEditorDialogSync.cpp',
  'src/ui/widgets/debugger/ActionPipelineEditorWidget.cpp',
  'src/ui/dialogs/debugger/XrefInspectorDialog.cpp',
  'src/ui/dialogs/project/ProjectSettingsDialog.cpp', 'src/ui/dialogs/project/OpenProjectWindowDialog.cpp', 'src/ui/dialogs/project/BeforeLaunchStepsWidget.cpp', 'src/ui/dialogs/project/ContainerTargetSettingsWidget.cpp', 'src/ui/dialogs/project/LaunchConfigDialog.cpp', 'src/ui/dialogs/project/LaunchConfigDialogActions.cpp', 'src/ui/dialogs/project/LxdLxcTargetSettingsWidget.cpp', 'src/ui/dialogs/project/MakeAutotoolsProviderSettingsWidget.cpp', 'src/ui/dialogs/project/NativeProviderSettingsWidget.cpp', 'src/ui/dialogs/project/RemoteTargetSettingsWidget.cpp', 'src/ui/dialogs/project/RunConfigParallelSections.cpp', 'src/ui/dialogs/project/ToolchainProviderSettingsActions.cpp', 'src/ui/dialogs/project/ToolchainProviderSettingsWidget.cpp', 'src/ui/dialogs/project/WorkspaceTrustBannerWidget.cpp', 'src/ui/dialogs/project/EnvVarsEditorWidget.cpp', 'src/ui/dialogs/project/AboutDialog.cpp', 'src/ui/dialogs/project/ProjectWizard.cpp', 'src/ui/dialogs/project/ProjectWizardIcons.cpp', 'src/ui/dialogs/project/ProjectWizardMpi.cpp', 'src/ui/dialogs/project/ProjectWizardRunEnvWidget.cpp', 'src/ui/dialogs/project/ProjectWizardTemplates.cpp', 'src/ui/dialogs/project/ProjectWizardState.cpp', 'src/ui/dialogs/project/UiShowcaseDialog.cpp',
  'src/ui/style/WorkstationProxyStyle.cpp',
  'src/ui/dialogs/search/CommandPaletteDialog.cpp', 'src/ui/dialogs/search/CommandPaletteCatalog.cpp', 'src/ui/dialogs/search/CommandPaletteMatcher.cpp', 'src/ui/dialogs/search/CommandPaletteRender.cpp',
  'src/ui/EditorTabManager.cpp', 'src/ui/EditorTabManagerTabs.cpp', 'src/ui/EditorTabManagerSplits.cpp', 'src/ui/EditorTabManagerActions.cpp', 'src/ui/EditorTabManagerPlugins.cpp',
  'src/ui/widgets/explorer/ProjectExplorerWidget.cpp', 'src/ui/widgets/explorer/ProjectExplorerActions.cpp', 'src/ui/widgets/explorer/ProjectExplorerFiltering.cpp', 'src/ui/widgets/explorer/ProjectLanguageDetector.cpp',
  'src/ui/utils/FileColorHighlightUi.cpp',
  'src/ui/widgets/explorer/FileIconProvider.cpp', 'src/ui/widgets/ExpressionEvaluatorWidget.cpp',
  'src/ui/widgets/explorer/InlineFindBar.cpp', 'src/ui/widgets/explorer/InlineFindBarSearch.cpp', 'src/ui/widgets/console/HpcConsoleWidget.cpp', 'src/ui/widgets/console/HpcConsoleFormatting.cpp', 'src/ui/widgets/explorer/SpackManager.cpp',
  'src/ui/views/disassembly/DisassemblyView.cpp', 'src/ui/views/disassembly/DisassemblyViewActions.cpp', 'src/ui/views/disassembly/DisassemblyAnalysis.cpp', 'src/ui/views/disassembly/DisassemblyCfgBuilder.cpp',
  'src/ui/views/disassembly/DisassemblyDecompiler.cpp', 'src/ui/views/disassembly/DisassemblyDecompilerPasses.cpp',
  'src/ui/widgets/HtmlDocBrowser.cpp', 'src/ui/widgets/DocsetViewerWidget.cpp', 'src/ui/widgets/ManPageViewerWidget.cpp',
  'src/ui/widgets/ReferenceManualWidget.cpp', 'src/ui/widgets/mpi/DifferentialGrid.cpp',
  'src/ui/widgets/mpi/MpiNetworkLogWidget.cpp', 'src/ui/widgets/mpi/MpiDiagnosticsWidget.cpp',
  'src/ui/widgets/mpi/MpiRmaAuditWidget.cpp',
  'src/ui/widgets/mpi/CollectiveAlignmentWidget.cpp',
  'src/ui/widgets/mpi/MpiMessageQueueWidget.cpp',
  'src/ui/widgets/OpenMpInspectorWidget.cpp',
  'src/ui/views/threads/OsThreadsView.cpp',
  'src/ui/widgets/DetachablePaneHost.cpp',
  'src/ui/widgets/DetachablePaneHostChrome.cpp',
  'src/ui/widgets/PaneLayoutController.cpp',
  'src/ui/docks/git/GitDockWidget.cpp',
  'src/ui/docks/git/GitAdminMaintenancePanel.cpp',
  'src/ui/docks/git/GitBisectTab.cpp',
  'src/ui/docks/git/GitBranchesTagsRemotesTab.cpp',
  'src/ui/docks/git/GitCommitGraphDelegate.cpp',
  'src/ui/docks/git/GitCommitInspectorWidget.cpp',
  'src/ui/docks/git/GitCommitGraphView.cpp',
  'src/ui/docks/git/GitConflictResolverDialog.cpp',
  'src/ui/docks/git/GitDiffHighlighter.cpp',
  'src/ui/docks/git/GitHistoryBisectTab.cpp',
  'src/ui/docks/git/GitNotesTab.cpp',
  'src/ui/docks/git/GitPatchEmailDialog.cpp',
  'src/ui/docks/git/GitPlumbingInspectorDialog.cpp',
  'src/ui/docks/git/GitStagingTab.cpp',
  'src/ui/docks/git/GitStagingTabOperations.cpp',
  'src/ui/docks/git/GitStashesTab.cpp',
  'src/ui/docks/git/GitSetupConfigDialog.cpp',
  'src/ui/docks/git/GitWorktreesMaintenanceTab.cpp',
  'src/ui/widgets/CaliperReportWidget.cpp',
  'src/ui/widgets/caliper/CaliperProfileModel.cpp',
  'src/ui/widgets/caliper/CaliperFlamegraphWidget.cpp',
  'src/ui/widgets/caliper/CaliperTimelineWidget.cpp',
  'src/ui/widgets/caliper/CaliperProfilerView.cpp',
  'src/ui/widgets/openmp/OpenMpInspectorTabs.cpp',
  'src/ui/widgets/openmp/OpenMpTaskWidget.cpp',
  'src/ui/widgets/openmp/OpenMpTaskGraphView.cpp',
  'src/ui/docks/BuildDiagnosticsDockWidget.cpp',
  'src/ui/docks/BuildDiagnosticsStyling.cpp', 'src/ui/views/CodeDiagnosticsPanel.cpp', 'src/ui/docks/BreakpointsDockWidget.cpp', 'src/ui/docks/ExecutionControlDock.cpp', 'src/ui/docks/ExecutionControlDockPages.cpp', 'src/ui/docks/ExecutionControlDockPresets.cpp', 'src/ui/docks/ExecutionControlDockMenus.cpp', 'src/ui/docks/ExecutionControlDockCaliperPage.cpp', 'src/ui/docks/FindInFilesDockWidget.cpp', 'src/ui/docks/TerminalDockWidget.cpp', 'src/ui/docks/TerminalThemeBridge.cpp', 'src/ui/docks/TerminalSessionContainer.cpp', 'src/ui/docks/CallStackDockWidget.cpp', 'src/ui/docks/CallStackDockModel.cpp',
  'src/ui/docks/PluginReportDockWidget.cpp', 'src/ui/docks/HierarchyExplorerWidget.cpp', 'src/ui/docks/ReferencesResultsWidget.cpp', 'src/ui/docks/SymbolsDockWidget.cpp', 'src/ui/docks/VariablesDockWidget.cpp',
  'src/ui/widgets/console/GdbConsoleWidget.cpp',
  'src/ui/widgets/console/GdbOutputColorizer.cpp',
  'src/ui/views/memory/MemView.cpp', 'src/ui/views/memory/MemViewRender.cpp', 'src/ui/views/memory/MemoryRankDiffCoordinator.cpp',
  'src/ui/views/memory/MemoryProfilerWidget.cpp', 'src/ui/views/memory/MemoryProfilerChart.cpp', 'src/ui/views/memory/RegisterView.cpp', 'src/ui/views/memory/RegisterViewLayout.cpp', 'src/ui/views/memory/RegisterViewSimdTree.cpp',
  'src/ui/dialogs/preferences/PreferencesDialog.cpp', 'src/ui/dialogs/preferences/PreferencesDialogChrome.cpp',
  'src/ui/dialogs/preferences/AppearanceSettingsPage.cpp', 'src/ui/dialogs/preferences/EditingBehaviorPages.cpp',
  'src/ui/dialogs/preferences/ShortcutItemDelegate.cpp', 'src/ui/dialogs/preferences/KeyCaptureDialog.cpp', 'src/ui/dialogs/preferences/KeybindingsSettingsPage.cpp', 'src/ui/dialogs/preferences/KeybindingsSettingsPageWhatKey.cpp',
  'src/ui/dialogs/preferences/KeyBindingTreeModel.cpp', 'src/ui/dialogs/preferences/KeySequenceRecorder.cpp', 'src/ui/dialogs/preferences/AddKeyBindingDialog.cpp', 'src/ui/dialogs/preferences/KeyBindingPreferencesPage.cpp', 'src/ui/dialogs/preferences/KeyBindingPreferencesBehaviorTab.cpp',
  'src/ui/dialogs/preferences/DebuggerSettingsPage.cpp', 'src/ui/dialogs/preferences/HpcSettingsPages.cpp',
  'src/ui/dialogs/preferences/SlurmBatchParser.cpp', 'src/ui/dialogs/preferences/TerminalDocsetsPages.cpp',
  'src/ui/dialogs/preferences/ToolbarSettingsPage.cpp',
  'src/ui/dialogs/preferences/DocksPanelsSettingsPage.cpp',
  'src/ui/dialogs/preferences/PluginSettingsPage.cpp',
  'src/ui/dialogs/preferences/SnippetSettingsPage.cpp',
  'src/ui/dialogs/preferences/SnippetSettingsImportTab.cpp',
  'src/ui/dialogs/preferences/SnippetSettingsImportActions.cpp',
  'src/ui/dialogs/preferences/PreferencesGitPage.cpp',
  'src/ui/dialogs/preferences/PreferencesRefactorPage.cpp',
  'src/core/managers/ThemeManager.cpp', 'src/core/managers/ThemePalettes.cpp',
  'src/core/managers/ThemeImporter.cpp',
  'src/core/managers/ThemeImporterParsers.cpp',
  'src/core/plugins/ui_surfaces/PluginCanvasWidget.cpp',
  'src/ui/dialogs/tutorial/TutorialDialog.cpp',
  'src/ui/widgets/editor/VimExCommandBar.cpp',
  'src/ui/views/editor/SourceCodeViewExCommands.cpp',
  'src/ui/views/editor/SourceCodeViewEventPoints.cpp',
] + (have_plugin_playground ? ['src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.cpp'] : [])

ui_moc_headers = [
  'src/ui/mainwindow/MainWindow.hpp', 'src/ui/views/mpi/ServerRackView.hpp', 'src/ui/views/mpi/MpiCartesianGridWidget.hpp',
  'src/ui/views/editor/SourceCodeView.hpp', 'src/ui/views/editor/CodeMinimapWidget.hpp', 'src/ui/views/editor/LspCodeActionPopup.hpp', 'src/ui/views/editor/LspDiagnosticHoverCard.hpp', 'src/ui/views/editor/LspSymbolHoverCard.hpp', 'src/ui/views/editor/LspSignaturePopup.hpp', 'src/ui/views/editor/GitGutterPopovers.hpp', 'src/ui/views/editor/SnippetHoverCard.hpp', 'src/ui/views/editor/SnippetSyntaxHighlighter.hpp', 'src/ui/widgets/WhichKeyPopup.hpp', 'src/ui/widgets/PerfHudOverlay.hpp', 'src/ui/mainwindow/DockOwnershipGuard.hpp', 'src/ui/input/KeySequenceDispatcher.hpp',
  'src/ui/views/editor/CsvTablePreviewWidget.hpp', 'src/ui/views/editor/EditorBreadcrumbBar.hpp', 'src/ui/views/editor/AstOutlineWidget.hpp',
  'src/ui/dialogs/plotter/ArrayPlotCanvas.hpp', 'src/ui/dialogs/plotter/ArrayPlotDialog.hpp', 'src/ui/dialogs/plotter/TensorSliceTableModel.hpp',
  'src/ui/dialogs/plotter/TimingPlotCanvasWidget.hpp', 'src/ui/dialogs/plotter/TimingPlotterDialog.hpp',
  'src/ui/dialogs/graph/PointerGraphDialog.hpp', 'src/ui/dialogs/graph/PointerGraphNodeItem.hpp', 'src/ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp',
  'src/ui/dialogs/memory/StructLayoutDialog.hpp',
  'src/ui/dialogs/RefactorPreviewDialog.hpp', 'src/ui/dialogs/FieldMethodPickerDialog.hpp', 'src/ui/dialogs/ExtractDialog.hpp', 'src/ui/dialogs/debugger/AttachProcessDialog.hpp', 'src/ui/dialogs/debugger/CheckpointDialog.hpp', 'src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp', 'src/ui/dialogs/debugger/EventPointEditorDialog.hpp',
  'src/ui/widgets/debugger/ActionPipelineEditorWidget.hpp',
  'src/ui/dialogs/debugger/SignalCatchpointDialog.hpp', 'src/ui/dialogs/debugger/XrefInspectorDialog.hpp',
  'src/ui/dialogs/project/AboutDialog.hpp', 'src/ui/dialogs/project/UiShowcaseDialog.hpp',
  'src/ui/dialogs/project/ProjectSettingsDialog.hpp', 'src/ui/dialogs/project/OpenProjectWindowDialog.hpp', 'src/ui/dialogs/project/BeforeLaunchStepsWidget.hpp', 'src/ui/dialogs/project/ContainerTargetSettingsWidget.hpp', 'src/ui/dialogs/project/ExecutionTargetSettingsWidget.hpp', 'src/ui/dialogs/project/LaunchConfigDialog.hpp', 'src/ui/dialogs/project/LxdLxcTargetSettingsWidget.hpp', 'src/ui/dialogs/project/MakeAutotoolsProviderSettingsWidget.hpp', 'src/ui/dialogs/project/NativeProviderSettingsWidget.hpp', 'src/ui/dialogs/project/RemoteTargetSettingsWidget.hpp', 'src/ui/dialogs/project/RunConfigParallelSections.hpp', 'src/ui/dialogs/project/ToolchainProviderSettingsWidget.hpp', 'src/ui/dialogs/project/WorkspaceTrustBannerWidget.hpp', 'src/ui/dialogs/project/EnvVarsEditorWidget.hpp', 'src/ui/dialogs/project/ProjectWizard.hpp', 'src/ui/dialogs/project/ProjectWizardRunEnvWidget.hpp',
  'src/ui/style/WorkstationProxyStyle.hpp',
  'src/ui/dialogs/search/CommandPaletteDialog.hpp',
  'src/ui/EditorTabManager.hpp', 'src/ui/utils/FileColorHighlightUi.hpp', 'src/ui/utils/FileDialogHelper.hpp', 'src/ui/views/editor/SourceCodeTypes.hpp',
  'src/ui/widgets/console/HpcConsoleWidget.hpp', 'src/ui/widgets/explorer/ProjectExplorerWidget.hpp',
  'src/ui/widgets/ExpressionEvaluatorWidget.hpp', 'src/ui/widgets/explorer/InlineFindBar.hpp',
  'src/ui/views/disassembly/DisassemblyView.hpp', 'src/ui/widgets/HtmlDocBrowser.hpp', 'src/ui/widgets/ReferenceManualWidget.hpp',
  'src/ui/widgets/mpi/DifferentialGrid.hpp', 'src/ui/widgets/mpi/MpiNetworkLogWidget.hpp',
  'src/ui/docks/BuildDiagnosticsDockWidget.hpp', 'src/ui/views/CodeDiagnosticsPanel.hpp', 'src/ui/docks/BreakpointsDockWidget.hpp', 'src/ui/docks/ExecutionControlDock.hpp', 'src/ui/docks/FindInFilesDockWidget.hpp', 'src/ui/docks/TerminalDockWidget.hpp', 'src/ui/docks/TerminalSessionContainer.hpp', 'src/ui/docks/CallStackDockWidget.hpp',
  'src/ui/docks/PluginReportDockWidget.hpp', 'src/ui/docks/HierarchyExplorerWidget.hpp', 'src/ui/docks/ReferencesResultsWidget.hpp', 'src/ui/docks/SymbolsDockWidget.hpp', 'src/ui/docks/VariablesDockWidget.hpp',
  'src/ui/widgets/mpi/MpiDiagnosticsWidget.hpp', 'src/ui/widgets/mpi/CollectiveAlignmentWidget.hpp', 'src/ui/widgets/mpi/MpiMessageQueueWidget.hpp', 'src/ui/widgets/mpi/MpiRmaAuditWidget.hpp', 'src/ui/widgets/OpenMpInspectorWidget.hpp', 'src/ui/widgets/CaliperReportWidget.hpp', 'src/ui/widgets/caliper/CaliperFlamegraphWidget.hpp', 'src/ui/widgets/caliper/CaliperTimelineWidget.hpp', 'src/ui/widgets/caliper/CaliperProfilerView.hpp', 'src/ui/widgets/openmp/OpenMpTaskWidget.hpp', 'src/ui/widgets/DocksAndPanelsGridWidget.hpp', 'src/ui/widgets/console/GdbConsoleWidget.hpp',
  'src/ui/views/memory/MemView.hpp', 'src/ui/views/memory/MemoryRankDiffCoordinator.hpp', 'src/ui/views/memory/MemoryProfilerWidget.hpp', 'src/ui/views/memory/RegisterView.hpp', 'src/ui/views/threads/OsThreadsView.hpp', 'src/ui/docks/git/GitDockWidget.hpp', 'src/ui/widgets/DetachablePaneHost.hpp', 'src/ui/widgets/PaneLayoutController.hpp', 'src/ui/docks/git/GitAdminMaintenancePanel.hpp', 'src/ui/docks/git/GitBisectTab.hpp', 'src/ui/docks/git/GitBranchesTagsRemotesTab.hpp', 'src/ui/docks/git/GitCommitGraphDelegate.hpp', 'src/ui/docks/git/GitCommitInspectorWidget.hpp', 'src/ui/docks/git/GitCommitGraphView.hpp', 'src/ui/docks/git/GitConflictResolverDialog.hpp', 'src/ui/docks/git/GitDiffHighlighter.hpp', 'src/ui/docks/git/GitHistoryBisectTab.hpp', 'src/ui/docks/git/GitNotesTab.hpp', 'src/ui/docks/git/GitPatchEmailDialog.hpp', 'src/ui/docks/git/GitPlumbingInspectorDialog.hpp', 'src/ui/docks/git/GitSetupConfigDialog.hpp', 'src/ui/docks/git/GitStagingTab.hpp', 'src/ui/docks/git/GitStashesTab.hpp', 'src/ui/docks/git/GitWorktreesMaintenanceTab.hpp',
  'src/ui/dialogs/preferences/PreferencesDialog.hpp', 'src/ui/dialogs/preferences/AppearanceSettingsPage.hpp',
  'src/ui/dialogs/preferences/EditingBehaviorPages.hpp', 'src/ui/dialogs/preferences/KeybindingsSettingsPage.hpp', 'src/ui/dialogs/preferences/KeyCaptureDialog.hpp',
  'src/ui/dialogs/preferences/KeyBindingTreeModel.hpp', 'src/ui/dialogs/preferences/KeySequenceRecorder.hpp', 'src/ui/dialogs/preferences/AddKeyBindingDialog.hpp', 'src/ui/dialogs/preferences/KeyBindingPreferencesPage.hpp',
  'src/ui/dialogs/preferences/DebuggerSettingsPage.hpp', 'src/ui/dialogs/preferences/HpcSettingsPages.hpp',
  'src/ui/dialogs/preferences/TerminalDocsetsPages.hpp', 'src/ui/dialogs/preferences/ToolbarSettingsPage.hpp',
  'src/ui/dialogs/preferences/DocksPanelsSettingsPage.hpp',
  'src/ui/dialogs/preferences/PluginSettingsPage.hpp',
  'src/ui/dialogs/preferences/SnippetSettingsPage.hpp',
  'src/ui/dialogs/preferences/PreferencesGitPage.hpp',
  'src/ui/dialogs/preferences/PreferencesRefactorPage.hpp',
  'src/ui/widgets/explorer/SpackManager.hpp',
  'src/core/managers/ThemeManager.hpp',
  'src/core/plugins/ui_surfaces/PluginCanvasWidget.hpp',
  'src/ui/dialogs/tutorial/TutorialDialog.hpp',
  'src/ui/widgets/editor/VimExCommandBar.hpp',
] + (have_plugin_playground ? ['src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.hpp'] : [])

ui_moc_files = qt6.compile_moc(
  headers : ui_moc_headers,
  dependencies : qt6_app_deps,
  extra_args : have_plugin_playground ? ['-DGRIDLOCK_ENABLE_PLUGIN_PLAYGROUND=1'] : [],
)

gridlock_ui_lib = static_library('gridlock_ui',
  ui_src_files,
  ui_moc_files,
  include_directories : inc,
  dependencies : [gridlock_editor_services_dep, gridlock_editor_ui_dep, gridlock_plugins_dep, acss_dep, qtawesome_dep] + qtermwidget_deps,
)

gridlock_ui_dep = declare_dependency(
  link_with : gridlock_ui_lib,
  include_directories : inc,
  dependencies : [gridlock_editor_services_dep, gridlock_editor_ui_dep, gridlock_plugins_dep, acss_dep, qtawesome_dep] + qtermwidget_deps,
)

# Application entry point & resources
app_src_files = [
  'src/main.cpp',
  'src/GridLockApp.cpp',
  'src/automation/TestGenerator.cpp',
  'src/automation/GridLockAutomationRunner.cpp',
]

app_moc_files = qt6.compile_moc(
  headers : [
    'src/GridLockApp.hpp',
    'src/automation/GridLockAutomationRunner.hpp',
  ],
  dependencies : qt6_app_deps,
)

compiled_resources = qt6.compile_resources(
  name : 'gridlock_resources',
  sources : ['resources/gridlock.qrc', 'resources/styles.qrc'],
)

install_headers(
  'include/gridlock/plugin_api.h',
  'include/gridlock/plugin_core_api.h',
  'include/gridlock/plugin_cpp_helpers.hpp',
  'include/gridlock/plugin_buf_api.h',
  'include/gridlock/plugin_keymap_api.h',
  'include/gridlock/plugin_ide_api.h',
  'include/gridlock/plugin_lang_api.h',
  'include/gridlock/plugin_autocmd_api.h',
  'include/gridlock/plugin_dbg_api.h',
  'include/gridlock/plugin_ui_api.h',
  'include/gridlock/plugin_mcp_api.h',
  'include/gridlock/plugin_editor_extras_api.h',
  subdir : 'gridlock',
)

gridlock_exe = executable('gridlock',
  app_src_files,
  app_moc_files,
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  install_rpath : '$ORIGIN/../lib',
  install : true,
)

install_data('data/gridlock.desktop',
             install_dir: get_option('datadir') / 'applications')

install_data('data/gridlock.metainfo.xml',
             install_dir: get_option('datadir') / 'metainfo')

foreach icon_size : ['16', '32', '48', '64', '128', '256', '512']
  install_data('resources/icons/hicolor/@0@x@0@/apps/gridlock.png'.format(icon_size),
               install_dir: get_option('datadir') / 'icons/hicolor/@0@x@0@/apps'.format(icon_size))
endforeach

install_data('resources/icons/hicolor/128x128/apps/gridlock.png',
             install_dir: get_option('datadir') / 'pixmaps')

# ---------------------------------------------------------------------------
# Headless Qt Test suites (linking layered internal static libraries)
# ---------------------------------------------------------------------------
if qt6_test_dep.found()
qt6_dep = qt6_app_deps + [qt6_test_dep]

processed_plugin_abi_test_files = qt6.compile_moc(
  sources : 'tests/core/test_plugin_abi.cpp',
  dependencies : qt6_dep,
)

gridlock_tests = executable('gridlock_tests',
  ['tests/hpc/test_coordinator.cpp', 'tests/hpc/test_gdb_hardening.cpp'],
  qt6.compile_moc(headers : ['tests/hpc/test_coordinator.hpp'], dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('coordinator_tests', gridlock_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_tests = executable('gridlock_lsp_tests',
  ['tests/hpc/test_lsp.cpp'],
  qt6.compile_moc(headers : ['tests/hpc/test_lsp.hpp'], dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('lsp_tests', gridlock_lsp_tests, env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

test_dummy_plugin = shared_module('test_dummy_plugin',
  'tests/core/test_dummy_plugin.c',
  include_directories : inc,
  c_args : ['-std=c99', '-Wall', '-Wextra', '-Wpedantic', '-Werror', '-DGRIDLOCK_MESON_PLUGIN_BUILD=1'],
  build_by_default : true,
)

test_bad_abi_plugin = shared_module('test_bad_abi_plugin',
  'tests/core/test_dummy_plugin.c',
  include_directories : inc,
  c_args : ['-std=c99', '-Wall', '-Wextra', '-Wpedantic', '-Werror', '-DGRIDLOCK_MESON_PLUGIN_BUILD=1', '-DGRIDLOCK_TEST_BAD_ABI_PLUGIN=1'],
  build_by_default : true,
)

gridlock_ui_tests = executable('gridlock_ui_tests',
  [
    'tests/ui/test_ui_main.cpp',
    'tests/ui/test_ui.cpp', 'tests/ui/test_ui_aux.cpp', 'tests/ui/test_ui_aux_ext.cpp',
    'tests/ui/test_ui_workflows.cpp', 'tests/ui/test_ui_plugins.cpp',
    'tests/ui/test_ui_cohesion.cpp', 'tests/ui/test_ui_cohesion_ext.cpp',
    'tests/ui/test_ui_lazy_startup.cpp',
    'tests/ui/test_ui_debugger.cpp', 'tests/ui/test_ui_viz_and_ux.cpp', 'tests/ui/test_ui_viz_and_ux_ext.cpp',
    'tests/ui/test_ui_splits.cpp', 'tests/ui/test_ui_docks_dialogs.cpp', 'tests/ui/test_ui_dialog_chrome.cpp', 'tests/ui/test_ui_showcase.cpp',
    'tests/ui/test_ui_terminal_tabs.cpp',
    'tests/ui/test_ui_launch_configs.cpp', 'tests/ui/test_ui_build_diagnostics.cpp',
    'tests/ui/test_ui_workstation_polish.cpp',
    'tests/ui/test_ui_find_replace.cpp', 'tests/ui/test_ui_editor_ergonomics.cpp',
  ],
  qt6.compile_moc(headers : ['tests/ui/test_ui.hpp'], dependencies : qt6_dep),
  compiled_resources,
  cpp_args : [
    '-DGRIDLOCK_TEST_DUMMY_PLUGIN_SO="' + test_dummy_plugin.full_path() + '"',
    '-DGRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="' + test_bad_abi_plugin.full_path() + '"',
    '-DGRIDLOCK_TEST_DUMMY_PLUGIN_SRC="' + meson.current_source_dir() + '/tests/core/test_dummy_plugin.c"',
    '-DGRIDLOCK_TEST_INCLUDE_DIR="' + meson.current_source_dir() + '/include"',
    '-DGRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO="' + example_sparse_matrix_viz.full_path() + '"',
  ],
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('ui_tests_part1', gridlock_ui_tests,
  args : [
    'testRealCompiledTargetDwarfMappingBreakpointRunAndLatchedToolbar',
    'testDialogCancelRollbackAndApplyStaging',
    'testDynamicSourceMappingLoopBranchSteppingAndRankContext',
    'testSplitTabBarsTabContextActionsAndProjectExplorerSplits',
    'testBuildDiagnosticsDockJumpAndSquiggles',
    'testAsyncSearchCancellationLspCancelAndProjectBinaries',
    'testFortranFrameDetectionAndColumnMajorPlotter',
    'testStructLayoutInspectorAndMemViewOverlay',
    'testStructLayoutDialogChromeCloseAndAutocomplete',
    'testMergedParallelStackAndRankSubGroups',
  ],
  depends : [test_dummy_plugin, test_bad_abi_plugin, example_sparse_matrix_viz],
  env: ['QT_QPA_PLATFORM=offscreen'],
  workdir: meson.current_source_dir(),
  is_parallel: false,
  timeout: 120,
)
test('ui_tests_part2', gridlock_ui_tests,
  args : [
    'testArrayPlotterAndPersistentPointerGraph',
    'testElfBinaryInspectorAndStaticTargetLoad',
    'testRemoteTargetPersistenceAndExitedRankGuard',
    'testWorkstationProxyStyleAndUiShowcaseCapture',
    'testSimultaneousSourceAndDisassemblySplitSync',
    'testCutterHexdumpDiffAndRegisterSeekSync',
    'testRemoteTomlImportAndValidation',
    'testSessionTransitionDifferentialGridAndVariablesReset',
    'testGdbMiNestedBraceLocalsAndStoppedFrame',
  ],
  depends : [test_dummy_plugin, test_bad_abi_plugin, example_sparse_matrix_viz],
  env: ['QT_QPA_PLATFORM=offscreen'],
  workdir: meson.current_source_dir(),
  is_parallel: false,
  timeout: 120,
)
test('ui_tests_part3', gridlock_ui_tests,
  args : [
    'testCfgRankDivergenceMinimapAndRackSync',
    'testCowCheckpointsAndProcSafety',
    'testPatchedElfExportWorkspaceSearchAndDeadlockPropagation',
    'testMpiFinalizeBadgeAndDiagnosticsTable',
    'testCommandPaletteFuzzyAndNavigation',
    'testProjectExplorerFileCrudAndBuildRegistration',
    'testUnsavedBufferGuardsAcrossWorkspaceSplitAndRestart',
    'testVirtualBufferFocusKeymapConsumptionAndGroupedMenus',
    'testMidSessionTabSplitSignalBindingAndCallStackMenu',
    'testBreakpointLifecycleAndCommands',
  ],
  depends : [test_dummy_plugin, test_bad_abi_plugin, example_sparse_matrix_viz],
  env: ['QT_QPA_PLATFORM=offscreen'],
  workdir: meson.current_source_dir(),
  is_parallel: false,
  timeout: 120,
)
test('ui_tests_part4', gridlock_ui_tests,
  args : [
    'testCoordinatorSwitchDialogSafetyAndSplitPreviewCleanup',
    'testSlurmParserPersistenceAndLocalBackendWorkflow',
    'testOpenMpInspectorAndCallStackCollapsing',
    'testOpenMpNestedHierarchyAndIcvTable',
    'testLibgompFallbackUnpackedVarsAndHideOmp',
    'testOpenMpStragglerJumpAndDeadlockDetection',
    'testOpenMpTaskDependGraphAndCpuNumaAffinity',
    'testMpiCommunicatorFilterAndCartesianOverlay',
    'testMpiDatatypePreviewAndCollectiveValidation',
    'testMpiRmaEpochsAndPersistentRequestAudit',
    'testMpiDeterministicReplayControlsAndPersistence',
    'testHybridMpiOmpTeamDiffAndBreakpointFilters',
    'testViewDocksPanelsIconsAndOpenMpSubTabs',
    'testStartupBreakpointRestoreNoWriteStormAndThemeQssCache',
    'testLazyDocksBottomTabsAndDeferredDlopen',
    'testStartupThemeDeduplicationAndDeferredPostShowInit',
    'testStartupStateV9PerspectiveAndSplitterPersistence',
    'testMultiTabTerminalCreateSwitchRenameAndClose',
    'testPluginAbiFirewallReclaimAndMiTraceExport',
    'testCutterDisassemblyCfgAndBranchFlow',
    'testProgressiveDisclosurePerspectivesAndSingleRank',
    'testLaunchConfigDialogEnvEditorAndRunWithoutDebugger',
    'testManagePluginsDialogCleanCloseNoUaf',
    'testSignalDispositionAndCatchpoints',
    'testBuildPreflightValidatedPatchingAndSafetyGuards',
    'testClangdLspBreakpointExpressionCompletion',
    'testSecurityPersistenceSqlNewOnlyAndFramerBounds',
    'testEditorAutoIndentBracketCloseAndBreadcrumbNavigation',
    'testInlineFindReplaceAndFindInFilesDockSync',
    'testCrossViewHandoffsWatchLifecycleAndMemCursor',
    'testEndToEndStepDebuggingWorkflowAndToolbarState',
    'testGdbConsoleRingBufferCapAndDebouncedFilter',
    'testModalShortcutIsolationEditRoutingMnemonicsAndFocusRings',
    'testAddressSpaceNavBarReducedMotionAndRunFeedback',
  ],
  depends : [test_dummy_plugin, test_bad_abi_plugin, example_sparse_matrix_viz],
  env: ['QT_QPA_PLATFORM=offscreen'],
  workdir: meson.current_source_dir(),
  is_parallel: false,
  timeout: 240,
)

gridlock_config_tests = executable('gridlock_config_tests',
  ['tests/core/test_config.cpp', 'tests/core/test_config_autoreload.cpp', 'tests/core/test_config_profiles.cpp'],
  qt6.compile_moc(headers : ['tests/core/test_config.hpp'], dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('config_tests', gridlock_config_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_layout_profiles_tests = executable('gridlock_layout_profiles_tests',
  ['tests/core/test_layout_profiles.cpp'],
  qt6.compile_moc(sources : ['tests/core/test_layout_profiles.cpp'], dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('layout_profiles_tests', gridlock_layout_profiles_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_docset_tests = executable('gridlock_docset_tests',
  ['tests/core/test_docset.cpp'],
  qt6.compile_moc(headers : ['tests/core/test_docset.hpp'], dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('docset_tests', gridlock_docset_tests, env: ['QT_QPA_PLATFORM=offscreen'])

test_dap_suite = executable('test_dap_suite',
  [
    'tests/dap/test_dap_suite_main.cpp',
    'tests/dap/test_dap_parser.cpp',
    'tests/dap/test_dap_variables.cpp',
    'tests/dap/test_dap_lifecycle.cpp',
    'tests/dap/test_dap_native_bridge.cpp',
  ],
  qt6.compile_moc(
    headers : [
      'tests/dap/test_dap_parser.hpp',
      'tests/dap/test_dap_variables.hpp',
      'tests/dap/test_dap_lifecycle.hpp',
      'tests/dap/test_dap_native_bridge.hpp',
    ],
    dependencies : qt6_dep,
  ),
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_dap_suite', test_dap_suite, env: ['QT_QPA_PLATFORM=offscreen'])

test_hpc_core_suite = executable('test_hpc_core_suite',
  [
    'tests/hpc/test_hpc_core_suite_main.cpp',
    'tests/core/test_sysv_abi_decoder.cpp',
    'tests/core/test_source_path_mapper.cpp',
    'tests/core/test_debug_step_mode_controller.cpp',
    'tests/core/test_stride_security.cpp',
    'tests/hpc/test_sanitizer.cpp',
    'tests/hpc/test_memory_export.cpp',
    'tests/hpc/test_memory_differ.cpp',
    'tests/hpc/test_finalize_wait_detection.cpp',
    'tests/hpc/test_adversarial_parsers.cpp',
    'tests/hpc/test_ompd_hierarchy.cpp',
    'tests/hpc/test_omp_concurrency.cpp',
    'tests/hpc/test_omp_task_affinity.cpp',
    'tests/hpc/test_mpi_communicator_registry.cpp',
    'tests/hpc/test_mpi_datatype_and_collectives.cpp',
    'tests/hpc/test_mpi_rma_and_persistent.cpp',
    'tests/hpc/test_mpi_deterministic_replay.cpp',
    'tests/hpc/test_hybrid_mpi_omp_analyzer.cpp',
  ],
  qt6.compile_moc(
    headers : [
      'tests/core/test_stride_security.hpp',
      'tests/hpc/test_sanitizer.hpp',
      'tests/hpc/test_memory_export.hpp',
    ],
    sources : [
      'tests/core/test_sysv_abi_decoder.cpp',
      'tests/core/test_source_path_mapper.cpp',
      'tests/core/test_debug_step_mode_controller.cpp',
      'tests/hpc/test_memory_differ.cpp',
      'tests/hpc/test_finalize_wait_detection.cpp',
      'tests/hpc/test_adversarial_parsers.cpp',
      'tests/hpc/test_ompd_hierarchy.cpp',
      'tests/hpc/test_omp_concurrency.cpp',
      'tests/hpc/test_omp_task_affinity.cpp',
      'tests/hpc/test_mpi_communicator_registry.cpp',
      'tests/hpc/test_mpi_datatype_and_collectives.cpp',
      'tests/hpc/test_mpi_rma_and_persistent.cpp',
      'tests/hpc/test_mpi_deterministic_replay.cpp',
      'tests/hpc/test_hybrid_mpi_omp_analyzer.cpp',
    ],
    dependencies : qt6_dep,
  ),
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_hpc_core_suite', test_hpc_core_suite, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_advanced_features_tests = executable('gridlock_advanced_features_tests',
  ['tests/core/test_advanced_features.cpp'],
  qt6.compile_moc(headers : ['tests/core/test_advanced_features.hpp'], dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('advanced_features_tests', gridlock_advanced_features_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_mi_parser_tests = executable('gridlock_mi_parser_tests',
  ['tests/hpc/test_mi_parser.cpp'],
  qt6.compile_moc(sources : 'tests/hpc/test_mi_parser.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  cpp_args : ['-DGRIDLOCK_MI_FIXTURES_DIR="' + meson.current_source_dir() / 'tests/hpc/fixtures' + '"'],
  build_by_default : false,
)
test('mi_parser_tests', gridlock_mi_parser_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_cliparser_tests = executable('gridlock_cliparser_tests', ['tests/core/test_cliparser.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_cliparser.cpp', dependencies : qt6_dep),
  cpp_args : [
    '-DGRIDLOCK_BIN_PATH="' + gridlock_exe.full_path() + '"',
    '-DGRIDLOCK_TEST_DUMMY_PLUGIN_SO="' + test_dummy_plugin.full_path() + '"',
    '-DGRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="' + test_bad_abi_plugin.full_path() + '"',
  ],
  dependencies : [gridlock_plugins_dep, qt6_test_dep], build_by_default : false)
test('cliparser_tests', gridlock_cliparser_tests,
  depends : [gridlock_exe, test_dummy_plugin, test_bad_abi_plugin],
  env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_perf_hud_tests = executable('gridlock_perf_hud_tests', ['tests/ui/test_perf_hud.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_perf_hud.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('perf_hud_tests', gridlock_perf_hud_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_mpi_diag_ts_tests = executable('gridlock_mpi_diag_ts_tests', ['tests/ui/test_mpi_diagnostics_timestamps.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_mpi_diagnostics_timestamps.cpp', dependencies : qt6_dep),
  compiled_resources,
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('mpi_diagnostics_timestamp_tests', gridlock_mpi_diag_ts_tests, env: ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

gridlock_caliper_preset_tests = executable('gridlock_caliper_preset_tests', ['tests/core/test_caliper_presets.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_caliper_presets.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('caliper_preset_tests', gridlock_caliper_preset_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_caliper_report_tests = executable('gridlock_caliper_report_tests', ['tests/ui/test_caliper_report_widget.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_caliper_report_widget.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('caliper_report_tests', gridlock_caliper_report_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_html_doc_browser_tests = executable('gridlock_html_doc_browser_tests', ['tests/ui/test_html_doc_browser.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_html_doc_browser.cpp', dependencies : qt6_dep),
  compiled_resources,
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('html_doc_browser_tests', gridlock_html_doc_browser_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_ui_helpers_and_dialogs_tests = executable('gridlock_ui_helpers_and_dialogs_tests',
  ['tests/ui/test_ui_helpers_and_dialogs.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_ui_helpers_and_dialogs.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('ui_helpers_and_dialogs_tests', gridlock_ui_helpers_and_dialogs_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

gridlock_project_wizard_templates_and_lsp_log_tests = executable('gridlock_project_wizard_templates_and_lsp_log_tests',
  ['tests/ui/test_project_wizard_templates_and_lsp_log.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_project_wizard_templates_and_lsp_log.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('project_wizard_templates_and_lsp_log_tests', gridlock_project_wizard_templates_and_lsp_log_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

test_refactor_menu_submenus = executable('test_refactor_menu_submenus',
  ['tests/ui/test_refactor_menu_submenus.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_refactor_menu_submenus.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_refactor_menu_submenus', test_refactor_menu_submenus,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_context_menu_submenus = executable('test_context_menu_submenus',
  ['tests/ui/test_context_menu_submenus.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_context_menu_submenus.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_context_menu_submenus', test_context_menu_submenus,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_code_minimap = executable('test_code_minimap',
  ['tests/ui/test_code_minimap.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_code_minimap.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_code_minimap', test_code_minimap,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_tldr_viewer = executable('test_tldr_viewer',
  ['tests/ui/test_tldr_viewer.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_tldr_viewer.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_tldr_viewer', test_tldr_viewer,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_keybind_whatkey_preferences = executable('test_keybind_whatkey_preferences',
  ['tests/ui/test_keybind_whatkey_preferences.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_keybind_whatkey_preferences.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_keybind_whatkey_preferences', test_keybind_whatkey_preferences,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_open_project_window_choice = executable('test_open_project_window_choice',
  ['tests/ui/test_open_project_window_choice.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_open_project_window_choice.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_open_project_window_choice', test_open_project_window_choice,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_output_colorization = executable('test_output_colorization',
  ['tests/ui/test_output_colorization.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_output_colorization.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [qt6_dep, gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_output_colorization', test_output_colorization,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_new_project_wizard_ux = executable('test_new_project_wizard_ux',
  ['tests/ui/test_new_project_wizard_ux.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_new_project_wizard_ux.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [qt6_dep, gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_new_project_wizard_ux', test_new_project_wizard_ux,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_which_key_dispatcher = executable('test_which_key_dispatcher',
  ['tests/ui/test_which_key_dispatcher.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_which_key_dispatcher.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [qt6_dep, gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_which_key_dispatcher', test_which_key_dispatcher,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_which_key_preferences_page = executable('test_which_key_preferences_page',
  ['tests/ui/test_which_key_preferences_page.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_which_key_preferences_page.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [qt6_dep, gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_which_key_preferences_page', test_which_key_preferences_page,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_full_ui_visual_audit = executable('test_full_ui_visual_audit',
  ['tests/ui/test_full_ui_visual_audit.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_full_ui_visual_audit.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [qt6_dep, gridlock_ui_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_full_ui_visual_audit', test_full_ui_visual_audit,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_menu_bar_submenus = executable('test_menu_bar_submenus',
  ['tests/ui/test_menu_bar_submenus.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_menu_bar_submenus.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_menu_bar_submenus', test_menu_bar_submenus,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_dynamic_menu_caps = executable('test_dynamic_menu_caps',
  ['tests/ui/test_dynamic_menu_caps.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_dynamic_menu_caps.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_dynamic_menu_caps', test_dynamic_menu_caps,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_file_trust_workspace = executable('test_file_trust_workspace',
  ['tests/ui/test_file_trust_workspace.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_file_trust_workspace.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_file_trust_workspace', test_file_trust_workspace,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_execution_target_ui = executable('test_execution_target_ui',
  ['tests/ui/test_execution_target_ui.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_execution_target_ui.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_execution_target_ui', test_execution_target_ui,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_open_source_file_filters = executable('test_open_source_file_filters',
  ['tests/ui/test_open_source_file_filters.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_open_source_file_filters.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_open_source_file_filters', test_open_source_file_filters,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_run_config_parallel_templates = executable('test_run_config_parallel_templates',
  ['tests/ui/test_run_config_parallel_templates.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_run_config_parallel_templates.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_run_config_parallel_templates', test_run_config_parallel_templates,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_launch_config_style_and_a11y = executable('test_launch_config_style_and_a11y',
  ['tests/ui/test_launch_config_style_and_a11y.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_launch_config_style_and_a11y.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_launch_config_style_and_a11y', test_launch_config_style_and_a11y,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_launch_config_async_probes_and_a11y = executable('test_launch_config_async_probes_and_a11y',
  ['tests/ui/test_launch_config_async_probes_and_a11y.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_launch_config_async_probes_and_a11y.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_launch_config_async_probes_and_a11y', test_launch_config_async_probes_and_a11y,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_launch_config_workflow_fixes = executable('test_launch_config_workflow_fixes',
  ['tests/ui/test_launch_config_workflow_fixes.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_launch_config_workflow_fixes.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_launch_config_workflow_fixes', test_launch_config_workflow_fixes,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_launch_config_ux_upgrades = executable('test_launch_config_ux_upgrades',
  ['tests/ui/test_launch_config_ux_upgrades.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_launch_config_ux_upgrades.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_launch_config_ux_upgrades', test_launch_config_ux_upgrades,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_alt_b_shortcut_collision = executable('test_alt_b_shortcut_collision',
  ['tests/ui/test_alt_b_shortcut_collision.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_alt_b_shortcut_collision.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_alt_b_shortcut_collision', test_alt_b_shortcut_collision,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_testbed_e2e_regressions = executable('test_testbed_e2e_regressions',
  ['tests/ui/test_testbed_e2e_regressions.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_testbed_e2e_regressions.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_testbed_e2e_regressions', test_testbed_e2e_regressions,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_recovery_journal_discard_and_virtual = executable('test_recovery_journal_discard_and_virtual',
  ['tests/ui/test_recovery_journal_discard_and_virtual.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_recovery_journal_discard_and_virtual.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_recovery_journal_discard_and_virtual', test_recovery_journal_discard_and_virtual,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_multiwindow_popout_ownership = executable('test_multiwindow_popout_ownership',
  ['tests/ui/test_multiwindow_popout_ownership.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_multiwindow_popout_ownership.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_multiwindow_popout_ownership', test_multiwindow_popout_ownership,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_tutorial_breakpoint_injection = executable('test_tutorial_breakpoint_injection',
  ['tests/ui/test_tutorial_breakpoint_injection.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_tutorial_breakpoint_injection.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_tutorial_breakpoint_injection', test_tutorial_breakpoint_injection,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_simd_register_view_layout = executable('test_simd_register_view_layout',
  ['tests/ui/test_simd_register_view_layout.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_simd_register_view_layout.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_simd_register_view_layout', test_simd_register_view_layout,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_preferences_icons = executable('test_preferences_icons',
  ['tests/ui/test_preferences_icons.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_preferences_icons.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_preferences_icons', test_preferences_icons,
  env: ['QT_QPA_PLATFORM=offscreen'])

test_open_project_from_build_file = executable('test_open_project_from_build_file',
  ['tests/ui/test_open_project_from_build_file.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_open_project_from_build_file.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_open_project_from_build_file', test_open_project_from_build_file,
  env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_file_icon_registry_tests = executable('gridlock_file_icon_registry_tests',
  ['tests/ui/test_file_icon_registry.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_file_icon_registry.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('file_icon_registry_tests', gridlock_file_icon_registry_tests,
  env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lexer_registry_and_open_closed_tests = executable('gridlock_lexer_registry_and_open_closed_tests',
  ['tests/ui/test_lexer_registry_and_open_closed.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_lexer_registry_and_open_closed.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('lexer_registry_and_open_closed_tests', gridlock_lexer_registry_and_open_closed_tests,
  env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_ui_docks_and_terminal_tests = executable('gridlock_ui_docks_and_terminal_tests',
  ['tests/ui/test_ui_docks_and_terminal.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_ui_docks_and_terminal.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('ui_docks_and_terminal_tests', gridlock_ui_docks_and_terminal_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

gridlock_automation_harness_tests = executable('gridlock_automation_harness_tests',
  [
    'tests/ui/test_automation_harness.cpp',
    'src/automation/TestGenerator.cpp',
    'src/automation/GridLockAutomationRunner.cpp',
  ],
  qt6.compile_moc(
    headers : ['src/automation/GridLockAutomationRunner.hpp'],
    sources : ['tests/ui/test_automation_harness.cpp'],
    dependencies : qt6_dep,
  ),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('automation_harness_tests', gridlock_automation_harness_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

gridlock_pointer_graph_and_decompiler_tests = executable('gridlock_pointer_graph_and_decompiler_tests',
  ['tests/ui/test_pointer_graph_and_decompiler.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_pointer_graph_and_decompiler.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('pointer_graph_and_decompiler_tests', gridlock_pointer_graph_and_decompiler_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

gridlock_mem_reg_watch_hardening_tests = executable('gridlock_mem_reg_watch_hardening_tests',
  ['tests/ui/test_mem_reg_watch_hardening.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_mem_reg_watch_hardening.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('mem_reg_watch_hardening_tests', gridlock_mem_reg_watch_hardening_tests,
  env: ['QT_QPA_PLATFORM=offscreen'], is_parallel: false)

gridlock_batch_mode_tests = executable('gridlock_batch_mode_tests',
  ['tests/core/test_batch_mode.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_batch_mode.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : ['-DGRIDLOCK_BIN_PATH="' + gridlock_exe.full_path() + '"'],
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('batch_mode_tests', gridlock_batch_mode_tests,
  depends : [gridlock_exe],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_batch_lua_tests = executable('gridlock_batch_lua_tests',
  ['tests/core/test_batch_lua_runner.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_batch_lua_runner.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : ['-DGRIDLOCK_BIN_PATH="' + gridlock_exe.full_path() + '"'],
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('batch_lua_runner_tests', gridlock_batch_lua_tests,
  depends : [gridlock_exe],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_slurm_and_remote_target_tests = executable('gridlock_slurm_and_remote_target_tests',
  ['tests/core/test_slurm_and_remote_target.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_slurm_and_remote_target.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('slurm_and_remote_target_tests', gridlock_slurm_and_remote_target_tests,
  env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false,
)

gridlock_mcp_tests = executable('gridlock_mcp_tests',
  ['tests/mcp/test_mcp_server.cpp'],
  qt6.compile_moc(sources : 'tests/mcp/test_mcp_server.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_hpc_dep, gridlock_plugins_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('mcp_server_tests', gridlock_mcp_tests,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_mcp_plugins_and_e2e_tests = executable('gridlock_mcp_plugins_and_e2e_tests',
  ['tests/mcp/test_mcp_plugins_and_e2e.cpp'],
  qt6.compile_moc(sources : 'tests/mcp/test_mcp_plugins_and_e2e.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : [
    '-DGRIDLOCK_BIN_PATH="' + gridlock_exe.full_path() + '"',
    '-DGRIDLOCK_SOURCE_DIR="' + meson.current_source_dir() + '"',
    '-DGRIDLOCK_PLAYGROUND_INCLUDE_DIR="' + meson.current_source_dir() + '/include"',
  ] + (have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : []),
  dependencies : [gridlock_hpc_dep, gridlock_plugins_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('mcp_plugins_and_e2e_tests', gridlock_mcp_plugins_and_e2e_tests,
  depends : [gridlock_exe] + (have_lua ? [gridlock_lua_plugin] : []),
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_project_scaffolder_tests = executable('gridlock_project_scaffolder_tests', ['tests/core/test_project_scaffolder.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_project_scaffolder.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('project_scaffolder_tests', gridlock_project_scaffolder_tests, env: ['QT_QPA_PLATFORM=offscreen'])

test_keybinding_trie_manager = executable('test_keybinding_trie_manager', ['tests/core/test_keybinding_trie_manager.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_keybinding_trie_manager.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, gridlock_plugins_dep, qt6_test_dep], build_by_default : false)
test('test_keybinding_trie_manager', test_keybinding_trie_manager, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_code_folding_tests = executable('gridlock_code_folding_tests', ['tests/core/test_code_folding.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_code_folding.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('gridlock_code_folding_tests', gridlock_code_folding_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_workspace_replace_tests = executable('gridlock_workspace_replace_tests', ['tests/core/test_workspace_replace.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_workspace_replace.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('workspace_replace_tests', gridlock_workspace_replace_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_code_actions_tests = executable('gridlock_lsp_code_actions_tests', ['tests/core/test_lsp_code_actions.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_code_actions.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_code_actions_tests', gridlock_lsp_code_actions_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_polyglot_lsp_client_tests = executable('gridlock_polyglot_lsp_client_tests', ['tests/core/test_polyglot_lsp_client.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_polyglot_lsp_client.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('test_polyglot_lsp_client', gridlock_polyglot_lsp_client_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_client_registry_tests = executable('gridlock_lsp_client_registry_tests', ['tests/core/test_lsp_client_registry.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_client_registry.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('test_lsp_client_registry', gridlock_lsp_client_registry_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_symbol_hover_tests = executable('gridlock_lsp_symbol_hover_tests', ['tests/ui/test_lsp_symbol_hover.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_lsp_symbol_hover.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('test_lsp_symbol_hover', gridlock_lsp_symbol_hover_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_find_references_tests = executable('gridlock_lsp_find_references_tests', ['tests/ui/test_lsp_find_references.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_lsp_find_references.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('test_lsp_find_references', gridlock_lsp_find_references_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_code_actions_ui_tests = executable('gridlock_lsp_code_actions_ui_tests', ['tests/core/test_lsp_code_actions_ui.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_code_actions_ui.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_code_actions_ui_tests', gridlock_lsp_code_actions_ui_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_inlay_hints_tests = executable('gridlock_lsp_inlay_hints_tests', ['tests/core/test_lsp_inlay_hints.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_inlay_hints.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_inlay_hints_tests', gridlock_lsp_inlay_hints_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_completion_popup_tests = executable('gridlock_lsp_completion_popup_tests', ['tests/core/test_lsp_completion_popup.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_completion_popup.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_completion_popup_tests', gridlock_lsp_completion_popup_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_signature_help_tests = executable('gridlock_lsp_signature_help_tests', ['tests/core/test_lsp_signature_help.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_signature_help.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_signature_help_tests', gridlock_lsp_signature_help_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_hierarchy_tests = executable('gridlock_lsp_hierarchy_tests', ['tests/core/test_lsp_hierarchy.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_hierarchy.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_hierarchy_tests', gridlock_lsp_hierarchy_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_lsp_semantic_tokens_tests = executable('gridlock_lsp_semantic_tokens_tests', ['tests/core/test_lsp_semantic_tokens.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_semantic_tokens.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('lsp_semantic_tokens_tests', gridlock_lsp_semantic_tokens_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_launch_config_tests = executable('gridlock_launch_config_tests', ['tests/core/test_launch_config.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_launch_config.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('launch_config_tests', gridlock_launch_config_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_execution_targets_tests = executable('gridlock_execution_targets_tests', ['tests/core/test_execution_targets.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_execution_targets.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('execution_targets_tests', gridlock_execution_targets_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_build_profiles_tests = executable('gridlock_build_profiles_tests', ['tests/core/test_build_profiles.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_build_profiles.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('build_profiles_tests', gridlock_build_profiles_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_make_autotools_tests = executable('gridlock_make_autotools_tests', ['tests/core/test_make_autotools.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_make_autotools.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('make_autotools_tests', gridlock_make_autotools_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_toolchain_builds_tests = executable('gridlock_toolchain_builds_tests', ['tests/core/test_toolchain_builds.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_toolchain_builds.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('toolchain_builds_tests', gridlock_toolchain_builds_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_build_trust_and_shell_safety_tests = executable('gridlock_build_trust_and_shell_safety_tests',
  ['tests/core/test_build_trust_and_shell_safety.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_build_trust_and_shell_safety.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('build_trust_and_shell_safety_tests', gridlock_build_trust_and_shell_safety_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_git_and_plugin_security_tests = executable('gridlock_git_and_plugin_security_tests',
  ['tests/core/test_git_and_plugin_security.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_and_plugin_security.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_plugins_dep, qt6_test_dep], build_by_default : false)
test('git_and_plugin_security_tests', gridlock_git_and_plugin_security_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_debugger_safe_init_and_fifo_tests = executable('gridlock_debugger_safe_init_and_fifo_tests',
  ['tests/core/test_debugger_safe_init_and_fifo.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_debugger_safe_init_and_fifo.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep], build_by_default : false)
test('debugger_safe_init_and_fifo_tests', gridlock_debugger_safe_init_and_fifo_tests, env: ['QT_QPA_PLATFORM=offscreen'])

test_debugger_autoload_console_and_stop = executable('test_debugger_autoload_console_and_stop',
  ['tests/core/test_debugger_autoload_console_and_stop.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_debugger_autoload_console_and_stop.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('test_debugger_autoload_console_and_stop', test_debugger_autoload_console_and_stop, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_rust_odin_zig_dialog_security_tests = executable('gridlock_rust_odin_zig_dialog_security_tests',
  ['tests/ui/test_rust_odin_zig_dialog_security.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_rust_odin_zig_dialog_security.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('rust_odin_zig_dialog_security_tests', gridlock_rust_odin_zig_dialog_security_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_plugin_abi_tests = executable('gridlock_plugin_abi_tests',
  ['tests/core/test_plugin_abi.cpp'],
  processed_plugin_abi_test_files,
  include_directories : inc,
  cpp_args : ['-DGRIDLOCK_PLUGIN_ABI_STANDALONE_MAIN'],
  dependencies : [gridlock_plugins_dep, qt6_test_dep],
  build_by_default : false,
)
test('plugin_abi_tests', gridlock_plugin_abi_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_plugin_abi_v2_tests = executable('gridlock_plugin_abi_v2_tests',
  ['tests/core/test_plugin_abi_v2.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_plugin_abi_v2.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_plugins_dep, qt6_test_dep],
  build_by_default : false,
)
test('plugin_abi_v2_tests', gridlock_plugin_abi_v2_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_plugin_lang_providers_tests = executable('gridlock_plugin_lang_providers_tests',
  ['tests/ui/test_plugin_lang_providers.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_plugin_lang_providers.cpp', dependencies : qt6_dep),
  cpp_args : ['-DGRIDLOCK_TEST_INCLUDE_DIR="' + meson.current_source_dir() + '/include"'],
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('plugin_lang_providers_tests', gridlock_plugin_lang_providers_tests, env: ['QT_QPA_PLATFORM=offscreen'])

test_plugin_abi_v22_ide_hooks = executable('test_plugin_abi_v22_ide_hooks',
  ['tests/core/test_plugin_abi_v22_ide_hooks.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_plugin_abi_v22_ide_hooks.cpp', dependencies : qt6_dep),
  cpp_args : ['-DGRIDLOCK_TEST_INCLUDE_DIR="' + meson.current_source_dir() + '/include"'],
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_plugin_abi_v22_ide_hooks', test_plugin_abi_v22_ide_hooks, env: ['QT_QPA_PLATFORM=offscreen'])

test_plugin_language_pack_c99 = executable('test_plugin_language_pack_c99',
  ['tests/core/test_plugin_language_pack_c99.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_plugin_language_pack_c99.cpp', dependencies : qt6_dep),
  cpp_args : [
    '-DGRIDLOCK_TEST_INCLUDE_DIR="' + meson.current_source_dir() + '/include"',
    '-DGRIDLOCK_LANG_PACK_TEMPLATE_SRC="' + meson.current_source_dir() + '/plugins/examples/lang_pack_template/lang_pack_template.c"',
    '-DGRIDLOCK_EXAMPLE_LANG_PACK_SO="' + example_lang_pack_template.full_path() + '"',
  ],
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_plugin_language_pack_c99', test_plugin_language_pack_c99,
  depends : [example_lang_pack_template],
  env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_struct_layouts_tests = executable('gridlock_struct_layouts_tests',
  ['tests/core/test_struct_layouts.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_struct_layouts.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, gridlock_plugins_dep, gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('struct_layouts_tests', gridlock_struct_layouts_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_plugin_manager_tests = executable('gridlock_plugin_manager_tests',
  ['tests/core/test_plugin_manager.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_plugin_manager.cpp', dependencies : qt6_dep),
  cpp_args : [
    '-DGRIDLOCK_TEST_DUMMY_PLUGIN_SO="' + test_dummy_plugin.full_path() + '"',
    '-DGRIDLOCK_TEST_BAD_ABI_PLUGIN_SO="' + test_bad_abi_plugin.full_path() + '"',
    '-DGRIDLOCK_TEST_DUMMY_PLUGIN_SRC="' + meson.current_source_dir() + '/tests/core/test_dummy_plugin.c"',
    '-DGRIDLOCK_TEST_INCLUDE_DIR="' + meson.current_source_dir() + '/include"',
    '-DGRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO="' + example_sparse_matrix_viz.full_path() + '"',
  ] + (have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : []),
  dependencies : [gridlock_plugins_dep, qt6_test_dep],
  build_by_default : false,
)
test('plugin_manager_tests', gridlock_plugin_manager_tests,
  depends : [test_dummy_plugin, test_bad_abi_plugin, example_sparse_matrix_viz] + (have_lua ? [gridlock_lua_plugin] : []),
  env: ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_capstone_decoder_tests = executable('gridlock_capstone_decoder_tests', ['tests/core/test_capstone_decoder.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_capstone_decoder.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep], build_by_default : false)
test('capstone_decoder_tests', gridlock_capstone_decoder_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_libdw_dwarf_tests = executable('gridlock_libdw_dwarf_tests', ['tests/hpc/test_libdw_dwarf.cpp'],
  qt6.compile_moc(sources : 'tests/hpc/test_libdw_dwarf.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep], build_by_default : false)
test('libdw_dwarf_tests', gridlock_libdw_dwarf_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_gdb_crash_tests = executable('gridlock_gdb_crash_tests', ['tests/hpc/test_gdb_crash_resilience.cpp'],
  qt6.compile_moc(sources : 'tests/hpc/test_gdb_crash_resilience.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, qt6_test_dep], build_by_default : false)
test('gdb_crash_resilience_tests', gridlock_gdb_crash_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_fs_resilience_tests = executable('gridlock_fs_resilience_tests', ['tests/core/test_filesystem_resilience.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_filesystem_resilience.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('filesystem_resilience_tests', gridlock_fs_resilience_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_state_recovery_tests = executable('gridlock_state_recovery_tests', ['tests/core/test_state_recovery.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_state_recovery.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('state_recovery_tests', gridlock_state_recovery_tests, env: ['QT_QPA_PLATFORM=offscreen'])

test_search_everywhere_extensions = executable('test_search_everywhere_extensions', ['tests/core/test_search_everywhere_extensions.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_search_everywhere_extensions.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('test_search_everywhere_extensions', test_search_everywhere_extensions, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_ws_security_tests = executable('gridlock_ws_security_tests', ['tests/core/test_workspace_security.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_workspace_security.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep], build_by_default : false)
test('workspace_security_tests', gridlock_ws_security_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_debugger_lifetimes_tests = executable('gridlock_debugger_lifetimes_tests',
  ['tests/core/test_debugger_lifetimes.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_debugger_lifetimes.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_plugins_dep, gridlock_hpc_dep, gridlock_core_dep, qt6_test_dep],
  build_by_default : false)
test('debugger_lifetimes_tests', gridlock_debugger_lifetimes_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_tier1_leaf_tests = executable('gridlock_tier1_leaf_tests',
  ['tests/core/test_tier1_leaf_modules.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_tier1_leaf_modules.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_hpc_dep, gridlock_core_dep, qt6_test_dep],
  build_by_default : false)
test('tier1_leaf_modules_tests', gridlock_tier1_leaf_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_calculator_engine_tests = executable('gridlock_calculator_engine_tests',
  ['tests/core/test_calculator_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_calculator_engine.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false)
test('calculator_engine_tests', gridlock_calculator_engine_tests, env: ['QT_QPA_PLATFORM=offscreen'])

gridlock_init_lua_loader_tests = executable('gridlock_init_lua_loader_tests',
  ['tests/core/test_init_lua_loader.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_init_lua_loader.cpp', dependencies : qt6_dep),
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false)
test('init_lua_loader_tests', gridlock_init_lua_loader_tests, env: ['QT_QPA_PLATFORM=offscreen'])

if have_lua
  gridlock_lua_plugin_tests = executable('gridlock_lua_plugin_tests',
    ['tests/core/test_lua_plugin_host.cpp'],
    qt6.compile_moc(sources : 'tests/core/test_lua_plugin_host.cpp', dependencies : qt6_dep),
    cpp_args : [
      '-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"',
      '-DGRIDLOCK_MPI_WORKFLOW_LUA_SRC="' + meson.current_source_dir() + '/plugins/examples/mpi_workflow_lua/init.lua"',
    ],
    dependencies : [gridlock_plugins_dep, qt6_test_dep],
    build_by_default : false,
  )
  test('lua_plugin_tests', gridlock_lua_plugin_tests,
    depends : [gridlock_lua_plugin],
    env : ['QT_QPA_PLATFORM=offscreen'],
  )

  test_lua_git_patch_email = executable('test_lua_git_patch_email',
    ['tests/core/test_lua_git_patch_email.cpp'],
    qt6.compile_moc(sources : 'tests/core/test_lua_git_patch_email.cpp', dependencies : qt6_dep),
    cpp_args : [
      '-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"',
    ],
    dependencies : [gridlock_plugins_dep, qt6_test_dep],
    build_by_default : false,
  )
  test('test_lua_git_patch_email', test_lua_git_patch_email,
    depends : [gridlock_lua_plugin],
    env : ['QT_QPA_PLATFORM=offscreen'],
  )

  test_lua_file_color_highlight = executable('test_lua_file_color_highlight',
    ['tests/core/test_lua_file_color_highlight.cpp'],
    qt6.compile_moc(sources : 'tests/core/test_lua_file_color_highlight.cpp', dependencies : qt6_dep),
    cpp_args : [
      '-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"',
    ],
    dependencies : [gridlock_plugins_dep, qt6_test_dep],
    build_by_default : false,
  )
  test('test_lua_file_color_highlight', test_lua_file_color_highlight,
    depends : [gridlock_lua_plugin],
    env : ['QT_QPA_PLATFORM=offscreen'],
  )

  gridlock_lua_vm_lifetimes_tests = executable('gridlock_lua_vm_lifetimes_tests',
    ['tests/core/test_lua_vm_lifetimes.cpp'],
    qt6.compile_moc(sources : 'tests/core/test_lua_vm_lifetimes.cpp', dependencies : qt6_dep),
    include_directories : include_directories('include'),
    cpp_args : [
      '-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"',
    ],
    dependencies : [qt6_dep, qt6_test_dep],
    build_by_default : false,
  )
  test('lua_vm_lifetimes_tests', gridlock_lua_vm_lifetimes_tests,
    depends : [gridlock_lua_plugin],
    env : ['QT_QPA_PLATFORM=offscreen'],
  )
endif

gridlock_symbolic_breakpoints_tests = executable('gridlock_symbolic_breakpoints_tests',
  ['tests/core/test_symbolic_breakpoints.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_symbolic_breakpoints.cpp', dependencies : qt6_dep),
  cpp_args : have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : [],
  dependencies : [gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('symbolic_breakpoints_tests', gridlock_symbolic_breakpoints_tests,
  depends : have_lua ? [gridlock_lua_plugin] : [],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

if have_plugin_playground
  gridlock_plugin_playground_tests = executable('gridlock_plugin_playground_tests',
    ['tests/ui/test_ui_plugin_playground.cpp'],
    qt6.compile_moc(sources : 'tests/ui/test_ui_plugin_playground.cpp', dependencies : qt6_dep),
    compiled_resources,
    dependencies : [gridlock_ui_dep, qt6_test_dep],
    build_by_default : false,
  )
  playground_test_deps = have_lua ? [gridlock_lua_plugin] : []
  test('plugin_playground_tests', gridlock_plugin_playground_tests,
    depends : playground_test_deps,
    env : ['QT_QPA_PLATFORM=offscreen'],
  )
endif
editor_ui_suite_cpp_args = have_lua ? [
  '-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"',
] : []
editor_ui_suite_deps = have_lua ? [gridlock_lua_plugin] : []
test_editor_ui_suite = executable('test_editor_ui_suite',
  [
    'tests/ui/test_editor_ui_suite_main.cpp',
    'tests/ui/test_editor_viewport.cpp',
    'tests/ui/test_editor_controller.cpp',
    'tests/ui/test_editor_gutter.cpp',
    'tests/core/test_box_selection_and_batch_edits.cpp',
    'tests/ui/test_anchor_virt_lines.cpp',
  ],
  qt6.compile_moc(
    sources : [
      'tests/ui/test_editor_viewport.cpp',
      'tests/ui/test_editor_controller.cpp',
      'tests/ui/test_editor_gutter.cpp',
      'tests/core/test_box_selection_and_batch_edits.cpp',
      'tests/ui/test_anchor_virt_lines.cpp',
    ],
    dependencies : qt6_dep,
  ),
  include_directories : inc,
  dependencies : [gridlock_editor_ui_dep, gridlock_plugins_dep, qt6_test_dep],
  cpp_args : editor_ui_suite_cpp_args,
  build_by_default : false,
)
test('test_editor_ui_suite', test_editor_ui_suite,
  depends : editor_ui_suite_deps,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_editor_services_suite = executable('test_editor_services_suite',
  [
    'tests/services/test_editor_services_suite_main.cpp',
    'tests/services/test_treesitter_service.cpp',
    'tests/services/test_ast_outline_and_selection.cpp',
    'tests/services/test_sticky_scope_headers.cpp',
    'tests/services/test_inline_rank_lens.cpp',
    'tests/services/test_large_file_performance.cpp',
  ],
  qt6.compile_moc(
    sources : [
      'tests/services/test_treesitter_service.cpp',
      'tests/services/test_ast_outline_and_selection.cpp',
      'tests/services/test_sticky_scope_headers.cpp',
      'tests/services/test_inline_rank_lens.cpp',
      'tests/services/test_large_file_performance.cpp',
    ],
    dependencies : qt6_dep,
  ),
  include_directories : inc,
  dependencies : [gridlock_editor_services_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_editor_services_suite', test_editor_services_suite, env : ['QT_QPA_PLATFORM=offscreen'])

test_vim_suite = executable('test_vim_suite',
  [
    'tests/ui/test_vim_suite_main.cpp',
    'tests/ui/test_vim_motions.cpp',
    'tests/ui/test_vim_operators_textobjects.cpp',
    'tests/ui/test_vim_repeat_macros_ex.cpp',
  ],
  qt6.compile_moc(
    sources : [
      'tests/ui/test_vim_motions.cpp',
      'tests/ui/test_vim_operators_textobjects.cpp',
      'tests/ui/test_vim_repeat_macros_ex.cpp',
    ],
    dependencies : qt6_dep,
  ),
  compiled_resources,
  include_directories : inc,
  cpp_args : have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : [],
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_vim_suite', test_vim_suite,
  depends : have_lua ? [gridlock_lua_plugin] : [],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_emacs_mode = executable('test_emacs_mode',
  ['tests/ui/test_emacs_mode.cpp'],
  qt6.compile_moc(sources : ['tests/ui/test_emacs_mode.cpp'], dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_emacs_mode', test_emacs_mode, env : ['QT_QPA_PLATFORM=offscreen'])

test_split_syntax_highlighting = executable('test_split_syntax_highlighting',
  ['tests/ui/test_split_syntax_highlighting.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_split_syntax_highlighting.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_split_syntax_highlighting', test_split_syntax_highlighting, env : ['QT_QPA_PLATFORM=offscreen'])

test_qtawesome_icons = executable('test_qtawesome_icons',
  ['tests/ui/test_qtawesome_icons.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_qtawesome_icons.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_qtawesome_icons', test_qtawesome_icons, env : ['QT_QPA_PLATFORM=offscreen'])

test_theme_icon_search_path = executable('test_theme_icon_search_path',
  ['tests/ui/test_theme_icon_search_path.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_theme_icon_search_path.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_theme_icon_search_path', test_theme_icon_search_path, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_theme_importer_and_prefs_rollback = executable('test_theme_importer_and_prefs_rollback',
  ['tests/ui/test_theme_importer_and_prefs_rollback.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_theme_importer_and_prefs_rollback.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_theme_importer_and_prefs_rollback', test_theme_importer_and_prefs_rollback, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_layout_profile_state_persistence = executable('test_layout_profile_state_persistence',
  ['tests/ui/test_layout_profile_state_persistence.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_layout_profile_state_persistence.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_layout_profile_state_persistence', test_layout_profile_state_persistence, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_disasm_header_arch_and_symbol = executable('test_disasm_header_arch_and_symbol',
  ['tests/ui/test_disasm_header_arch_and_symbol.cpp', 'tests/support/FakeBackendCoordinator.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_disasm_header_arch_and_symbol.cpp', headers : 'tests/support/FakeBackendCoordinator.hpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : [inc, include_directories('tests')],
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_disasm_header_arch_and_symbol', test_disasm_header_arch_and_symbol, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_explorer_build_reg_and_highlight_root = executable('test_explorer_build_reg_and_highlight_root',
  ['tests/ui/test_explorer_build_reg_and_highlight_root.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_explorer_build_reg_and_highlight_root.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_explorer_build_reg_and_highlight_root', test_explorer_build_reg_and_highlight_root, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_chrome_button_weights = executable('test_chrome_button_weights',
  ['tests/ui/test_chrome_button_weights.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_chrome_button_weights.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_chrome_button_weights', test_chrome_button_weights, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_memview_theme_colors = executable('test_memview_theme_colors',
  ['tests/ui/test_memview_theme_colors.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_memview_theme_colors.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_memview_theme_colors', test_memview_theme_colors, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_input_vertical_alignment = executable('test_input_vertical_alignment',
  ['tests/ui/test_input_vertical_alignment.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_input_vertical_alignment.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_input_vertical_alignment', test_input_vertical_alignment, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_minimap_scrollbar_modes = executable('test_minimap_scrollbar_modes',
  ['tests/ui/test_minimap_scrollbar_modes.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_minimap_scrollbar_modes.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_minimap_scrollbar_modes', test_minimap_scrollbar_modes, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_keybindings_ux_polish = executable('test_keybindings_ux_polish',
  ['tests/ui/test_keybindings_ux_polish.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_keybindings_ux_polish.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_keybindings_ux_polish', test_keybindings_ux_polish, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_review_724_fixes = executable('test_review_724_fixes',
  ['tests/ui/test_review_724_fixes.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_review_724_fixes.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_review_724_fixes', test_review_724_fixes, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_plugin_settings_page = executable('test_plugin_settings_page',
  ['tests/ui/test_plugin_settings_page.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_plugin_settings_page.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_plugin_settings_page', test_plugin_settings_page, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_appearance_and_terminal_theme = executable('test_appearance_and_terminal_theme',
  ['tests/ui/test_appearance_and_terminal_theme.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_appearance_and_terminal_theme.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_appearance_and_terminal_theme', test_appearance_and_terminal_theme, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_light_themes_and_importer = executable('test_light_themes_and_importer',
  ['tests/ui/test_light_themes_and_importer.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_light_themes_and_importer.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_light_themes_and_importer', test_light_themes_and_importer, env : ['QT_QPA_PLATFORM=offscreen'], is_parallel : false)

test_disasm_breakpoint_gutter = executable('test_disasm_breakpoint_gutter',
  ['tests/ui/test_disasm_breakpoint_gutter.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_disasm_breakpoint_gutter.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  cpp_args : ['-DGRIDLOCK_SOURCE_DIR="' + meson.current_source_dir() + '"'],
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_disasm_breakpoint_gutter', test_disasm_breakpoint_gutter, env : ['QT_QPA_PLATFORM=offscreen'])

test_ui_bottom_dock_rail = executable('test_ui_bottom_dock_rail',
  ['tests/ui/test_ui_bottom_dock_rail.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_ui_bottom_dock_rail.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_ui_bottom_dock_rail', test_ui_bottom_dock_rail, env : ['QT_QPA_PLATFORM=offscreen'])

test_view_modes = executable('test_view_modes',
  ['tests/ui/test_view_modes.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_view_modes.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_view_modes', test_view_modes, env : ['QT_QPA_PLATFORM=offscreen'])

test_execution_control_ui = executable('test_execution_control_ui',
  [
    'tests/ui/test_execution_control_ui_main.cpp',
    'tests/ui/test_execution_control_dock.cpp',
    'tests/ui/test_event_point_dialog.cpp',
    'tests/ui/test_event_point_actions_ui.cpp',
    'tests/ui/test_timepoints.cpp',
    'tests/ui/test_execution_control_integration.cpp',
  ],
  qt6.compile_moc(
    sources : [
      'tests/ui/test_execution_control_dock.cpp',
      'tests/ui/test_event_point_dialog.cpp',
      'tests/ui/test_event_point_actions_ui.cpp',
      'tests/ui/test_timepoints.cpp',
      'tests/ui/test_execution_control_integration.cpp',
    ],
    dependencies : qt6_dep,
  ),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_execution_control_ui', test_execution_control_ui, env : ['QT_QPA_PLATFORM=offscreen'])

test_source_code_view_cutover = executable('test_source_code_view_cutover',
  ['tests/ui/test_source_code_view_cutover.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_source_code_view_cutover.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_source_code_view_cutover', test_source_code_view_cutover, env : ['QT_QPA_PLATFORM=offscreen'])

test_code_formatter = executable('test_code_formatter',
  ['tests/core/test_code_formatter.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_code_formatter.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [qt6_dep, qt6_test_dep, gridlock_editor_services_dep],
  build_by_default : false)
test('test_code_formatter', test_code_formatter, env : ['QT_QPA_PLATFORM=offscreen'])

test_header_source_switcher = executable('test_header_source_switcher',
  ['tests/core/test_header_source_switcher.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_header_source_switcher.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_header_source_switcher', test_header_source_switcher, env : ['QT_QPA_PLATFORM=offscreen'])

test_snippets = executable('test_snippets',
  ['tests/core/test_snippets.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_snippets.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, gridlock_editor_core_dep, qt6_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_snippets', test_snippets, env : ['QT_QPA_PLATFORM=offscreen'])

test_git_gutter = executable('test_git_gutter',
  ['tests/core/test_git_gutter.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_gutter.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, gridlock_editor_core_dep, qt6_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_git_gutter', test_git_gutter, env : ['QT_QPA_PLATFORM=offscreen'])

test_split_and_jump_history = executable('test_split_and_jump_history',
  ['tests/core/test_split_and_jump_history.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_split_and_jump_history.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_editor_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_split_and_jump_history', test_split_and_jump_history, env : ['QT_QPA_PLATFORM=offscreen'])

test_shell_syntax_highlighting = executable('test_shell_syntax_highlighting',
  ['tests/core/test_shell_syntax_highlighting.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_shell_syntax_highlighting.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_shell_syntax_highlighting', test_shell_syntax_highlighting, env : ['QT_QPA_PLATFORM=offscreen'])

test_makefile_syntax_highlighting = executable('test_makefile_syntax_highlighting',
  ['tests/core/test_makefile_syntax_highlighting.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_makefile_syntax_highlighting.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_makefile_syntax_highlighting', test_makefile_syntax_highlighting, env : ['QT_QPA_PLATFORM=offscreen'])

test_org_mode_core = executable('test_org_mode_core',
  ['tests/core/test_org_mode_core.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_org_mode_core.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_org_mode_core', test_org_mode_core, env : ['QT_QPA_PLATFORM=offscreen'])

test_org_mode_actions = executable('test_org_mode_actions',
  ['tests/core/test_org_mode_actions.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_org_mode_actions.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_org_mode_actions', test_org_mode_actions, env : ['QT_QPA_PLATFORM=offscreen'])

test_makefile_refactor_engine = executable('test_makefile_refactor_engine',
  ['tests/core/test_makefile_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_makefile_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_editor_services_dep, qt6_test_dep],
  build_by_default : false)
test('test_makefile_refactor_engine', test_makefile_refactor_engine, env : ['QT_QPA_PLATFORM=offscreen'])

test_cuda_hip_syntax_highlighting = executable('test_cuda_hip_syntax_highlighting',
  ['tests/core/test_cuda_hip_syntax_highlighting.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_cuda_hip_syntax_highlighting.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_cuda_hip_syntax_highlighting', test_cuda_hip_syntax_highlighting, env : ['QT_QPA_PLATFORM=offscreen'])

test_what_key_and_previews = executable('test_what_key_and_previews',
  ['tests/core/test_what_key_and_previews.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_what_key_and_previews.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_core_dep, gridlock_editor_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false)
test('test_what_key_and_previews', test_what_key_and_previews, env : ['QT_QPA_PLATFORM=offscreen'])

test_models_and_teardown = executable('test_models_and_teardown',
  ['tests/ui/test_ui_models_and_teardown.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_ui_models_and_teardown.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_models_and_teardown', test_models_and_teardown, env : ['QT_QPA_PLATFORM=offscreen'])

test_mainwindow_chrome_and_lifecycle = executable('test_mainwindow_chrome_and_lifecycle',
  ['tests/ui/test_ui_mainwindow_chrome_and_lifecycle.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_ui_mainwindow_chrome_and_lifecycle.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_mainwindow_chrome_and_lifecycle', test_mainwindow_chrome_and_lifecycle, env : ['QT_QPA_PLATFORM=offscreen'])

test_lazy_view_binding_contracts = executable('test_lazy_view_binding_contracts',
  ['tests/ui/test_lazy_view_binding_contracts.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_lazy_view_binding_contracts.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_lazy_view_binding_contracts', test_lazy_view_binding_contracts, env : ['QT_QPA_PLATFORM=offscreen'])

test_plugin_buf_engine_bridge = executable('test_plugin_buf_engine_bridge',
  ['tests/ui/test_plugin_buf_engine_bridge.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_plugin_buf_engine_bridge.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_plugin_buf_engine_bridge', test_plugin_buf_engine_bridge, env : ['QT_QPA_PLATFORM=offscreen'])

gridlock_mpi_collective_analyzer_tests = executable('gridlock_mpi_collective_analyzer_tests',
  ['tests/core/test_mpi_collective_analyzer.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_mpi_collective_analyzer.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : [],
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('mpi_collective_analyzer_tests', gridlock_mpi_collective_analyzer_tests,
  depends : have_lua ? [gridlock_lua_plugin] : [],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_mpi_queue_analyzer_tests = executable('gridlock_mpi_queue_analyzer_tests',
  ['tests/core/test_mpi_queue_analyzer.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_mpi_queue_analyzer.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : (have_lua ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : [])
    + ['-DGRIDLOCK_MPI_PINGPONG_SRC="' + meson.current_source_dir() + '/tests/scripts/mpi_pingpong.cpp"']
    + pmpi_build_cpp_args,
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('mpi_queue_analyzer_tests', gridlock_mpi_queue_analyzer_tests,
  depends : (have_lua ? [gridlock_lua_plugin] : []) + (have_pmpi_sidecar ? [gridlock_pmpi_sidecar] : []),
  env : ['QT_QPA_PLATFORM=offscreen'],
)

os_threads_test_cpp_args = pthread_build_cpp_args
os_threads_test_depends = have_pthread_sidecar ? [gridlock_pthread_sidecar] : []
if have_pthread_sidecar
  pthread_contention_smoke = executable('pthread_contention_smoke',
    ['tests/scripts/pthread_contention_smoke.c'],
    dependencies : [pt_threads_dep],
    build_by_default : false,
  )
  os_threads_test_cpp_args += ['-DGRIDLOCK_PTHREAD_SMOKE_BIN="' + pthread_contention_smoke.full_path() + '"']
  os_threads_test_depends += [pthread_contention_smoke]
endif
gridlock_os_threads_and_deadlock_tests = executable('gridlock_os_threads_and_deadlock_tests',
  ['tests/hpc/test_os_threads_and_deadlock.cpp'],
  qt6.compile_moc(sources : 'tests/hpc/test_os_threads_and_deadlock.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : os_threads_test_cpp_args,
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('os_threads_and_deadlock_tests', gridlock_os_threads_and_deadlock_tests,
  depends : os_threads_test_depends,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_notes_service = executable('test_git_notes_service',
  ['tests/core/test_git_notes_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_notes_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_git_notes_service', test_git_notes_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_power_ops_service = executable('test_git_power_ops_service',
  ['tests/core/test_git_power_ops_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_power_ops_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_git_power_ops_service', test_git_power_ops_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_setup_config_service = executable('test_git_setup_config_service',
  ['tests/core/test_git_setup_config_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_setup_config_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_setup_config_service', test_git_setup_config_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_workflow_service = executable('test_git_workflow_service',
  ['tests/core/test_git_workflow_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_workflow_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_workflow_service', test_git_workflow_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_patch_email_service = executable('test_git_patch_email_service',
  ['tests/core/test_git_patch_email_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_patch_email_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_patch_email_service', test_git_patch_email_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_admin_service = executable('test_git_admin_service',
  ['tests/core/test_git_admin_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_admin_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_admin_service', test_git_admin_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_plumbing_service = executable('test_git_plumbing_service',
  ['tests/core/test_git_plumbing_service.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_plumbing_service.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_plumbing_service', test_git_plumbing_service,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_commit_graph = executable('test_git_commit_graph',
  ['tests/core/test_git_commit_graph.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_git_commit_graph.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_git_commit_graph', test_git_commit_graph,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_dock_ui = executable('test_git_dock_ui',
  ['tests/ui/test_git_dock_ui.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_git_dock_ui.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_git_dock_ui', test_git_dock_ui,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_git_diff_and_conflicts = executable('test_git_diff_and_conflicts',
  ['tests/ui/test_git_diff_and_conflicts.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_git_diff_and_conflicts.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_git_diff_and_conflicts', test_git_diff_and_conflicts,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

git_detachable_lua_args = lua_dep.found() ? ['-DGRIDLOCK_LUA_PLUGIN_SO="' + gridlock_lua_plugin.full_path() + '"'] : []
git_detachable_deps = [gridlock_ui_dep, gridlock_plugins_dep, gridlock_core_dep, qt6_test_dep]
test_git_detachable_panes = executable('test_git_detachable_panes',
  ['tests/ui/test_git_detachable_panes.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_git_detachable_panes.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  cpp_args : git_detachable_lua_args,
  dependencies : git_detachable_deps,
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_git_detachable_panes', test_git_detachable_panes,
  depends : lua_dep.found() ? [gridlock_lua_plugin] : [],
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_validator = executable('test_refactor_validator',
  ['tests/core/test_refactor_validator.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_refactor_validator.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_refactor_validator', test_refactor_validator,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_structural_ast_refactor_core = executable('test_structural_ast_refactor_core',
  ['tests/core/test_structural_ast_refactor_core.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_structural_ast_refactor_core.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_structural_ast_refactor_core', test_structural_ast_refactor_core,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_rust_refactor_engine = executable('test_rust_refactor_engine',
  ['tests/core/test_rust_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_rust_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_rust_refactor_engine', test_rust_refactor_engine,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_clangd_gpu_sdk_gating = executable('test_clangd_gpu_sdk_gating',
  ['tests/core/test_clangd_gpu_sdk_gating.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_clangd_gpu_sdk_gating.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_clangd_gpu_sdk_gating', test_clangd_gpu_sdk_gating,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_zig_refactor_engine = executable('test_zig_refactor_engine',
  ['tests/core/test_zig_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_zig_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_zig_refactor_engine', test_zig_refactor_engine,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_odin_refactor_engine = executable('test_odin_refactor_engine',
  ['tests/core/test_odin_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_odin_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_odin_refactor_engine', test_odin_refactor_engine,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_asm_refactor_engine = executable('test_asm_refactor_engine',
  ['tests/core/test_asm_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_asm_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_asm_refactor_engine', test_asm_refactor_engine,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_asm_refactor_gates = executable('test_asm_refactor_gates',
  ['tests/core/test_asm_refactor_gates.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_asm_refactor_gates.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_asm_refactor_gates', test_asm_refactor_gates,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_registry = executable('test_refactor_registry',
  ['tests/core/test_refactor_registry.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_refactor_registry.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_refactor_registry', test_refactor_registry,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_languages = executable('test_refactor_languages',
  ['tests/core/test_refactor_languages.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_refactor_languages.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_refactor_languages', test_refactor_languages,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_lsp_refactor_adapter = executable('test_lsp_refactor_adapter',
  ['tests/core/test_lsp_refactor_adapter.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_lsp_refactor_adapter.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_lsp_refactor_adapter', test_lsp_refactor_adapter,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_extract_refactor_engine = executable('test_extract_refactor_engine',
  ['tests/core/test_extract_refactor_engine.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_extract_refactor_engine.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_extract_refactor_engine', test_extract_refactor_engine,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_constructor_generator = executable('test_constructor_generator',
  ['tests/core/test_constructor_generator.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_constructor_generator.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_constructor_generator', test_constructor_generator,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_special_members_generator = executable('test_special_members_generator',
  ['tests/core/test_special_members_generator.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_special_members_generator.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_special_members_generator', test_special_members_generator,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_comparison_operator_generator = executable('test_comparison_operator_generator',
  ['tests/core/test_comparison_operator_generator.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_comparison_operator_generator.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_comparison_operator_generator', test_comparison_operator_generator,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_header_source_mover = executable('test_header_source_mover',
  ['tests/core/test_header_source_mover.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_header_source_mover.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_header_source_mover', test_header_source_mover,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_editor_integration = executable('test_refactor_editor_integration',
  ['tests/ui/test_refactor_editor_integration.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_refactor_editor_integration.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_refactor_editor_integration', test_refactor_editor_integration,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_dialogs = executable('test_refactor_dialogs',
  ['tests/ui/test_refactor_dialogs.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_refactor_dialogs.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_refactor_dialogs', test_refactor_dialogs,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_refactor_e2e = executable('test_refactor_e2e',
  ['tests/ui/test_refactor_e2e.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_refactor_e2e.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_refactor_e2e', test_refactor_e2e,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_file_color_highlight = executable('test_file_color_highlight',
  ['tests/core/test_file_color_highlight.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_file_color_highlight.cpp', dependencies : qt6_dep),
  compiled_resources,
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_file_color_highlight', test_file_color_highlight,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_register_simd_and_mpir = executable('test_register_simd_and_mpir',
  ['tests/core/test_register_simd_and_mpir.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_register_simd_and_mpir.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_register_simd_and_mpir', test_register_simd_and_mpir,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_elf_assembly_variables = executable('test_elf_assembly_variables',
  ['tests/core/test_elf_assembly_variables.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_elf_assembly_variables.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_elf_assembly_variables', test_elf_assembly_variables,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_process_runner = executable('test_process_runner',
  ['tests/core/test_process_runner.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_process_runner.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_process_runner', test_process_runner,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_build_system_registry = executable('test_build_system_registry',
  ['tests/core/test_build_system_registry.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_build_system_registry.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_build_system_registry', test_build_system_registry,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_extra_core_build_providers = executable('test_extra_core_build_providers',
  ['tests/core/test_extra_core_build_providers.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_extra_core_build_providers.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_core_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_extra_core_build_providers', test_extra_core_build_providers,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_backend_coordinator_polymorphism = executable('test_backend_coordinator_polymorphism',
  [
    'tests/core/test_backend_coordinator_polymorphism.cpp',
    'tests/support/FakeBackendCoordinator.cpp',
  ],
  qt6.compile_moc(
    headers : 'tests/support/FakeBackendCoordinator.hpp',
    sources : 'tests/core/test_backend_coordinator_polymorphism.cpp',
    dependencies : qt6_dep,
  ),
  include_directories : [inc, include_directories('tests')],
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_backend_coordinator_polymorphism', test_backend_coordinator_polymorphism,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_cleanup_wiring = executable('test_cleanup_wiring',
  [
    'tests/core/test_cleanup_wiring.cpp',
    'tests/support/FakeBackendCoordinator.cpp',
  ],
  qt6.compile_moc(
    headers : 'tests/support/FakeBackendCoordinator.hpp',
    sources : 'tests/core/test_cleanup_wiring.cpp',
    dependencies : qt6_dep,
  ),
  include_directories : [inc, include_directories('tests')],
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_cleanup_wiring', test_cleanup_wiring,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_fp_diagnostics = executable('test_fp_diagnostics',
  ['tests/core/test_fp_diagnostics.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_fp_diagnostics.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_fp_diagnostics', test_fp_diagnostics,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_fortran_toolchain = executable('test_fortran_toolchain',
  ['tests/core/test_fortran_toolchain.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_fortran_toolchain.cpp', dependencies : qt6_dep),
  include_directories : inc,
  cpp_args : ['-DGRIDLOCK_SOURCE_DIR="' + meson.current_source_dir() + '"'],
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_fortran_toolchain', test_fortran_toolchain,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_hardware_topology = executable('test_hardware_topology',
  ['tests/core/test_hardware_topology.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_hardware_topology.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_hardware_topology', test_hardware_topology,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_execution_control_core = executable('test_execution_control_core',
  ['tests/core/test_execution_control_core.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_execution_control_core.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_hpc_dep, qt6_test_dep],
  build_by_default : false,
)
test('test_execution_control_core', test_execution_control_core,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

test_dap_eventpoints_and_checkpoints = executable('test_dap_eventpoints_and_checkpoints',
  ['tests/core/test_dap_eventpoints_and_checkpoints.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_dap_eventpoints_and_checkpoints.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('test_dap_eventpoints_and_checkpoints', test_dap_eventpoints_and_checkpoints,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_concurrency_and_marshaling_tests = executable('gridlock_concurrency_and_marshaling_tests',
  ['tests/core/test_concurrency_and_marshaling.cpp'],
  qt6.compile_moc(sources : 'tests/core/test_concurrency_and_marshaling.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, gridlock_hpc_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('concurrency_and_marshaling_tests', gridlock_concurrency_and_marshaling_tests,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

gridlock_editor_vim_correctness_tests = executable('gridlock_editor_vim_correctness_tests',
  ['tests/ui/test_editor_vim_correctness.cpp'],
  qt6.compile_moc(sources : 'tests/ui/test_editor_vim_correctness.cpp', dependencies : qt6_dep),
  include_directories : inc,
  dependencies : [gridlock_ui_dep, gridlock_plugins_dep, qt6_test_dep],
  build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
  build_by_default : false,
)
test('editor_vim_correctness_tests', gridlock_editor_vim_correctness_tests,
  env : ['QT_QPA_PLATFORM=offscreen'],
)

endif

mpicc_prog = find_program('mpicc', required: false)
if mpicc_prog.found()
  custom_target('mpi_mm_bin',
    input: 'tutorial/mpi_mm.c',
    output: 'mpi_mm',
    command: [mpicc_prog, '-g', '-O0', '@INPUT@', '-o', '@OUTPUT@'],
    build_by_default: true,
  )
endif

mpicxx_prog = find_program('mpicxx', required: false)
if mpicxx_prog.found()
  custom_target('catchpoint_exceptions_bin',
    input: 'tutorial/catchpoint_exceptions.cpp',
    output: 'catchpoint_exceptions',
    command: [mpicxx_prog, '-g', '-O0', '@INPUT@', '-o', '@OUTPUT@'],
    build_by_default: true,
  )
endif

mpif90_prog = find_program('mpif90', required: false)
gfortran_prog = find_program('gfortran', required: false)
if mpif90_prog.found() and gfortran_prog.found()
  custom_target('stencil_omp_bin',
    input: 'tutorial/stencil_omp.f90',
    output: 'stencil_omp',
    command: [mpif90_prog, '-g', '-O0', '-fopenmp', '-Wall', '-Wextra', '-fcheck=bounds,do,mem', '@INPUT@', '-o', '@OUTPUT@'],
    build_by_default: true,
  )
endif

subdir('tutorial')
install_subdir('tutorial', install_dir : get_option('datadir') / 'gridlock')
install_subdir('docs/reference', install_dir : get_option('datadir') / 'gridlock/docs')

# ---------------------------------------------------------------------------
# Manual user-initiated sanitizer stress-soak targets (excluded from default
# builds, meson test, ninja install, AppImage packaging, and GitHub Releases)
# ---------------------------------------------------------------------------
fs = import('fs')
if fs.is_file('tests/stress/stress_soak.cpp')
  executable('gridlock_stress_soak',
    ['tests/stress/stress_soak.cpp'],
    compiled_resources,
    include_directories : inc,
    dependencies : [gridlock_ui_dep],
    build_rpath : '$ORIGIN/../lib:' + meson.current_source_dir() + '/external/Qt-Advanced-Stylesheets/build/lib',
    build_by_default : false,
    install : false,
  )
endif

if fs.is_file('tests/stress/mpi_chaos_target.cpp')
  if mpicxx_prog.found()
    custom_target('mpi_chaos_target',
      input : 'tests/stress/mpi_chaos_target.cpp',
      output : 'mpi_chaos_target',
      command : [mpicxx_prog, '-std=c++20', '-g', '-O1', '-DUSE_MPI=1', '@INPUT@', '-o', '@OUTPUT@'],
      build_by_default : false,
      install : false,
    )
  else
    executable('mpi_chaos_target',
      ['tests/stress/mpi_chaos_target.cpp'],
      build_by_default : false,
      install : false,
    )
  endif
endif
