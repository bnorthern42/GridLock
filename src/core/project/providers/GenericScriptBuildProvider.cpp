/**
 * @file GenericScriptBuildProvider.cpp
 * @brief Opt-in, trust-gated, argv-only `[build.generic]` provider backed by `.gridlock/workspace.toml`.
 */

#include "GenericScriptBuildProvider.hpp"
#include "NativeBuildProviderHelpers.hpp"

#include <toml++/toml.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <sstream>
#include <string>

namespace gridlock::core {

namespace {

bool hasUnsafeControlBytes(const QString& text) {
  for (const QChar ch : text) {
    if (ch == QChar(0) || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
      return true;
    }
  }
  return false;
}

bool isWithinRoot(const QString& candidate, const QString& canonRoot) {
  if (candidate.isEmpty() || canonRoot.isEmpty()) return false;
  const QString cleanCand = QDir::cleanPath(candidate);
  const QString cleanRoot = QDir::cleanPath(canonRoot);
  if (cleanCand == cleanRoot) return true;
  if (cleanRoot == QLatin1String("/")) return cleanCand.startsWith(QLatin1Char('/'));
  return cleanCand.startsWith(cleanRoot + QLatin1Char('/'));
}

QString canonicalBaseRoot(const QString& workspaceRoot) {
  const QString trimmed = workspaceRoot.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if (fi.exists() && !fi.canonicalFilePath().isEmpty()) {
    return QDir::cleanPath(fi.canonicalFilePath());
  }
  return QDir::cleanPath(fi.absoluteFilePath());
}

bool resolveContainedPath(const QString& rawSubPath,
                          const QString& workspaceRoot,
                          const QString& fieldLabel,
                          QString* resolvedOut,
                          QString* errorOut) {
  const QString canonRoot = canonicalBaseRoot(workspaceRoot);
  if (canonRoot.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Generic build provider requires a valid workspace root.");
    return false;
  }
  if (hasUnsafeControlBytes(rawSubPath)) {
    if (errorOut) {
      *errorOut = QStringLiteral("Generic build %1 contains invalid control or newline characters.").arg(fieldLabel);
    }
    return false;
  }
  const QString trimmed = rawSubPath.trimmed();
  if (trimmed.isEmpty()) {
    if (resolvedOut) *resolvedOut = canonRoot;
    return true;
  }

  // Build candidate path and check lexical containment first.
  const QString joined = QDir::isAbsolutePath(trimmed) ? trimmed : QDir(canonRoot).filePath(trimmed);
  const QString cleaned = QDir::cleanPath(joined);
  if (!isWithinRoot(cleaned, canonRoot)) {
    if (errorOut) {
      *errorOut = QStringLiteral("Generic build %1 ('%2') escapes workspace root '%3'.")
                      .arg(fieldLabel, trimmed, canonRoot);
    }
    return false;
  }

  // Walk every component from the deepest path upward to catch symlinks (including dangling ones)
  // pointing outside the canonical workspace root.
  QString cur = cleaned;
  for (int depth = 0; depth < 64; ++depth) {
    const QFileInfo fi(cur);
    if (fi.isSymLink()) {
      const QString target = fi.canonicalFilePath().isEmpty() ? fi.symLinkTarget() : fi.canonicalFilePath();
      if (target.isEmpty() || !isWithinRoot(target, canonRoot)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Generic build %1 ('%2') escapes workspace root via symlink.")
                          .arg(fieldLabel, trimmed);
        }
        return false;
      }
    } else if (fi.exists()) {
      const QString canonCur = fi.canonicalFilePath();
      if (!canonCur.isEmpty() && !isWithinRoot(canonCur, canonRoot)) {
        if (errorOut) {
          *errorOut = QStringLiteral("Generic build %1 ('%2') resolves outside workspace root '%3'.")
                          .arg(fieldLabel, trimmed, canonRoot);
        }
        return false;
      }
      break;
    }
    if (cur == canonRoot) break;
    const QString parent = QDir::cleanPath(fi.absolutePath());
    if (parent.isEmpty() || parent == cur) break;
    cur = parent;
  }

