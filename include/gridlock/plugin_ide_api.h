/**
 * @file plugin_ide_api.h
 * @brief GridLock Plugin ABI v2.2 pure-C99 IDE provider hooks:
 *        build systems, refactoring providers, declarative LSP server profiles,
 *        code formatters, file-tree icons, language metadata, and diagnostic parsers.
 *
 * Pure C99 ABI header with zero C++, Qt, or STL dependencies.
 *
 * @par Ownership, Sinks & Unload Contract
 * - Plugins register providers through `gridlock_host_api_t::ide` (`0x00020002u`).
 * - All string and array payloads are copied immediately by the host during registration
 *   or sink callbacks so cross-shared-library allocators never mismatch.
 * - Optional `destroy_user_data` callbacks are invoked on explicit unregistration and
 *   automatically during plugin unload prior to `dlclose()`.
 * - Only trusted/pinned native plugins may register IDE providers; untrusted workspaces
 *   and Lua scripts are denied with `GRIDLOCK_ERR_PERMISSION_DENIED`.
 */

#ifndef GRIDLOCK_PLUGIN_IDE_API_H
#define GRIDLOCK_PLUGIN_IDE_API_H

#include "plugin_core_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Sentinel handle returned on failed IDE provider registration.
#define GRIDLOCK_IDE_INVALID_HANDLE ((uint64_t)0u)

/// @brief Maximum concurrent registrations per plugin per IDE hook category.
#define GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN 32u
/// @brief Maximum file extensions per registered provider.
#define GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER 32u
/// @brief Maximum manifest/root markers per registered provider.
#define GRIDLOCK_IDE_MAX_MARKERS_PER_PROVIDER 32u
/// @brief Maximum directory list entries per build provider.
#define GRIDLOCK_IDE_MAX_DIRS_PER_PROVIDER 32u
/// @brief Maximum structured build commands emitted per build action.
#define GRIDLOCK_IDE_MAX_BUILD_STEPS_PER_ACTION 16u
/// @brief Maximum argv entries per structured command.
#define GRIDLOCK_IDE_MAX_ARGS_PER_COMMAND 128u
/// @brief Maximum environment key/value overrides per structured command.
#define GRIDLOCK_IDE_MAX_ENV_VARS_PER_COMMAND 64u
/// @brief Maximum refactor actions declared by a single refactor provider.
#define GRIDLOCK_IDE_MAX_REFACTOR_ACTIONS 64u
/// @brief Maximum text edits emitted in a single refactor plan.
#define GRIDLOCK_IDE_MAX_TEXT_EDITS_PER_PLAN 4096u
/// @brief Maximum file operations emitted in a single refactor plan.
#define GRIDLOCK_IDE_MAX_FILE_OPS_PER_PLAN 128u
/// @brief Maximum diagnostic warnings emitted in a single refactor plan.
#define GRIDLOCK_IDE_MAX_WARNINGS_PER_PLAN 64u
/// @brief Maximum UTF-8 byte size for declarative LSP `init_options_json`.
#define GRIDLOCK_IDE_MAX_INIT_OPTIONS_BYTES 65536u
/// @brief Maximum UTF-8 byte size accepted from a formatter callback or subprocess.
#define GRIDLOCK_IDE_MAX_FORMATTER_OUTPUT_BYTES (16u * 1024u * 1024u)
/// @brief Maximum inline SVG payload size in bytes for a plugin file icon.
#define GRIDLOCK_IDE_MAX_SVG_BYTES 65536u
/// @brief Maximum ASCII character length for a plugin file-icon badge label.
#define GRIDLOCK_IDE_MAX_BADGE_LEN 4u
/// @brief Maximum bracket pairs declared per language metadata descriptor.
#define GRIDLOCK_IDE_MAX_BRACKET_PAIRS 16u
/// @brief Maximum diagnostics emitted by plugin parsers for a single output line.
#define GRIDLOCK_IDE_MAX_DIAGNOSTICS_PER_LINE 16u
/// @brief Maximum total diagnostics retained per `CompilerDiagnosticParser` run.
#define GRIDLOCK_IDE_MAX_TOTAL_DIAGNOSTICS 4096u
/// @brief Maximum UTF-8 byte length accepted for a parsed diagnostic message.
#define GRIDLOCK_IDE_MAX_DIAG_MESSAGE_BYTES 2048u
/// @brief Maximum UTF-8 byte length accepted for a parsed diagnostic code.
#define GRIDLOCK_IDE_MAX_DIAG_CODE_BYTES 64u

