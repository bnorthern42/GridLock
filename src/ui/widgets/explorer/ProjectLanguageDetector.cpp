/**
 * @file ProjectLanguageDetector.cpp
 * @brief Deterministic folder-first project language detection, filename extension resolution,
 *        and starter templates for ProjectExplorerWidget.
 */

#include "ProjectLanguageDetector.hpp"
#include "../../../core/plugins/PluginLanguagePackStores.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"

#include <QDir>
#include <QHash>

#include <algorithm>
#include <array>

namespace gridlock::ui {

namespace {

constexpr int kMaxWalkDepth = 32;

bool isIgnoredScanDir(const QString& name) {
  if (name.isEmpty() || name.startsWith(QLatin1Char('.'))) return true;
  if (gridlock::core::BuildSystemRegistry::instance().isIgnoredBuildDirName(name)) return true;
  const QString lower = name.toLower();
  return lower == QLatin1String("node_modules") || lower == QLatin1String("__pycache__");
}

QString normalizeDirPath(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  const QString dirPath = (fi.exists() && fi.isFile()) ? fi.absolutePath() : fi.absoluteFilePath();
  const QFileInfo dirFi(dirPath);
  return !dirFi.canonicalFilePath().isEmpty() ? dirFi.canonicalFilePath()
                                              : QDir::cleanPath(dirFi.absoluteFilePath());
}

bool isWithinRoot(const QString& dirPath, const QString& rootPath) {
  if (dirPath.isEmpty() || rootPath.isEmpty()) return false;
  return dirPath == rootPath || dirPath.startsWith(rootPath + QLatin1Char('/'));
}

struct LangCounts {
  int odin = 0;
  int zig = 0;
  int rust = 0;
  int fortran = 0;
  int cSource = 0;
  int cHeader = 0;
  int cpp = 0;

  void addFileName(const QString& fileName) {
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot + 1 >= fileName.size()) return;
    const QString ext = fileName.mid(dot + 1).toLower();
    if (ext == QLatin1String("odin")) {
      ++odin;
    } else if (ext == QLatin1String("zig") || ext == QLatin1String("zon")) {
      ++zig;
    } else if (ext == QLatin1String("rs")) {
      ++rust;
    } else if (ext == QLatin1String("f90") || ext == QLatin1String("f95") ||
               ext == QLatin1String("f03") || ext == QLatin1String("f08") ||
               ext == QLatin1String("f") || ext == QLatin1String("for")) {
      ++fortran;
    } else if (ext == QLatin1String("cpp") || ext == QLatin1String("cc") ||
               ext == QLatin1String("cxx") || ext == QLatin1String("hpp") ||
               ext == QLatin1String("hh") || ext == QLatin1String("hxx")) {
      ++cpp;
    } else if (ext == QLatin1String("c")) {
      ++cSource;
    } else if (ext == QLatin1String("h")) {
      ++cHeader;
    }
  }

  [[nodiscard]] ExplorerProjectLanguage resolve() const {
    const int effCpp = cpp;
    const int effC = (cpp > 0) ? cSource : (cSource + cHeader);
    const std::array<std::pair<ExplorerProjectLanguage, int>, 6> buckets = {{
        {ExplorerProjectLanguage::Odin, odin},
        {ExplorerProjectLanguage::Zig, zig},
        {ExplorerProjectLanguage::Rust, rust},
        {ExplorerProjectLanguage::Fortran, fortran},
        {ExplorerProjectLanguage::C, effC},
        {ExplorerProjectLanguage::Cpp, effCpp},
    }};

    int bestCount = 0;
    int tiedBest = 0;
    ExplorerProjectLanguage bestLang = ExplorerProjectLanguage::Unknown;
    for (const auto& [lang, count] : buckets) {
      if (count <= 0) continue;
      if (count > bestCount) {
        bestCount = count;
        bestLang = lang;
        tiedBest = 1;
      } else if (count == bestCount) {
        ++tiedBest;
      }
    }
    if (bestCount == 0 || tiedBest > 1) return ExplorerProjectLanguage::Unknown;
    return bestLang;
  }

