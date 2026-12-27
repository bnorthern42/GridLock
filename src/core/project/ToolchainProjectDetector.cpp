/**
 * @file ToolchainProjectDetector.cpp
 * @brief Pure filesystem & static manifest parsers for Rust/Cargo, Odin, and Zig,
 *        plus output/JSON parsers and `.gridlock/settings.toml` persistence.
 *        Performs ZERO subprocess execution.
 */

#include "ToolchainProjectDetector.hpp"
#include "ZigZonParser.hpp"
#include "providers/BuildSystemRegistry.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <toml++/toml.hpp>

namespace gridlock::core {

namespace {

QString cleanCanonOrAbs(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if (fi.exists() && !fi.canonicalFilePath().isEmpty()) {
    return QDir::cleanPath(fi.canonicalFilePath());
  }
  return QDir::cleanPath(fi.absoluteFilePath());
}

QString resolveRelativePath(const QString& rawPath, const QString& baseDir) {
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed)) return QDir::cleanPath(trimmed);
  if (baseDir.trimmed().isEmpty()) return QDir::cleanPath(trimmed);
  return QDir::cleanPath(QDir(baseDir).filePath(trimmed));
}

bool dirHasOdinFiles(const QDir& dir) {
  return !dir.entryList({QStringLiteral("*.odin")}, QDir::Files | QDir::NoDotAndDotDot).isEmpty();
}

QString competingRootBuildSystemInDir(const QDir& dir) {
  const auto& reg = BuildSystemRegistry::instance();
  const ProjectFileSnapshot snap = ProjectFileSnapshot::fromDisk(dir.absolutePath(), dir.absolutePath());
  for (const QString& nativeId : {QStringLiteral("bazel"), QStringLiteral("meson"), QStringLiteral("cmake")}) {
    if (auto p = reg.providerById(nativeId)) {
      if (p->detect(dir.absolutePath(), snap).matched) return p->displayName();
    }
  }
  return {};
}

bool dirHasAnyToolchainManifest(const QDir& dir) {
  return dir.exists(QStringLiteral("Cargo.toml")) || dir.exists(QStringLiteral("ols.json")) ||
         dir.exists(QStringLiteral("build.zig")) || dir.exists(QStringLiteral("build.zig.zon")) ||
         dirHasOdinFiles(dir);
}

struct SemverParts {
  int major = 0;
  int minor = 0;
  int patch = 0;
  bool isPrerelease = false;
  QString prerelease;
  bool valid = false;
};

SemverParts parseSemver(const QString& raw) {
  SemverParts p;
  static const QRegularExpression kVerRe(
      QStringLiteral("(\\d+)\\.(\\d+)(?:\\.(\\d+))?(?:-([0-9A-Za-z.-]+))?"));
  const auto m = kVerRe.match(raw.trimmed());
  if (!m.hasMatch()) return p;
  p.major = m.captured(1).toInt();
  p.minor = m.captured(2).toInt();
  p.patch = m.captured(3).isEmpty() ? 0 : m.captured(3).toInt();
  p.prerelease = m.captured(4);
  p.isPrerelease = !p.prerelease.isEmpty();
  p.valid = true;
  return p;
}

}  // namespace

QString ToolchainProjectDetector::kindDisplayName(ToolchainBuildKind kind) {
  switch (kind) {
    case ToolchainBuildKind::Cargo: return QStringLiteral("Cargo (Rust)");
    case ToolchainBuildKind::RustStandalone: return QStringLiteral("Rust (Standalone)");
    case ToolchainBuildKind::Odin: return QStringLiteral("Odin");
    case ToolchainBuildKind::ZigBuild: return QStringLiteral("Zig (build.zig)");
    case ToolchainBuildKind::ZigStandalone: return QStringLiteral("Zig (Standalone)");
    case ToolchainBuildKind::None:
    default: return QStringLiteral("None");
  }
}

