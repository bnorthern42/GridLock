/**
 * @file SourceFileDialogFilters.cpp
 * @brief Shared QFileDialog filter builder driven by built-in language metadata and
 *        ABI v2.2 plugin language registrations (`PluginLanguageMetadataStore`).
 */

#include "SourceFileDialogFilters.hpp"

#include <QSet>

#include <algorithm>
#include <vector>

#include "../plugins/PluginLanguagePackStores.hpp"

namespace gridlock::core::utils {

namespace {

void appendUniquePattern(const QString& raw, QSet<QString>& seen, QStringList& out) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return;
  for (const QChar ch : trimmed) {
    if (ch.isSpace() || ch == QLatin1Char('(') || ch == QLatin1Char(')') ||
        ch == QLatin1Char(';')) {
      return;
    }
  }
  if (!seen.contains(trimmed)) {
    seen.insert(trimmed);
    out.append(trimmed);
  }
}

QString formatGroupEntry(const QString& label, const QStringList& patterns) {
  return QStringLiteral("%1 (%2)").arg(label, patterns.join(QLatin1Char(' ')));
}

QString normalizeExtensionPattern(const QString& rawExt) {
  QString ext = rawExt.trimmed();
  while (ext.startsWith(QLatin1Char('*'))) ext.remove(0, 1);
  while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
  if (ext.isEmpty()) return {};
  return QStringLiteral("*.%1").arg(ext);
}

}  // namespace

QVector<SourceFilterGroup> SourceFileDialogFilters::buildFilterGroups() {
  QVector<SourceFilterGroup> groups = {
      {QStringLiteral("C/C++"),
       {QStringLiteral("*.c"), QStringLiteral("*.cc"), QStringLiteral("*.cpp"),
        QStringLiteral("*.cxx"), QStringLiteral("*.h"), QStringLiteral("*.hh"),
        QStringLiteral("*.hpp"), QStringLiteral("*.hxx"), QStringLiteral("*.ipp"),
        QStringLiteral("*.tpp"), QStringLiteral("*.inl")}},
      {QStringLiteral("Fortran"),
       {QStringLiteral("*.f"), QStringLiteral("*.f77"), QStringLiteral("*.f90"),
        QStringLiteral("*.f95"), QStringLiteral("*.f03"), QStringLiteral("*.f08"),
        QStringLiteral("*.for"), QStringLiteral("*.F"), QStringLiteral("*.F77"),
        QStringLiteral("*.F90"), QStringLiteral("*.F95"), QStringLiteral("*.F03"),
        QStringLiteral("*.F08")}},
      {QStringLiteral("Assembly"),
       {QStringLiteral("*.s"), QStringLiteral("*.S"), QStringLiteral("*.asm"),
        QStringLiteral("*.nasm"), QStringLiteral("*.inc")}},
      {QStringLiteral("Rust"), {QStringLiteral("*.rs")}},
      {QStringLiteral("Odin"), {QStringLiteral("*.odin")}},
      {QStringLiteral("Zig"), {QStringLiteral("*.zig"), QStringLiteral("*.zon")}},
      {QStringLiteral("GPU / CUDA / HIP / OpenCL"),
       {QStringLiteral("*.cu"), QStringLiteral("*.cuh"), QStringLiteral("*.hip"),
        QStringLiteral("*.cl")}},
      {QStringLiteral("Build & Config Files"),
       {QStringLiteral("CMakeLists.txt"), QStringLiteral("*.cmake"),
        QStringLiteral("meson.build"), QStringLiteral("MODULE.bazel"),
        QStringLiteral("BUILD.bazel"), QStringLiteral("BUILD"),
        QStringLiteral("WORKSPACE"), QStringLiteral("*.bzl"),
        QStringLiteral("*.bazel"), QStringLiteral("Makefile"),
        QStringLiteral("makefile"), QStringLiteral("GNUmakefile"),
        QStringLiteral("Makefile.am"), QStringLiteral("Makefile.in"),
        QStringLiteral("Makefile.inc"), QStringLiteral("Makefile.defs"),
        QStringLiteral("Makefile.rules"), QStringLiteral("*.mk"),
        QStringLiteral("*.mak"), QStringLiteral("*.make"),
        QStringLiteral("build.ninja"),
        QStringLiteral("*.ninja"), QStringLiteral("fpm.toml"),
        QStringLiteral("xmake.lua"), QStringLiteral("Cargo.toml"),
        QStringLiteral("ols.json"), QStringLiteral("build.zig"),
        QStringLiteral("build.zig.zon"), QStringLiteral("spack.yaml"),
        QStringLiteral("*.toml"), QStringLiteral("*.json"),
        QStringLiteral("*.yaml"), QStringLiteral("*.yml"),
        QStringLiteral("*.sbatch"), QStringLiteral("*.slurm")}},
      {QStringLiteral("Shell Scripts"),
       {QStringLiteral("*.sh"), QStringLiteral("*.bash"), QStringLiteral("*.zsh"),
        QStringLiteral("*.ksh"), QStringLiteral("*.dash"), QStringLiteral("*.ash"),
        QStringLiteral("*.mksh"), QStringLiteral("*.ebuild"), QStringLiteral("*.install"),
        QStringLiteral("*.fish"), QStringLiteral("*.csh"), QStringLiteral("*.tcsh"),
        QStringLiteral(".bashrc"), QStringLiteral(".bash_profile"), QStringLiteral(".bash_login"),
        QStringLiteral(".bash_logout"), QStringLiteral(".bash_aliases"), QStringLiteral(".profile"),
        QStringLiteral(".zshrc"), QStringLiteral(".zshenv"), QStringLiteral(".zprofile"),
        QStringLiteral(".zlogin"), QStringLiteral(".zlogout"), QStringLiteral(".kshrc"),
        QStringLiteral("PKGBUILD"), QStringLiteral("config.fish"),
        QStringLiteral("fish_variables"), QStringLiteral(".cshrc"), QStringLiteral(".tcshrc"),
        QStringLiteral(".login"), QStringLiteral(".logout"), QStringLiteral("csh.cshrc"),
        QStringLiteral("csh.login")}},
      {QStringLiteral("Scripts & Documentation"),
       {QStringLiteral("*.py"), QStringLiteral("*.lua"), QStringLiteral("*.md"),
        QStringLiteral("*.org"), QStringLiteral("*.org_archive"), QStringLiteral("*.txt"),
        QStringLiteral("*.patch"), QStringLiteral("*.diff")}},
  };

  auto pluginLanguages =
      gridlock::core::plugins::PluginLanguageMetadataStore::instance().allMetadata();
  std::sort(pluginLanguages.begin(), pluginLanguages.end(),
            [](const auto& a, const auto& b) {
              const QString la = a.displayName.trimmed().isEmpty() ? a.languageId : a.displayName;
              const QString lb = b.displayName.trimmed().isEmpty() ? b.languageId : b.displayName;
              const int cmp = la.compare(lb, Qt::CaseInsensitive);
              if (cmp != 0) return cmp < 0;
              return a.languageId.compare(b.languageId, Qt::CaseInsensitive) < 0;
            });

  for (const auto& spec : pluginLanguages) {
    QSet<QString> groupSeen;
    QStringList patterns;
    for (const QString& ext : spec.extensions) {
      appendUniquePattern(normalizeExtensionPattern(ext), groupSeen, patterns);
    }
    for (const QString& exact : spec.exactFileNames) {
      appendUniquePattern(exact, groupSeen, patterns);
    }
    if (patterns.isEmpty()) continue;

    QString label = spec.displayName.trimmed();
    if (label.isEmpty()) label = spec.languageId.trimmed();
    if (label.isEmpty()) continue;
    groups.push_back(SourceFilterGroup{std::move(label), std::move(patterns)});
  }

  return groups;
}

