/**
 * @file test_lsp.hpp
 * @brief Unit tests for Language Server Protocol (LSP) coordinator and JSON-RPC framing.
 *
 * Verifies message header formatting, server initialization responses,
 * fragmented packet assembly, and varied LSP hover tooltip payloads.
 */

#pragma once

#include <QObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

/**
 * @class TestLspCoordinator
 * @brief Test suite validating LSP message parsing and hover documentation extraction.
 */
class TestLspCoordinator : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    /**
     * @brief Verifies Content-Length header generation and JSON payload serialization.
     */
    void testMessageFraming();

    /**
     * @brief Data-driven test table for LSP initialize and hover messages.
     */
    void testLspParser_data();

    /**
     * @brief Executes LSP message extraction against parameterized test data.
     */
    void testLspParser();

    /**
     * @brief Verifies stream buffering when LSP packets are split across chunks.
     */
    void testFragmentedStream();

    /**
     * @brief Verifies hover contents parsing and closed-pipe warning guards.
     */
    void testLspHoverParsing();

    /**
     * @brief Verifies clangd diagnostics, hover info, async workspace completion, and non-blocking latency.
     */
    void testClangdDiagnosticsAndCompletion();

    /**
     * @brief Verifies single-file and cross-file clangd definition, references, and WorkspaceEdit rename.
     */
    void testClangdNavigationAndWorkspaceRename();

    /**
     * @brief Verifies bounded JSON-RPC framing (Content-Length: 0, split/back-to-back, oversized caps) and compile_commands.json discovery.
     */
    void testBoundedJsonRpcFramerAndCompileCommands();

    /**
     * @brief Verifies unified single-process didOpen/didChange/didClose lifecycle, missing binary degradation, and crash recovery.
     */
    void testUnifiedLifecycleAndCrashRecovery();

    /**
     * @brief Verifies exponential crash-restart backoff, circuit-open halt after repeated crashes, healthy uptime reset, and manual restart().
     */
    void testCrashRestartBackoffAndCircuitBreaker();

    /**
     * @brief Verifies workspace clangd retention for external headers/symlinks, backoff guard, private temp dir, path validation, and single-line struct scope analysis.
     */
    void testWorkspaceRetentionPrivateTempAndScopeAnalyzer();

    /**
     * @brief Verifies WorkspaceEdit prefers `documentChanges` over `changes` when both keys are present.
     */
    void testRenamePrefersDocumentChangesOverChanges();

private:
    QTemporaryDir m_testConfigDir;
};
