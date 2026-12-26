/**
 * @file PolyglotBuildDetector.cpp
 * @brief Pure filesystem & static manifest parsers for Rust/Cargo, Odin, and Zig,
 *        plus output/JSON parsers and `.gridlock/settings.toml` persistence.
 *        Performs ZERO subprocess execution.
 */

#include "PolyglotBuildDetector.hpp"
#include "providers/BuildSystemRegistry.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <sstream>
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

bool dirHasAnyPolyglotManifest(const QDir& dir) {
  return dir.exists(QStringLiteral("Cargo.toml")) || dir.exists(QStringLiteral("ols.json")) ||
         dir.exists(QStringLiteral("build.zig")) || dir.exists(QStringLiteral("build.zig.zon")) ||
         dirHasOdinFiles(dir);
}

// ---------------------------------------------------------------------------
// Inert ZON (Zig Object Notation) tokenizer & parser (zero subprocesses)
// ---------------------------------------------------------------------------

enum class ZonTokKind { Eof, LBrace, RBrace, Dot, Equal, Comma, String, Ident, AtString, Invalid };

struct ZonTok {
  ZonTokKind kind = ZonTokKind::Eof;
  QString text;
};

class ZonParser {
 public:
  explicit ZonParser(const QString& src) : m_src(src) {}

