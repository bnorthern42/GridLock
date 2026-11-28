/**
 * @file ProcSmapsCollector.cpp
 * @brief Implementation of `/proc/<pid>/smaps`, `/tmp/gridlock_mem_<pid>.tsv`, `addr2line`, and `LD_PRELOAD` tracker compilation.
 */

#include "ProcSmapsCollector.hpp"
#include "GridlockMemtrackSource.hpp"

#include <cxxabi.h>
#include <unistd.h>
#include <algorithm>
#include <cstdlib>

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace gridlock::core {

QString ProcSmapsCollector::syncPreloadTrackerEnvironment(bool enabled) {
  if (!enabled) {
    qunsetenv("GRIDLOCK_MEMTRACK_SO");
    return QString();
  }
  const uint uid = static_cast<uint>(::getuid());
  const QString cPath = QStringLiteral("/tmp/gridlock_memtrack_v2_%1.c").arg(uid);
  const QString soPath = QStringLiteral("/tmp/gridlock_memtrack_v2_%1.so").arg(uid);

  if (!QFileInfo::exists(soPath)) {
    QFile cf(cPath);
    if (cf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      cf.write(preloadTrackerCSource());
      cf.close();
      QString cc = QStandardPaths::findExecutable(QStringLiteral("gcc"));
      if (cc.isEmpty()) cc = QStandardPaths::findExecutable(QStringLiteral("cc"));
      if (!cc.isEmpty()) {
        QProcess proc;
        proc.start(cc, {QStringLiteral("-shared"), QStringLiteral("-fPIC"), QStringLiteral("-O2"),
                        cPath, QStringLiteral("-o"), soPath, QStringLiteral("-ldl"), QStringLiteral("-lpthread")});
        proc.waitForFinished(5000);
      }
    }
  }
  if (QFileInfo::exists(soPath)) {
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

QVector<MemoryProfileEntry> ProcSmapsCollector::collectEntriesForPid(qint64 pid) {
  QVector<MemoryProfileEntry> result;
  if (pid <= 0) return result;

  struct VmaAgg {
    QString name, fullPath, category;
    uint64_t rssBytes = 0, dirtyBytes = 0, vmaBytes = 0, startAddr = 0, endAddr = 0;
  };
  QMap<QString, VmaAgg> groups;
  uint64_t rawHeapRss = 0, rawHeapDirty = 0, heapStart = 0, heapEnd = 0;
  uint64_t anonRss = 0, anonDirty = 0, anonLargestSpan = 0, anonStart = 0, anonEnd = 0;

  QFile smaps(QStringLiteral("/proc/%1/smaps").arg(pid));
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
    QFile maps(QStringLiteral("/proc/%1/maps").arg(pid));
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

  static QHash<QString, QString> s_offsetSymCache;
  uint64_t trackedHeapTotal = 0;
  QFile tsv(QStringLiteral("/tmp/gridlock_mem_%1.tsv").arg(pid));
  if (tsv.open(QIODevice::ReadOnly | QIODevice::Text)) {
    for (const QByteArray& rawRow : tsv.readAll().split('\n')) {
      const QStringList cols = QString::fromUtf8(rawRow).trimmed().split(QLatin1Char('\t'));
      if (cols.size() < 5) continue;
      const uint64_t liveB = cols[2].toULongLong();
      const uint64_t peakB = cols[3].toULongLong();
      const uint64_t count = cols[4].toULongLong();
      if (liveB == 0) continue;
      const QString modBase = cols[0].startsWith(QLatin1Char('/')) ? QFileInfo(cols[0]).fileName() : cols[0];
      QString symLabel = demangleSymbol(cols[1]);
      if (symLabel.startsWith(QLatin1String("+0x")) && QFileInfo::exists(cols[0])) {
        const QString cacheKey = cols[0] + QLatin1Char('@') + symLabel;
        if (!s_offsetSymCache.contains(cacheKey)) {
          QProcess a2l;
          a2l.start(QStringLiteral("addr2line"),
                    {QStringLiteral("-f"), QStringLiteral("-C"), QStringLiteral("-e"), cols[0], symLabel.mid(1)});
          const QString fn = (a2l.waitForFinished(800) && a2l.exitCode() == 0)
                                 ? QString::fromUtf8(a2l.readAllStandardOutput()).section(QLatin1Char('\n'), 0, 0).trimmed()
                                 : QString();
          s_offsetSymCache.insert(cacheKey, (!fn.isEmpty() && !fn.startsWith(QLatin1Char('?'))) ? fn : symLabel);
        }
        symLabel = s_offsetSymCache.value(cacheKey, symLabel);
      }
      result.push_back({QStringLiteral("%1 :: %2").arg(modBase, symLabel), cols[0], QStringLiteral("Heap / Call Site"),
                        QStringLiteral("%1 [%2 allocs, peak %3]").arg(symLabel).arg(count).arg(formatMegabytes(peakB)),
                        liveB, liveB, peakB, anonStart != 0 ? anonStart : heapStart,
                        anonEnd != 0 ? anonEnd : heapEnd, count, QColor()});
      trackedHeapTotal += liveB;
    }
  }

  uint64_t deduct = trackedHeapTotal;
  const uint64_t takeAnon = std::min(anonRss, deduct);
  anonRss -= takeAnon;
  anonDirty = (anonDirty > takeAnon) ? (anonDirty - takeAnon) : 0;
  deduct -= takeAnon;
  const uint64_t takeHeap = std::min(rawHeapRss, deduct);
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
                      g.rssBytes, g.dirtyBytes, std::max(g.rssBytes, g.vmaBytes), g.startAddr, g.endAddr, 0, QColor()});
  }
  return result;
}

}  // namespace gridlock::core
