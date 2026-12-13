/**
 * @file PluginInstallerLua.cpp
 * @brief Detection and compiler-free installation for Lua-only remote Git repositories and raw `.lua` files.
 */

#include "PluginInstallerLua.hpp"

#include "PluginInstaller.hpp"
#include "loader/PluginManifestParser.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include "../managers/ConfigManager.hpp"

namespace gridlock::core::plugins {

namespace {

QString hostSharedLibSuffix() {
#if defined(_WIN32)
  return QStringLiteral(".dll");
#elif defined(__APPLE__)
  return QStringLiteral(".dylib");
#else
  return QStringLiteral(".so");
#endif
}

bool hasNativeBuildOrSources(const QString& dirPath) {
  const QDir d(dirPath);
  if (!d.exists()) return false;
  if (d.exists(QStringLiteral("meson.build")) || d.exists(QStringLiteral("CMakeLists.txt")) ||
      d.exists(QStringLiteral("Makefile")) || d.exists(QStringLiteral("GNUmakefile"))) {
    return true;
  }
  return !d.entryList({QStringLiteral("*.cpp"), QStringLiteral("*.cc"), QStringLiteral("*.cxx"), QStringLiteral("*.c")},
                      QDir::Files | QDir::NoSymLinks)
              .isEmpty();
}

bool hasLuaEntryOrScripts(const QString& dirPath) {
  const QDir d(dirPath);
  if (!d.exists()) return false;
  if (d.exists(QStringLiteral("init.lua"))) return true;
  return !d.entryList({QStringLiteral("*.lua")}, QDir::Files | QDir::NoSymLinks).isEmpty();
}

QString sanitizePluginSlug(const QString& rawSlug) {
  QString out;
  out.reserve(rawSlug.size());
  for (qsizetype i = 0; i < rawSlug.size(); ++i) {
    const char16_t c = rawSlug.at(i).unicode();
    if (QChar::isLetterOrNumber(c) || c == u'_' || c == u'-' || c == u'.') {
      out.append(QChar(c));
    }
  }
  while (out.startsWith(QLatin1Char('.')) || out.startsWith(QLatin1Char('-'))) out.remove(0, 1);
  if (out.isEmpty() || out == QLatin1String("..")) return QStringLiteral("lua_plugin");
  return out;
}

bool copyFileAtomically(const QString& srcPath, const QString& dstPath, QString* errorOut) {
  QFile in(srcPath);
  if (!in.open(QIODevice::ReadOnly)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to read Lua plugin file: %1").arg(srcPath);
    return false;
  }
  const QByteArray bytes = in.readAll();
  const QFileInfo dstFi(dstPath);
  if (!QDir().mkpath(dstFi.absolutePath())) {
    if (errorOut) *errorOut = QStringLiteral("Failed to create Lua plugin directory: %1").arg(dstFi.absolutePath());
    return false;
  }
  QSaveFile out(dstPath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to open destination file for writing: %1").arg(dstPath);
    return false;
  }
  if (out.write(bytes) != bytes.size() || !out.commit()) {
    if (errorOut) *errorOut = QStringLiteral("Failed to commit atomic write to: %1").arg(dstPath);
    return false;
  }
  QFile::setPermissions(dstPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup);
  return true;
}

}  // namespace

bool isRawLuaFileUrl(const QString& url) {
  const QString trimmed = url.trimmed();
  if (!trimmed.endsWith(QStringLiteral(".lua"), Qt::CaseInsensitive)) return false;
  return trimmed.startsWith(QStringLiteral("file:///")) || trimmed.startsWith(QStringLiteral("https://"));
}

bool isLuaOnlyPluginDirectory(const QString& rootDir, QString* resolvedLuaRootOut) {
  if (hasNativeBuildOrSources(rootDir)) return false;
  const QString subPlugin = QDir(rootDir).filePath(QStringLiteral("plugin"));
  if (hasNativeBuildOrSources(subPlugin)) return false;

  if (hasLuaEntryOrScripts(rootDir)) {
    if (resolvedLuaRootOut) *resolvedLuaRootOut = rootDir;
    return true;
  }
  if (hasLuaEntryOrScripts(subPlugin)) {
    if (resolvedLuaRootOut) *resolvedLuaRootOut = subPlugin;
    return true;
  }
  return false;
}

bool isLuaHostAvailable(const QString& installDir) {
  const QString luaLibName = QStringLiteral("libgridlock_lua") + hostSharedLibSuffix();
  QStringList searchDirs;
  if (!installDir.trimmed().isEmpty()) searchDirs.append(installDir.trimmed());
  const QString cfgPlugins = QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("plugins"));
  if (!searchDirs.contains(cfgPlugins)) searchDirs.append(cfgPlugins);
  const QString ws = ConfigManager::instance().workspacePath().trimmed();
  if (!ws.isEmpty()) {
    const QString wsPlugins = QDir(ws).filePath(QStringLiteral(".gridlock/plugins"));
    if (!searchDirs.contains(wsPlugins)) searchDirs.append(wsPlugins);
  }
  for (const QString& dir : searchDirs) {
    const QFileInfo fi(QDir(dir).filePath(luaLibName));
    if (fi.exists() && fi.isFile()) return true;
  }
  return false;
}

