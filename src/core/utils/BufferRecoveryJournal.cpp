/**
 * @file BufferRecoveryJournal.cpp
 * @brief Implementation of atomic 0600 buffer recovery journals and defensive state/JSON parsers.
 */

#include "BufferRecoveryJournal.hpp"

#include <sys/stat.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtGlobal>

#include "SafeFileLoader.hpp"
#include <algorithm>

namespace gridlock::core::utils {
namespace {

constexpr int kJournalFormatVersion = 1;
constexpr qint64 kMaxCompileCommandsBytes = 32LL * 1024 * 1024;
constexpr qint64 kMaxJournalFileBytes = 32LL * 1024 * 1024;

bool isVirtualUriString(const QString& raw) {
  const QString trimmed = raw.trimmed();
  return trimmed.contains(QStringLiteral("://"));
}

QString canonicalizeKeyPath(const QString& raw) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty()) return {};
  if (isVirtualUriString(trimmed)) return trimmed;
  const QFileInfo fi(trimmed);
  const QString canon = fi.canonicalFilePath();
  return !canon.isEmpty() ? canon : QDir::cleanPath(fi.absoluteFilePath());
}

QString canonicalTargetKey(const QString& workspaceRoot,
                           const QString& originalPath,
                           const QString& tempUntitledId) {
  if (!originalPath.trimmed().isEmpty()) {
    return canonicalizeKeyPath(originalPath);
  }
  if (!tempUntitledId.trimmed().isEmpty()) {
    return canonicalizeKeyPath(workspaceRoot) + QStringLiteral("|untitled:") + tempUntitledId.trimmed();
  }
  return {};
}

struct ParsedJournalFile {
  QString filePath;
  qint64 mtimeMs = 0;
  BufferRecoveryEntry entry;
};

bool parseJournalFile(const QFileInfo& fi, ParsedJournalFile* out) {
  SafeFileLoadOptions opts;
  opts.maxBytes = kMaxJournalFileBytes;
  opts.allowBinary = false;
  opts.allowInvalidUtf8 = false;
  const auto loaded = SafeFileLoader::inspectAndRead(fi.absoluteFilePath(), opts);
  if (!loaded.isOk()) return false;

  QJsonParseError parseErr = {};
  const QJsonDocument doc = QJsonDocument::fromJson(loaded.rawBytes, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) return false;

  const QJsonObject obj = doc.object();
  if (obj.value(QStringLiteral("version")).toInt(-1) != kJournalFormatVersion) return false;
  BufferRecoveryEntry entry;
  entry.journalId = obj.value(QStringLiteral("journalId")).toString().trimmed();
  if (entry.journalId.isEmpty() || entry.journalId.size() > 128) return false;
  for (qsizetype i = 0; i < entry.journalId.size(); ++i) {
    const char16_t u = entry.journalId.at(i).unicode();
    const bool ok = (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z');
    if (!ok) return false;
  }
  entry.workspaceRoot = obj.value(QStringLiteral("workspaceRoot")).toString();
  entry.originalPath = obj.value(QStringLiteral("originalPath")).toString();
  entry.tempUntitledId = obj.value(QStringLiteral("tempUntitledId")).toString();
  entry.utf8Content = obj.value(QStringLiteral("utf8Content")).toString();
  entry.cursorLine = (std::max)(1, obj.value(QStringLiteral("cursorLine")).toInt(1));
  entry.cursorColumn = (std::max)(0, obj.value(QStringLiteral("cursorColumn")).toInt(0));
  entry.utcTimestamp = obj.value(QStringLiteral("utcTimestamp")).toString();
  if (entry.originalPath.isEmpty() && entry.tempUntitledId.isEmpty()) return false;

  if (out) {
    out->filePath = fi.absoluteFilePath();
    out->mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    out->entry = std::move(entry);
  }
  return true;
}

bool isNewerParsed(const ParsedJournalFile& candidate, const ParsedJournalFile& current) {
  if (!candidate.entry.utcTimestamp.isEmpty() && !current.entry.utcTimestamp.isEmpty() &&
      candidate.entry.utcTimestamp != current.entry.utcTimestamp) {
    return candidate.entry.utcTimestamp > current.entry.utcTimestamp;
  }
  if (candidate.mtimeMs != current.mtimeMs) {
    return candidate.mtimeMs > current.mtimeMs;
  }
  return candidate.filePath > current.filePath;
}

void tightenOwnerOnlyPermissions(const QString& path) {
  (void)::chmod(QFile::encodeName(path).constData(), 0600);
}

bool isValidJournalId(const QString& id) {
  if (id.isEmpty() || id.size() > 128) return false;
  for (qsizetype i = 0; i < id.size(); ++i) {
    const char16_t u = id.at(i).unicode();
    const bool ok = (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z');
    if (!ok) return false;
  }
  return true;
}

}  // namespace

BufferRecoveryJournal::BufferRecoveryJournal(const QString& overrideDir) {
  if (!overrideDir.trimmed().isEmpty()) {
    m_journalDir = QDir::cleanPath(overrideDir.trimmed());
  } else {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    m_journalDir = QDir(base).filePath(QStringLiteral("recovery"));
  }
}

QString BufferRecoveryJournal::computeJournalId(const QString& workspaceRoot,
                                                const QString& originalPath,
                                                const QString& tempUntitledId) {
  const QString normWs = canonicalizeKeyPath(workspaceRoot);
  const QString target = !originalPath.trimmed().isEmpty()
                             ? canonicalizeKeyPath(originalPath)
                             : (QStringLiteral("untitled:") + tempUntitledId.trimmed());
  const QByteArray material = (normWs + QLatin1Char('|') + target).toUtf8();
  return QString::fromLatin1(QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex());
}

QString BufferRecoveryJournal::snapshotFilePath(const QString& journalId) const {
  if (!isValidJournalId(journalId)) return QString();
  return QDir(m_journalDir).filePath(journalId + QStringLiteral(".journal.json"));
}

QString BufferRecoveryJournal::markerFilePath() const {
  return QDir(m_journalDir).filePath(QStringLiteral("session.active"));
}

bool BufferRecoveryJournal::markSessionActive() {
  QDir dir(m_journalDir);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) return false;
  (void)::chmod(QFile::encodeName(m_journalDir).constData(), 0700);
  const QString marker = markerFilePath();
  const QByteArray payload = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8() + '\n';
  const auto res = SafeFileLoader::writeAtomicChecked(marker, payload);
  if (!res.isOk()) return false;
  tightenOwnerOnlyPermissions(marker);
  return true;
}