CargoManifestInfo ToolchainProjectDetector::parseCargoToml(const QString& cargoTomlPath) {
  CargoManifestInfo info;
  info.cargoTomlPath = cleanCanonOrAbs(cargoTomlPath);
  if (info.cargoTomlPath.isEmpty() || !QFileInfo::exists(info.cargoTomlPath)) {
    info.parseError = QStringLiteral("Cargo.toml not found");
    return info;
  }

  try {
    const toml::table tbl = toml::parse_file(info.cargoTomlPath.toStdString());
    const QString manifestDir = QFileInfo(info.cargoTomlPath).absolutePath();
    if (const auto* pkg = tbl["package"].as_table()) {
      info.packageName = QString::fromStdString((*pkg)["name"].value_or(""));
      info.packageVersion = QString::fromStdString((*pkg)["version"].value_or(""));
    }
    if (const auto* ws = tbl["workspace"].as_table()) {
      info.isWorkspace = true;
      if (const auto* members = (*ws)["members"].as_array()) {
        for (const auto& elem : *members) {
          if (auto sv = elem.value<std::string>()) {
            const QString m = QString::fromStdString(*sv).trimmed();
            if (!m.isEmpty()) info.workspaceMembers.append(m);
          }
        }
      }
    }
    if (const auto* bins = tbl["bin"].as_array()) {
      for (const auto& elem : *bins) {
        if (const auto* bt = elem.as_table()) {
          CargoTargetInfo t;
          t.name = QString::fromStdString((*bt)["name"].value_or(""));
          t.kind = QStringLiteral("bin");
          const QString relPath = QString::fromStdString((*bt)["path"].value_or(""));
          t.srcPath = relPath.isEmpty() ? QString() : resolveRelativePath(relPath, manifestDir);
          t.packageName = info.packageName;
          if (!t.name.isEmpty()) info.targets.append(t);
        }
      }
    }
    if (info.targets.isEmpty() && !info.packageName.isEmpty()) {
      const QString defaultMain = QDir(manifestDir).filePath(QStringLiteral("src/main.rs"));
      if (QFileInfo::exists(defaultMain)) {
        CargoTargetInfo t;
        t.name = info.packageName;
        t.kind = QStringLiteral("bin");
        t.srcPath = cleanCanonOrAbs(defaultMain);
        t.packageName = info.packageName;
        info.targets.append(t);
      }
    }
    if (const auto* feats = tbl["features"].as_table()) {
      for (const auto& [k, _] : *feats) {
        const QString key = QString::fromUtf8(k.str().data(), static_cast<qsizetype>(k.str().size())).trimmed();
        if (!key.isEmpty()) info.features.append(key);
      }
      info.features.sort(Qt::CaseInsensitive);
    }
    parseRustToolchainInDir(manifestDir, &info);
    info.parseOk = true;
  } catch (const std::exception& ex) {
    info.parseError = QString::fromUtf8(ex.what());
  } catch (...) {
    info.parseError = QStringLiteral("Failed to parse Cargo.toml");
  }
  return info;
}

void ToolchainProjectDetector::parseRustToolchainInDir(const QString& dirPath, CargoManifestInfo* manifest) {
  if (!manifest || dirPath.trimmed().isEmpty()) return;
  const QDir dir(dirPath);
  const QString tomlFile = dir.filePath(QStringLiteral("rust-toolchain.toml"));
  const QString plainFile = dir.filePath(QStringLiteral("rust-toolchain"));
  if (QFileInfo::exists(tomlFile)) {
    manifest->rustToolchainFile = cleanCanonOrAbs(tomlFile);
    try {
      const toml::table tbl = toml::parse_file(manifest->rustToolchainFile.toStdString());
      if (const auto* tc = tbl["toolchain"].as_table()) {
        manifest->rustToolchainChannel = QString::fromStdString((*tc)["channel"].value_or("")).trimmed();
        if (const auto* tgts = (*tc)["targets"].as_array()) {
          for (const auto& e : *tgts) {
            if (auto sv = e.value<std::string>()) {
              const QString s = QString::fromStdString(*sv).trimmed();
              if (!s.isEmpty()) manifest->rustToolchainTargets.append(s);
            }
          }
        }
        if (const auto* comps = (*tc)["components"].as_array()) {
          for (const auto& e : *comps) {
            if (auto sv = e.value<std::string>()) {
              const QString s = QString::fromStdString(*sv).trimmed();
              if (!s.isEmpty()) manifest->rustToolchainComponents.append(s);
            }
          }
        }
      }
    } catch (...) {
    }
    return;
  }
  if (QFileInfo::exists(plainFile)) {
    manifest->rustToolchainFile = cleanCanonOrAbs(plainFile);
    QFile f(manifest->rustToolchainFile);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
      const QString content = QString::fromUtf8(f.read(4096)).trimmed();
      if (content.contains(QStringLiteral("[toolchain]"))) {
        try {
          const toml::table tbl = toml::parse(content.toStdString());
          if (const auto* tc = tbl["toolchain"].as_table()) {
            manifest->rustToolchainChannel = QString::fromStdString((*tc)["channel"].value_or("")).trimmed();
          }
        } catch (...) {
        }
      } else {
        const QStringList lines = content.split(QLatin1Char('\n'));
        for (const QString& ln : lines) {
          const QString t = ln.trimmed();
          if (!t.isEmpty() && !t.startsWith(QLatin1Char('#'))) {
            manifest->rustToolchainChannel = t;
            break;
          }
        }
      }
    }
  }
}