  if (resolvedOut) {
    const QFileInfo finalFi(cleaned);
    *resolvedOut = (finalFi.exists() && !finalFi.canonicalFilePath().isEmpty())
                       ? QDir::cleanPath(finalFi.canonicalFilePath())
                       : cleaned;
  }
  return true;
}

bool readStringArray(const toml::table& tbl,
                     const char* key,
                     QStringList& out,
                     QString* errorOut) {
  out.clear();
  const auto* node = tbl.get(key);
  if (!node) return true;
  const auto* arr = node->as_array();
  if (!arr) {
    if (errorOut) {
      *errorOut = QStringLiteral("[build.generic].%1 must be an array of strings.").arg(QLatin1String(key));
    }
    return false;
  }
  for (const auto& elem : *arr) {
    const auto* str = elem.as_string();
    if (!str) {
      if (errorOut) {
        *errorOut = QStringLiteral("[build.generic].%1 entries must all be strings.").arg(QLatin1String(key));
      }
      return false;
    }
    const std::string& raw = str->get();
    out.append(QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size())));
  }
  return true;
}

toml::array toTomlArray(const QStringList& list) {
  toml::array arr;
  for (const QString& item : list) {
    const QByteArray utf8 = item.toUtf8();
    arr.push_back(std::string(utf8.constData(), static_cast<size_t>(utf8.size())));
  }
  return arr;
}

bool validateArgsList(const QStringList& args, const QString& fieldLabel, QString* errorOut) {
  for (const QString& arg : args) {
    if (hasUnsafeControlBytes(arg)) {
      if (errorOut) {
        *errorOut = QStringLiteral("Generic build %1 contains invalid NUL or newline bytes.").arg(fieldLabel);
      }
      return false;
    }
  }
  return true;
}

QVector<BuildCommandSpec> buildValidatedStep(const BuildContext& ctx,
                                             const QStringList GenericBuildConfig::* argsMember,
                                             bool requireNonEmptyArgs) {
  const QString trustRoot = detail::trustRootForContext(ctx);
  if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};

  const QString root = detail::effectiveRootForContext(ctx);
  QString loadErr;
  const GenericBuildConfig cfg = GenericScriptBuildProvider::loadConfig(root, &loadErr);
  if (!cfg.present) {
    if (ctx.errorOut) {
      *ctx.errorOut = !loadErr.isEmpty()
                          ? loadErr
                          : QStringLiteral("No [build.generic] section configured in .gridlock/workspace.toml.");
    }
    return {};
  }

  QString resolvedWorkDir;
  QStringList resolvedOutputDirs;
  if (!GenericScriptBuildProvider::validateConfig(cfg, root, &resolvedWorkDir, &resolvedOutputDirs, ctx.errorOut)) {
    return {};
  }

  QStringList args = cfg.*argsMember;
  if (requireNonEmptyArgs && args.isEmpty()) return {};
  if (!ctx.goalOrTarget.trimmed().isEmpty()) {
    if (hasUnsafeControlBytes(ctx.goalOrTarget)) {
      if (ctx.errorOut) *ctx.errorOut = QStringLiteral("Generic build target contains invalid control bytes.");
      return {};
    }
    args << ctx.goalOrTarget.trimmed();
  }

  const QString buildDir = !resolvedOutputDirs.isEmpty() ? resolvedOutputDirs.first() : resolvedWorkDir;
  return {detail::makeNativeBuildSpec(BuildToolKind::Custom, QStringLiteral("generic_script"),
                                      cfg.program.trimmed(), args, resolvedWorkDir, buildDir)};
}

}  // namespace

