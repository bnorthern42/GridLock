/**
 * @file CommandPaletteMatcher.hpp
 * @brief Unified query matcher for Search Everywhere supporting Case Sensitive, Whole Word, and Regex modes.
 */

#pragma once

#include <QRegularExpression>
#include <QString>
#include <QVector>

#include "../../../core/utils/SearchEverywhereEngine.hpp"

namespace gridlock::ui {

/**
 * @struct SearchQueryMatcher
 * @brief Compiled query matcher applied consistently across all Search Everywhere scopes.
 */
struct SearchQueryMatcher {
    QString pattern;
    gridlock::core::utils::SearchMatchOptions options = {};
    QRegularExpression regex;
    bool usesRegexEngine = false;
    bool valid = true;
    QString errorString;

    /**
     * @brief Evaluates @p candidate against the compiled matcher.
     * @param candidate Candidate text (file path, symbol, line preview, action title, or rank).
     * @param matchedIndices Optional output list of highlighted character indices in @p candidate.
     * @return Positive relevance score when matched, 0 for empty pattern, or -1 when unmatched/invalid.
     */
    int match(const QString& candidate, QVector<int>* matchedIndices = nullptr) const;
};

/**
 * @brief Compiles a unified query matcher for @p pattern using @p options.
 * @param pattern Stripped query pattern (after scope prefix extraction).
 * @param options Active Case Sensitive, Whole Word, and Regex filter flags.
 * @return Compiled SearchQueryMatcher with `valid == false` and populated `errorString` on malformed regex.
 */
SearchQueryMatcher buildSearchQueryMatcher(const QString& pattern,
                                           const gridlock::core::utils::SearchMatchOptions& options);

}  // namespace gridlock::ui