OdinManifestInfo ToolchainProjectDetector::parseOlsJson(const QString& olsJsonPath) {
  OdinManifestInfo info;
  info.olsJsonPath = cleanCanonOrAbs(olsJsonPath);
  if (info.olsJsonPath.isEmpty() || !QFileInfo::exists(info.olsJsonPath)) {
    info.parseError = QStringLiteral("ols.json not found");
    return info;
  }
  QFile f(info.olsJsonPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    info.parseError = QStringLiteral("Cannot open ols.json");
    return info;
  }
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject()) {
    info.parseError = err.error != QJsonParseError::NoError ? err.errorString() : QStringLiteral("ols.json root must be an object");
    return info;
  }
  const QJsonObject root = doc.object();
  if (const QJsonValue colsVal = root.value(QStringLiteral("collections")); colsVal.isArray()) {
    for (const QJsonValue& item : colsVal.toArray()) {
      const QJsonObject co = item.toObject();
      const QString name = co.value(QStringLiteral("name")).toString().trimmed();
      const QString path = co.value(QStringLiteral("path")).toString().trimmed();
      if (!name.isEmpty() && !path.isEmpty()) {
        info.collections.append({name, path});
      }
    }
  }
  auto readCheckerPaths = [&](const QJsonValue& val) {
    if (val.isArray()) {
      for (const QJsonValue& v : val.toArray()) {
        const QString p = v.toString().trimmed();
        if (!p.isEmpty() && !info.checkerPaths.contains(p)) info.checkerPaths.append(p);
      }
    } else if (val.isString() && !val.toString().trimmed().isEmpty()) {
      const QString p = val.toString().trimmed();
      if (!info.checkerPaths.contains(p)) info.checkerPaths.append(p);
    }
  };
  readCheckerPaths(root.value(QStringLiteral("checker_paths")));
  readCheckerPaths(root.value(QStringLiteral("checker_path")));
  info.defaultProfile = root.value(QStringLiteral("default_profile")).toString().trimmed();
  if (const QJsonValue profs = root.value(QStringLiteral("profiles")); profs.isArray()) {
    for (const QJsonValue& pv : profs.toArray()) {
      const QString pn = pv.toObject().value(QStringLiteral("name")).toString().trimmed();
      if (!pn.isEmpty()) info.profiles.append(pn);
    }
  }
  info.parseOk = true;
  return info;
}

ZigZonInfo ToolchainProjectDetector::parseZigZonText(const QString& text, const QString& zonPath) {
  return parseZigZonDocument(text, zonPath);
}

ZigZonInfo ToolchainProjectDetector::parseZigZon(const QString& zonPath) {
  ZigZonInfo info;
  info.zonPath = cleanCanonOrAbs(zonPath);
  if (info.zonPath.isEmpty() || !QFileInfo::exists(info.zonPath)) {
    info.parseError = QStringLiteral("build.zig.zon not found");
    return info;
  }
  QFile f(info.zonPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
    info.parseError = QStringLiteral("Cannot open build.zig.zon");
    return info;
  }
  return parseZigZonText(QString::fromUtf8(f.read(512 * 1024)), info.zonPath);
}