/// @brief Optional cleanup callback releasing plugin-owned `user_data` before `dlclose()`.
typedef void (GRIDLOCK_CALL *gridlock_ide_user_data_destroy_fn_t)(void* user_data);

/// @brief Reusable host-provided UTF-8 string sink avoiding cross-library heap frees.
typedef struct gridlock_utf8_sink_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* sink_ctx;
  GridLockStatus (GRIDLOCK_CALL *set_utf8)(
      void* sink_ctx,
      const char* utf8,
      size_t byte_len);
} gridlock_utf8_sink_t;

// ============================================================================
// Hook 1: Build-System Provider (BuildSystemRegistry)
// ============================================================================

/// @brief Build lifecycle action requested from a plugin build provider.
enum gridlock_build_action_kind_e {
  GRIDLOCK_BUILD_ACTION_CONFIGURE = 0u,
  GRIDLOCK_BUILD_ACTION_BUILD = 1u,
  GRIDLOCK_BUILD_ACTION_CLEAN = 2u,
  GRIDLOCK_BUILD_ACTION_TEST = 3u
};

/// @brief Active GridLock build profile forwarded to plugin build providers.
enum gridlock_build_profile_e {
  GRIDLOCK_BUILD_PROFILE_DEBUG = 0u,
  GRIDLOCK_BUILD_PROFILE_RELEASE = 1u,
  GRIDLOCK_BUILD_PROFILE_RELWITHDEBINFO = 2u,
  GRIDLOCK_BUILD_PROFILE_SANITIZERS = 3u,
  GRIDLOCK_BUILD_PROFILE_FP_TRAP = 4u
};

/// @brief Host filesystem snapshot query callbacks (supports both disk and virtual snapshots).
typedef struct gridlock_build_fs_ops_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  bool (GRIDLOCK_CALL *file_exists)(void* snapshot_ctx, const char* path_utf8);
  bool (GRIDLOCK_CALL *dir_exists)(void* snapshot_ctx, const char* path_utf8);
  bool (GRIDLOCK_CALL *dir_has_file)(void* snapshot_ctx,
                                     const char* dir_utf8,
                                     const char* filename_utf8);
  GridLockStatus (GRIDLOCK_CALL *read_file_prefix)(void* snapshot_ctx,
                                                   const char* path_utf8,
                                                   char* out_buf,
                                                   size_t cap,
                                                   size_t* out_len);
} gridlock_build_fs_ops_t;

/// @brief Result written by a build provider's `detect` callback.
typedef struct gridlock_build_detect_result_s {
  uint32_t struct_size;
  bool matched;
  bool is_fallback;
  const char* manifest_name_utf8;
} gridlock_build_detect_result_t;

/// @brief Immutable build request snapshot passed to `emit_steps` and `probe_tools`.
typedef struct gridlock_build_ctx_snapshot_s {
  uint32_t struct_size;
  uint32_t profile;
  bool reconfigure;
  const char* target_path_utf8;
  const char* workspace_root_utf8;
  const char* project_root_utf8;
  const char* configured_build_dir_utf8;
  const char* goal_or_target_utf8;
} gridlock_build_ctx_snapshot_t;

/// @brief Single UTF-8 environment key/value override attached to a build command.
typedef struct gridlock_env_kv_s {
  const char* key_utf8;
  const char* value_utf8;
} gridlock_env_kv_t;