GenericBuildConfig GenericScriptBuildProvider::parseConfigText(const QString& tomlText, QString* errorOut) {
  GenericBuildConfig cfg;
  if (tomlText.trimmed().isEmpty()) return cfg;
  try {
    const QByteArray utf8 = tomlText.toUtf8();
    const toml::table tbl = toml::parse(std::string_view(utf8.constData(), static_cast<size_t>(utf8.size())));
    const auto* buildTbl = tbl["build"].as_table();
    if (!buildTbl) return cfg;
    const auto* genTbl = (*buildTbl)["generic"].as_table();
    if (!genTbl) return cfg;
    cfg.present = true;

    if (const auto* progNode = genTbl->get("program")) {
      if (const auto* str = progNode->as_string()) {
        const std::string& raw = str->get();
        cfg.program = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
      } else if (errorOut) {
        *errorOut = QStringLiteral("[build.generic].program must be a string.");
      }
    }
    if (const auto* wdNode = genTbl->get("working_dir")) {
      if (const auto* str = wdNode->as_string()) {
        const std::string& raw = str->get();
        cfg.workingDir = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
      } else if (errorOut) {
        *errorOut = QStringLiteral("[build.generic].working_dir must be a string.");
      }
    }
    (void)readStringArray(*genTbl, "build_args", cfg.buildArgs, errorOut);
    (void)readStringArray(*genTbl, "configure_args", cfg.configureArgs, errorOut);
    (void)readStringArray(*genTbl, "test_args", cfg.testArgs, errorOut);
    (void)readStringArray(*genTbl, "clean_args", cfg.cleanArgs, errorOut);
    (void)readStringArray(*genTbl, "output_dirs", cfg.outputDirs, errorOut);
  } catch (const std::exception& e) {
    if (errorOut) {
      *errorOut = QStringLiteral("Failed to parse .gridlock/workspace.toml [build.generic]: %1")
                      .arg(QString::fromUtf8(e.what()));
    }
  }
  return cfg;
}