bool BufferRecoveryJournal::isVirtualOrNonFileUri(const QString& path) {
  return isVirtualUriString(path);
}

void BufferRecoveryJournal::markCleanShutdown() {
  const QString marker = markerFilePath();
  if (QFileInfo::exists(marker) && !QFile::remove(marker)) {
    qWarning().noquote() << QStringLiteral("[gridlock][recovery] Failed to remove session marker: %1").arg(marker);
  }
  (void)pruneVirtualAndDuplicateSnapshots();
}

bool BufferRecoveryJournal::hasUncleanShutdownMarker() const {
  if (QFileInfo::exists(markerFilePath())) return true;
  return !pendingSnapshots().isEmpty();
}

bool BufferRecoveryJournal::recordSnapshot(const BufferRecoveryEntry& entry, QString* errorOut) {
  if (entry.originalPath.trimmed().isEmpty() && entry.tempUntitledId.trimmed().isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Recovery entry requires originalPath or tempUntitledId.");
    return false;
  }
  if (isVirtualOrNonFileUri(entry.originalPath)) {
    if (errorOut) *errorOut = QStringLiteral("Virtual/URI buffers are not eligible for crash recovery.");
    return false;
  }
  QDir dir(m_journalDir);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
    if (errorOut) *errorOut = QStringLiteral("Failed to create recovery directory.");
    return false;
  }
  (void)::chmod(QFile::encodeName(m_journalDir).constData(), 0700);

  const QString id = entry.journalId.trimmed().isEmpty()
                         ? computeJournalId(entry.workspaceRoot, entry.originalPath, entry.tempUntitledId)
                         : entry.journalId.trimmed();
  if (!isValidJournalId(id)) {
    if (errorOut) *errorOut = QStringLiteral("Invalid journalId (only alphanumeric characters are allowed).");
    return false;
  }
  const QString timestamp = entry.utcTimestamp.trimmed().isEmpty()
                                ? QDateTime::currentDateTimeUtc().toString(Qt::ISODate)
                                : entry.utcTimestamp.trimmed();

  QJsonObject obj;
  obj.insert(QStringLiteral("version"), kJournalFormatVersion);
  obj.insert(QStringLiteral("journalId"), id);
  obj.insert(QStringLiteral("workspaceRoot"), canonicalizeKeyPath(entry.workspaceRoot));
  obj.insert(QStringLiteral("originalPath"), entry.originalPath);
  obj.insert(QStringLiteral("tempUntitledId"), entry.tempUntitledId);
  obj.insert(QStringLiteral("utf8Content"), entry.utf8Content);
  obj.insert(QStringLiteral("cursorLine"), (std::max)(1, entry.cursorLine));
  obj.insert(QStringLiteral("cursorColumn"), (std::max)(0, entry.cursorColumn));
  obj.insert(QStringLiteral("utcTimestamp"), timestamp);

  const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  const QString targetPath = snapshotFilePath(id);
  const auto writeRes = SafeFileLoader::writeAtomicChecked(targetPath, payload);
  if (!writeRes.isOk()) {
    if (errorOut) *errorOut = writeRes.errorMessage;
    return false;
  }
  tightenOwnerOnlyPermissions(targetPath);
  return true;
}