/// @brief Structured argv-only build command (zero `/bin/sh -c` interpolation).
typedef struct gridlock_build_cmd_s {
  uint32_t struct_size;
  const char* program_utf8;
  const char* const* args_utf8;
  size_t arg_count;
  const char* working_dir_utf8;
  const char* display_label_utf8;
  const gridlock_env_kv_t* env_kvs;
  size_t env_count;
} gridlock_build_cmd_t;

/// @brief Host command sink passed to a build provider's `emit_steps` callback.
typedef struct gridlock_build_cmd_sink_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* sink_ctx;
  GridLockStatus (GRIDLOCK_CALL *emit_command)(
      void* sink_ctx,
      const gridlock_build_cmd_t* cmd);
} gridlock_build_cmd_sink_t;

/// @brief Bounded argv runner ops routed through GridLock's `IProcessRunner` for tool probes.
typedef struct gridlock_probe_runner_ops_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* runner_ctx;
  GridLockStatus (GRIDLOCK_CALL *run_argv_sync)(
      void* runner_ctx,
      const char* program_utf8,
      const char* const* args_utf8,
      size_t arg_count,
      uint32_t timeout_ms,
      int32_t* out_exit_code,
      bool* out_started,
      char* out_stdout_utf8,
      size_t stdout_cap,
      size_t* out_stdout_len,
      char* out_err_utf8,
      size_t err_cap,
      size_t* out_err_len);
} gridlock_probe_runner_ops_t;

/// @brief Host diagnostic sink passed to a build provider's optional `probe_tools` callback.
typedef struct gridlock_probe_diag_sink_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* sink_ctx;
  GridLockStatus (GRIDLOCK_CALL *report)(
      void* sink_ctx,
      bool available,
      bool version_warning,
      const char* tool_name_utf8,
      const char* tool_path_utf8,
      const char* version_utf8,
      const char* message_utf8);
} gridlock_probe_diag_sink_t;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_build_detect_fn_t)(
    void* user_data,
    const char* dir_utf8,
    void* snapshot_ctx,
    const gridlock_build_fs_ops_t* fs_ops,
    gridlock_build_detect_result_t* out_result);

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_build_resolve_root_fn_t)(
    void* user_data,
    const char* start_path_utf8,
    void* snapshot_ctx,
    const gridlock_build_fs_ops_t* fs_ops,
    const gridlock_utf8_sink_t* out_root_sink);

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_build_emit_steps_fn_t)(
    void* user_data,
    uint32_t action_kind,
    const gridlock_build_ctx_snapshot_t* ctx,
    const gridlock_build_cmd_sink_t* cmd_sink);

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_build_probe_tools_fn_t)(
    void* user_data,
    const gridlock_build_ctx_snapshot_t* ctx,
    const gridlock_probe_runner_ops_t* runner_ops,
    const gridlock_probe_diag_sink_t* diag_sink);

/// @brief Registration descriptor for a pure-C99 build-system provider.
typedef struct gridlock_build_provider_desc_s {
  uint32_t struct_size;
  int32_t precedence;
  bool requires_workspace_trust;
  bool supports_reconfigure;
  bool is_project_build_system;
  const char* provider_id_utf8;
  const char* display_name_utf8;
  const char* const* manifest_markers_utf8;
  size_t manifest_marker_count;
  const char* const* ignored_build_dirs_utf8;
  size_t ignored_build_dir_count;
  const char* const* output_binary_dirs_utf8;
  size_t output_binary_dir_count;
  const char* const* compile_commands_dirs_utf8;
  size_t compile_commands_dir_count;
  void* user_data;
  gridlock_build_detect_fn_t detect;
  gridlock_build_resolve_root_fn_t resolve_root;
  gridlock_build_emit_steps_fn_t emit_steps;
  gridlock_build_probe_tools_fn_t probe_tools;
  gridlock_ide_user_data_destroy_fn_t destroy_user_data;
} gridlock_build_provider_desc_t;

// ============================================================================
// Hook 2: Refactor Provider (RefactorRegistry / RefactorService)
// ============================================================================