bool installLuaPluginDirectory(const QString& sourceDir,
                               const QString& destPluginsDir,
                               const QString& pluginSlug,
                               QString* installedInitPathOut,
                               QString* sha256Out,
                               QString* errorOut) {
  const QDir srcRoot(sourceDir);
  if (!srcRoot.exists()) {
    if (errorOut) *errorOut = QStringLiteral("Lua plugin source directory does not exist: %1").arg(sourceDir);
    return false;
  }

  const QString cleanSlug = sanitizePluginSlug(pluginSlug);
  const QString destPluginDir = QDir(destPluginsDir).filePath(cleanSlug);
  if (!QDir().mkpath(destPluginDir)) {
    if (errorOut) *errorOut = QStringLiteral("Failed to create Lua plugin directory: %1").arg(destPluginDir);
    return false;
  }

  const QStringList topLevelLua = srcRoot.entryList({QStringLiteral("*.lua")}, QDir::Files | QDir::NoSymLinks);
  const bool hasInitLua = srcRoot.exists(QStringLiteral("init.lua"));
  if (!hasInitLua && topLevelLua.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("No init.lua or *.lua script found in %1.").arg(sourceDir);
    return false;
  }

  QDirIterator it(sourceDir, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    it.next();
    const QFileInfo fi = it.fileInfo();
    const QString relPath = srcRoot.relativeFilePath(fi.absoluteFilePath());
    if (relPath.isEmpty() || relPath.startsWith(QStringLiteral(".git/")) ||
        relPath.contains(QStringLiteral("/.git/")) || relPath == QLatin1String(".git") ||
        relPath.startsWith(QStringLiteral(".."))) {
      continue;
    }
    const QString dstPath = QDir(destPluginDir).filePath(relPath);
    if (!copyFileAtomically(fi.absoluteFilePath(), dstPath, errorOut)) return false;
  }

  // If the repo ships a single top-level *.lua without init.lua, promote it to init.lua for auto-discovery.
  const QString destInitPath = QDir(destPluginDir).filePath(QStringLiteral("init.lua"));
  if (!hasInitLua && topLevelLua.size() == 1) {
    if (!copyFileAtomically(srcRoot.filePath(topLevelLua.first()), destInitPath, errorOut)) return false;
  }

  const QFileInfo initFi(destInitPath);
  const QString canonInit = !initFi.canonicalFilePath().isEmpty() ? initFi.canonicalFilePath() : initFi.absoluteFilePath();
  if (installedInitPathOut) *installedInitPathOut = canonInit;
  if (sha256Out) *sha256Out = PluginManifest::computeFileSha256Hex(canonInit);
  return true;
}

bool installRawLuaFile(const QString& localLuaFile,
                       const QString& destPluginsDir,
                       const QString& pluginSlug,
                       QString* installedInitPathOut,
                       QString* sha256Out,
                       QString* errorOut) {
  const QFileInfo srcFi(localLuaFile);
  if (!srcFi.exists() || !srcFi.isFile() || srcFi.isSymLink()) {
    if (errorOut) *errorOut = QStringLiteral("Lua script file not found or invalid: %1").arg(localLuaFile);
    return false;
  }
  const QString cleanSlug = sanitizePluginSlug(pluginSlug.isEmpty() ? srcFi.completeBaseName() : pluginSlug);
  const QString destInitPath = QDir(QDir(destPluginsDir).filePath(cleanSlug)).filePath(QStringLiteral("init.lua"));
  if (!copyFileAtomically(srcFi.absoluteFilePath(), destInitPath, errorOut)) return false;

  const QFileInfo initFi(destInitPath);
  const QString canonInit = !initFi.canonicalFilePath().isEmpty() ? initFi.canonicalFilePath() : initFi.absoluteFilePath();
  if (installedInitPathOut) *installedInitPathOut = canonInit;
  if (sha256Out) *sha256Out = PluginManifest::computeFileSha256Hex(canonInit);
  return true;
}

