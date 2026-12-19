/**
 * @file ProcSmapsCollector.cpp
 * @brief Implementation of `/proc/<pid>/smaps`, `/tmp/gridlock_mem_<pid>.tsv`, `addr2line`, and `LD_PRELOAD` tracker compilation.
 */

#include "ProcSmapsCollector.hpp"
#include "GridlockMemtrackSource.hpp"

#include <cxxabi.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdlib>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace gridlock::core {

namespace {

QString resolvePrivateMemtrackDir(bool createIfMissing) {
  QString baseDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (baseDir.isEmpty()) baseDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  if (baseDir.isEmpty()) return {};
  const QString privDir = QDir(baseDir).filePath(QStringLiteral("gridlock_memtrack"));
  if (createIfMissing) {
    if (!QDir().mkpath(privDir)) return {};
    QFile::setPermissions(privDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  }
  const QFileInfo dirInfo(privDir);
  if (!dirInfo.exists() || !dirInfo.isDir() || dirInfo.isSymLink() ||
      dirInfo.ownerId() != static_cast<uint>(::geteuid())) {
    return {};
  }
  return privDir;
}

}  // namespace

QString ProcSmapsCollector::syncPreloadTrackerEnvironment(bool enabled) {
  if (!enabled) {
    qunsetenv("GRIDLOCK_MEMTRACK_SO");
    qunsetenv("GRIDLOCK_MEMTRACK_DIR");
    return QString();
  }
  const QString privDir = resolvePrivateMemtrackDir(true);
  if (privDir.isEmpty()) {
    qunsetenv("GRIDLOCK_MEMTRACK_SO");
    qunsetenv("GRIDLOCK_MEMTRACK_DIR");
    return QString();
  }
  qputenv("GRIDLOCK_MEMTRACK_DIR", privDir.toUtf8());

  const QString cPath = QDir(privDir).filePath(QStringLiteral("gridlock_memtrack_v2.c"));
  const QString soPath = QDir(privDir).filePath(QStringLiteral("gridlock_memtrack_v2.so"));
  const QFileInfo soInfo(soPath);
  if (!soInfo.exists() || soInfo.isSymLink() ||
      soInfo.ownerId() != static_cast<uint>(::geteuid())) {
    QSaveFile cf(cPath);
    if (cf.open(QIODevice::WriteOnly | QIODevice::Text)) {
      const QByteArray src = preloadTrackerCSource();
      if (cf.write(src) == src.size() && cf.commit()) {
        QFile::setPermissions(cPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        QString cc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
        if (cc.isEmpty()) cc = QStandardPaths::findExecutable(QStringLiteral("cc"));
        if (!cc.isEmpty()) {
          const QString tmpSo =
              QDir(privDir).filePath(QStringLiteral("gridlock_memtrack_v2.so.tmp.%1").arg(::getpid()));
          QFile::remove(tmpSo);
          QProcess proc;
          proc.start(cc, {QStringLiteral("-shared"), QStringLiteral("-fPIC"), QStringLiteral("-O2"),
                          cPath, QStringLiteral("-o"), tmpSo, QStringLiteral("-ldl"), QStringLiteral("-lpthread")});
          if (proc.waitForFinished(5000) &&
              proc.exitStatus() == QProcess::NormalExit &&
              proc.exitCode() == 0 &&
              QFileInfo::exists(tmpSo)) {
            QFile::setPermissions(tmpSo,
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            QFile::remove(soPath);
            if (!QFile::rename(tmpSo, soPath)) {
              QFile::remove(tmpSo);
            }
          } else {
            if (proc.state() != QProcess::NotRunning) {
              proc.kill();
              proc.waitForFinished(500);
            }
            QFile::remove(tmpSo);
          }
        }
      }
    }
  }
  const QFileInfo verifiedSo(soPath);
  if (verifiedSo.exists() && verifiedSo.isFile() && !verifiedSo.isSymLink() &&
      verifiedSo.ownerId() == static_cast<uint>(::geteuid())) {
    qputenv("GRIDLOCK_MEMTRACK_SO", soPath.toUtf8());
    return soPath;
  }
  qunsetenv("GRIDLOCK_MEMTRACK_SO");
  return QString();
}

QString ProcSmapsCollector::demangleSymbol(const QString& rawSym) {
  const QByteArray utf8 = rawSym.trimmed().toUtf8();
  if (!utf8.startsWith("_Z")) return rawSym.trimmed();
  int status = -1;
  char* dem = abi::__cxa_demangle(utf8.constData(), nullptr, nullptr, &status);
  const QString out = (status == 0 && dem) ? QString::fromUtf8(dem) : rawSym.trimmed();
  std::free(dem);
  return out;
}

QString ProcSmapsCollector::formatMegabytes(uint64_t bytes) {
  return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 2);
}

QVector<MemoryProfileEntry> ProcSmapsCollector::collectEntriesForPid(qint64 pid, const QString& procRoot) {
  QVector<MemoryProfileEntry> result;
  if (pid <= 0) return result;

  const QString baseProc = procRoot.isEmpty() ? QStringLiteral("/proc") : procRoot;

  struct VmaAgg {
    QString name, fullPath, category;
    uint64_t rssBytes = 0, dirtyBytes = 0, vmaBytes = 0, startAddr = 0, endAddr = 0;
  };
  QHash<QString, VmaAgg> groups;
  uint64_t rawHeapRss = 0, rawHeapDirty = 0, heapStart = 0, heapEnd = 0;
  uint64_t anonRss = 0, anonDirty = 0, anonLargestSpan = 0, anonStart = 0, anonEnd = 0;

  QFile smaps(QStringLiteral("%1/%2/smaps").arg(baseProc).arg(pid));
  const QByteArray smapsRaw = smaps.open(QIODevice::ReadOnly | QIODevice::Text) ? smaps.readAll() : QByteArray();
  if (!smapsRaw.isEmpty()) {
    QString curKey;
    bool curIsHeap = false;
    bool curIsAnonRw = false;
    static const QRegularExpression hdrRe(
        QStringLiteral("^([0-9a-fA-F]+)-([0-9a-fA-F]+)\\s+(\\S+)\\s+\\S+\\s+\\S+\\s+\\d+\\s*(.*)$"));

    for (const QByteArray& rawLine : smapsRaw.split('\n')) {
      const QString line = QString::fromUtf8(rawLine).trimmed();
      if (line.isEmpty()) continue;
      if (const QRegularExpressionMatch hm = hdrRe.match(line); hm.hasMatch()) {
        const uint64_t curStart = hm.captured(1).toULongLong(nullptr, 16);
        const uint64_t curEnd = hm.captured(2).toULongLong(nullptr, 16);
        const QString perms = hm.captured(3);
        const QString path = hm.captured(4).trimmed();
        curIsHeap = (path == QLatin1String("[heap]"));
        curIsAnonRw = path.isEmpty() && perms.startsWith(QLatin1String("rw"));
        curKey.clear();

        if (curIsHeap) {
          if (heapStart == 0 || curStart < heapStart) heapStart = curStart;
          if (curEnd > heapEnd) heapEnd = curEnd;
        } else if (curIsAnonRw) {
          if (curEnd > curStart && (curEnd - curStart) > anonLargestSpan) {
            anonLargestSpan = curEnd - curStart;
            anonStart = curStart;
            anonEnd = curEnd;
          }
        } else if (!path.isEmpty() && !path.startsWith(QLatin1String("[v"))) {
          QString cat = QStringLiteral("Shared Lib");
          QString disp = path;
          if (path.startsWith(QLatin1String("/dev/shm")) || path.contains(QLatin1String("SYSV")) ||
              path.startsWith(QLatin1String("/dev/"))) {
            cat = QStringLiteral("MPI /dev/shm");
            disp = QFileInfo(path).fileName().isEmpty() ? path : QFileInfo(path).fileName();
          } else if (path.startsWith(QLatin1String("[stack"))) {
            cat = QStringLiteral("Stack");
            disp = QStringLiteral("Thread Stacks ([stack])");
          } else if (path.startsWith(QLatin1Char('/'))) {
            disp = QFileInfo(path).fileName();
          }
          curKey = cat + QLatin1Char('|') + disp;
          auto& g = groups[curKey];
          if (g.name.isEmpty()) {
            g.name = disp;
            g.fullPath = path;
            g.category = cat;
          }
          if (g.startAddr == 0 || curStart < g.startAddr) g.startAddr = curStart;
          if (curEnd > g.endAddr) g.endAddr = curEnd;
        }
        continue;
      }

      auto parseKb = [&](const QLatin1String pfx, uint64_t& dst) {
        if (line.startsWith(pfx)) {
          dst += line.mid(pfx.size()).trimmed().section(QLatin1Char(' '), 0, 0).toULongLong() * 1024ULL;
        }
      };
      if (curIsHeap) {
        parseKb(QLatin1String("Rss:"), rawHeapRss);
        parseKb(QLatin1String("Private_Dirty:"), rawHeapDirty);
      } else if (curIsAnonRw) {
        parseKb(QLatin1String("Rss:"), anonRss);
        parseKb(QLatin1String("Private_Dirty:"), anonDirty);
      } else if (!curKey.isEmpty()) {
        auto& g = groups[curKey];
        parseKb(QLatin1String("Rss:"), g.rssBytes);
        parseKb(QLatin1String("Private_Dirty:"), g.dirtyBytes);
        parseKb(QLatin1String("Size:"), g.vmaBytes);
      }
    }
  } else {
    QFile maps(QStringLiteral("%1/%2/maps").arg(baseProc).arg(pid));
    if (maps.open(QIODevice::ReadOnly | QIODevice::Text)) {
      for (const QByteArray& rawLine : maps.readAll().split('\n')) {
        const QString line = QString::fromUtf8(rawLine).trimmed();
        const QString range = line.section(QLatin1Char(' '), 0, 0);
        const QString path = line.section(QLatin1Char(' '), 5).trimmed();
        const uint64_t s = range.section(QLatin1Char('-'), 0, 0).toULongLong(nullptr, 16);
        const uint64_t e = range.section(QLatin1Char('-'), 1, 1).toULongLong(nullptr, 16);
        if (e <= s || path.isEmpty()) continue;
        const QString disp = path.startsWith(QLatin1Char('/')) ? QFileInfo(path).fileName() : path;
        auto& g = groups[disp];
        g.name = disp;
        g.fullPath = path;
        g.category = QStringLiteral("Shared Lib");
        g.rssBytes += (e - s);
        if (g.startAddr == 0 || s < g.startAddr) g.startAddr = s;
        if (e > g.endAddr) g.endAddr = e;
      }
    }
  }

  static QMutex s_offsetSymCacheMutex;
  static QHash<QString, QString> s_offsetSymCache;
  uint64_t trackedHeapTotal = 0;
  const QString memtrackDir = resolvePrivateMemtrackDir(false);
  const QString tsvPath = memtrackDir.isEmpty()
                              ? QString()
                              : QDir(memtrackDir).filePath(QStringLiteral("gridlock_mem_%1.tsv").arg(pid));
  QByteArray tsvBytes;
  if (!tsvPath.isEmpty()) {
    const QByteArray pathUtf8 = tsvPath.toUtf8();
    const int fd = ::open(pathUtf8.constData(), O_RDONLY | O_NOFOLLOW);
    if (fd >= 0) {
      struct stat st {};
      if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == ::geteuid()) {
        QFile tsv;
        if (tsv.open(fd, QIODevice::ReadOnly | QIODevice::Text, QFileDevice::AutoCloseHandle)) {
          tsvBytes = tsv.readAll();
        } else {
          ::close(fd);
        }
      } else {
        ::close(fd);
      }
    }
  }
  if (!tsvBytes.isEmpty()) {
    static const QRegularExpression hexOffRx(QStringLiteral("^\\+0x[0-9a-fA-F]{1,16}$"));
    struct TsvRow { QString modPath, modBase, symLabel; uint64_t liveB, peakB, count; };
    QVector<TsvRow> parsedRows;
    QHash<QString, QStringList> pendingByModule;
    for (const QByteArray& rawRow : tsvBytes.split('\n')) {
      const QStringList cols = QString::fromUtf8(rawRow).trimmed().split(QLatin1Char('\t'));
      if (cols.size() < 5) continue;
      const uint64_t liveB = cols[2].toULongLong(), peakB = cols[3].toULongLong(), count = cols[4].toULongLong();
      if (liveB == 0) continue;
      const QString modBase = cols[0].startsWith(QLatin1Char('/')) ? QFileInfo(cols[0]).fileName() : cols[0];
      const QString symLabel = demangleSymbol(cols[1]);
      parsedRows.push_back({cols[0], modBase, symLabel, liveB, peakB, count});
      if (hexOffRx.match(symLabel).hasMatch() && QFileInfo::exists(cols[0]) && !cols[0].startsWith(QLatin1Char('-'))) {
        const QString cacheKey = cols[0] + QLatin1Char('@') + symLabel;
        QMutexLocker lock(&s_offsetSymCacheMutex);
        if (!s_offsetSymCache.contains(cacheKey) && !pendingByModule[cols[0]].contains(symLabel)) {
          pendingByModule[cols[0]].append(symLabel);
        }
      }
    }
    // Batch addr2line resolution once per module instead of spawning a process per row.
    for (auto it = pendingByModule.cbegin(); it != pendingByModule.cend(); ++it) {
      QStringList args = {QStringLiteral("-f"), QStringLiteral("-C"), QStringLiteral("-e"), it.key(), QStringLiteral("--")};
      for (const QString& offSym : it.value()) args.append(offSym.mid(1));
      QProcess a2l;
      a2l.start(QStringLiteral("addr2line"), args);
      QStringList lines;
      if (!a2l.waitForFinished(1200)) {
        a2l.kill();
        a2l.waitForFinished(200);
      } else if (a2l.exitStatus() == QProcess::NormalExit && a2l.exitCode() == 0) {
        lines = QString::fromUtf8(a2l.readAllStandardOutput()).split(QLatin1Char('\n'));
      }
      QMutexLocker lock(&s_offsetSymCacheMutex);
      for (int i = 0; i < it.value().size(); ++i) {
        const QString fn = (i * 2 < lines.size()) ? lines.at(i * 2).trimmed() : QString();
        const QString resolved = (!fn.isEmpty() && !fn.startsWith(QLatin1Char('?'))) ? fn : it.value().at(i);
        s_offsetSymCache.insert(it.key() + QLatin1Char('@') + it.value().at(i), resolved);
      }
    }
    for (const TsvRow& row : parsedRows) {
      QString symLabel = row.symLabel;
      if (symLabel.startsWith(QLatin1String("+0x"))) {
        QMutexLocker lock(&s_offsetSymCacheMutex);
        symLabel = s_offsetSymCache.value(row.modPath + QLatin1Char('@') + symLabel, symLabel);
      }
      result.push_back({QStringLiteral("%1 :: %2").arg(row.modBase, symLabel), row.modPath,
                        QStringLiteral("Heap / Call Site"),
                        QStringLiteral("%1 [%2 allocs, peak %3]")
                            .arg(symLabel, QString::number(row.count), formatMegabytes(row.peakB)),
                        row.liveB, row.liveB, row.peakB, anonStart != 0 ? anonStart : heapStart,
                        anonEnd != 0 ? anonEnd : heapEnd, row.count, QColor()});
      trackedHeapTotal += row.liveB;
    }
  }

  uint64_t deduct = trackedHeapTotal;
  const uint64_t takeAnon = (std::min)(anonRss, deduct);
  anonRss -= takeAnon;
  anonDirty = (anonDirty > takeAnon) ? (anonDirty - takeAnon) : 0;
  deduct -= takeAnon;
  const uint64_t takeHeap = (std::min)(rawHeapRss, deduct);
  rawHeapRss -= takeHeap;
  rawHeapDirty = (rawHeapDirty > takeHeap) ? (rawHeapDirty - takeHeap) : 0;

  if (rawHeapRss > 0) {
    result.push_back({QStringLiteral("Process Heap ([heap])"), QStringLiteral("[heap]"),
                      QStringLiteral("Heap / Call Site"),
                      QStringLiteral("0x%1 - 0x%2").arg(heapStart, 0, 16).arg(heapEnd, 0, 16),
                      rawHeapRss, rawHeapDirty, rawHeapRss, heapStart, heapEnd, 0, QColor()});
  }
  if (anonRss > 0) {
    result.push_back({QStringLiteral("Anonymous mmap Arenas"), QStringLiteral("[anon:rw-p]"),
                      QStringLiteral("Anon mmap"),
                      QStringLiteral("0x%1 - 0x%2").arg(anonStart, 0, 16).arg(anonEnd, 0, 16),
                      anonRss, anonDirty, anonRss, anonStart, anonEnd, 0, QColor()});
  }
  for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
    const auto& g = it.value();
    if (g.rssBytes == 0) continue;
    result.push_back({g.name, g.fullPath, g.category,
                      QStringLiteral("0x%1 - 0x%2 (%3)").arg(g.startAddr, 0, 16).arg(g.endAddr, 0, 16).arg(g.fullPath),
                      g.rssBytes, g.dirtyBytes, (std::max)(g.rssBytes, g.vmaBytes), g.startAddr, g.endAddr, 0, QColor()});
  }
  return result;
}

QVector<MemoryProfileEntry> ProcSmapsCollector::collectMergedEntriesForPids(const QVector<qint64>& pids,
                                                                            int* outSampledRanks,
                                                                            const QString& procRoot) {
  QHash<QString, MemoryProfileEntry> merged;
  int sampledRanks = 0;
  for (qint64 pid : pids) {
    if (pid <= 0) continue;
    ++sampledRanks;
    for (const auto& e : collectEntriesForPid(pid, procRoot)) {
      auto& dst = merged[e.category + QLatin1Char('|') + e.name];
      if (dst.name.isEmpty()) {
        dst = e;
      } else {
        dst.liveBytes += e.liveBytes;
        dst.dirtyBytes += e.dirtyBytes;
        dst.peakBytes += e.peakBytes;
        dst.allocCount += e.allocCount;
      }
    }
  }
  if (outSampledRanks) *outSampledRanks = sampledRanks;
  QVector<MemoryProfileEntry> combined;
  combined.reserve(merged.size());
  for (auto it = merged.constBegin(); it != merged.constEnd(); ++it) combined.push_back(it.value());
  return combined;
}

}  // namespace gridlock::core