/// @brief Declarative UI prompt kind attached to a plugin refactor action.
enum gridlock_refactor_input_kind_e {
  GRIDLOCK_REFACTOR_INPUT_NONE = 0u,
  GRIDLOCK_REFACTOR_INPUT_RENAME_SYMBOL = 1u,
  GRIDLOCK_REFACTOR_INPUT_EXTRACT_VARIABLE = 2u,
  GRIDLOCK_REFACTOR_INPUT_EXTRACT_FUNCTION = 3u,
  GRIDLOCK_REFACTOR_INPUT_CUSTOM_IDENTIFIER = 4u,
  GRIDLOCK_REFACTOR_INPUT_TARGET_FILE_PATH = 5u
};

/// @brief Availability status returned by a plugin refactor action check.
enum gridlock_refactor_availability_e {
  GRIDLOCK_REFACTOR_AVAIL_AVAILABLE = 0u,
  GRIDLOCK_REFACTOR_AVAIL_UNSUPPORTED = 1u,
  GRIDLOCK_REFACTOR_AVAIL_INVALID_SELECTION = 2u,
  GRIDLOCK_REFACTOR_AVAIL_MISSING_BACKEND = 3u,
  GRIDLOCK_REFACTOR_AVAIL_READ_ONLY = 4u,
  GRIDLOCK_REFACTOR_AVAIL_UNSAFE = 5u,
  GRIDLOCK_REFACTOR_AVAIL_AMBIGUOUS = 6u
};

/// @brief Workspace-confined file operation kind emitted in a refactor plan.
enum gridlock_refactor_file_op_kind_e {
  GRIDLOCK_REFACTOR_FILE_CREATE = 0u,
  GRIDLOCK_REFACTOR_FILE_RENAME = 1u,
  GRIDLOCK_REFACTOR_FILE_DELETE = 2u
};

/// @brief Declarative prompt metadata mapped onto GridLock's `ActionInputSpec`.
typedef struct gridlock_refactor_input_spec_s {
  uint32_t struct_size;
  uint32_t kind;
  const char* prompt_title_utf8;
  const char* prompt_label_utf8;
  const char* default_value_utf8;
  bool allow_empty;
  bool seed_from_selection;
} gridlock_refactor_input_spec_t;

/// @brief Declarative descriptor for one plugin-contributed refactoring action.
typedef struct gridlock_refactor_action_desc_s {
  uint32_t struct_size;
  const char* action_id_utf8;
  const char* title_utf8;
  const char* category_utf8;
  const char* canonical_intent_utf8;
  bool requires_preview;
  bool supports_multi_file;
  gridlock_refactor_input_spec_t input_spec;
} gridlock_refactor_action_desc_t;

/// @brief Immutable UTF-8 document & selection snapshot passed to refactor callbacks.
typedef struct gridlock_refactor_ctx_snapshot_s {
  uint32_t struct_size;
  bool read_only;
  uint64_t revision;
  const char* file_path_utf8;
  const char* workspace_root_utf8;
  const char* language_id_utf8;
  const char* utf8_text;
  size_t byte_len;
  uint64_t selection_start_byte;
  uint64_t selection_end_byte;
} gridlock_refactor_ctx_snapshot_t;

/// @brief User-provided text argument payload passed to `plan_action`.
typedef struct gridlock_refactor_args_snapshot_s {
  uint32_t struct_size;
  const char* text_arg_utf8;
} gridlock_refactor_args_snapshot_t;

