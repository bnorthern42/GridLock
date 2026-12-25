/**
 * @file test_config.hpp
 * @brief Unit test fixture for configuration serialization, deserialization, and fallbacks.
 *
 * Verifies TOML workspace breakpoint round-tripping, corrupt configuration fallback
 * values, validation clamping, SLURM batch settings, SSH profiles, and terminal preferences.
 */

#pragma once

#include <QObject>
#include <QtTest>

/**
 * @class TestConfig
 * @brief QtTest suite verifying ConfigManager file I/O and schema fallbacks.
 */
class TestConfig : public QObject {
    Q_OBJECT

private slots:
    /**
     * @brief Tests serializing active breakpoint map into `.gridlock/workspace.toml`.
     */
    void testSerialization();

    /**
     * @brief Tests deserializing breakpoints from valid `.gridlock/workspace.toml` format.
     */
    void testDeserialization();

    /**
     * @brief Tests graceful fallbacks to defaults when config.toml is corrupt or unparseable.
     */
    void testFallbacks();

    /**
     * @brief Tests persistence and retrieval of MPI launch settings and rank counts.
     */
    void testMpiSettingsPersistence();

    /**
     * @brief Tests validation clamping ensuring rank counts never fall below 1.
     */
    void testSettingValidation();

    /**
     * @brief Tests MRU session queue capacity limiting, ordering, and re-insertion.
     */
    void testMruLogic();

    /**
     * @brief Tests LocalSlurmBackend offline sbatch submission, error handling, squeue polling, scontrol node expansion, and scancel cleanup.
     */
    void testLocalSlurmBackendPipeline();

    /**
     * @brief Tests atomic workspace.toml section preservation, confirm_quit INI unification, Slurm pruning, and ephemeral port probing.
     */
    void testSessionMergeConfirmQuitAndSlurmHardening();

    /**
     * @brief Tests session_breakpoints isolation, INI logpoint round-trip, non-table [terminal] recovery, and deep SearchEverywhere preview snippets.
     */
    void testSessionBreakpointsIniLogpointsTerminalRecoveryAndDeepPreview();

    /**
     * @brief Verifies ConfigManager::saveBreakpoints() preserves symbolic breakpoint_configs entries.
     */
    void testSaveBreakpointsPreservesSymbolicConfigs();

    /**
     * @brief Verifies ConfigManager::saveSourceSubstitutions() preserves workspace TOML sections and refuses to wipe corrupt TOML.
     */
    void testSaveSourceSubstitutionsPreservesTomlAndRejectsCorrupt();

    /**
     * @brief Verifies TOML round-trip persistence and live listener notifications for Execution & Stepping toolbar settings.
     */
    void testExecutionToolbarSettingsTomlRoundTrip();

    /**
     * @brief Verifies terminal shell preferences (`zsh` and `/usr/bin/zsh`) persist cleanly across reloads without resetting to `/bin/sh`.
     */
    void testTerminalShellPersistenceRoundTrip();

    /**
     * @brief Verifies Kitpp-backed logger runtime filtering (`off`, `warn`, `info`, `trace`) and short-circuiting.
     */
    void testKitppLoggerLevelFiltering();

    /**
     * @brief Verifies `ConfigManager` persists `terminalLogLevel` across reload and updates live runtime threshold.
     */
    void testTerminalLogLevelPersistenceAndRuntimeSync();

    /**
     * @brief Verifies TOML round-trip and clamping for edge column shadow, shadow color, and LSP completion start chars.
     */
    void testEdgeColumnShadowAndLspMinCharsTomlRoundTrip();

    /**
     * @brief Verifies config.toml schema_version = 1 canonical round-trip and preservation of unknown tables.
     */
    void testSchemaV1RoundTripAndUnknownTablePreservation();

    /**
     * @brief Verifies clean-break loading of unversioned/legacy config.toml + workstation.conf, state.toml persistence, and XDG/--config-dir isolation.
     */
    void testCleanBreakLegacyConfigAndXdgIsolation();

    /**
     * @brief Verifies `[treesitter]` and `[treesitter.languages.<id>]` round-trip, effective precedence, extension normalization, and preservation.
     */
    void testTreeSitterConfigRoundTripPrecedenceAndPreservation();

    /**
     * @brief Verifies on-demand global/workspace config template creation, debounced TOML autoreload,
     *        global->workspace->CLI precedence, invalid TOML preservation, restart notices, and internal-write loop suppression.
     */
    void testConfigTemplateCreationAutoreloadPrecedenceAndLoopSuppression();
};