  [[nodiscard]] ExplorerProjectLanguage resolveUnanimous() const {
    const int effCpp = cpp;
    const int effC = (cpp > 0) ? cSource : (cSource + cHeader);
    const std::array<std::pair<ExplorerProjectLanguage, int>, 6> buckets = {{
        {ExplorerProjectLanguage::Odin, odin},
        {ExplorerProjectLanguage::Zig, zig},
        {ExplorerProjectLanguage::Rust, rust},
        {ExplorerProjectLanguage::Fortran, fortran},
        {ExplorerProjectLanguage::C, effC},
        {ExplorerProjectLanguage::Cpp, effCpp},
    }};

    int distinctLanguages = 0;
    ExplorerProjectLanguage onlyLang = ExplorerProjectLanguage::Unknown;
    for (const auto& [lang, count] : buckets) {
      if (count > 0) {
        ++distinctLanguages;
        onlyLang = lang;
      }
    }
    return (distinctLanguages == 1) ? onlyLang : ExplorerProjectLanguage::Unknown;
  }
};

ExplorerProjectLanguage detectStrongManifest(const QDir& dir) {
  ExplorerProjectLanguage found = ExplorerProjectLanguage::Unknown;
  int hits = 0;
  auto mark = [&](ExplorerProjectLanguage lang) {
    if (found != lang) {
      found = lang;
      ++hits;
    }
  };
  if (dir.exists(QStringLiteral("ols.json"))) mark(ExplorerProjectLanguage::Odin);
  if (dir.exists(QStringLiteral("build.zig")) || dir.exists(QStringLiteral("build.zig.zon"))) {
    mark(ExplorerProjectLanguage::Zig);
  }
  if (dir.exists(QStringLiteral("Cargo.toml"))) mark(ExplorerProjectLanguage::Rust);
  if (dir.exists(QStringLiteral("fpm.toml"))) mark(ExplorerProjectLanguage::Fortran);
  return (hits == 1) ? found : ExplorerProjectLanguage::Unknown;
}

bool hasGenericBuildManifest(const QDir& dir) {
  if (dir.exists(QStringLiteral("compile_commands.json"))) return true;
  const auto match = gridlock::core::BuildSystemRegistry::instance().detectBest(
      dir.absolutePath(), dir.absolutePath());
  return match.matched && !match.isFallback &&
         (match.toolKind == gridlock::core::BuildToolKind::Meson ||
          match.toolKind == gridlock::core::BuildToolKind::Bazel ||
          match.toolKind == gridlock::core::BuildToolKind::CMake ||
          match.toolKind == gridlock::core::BuildToolKind::Autotools ||
          match.toolKind == gridlock::core::BuildToolKind::Make);
}

void tallyDirectFiles(const QDir& dir, LangCounts* counts) {
  const QStringList files = dir.entryList(QDir::Files | QDir::NoDotAndDotDot);
  for (const QString& f : files) {
    counts->addFileName(f);
  }
}

QString sanitizeOdinPackageName(const QString& dirName) {
  QString out;
  out.reserve(dirName.size());
  for (const QChar ch : dirName.toLower()) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('_')) {
      out.append(ch);
    } else if (ch == QLatin1Char('-') || ch == QLatin1Char(' ')) {
      out.append(QLatin1Char('_'));
    }
  }
  if (out.isEmpty() || out.at(0).isDigit()) {
    return QStringLiteral("main");
  }
  return out;
}

}  // namespace