/// @brief Host plan sink passed to `plan_action`; host validates every edit via `RefactorValidator`.
typedef struct gridlock_refactor_plan_sink_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* sink_ctx;
  GridLockStatus (GRIDLOCK_CALL *set_metadata)(
      void* sink_ctx,
      const char* title_utf8,
      const char* description_utf8,
      bool requires_preview);
  GridLockStatus (GRIDLOCK_CALL *add_text_edit)(
      void* sink_ctx,
      const char* file_path_utf8,
      uint64_t start_byte,
      uint64_t end_byte,
      const char* replacement_utf8,
      size_t replacement_len);
  GridLockStatus (GRIDLOCK_CALL *add_file_op)(
      void* sink_ctx,
      uint32_t op_kind,
      const char* path_utf8,
      const char* new_path_utf8,
      const char* content_utf8,
      size_t content_len,
      bool overwrite);
  GridLockStatus (GRIDLOCK_CALL *add_warning)(
      void* sink_ctx,
      const char* warning_utf8);
  GridLockStatus (GRIDLOCK_CALL *set_selection_after)(
      void* sink_ctx,
      uint64_t start_byte,
      uint64_t end_byte);
  GridLockStatus (GRIDLOCK_CALL *set_error)(
      void* sink_ctx,
      const char* error_utf8);
} gridlock_refactor_plan_sink_t;

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_refactor_check_availability_fn_t)(
    void* user_data,
    const char* action_id_utf8,
    const gridlock_refactor_ctx_snapshot_t* ctx,
    uint32_t* out_availability,
    const gridlock_utf8_sink_t* out_reason_sink);

typedef GridLockStatus (GRIDLOCK_CALL *gridlock_refactor_plan_action_fn_t)(
    void* user_data,
    const char* action_id_utf8,
    const gridlock_refactor_ctx_snapshot_t* ctx,
    const gridlock_refactor_args_snapshot_t* args,
    const volatile bool* cancel_flag,
    const gridlock_refactor_plan_sink_t* plan_sink);

/// @brief Registration descriptor for a pure-C99 language refactoring provider.
typedef struct gridlock_refactor_provider_desc_s {
  uint32_t struct_size;
  int32_t priority;
  const char* provider_id_utf8;
  const char* language_id_utf8;
  const char* const* extensions_utf8;
  size_t extension_count;
  const gridlock_refactor_action_desc_t* actions;
  size_t action_count;
  void* user_data;
  gridlock_refactor_check_availability_fn_t check_availability;
  gridlock_refactor_plan_action_fn_t plan_action;
  gridlock_ide_user_data_destroy_fn_t destroy_user_data;
} gridlock_refactor_provider_desc_t;

// ============================================================================
// Hook 3: Declarative LSP Server Profile (LspClientRegistry / PolyglotLspClient)
// ============================================================================

/// @brief Capability hint bitmask advertised on a declarative LSP server profile.
enum gridlock_lsp_cap_flags_e {
  GRIDLOCK_LSP_CAP_NONE = 0u,
  GRIDLOCK_LSP_CAP_HOVER = (1u << 0),
  GRIDLOCK_LSP_CAP_REFERENCES = (1u << 1),
  GRIDLOCK_LSP_CAP_RENAME = (1u << 2),
  GRIDLOCK_LSP_CAP_CODE_ACTION = (1u << 3),
  GRIDLOCK_LSP_CAP_FORMATTING = (1u << 4)
};

/// @brief Declarative LSP server profile descriptor; host owns JSON-RPC transport and trust gating.
typedef struct gridlock_lsp_server_profile_desc_s {
  uint32_t struct_size;
  uint32_t capability_flags;
  bool requires_workspace_trust;
  const char* server_id_utf8;
  const char* language_id_utf8;
  const char* const* extensions_utf8;
  size_t extension_count;
  const char* const* root_markers_utf8;
  size_t root_marker_count;
  const char* executable_utf8;
  const char* const* default_args_utf8;
  size_t default_arg_count;
  const char* init_options_json_utf8;
  size_t init_options_json_len;
} gridlock_lsp_server_profile_desc_t;

// ============================================================================
// Hook 4: Code Formatter (CodeFormatterService)
// ============================================================================

/// @brief Execution mode for a plugin-registered code formatter.
enum gridlock_formatter_mode_e {
  GRIDLOCK_FORMATTER_MODE_IN_PROCESS = 0u,
  GRIDLOCK_FORMATTER_MODE_HOST_EXEC = 1u
};

/// @brief In-process UTF-8 formatting callback; non-zero return preserves the original buffer.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_format_utf8_fn_t)(
    void* user_data,
    const char* file_path_utf8,
    const char* utf8_text,
    size_t byte_len,
    const char* workspace_root_utf8,
    const volatile bool* cancel_flag,
    const gridlock_utf8_sink_t* out_sink);

