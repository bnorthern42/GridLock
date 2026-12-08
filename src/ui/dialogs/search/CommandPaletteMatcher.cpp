/**
 * @file CommandPaletteMatcher.cpp
 * @brief Implementation of unified Case Sensitive, Whole Word, and Regex matching for Search Everywhere.
 */

#include "CommandPaletteMatcher.hpp"

#include <algorithm>

namespace gridlock::ui {
namespace {

int scoreRegexMatch(const QString& candidate, int startPos, int matchLen,
                    const QString& rawPattern, Qt::CaseSensitivity cs) {
    int basenameStart = 0;
    for (int j = candidate.size() - 1; j >= 0; --j) {
        if (candidate.at(j) == QLatin1Char('/') || candidate.at(j) == QLatin1Char('\\')) {
            basenameStart = j + 1;
            break;
        }
    }
    const QString basename = candidate.mid(basenameStart);
    int score = 140 + (std::min)(matchLen * 12, 120);
    if (startPos == 0 && matchLen == candidate.size()) {
        score += 360;
    } else if (startPos == basenameStart && matchLen == basename.size()) {
        score += 300;
    } else if (startPos == 0) {
        score += 210;
    } else if (startPos == basenameStart) {
        score += 180;
    } else if (startPos >= basenameStart) {
        score += 90 - (std::min)(startPos - basenameStart, 40);
    } else {
        score += 40 - (std::min)(startPos, 30);
    }
    if (!rawPattern.isEmpty() && candidate.compare(rawPattern, cs) == 0) {
        score += 100;
    }
    score += (std::max)(0, 40 - static_cast<int>(basename.size()) / 2);
    if (gridlock::core::utils::SearchEverywhereEngine::isBuildArtifactPath(candidate)) {
        score -= 260;
    }
    return (std::max)(1, score);
}

}  // namespace

SearchQueryMatcher buildSearchQueryMatcher(const QString& pattern,
                                           const gridlock::core::utils::SearchMatchOptions& options) {
    SearchQueryMatcher matcher;
    matcher.pattern = pattern;
    matcher.options = options;
    if (pattern.isEmpty()) {
        return matcher;
    }

    const QRegularExpression::PatternOptions rxOpts =
        options.caseSensitive ? QRegularExpression::NoPatternOption
                              : QRegularExpression::CaseInsensitiveOption;

    if (options.useRegex) {
        matcher.usesRegexEngine = true;
        const QRegularExpression rawRx(pattern, rxOpts);
        if (!rawRx.isValid()) {
            matcher.valid = false;
            matcher.errorString = rawRx.errorString();
            return matcher;
        }
        if (options.wholeWord) {
            const QRegularExpression wrappedRx(QStringLiteral("\\b(?:%1)\\b").arg(pattern), rxOpts);
            if (!wrappedRx.isValid()) {
                matcher.valid = false;
                matcher.errorString = wrappedRx.errorString();
                return matcher;
            }
            matcher.regex = wrappedRx;
        } else {
            matcher.regex = rawRx;
        }
        return matcher;
    }

    if (options.wholeWord) {
        matcher.usesRegexEngine = true;
        const QString escaped = QRegularExpression::escape(pattern);
        const QRegularExpression wordRx(QStringLiteral("\\b%1\\b").arg(escaped), rxOpts);
        if (!wordRx.isValid()) {
            matcher.valid = false;
            matcher.errorString = wordRx.errorString();
            return matcher;
        }
        matcher.regex = wordRx;
    }

    return matcher;
}

int SearchQueryMatcher::match(const QString& candidate, QVector<int>* matchedIndices) const {
    if (matchedIndices) matchedIndices->clear();
    if (pattern.isEmpty()) return 0;
    if (!valid || candidate.isEmpty()) return -1;

    if (usesRegexEngine) {
        const QRegularExpressionMatch m = regex.match(candidate);
        if (!m.hasMatch()) return -1;
        const int start = static_cast<int>(m.capturedStart(0));
        const int len = static_cast<int>(m.capturedLength(0));
        if (matchedIndices && start >= 0 && len > 0) {
            const int cappedLen = (std::min)(len, static_cast<int>(candidate.size()) - start);
            matchedIndices->reserve(cappedLen);
            for (int i = 0; i < cappedLen; ++i) {
                matchedIndices->append(start + i);
            }
        }
        const Qt::CaseSensitivity cs = options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        return scoreRegexMatch(candidate, (std::max)(0, start), (std::max)(0, len), pattern, cs);
    }

    return gridlock::core::utils::SearchEverywhereEngine::scoreMatch(
        pattern, candidate, matchedIndices, options.caseSensitive);
}

}  // namespace gridlock::ui