int ToolchainProjectDetector::compareSemver(const QString& actual, const QString& minimum) {
  const SemverParts a = parseSemver(actual);
  const SemverParts b = parseSemver(minimum);
  if (!a.valid || !b.valid) return 0;
  if (a.major != b.major) return (a.major < b.major) ? -1 : 1;
  if (a.minor != b.minor) return (a.minor < b.minor) ? -1 : 1;
  if (a.patch != b.patch) return (a.patch < b.patch) ? -1 : 1;
  if (a.isPrerelease != b.isPrerelease) return a.isPrerelease ? -1 : 1;
  if (a.prerelease != b.prerelease) return QString::compare(a.prerelease, b.prerelease);
  return 0;
}

ToolchainProjectDetection ToolchainProjectDetector::detectProject(const QString& targetPath,
                                                            const QString& workspaceRoot,
                                                            const QString& buildSystemOverride) {
  ToolchainProjectDetection det;
  const QString wsClean = cleanCanonOrAbs(workspaceRoot);
  const QString targetClean = targetPath.trimmed().isEmpty() ? wsClean : cleanCanonOrAbs(targetPath);
  if (targetClean.isEmpty()) return det;

  const QFileInfo tInfo(targetClean);
  const QString leafDir = QDir::cleanPath(tInfo.isDir() ? targetClean : tInfo.absolutePath());
  const QString extLower = tInfo.isFile() ? tInfo.suffix().toLower() : QString();
  const QString overrideNorm = buildSystemOverride.trimmed().toLower();

  // Discover 1-level polyglot subproject directories under workspaceRoot for monorepos.
  const QString scanRoot = !wsClean.isEmpty() ? wsClean : leafDir;
  if (!scanRoot.isEmpty()) {
    const QDir rootDir(scanRoot);
    for (const QFileInfo& sub : rootDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
      const QString dn = sub.fileName();
      if (dn.startsWith(QLatin1Char('.')) || dn == QLatin1String("third_party") ||
          BuildSystemRegistry::instance().isIgnoredBuildDirName(dn)) {
        continue;
      }
      if (dirHasAnyToolchainManifest(QDir(sub.absoluteFilePath()))) {
        det.subprojectDirs.append(cleanCanonOrAbs(sub.absoluteFilePath()));
      }
    }
  }

  // Build innermost -> workspaceRoot directory walk.
  QStringList walkDirs;
  if (!wsClean.isEmpty() && (leafDir == wsClean || leafDir.startsWith(wsClean + QLatin1Char('/')))) {
    QString cur = leafDir;
    while (true) {
      walkDirs.append(cur);
      if (cur == wsClean) break;
      const QString parent = QDir::cleanPath(QFileInfo(cur).absolutePath());
      if (parent.isEmpty() || parent == cur) break;
      cur = parent;
    }
  } else {
    if (!leafDir.isEmpty()) walkDirs.append(leafDir);
    if (!wsClean.isEmpty() && !walkDirs.contains(wsClean)) walkDirs.append(wsClean);
  }

  const bool explicitCargo = (overrideNorm == QLatin1String("cargo"));
  const bool explicitOdin = (overrideNorm == QLatin1String("odin"));
  const bool explicitZig = (overrideNorm == QLatin1String("zig") || overrideNorm == QLatin1String("zig_build"));
  const bool explicitRustSingle = (overrideNorm == QLatin1String("rust_standalone"));
  const bool explicitZigSingle = (overrideNorm == QLatin1String("zig_standalone"));

  if (explicitRustSingle && tInfo.isFile()) {
    det.kind = ToolchainBuildKind::RustStandalone;
    det.projectRoot = leafDir;
    det.manifestPath = targetClean;
    det.singleSourceFile = targetClean;
    return det;
  }
  if (explicitZigSingle && tInfo.isFile()) {
    det.kind = ToolchainBuildKind::ZigStandalone;
    det.projectRoot = leafDir;
    det.manifestPath = targetClean;
    det.singleSourceFile = targetClean;
    return det;
  }

  for (const QString& dirPath : walkDirs) {
    const QDir d(dirPath);
    const QString competing = competingRootBuildSystemInDir(d);

    // 1. Cargo (Rust): do not hijack a Bazel/CMake/Meson root at the same directory unless overridden.
    if (d.exists(QStringLiteral("Cargo.toml")) && (!explicitOdin && !explicitZig)) {
      if (!competing.isEmpty() && !explicitCargo) {
        det.hasCompetingRootBuildSystem = true;
        det.competingBuildSystemName = competing;
        det.projectRoot = dirPath;
        det.manifestPath = cleanCanonOrAbs(d.filePath(QStringLiteral("Cargo.toml")));
        det.cargo = parseCargoToml(det.manifestPath);
        return det;
      }
      det.kind = ToolchainBuildKind::Cargo;
      det.projectRoot = dirPath;
      det.manifestPath = cleanCanonOrAbs(d.filePath(QStringLiteral("Cargo.toml")));
      if (tInfo.isFile() && extLower == QLatin1String("rs")) det.singleSourceFile = targetClean;
      det.hasCompetingRootBuildSystem = !competing.isEmpty();
      det.competingBuildSystemName = competing;
      det.cargo = parseCargoToml(det.manifestPath);
      return det;
    }

    // 2. Zig (`build.zig` or `build.zig.zon`)
    const bool hasBuildZig = d.exists(QStringLiteral("build.zig"));
    const bool hasBuildZon = d.exists(QStringLiteral("build.zig.zon"));
    if ((hasBuildZig || hasBuildZon) && (!explicitCargo && !explicitOdin)) {
      if (!competing.isEmpty() && !explicitZig) {
        det.hasCompetingRootBuildSystem = true;
        det.competingBuildSystemName = competing;
        det.projectRoot = dirPath;
        if (hasBuildZon) det.zig = parseZigZon(d.filePath(QStringLiteral("build.zig.zon")));
        return det;
      }
      det.kind = hasBuildZig ? ToolchainBuildKind::ZigBuild : ToolchainBuildKind::ZigStandalone;
      det.projectRoot = dirPath;
      det.manifestPath = cleanCanonOrAbs(d.filePath(hasBuildZig ? QStringLiteral("build.zig")
                                                                : QStringLiteral("build.zig.zon")));
      if (tInfo.isFile() && extLower == QLatin1String("zig")) det.singleSourceFile = targetClean;
      if (hasBuildZon) det.zig = parseZigZon(d.filePath(QStringLiteral("build.zig.zon")));
      return det;
    }

    // 3. Odin (`ols.json` or `.odin` package directory): yield to same-dir native build systems unless overridden.
    const bool hasOls = d.exists(QStringLiteral("ols.json"));
    const bool hasOdinSrc = dirHasOdinFiles(d);
    if ((hasOls || hasOdinSrc) && (!explicitCargo && !explicitZig)) {
      if (!competing.isEmpty() && !explicitOdin) {
        det.hasCompetingRootBuildSystem = true;
        det.competingBuildSystemName = competing;
        det.projectRoot = dirPath;
        if (hasOls) det.odin = parseOlsJson(cleanCanonOrAbs(d.filePath(QStringLiteral("ols.json"))));
        return det;
      }
      det.kind = ToolchainBuildKind::Odin;
      det.projectRoot = dirPath;
      det.manifestPath = hasOls ? cleanCanonOrAbs(d.filePath(QStringLiteral("ols.json"))) : dirPath;
      if (tInfo.isFile() && extLower == QLatin1String("odin")) det.singleSourceFile = targetClean;
      if (hasOls) det.odin = parseOlsJson(det.manifestPath);
      return det;
    }
  }

  // 4. Standalone single-file fallbacks (.rs, .odin, .zig).
  if (tInfo.isFile()) {
    if (extLower == QLatin1String("rs")) {
      det.kind = ToolchainBuildKind::RustStandalone;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      parseRustToolchainInDir(leafDir, &det.cargo);
      return det;
    }
    if (extLower == QLatin1String("odin")) {
      det.kind = ToolchainBuildKind::Odin;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      return det;
    }
    if (extLower == QLatin1String("zig")) {
      det.kind = ToolchainBuildKind::ZigStandalone;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      return det;
    }
  }

  return det;
}

}  // namespace gridlock::core