/// @brief Registration descriptor for an in-process or host-executed code formatter.
typedef struct gridlock_formatter_desc_s {
  uint32_t struct_size;
  int32_t priority;
  uint32_t mode;
  bool use_stdin;
  uint32_t timeout_ms;
  const char* formatter_id_utf8;
  const char* language_id_utf8;
  const char* const* extensions_utf8;
  size_t extension_count;
  void* user_data;
  gridlock_format_utf8_fn_t format_utf8;
  gridlock_ide_user_data_destroy_fn_t destroy_user_data;
  const char* program_utf8;
  const char* const* args_utf8;
  size_t arg_count;
} gridlock_formatter_desc_t;

// ============================================================================
// Hook 5: File-Tree Icon (FileIconProvider)
// ============================================================================

/// @brief Tagged payload mode for a plugin-registered file-tree icon.
enum gridlock_file_icon_payload_kind_e {
  GRIDLOCK_FILE_ICON_BADGE = 0u,
  GRIDLOCK_FILE_ICON_SVG = 1u
};

/// @brief Theme-safe semantic color roles mapped by the host across dark and light themes.
enum gridlock_icon_color_role_e {
  GRIDLOCK_ICON_COLOR_ACCENT = 0u,
  GRIDLOCK_ICON_COLOR_INFO = 1u,
  GRIDLOCK_ICON_COLOR_SUCCESS = 2u,
  GRIDLOCK_ICON_COLOR_WARNING = 3u,
  GRIDLOCK_ICON_COLOR_ERROR = 4u,
  GRIDLOCK_ICON_COLOR_MUTED = 5u,
  GRIDLOCK_ICON_COLOR_PRIMARY_TEXT = 6u,
  GRIDLOCK_ICON_COLOR_INVERSE_TEXT = 7u
};

/// @brief Registration descriptor for a badge or bounded validated inline SVG file-tree icon.
typedef struct gridlock_file_icon_desc_s {
  uint32_t struct_size;
  int32_t priority;
  uint32_t payload_kind;
  bool case_sensitive;
  const char* icon_id_utf8;
  const char* const* exact_filenames_utf8;
  size_t exact_filename_count;
  const char* const* extensions_utf8;
  size_t extension_count;
  const char* badge_text_utf8;
  uint32_t badge_bg_role;
  uint32_t badge_fg_role;
  const char* svg_utf8;
  size_t svg_byte_len;
} gridlock_file_icon_desc_t;

// ============================================================================
// Hook 6: Language Metadata / Identity (LanguageProviderRegistry & Explorers)
// ============================================================================

/// @brief Tri-state indentation style hint for a plugin-registered language.
enum gridlock_lang_use_spaces_e {
  GRIDLOCK_LANG_USE_SPACES_UNSET = 0u,
  GRIDLOCK_LANG_USE_SPACES_TABS = 1u,
  GRIDLOCK_LANG_USE_SPACES_SPACES = 2u
};

/// @brief Matching open/close delimiter pair hint (e.g. `{` / `}`).
typedef struct gridlock_bracket_pair_s {
  const char* open_utf8;
  const char* close_utf8;
} gridlock_bracket_pair_t;

/// @brief Pure-C99 language identity, comment, and basic editing hint descriptor.
typedef struct gridlock_lang_metadata_desc_s {
  uint32_t struct_size;
  uint32_t tab_width_hint;
  uint32_t use_spaces_hint;
  uint32_t reserved_flags;
  const char* language_id_utf8;
  const char* display_name_utf8;
  const char* const* extensions_utf8;
  size_t extension_count;
  const char* const* exact_filenames_utf8;
  size_t exact_filename_count;
  const char* line_comment_prefix_utf8;
  const char* block_comment_start_utf8;
  const char* block_comment_end_utf8;
  const gridlock_bracket_pair_t* bracket_pairs;
  size_t bracket_pair_count;
} gridlock_lang_metadata_desc_t;