ExplorerProjectLanguage detectDirectoryLanguage(const QString& targetPath,
                                                const QString& workspaceRoot) {
  const QString startDir = normalizeDirPath(targetPath);
  if (startDir.isEmpty()) return ExplorerProjectLanguage::Unknown;

  const QString canonRoot = normalizeDirPath(workspaceRoot);
  const bool walkUpToRoot = !canonRoot.isEmpty() && isWithinRoot(startDir, canonRoot);

  QString currentPath = startDir;
  for (int depth = 0; depth < kMaxWalkDepth; ++depth) {
    const QDir dir(currentPath);
    if (!dir.exists()) break;

    // 1. Strong project manifests win immediately at the nearest directory level.
    if (const auto manifestLang = detectStrongManifest(dir);
        manifestLang != ExplorerProjectLanguage::Unknown) {
      return manifestLang;
    }

    // 2. Direct source files in this directory.
    LangCounts directCounts;
    tallyDirectFiles(dir, &directCounts);
    if (const auto directLang = directCounts.resolve();
        directLang != ExplorerProjectLanguage::Unknown) {
      return directLang;
    }

    // 3. Generic build manifests act only as a weak fallback paired with shallow child inspection.
    if (hasGenericBuildManifest(dir)) {
      LangCounts childCounts;
      const QStringList subdirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
      for (const QString& sub : subdirs) {
        if (isIgnoredScanDir(sub)) continue;
        const QDir childDir(dir.filePath(sub));
        if (const auto childManifest = detectStrongManifest(childDir);
            childManifest != ExplorerProjectLanguage::Unknown) {
          switch (childManifest) {
            case ExplorerProjectLanguage::Odin: ++childCounts.odin; break;
            case ExplorerProjectLanguage::Zig: ++childCounts.zig; break;
            case ExplorerProjectLanguage::Rust: ++childCounts.rust; break;
            case ExplorerProjectLanguage::Fortran: ++childCounts.fortran; break;
            default: break;
          }
        }
        tallyDirectFiles(childDir, &childCounts);
      }
      if (const auto fallbackLang = childCounts.resolveUnanimous();
          fallbackLang != ExplorerProjectLanguage::Unknown) {
        return fallbackLang;
      }
    }

    if (!walkUpToRoot || currentPath == canonRoot) break;
    QDir parent(currentPath);
    if (!parent.cdUp()) break;
    const QString nextPath = normalizeDirPath(parent.absolutePath());
    if (nextPath.isEmpty() || nextPath == currentPath) break;
    currentPath = nextPath;
  }

  return ExplorerProjectLanguage::Unknown;
}

DetectedProjectLanguage detectDirectoryLanguageInfo(const QString& targetPath,
                                                    const QString& workspaceRoot) {
  DetectedProjectLanguage info;
  info.builtin = detectDirectoryLanguage(targetPath, workspaceRoot);
  switch (info.builtin) {
    case ExplorerProjectLanguage::Odin:
      info.languageId = QStringLiteral("odin");
      info.displayName = QStringLiteral("Odin");
      info.primaryExtension = QStringLiteral("odin");
      return info;
    case ExplorerProjectLanguage::Zig:
      info.languageId = QStringLiteral("zig");
      info.displayName = QStringLiteral("Zig");
      info.primaryExtension = QStringLiteral("zig");
      return info;
    case ExplorerProjectLanguage::Rust:
      info.languageId = QStringLiteral("rust");
      info.displayName = QStringLiteral("Rust");
      info.primaryExtension = QStringLiteral("rs");
      return info;
    case ExplorerProjectLanguage::Fortran:
      info.languageId = QStringLiteral("fortran");
      info.displayName = QStringLiteral("Fortran");
      info.primaryExtension = QStringLiteral("f90");
      return info;
    case ExplorerProjectLanguage::C:
      info.languageId = QStringLiteral("c");
      info.displayName = QStringLiteral("C");
      info.primaryExtension = QStringLiteral("c");
      return info;
    case ExplorerProjectLanguage::Cpp:
      info.languageId = QStringLiteral("cpp");
      info.displayName = QStringLiteral("C++");
      info.primaryExtension = QStringLiteral("cpp");
      return info;
    case ExplorerProjectLanguage::Unknown:
    default:
      break;
  }

  const auto& store = gridlock::core::plugins::PluginLanguageMetadataStore::instance();
  if (store.count() == 0u) return info;

  const QString startDir = normalizeDirPath(targetPath);
  if (startDir.isEmpty()) return info;
  const QString canonRoot = normalizeDirPath(workspaceRoot);
  const bool walkUpToRoot = !canonRoot.isEmpty() && isWithinRoot(startDir, canonRoot);

  QString currentPath = startDir;
  for (int depth = 0; depth < kMaxWalkDepth; ++depth) {
    const QDir dir(currentPath);
    if (!dir.exists()) break;

    QHash<QString, int> pluginCounts;
    const QStringList files = dir.entryList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QString& f : files) {
      if (const auto meta = store.findForFile(f); meta.has_value()) {
        pluginCounts[meta->languageId] += 1;
      }
    }

    int bestCount = 0;
    int tied = 0;
    QString bestLangId;
    for (auto it = pluginCounts.cbegin(); it != pluginCounts.cend(); ++it) {
      if (it.value() > bestCount) {
        bestCount = it.value();
        bestLangId = it.key();
        tied = 1;
      } else if (it.value() == bestCount) {
        ++tied;
      }
    }
    if (bestCount > 0 && tied == 1) {
      if (const auto meta = store.findByLanguageId(bestLangId); meta.has_value()) {
        info.languageId = meta->languageId;
        info.displayName = meta->displayName;
        if (!meta->extensions.isEmpty()) info.primaryExtension = meta->extensions.first();
        return info;
      }
    }

    if (!walkUpToRoot || currentPath == canonRoot) break;
    QDir parent(currentPath);
    if (!parent.cdUp()) break;
    const QString nextPath = normalizeDirPath(parent.absolutePath());
    if (nextPath.isEmpty() || nextPath == currentPath) break;
    currentPath = nextPath;
  }
  return info;
}

