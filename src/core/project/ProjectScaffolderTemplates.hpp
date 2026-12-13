/// @file ProjectScaffolderTemplates.hpp
/// @brief Internal source-code, build-manifest, and Slurm batch script payload builders used by `ProjectScaffolder`.

#pragma once

#include "ProjectScaffolder.hpp"

namespace gridlock::core::detail {

/// @brief Generates starter source code for `tmpl` referencing `targetId`.
/// @param tmpl Project template identifier.
/// @param targetId Sanitized build target identifier.
/// @returns Starter source code string.
[[nodiscard]] QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId);

/// @brief Generates a debug-ready `CMakeLists.txt` building `targetId` from `srcRelPath`.
/// @param tmpl Project template identifier.
/// @param targetId Sanitized build target identifier.
/// @param srcRelPath Workspace-relative source file path.
/// @returns Generated `CMakeLists.txt` contents.
[[nodiscard]] QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates a debug-ready `meson.build` building `targetId` from `srcRelPath`.
/// @param tmpl Project template identifier.
/// @param targetId Sanitized build target identifier.
/// @param srcRelPath Workspace-relative source file path.
/// @returns Generated `meson.build` contents.
[[nodiscard]] QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates a portable `Makefile` building `targetId` from `srcRelPath`.
/// @param tmpl Project template identifier.
/// @param targetId Sanitized build target identifier.
/// @param srcRelPath Workspace-relative source file path.
/// @returns Generated `Makefile` contents.
[[nodiscard]] QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);

/// @brief Generates a standard HPC C/C++/Fortran `.gitignore` template.
/// @returns Generated `.gitignore` contents.
[[nodiscard]] QString buildGitIgnore();

/// @brief Generates an executable Slurm batch script launching `relOrAbsTarget` per `spec`.
/// @param spec Scaffold configuration containing rank count and launcher options.
/// @param relOrAbsTarget Target executable path for `srun`.
/// @returns Generated Slurm batch script contents.
[[nodiscard]] QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget);

/// @brief Returns the workspace-relative path of the starter source file for `tmpl`.
/// @param tmpl Project template identifier.
/// @returns Relative source path.
[[nodiscard]] QString primarySourceRelativePath(ProjectTemplateId tmpl);

/// @brief Returns the suggested 1-based starter breakpoint line for `tmpl`.
/// @param tmpl Project template identifier.
/// @returns Suggested 1-based line number.
[[nodiscard]] int starterBreakpointLine(ProjectTemplateId tmpl);

}  // namespace gridlock::core::detail