void PluginInstaller::finalizeLuaPluginInstall(const QString& sourcePath, bool isSingleFile) {
  const QString destDir = resolveTargetInstallDir();
  if (!QDir().mkpath(destDir)) {
    handleTaskFailure(QStringLiteral("Failed to create target plugin directory: %1").arg(destDir));
    return;
  }

  const QString commitSha = m_clonedRepoDir.isEmpty() ? QString() : PluginManifest::queryLocalHeadSha(m_clonedRepoDir);
  const QString slug = m_repoSlug.isEmpty() ? QStringLiteral("lua_plugin") : m_repoSlug;
  const QString prevInitPath = QDir(QDir(destDir).filePath(sanitizePluginSlug(slug))).filePath(QStringLiteral("init.lua"));
  const QString prevSha = QFileInfo::exists(prevInitPath) ? PluginManifest::computeFileSha256Hex(prevInitPath) : QString();

  QString installedInitPath, newSha, installErr;
  const bool ok = isSingleFile
                      ? installRawLuaFile(sourcePath, destDir, slug, &installedInitPath, &newSha, &installErr)
                      : installLuaPluginDirectory(sourcePath, destDir, slug, &installedInitPath, &newSha, &installErr);
  if (!ok) {
    handleTaskFailure(installErr);
    return;
  }

  if (!newSha.isEmpty() && newSha != prevSha) m_anyBinaryChanged = true;
  ++m_installedCount;
  static constexpr qsizetype kMaxInstallerLogChars = 256 * 1024;
  static constexpr qsizetype kMaxInstallerWarnings = 256;
  auto appendBoundedLog = [this](const QString& chunk) {
    m_fullLog.append(chunk);
    if (m_fullLog.size() > kMaxInstallerLogChars) {
      m_fullLog.remove(0, m_fullLog.size() - kMaxInstallerLogChars);
    }
  };
  const QString infoMsg = QStringLiteral("==> Installed Lua plugin %1 (no C/C++ compilation required)\n")
                              .arg(installedInitPath);
  appendBoundedLog(infoMsg);
  emit logOutputReceived(infoMsg);

  if (!isLuaHostAvailable(destDir)) {
    const QString warnMsg = QStringLiteral(
        "warning: [PluginInstaller] Lua host (libgridlock_lua) not found in plugin directory; "
        "build with -Dlua=enabled and install libgridlock_lua%1 into plugins/ to execute Lua plugins.")
                                .arg(hostSharedLibSuffix());
    if (!m_warnings.contains(warnMsg) && m_warnings.size() < kMaxInstallerWarnings) {
      m_warnings.append(warnMsg);
    }
    appendBoundedLog(warnMsg + QLatin1Char('\n'));
    emit logOutputReceived(warnMsg + QLatin1Char('\n'));
  }

  if (!m_currentTask.normalizedUrl.isEmpty() && !installedInitPath.isEmpty() && !newSha.isEmpty()) {
    QString lockErr;
    (void)PluginManifest::upsertLockEntry(
        PluginManifest::userLockFilePath(),
        PluginLockEntry{m_currentTask.normalizedUrl, PluginManifest::scopeToString(m_scope), m_currentTask.gitRef,
                        commitSha, sanitizePluginSlug(slug) + QStringLiteral("/init.lua"), newSha},
        &lockErr);
    if (!m_currentTask.manifestPathToRecord.isEmpty()) {
      QString manErr;
      (void)PluginManifest::upsertManifestEntry(
          m_currentTask.manifestPathToRecord,
          PluginManifestEntry{m_currentTask.rawRepo, m_currentTask.normalizedUrl, m_currentTask.repoSlug,
                              m_currentTask.gitRef, m_currentTask.buildMode, true},
          &manErr);
    }
  }

  m_lastInstalledPath = installedInitPath;
  if (!commitSha.isEmpty()) m_lastCommitSha = commitSha;
  m_clonedRepoDir.clear();
  m_stagedRawLuaFile.clear();
  m_awaitingClone = false;
  m_awaitingRawLuaDownload = false;
  cleanupStaging();

  if (!m_syncQueue.isEmpty()) {
    launchNextSyncTask();
    return;
  }
  m_running = false;
  emit installFinished(PluginBuildResult{!m_anySyncError, m_lastInstalledPath, m_warnings, m_errors,
                                         m_fullLog, m_lastCommitSha, m_installedCount, m_anyBinaryChanged});
}

bool PluginInstaller::normalizeAndValidateUrl(const QString& input, GitForgeHost defaultForge,
                                              QString* normalizedOut, QString* repoSlugOut, QString* errorOut) {
  return PluginManifest::normalizeGitUrl(input, defaultForge, normalizedOut, repoSlugOut, errorOut);
}