bool BufferRecoveryJournal::clearSnapshotById(const QString& journalId) {
  const QString trimmed = journalId.trimmed();
  if (!isValidJournalId(trimmed)) return false;
  const QString targetPath = snapshotFilePath(trimmed);
  if (targetPath.isEmpty() || !QFileInfo::exists(targetPath)) return true;
  if (!QFile::remove(targetPath)) {
    qWarning().noquote() << QStringLiteral("[gridlock][recovery] Failed to remove recovery snapshot: %1").arg(targetPath);
    return false;
  }
  return true;
}

bool BufferRecoveryJournal::clearSnapshot(const QString& workspaceRoot,
                                          const QString& originalPath,
                                          const QString& tempUntitledId) {
  bool allOk = true;
  const QString id = computeJournalId(workspaceRoot, originalPath, tempUntitledId);
  if (!clearSnapshotById(id)) allOk = false;

  const QString targetKey = canonicalTargetKey(workspaceRoot, originalPath, tempUntitledId);
  if (targetKey.isEmpty()) return allOk;

  QDir dir(m_journalDir);
  if (!dir.exists()) return allOk;
  const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.journal.json")}, QDir::Files);
  for (const QFileInfo& fi : files) {
    ParsedJournalFile parsed;
    if (!parseJournalFile(fi, &parsed)) continue;
    if (canonicalTargetKey(parsed.entry.workspaceRoot, parsed.entry.originalPath, parsed.entry.tempUntitledId) ==
        targetKey) {
      if (!QFile::remove(fi.absoluteFilePath())) {
        qWarning().noquote()
            << QStringLiteral("[gridlock][recovery] Failed to remove matching recovery snapshot: %1")
                   .arg(fi.absoluteFilePath());
        allOk = false;
      }
    }
  }
  return allOk;
}

int BufferRecoveryJournal::pruneVirtualAndDuplicateSnapshots() {
  QDir dir(m_journalDir);
  if (!dir.exists()) return 0;

  int removed = 0;
  QHash<QString, ParsedJournalFile> newestByKey;
  const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.journal.json")}, QDir::Files, QDir::Name);
  for (const QFileInfo& fi : files) {
    ParsedJournalFile parsed;
    if (!parseJournalFile(fi, &parsed)) continue;
    if (isVirtualOrNonFileUri(parsed.entry.originalPath)) {
      if (QFile::remove(fi.absoluteFilePath())) {
        ++removed;
      } else {
        qWarning().noquote()
            << QStringLiteral("[gridlock][recovery] Failed to prune virtual recovery snapshot: %1")
                   .arg(fi.absoluteFilePath());
      }
      continue;
    }
    const QString key =
        canonicalTargetKey(parsed.entry.workspaceRoot, parsed.entry.originalPath, parsed.entry.tempUntitledId);
    if (key.isEmpty()) continue;
    auto it = newestByKey.find(key);
    if (it == newestByKey.end()) {
      newestByKey.insert(key, std::move(parsed));
    } else if (isNewerParsed(parsed, it.value())) {
      if (QFile::remove(it.value().filePath)) ++removed;
      it.value() = std::move(parsed);
    } else {
      if (QFile::remove(parsed.filePath)) ++removed;
    }
  }
  return removed;
}

