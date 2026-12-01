/**
 * @file ProjectScaffolderTemplates.hpp
 * @brief Internal source-code, build-manifest, and Slurm script payload builders for ProjectScaffolder.
 */

#pragma once

#include "ProjectScaffolder.hpp"

namespace gridlock::core::detail {

[[nodiscard]] QString buildStarterSource(ProjectTemplateId tmpl, const QString& targetId);
[[nodiscard]] QString buildCMakeLists(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
[[nodiscard]] QString buildMesonFile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
[[nodiscard]] QString buildMakefile(ProjectTemplateId tmpl, const QString& targetId, const QString& srcRelPath);
[[nodiscard]] QString buildGitIgnore();
[[nodiscard]] QString buildSlurmBatchScript(const ProjectScaffoldSpec& spec, const QString& relOrAbsTarget);
[[nodiscard]] QString primarySourceRelativePath(ProjectTemplateId tmpl);
[[nodiscard]] int starterBreakpointLine(ProjectTemplateId tmpl);

}  // namespace gridlock::core::detail