bool PluginInstaller::normalizeAndValidateUrl(const QString& input, QString* normalizedOut,
                                              QString* repoSlugOut, QString* errorOut) {
  return PluginManifest::normalizeGitUrl(input, GitForgeHost::GitHub, normalizedOut, repoSlugOut, errorOut);
}

bool PluginInstaller::validateGitHubUrl(const QString& rawUrl, QString* normalizedOut,
                                        QString* repoSlugOut, QString* errorOut) {
  return PluginManifest::normalizeGitUrl(rawUrl, GitForgeHost::GitHub, normalizedOut, repoSlugOut, errorOut);
}

bool PluginInstaller::validateGitRef(const QString& rawRef, QString* errorOut) {
  if (rawRef.isEmpty()) return true;
  if (rawRef.size() > 128) {
    if (errorOut) *errorOut = QStringLiteral("Branch, tag, or commit SHA exceeds 128 characters.");
    return false;
  }
  auto hasBadChar = [](const QString& s) {
    for (qsizetype i = 0; i < s.size(); ++i) {
      const char16_t c = s.at(i).unicode();
      if (QChar::isSpace(c) || c == u'\0' || QChar::category(c) == QChar::Other_Control ||
          QChar::category(c) == QChar::Other_Format) {
        return true;
      }
    }
    return false;
  };
  if (rawRef.startsWith(QLatin1Char('-')) || rawRef.startsWith(QLatin1Char('/')) ||
      rawRef.endsWith(QLatin1Char('/')) || rawRef.endsWith(QStringLiteral(".lock")) ||
      rawRef.contains(QStringLiteral("..")) || rawRef.contains(QStringLiteral("@{")) ||
      hasBadChar(rawRef)) {
    if (errorOut) *errorOut = QStringLiteral("Invalid or unsafe git branch, tag, or commit reference.");
    return false;
  }
  static const QRegularExpression kSafeRefRe(QStringLiteral("^[A-Za-z0-9._/-]+$"));
  if (!kSafeRefRe.match(rawRef).hasMatch()) {
    if (errorOut) *errorOut = QStringLiteral("Git reference may only contain [A-Za-z0-9._/-].");
    return false;
  }
  return true;
}

QString PluginInstaller::resolveGridLockIncludeDir() {
  QStringList candidates;
  if (qEnvironmentVariableIsSet("GRIDLOCK_INCLUDE_DIR")) {
    candidates.append(qEnvironmentVariable("GRIDLOCK_INCLUDE_DIR").trimmed());
  }
  const QString appDir = QCoreApplication::applicationDirPath();
  if (!appDir.isEmpty()) {
    candidates.append(QDir(appDir).filePath(QStringLiteral("../include")));
    candidates.append(QDir(appDir).filePath(QStringLiteral("include")));
  }
  if (const QString envApp = qEnvironmentVariable("APPDIR"); !envApp.isEmpty()) {
    candidates.append(QDir(envApp).filePath(QStringLiteral("usr/include")));
  }
  candidates.append(QDir::current().filePath(QStringLiteral("include")));
  candidates.append(QDir::current().filePath(QStringLiteral("../include")));
  candidates.append(QStringLiteral("/usr/local/include"));
  candidates.append(QStringLiteral("/usr/include"));

  for (const QString& raw : candidates) {
    if (raw.isEmpty()) continue;
    const QFileInfo hdr(QDir(raw).filePath(QStringLiteral("gridlock/plugin_api.h")));
    if (hdr.exists() && hdr.isFile()) {
      const QFileInfo dirInfo(raw);
      return !dirInfo.canonicalFilePath().isEmpty() ? dirInfo.canonicalFilePath() : dirInfo.absoluteFilePath();
    }
  }
  return QDir::current().filePath(QStringLiteral("include"));
}

QString PluginInstaller::resolveScopeInstallDir(PluginScope scope, const QString& manifestPathHint) {
  if (scope == PluginScope::Workspace) {
    const QString ws = ConfigManager::instance().workspacePath().trimmed();
    if (!ws.isEmpty()) return QDir(ws).filePath(QStringLiteral(".gridlock/plugins"));
    if (!manifestPathHint.trimmed().isEmpty()) {
      return QDir(QFileInfo(manifestPathHint).absolutePath()).filePath(QStringLiteral("plugins"));
    }
  }
  return QDir(ConfigManager::configDirectory()).filePath(QStringLiteral("plugins"));
}

}  // namespace gridlock::core::plugins
