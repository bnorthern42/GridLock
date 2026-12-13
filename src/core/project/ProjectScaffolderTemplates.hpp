// Internal source-code, build-manifest, and Slurm batch script payload builders
// used by `ProjectScaffolder`.

#pragma once

#include "ProjectScaffolder.hpp"

namespace gridlock::core::detail {

// Generates starter source code for `tmpl` referencing `targetId`.
[[nodiscard]] QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId);
// Generates a debug-ready `CMakeLists.txt` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
// Generates a debug-ready `meson.build` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
// Generates a portable `Makefile` building `targetId` from `srcRelPath`.
[[nodiscard]] QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
// Generates a standard HPC C/C++/Fortran `.gitignore` template.
[[nodiscard]] QString buildGitIgnore();
// Generates an executable Slurm batch script launching `relOrAbsTarget` per
// `spec`.
[[nodiscard]] QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget);
// Returns the workspace-relative path of the starter source file for `tmpl`.
[[nodiscard]] QString primarySourceRelativePath(ProjectTemplateId tmpl);
// Returns the suggested 1-based starter breakpoint line for `tmpl`.
[[nodiscard]] int starterBreakpointLine(ProjectTemplateId tmpl);

}  // namespace gridlock::core::detail
