/**
 * @file SearchEverywhereEngine.cpp
 * @brief Implementation of JetBrains-style CamelCase fuzzy scoring, symbol extraction, and workspace text grep.
 */

#include "SearchEverywhereEngine.hpp"
#include "SourceFileDialogFilters.hpp"
#include "../plugins/PluginLanguagePackStores.hpp"
#include "../project/providers/BuildSystemRegistry.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>
#include <algorithm>
#include <limits>

namespace gridlock::core::utils {

namespace {

bool isIdentDelimiter(char16_t c) {
    return c == u'/' || c == u'\\' || c == u'_' || c == u'-' || c == u' ' || c == u':';
}

bool isWordBoundaryAt(const QString& text, int j) {
    if (j <= 0) return true;
    const char16_t prev = text.at(j - 1).unicode();
    const char16_t curr = text.at(j).unicode();
    if (isIdentDelimiter(prev) || prev == u'.') return true;
    if (QChar::isLower(prev) && QChar::isUpper(curr)) return true;
    if (QChar::isLetter(prev) && QChar::isDigit(curr)) return true;
    return !QChar::isLetterOrNumber(prev) && QChar::isLetterOrNumber(curr);
}

bool isIdentHumpAt(const QString& text, int j) {
    if (j <= 0) return true;
    const char16_t prev = text.at(j - 1).unicode();
    const char16_t curr = text.at(j).unicode();
    if (!QChar::isLetterOrNumber(curr)) return false;
    if (isIdentDelimiter(prev)) return true;
    return QChar::isLower(prev) && QChar::isUpper(curr);
}

}  // namespace

bool SearchEverywhereEngine::isBuildArtifactPath(const QString& path) {
    const QString lower = path.toLower();
    if (lower.contains(QStringLiteral(".cache/")) || lower.contains(QStringLiteral(".git/"))) {
        return true;
    }
    const auto& reg = BuildSystemRegistry::instance();
    const QStringList segs = lower.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (int i = 0; i + 1 < segs.size(); ++i) {
        if (reg.isIgnoredBuildDirName(segs.at(i))) return true;
    }
    return lower.endsWith(QStringLiteral(".o")) || lower.endsWith(QStringLiteral(".d")) ||
           lower.endsWith(QStringLiteral(".a")) || lower.endsWith(QStringLiteral(".so")) ||
           lower.endsWith(QStringLiteral(".pyc"));
}

int SearchEverywhereEngine::scoreMatch(const QString& query, const QString& candidate,
                                       QVector<int>* matchedIndices,
                                       bool caseSensitive) {
    if (matchedIndices) matchedIndices->clear();
    if (query.isEmpty()) return 0;
    const int m = query.size();
    const int n = candidate.size();
    if (n == 0 || m > n) return -1;

    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    auto charsMatch = [caseSensitive](char16_t q, char16_t c) -> bool {
        return caseSensitive ? (q == c) : (QChar::toLower(q) == QChar::toLower(c));
    };

    // Fast linear subsequence pre-check.
    int checkIdx = 0;
    for (int j = 0; j < n && checkIdx < m; ++j) {
        if (charsMatch(query.at(checkIdx).unicode(), candidate.at(j).unicode())) ++checkIdx;
    }
    if (checkIdx < m) return -1;

    int basenameStart = 0;
    for (int j = n - 1; j >= 0; --j) {
        if (candidate.at(j) == QLatin1Char('/') || candidate.at(j) == QLatin1Char('\\')) {
            basenameStart = j + 1;
            break;
        }
    }

    // Precompute word boundaries and previous identifier hump index for CamelCase/snake_case acronym chaining.
    QVector<bool> wordBoundary(n, false);
    QVector<bool> identHump(n, false);
    QVector<int> prevIdentHump(n, -1);
    int lastHump = -1;
    for (int j = 0; j < n; ++j) {
        wordBoundary[j] = isWordBoundaryAt(candidate, j);
        identHump[j] = isIdentHumpAt(candidate, j);
        prevIdentHump[j] = lastHump;
        if (identHump[j]) lastHump = j;
    }

    auto charBonus = [&](int i, int j) -> int {
        const char16_t qc = query.at(i).unicode();
        const char16_t cc = candidate.at(j).unicode();
        int bonus = 16 + (qc == cc ? 6 : 0);
        if (QChar::isUpper(qc) && QChar::isUpper(cc)) bonus += 18;
        if (j >= basenameStart) bonus += 14;
        if (j == basenameStart) return bonus + 85;
        if (j == 0) return bonus + 75;
        if (identHump[j]) return bonus + 52;
        if (wordBoundary[j]) return bonus + 36;
        return bonus;
    };

    constexpr int kNegInf = (std::numeric_limits<int>::min)() / 4;
    QVector<QVector<int>> dp(m, QVector<int>(n, kNegInf));
    QVector<QVector<int>> parent(m, QVector<int>(n, -1));

    const char16_t firstChar = query.at(0).unicode();
    for (int j = 0; j < n; ++j) {
        if (charsMatch(firstChar, candidate.at(j).unicode())) {
            const int distPenalty = (j >= basenameStart) ? (std::min)(j - basenameStart, 12) : (std::min)(j, 20);
            dp[0][j] = charBonus(0, j) - distPenalty;
        }
    }

    for (int i = 1; i < m; ++i) {
        const char16_t patChar = query.at(i).unicode();
        for (int j = i; j < n; ++j) {
            if (!charsMatch(patChar, candidate.at(j).unicode())) continue;
            const int cBonus = charBonus(i, j);
            int bestPrevScore = kNegInf;
            int bestPrevIdx = -1;
            for (int prevJ = i - 1; prevJ < j; ++prevJ) {
                if (dp[i - 1][prevJ] <= kNegInf) continue;
                int transition = cBonus;
                if (j == prevJ + 1) {
                    transition += 44;
                } else if (identHump[j] && prevIdentHump[j] == prevJ) {
                    // Consecutive CamelCase / snake_case acronym hump (e.g. MWC -> MainWindowCohesion).
                    transition += 82;
                } else if (identHump[j] && identHump[prevJ]) {
                    transition += 34 - (std::min)(j - prevJ - 1, 14);
                } else {
                    transition -= (std::min)(j - prevJ - 1, 18);
                }
                const int total = dp[i - 1][prevJ] + transition;
                if (total > bestPrevScore) {
                    bestPrevScore = total;
                    bestPrevIdx = prevJ;
                }
            }
            dp[i][j] = bestPrevScore;
            parent[i][j] = bestPrevIdx;
        }
    }

    int bestEndJ = -1;
    int bestTotal = kNegInf;
    for (int j = m - 1; j < n; ++j) {
        if (dp[m - 1][j] > bestTotal) {
            bestTotal = dp[m - 1][j];
            bestEndJ = j;
        }
    }
    if (bestEndJ < 0 || bestTotal <= kNegInf) return -1;

    if (matchedIndices) {
        matchedIndices->resize(m);
        int currJ = bestEndJ;
        for (int i = m - 1; i >= 0; --i) {
            (*matchedIndices)[i] = currJ;
            currJ = (i > 0) ? parent[i][currJ] : -1;
        }
    }

    const QString basename = candidate.mid(basenameStart);
    int finalScore = bestTotal + (std::max)(0, 40 - static_cast<int>(basename.size()) / 2);
    if (query.compare(candidate, cs) == 0) finalScore += 350;
    else if (query.compare(basename, cs) == 0) finalScore += 300;
    else if (candidate.startsWith(query, cs)) finalScore += 220;
    else if (basename.startsWith(query, cs)) finalScore += 190;
    else if (basename.contains(query, cs)) finalScore += 95;
    else if (candidate.contains(query, cs)) finalScore += 60;

    if (isBuildArtifactPath(candidate)) finalScore -= 260;
    return (std::max)(1, finalScore);
}

QStringList SearchEverywhereEngine::scanWorkspaceFiles(const QString& workspaceRoot,
                                                       const std::atomic<uint64_t>* generation,
                                                       uint64_t expectedGeneration) {
    QStringList files;
    const QString canon = QFileInfo(workspaceRoot).canonicalFilePath().isEmpty()
                              ? QFileInfo(workspaceRoot).absoluteFilePath()
                              : QFileInfo(workspaceRoot).canonicalFilePath();
    if (canon.isEmpty() || !QFileInfo::exists(canon)) return files;

    const QSet<QString> allowedExts = SourceFileDialogFilters::supportedExtensions();
    const auto& langStore = plugins::PluginLanguageMetadataStore::instance();
    const auto& reg = BuildSystemRegistry::instance();
    QSet<QString> allowedNames = SourceFileDialogFilters::supportedExactFileNames();
    for (const QString& marker : reg.allManifestMarkers()) {
        allowedNames.insert(marker);
    }

    QDir rootDir(canon);
    QDirIterator it(canon, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext() && files.size() < 2000) {
        if (isCancelled(generation, expectedGeneration)) return {};
        const QString filePath = it.next();
        const QString relPath = rootDir.relativeFilePath(filePath);
        const QString topSegment = relPath.section(QLatin1Char('/'), 0, 0);
        if (relPath.startsWith(QStringLiteral(".git/")) || relPath.startsWith(QStringLiteral(".gridlock/")) ||
            relPath.startsWith(QStringLiteral("external/")) || relPath.startsWith(QStringLiteral(".cache/")) ||
            relPath.contains(QStringLiteral("/.")) ||
            (relPath.contains(QLatin1Char('/')) && reg.isIgnoredBuildDirName(topSegment))) {
            continue;
        }
        const QFileInfo fi(filePath);
        if (allowedExts.contains(fi.suffix().toLower()) || allowedNames.contains(fi.fileName()) ||
            langStore.findForFile(fi.fileName()).has_value()) {
            files.append(relPath);
        }
    }
    if (isCancelled(generation, expectedGeneration)) return {};
    files.sort(Qt::CaseInsensitive);
    return files;
}

const QStringList& SearchEverywhereEngine::indexWorkspaceFiles(const QString& workspaceRoot,
                                                               bool forceRefresh) {
    const QString canon = QFileInfo(workspaceRoot).canonicalFilePath().isEmpty()
                              ? QFileInfo(workspaceRoot).absoluteFilePath()
                              : QFileInfo(workspaceRoot).canonicalFilePath();
    if (!forceRefresh && canon == m_cachedRoot && !m_cachedFiles.isEmpty()) {
        return m_cachedFiles;
    }
    m_cachedRoot = canon;
    m_cachedFiles = scanWorkspaceFiles(canon);
    return m_cachedFiles;
}

QString SearchEverywhereEngine::resolveWorkspaceRoot(const QString& activeDir, const QString& explorerDir) {
    QString wsRoot = !activeDir.isEmpty() ? activeDir : explorerDir;
    if (wsRoot.isEmpty() || !QFileInfo::exists(wsRoot)) {
        wsRoot = QFileInfo::exists(QStringLiteral("tutorial")) ? QDir::currentPath()
                                                               : QDir(QDir::currentPath()).filePath(QStringLiteral(".."));
    } else if (activeDir.isEmpty()) {
        QDir d(wsRoot);
        if ((d.dirName().startsWith(QStringLiteral("build"), Qt::CaseInsensitive) || d.exists(QStringLiteral("build.ninja"))) &&
            !d.exists(QStringLiteral("meson.build")) && !d.exists(QStringLiteral("CMakeLists.txt")) &&
            (d.exists(QStringLiteral("../meson.build")) || d.exists(QStringLiteral("../CMakeLists.txt")) || d.exists(QStringLiteral("../tutorial")))) {
            wsRoot = d.filePath(QStringLiteral(".."));
        }
    }
    const QString canon = QFileInfo(wsRoot).canonicalFilePath();
    return canon.isEmpty() ? QFileInfo(wsRoot).absoluteFilePath() : canon;
}

QVector<IndexedFile> SearchEverywhereEngine::discoverPrioritizedFilesFromList(const QString& workspaceRoot,
                                                                              const QStringList& relList) {
    const QString canon = QFileInfo(workspaceRoot).canonicalFilePath().isEmpty()
                              ? QFileInfo(workspaceRoot).absoluteFilePath()
                              : QFileInfo(workspaceRoot).canonicalFilePath();
    QDir rootDir(canon);
    QVector<IndexedFile> result;
    result.reserve(relList.size() + 8);
    QSet<QString> seen;
    auto pushFile = [&](const QString& rel, const QString& abs) {
        if (rel.isEmpty() || seen.contains(rel)) return;
        seen.insert(rel);
        const QFileInfo fi(abs);
        const QString ext = fi.suffix().toLower();
        QString badge = QStringLiteral("File");
        if (ext == QStringLiteral("cpp") || ext == QStringLiteral("cc") || ext == QStringLiteral("cxx") ||
            ext == QStringLiteral("c") || ext == QStringLiteral("cu") || ext == QStringLiteral("hip") ||
            ext == QStringLiteral("cl")) badge = QStringLiteral("C/C++");
        else if (ext == QStringLiteral("f90") || ext == QStringLiteral("f95") || ext == QStringLiteral("f03") ||
                 ext == QStringLiteral("f08") || ext == QStringLiteral("f") || ext == QStringLiteral("f77") ||
                 ext == QStringLiteral("for")) badge = QStringLiteral("Fortran");
        else if (ext == QStringLiteral("s") || ext == QStringLiteral("asm") ||
                 ext == QStringLiteral("nasm") || ext == QStringLiteral("inc")) badge = QStringLiteral("Assembly");
        else if (ext == QStringLiteral("rs")) badge = QStringLiteral("Rust");
        else if (ext == QStringLiteral("zig") || ext == QStringLiteral("zon")) badge = QStringLiteral("Zig");
        else if (ext == QStringLiteral("odin")) badge = QStringLiteral("Odin");
        else if (ext == QStringLiteral("lua")) badge = QStringLiteral("Lua");
        else if (ext == QStringLiteral("py")) badge = QStringLiteral("Python");
        else if (ext == QStringLiteral("hpp") || ext == QStringLiteral("h") || ext == QStringLiteral("hh") ||
                 ext == QStringLiteral("hxx") || ext == QStringLiteral("ipp") || ext == QStringLiteral("tpp") ||
                 ext == QStringLiteral("inl") || ext == QStringLiteral("cuh")) badge = QStringLiteral("Header");
        else if (BuildSystemRegistry::instance().allManifestMarkers().contains(fi.fileName())) badge = QStringLiteral("Build");
        else if (const auto meta = plugins::PluginLanguageMetadataStore::instance().findForFile(fi.fileName());
                 meta.has_value()) {
            badge = meta->displayName;
        }
        result.append(IndexedFile{rel, abs, badge});
    };
    for (const QString& tutRel : {QStringLiteral("tutorial/inspection_demo.cpp"), QStringLiteral("tutorial/deadlock_ring.cpp"),
                                  QStringLiteral("tutorial/collective_mismatch.cpp"), QStringLiteral("tutorial/ghost_cell_drift.cpp"),
                                  QStringLiteral("tutorial/heap_imbalance.cpp"), QStringLiteral("tutorial/tag_mismatch_stall.cpp"),
                                  QStringLiteral("tutorial/simd_struct_watch.cpp"), QStringLiteral("tutorial/stencil_omp.f90"),
                                  QStringLiteral("tutorial/x86_64_asm_demo.s"),
                                  QStringLiteral("tutorial/armv8_asm_demo.s")}) {
        QString abs = rootDir.filePath(tutRel);
        if (!QFileInfo::exists(abs) && QFileInfo::exists(tutRel)) abs = QFileInfo(tutRel).absoluteFilePath();
        pushFile(tutRel, abs);
    }
    for (const QString& rel : relList) pushFile(rel, rootDir.filePath(rel));
    return result;
}

QVector<IndexedFile> SearchEverywhereEngine::discoverPrioritizedFilesCancellable(const QString& workspaceRoot,
                                                                                 const std::atomic<uint64_t>* generation,
                                                                                 uint64_t expectedGeneration) {
    const QStringList relList = scanWorkspaceFiles(workspaceRoot, generation, expectedGeneration);
    if (isCancelled(generation, expectedGeneration)) return {};
    return discoverPrioritizedFilesFromList(workspaceRoot, relList);
}

QVector<IndexedFile> SearchEverywhereEngine::discoverPrioritizedFiles(const QString& workspaceRoot) {
    const QStringList& relList = indexWorkspaceFiles(workspaceRoot);
    return discoverPrioritizedFilesFromList(m_cachedRoot, relList);
}

void SearchEverywhereEngine::extractSymbolsFromText(const QString& text,
                                                    const QString& relPath,
                                                    const QString& absPath,
                                                    QVector<IndexedSymbol>& out) {
    static const QRegularExpression cppTypeRx(
        QStringLiteral("^\\s*(struct|class|enum\\s+class|enum)\\s+([A-Za-z_][A-Za-z0-9_]*)"));
    static const QRegularExpression cppMacroRx(
        QStringLiteral("^\\s*#\\s*define\\s+([A-Za-z_][A-Za-z0-9_]{2,})\\b"));
    static const QRegularExpression cppFuncRx(
        QStringLiteral("^\\s*(?:[A-Za-z_][A-Za-z0-9_:<>,\\s\\*&~]*\\s+)?([A-Za-z_~][A-Za-z0-9_:]*)\\s*\\([^;]*\\)\\s*(?:const\\s*)?(?:noexcept\\s*)?(?:override\\s*)?\\{?\\s*$"));
    static const QRegularExpression pySymRx(
        QStringLiteral("^\\s*(def|class)\\s+([A-Za-z_][A-Za-z0-9_]*)"));
    static const QRegularExpression fortranSymRx(
        QStringLiteral("^\\s*(subroutine|function|module|program)\\s+([A-Za-z_][A-Za-z0-9_]*)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> controlKeywords = {
        QStringLiteral("if"), QStringLiteral("for"), QStringLiteral("while"),
        QStringLiteral("switch"), QStringLiteral("catch"), QStringLiteral("return"),
        QStringLiteral("sizeof"), QStringLiteral("alignof")};

    const QString ext = QFileInfo(relPath).suffix().toLower();
    const bool isPy = (ext == QStringLiteral("py"));
    const bool isFortran = (ext == QStringLiteral("f90") || ext == QStringLiteral("f95") || ext == QStringLiteral("f"));

    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        const int ln = i + 1;
        const QString& line = lines.at(i);
        if (line.trimmed().isEmpty()) continue;

        if (isPy) {
            if (const auto m = pySymRx.match(line); m.hasMatch()) {
                const bool isCls = (m.captured(1) == QStringLiteral("class"));
                out.append(IndexedSymbol{isCls ? m.captured(2) : (m.captured(2) + QStringLiteral("()")),
                                         isCls ? QStringLiteral("Class") : QStringLiteral("Function"),
                                         relPath, absPath, ln});
            }
            continue;
        }
        if (isFortran) {
            if (const auto m = fortranSymRx.match(line); m.hasMatch()) {
                out.append(IndexedSymbol{m.captured(2), m.captured(1).toUpper(), relPath, absPath, ln});
            }
            continue;
        }
        if (const auto m = cppTypeRx.match(line); m.hasMatch()) {
            const QString kind = m.captured(1).startsWith(QStringLiteral("class"))
                                     ? QStringLiteral("Class")
                                     : (m.captured(1).startsWith(QStringLiteral("enum")) ? QStringLiteral("Enum") : QStringLiteral("Struct"));
            out.append(IndexedSymbol{m.captured(2), kind, relPath, absPath, ln});
            continue;
        }
        if (const auto m = cppMacroRx.match(line); m.hasMatch()) {
            out.append(IndexedSymbol{m.captured(1), QStringLiteral("Macro"), relPath, absPath, ln});
            continue;
        }
        if (const auto m = cppFuncRx.match(line); m.hasMatch()) {
            const QString fn = m.captured(1);
            const QString bare = fn.section(QStringLiteral("::"), -1);
            if (!controlKeywords.contains(bare)) {
                out.append(IndexedSymbol{fn + QStringLiteral("()"), QStringLiteral("Function"), relPath, absPath, ln});
            }
        }
    }
}

QVector<IndexedSymbol> SearchEverywhereEngine::collectSymbols(const QString& workspaceRoot,
                                                              const QString& activeFilePath,
                                                              const QString& activeBufferText) {
    const QStringList& files = indexWorkspaceFiles(workspaceRoot);
    if (m_cachedSymbolsRoot != m_cachedRoot) {
        m_cachedSymbolsRoot = m_cachedRoot;
        m_cachedDiskSymbols.clear();
        QDir rootDir(m_cachedRoot);
        int scannedFiles = 0;
        for (const QString& rel : files) {
            if (scannedFiles >= 140 || m_cachedDiskSymbols.size() >= 1200) break;
            const QString ext = QFileInfo(rel).suffix().toLower();
            if (ext != QStringLiteral("hpp") && ext != QStringLiteral("h") &&
                ext != QStringLiteral("cpp") && ext != QStringLiteral("c") &&
                ext != QStringLiteral("cc") && ext != QStringLiteral("cu") &&
                ext != QStringLiteral("py") && ext != QStringLiteral("f90")) {
                continue;
            }
            const QString abs = rootDir.filePath(rel);
            QFile f(abs);
            if (f.size() > 256 * 1024 || !f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            extractSymbolsFromText(QString::fromUtf8(f.readAll()), rel, abs, m_cachedDiskSymbols);
            ++scannedFiles;
        }
    }

    QVector<IndexedSymbol> combined;
    QSet<QString> seen;
    auto pushUnique = [&](const IndexedSymbol& s) {
        const QString key = QStringLiteral("%1|%2|%3").arg(s.name, s.absPath, QString::number(s.lineNumber));
        if (!seen.contains(key)) {
            seen.insert(key);
            combined.append(s);
        }
    };

    QString canonActive;
    if (!activeFilePath.trimmed().isEmpty()) {
        const QFileInfo afi(activeFilePath);
        canonActive = !afi.canonicalFilePath().isEmpty() ? afi.canonicalFilePath() : QDir::cleanPath(afi.absoluteFilePath());
    }
    if (!activeBufferText.isEmpty()) {
        const QString rel = !activeFilePath.isEmpty() && !m_cachedRoot.isEmpty()
                                ? QDir(m_cachedRoot).relativeFilePath(activeFilePath)
                                : QFileInfo(activeFilePath).fileName();
        QVector<IndexedSymbol> liveSyms;
        extractSymbolsFromText(activeBufferText, rel.isEmpty() ? QStringLiteral("active_buffer.cpp") : rel,
                               activeFilePath, liveSyms);
        for (const auto& s : liveSyms) pushUnique(s);
    }
    for (const auto& s : m_cachedDiskSymbols) {
        if (!canonActive.isEmpty() && !activeBufferText.isEmpty()) {
            const QFileInfo sfi(s.absPath);
            const QString sCanon = !sfi.canonicalFilePath().isEmpty() ? sfi.canonicalFilePath() : QDir::cleanPath(sfi.absoluteFilePath());
            if (sCanon == canonActive) continue;
        }
        pushUnique(s);
    }
    return combined;
}

QVector<TextSearchHit> SearchEverywhereEngine::searchWorkspaceTextStateless(
    const QString& workspaceRoot,
    const QStringList& cachedFiles,
    const QString& query,
    int maxResults,
    const std::atomic<uint64_t>* generation,
    uint64_t expectedGeneration,
    const SearchMatchOptions& options) {
    QVector<TextSearchHit> hits;
    const QString needle = query.trimmed();
    if (needle.isEmpty() || maxResults <= 0 || isCancelled(generation, expectedGeneration)) return hits;

    const bool useRx = options.useRegex || options.wholeWord;
    QRegularExpression rx;
    if (useRx) {
        const auto rxOpts = options.caseSensitive ? QRegularExpression::NoPatternOption
                                                  : QRegularExpression::CaseInsensitiveOption;
        if (options.useRegex) {
            const QRegularExpression rawRx(needle, rxOpts);
            if (!rawRx.isValid()) return hits;
            rx = options.wholeWord
                     ? QRegularExpression(QStringLiteral("\\b(?:%1)\\b").arg(needle), rxOpts)
                     : rawRx;
        } else {
            rx = QRegularExpression(
                QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(needle)), rxOpts);
        }
        if (!rx.isValid()) return hits;
    }
    const Qt::CaseSensitivity cs = options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;

    const QString canon = QFileInfo(workspaceRoot).canonicalFilePath().isEmpty()
                              ? QFileInfo(workspaceRoot).absoluteFilePath()
                              : QFileInfo(workspaceRoot).canonicalFilePath();
    const QStringList files = cachedFiles.isEmpty() ? scanWorkspaceFiles(canon, generation, expectedGeneration) : cachedFiles;
    if (isCancelled(generation, expectedGeneration)) return {};

    QDir rootDir(canon);
    for (const QString& rel : files) {
        if (hits.size() >= maxResults || isCancelled(generation, expectedGeneration)) {
            if (isCancelled(generation, expectedGeneration)) return {};
            break;
        }
        const QString abs = rootDir.filePath(rel);
        QFile file(abs);
        if (file.size() <= 0 || file.size() > 1024 * 1024 || !file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        QTextStream in(&file);
        int lineNum = 0;
        while (!in.atEnd() && hits.size() < maxResults) {
            if ((lineNum & 63) == 0 && isCancelled(generation, expectedGeneration)) return {};
            const QString line = in.readLine();
            ++lineNum;
            int col = -1;
            if (useRx) {
                const QRegularExpressionMatch m = rx.match(line);
                if (m.hasMatch()) col = static_cast<int>(m.capturedStart(0));
            } else {
                col = static_cast<int>(line.indexOf(needle, 0, cs));
            }
            if (col >= 0) {
                QString preview = line.trimmed();
                if (preview.size() > 120) preview = preview.left(117) + QStringLiteral("...");
                hits.append(TextSearchHit{rel, abs, lineNum, col, preview});
            }
        }
    }
    return hits;
}

QVector<TextSearchHit> SearchEverywhereEngine::searchWorkspaceText(const QString& workspaceRoot,
                                                                   const QString& query,
                                                                   int maxResults,
                                                                   const std::atomic<uint64_t>* generation,
                                                                   uint64_t expectedGeneration,
                                                                   const SearchMatchOptions& options) {
    if (isCancelled(generation, expectedGeneration)) return {};
    const QStringList& files = indexWorkspaceFiles(workspaceRoot);
    return searchWorkspaceTextStateless(m_cachedRoot, files, query, maxResults, generation, expectedGeneration, options);
}

QString SearchEverywhereEngine::loadFilePreviewSnippet(const QString& filePath,
                                                       int targetOneBasedLine,
                                                       int contextLines,
                                                       int* outStartLine,
                                                       int* outHighlightedBlock) {
    if (outStartLine) *outStartLine = 1;
    if (outHighlightedBlock) *outHighlightedBlock = -1;
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) return QString();

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();

    const int target = (std::max)(1, targetOneBasedLine);
    const int before = (std::max)(1, contextLines);
    const int windowSize = before * 2 + 5;  // 15 before + target + 19 after = 35 lines
    const int startLine = (std::max)(1, target - before);
    const int endLine = startLine + windowSize - 1;

    constexpr int kMaxLinesRead = 250;
    constexpr qint64 kMaxBytesRead = 32 * 1024;
    constexpr qint64 kMaxScanBytes = 16LL * 1024 * 1024;

    QStringList rawLines;
    QTextStream in(&file);
    int cur = 0;
    qint64 scannedBytes = 0;
    qint64 snippetBytes = 0;
    while (!in.atEnd() && cur < endLine) {
        const QString line = in.readLine();
        ++cur;
        const qint64 lineBytes = static_cast<qint64>(line.size()) + 1;
        scannedBytes += lineBytes;
        if (cur < startLine) {
            if (scannedBytes >= kMaxScanBytes) break;
            continue;
        }
        if (rawLines.size() >= kMaxLinesRead || snippetBytes >= kMaxBytesRead) break;
        rawLines.append(line);
        snippetBytes += lineBytes;
    }
    if (rawLines.isEmpty()) return QString();

    const int lastLine = startLine + static_cast<int>(rawLines.size()) - 1;
    const int numWidth = (std::max)(2, static_cast<int>(QString::number(lastLine).size()));
    QStringList formattedLines;
    formattedLines.reserve(rawLines.size());
    for (int i = 0; i < rawLines.size(); ++i) {
        const int lineNum = startLine + i;
        const QString marker = (lineNum == target) ? QStringLiteral("> ") : QStringLiteral("  ");
        const QString numStr = QString::number(lineNum).rightJustified(numWidth, QLatin1Char(' '));
        formattedLines.append(QStringLiteral("%1%2 | %3").arg(marker, numStr, rawLines.at(i)));
    }

    if (outStartLine) *outStartLine = startLine;
    if (outHighlightedBlock) {
        *outHighlightedBlock = std::clamp(target - startLine, 0, static_cast<int>(formattedLines.size()) - 1);
    }
    return formattedLines.join(QLatin1Char('\n'));
}

}  // namespace gridlock::core::utils
