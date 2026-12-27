/// @file ProjectScaffolderTemplates.hpp
/// @brief Internal source-code, build-manifest, Spack, and Slurm payload builders used by `ProjectScaffolder`.

#pragma once

#include "ProjectScaffolder.hpp"

#include <QList>

namespace gridlock::core::detail {

/// @brief Generates starter source code for `tmpl` referencing `targetId`.
[[nodiscard]] QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId);

/// @brief Generates a debug-ready `CMakeLists.txt` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates a debug-ready `meson.build` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates a portable `Makefile` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates starter source files for newer multi-file or non-MPI templates (`Cpp23`, `FortranFpm`, `RustCargo`, `OdinApp`, `ZigApp`).
[[nodiscard]] QList<ScaffoldedFilePreview> buildTemplateSourceFiles(ProjectTemplateId tmpl,
                                                                    BuildSystemKind buildSystem,
                                                                    const QString& targetId);

/// @brief Generates build manifest files for `Bazel`, `Ninja`, `Xmake`, `Fpm`, `Autotools`, `Cargo`, `Odin`, `Zig`, and `GenericScript`.
[[nodiscard]] QList<ScaffoldedFilePreview> buildExtendedBuildSystemFiles(ProjectTemplateId tmpl,
                                                                         BuildSystemKind buildSystem,
                                                                         const QString& targetId,
                                                                         const QString& srcRelPath);

/// @brief Generates a minimal `spack.yaml` environment manifest tailored to `tmpl`.
[[nodiscard]] QString buildSpackEnvironment(ProjectTemplateId tmpl, const QString& targetId);

/// @brief Generates a standard `.gitignore` template covering C/C++/Fortran/Rust/Odin/Zig/Bazel/Xmake artifacts.
[[nodiscard]] QString buildGitIgnore(ProjectTemplateId tmpl = ProjectTemplateId::MpiCpp);

/// @brief Generates an executable Slurm batch script launching `relOrAbsTarget` per `spec`.
[[nodiscard]] QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget);

/// @brief Returns the workspace-relative path of the starter source file for `tmpl`.
[[nodiscard]] QString primarySourceRelativePath(ProjectTemplateId tmpl);

/// @brief Returns the suggested 1-based starter breakpoint line for `tmpl`.
[[nodiscard]] int starterBreakpointLine(ProjectTemplateId tmpl);

}  // namespace gridlock::core::detail
