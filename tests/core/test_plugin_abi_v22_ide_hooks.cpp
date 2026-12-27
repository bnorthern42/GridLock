/**
 * @file test_plugin_abi_v22_ide_hooks.cpp
 * @brief End-to-end Red-Green TDD suite for reshaped C99 ABI v2.2 (`0x00020002u`) IDE hooks:
 *        Build-System Provider, Refactor Provider, Declarative LSP Server Profile,
 *        Code Formatter (in-process + host-exec via IProcessRunner), File-Tree Icon
 *        (badge + validated static SVG + compound suffix), pure-C99 compilation,
 *        trust boundaries, and deterministic pre-`dlclose()` teardown.
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/lsp/LspClientRegistry.hpp"
#include "core/lsp/PolyglotLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "core/plugins/loader/PluginManifestParser.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "core/project/providers/BuildSystemRegistry.hpp"
#include "core/refactor/LspRefactorAdapter.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"
#include "core/refactor/RefactorTypes.hpp"
#include "core/refactor/RefactorValidator.hpp"
#include "gridlock/plugin_api.h"
#include "gridlock/plugin_cpp_helpers.hpp"
#include "services/editor/CodeFormatterService.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"

using gridlock::core::BuildContext;
using gridlock::core::BuildDetectionMatch;
using gridlock::core::BuildProfile;
using gridlock::core::BuildSystemRegistry;
using gridlock::core::ConfigManager;
using gridlock::core::LspClientRegistry;
using gridlock::core::LspCodeActionItem;
using gridlock::core::PolyglotLspClient;
using gridlock::core::ProjectFileSnapshot;
using gridlock::core::ToolProbeResult;
using gridlock::core::plugins::PluginBindingContext;
using gridlock::core::plugins::PluginHostBridge;
using gridlock::core::plugins::PluginManager;
using gridlock::core::process::MockProcessRunner;
using gridlock::core::process::ProcessRequest;
using gridlock::core::process::ProcessResult;
using gridlock::core::refactor::ActionDescriptor;
using gridlock::core::refactor::AvailabilityState;
using gridlock::core::refactor::ByteOffset;
using gridlock::core::refactor::ByteRange;
using gridlock::core::refactor::DocumentId;
using gridlock::core::refactor::DocumentRevision;
using gridlock::core::refactor::DocumentSnapshot;
using gridlock::core::refactor::LanguageContext;
using gridlock::core::refactor::LspRefactorAdapter;
using gridlock::core::refactor::RefactorContext;
using gridlock::core::refactor::RefactorRegistry;
using gridlock::core::refactor::RefactorService;
using gridlock::core::refactor::RenameArgs;
using gridlock::services::editor::CodeFormatterService;
using gridlock::services::editor::FormatOptions;
using gridlock::ui::FileIconProvider;

namespace {

struct IsolatedConfigGuard {
  QTemporaryDir cfgTmp;
  QByteArray prevEnv;
  bool hadEnv = false;

  IsolatedConfigGuard() {
    QStandardPaths::setTestModeEnabled(true);
    hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    if (cfgTmp.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
      ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
      ConfigManager::instance().loadConfig();
    }
  }

  ~IsolatedConfigGuard() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    ConfigManager::instance().loadConfig();
  }
};

QString resolveIncludeDir() {
#ifdef GRIDLOCK_TEST_INCLUDE_DIR
  const QString configured = QStringLiteral(GRIDLOCK_TEST_INCLUDE_DIR);
  if (QFileInfo::exists(QDir(configured).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
    return QFileInfo(configured).absoluteFilePath();
  }
#endif
  for (const QString& cand : {QStringLiteral("include"), QStringLiteral("../include")}) {
    if (QFileInfo::exists(QDir(cand).filePath(QStringLiteral("gridlock/plugin_api.h")))) {
      return QFileInfo(cand).absoluteFilePath();
    }
  }
  return {};
}

QString findCCompiler() {
  for (const QString& cc : {QStringLiteral("cc"), QStringLiteral("gcc"), QStringLiteral("clang")}) {
    const QString path = QStandardPaths::findExecutable(cc);
    if (!path.isEmpty()) return path;
  }
  return {};
}

bool compileC99Plugin(const QString& cSource,
                      const QString& outSoPath,
                      QString* errOut = nullptr) {
  const QString cc = findCCompiler();
  const QString incDir = resolveIncludeDir();
  if (cc.isEmpty() || incDir.isEmpty()) {
    if (errOut) *errOut = QStringLiteral("C compiler or include/gridlock directory unavailable.");
    return false;
  }
  const QString srcPath = outSoPath + QStringLiteral(".c");
  QDir().mkpath(QFileInfo(outSoPath).absolutePath());
  {
    QFile f(srcPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
      if (errOut) *errOut = QStringLiteral("Failed to write C99 source.");
      return false;
    }
    f.write(cSource.toUtf8());
  }
  QProcess proc;
  proc.start(cc, {QStringLiteral("-std=c99"), QStringLiteral("-Wall"), QStringLiteral("-Wextra"),
                  QStringLiteral("-Wpedantic"), QStringLiteral("-Werror"), QStringLiteral("-shared"),
                  QStringLiteral("-fPIC"), QStringLiteral("-I") + incDir, srcPath,
                  QStringLiteral("-o"), outSoPath});
  if (!proc.waitForFinished(15000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
    if (errOut) {
      *errOut = QString::fromUtf8(proc.readAllStandardError() + proc.readAllStandardOutput());
    }
    return false;
  }
  return QFileInfo::exists(outSoPath);
}

QString buildToyC99PluginSource() {
  return QStringLiteral(
      "#include <gridlock/plugin_api.h>\n"
      "#include <stddef.h>\n"
      "#include <stdint.h>\n"
      "#include <string.h>\n"
      "typedef struct toy_state_s {\n"
      "  uint64_t build_h, refactor_h, lsp_h, fmt_inproc_h, fmt_cli_h, icon_badge_h, icon_svg_h;\n"
      "} toy_state_t;\n"
      "static toy_state_t g_state;\n"
      "static GridLockStatus GRIDLOCK_CALL toy_build_detect(\n"
      "    void* ud, const char* dir_utf8, void* snap_ctx,\n"
      "    const gridlock_build_fs_ops_t* fs_ops, gridlock_build_detect_result_t* out_res) {\n"
      "  (void)ud;\n"
      "  if (!dir_utf8 || !fs_ops || !out_res) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  if (fs_ops->dir_has_file(snap_ctx, dir_utf8, \"Toyfile\")) {\n"
      "    out_res->matched = true; out_res->is_fallback = false; out_res->manifest_name_utf8 = \"Toyfile\";\n"
      "  }\n"
      "  return GRIDLOCK_OK;\n"
      "}\n"
      "static GridLockStatus GRIDLOCK_CALL toy_build_emit_steps(\n"
      "    void* ud, uint32_t action_kind, const gridlock_build_ctx_snapshot_t* ctx,\n"
      "    const gridlock_build_cmd_sink_t* sink) {\n"
      "  (void)ud;\n"
      "  if (!ctx || !sink || !sink->emit_command) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  if (ctx->goal_or_target_utf8 && strcmp(ctx->goal_or_target_utf8, \"__bad_escape__\") == 0) {\n"
      "    const char* args[] = {\"build\"};\n"
      "    gridlock_build_cmd_t cmd; memset(&cmd, 0, sizeof(cmd));\n"
      "    cmd.struct_size = (uint32_t)sizeof(cmd); cmd.program_utf8 = \"toymake\";\n"
      "    cmd.args_utf8 = args; cmd.arg_count = 1u; cmd.working_dir_utf8 = \"../outside\";\n"
      "    return sink->emit_command(sink->sink_ctx, &cmd);\n"
      "  }\n"
      "  if (ctx->goal_or_target_utf8 && strcmp(ctx->goal_or_target_utf8, \"__bad_newline__\") == 0) {\n"
      "    const char* args[] = {\"build\\nrm -rf /\"};\n"
      "    gridlock_build_cmd_t cmd; memset(&cmd, 0, sizeof(cmd));\n"
      "    cmd.struct_size = (uint32_t)sizeof(cmd); cmd.program_utf8 = \"toymake\";\n"
      "    cmd.args_utf8 = args; cmd.arg_count = 1u;\n"
      "    return sink->emit_command(sink->sink_ctx, &cmd);\n"
      "  }\n"
      "  const char* build_args[] = {\"build\", (ctx->profile == GRIDLOCK_BUILD_PROFILE_RELEASE) ? \"--release\" : \"--debug\"};\n"
      "  const char* clean_args[] = {\"clean\"};\n"
      "  const char* test_args[] = {\"test\"};\n"
      "  gridlock_build_cmd_t cmd; memset(&cmd, 0, sizeof(cmd));\n"
      "  cmd.struct_size = (uint32_t)sizeof(cmd); cmd.program_utf8 = \"toymake\";\n"
      "  if (action_kind == GRIDLOCK_BUILD_ACTION_CLEAN) { cmd.args_utf8 = clean_args; cmd.arg_count = 1u; }\n"
      "  else if (action_kind == GRIDLOCK_BUILD_ACTION_TEST) { cmd.args_utf8 = test_args; cmd.arg_count = 1u; }\n"
      "  else { cmd.args_utf8 = build_args; cmd.arg_count = 2u; }\n"
      "  return sink->emit_command(sink->sink_ctx, &cmd);\n"
      "}\n"
      "static GridLockStatus GRIDLOCK_CALL toy_build_probe(\n"
      "    void* ud, const gridlock_build_ctx_snapshot_t* ctx,\n"
      "    const gridlock_probe_runner_ops_t* runner_ops,\n"
      "    const gridlock_probe_diag_sink_t* diag_sink) {\n"
      "  (void)ud; (void)ctx;\n"
      "  if (!runner_ops || !runner_ops->run_argv_sync || !diag_sink || !diag_sink->report) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  const char* args[] = {\"--version\"};\n"
      "  int32_t exit_code = -1; bool started = false;\n"
      "  char stdout_buf[128]; char err_buf[128]; size_t stdout_len = 0u, err_len = 0u;\n"
      "  memset(stdout_buf, 0, sizeof(stdout_buf)); memset(err_buf, 0, sizeof(err_buf));\n"
      "  GridLockStatus st = runner_ops->run_argv_sync(\n"
      "      runner_ops->runner_ctx, \"toymake\", args, 1u, 3000u,\n"
      "      &exit_code, &started, stdout_buf, sizeof(stdout_buf), &stdout_len,\n"
      "      err_buf, sizeof(err_buf), &err_len);\n"
      "  if (st == GRIDLOCK_OK && started && exit_code == 0) {\n"
      "    return diag_sink->report(diag_sink->sink_ctx, true, false, \"ToyMake\", \"toymake\", stdout_buf, \"ok\");\n"
      "  }\n"
      "  return diag_sink->report(diag_sink->sink_ctx, false, false, \"ToyMake\", \"toymake\", \"\", err_buf);\n"
      "}\n"
      "static GridLockStatus GRIDLOCK_CALL toy_refactor_avail(\n"
      "    void* ud, const char* action_id, const gridlock_refactor_ctx_snapshot_t* ctx,\n"
      "    uint32_t* out_avail, const gridlock_utf8_sink_t* reason_sink) {\n"
      "  (void)ud; (void)action_id; (void)reason_sink;\n"
      "  if (!ctx || !out_avail) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  *out_avail = ctx->read_only ? GRIDLOCK_REFACTOR_AVAIL_READ_ONLY : GRIDLOCK_REFACTOR_AVAIL_AVAILABLE;\n"
      "  return GRIDLOCK_OK;\n"
      "}\n"
      "static GridLockStatus GRIDLOCK_CALL toy_refactor_plan(\n"
      "    void* ud, const char* action_id, const gridlock_refactor_ctx_snapshot_t* ctx,\n"
      "    const gridlock_refactor_args_snapshot_t* args, const volatile bool* cancel_flag,\n"
      "    const gridlock_refactor_plan_sink_t* sink) {\n"
      "  (void)ud;\n"
      "  if (!action_id || !ctx || !sink) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  if (cancel_flag && *cancel_flag) return GRIDLOCK_ERR_CANCELLED;\n"
      "  if (strcmp(action_id, \"toy.bad_escape\") == 0) {\n"
      "    return sink->add_file_op(sink->sink_ctx, GRIDLOCK_REFACTOR_FILE_CREATE,\n"
      "                             \"../escaped.toy\", NULL, \"bad\", 3u, false);\n"
      "  }\n"
      "  const char* repl = (args && args->text_arg_utf8 && args->text_arg_utf8[0] != '\\0')\n"
      "                         ? args->text_arg_utf8 : \"renamed_sym\";\n"
      "  sink->set_metadata(sink->sink_ctx, \"Toy Rename\", \"Rename selected .toy identifier\", false);\n"
      "  return sink->add_text_edit(sink->sink_ctx, NULL, ctx->selection_start_byte,\n"
      "                             ctx->selection_end_byte, repl, strlen(repl));\n"
      "}\n"
      "static GridLockStatus GRIDLOCK_CALL toy_format_inproc(\n"
      "    void* ud, const char* file_path, const char* utf8, size_t byte_len,\n"
      "    const char* workspace_root, const volatile bool* cancel_flag,\n"
      "    const gridlock_utf8_sink_t* out_sink) {\n"
      "  (void)ud; (void)file_path; (void)workspace_root;\n"
      "  if (cancel_flag && *cancel_flag) return GRIDLOCK_ERR_CANCELLED;\n"
      "  if (!utf8 || !out_sink || !out_sink->set_utf8) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  if (byte_len >= 8u && memcmp(utf8, \"FAIL_FMT\", 8u) == 0) return GRIDLOCK_ERR_INVALID_ARG;\n"
      "  const char* formatted = \"fn main() {\\n  return 42;\\n}\\n\";\n"
      "  return out_sink->set_utf8(out_sink->sink_ctx, formatted, strlen(formatted));\n"
      "}\n"
      "static void GRIDLOCK_CALL toy_shutdown(void* plugin_ctx, const gridlock_host_api_t* host) {\n"
      "  (void)plugin_ctx; (void)host;\n"
      "}\n"
      "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
      "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
      "  if (!host || !out_desc || GRIDLOCK_API_VERSION_MAJOR(host->api_version) != 2u ||\n"
      "      GRIDLOCK_API_VERSION_MINOR(host->api_version) < 2u || !host->ide) return GRIDLOCK_ERR_ABI_MISMATCH;\n"
      "  memset(&g_state, 0, sizeof(g_state));\n"
      "  {\n"
      "    const char* markers[] = {\"Toyfile\"}; const char* ignored[] = {\".toy-cache\"}; const char* out_dirs[] = {\"toy-out\"};\n"
      "    gridlock_build_provider_desc_t bd; memset(&bd, 0, sizeof(bd));\n"
      "    bd.struct_size = (uint32_t)sizeof(bd); bd.precedence = 58; bd.requires_workspace_trust = true;\n"
      "    bd.is_project_build_system = true; bd.provider_id_utf8 = \"toymake\"; bd.display_name_utf8 = \"ToyMake\";\n"
      "    bd.manifest_markers_utf8 = markers; bd.manifest_marker_count = 1u;\n"
      "    bd.ignored_build_dirs_utf8 = ignored; bd.ignored_build_dir_count = 1u;\n"
      "    bd.output_binary_dirs_utf8 = out_dirs; bd.output_binary_dir_count = 1u;\n"
      "    bd.detect = toy_build_detect; bd.emit_steps = toy_build_emit_steps; bd.probe_tools = toy_build_probe;\n"
      "    GridLockStatus st = host->ide->register_build_provider(host->host_ctx, &bd, &g_state.build_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".toy\"}; gridlock_refactor_action_desc_t acts[2]; memset(acts, 0, sizeof(acts));\n"
      "    acts[0].struct_size = (uint32_t)sizeof(acts[0]); acts[0].action_id_utf8 = \"toy.rename_ident\";\n"
      "    acts[0].title_utf8 = \"Rename Toy Identifier\"; acts[0].category_utf8 = \"Refactor\";\n"
      "    acts[0].canonical_intent_utf8 = \"rename_symbol\"; acts[0].requires_preview = false;\n"
      "    acts[0].input_spec.struct_size = (uint32_t)sizeof(acts[0].input_spec);\n"
      "    acts[0].input_spec.kind = GRIDLOCK_REFACTOR_INPUT_RENAME_SYMBOL;\n"
      "    acts[0].input_spec.prompt_title_utf8 = \"Rename Toy Identifier\";\n"
      "    acts[0].input_spec.prompt_label_utf8 = \"New name:\"; acts[0].input_spec.seed_from_selection = true;\n"
      "    acts[1].struct_size = (uint32_t)sizeof(acts[1]); acts[1].action_id_utf8 = \"toy.bad_escape\";\n"
      "    acts[1].title_utf8 = \"Toy Escape Probe\"; acts[1].category_utf8 = \"Refactor\";\n"
      "    acts[1].canonical_intent_utf8 = \"toy_unique_action\";\n"
      "    gridlock_refactor_provider_desc_t rd; memset(&rd, 0, sizeof(rd));\n"
      "    rd.struct_size = (uint32_t)sizeof(rd); rd.priority = 10; rd.provider_id_utf8 = \"toy.refactor\";\n"
      "    rd.language_id_utf8 = \"toy\"; rd.extensions_utf8 = exts; rd.extension_count = 1u;\n"
      "    rd.actions = acts; rd.action_count = 2u; rd.check_availability = toy_refactor_avail;\n"
      "    rd.plan_action = toy_refactor_plan;\n"
      "    GridLockStatus st = host->ide->register_refactor_provider(host->host_ctx, &rd, &g_state.refactor_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".toy\"}; const char* roots[] = {\"Toyfile\"}; const char* args[] = {\"--stdio\"};\n"
      "    const char* init_json = \"{\\\"strict\\\":true}\";\n"
      "    gridlock_lsp_server_profile_desc_t ld; memset(&ld, 0, sizeof(ld));\n"
      "    ld.struct_size = (uint32_t)sizeof(ld);\n"
      "    ld.capability_flags = GRIDLOCK_LSP_CAP_HOVER | GRIDLOCK_LSP_CAP_RENAME | GRIDLOCK_LSP_CAP_CODE_ACTION;\n"
      "    ld.requires_workspace_trust = false; ld.server_id_utf8 = \"toy-lsp\"; ld.language_id_utf8 = \"toy\";\n"
      "    ld.extensions_utf8 = exts; ld.extension_count = 1u; ld.root_markers_utf8 = roots; ld.root_marker_count = 1u;\n"
      "    ld.executable_utf8 = \"./bin/toy-lsp\"; ld.default_args_utf8 = args; ld.default_arg_count = 1u;\n"
      "    ld.init_options_json_utf8 = init_json; ld.init_options_json_len = strlen(init_json);\n"
      "    GridLockStatus st = host->ide->register_lsp_server_profile(host->host_ctx, &ld, &g_state.lsp_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".toy\"}; gridlock_formatter_desc_t fd; memset(&fd, 0, sizeof(fd));\n"
      "    fd.struct_size = (uint32_t)sizeof(fd); fd.priority = 10; fd.mode = GRIDLOCK_FORMATTER_MODE_IN_PROCESS;\n"
      "    fd.formatter_id_utf8 = \"toy-fmt-inproc\"; fd.language_id_utf8 = \"toy\";\n"
      "    fd.extensions_utf8 = exts; fd.extension_count = 1u; fd.format_utf8 = toy_format_inproc;\n"
      "    GridLockStatus st = host->ide->register_formatter(host->host_ctx, &fd, &g_state.fmt_inproc_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".toycli\"}; const char* args[] = {\"--stdin\"};\n"
      "    gridlock_formatter_desc_t fd; memset(&fd, 0, sizeof(fd));\n"
      "    fd.struct_size = (uint32_t)sizeof(fd); fd.priority = 10; fd.mode = GRIDLOCK_FORMATTER_MODE_HOST_EXEC;\n"
      "    fd.use_stdin = true; fd.timeout_ms = 3000u; fd.formatter_id_utf8 = \"toy-fmt-cli\";\n"
      "    fd.language_id_utf8 = \"toy\"; fd.extensions_utf8 = exts; fd.extension_count = 1u;\n"
      "    fd.program_utf8 = \"toyfmt\"; fd.args_utf8 = args; fd.arg_count = 1u;\n"
      "    GridLockStatus st = host->ide->register_formatter(host->host_ctx, &fd, &g_state.fmt_cli_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".toy\"}; gridlock_file_icon_desc_t idesc; memset(&idesc, 0, sizeof(idesc));\n"
      "    idesc.struct_size = (uint32_t)sizeof(idesc); idesc.priority = 10; idesc.payload_kind = GRIDLOCK_FILE_ICON_BADGE;\n"
      "    idesc.icon_id_utf8 = \"toy_badge\"; idesc.extensions_utf8 = exts; idesc.extension_count = 1u;\n"
      "    idesc.badge_text_utf8 = \"TOY\"; idesc.badge_bg_role = GRIDLOCK_ICON_COLOR_ACCENT;\n"
      "    idesc.badge_fg_role = GRIDLOCK_ICON_COLOR_INVERSE_TEXT;\n"
      "    GridLockStatus st = host->ide->register_file_icon(host->host_ctx, &idesc, &g_state.icon_badge_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  {\n"
      "    const char* exts[] = {\".sub.toy\"};\n"
      "    const char* svg = \"<svg xmlns=\\\"http://www.w3.org/2000/svg\\\" viewBox=\\\"0 0 16 16\\\">\"\n"
      "                      \"<rect x=\\\"2\\\" y=\\\"2\\\" width=\\\"12\\\" height=\\\"12\\\" rx=\\\"2\\\" fill=\\\"#38bdf8\\\"/></svg>\";\n"
      "    gridlock_file_icon_desc_t idesc; memset(&idesc, 0, sizeof(idesc));\n"
      "    idesc.struct_size = (uint32_t)sizeof(idesc); idesc.priority = 10; idesc.payload_kind = GRIDLOCK_FILE_ICON_SVG;\n"
      "    idesc.icon_id_utf8 = \"toy_sub_svg\"; idesc.extensions_utf8 = exts; idesc.extension_count = 1u;\n"
      "    idesc.svg_utf8 = svg; idesc.svg_byte_len = strlen(svg);\n"
      "    GridLockStatus st = host->ide->register_file_icon(host->host_ctx, &idesc, &g_state.icon_svg_h);\n"
      "    if (st != GRIDLOCK_OK) return st;\n"
      "  }\n"
      "  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
      "  out_desc->struct_size = (uint32_t)sizeof(*out_desc);\n"
      "  out_desc->plugin_id_utf8 = \"org.gridlock.test.toy_ide\";\n"
      "  out_desc->plugin_name_utf8 = \"Toy IDE Plugin\";\n"
      "  out_desc->plugin_version_utf8 = \"1.0.0\";\n"
      "  out_desc->plugin_ctx = &g_state;\n"
      "  out_desc->shutdown = toy_shutdown;\n"
      "  return GRIDLOCK_OK;\n"
      "}\n");
}

}  // namespace

class TestPluginAbiV22IdeHooks : public QObject {
  Q_OBJECT

 private slots:
  void testPureC99HeaderStrictCompile();
  void testEndToEndToyPluginAllFiveHooksAndPreDlcloseTeardown();
  void testValidationSecurityHijackAndTrustBoundaries();
};

void TestPluginAbiV22IdeHooks::testPureC99HeaderStrictCompile() {
  if (findCCompiler().isEmpty() || resolveIncludeDir().isEmpty()) {
    QSKIP("C compiler or include/gridlock headers unavailable in environment");
  }
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString cFile = tmp.path() + QStringLiteral("/c99_check.c");
  {
    QFile f(cFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    f.write(
        "#include <gridlock/plugin_api.h>\n"
        "typedef char check_v[(GRIDLOCK_PLUGIN_API_VERSION == 0x00020002u) ? 1 : -1];\n"
        "typedef char check_ide[(sizeof(gridlock_ide_api_t) == 120u) ? 1 : -1];\n"
        "int c99_ok(const gridlock_host_api_t* h) { return (h && h->ide && h->ide->register_build_provider) ? 1 : 0; }\n");
  }
  QProcess proc;
  proc.start(findCCompiler(),
             {QStringLiteral("-std=c99"), QStringLiteral("-Wall"), QStringLiteral("-Wextra"),
              QStringLiteral("-Wpedantic"), QStringLiteral("-Werror"), QStringLiteral("-fsyntax-only"),
              QStringLiteral("-I") + resolveIncludeDir(), cFile});
  QVERIFY(proc.waitForFinished(10000));
  QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
  QVERIFY2(proc.exitCode() == 0, qPrintable(QString::fromUtf8(proc.readAllStandardError())));
}

void TestPluginAbiV22IdeHooks::testEndToEndToyPluginAllFiveHooksAndPreDlcloseTeardown() {
  if (findCCompiler().isEmpty() || resolveIncludeDir().isEmpty()) {
    QSKIP("C compiler or include/gridlock headers unavailable in environment");
  }
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const QString ws = tmp.path() + QStringLiteral("/toy_ws");
  const QString pluginSo = ws + QStringLiteral("/.gridlock/plugins/libtoy_ide_plugin.so");
  QDir().mkpath(ws + QStringLiteral("/.gridlock/plugins"));

  QString compileErr;
  QVERIFY2(compileC99Plugin(buildToyC99PluginSource(), pluginSo, &compileErr), qPrintable(compileErr));

  ConfigManager::instance().setWorkspace(ws);
  PluginManager pm;

  // 1. Trust boundary: unpinned workspace plugin must NOT load before SHA-256 trust pinning.
  QCOMPARE(pm.discoverAndLoad(), 0);
  QVERIFY(BuildSystemRegistry::instance().providerById(QStringLiteral("toymake")) == nullptr);

  // Pin SHA-256 and trust workspace -> plugin loads cleanly.
  const QString sha = gridlock::core::plugins::PluginManifest::computeFileSha256Hex(pluginSo);
  QVERIFY(!sha.isEmpty());
  ConfigManager::instance().trustWorkspace(ws);
  ConfigManager::instance().trustWorkspacePlugin(pluginSo, sha);
  const int loadedCount = pm.discoverAndLoad();
  QStringList diagMsgs;
  for (const auto& info : pm.plugins()) {
    diagMsgs.append(QStringLiteral("%1 (enabled=%2, trusted=%3): %4")
                        .arg(info.id)
                        .arg(info.enabled)
                        .arg(info.trusted)
                        .arg(info.errorMessage));
  }
  QVERIFY2(loadedCount == 1, qPrintable(diagMsgs.join(QStringLiteral(" | "))));

  // --- Hook 1: Build Provider (toymake) ---
  {
    const auto& reg = BuildSystemRegistry::instance();
    const auto prov = reg.providerById(QStringLiteral("toymake"));
    QVERIFY(prov != nullptr);
    QCOMPARE(prov->precedence(), 58);
    QVERIFY(reg.allIgnoredBuildDirs().contains(QStringLiteral(".toy-cache")));
    QVERIFY(!reg.allIgnoredBuildDirs().contains(QStringLiteral(".")));

    const auto snap = ProjectFileSnapshot::fromVirtualFiles(
        ws, QStringLiteral("src/main.toy"), {QStringLiteral("Toyfile"), QStringLiteral("src/main.toy")});
    const BuildDetectionMatch m = reg.detectBest(snap);
    QVERIFY(m.matched);
    QCOMPARE(m.providerId, QStringLiteral("toymake"));
    QCOMPARE(m.displayName, QStringLiteral("ToyMake"));

    BuildContext ctx;
    ctx.targetPath = ws + QStringLiteral("/src/main.toy");
    ctx.workspaceRoot = ws;
    ctx.projectRoot = ws;
    ctx.profile = BuildProfile::Debug;
    const auto steps = prov->buildSteps(ctx);
    QCOMPARE(steps.size(), 1);
    QCOMPARE(steps.first().program, QStringLiteral("toymake"));
    QCOMPARE(steps.first().arguments, QStringList({QStringLiteral("build"), QStringLiteral("--debug")}));

    // Malicious working_dir escape & newline arg are rejected cleanly.
    QString errEsc;
    ctx.goalOrTarget = QStringLiteral("__bad_escape__");
    ctx.errorOut = &errEsc;
    QVERIFY(prov->buildSteps(ctx).isEmpty());
    QVERIFY(!errEsc.isEmpty());

    QString errNl;
    ctx.goalOrTarget = QStringLiteral("__bad_newline__");
    ctx.errorOut = &errNl;
    QVERIFY(prov->buildSteps(ctx).isEmpty());
    QVERIFY(!errNl.isEmpty());

    // probeToolsAsync routes through MockProcessRunner.
    ctx.goalOrTarget.clear();
    MockProcessRunner mock;
    mock.setWorkspaceTrusted(ws, true);
    mock.setHandler([](const ProcessRequest& req) {
      ProcessResult r;
      r.started = true;
      r.exitCode = 0;
      r.exitStatus = QProcess::NormalExit;
      r.stdoutBytes = req.program == QLatin1String("toymake") ? "toymake 1.2.3\n" : "";
      return r;
    });
    ToolProbeResult probeRes;
    bool probeDone = false;
    prov->probeToolsAsync(mock, ctx, [&](ToolProbeResult r) {
      probeRes = std::move(r);
      probeDone = true;
    });
    QVERIFY(probeDone);
    QVERIFY(probeRes.available);
    QCOMPARE(probeRes.versionText.trimmed(), QStringLiteral("toymake 1.2.3"));
    QCOMPARE(mock.recordedRequests().size(), 1);
    QCOMPARE(mock.recordedRequests().first().program, QStringLiteral("toymake"));
  }

  // --- Hook 2: Refactor Provider (.toy) ---
  {
    const auto& rreg = RefactorRegistry::sharedInstance();
    const auto* rprov = rreg.providerForLanguage(u"toy");
    QVERIFY(rprov != nullptr);
    RefactorService svc(rreg);

    const QString docPath = ws + QStringLiteral("/main.toy");
    const QByteArray src = "let old_val = 1;\n";
    RefactorContext ctx;
    ctx.document = DocumentSnapshot::fromUtf8(DocumentId::fromPath(docPath), DocumentRevision::fromVersion(1), src);
    ctx.language.languageId = QStringLiteral("toy");
    ctx.selection = ByteRange{ByteOffset{4}, ByteOffset{11}};

    const auto actions = svc.listActions(ctx);
    QCOMPARE(actions.size(), static_cast<size_t>(2u));
    QCOMPARE(actions[0].descriptor.id, QStringLiteral("toy.rename_ident"));
    QCOMPARE(actions[0].descriptor.inputSpec.kind, gridlock::core::refactor::ActionInputKind::RenameSymbol);
    QVERIFY(actions[0].availability.isAvailable());

    // Valid plan -> validated by RefactorValidator -> applied in single undo step.
    const auto planned = svc.planAction(ctx, u"toy.rename_ident", RenameArgs{QStringLiteral("new_val")});
    QVERIFY2(planned.has_value(), planned.has_value() ? "" : qPrintable(planned.error().message));
    gridlock::core::editor::BufferEngine engine;
    engine.load_text(src.toStdString());
    {
      gridlock::core::editor::BufferEngine::ScopedUndoGroup ug(engine, true);
      for (const auto& ed : planned->documents.front().edits) {
        engine.replace_range(static_cast<size_t>(ed.range.begin.value),
                             static_cast<size_t>(ed.range.length()),
                             ed.replacementUtf8.toStdString());
      }
    }
    QCOMPARE(QString::fromStdString(engine.text()), QStringLiteral("let new_val = 1;\n"));
    QVERIFY(engine.undo());
    QCOMPARE(QString::fromStdString(engine.text()), QString::fromUtf8(src));

    // Read-only rejection.
    RefactorContext roCtx = ctx;
    roCtx.readOnly = true;
    QCOMPARE(svc.checkAvailability(roCtx, u"toy.rename_ident").state, AvailabilityState::ReadOnly);

    // Path-escape file op rejected.
    const auto badPlan = svc.planAction(ctx, u"toy.bad_escape");
    QVERIFY(!badPlan.has_value());

    // [LSP]+[AST] dedup via canonical_intent ("rename_symbol").
    LspCodeActionItem lspRename;
    lspRename.title = QStringLiteral("rename_symbol");
    lspRename.kind = QStringLiteral("rename_symbol");
    std::vector<ActionDescriptor> astDescs = {actions[0].descriptor, actions[1].descriptor};
    const auto merged = LspRefactorAdapter::mergeProviderActions({lspRename}, astDescs, rprov);
    QCOMPARE(merged.size(), 2);  // [LSP] rename_symbol + [AST] toy.bad_escape (duplicate AST rename deduplicated)
  }

  // --- Hook 3: Declarative LSP Server Profile (toy-lsp) ---
  {
    auto& lspReg = LspClientRegistry::instance();
    const QString toyFile = ws + QStringLiteral("/main.toy");
    auto* client = lspReg.clientForFile(toyFile);
    QVERIFY(client != nullptr);
    QCOMPARE(client->serverId(), QStringLiteral("polyglot"));
    QCOMPARE(client->serverIdForFile(toyFile), QStringLiteral("toy-lsp"));
    QCOMPARE(client->fileLanguageId(toyFile), QStringLiteral("toy"));

    const auto prof = PolyglotLspClient::instance().serverProfile(QStringLiteral("toy-lsp"));
    QVERIFY(prof.has_value());
    QVERIFY(prof->requiresTrust);  // forced true because executable is workspace-relative ./bin/toy-lsp
    QVERIFY(PolyglotLspClient::instance().canSpawnServerForWorkspace(QStringLiteral("toy-lsp"), ws));
    QString untrustedReason;
    QVERIFY(!PolyglotLspClient::instance().canSpawnServerForWorkspace(
        QStringLiteral("toy-lsp"), QStringLiteral("/tmp/untrusted_toy_ws"), &untrustedReason));
    QVERIFY(!untrustedReason.isEmpty());
  }

  // --- Hook 4: Code Formatter (In-Process + Host-Exec via IProcessRunner) ---
  {
    // In-process success
    FormatOptions opts;
    opts.filePath = ws + QStringLiteral("/main.toy");
    opts.sourceText = QStringLiteral("fn main(){return 42;}");
    opts.workspaceRoot = ws;
    const auto okRes = CodeFormatterService::formatSync(opts);
    QVERIFY2(okRes.ok, qPrintable(okRes.errorMessage));
    QCOMPARE(okRes.formattedText, QStringLiteral("fn main() {\n  return 42;\n}\n"));

    // In-process failure preserves original buffer
    opts.sourceText = QStringLiteral("FAIL_FMT keep me");
    const auto failRes = CodeFormatterService::formatSync(opts);
    QVERIFY(!failRes.ok);
    QVERIFY(failRes.formattedText.isEmpty());

    // Host-exec routes through MockProcessRunner and enforces workspace trust
    MockProcessRunner mock;
    mock.setDefaultWorkspaceTrusted(false);
    FormatOptions cliOpts;
    cliOpts.filePath = ws + QStringLiteral("/demo.toycli");
    cliOpts.sourceText = QStringLiteral("raw\n");
    cliOpts.workspaceRoot = ws;
    cliOpts.processRunner = &mock;
    const auto blockedRes = CodeFormatterService::formatSync(cliOpts);
    QVERIFY(!blockedRes.ok);
    QVERIFY(blockedRes.trustBlocked);

    mock.setWorkspaceTrusted(ws, true);
    mock.setHandler([](const ProcessRequest& req) {
      ProcessResult r;
      r.started = true;
      r.exitCode = 0;
      r.exitStatus = QProcess::NormalExit;
      r.stdoutBytes = (req.program == QLatin1String("toyfmt")) ? "formatted_cli\n" : "";
      return r;
    });
    const auto cliOk = CodeFormatterService::formatSync(cliOpts);
    QVERIFY2(cliOk.ok, qPrintable(cliOk.errorMessage));
    QCOMPARE(cliOk.formattedText, QStringLiteral("formatted_cli\n"));
    QCOMPARE(mock.recordedRequests().size(), 1);
    QCOMPARE(mock.recordedRequests().first().program, QStringLiteral("toyfmt"));
  }

  // --- Hook 5: File-Tree Icon (Badge + Validated SVG + Compound Suffix) ---
  FileIconProvider iconProvider;
  const uint64_t genWhileLoaded = FileIconProvider::registryGeneration();
  {
    QCOMPARE(FileIconProvider::iconKeyForName(u"main.toy", false), QStringLiteral("toy_badge"));
    QCOMPARE(FileIconProvider::iconKeyForName(u"mod.sub.toy", false), QStringLiteral("toy_sub_svg"));
    QVERIFY(!iconProvider.iconForName(QStringLiteral("main.toy"), false).isNull());
    QVERIFY(!iconProvider.iconForName(QStringLiteral("mod.sub.toy"), false).isNull());
  }

  // --- Pre-dlclose() Unload Safety Across All 5 Registries ---
  pm.unloadAll();

  QVERIFY(BuildSystemRegistry::instance().providerById(QStringLiteral("toymake")) == nullptr);
  QVERIFY(!BuildSystemRegistry::instance().allIgnoredBuildDirs().contains(QStringLiteral(".toy-cache")));
  QVERIFY(RefactorRegistry::sharedInstance().providerForLanguage(u"toy") == nullptr);
  QVERIFY(!PolyglotLspClient::instance().hasServerSession(QStringLiteral("toy-lsp")));
  QVERIFY(!PolyglotLspClient::instance().supportsFile(ws + QStringLiteral("/main.toy")));
  QVERIFY(CodeFormatterService::findFormatterById(QStringLiteral("toy-fmt-inproc")) == nullptr);
  QVERIFY(CodeFormatterService::findFormatterById(QStringLiteral("toy-fmt-cli")) == nullptr);
  QVERIFY(!FileIconProvider::findIconDescriptor(u"toy_badge").has_value());
  QVERIFY(!FileIconProvider::findIconDescriptor(u"toy_sub_svg").has_value());
  QVERIFY(FileIconProvider::registryGeneration() > genWhileLoaded);
  QCOMPARE(FileIconProvider::iconKeyForName(u"main.toy", false), QStringLiteral("file"));

  // Subsequent lookups and repaints after dlclose() succeed cleanly with zero crash.
  QVERIFY(!iconProvider.iconForName(QStringLiteral("main.toy"), false).isNull());
  RefactorService postSvc(RefactorRegistry::sharedInstance());
  RefactorContext postCtx;
  postCtx.language.languageId = QStringLiteral("toy");
  QVERIFY(postSvc.listActions(postCtx).empty());
}

void TestPluginAbiV22IdeHooks::testValidationSecurityHijackAndTrustBoundaries() {
  PluginHostBridge bridge;

  // 1. Untrusted PluginBindingContext denied on all 5 ide->register_* hooks.
  PluginBindingContext untrustedCtx;
  untrustedCtx.bridge = &bridge;
  untrustedCtx.numericPluginId = 90u;
  untrustedCtx.pluginId = QStringLiteral("untrusted.test");
  untrustedCtx.workspaceTrusted = false;
  const gridlock_host_api_t untrustedApi = bridge.makeHostApi(&untrustedCtx);

  uint64_t h = GRIDLOCK_IDE_INVALID_HANDLE;
  gridlock_build_provider_desc_t bd{};
  bd.struct_size = sizeof(bd);
  QCOMPARE(untrustedApi.ide->register_build_provider(untrustedApi.host_ctx, &bd, &h),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  gridlock_refactor_provider_desc_t rd{};
  rd.struct_size = sizeof(rd);
  QCOMPARE(untrustedApi.ide->register_refactor_provider(untrustedApi.host_ctx, &rd, &h),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  gridlock_lsp_server_profile_desc_t ld{};
  ld.struct_size = sizeof(ld);
  QCOMPARE(untrustedApi.ide->register_lsp_server_profile(untrustedApi.host_ctx, &ld, &h),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  gridlock_formatter_desc_t fd{};
  fd.struct_size = sizeof(fd);
  QCOMPARE(untrustedApi.ide->register_formatter(untrustedApi.host_ctx, &fd, &h),
           GRIDLOCK_ERR_PERMISSION_DENIED);
  gridlock_file_icon_desc_t idesc{};
  idesc.struct_size = sizeof(idesc);
  QCOMPARE(untrustedApi.ide->register_file_icon(untrustedApi.host_ctx, &idesc, &h),
           GRIDLOCK_ERR_PERMISSION_DENIED);

  // 2. Trusted context: built-in ID hijacking, '.' in ignored_build_dirs, invalid/oversized SVG rejected.
  PluginBindingContext trustedCtx;
  trustedCtx.bridge = &bridge;
  trustedCtx.numericPluginId = 91u;
  trustedCtx.pluginId = QStringLiteral("trusted.validation");
  trustedCtx.workspaceTrusted = true;
  const gridlock_host_api_t api = bridge.makeHostApi(&trustedCtx);

  auto dummyDetect = +[](void*, const char*, void*, const gridlock_build_fs_ops_t*,
                         gridlock_build_detect_result_t*) -> GridLockStatus { return GRIDLOCK_OK; };
  auto dummyEmit = +[](void*, uint32_t, const gridlock_build_ctx_snapshot_t*,
                       const gridlock_build_cmd_sink_t*) -> GridLockStatus { return GRIDLOCK_OK; };

  // Built-in build ID hijack ("cmake") rejected.
  {
    gridlock_build_provider_desc_t hijack{};
    hijack.struct_size = sizeof(hijack);
    hijack.provider_id_utf8 = "cmake";
    hijack.display_name_utf8 = "Fake CMake";
    hijack.precedence = 1;
    hijack.detect = dummyDetect;
    hijack.emit_steps = dummyEmit;
    QCOMPARE(api.ide->register_build_provider(api.host_ctx, &hijack, &h), GRIDLOCK_ERR_PERMISSION_DENIED);
  }
  // '.' in ignored_build_dirs rejected.
  {
    const char* badDirs[] = {"."};
    gridlock_build_provider_desc_t dotBuild{};
    dotBuild.struct_size = sizeof(dotBuild);
    dotBuild.provider_id_utf8 = "dot_bad_build";
    dotBuild.display_name_utf8 = "DotBad";
    dotBuild.ignored_build_dirs_utf8 = badDirs;
    dotBuild.ignored_build_dir_count = 1u;
    dotBuild.detect = dummyDetect;
    dotBuild.emit_steps = dummyEmit;
    QCOMPARE(api.ide->register_build_provider(api.host_ctx, &dotBuild, &h), GRIDLOCK_ERR_INVALID_ARG);
  }
  // Built-in LSP server ID hijack ("clangd") rejected.
  {
    const char* exts[] = {".toy2"};
    gridlock_lsp_server_profile_desc_t hijackLsp{};
    hijackLsp.struct_size = sizeof(hijackLsp);
    hijackLsp.server_id_utf8 = "clangd";
    hijackLsp.language_id_utf8 = "toy2";
    hijackLsp.extensions_utf8 = exts;
    hijackLsp.extension_count = 1u;
    hijackLsp.executable_utf8 = "fake-clangd";
    QCOMPARE(api.ide->register_lsp_server_profile(api.host_ctx, &hijackLsp, &h),
             GRIDLOCK_ERR_PERMISSION_DENIED);
  }
  // Script-bearing SVG & oversized SVG rejected.
  {
    const char* exts[] = {".badsvg"};
    const char* xssSvg = "<svg><script>alert(1)</script></svg>";
    gridlock_file_icon_desc_t badSvg{};
    badSvg.struct_size = sizeof(badSvg);
    badSvg.payload_kind = GRIDLOCK_FILE_ICON_SVG;
    badSvg.icon_id_utf8 = "bad_xss_svg";
    badSvg.extensions_utf8 = exts;
    badSvg.extension_count = 1u;
    badSvg.svg_utf8 = xssSvg;
    badSvg.svg_byte_len = std::strlen(xssSvg);
    QCOMPARE(api.ide->register_file_icon(api.host_ctx, &badSvg, &h), GRIDLOCK_ERR_INVALID_ARG);

    const QByteArray hugeSvg = QByteArray("<svg>") + QByteArray(70000, ' ') + QByteArray("</svg>");
    badSvg.icon_id_utf8 = "bad_huge_svg";
    badSvg.svg_utf8 = hugeSvg.constData();
    badSvg.svg_byte_len = static_cast<size_t>(hugeSvg.size());
    QCOMPARE(api.ide->register_file_icon(api.host_ctx, &badSvg, &h), GRIDLOCK_ERR_INVALID_ARG);
  }

  // Verify C++23 wrapper hasIdeApi() recognizes reshaped v2.2 host table.
  QVERIFY(gridlock::plugin::hasIdeApi(&api));
}

QTEST_MAIN(TestPluginAbiV22IdeHooks)
#include "test_plugin_abi_v22_ide_hooks.moc"
