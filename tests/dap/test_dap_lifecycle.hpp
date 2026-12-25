/**
 * @file test_dap_lifecycle.hpp
 * @brief Unit tests for DAP session lifecycle and output stream events.
 *
 * Verifies standard stdout/stderr target output event handling, session termination
 * via disconnect requests, and multi-rank thread stop state broadcasting.
 */

#pragma once

#include <QObject>
#include <QtTest/QtTest>

/**
 * @class TestDapLifecycle
 * @brief Test suite validating DAP lifecycle commands and async rank notifications.
 */
class TestDapLifecycle : public QObject {
    Q_OBJECT

private slots:
    /**
     * @brief Verifies stdout/stderr output event deserialization and signal dispatch.
     */
    void testOutputEvent();

    /**
     * @brief Verifies disconnect request construction with terminateDebuggee flag.
     */
    void testDisconnectRequest();

    /**
     * @brief Verifies thread-to-rank index mapping when broadcasting stop events.
     */
    void testRankStateBroadcasting();

    /**
     * @brief Verifies non-blocking detached scancel guards invalid job IDs and dispatches asynchronously.
     */
    void testDetachedSlurmCancel();

    /**
     * @brief Verifies pre-launch lldb-dap executable checks reject missing and non-executable binaries immediately.
     */
    void testPreLaunchBinaryVerification();

    /**
     * @brief Verifies pending outbound DAP requests expire cleanly on timeout and notify callers.
     */
    void testRequestTimeoutExpiration();

    /**
     * @brief Verifies destroying DapCoordinator mid-QtConcurrent::run heatmap read causes zero UAF or crash.
     */
    void testDetachedHeatmapReadSafeAfterDestroy();

    /**
     * @brief Verifies attached DAP sessions send terminateDebuggee=false and never SIGTERM external PIDs on stopSession().
     */
    void testAttachedSessionDetachDoesNotKillExternalPid();
    void testWriteVariableLocalsRefFallbackAndInstructionBroadcast();

    /**
     * @brief Verifies failed DAP responses clean up correlation maps, Launching/Queued frames transmit, and active frames invalidate.
     */
    void testFailedResponsesStateTransitionsAndFrameInvalidation();

    /**
     * @brief Verifies DAP reverse-stepping unsupported errors and conditional data-watchpoint failure handling.
     */
    void testReverseStepUnsupportedAndWatchpointFailureHandling();

    /**
     * @brief Verifies newline-delimited launch environment parsing preserves spaces, '=', and empty values in DAP `launch` arguments.
     */
    void testLaunchEnvironmentNewlineParsing();

    /**
     * @brief Verifies DAP `setFunctionBreakpoints`, Linux OS `threadId` -> `rankId` mapping, stored OS `threadId` in stepping/continue, initial `scopes` fetch, and global `config.toml` `[debugger] engine`.
     */
    void testLinuxThreadIdMappingSymbolicBreakpointsAndInitialScopes();
};