  ZigZonInfo parse(const QString& zonPath) {
    ZigZonInfo info;
    info.zonPath = zonPath;
    advance();
    if (!consume(ZonTokKind::Dot) || !consume(ZonTokKind::LBrace)) {
      info.parseError = QStringLiteral("Expected '.{' at top level of build.zig.zon");
      return info;
    }
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!consume(ZonTokKind::Dot)) {
        info.parseError = QStringLiteral("Expected '.field' identifier inside build.zig.zon");
        return info;
      }
      QString fieldName;
      if (!readFieldName(&fieldName)) {
        info.parseError = QStringLiteral("Invalid field name in build.zig.zon");
        return info;
      }
      if (!consume(ZonTokKind::Equal)) {
        info.parseError = QStringLiteral("Expected '=' after field '.%1'").arg(fieldName);
        return info;
      }
      if (fieldName == QLatin1String("name")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string or enum literal for '.name'");
          return info;
        }
        info.name = val;
      } else if (fieldName == QLatin1String("version")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string literal for '.version'");
          return info;
        }
        info.version = val;
      } else if (fieldName == QLatin1String("minimum_zig_version")) {
        QString val;
        if (!readScalarOrEnumString(&val)) {
          info.parseError = QStringLiteral("Expected string literal for '.minimum_zig_version'");
          return info;
        }
        info.minimumZigVersion = val;
      } else if (fieldName == QLatin1String("dependencies")) {
        if (!parseDependencies(&info.dependencies)) {
          info.parseError = QStringLiteral("Malformed '.dependencies' block in build.zig.zon");
          return info;
        }
      } else {
        if (!skipValue(0)) {
          info.parseError = QStringLiteral("Malformed value for field '.%1'").arg(fieldName);
          return info;
        }
      }
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    if (!consume(ZonTokKind::RBrace)) {
      info.parseError = QStringLiteral("Unterminated top-level '.{' block in build.zig.zon");
      return info;
    }
    if (m_cur.kind != ZonTokKind::Eof) {
      info.parseError = QStringLiteral("Unexpected trailing tokens after closing '}' in build.zig.zon");
      return info;
    }
    info.parseOk = true;
    return info;
  }

 private:
  void skipWsAndComments() {
    while (m_pos < m_src.size()) {
      const QChar c = m_src.at(m_pos);
      if (c.isSpace()) {
        ++m_pos;
        continue;
      }
      if (c == QLatin1Char('/') && m_pos + 1 < m_src.size() && m_src.at(m_pos + 1) == QLatin1Char('/')) {
        m_pos += 2;
        while (m_pos < m_src.size() && m_src.at(m_pos) != QLatin1Char('\n')) ++m_pos;
        continue;
      }
      break;
    }
  }

  ZonTok nextToken() {
    skipWsAndComments();
    if (m_pos >= m_src.size()) return {ZonTokKind::Eof, {}};
    const QChar c = m_src.at(m_pos);
    if (c == QLatin1Char('{')) { ++m_pos; return {ZonTokKind::LBrace, QStringLiteral("{")}; }
    if (c == QLatin1Char('}')) { ++m_pos; return {ZonTokKind::RBrace, QStringLiteral("}")}; }
    if (c == QLatin1Char('.')) { ++m_pos; return {ZonTokKind::Dot, QStringLiteral(".")}; }
    if (c == QLatin1Char('=')) { ++m_pos; return {ZonTokKind::Equal, QStringLiteral("=")}; }
    if (c == QLatin1Char(',')) { ++m_pos; return {ZonTokKind::Comma, QStringLiteral(",")}; }
    if (c == QLatin1Char('@') && m_pos + 1 < m_src.size() && m_src.at(m_pos + 1) == QLatin1Char('"')) {
      ++m_pos;
      ZonTok s = readQuotedString();
      if (s.kind == ZonTokKind::String) s.kind = ZonTokKind::AtString;
      return s;
    }
    if (c == QLatin1Char('"')) return readQuotedString();
    if (c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-')) {
      const qsizetype start = m_pos;
      while (m_pos < m_src.size()) {
        const QChar ch = m_src.at(m_pos);
        if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('-')) {
          ++m_pos;
        } else {
          break;
        }
      }
      return {ZonTokKind::Ident, m_src.mid(start, m_pos - start)};
    }
    ++m_pos;
    return {ZonTokKind::Invalid, QString(c)};
  }

  ZonTok readQuotedString() {
    if (m_pos >= m_src.size() || m_src.at(m_pos) != QLatin1Char('"')) return {ZonTokKind::Invalid, {}};
    ++m_pos;
    QString out;
    while (m_pos < m_src.size()) {
      const QChar ch = m_src.at(m_pos++);
      if (ch == QLatin1Char('"')) return {ZonTokKind::String, out};
      if (ch == QLatin1Char('\n')) return {ZonTokKind::Invalid, {}};
      if (ch == QLatin1Char('\\')) {
        if (m_pos >= m_src.size()) return {ZonTokKind::Invalid, {}};
        const QChar esc = m_src.at(m_pos++);
        if (esc == QLatin1Char('n')) out.append(QLatin1Char('\n'));
        else if (esc == QLatin1Char('t')) out.append(QLatin1Char('\t'));
        else if (esc == QLatin1Char('r')) out.append(QLatin1Char('\r'));
        else out.append(esc);
      } else {
        out.append(ch);
      }
    }
    return {ZonTokKind::Invalid, {}};
  }

  void advance() { m_cur = nextToken(); }

  bool consume(ZonTokKind k) {
    if (m_cur.kind != k) return false;
    advance();
    return true;
  }

  bool readFieldName(QString* out) {
    if (m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
      *out = m_cur.text;
      advance();
      return true;
    }
    return false;
  }

  bool readScalarOrEnumString(QString* out) {
    if (m_cur.kind == ZonTokKind::String) {
      *out = m_cur.text;
      advance();
      return true;
    }
    if (m_cur.kind == ZonTokKind::Dot) {
      advance();
      return readFieldName(out);
    }
    return false;
  }

  bool parseDependencies(QStringList* outDeps) {
    if (!consume(ZonTokKind::Dot) || !consume(ZonTokKind::LBrace)) return false;
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!consume(ZonTokKind::Dot)) return false;
      QString depName;
      if (!readFieldName(&depName)) return false;
      if (!consume(ZonTokKind::Equal)) return false;
      if (!skipValue(0)) return false;
      if (!depName.isEmpty() && !outDeps->contains(depName)) outDeps->append(depName);
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    return consume(ZonTokKind::RBrace);
  }

  bool skipValue(int depth) {
    if (depth > 32) return false;
    if (m_cur.kind == ZonTokKind::String || m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
      advance();
      return true;
    }
    if (m_cur.kind == ZonTokKind::Dot) {
      advance();
      if (m_cur.kind == ZonTokKind::Ident || m_cur.kind == ZonTokKind::AtString) {
        advance();
        return true;
      }
      if (m_cur.kind == ZonTokKind::LBrace) {
        advance();
        while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
          if (m_cur.kind == ZonTokKind::Dot) {
            advance();
            QString ignored;
            if (m_cur.kind == ZonTokKind::LBrace) {
              // Nested anonymous tuple/struct inside list: .{ .{ ... } }
              if (!skipBraceBody(depth + 1)) return false;
            } else if (readFieldName(&ignored)) {
              if (m_cur.kind == ZonTokKind::Equal) {
                advance();
                if (!skipValue(depth + 1)) return false;
              }
            } else {
              return false;
            }
          } else {
            if (!skipValue(depth + 1)) return false;
          }
          if (m_cur.kind == ZonTokKind::Comma) advance();
        }
        return consume(ZonTokKind::RBrace);
      }
      return false;
    }
    return false;
  }

  bool skipBraceBody(int depth) {
    if (depth > 32 || !consume(ZonTokKind::LBrace)) return false;
    while (m_cur.kind != ZonTokKind::RBrace && m_cur.kind != ZonTokKind::Eof) {
      if (!skipValue(depth + 1)) return false;
      if (m_cur.kind == ZonTokKind::Comma) advance();
    }
    return consume(ZonTokKind::RBrace);
  }

  QString m_src;
  qsizetype m_pos = 0;
  ZonTok m_cur;
};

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