QString SourceFileDialogFilters::buildOpenSourceFileFilter() {
  const QVector<SourceFilterGroup> groups = buildFilterGroups();

  QSet<QString> allSeen;
  QStringList allPatterns;
  QStringList entries;
  entries.reserve(groups.size() + 2);

  for (const auto& g : groups) {
    QSet<QString> localSeen;
    QStringList localPatterns;
    for (const QString& pat : g.patterns) {
      appendUniquePattern(pat, localSeen, localPatterns);
      appendUniquePattern(pat, allSeen, allPatterns);
    }
    if (!localPatterns.isEmpty()) {
      entries.append(formatGroupEntry(g.label, localPatterns));
    }
  }

  QStringList result;
  result.reserve(entries.size() + 2);
  if (!allPatterns.isEmpty()) {
    result.append(formatGroupEntry(QStringLiteral("All Supported Source Files"), allPatterns));
  }
  result.append(entries);
  result.append(QStringLiteral("All Files (*)"));
  return result.join(QStringLiteral(";;"));
}

QSet<QString> SourceFileDialogFilters::supportedExtensions() {
  QSet<QString> exts;
  const QVector<SourceFilterGroup> groups = buildFilterGroups();
  for (const auto& g : groups) {
    for (const QString& pat : g.patterns) {
      if (pat.startsWith(QStringLiteral("*."))) {
        const QString ext = pat.mid(2).trimmed().toLower();
        if (!ext.isEmpty() && !ext.contains(QLatin1Char('*'))) {
          exts.insert(ext);
        }
      }
    }
  }
  return exts;
}

QSet<QString> SourceFileDialogFilters::supportedExactFileNames() {
  QSet<QString> names;
  const QVector<SourceFilterGroup> groups = buildFilterGroups();
  for (const auto& g : groups) {
    for (const QString& pat : g.patterns) {
      if (!pat.contains(QLatin1Char('*')) && !pat.trimmed().isEmpty()) {
        names.insert(pat.trimmed());
      }
    }
  }
  return names;
}

}  // namespace gridlock::core::utils