GenericBuildConfig GenericScriptBuildProvider::loadConfig(const QString& workspaceRoot, QString* errorOut) {
  if (workspaceRoot.trimmed().isEmpty()) return {};
  const QString path = QDir(workspaceRoot.trimmed()).filePath(QStringLiteral(".gridlock/workspace.toml"));
  QFile f(path);
  if (!f.exists() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
  return parseConfigText(QString::fromUtf8(f.read(256 * 1024)), errorOut);
}

bool GenericScriptBuildProvider::saveConfig(const QString& workspaceRoot,
                                            const GenericBuildConfig& cfg,
                                            QString* errorOut) {
  if (workspaceRoot.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Workspace root is empty.");
    return false;
  }
  if (!validateConfig(cfg, workspaceRoot, nullptr, nullptr, errorOut)) {
    return false;
  }

  QDir dir(workspaceRoot.trimmed());
  if (!dir.mkpath(QStringLiteral(".gridlock"))) {
    if (errorOut) *errorOut = QStringLiteral("Failed to create .gridlock directory.");
    return false;
  }
  const QString workspaceFile = dir.filePath(QStringLiteral(".gridlock/workspace.toml"));
  toml::table rootTbl;
  if (QFileInfo::exists(workspaceFile)) {
    try {
      rootTbl = toml::parse_file(workspaceFile.toStdString());
    } catch (const std::exception& e) {
      if (errorOut) {
        *errorOut = QStringLiteral("Refusing to overwrite malformed workspace.toml: %1")
                        .arg(QString::fromUtf8(e.what()));
      }
      return false;
    }
  }

  toml::table buildTbl;
  if (const auto* existingBuild = rootTbl["build"].as_table()) {
    buildTbl = *existingBuild;
  }
  toml::table genTbl;
  if (const auto* existingGen = buildTbl["generic"].as_table()) {
    genTbl = *existingGen;
  }

  const QByteArray progUtf8 = cfg.program.trimmed().toUtf8();
  genTbl.insert_or_assign("program", std::string(progUtf8.constData(), static_cast<size_t>(progUtf8.size())));
  genTbl.insert_or_assign("build_args", toTomlArray(cfg.buildArgs));
  if (!cfg.configureArgs.isEmpty()) genTbl.insert_or_assign("configure_args", toTomlArray(cfg.configureArgs));
  else genTbl.erase("configure_args");
  if (!cfg.testArgs.isEmpty()) genTbl.insert_or_assign("test_args", toTomlArray(cfg.testArgs));
  else genTbl.erase("test_args");
  if (!cfg.cleanArgs.isEmpty()) genTbl.insert_or_assign("clean_args", toTomlArray(cfg.cleanArgs));
  else genTbl.erase("clean_args");
  if (!cfg.outputDirs.isEmpty()) genTbl.insert_or_assign("output_dirs", toTomlArray(cfg.outputDirs));
  else genTbl.erase("output_dirs");
  if (!cfg.workingDir.trimmed().isEmpty()) {
    const QByteArray wdUtf8 = cfg.workingDir.trimmed().toUtf8();
    genTbl.insert_or_assign("working_dir", std::string(wdUtf8.constData(), static_cast<size_t>(wdUtf8.size())));
  } else {
    genTbl.erase("working_dir");
  }

  buildTbl.insert_or_assign("generic", std::move(genTbl));
  rootTbl.insert_or_assign("build", std::move(buildTbl));

  std::ostringstream oss;
  oss << rootTbl << "\n";
  const std::string serialized = oss.str();

  QSaveFile sf(workspaceFile);
  if (!sf.open(QIODevice::WriteOnly | QIODevice::Text) ||
      sf.write(serialized.data(), static_cast<qint64>(serialized.size())) !=
          static_cast<qint64>(serialized.size()) ||
      !sf.commit()) {
    if (errorOut) *errorOut = QStringLiteral("Failed to write %1 atomically.").arg(workspaceFile);
    return false;
  }
  return true;
}

bool GenericScriptBuildProvider::validateConfig(const GenericBuildConfig& cfg,
                                                const QString& workspaceRoot,
                                                QString* resolvedWorkingDirOut,
                                                QStringList* resolvedOutputDirsOut,
                                                QString* errorOut) {
  if (!cfg.present) {
    if (errorOut) *errorOut = QStringLiteral("[build.generic] is not present.");
    return false;
  }
  if (hasUnsafeControlBytes(cfg.program)) {
    if (errorOut) *errorOut = QStringLiteral("[build.generic].program contains invalid NUL or newline bytes.");
    return false;
  }
  if (cfg.program.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("[build.generic].program must not be empty.");
    return false;
  }
  if (!validateArgsList(cfg.buildArgs, QStringLiteral("build_args"), errorOut) ||
      !validateArgsList(cfg.configureArgs, QStringLiteral("configure_args"), errorOut) ||
      !validateArgsList(cfg.testArgs, QStringLiteral("test_args"), errorOut) ||
      !validateArgsList(cfg.cleanArgs, QStringLiteral("clean_args"), errorOut)) {
    return false;
  }
  if (!resolveContainedPath(cfg.workingDir, workspaceRoot, QStringLiteral("working_dir"),
                            resolvedWorkingDirOut, errorOut)) {
    return false;
  }
  if (resolvedOutputDirsOut) resolvedOutputDirsOut->clear();
  for (const QString& outDir : cfg.outputDirs) {
    QString resolvedDir;
    if (!resolveContainedPath(outDir, workspaceRoot, QStringLiteral("output_dirs"), &resolvedDir, errorOut)) {
      return false;
    }
    if (resolvedOutputDirsOut) resolvedOutputDirsOut->append(resolvedDir);
  }
  return true;
}

BuildDetectionMatch GenericScriptBuildProvider::detect(const QString& dir,
                                                       const ProjectFileSnapshot& snapshot) const {
  const QString normDir = snapshot.normalizePath(dir);
  if (normDir.isEmpty()) return {};
  const QString wsToml = QDir::cleanPath(normDir + QStringLiteral("/.gridlock/workspace.toml"));
  if (!snapshot.isFile(wsToml)) return {};
  const QString text = snapshot.readHeadText(wsToml, 256 * 1024);
  const GenericBuildConfig cfg = parseConfigText(text);
  if (!cfg.present || cfg.program.trimmed().isEmpty() || hasUnsafeControlBytes(cfg.program)) {
    return {};
  }

  BuildDetectionMatch m;
  m.matched = true;
  m.providerId = id();
  m.displayName = displayName();
  m.toolKind = legacyToolKind();
  m.projectRoot = normDir;
  m.manifestPath = wsToml;
  m.precedence = precedence();
  return m;
}

QVector<BuildCommandSpec> GenericScriptBuildProvider::configureSteps(const BuildContext& ctx) const {
  return buildValidatedStep(ctx, &GenericBuildConfig::configureArgs, true);
}

QVector<BuildCommandSpec> GenericScriptBuildProvider::buildSteps(const BuildContext& ctx) const {
  return buildValidatedStep(ctx, &GenericBuildConfig::buildArgs, false);
}

QVector<BuildCommandSpec> GenericScriptBuildProvider::cleanSteps(const BuildContext& ctx) const {
  return buildValidatedStep(ctx, &GenericBuildConfig::cleanArgs, true);
}

QVector<BuildCommandSpec> GenericScriptBuildProvider::testSteps(const BuildContext& ctx) const {
  return buildValidatedStep(ctx, &GenericBuildConfig::testArgs, true);
}

std::shared_ptr<process::ProcessHandle> GenericScriptBuildProvider::probeToolsAsync(
    process::IProcessRunner& runner,
    const BuildContext& ctx,
    std::function<void(ToolProbeResult)> onDone) const {
  const QString root = detail::effectiveRootForContext(ctx);
  QString err;
  const GenericBuildConfig cfg = loadConfig(root, &err);
  if (!cfg.present || !validateConfig(cfg, root, nullptr, nullptr, &err)) {
    if (onDone) {
      ToolProbeResult res;
      res.ok = false;
      res.available = false;
      res.providerId = id();
      res.toolName = displayName();
      res.message = err.isEmpty() ? QStringLiteral("No valid [build.generic] program configured.") : err;
      onDone(std::move(res));
    }
    return std::make_shared<process::ProcessHandle>();
  }

  process::ProcessRequest req;
  req.program = cfg.program.trimmed();
  req.args = {QStringLiteral("--version")};
  req.workingDir = root;
  req.workspaceRoot = detail::trustRootForContext(ctx);
  req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 5000;
  return runner.runAsync(
      req,
      [pid = id(), prog = req.program, cb = std::move(onDone)](process::ProcessResult pr) {
        if (!cb) return;
        ToolProbeResult out;
        out.providerId = pid;
        out.toolName = QStringLiteral("Generic Script");
        out.toolPath = prog;
        if (pr.succeeded()) {
          out.ok = true;
          out.available = true;
          const QString text = QString::fromUtf8(pr.stdoutBytes.isEmpty() ? pr.stderrBytes : pr.stdoutBytes).trimmed();
          out.versionText = text.section(QLatin1Char('\n'), 0, 0).trimmed();
        } else {
          out.ok = false;
          out.available = false;
          const QString reason = pr.trustBlocked
                                     ? QStringLiteral("workspace is untrusted")
                                     : (!pr.errorString.trimmed().isEmpty()
                                            ? pr.errorString.trimmed()
                                            : QStringLiteral("executable unavailable"));
          out.message = QStringLiteral("Configured generic build tool '%1' is unavailable (%2).")
                            .arg(prog, reason);
        }
        cb(std::move(out));
      });
}

}  // namespace gridlock::core