QString resolveNewFileName(const QString& rawInput, const QString& defaultExtension) {
  const QString name = rawInput.trimmed();
  const QString extTrimmed = defaultExtension.trimmed();
  if (name.isEmpty() || extTrimmed.isEmpty()) return name;

  const QString normalizedExt =
      extTrimmed.startsWith(QLatin1Char('.')) ? extTrimmed : (QLatin1Char('.') + extTrimmed);
  const int sepIdx = (std::max)(name.lastIndexOf(QLatin1Char('/')), name.lastIndexOf(QLatin1Char('\\')));
  const QString baseName = (sepIdx >= 0) ? name.mid(sepIdx + 1) : name;

  // Preserve dotfiles (e.g. `.editorconfig`, `.gitignore`) verbatim.
  if (baseName.startsWith(QLatin1Char('.'))) return name;

  // Honor any explicit user-supplied extension verbatim (e.g. `ffi.c`, `build.zig.zon`).
  const int dotIdx = baseName.lastIndexOf(QLatin1Char('.'));
  if (dotIdx > 0 && dotIdx + 1 < baseName.size()) return name;

  return name + normalizedExt;
}

QByteArray starterTemplateForFile(const QFileInfo& targetInfo) {
  const QString fileName = targetInfo.fileName();
  const QString ext = targetInfo.suffix().toLower();
  if (ext == QLatin1String("hpp") || ext == QLatin1String("hxx") ||
      ext == QLatin1String("hh") || ext == QLatin1String("h")) {
    return QStringLiteral("#pragma once\n\n// %1\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("cpp") || ext == QLatin1String("cc") || ext == QLatin1String("cxx")) {
    return QStringLiteral("#include <cstdint>\n\n// %1\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("c")) {
    return QStringLiteral("#include <stdint.h>\n\n/* %1 */\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("odin")) {
    const QString pkg = sanitizeOdinPackageName(targetInfo.dir().dirName());
    return QStringLiteral("package %1\n\n// %2\n").arg(pkg, fileName).toUtf8();
  }
  if (ext == QLatin1String("zig")) {
    return QStringLiteral("// %1\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("zon")) {
    return QStringLiteral("// %1\n.{\n}\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("rs")) {
    return QStringLiteral("// %1\n").arg(fileName).toUtf8();
  }
  if (ext == QLatin1String("f90") || ext == QLatin1String("f95") ||
      ext == QLatin1String("f03") || ext == QLatin1String("f08") ||
      ext == QLatin1String("f") || ext == QLatin1String("for")) {
    return QStringLiteral("! %1\n").arg(fileName).toUtf8();
  }
  if (const auto meta =
          gridlock::core::plugins::PluginLanguageMetadataStore::instance().findForFile(fileName);
      meta.has_value()) {
    if (!meta->lineCommentPrefix.isEmpty()) {
      return QStringLiteral("%1 %2\n").arg(meta->lineCommentPrefix, fileName).toUtf8();
    }
    if (!meta->blockCommentStart.isEmpty() && !meta->blockCommentEnd.isEmpty()) {
      return QStringLiteral("%1 %2 %3\n")
          .arg(meta->blockCommentStart, fileName, meta->blockCommentEnd)
          .toUtf8();
    }
  }
  return QByteArray();
}

}  // namespace gridlock::ui