// ============================================================================
// Hook 7: Compiler / Tool Diagnostic Parser (CompilerDiagnosticParser)
// ============================================================================

/// @brief Severity level emitted by a plugin diagnostic parser callback.
enum gridlock_diag_parser_severity_e {
  GRIDLOCK_DIAG_PARSER_ERROR = 0u,
  GRIDLOCK_DIAG_PARSER_WARNING = 1u,
  GRIDLOCK_DIAG_PARSER_NOTE = 2u,
  GRIDLOCK_DIAG_PARSER_INFO = 3u
};

/// @brief Single structured diagnostic emitted by a plugin diagnostic parser into the host sink.
typedef struct gridlock_parsed_diagnostic_s {
  uint32_t struct_size;
  uint32_t severity;
  int32_t line;
  int32_t col;
  const char* file_path_utf8;
  const char* code_utf8;
  const char* message_utf8;
} gridlock_parsed_diagnostic_t;

/// @brief Host-owned diagnostic sink passed to `parse_line`; copies and validates payloads immediately.
typedef struct gridlock_diag_parse_sink_s {
  uint32_t struct_size;
  uint32_t reserved_flags;
  void* sink_ctx;
  GridLockStatus (GRIDLOCK_CALL *emit_diagnostic)(
      void* sink_ctx,
      const gridlock_parsed_diagnostic_t* diag);
} gridlock_diag_parse_sink_t;

/// @brief Line-oriented compiler/linter output parser callback.
///
/// Sets `*out_matched = true` when the line belongs to this parser (preventing fallback parsers
/// from re-interpreting the line) or `false` when the line is unrelated.
typedef GridLockStatus (GRIDLOCK_CALL *gridlock_diag_parse_line_fn_t)(
    void* user_data,
    const char* line_utf8,
    size_t byte_len,
    const char* working_dir_utf8,
    const gridlock_diag_parse_sink_t* diag_sink,
    bool* out_matched);

/// @brief Registration descriptor for a pure-C99 compiler/tool diagnostic parser.
typedef struct gridlock_diag_parser_desc_s {
  uint32_t struct_size;
  int32_t priority;
  const char* parser_id_utf8;
  const char* language_id_utf8;
  const char* build_provider_id_utf8;
  void* user_data;
  gridlock_diag_parse_line_fn_t parse_line;
  gridlock_ide_user_data_destroy_fn_t destroy_user_data;
} gridlock_diag_parser_desc_t;

// ============================================================================
// Unified IDE Provider Sub-Table (gridlock_host_api_t::ide)
// ============================================================================

/// @brief Host IDE provider registration vtable exposed via @ref gridlock_host_api_t::ide (ABI v2.2).
typedef struct gridlock_ide_api_s {
  uint32_t struct_size;
  uint32_t reserved_flags;

  GridLockStatus (GRIDLOCK_CALL *register_build_provider)(
      void* host_ctx,
      const gridlock_build_provider_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_build_provider)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_refactor_provider)(
      void* host_ctx,
      const gridlock_refactor_provider_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_refactor_provider)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_lsp_server_profile)(
      void* host_ctx,
      const gridlock_lsp_server_profile_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_lsp_server_profile)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_formatter)(
      void* host_ctx,
      const gridlock_formatter_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_formatter)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_file_icon)(
      void* host_ctx,
      const gridlock_file_icon_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_file_icon)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_language_metadata)(
      void* host_ctx,
      const gridlock_lang_metadata_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_language_metadata)(
      void* host_ctx,
      uint64_t handle);

  GridLockStatus (GRIDLOCK_CALL *register_diagnostic_parser)(
      void* host_ctx,
      const gridlock_diag_parser_desc_t* desc,
      uint64_t* out_handle);
  GridLockStatus (GRIDLOCK_CALL *unregister_diagnostic_parser)(
      void* host_ctx,
      uint64_t handle);
} gridlock_ide_api_t;

#ifdef __cplusplus
}
#endif

#endif /* GRIDLOCK_PLUGIN_IDE_API_H */
