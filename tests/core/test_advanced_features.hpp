/**
 * @file test_advanced_features.hpp
 * @brief Unit test fixture for advanced debugging features.
 *
 * Verifies deadlock analyzer pattern detection, floating-point exception (SIGFPE)
 * traps, conditional breakpoint syntax emission, and variable value change highlighting.
 */

#pragma once

#include <QObject>

/**
 * @class TestAdvancedFeatures
 * @brief QtTest suite covering deadlock analysis, FPE handling, and variable diffing.
 */
class TestAdvancedFeatures : public QObject {
    Q_OBJECT

private slots:
    /**
     * @brief Verifies that DeadlockAnalyzer detects blocking MPI primitives (Barrier, Wait).
     */
    void testDeadlockAnalyzer();

    /**
     * @brief Verifies that FPE trapping broadcasts SIGFPE signal catches to GDB.
     */
    void testFpeTrapper();

    /**
     * @brief Verifies that conditional breakpoints format `-break-insert -c` commands properly.
     */
    void testConditionalBreakpoints();

    /**
     * @brief Verifies that VariableTreeModel applies color highlights when variable values change.
     */
    void testValueChangeHighlighting();

    /**
     * @brief Verifies tokenized coordinator type query (`requestPluginTypeQuery` / `pluginTypeReady`) and automatic varobj cleanup.
     */
    void testPluginTypeQueryCoordinatorHelper();

    /**
     * @brief Verifies fallback x86_64 decoder handles `endbr64` (F3 0F 1E FA) and `sub rsp, imm8`.
     */
    void testElfEndbr64AndSubRspDecoding();

    /**
     * @brief Verifies DWARF struct layout padding, 64-byte cache-line straddling, greedy packing, GDB ptype /o parsing, and typed cast decoding.
     */
    void testDwarfStructLayoutAndCacheLines();

    /**
     * @brief Verifies STAT-style ParallelStackTrie merging, [M/N] ratio math, mid-session rank exit safety, and RankSubGroupResolver filtering.
     */
    void testParallelStackTrieAndRankSubGroups();

    /**
     * @brief Verifies OmpdInspector libompd fallback, runtime frame collapsing, barrier classification, and OMPD task-backtrace parsing.
     */
    void testOmpdInspectorAndRuntimeCollapsing();
};