QVector<BufferRecoveryEntry> BufferRecoveryJournal::pendingSnapshots(const QString& workspaceRootFilter) const {
  QVector<BufferRecoveryEntry> out;
  QDir dir(m_journalDir);
  if (!dir.exists()) return out;

  const QString normFilter = canonicalizeKeyPath(workspaceRootFilter);
  const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.journal.json")}, QDir::Files, QDir::Name);
  QHash<QString, ParsedJournalFile> newestByKey;
  QStringList keyOrder;
  for (const QFileInfo& fi : files) {
    ParsedJournalFile parsed;
    if (!parseJournalFile(fi, &parsed)) continue;
    if (isVirtualOrNonFileUri(parsed.entry.originalPath)) continue;
    if (!normFilter.isEmpty() && canonicalizeKeyPath(parsed.entry.workspaceRoot) != normFilter) continue;
    const QString key =
        canonicalTargetKey(parsed.entry.workspaceRoot, parsed.entry.originalPath, parsed.entry.tempUntitledId);
    if (key.isEmpty()) continue;
    auto it = newestByKey.find(key);
    if (it == newestByKey.end()) {
      keyOrder.append(key);
      newestByKey.insert(key, std::move(parsed));
    } else if (isNewerParsed(parsed, it.value())) {
      it.value() = std::move(parsed);
    }
  }
  out.reserve(keyOrder.size());
  for (const QString& key : keyOrder) {
    auto it = newestByKey.find(key);
    if (it != newestByKey.end()) out.append(std::move(it.value().entry));
  }
  return out;
}

int BufferRecoveryJournal::purgeAll() {
  QDir dir(m_journalDir);
  if (!dir.exists()) return 0;
  int removed = 0;
  const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.journal.json")}, QDir::Files);
  for (const QFileInfo& fi : files) {
    if (QFile::remove(fi.absoluteFilePath())) ++removed;
  }
  return removed;
}

bool BufferRecoveryJournal::isPlausibleQtStateBlob(const QByteArray& blob, qint64 maxBytes) {
  if (blob.size() < 12 || (maxBytes > 0 && blob.size() > maxBytes)) return false;
  // Qt QMainWindow::saveState() and QSplitter::saveState() serialize a 32-bit big-endian magic
  // (0x000000ff) followed by a 32-bit version integer.
  const unsigned char b0 = static_cast<unsigned char>(blob[0]);
  const unsigned char b1 = static_cast<unsigned char>(blob[1]);
  const unsigned char b2 = static_cast<unsigned char>(blob[2]);
  const unsigned char b3 = static_cast<unsigned char>(blob[3]);
  return b0 == 0x00u && b1 == 0x00u && b2 == 0x00u && b3 == 0xFFu;
}

QVector<CompileCommandEntry> BufferRecoveryJournal::parseCompileCommandsJson(const QString& filePath,
                                                                             QString* warningOut) {
  QVector<CompileCommandEntry> out;
  SafeFileLoadOptions opts;
  opts.maxBytes = kMaxCompileCommandsBytes;
  opts.allowBinary = false;
  opts.allowInvalidUtf8 = false;
  const auto loaded = SafeFileLoader::inspectAndRead(filePath, opts);
  if (!loaded.isOk()) {
    if (warningOut) *warningOut = loaded.errorMessage;
    return out;
  }

  QJsonParseError parseErr = {};
  const QJsonDocument doc = QJsonDocument::fromJson(loaded.rawBytes, &parseErr);
  if (parseErr.error != QJsonParseError::NoError) {
    if (warningOut) {
      *warningOut = QStringLiteral("Invalid compile_commands.json: %1").arg(parseErr.errorString());
    }
    return out;
  }
  if (!doc.isArray()) {
    if (warningOut) {
      *warningOut = QStringLiteral("Invalid compile_commands.json: top-level JSON value must be an array.");
    }
    return out;
  }

  const QJsonArray arr = doc.array();
  out.reserve(arr.size());
  for (const QJsonValue& val : arr) {
    if (!val.isObject()) continue;
    const QJsonObject obj = val.toObject();
    const QString directory = obj.value(QStringLiteral("directory")).toString().trimmed();
    const QString file = obj.value(QStringLiteral("file")).toString().trimmed();
    if (directory.isEmpty() || file.isEmpty()) continue;

    CompileCommandEntry entry;
    entry.directory = directory;
    entry.file = file;
    entry.command = obj.value(QStringLiteral("command")).toString();
    if (obj.value(QStringLiteral("arguments")).isArray()) {
      for (const QJsonValue& argVal : obj.value(QStringLiteral("arguments")).toArray()) {
        if (argVal.isString()) entry.arguments.append(argVal.toString());
      }
    }
    out.append(std::move(entry));
  }
  return out;
}

}  // namespace gridlock::core::utils