QString PolyglotBuildDetector::kindDisplayName(PolyglotBuildKind kind) {
  switch (kind) {
    case PolyglotBuildKind::Cargo: return QStringLiteral("Cargo (Rust)");
    case PolyglotBuildKind::RustStandalone: return QStringLiteral("Rust (Standalone)");
    case PolyglotBuildKind::Odin: return QStringLiteral("Odin");
    case PolyglotBuildKind::ZigBuild: return QStringLiteral("Zig (build.zig)");
    case PolyglotBuildKind::ZigStandalone: return QStringLiteral("Zig (Standalone)");
    case PolyglotBuildKind::None:
    default: return QStringLiteral("None");
  }
}

CargoManifestInfo PolyglotBuildDetector::parseCargoToml(const QString& cargoTomlPath) {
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

void PolyglotBuildDetector::parseRustToolchainInDir(const QString& dirPath, CargoManifestInfo* manifest) {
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

OdinManifestInfo PolyglotBuildDetector::parseOlsJson(const QString& olsJsonPath) {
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

ZigZonInfo PolyglotBuildDetector::parseZigZonText(const QString& text, const QString& zonPath) {
  ZonParser parser(text);
  return parser.parse(zonPath);
}

ZigZonInfo PolyglotBuildDetector::parseZigZon(const QString& zonPath) {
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

int PolyglotBuildDetector::compareSemver(const QString& actual, const QString& minimum) {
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

PolyglotBuildDetection PolyglotBuildDetector::detectProject(const QString& targetPath,
                                                            const QString& workspaceRoot,
                                                            const QString& buildSystemOverride) {
  PolyglotBuildDetection det;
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
      if (dirHasAnyPolyglotManifest(QDir(sub.absoluteFilePath()))) {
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
    det.kind = PolyglotBuildKind::RustStandalone;
    det.projectRoot = leafDir;
    det.manifestPath = targetClean;
    det.singleSourceFile = targetClean;
    return det;
  }
  if (explicitZigSingle && tInfo.isFile()) {
    det.kind = PolyglotBuildKind::ZigStandalone;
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
      det.kind = PolyglotBuildKind::Cargo;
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
      det.kind = hasBuildZig ? PolyglotBuildKind::ZigBuild : PolyglotBuildKind::ZigStandalone;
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
      det.kind = PolyglotBuildKind::Odin;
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
      det.kind = PolyglotBuildKind::RustStandalone;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      parseRustToolchainInDir(leafDir, &det.cargo);
      return det;
    }
    if (extLower == QLatin1String("odin")) {
      det.kind = PolyglotBuildKind::Odin;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      return det;
    }
    if (extLower == QLatin1String("zig")) {
      det.kind = PolyglotBuildKind::ZigStandalone;
      det.projectRoot = leafDir;
      det.manifestPath = targetClean;
      det.singleSourceFile = targetClean;
      return det;
    }
  }

  return det;
}

PolyglotWorkspaceSettings PolyglotBuildDetector::loadWorkspaceSettings(const QString& workspaceRoot) {
  PolyglotWorkspaceSettings s;
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return s;
  const QString settingsFile = QDir(root).filePath(QStringLiteral(".gridlock/settings.toml"));
  if (!QFileInfo::exists(settingsFile)) return s;

  try {
    const toml::table tbl = toml::parse_file(settingsFile.toStdString());
    if (const auto* pb = tbl["polyglot_build"].as_table()) {
      s.buildSystemOverride = QString::fromStdString((*pb)["build_system_override"].value_or("auto"));
      s.rustToolchain = QString::fromStdString((*pb)["rust_toolchain"].value_or(""));
      s.cargoPackage = QString::fromStdString((*pb)["cargo_package"].value_or(""));
      s.cargoBin = QString::fromStdString((*pb)["cargo_bin"].value_or(""));
      s.cargoProfile = QString::fromStdString((*pb)["cargo_profile"].value_or("dev"));
      s.cargoFeatures = QString::fromStdString((*pb)["cargo_features"].value_or(""));
      s.cargoNoDefaultFeatures = (*pb)["cargo_no_default_features"].value_or(false);
      s.cargoTargetTriple = QString::fromStdString((*pb)["cargo_target_triple"].value_or(""));
      s.cargoExtraArgs = QString::fromStdString((*pb)["cargo_extra_args"].value_or(""));
      s.rustGdbPath = QString::fromStdString((*pb)["rust_gdb_path"].value_or(""));
      s.rustLldbPath = QString::fromStdString((*pb)["rust_lldb_path"].value_or(""));

      s.odinPath = QString::fromStdString((*pb)["odin_path"].value_or(""));
      s.odinSingleFileMode = (*pb)["odin_single_file_mode"].value_or(false);
      s.odinSingleFile = QString::fromStdString((*pb)["odin_single_file"].value_or(""));
      s.odinDebugPreset = (*pb)["odin_debug_preset"].value_or(true);
      s.odinOptMode = QString::fromStdString((*pb)["odin_opt_mode"].value_or("none"));
      s.odinBuildMode = QString::fromStdString((*pb)["odin_build_mode"].value_or("exe"));
      s.odinExtraCollections = QString::fromStdString((*pb)["odin_extra_collections"].value_or(""));
      s.odinVet = (*pb)["odin_vet"].value_or(false);
      s.odinStrictStyle = (*pb)["odin_strict_style"].value_or(false);
      s.odinJsonErrors = (*pb)["odin_json_errors"].value_or(true);
      s.odinKeepTestExecutable = (*pb)["odin_keep_test_executable"].value_or(true);
      s.odinExtraArgs = QString::fromStdString((*pb)["odin_extra_args"].value_or(""));

      s.zigPath = QString::fromStdString((*pb)["zig_path"].value_or(""));
      s.zigStep = QString::fromStdString((*pb)["zig_step"].value_or("install"));
      s.zigOptimize = QString::fromStdString((*pb)["zig_optimize"].value_or("Debug"));
      s.zigTargetTriple = QString::fromStdString((*pb)["zig_target_triple"].value_or(""));
      s.zigExtraArgs = QString::fromStdString((*pb)["zig_extra_args"].value_or(""));

      s.outputBinaryOverride = QString::fromStdString((*pb)["output_binary_override"].value_or(""));
    }
  } catch (...) {
  }
  return s;
}

bool PolyglotBuildDetector::saveWorkspaceSettings(const QString& workspaceRoot,
                                                  const PolyglotWorkspaceSettings& s) {
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return false;
  QDir dir(root);
  if (!dir.mkpath(QStringLiteral(".gridlock"))) return false;
  const QString settingsFile = dir.filePath(QStringLiteral(".gridlock/settings.toml"));

  toml::table tbl;
  if (QFileInfo::exists(settingsFile)) {
    try {
      tbl = toml::parse_file(settingsFile.toStdString());
    } catch (...) {
      return false;
    }
  }

  toml::table pb;
  pb.insert_or_assign("build_system_override",
                      (s.buildSystemOverride.trimmed().isEmpty() ? QStringLiteral("auto")
                                                                 : s.buildSystemOverride.trimmed())
                          .toStdString());
  pb.insert_or_assign("rust_toolchain", s.rustToolchain.trimmed().toStdString());
  pb.insert_or_assign("cargo_package", s.cargoPackage.trimmed().toStdString());
  pb.insert_or_assign("cargo_bin", s.cargoBin.trimmed().toStdString());
  pb.insert_or_assign("cargo_profile",
                      (s.cargoProfile.trimmed().isEmpty() ? QStringLiteral("dev") : s.cargoProfile.trimmed())
                          .toStdString());
  pb.insert_or_assign("cargo_features", s.cargoFeatures.trimmed().toStdString());
  pb.insert_or_assign("cargo_no_default_features", s.cargoNoDefaultFeatures);
  pb.insert_or_assign("cargo_target_triple", s.cargoTargetTriple.trimmed().toStdString());
  pb.insert_or_assign("cargo_extra_args", s.cargoExtraArgs.trimmed().toStdString());
  pb.insert_or_assign("rust_gdb_path", s.rustGdbPath.trimmed().toStdString());
  pb.insert_or_assign("rust_lldb_path", s.rustLldbPath.trimmed().toStdString());

  pb.insert_or_assign("odin_path", s.odinPath.trimmed().toStdString());
  pb.insert_or_assign("odin_single_file_mode", s.odinSingleFileMode);
  pb.insert_or_assign("odin_single_file", s.odinSingleFile.trimmed().toStdString());
  pb.insert_or_assign("odin_debug_preset", s.odinDebugPreset);
  pb.insert_or_assign("odin_opt_mode",
                      (s.odinOptMode.trimmed().isEmpty() ? QStringLiteral("none") : s.odinOptMode.trimmed())
                          .toStdString());
  pb.insert_or_assign("odin_build_mode",
                      (s.odinBuildMode.trimmed().isEmpty() ? QStringLiteral("exe") : s.odinBuildMode.trimmed())
                          .toStdString());
  pb.insert_or_assign("odin_extra_collections", s.odinExtraCollections.trimmed().toStdString());
  pb.insert_or_assign("odin_vet", s.odinVet);
  pb.insert_or_assign("odin_strict_style", s.odinStrictStyle);
  pb.insert_or_assign("odin_json_errors", s.odinJsonErrors);
  pb.insert_or_assign("odin_keep_test_executable", s.odinKeepTestExecutable);
  pb.insert_or_assign("odin_extra_args", s.odinExtraArgs.trimmed().toStdString());

  pb.insert_or_assign("zig_path", s.zigPath.trimmed().toStdString());
  pb.insert_or_assign("zig_step",
                      (s.zigStep.trimmed().isEmpty() ? QStringLiteral("install") : s.zigStep.trimmed()).toStdString());
  pb.insert_or_assign("zig_optimize",
                      (s.zigOptimize.trimmed().isEmpty() ? QStringLiteral("Debug") : s.zigOptimize.trimmed())
                          .toStdString());
  pb.insert_or_assign("zig_target_triple", s.zigTargetTriple.trimmed().toStdString());
  pb.insert_or_assign("zig_extra_args", s.zigExtraArgs.trimmed().toStdString());

  pb.insert_or_assign("output_binary_override", s.outputBinaryOverride.trimmed().toStdString());
  tbl.insert_or_assign("polyglot_build", std::move(pb));

  std::ostringstream oss;
  oss << tbl << '\n';
  const std::string outBytes = oss.str();

  QSaveFile out(settingsFile);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  if (out.write(outBytes.data(), static_cast<qint64>(outBytes.size())) != static_cast<qint64>(outBytes.size())) {
    out.cancelWriting();
    return false;
  }
  return out.commit();
}

}  // namespace gridlock::core
