/**
 * @file PluginIdeBuildAndRefactorAdapters.cpp
 * @brief Host C++ adapters wrapping pure-C99 ABI v2.2 build-system and refactor provider
 *        descriptors onto `IBuildSystemProvider` and `ILanguageRefactorProvider`.
 */

#include "PluginIdeProviderRegistry.hpp"
#include "../../managers/ConfigManager.hpp"
#include "../../project/BuildProfileManager.hpp"
#include "../../project/providers/NativeBuildProviderHelpers.hpp"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>

namespace gridlock::core::plugins::ide_detail {

namespace {

QString safeUtf8String(const char* raw, size_t maxBytes = 65536u) {
  if (!raw) return {};
  const size_t len = strnlen(raw, maxBytes);
  return QString::fromUtf8(raw, static_cast<qsizetype>(len));
}

QStringList copyBoundedStrings(const char* const* arr, size_t count, size_t maxCount, bool* okOut = nullptr) {
  if (okOut) *okOut = true;
  if (count > maxCount || (count > 0u && !arr)) {
    if (okOut) *okOut = false;
    return {};
  }
  QStringList out;
  out.reserve(static_cast<qsizetype>(count));
  for (size_t i = 0u; i < count; ++i) {
    if (!arr[i]) {
      if (okOut) *okOut = false;
      return {};
    }
    const QString s = safeUtf8String(arr[i], 1024u).trimmed();
    if (s.isEmpty() || hasUnsafeControlBytes(s)) {
      if (okOut) *okOut = false;
      return {};
    }
    if (!out.contains(s)) out.append(s);
  }
  return out;
}

bool isWithinRoot(const QString& candidate, const QString& canonRoot) {
  if (candidate.isEmpty() || canonRoot.isEmpty()) return false;
  const QString cleanCand = QDir::cleanPath(candidate);
  const QString cleanRoot = QDir::cleanPath(canonRoot);
  if (cleanCand == cleanRoot) return true;
  if (cleanRoot == QLatin1String("/")) return cleanCand.startsWith(QLatin1Char('/'));
  return cleanCand.startsWith(cleanRoot + QLatin1Char('/'));
}

uint32_t toCProfile(BuildProfile p) noexcept {
  switch (p) {
    case BuildProfile::Release: return GRIDLOCK_BUILD_PROFILE_RELEASE;
    case BuildProfile::RelWithDebInfo: return GRIDLOCK_BUILD_PROFILE_RELWITHDEBINFO;
    case BuildProfile::Sanitizers: return GRIDLOCK_BUILD_PROFILE_SANITIZERS;
    case BuildProfile::FpTrap: return GRIDLOCK_BUILD_PROFILE_FP_TRAP;
    case BuildProfile::Debug:
    default: return GRIDLOCK_BUILD_PROFILE_DEBUG;
  }
}

bool isDisallowedShellCommand(const QString& program, const QStringList& args) {
  const QString base = QFileInfo(program.trimmed()).fileName().toLower();
  if (base == QLatin1String("sh") || base == QLatin1String("bash") || base == QLatin1String("zsh") ||
      base == QLatin1String("dash") || base == QLatin1String("cmd") || base == QLatin1String("cmd.exe")) {
    for (const QString& a : args) {
      if (a == QLatin1String("-c") || a == QLatin1String("-lc") || a == QLatin1String("/c")) {
        return true;
      }
    }
  }
  return false;
}

// --- Hook 1: BuildSystemProvider adapter ---

class PluginBuildSystemProvider final : public IBuildSystemProvider {
 public:
  struct Config {
    QString id;
    QString displayName;
    int32_t precedence = 100;
    bool supportsReconfigure = false;
    bool isProjectBuildSystem = true;
    QStringList manifestMarkers;
    QStringList ignoredBuildDirs;
    QStringList outputBinaryDirs;
    QStringList compileCommandsDirs;
    void* userData = nullptr;
    gridlock_build_detect_fn_t detectFn = nullptr;
    gridlock_build_resolve_root_fn_t resolveRootFn = nullptr;
    gridlock_build_emit_steps_fn_t emitStepsFn = nullptr;
    gridlock_build_probe_tools_fn_t probeToolsFn = nullptr;
  };

  explicit PluginBuildSystemProvider(Config cfg) : m_cfg(std::move(cfg)) {}

  QString id() const override { return m_cfg.id; }
  QString displayName() const override { return m_cfg.displayName; }
  BuildToolKind legacyToolKind() const override { return BuildToolKind::Custom; }
  int precedence() const override { return m_cfg.precedence; }
  QStringList manifestMarkers() const override { return m_cfg.manifestMarkers; }
  QStringList ignoredBuildDirs() const override { return m_cfg.ignoredBuildDirs; }
  QStringList outputBinaryDirs() const override { return m_cfg.outputBinaryDirs; }
  QStringList compileCommandsDirs() const override { return m_cfg.compileCommandsDirs; }
  bool requiresWorkspaceTrust() const override { return true; }
  bool supportsReconfigure() const override { return m_cfg.supportsReconfigure; }
  bool isProjectBuildSystem() const override { return m_cfg.isProjectBuildSystem; }

  static gridlock_build_fs_ops_t makeFsOps() noexcept {
    gridlock_build_fs_ops_t ops{};
    ops.struct_size = static_cast<uint32_t>(sizeof(ops));
    ops.file_exists = +[](void* ctx, const char* path) -> bool {
      if (!ctx || !path) return false;
      return static_cast<const ProjectFileSnapshot*>(ctx)->isFile(safeUtf8String(path, 4096u));
    };
    ops.dir_exists = +[](void* ctx, const char* path) -> bool {
      if (!ctx || !path) return false;
      return static_cast<const ProjectFileSnapshot*>(ctx)->isDir(safeUtf8String(path, 4096u));
    };
    ops.dir_has_file = +[](void* ctx, const char* dir, const char* file) -> bool {
      if (!ctx || !dir || !file) return false;
      return static_cast<const ProjectFileSnapshot*>(ctx)->dirHasFile(
          safeUtf8String(dir, 4096u), safeUtf8String(file, 1024u));
    };
    ops.read_file_prefix = +[](void* ctx, const char* path, char* outBuf, size_t cap,
                               size_t* outLen) -> GridLockStatus {
      if (!ctx || !path) return GRIDLOCK_ERR_INVALID_ARG;
      const QByteArray text =
          static_cast<const ProjectFileSnapshot*>(ctx)->readHeadText(safeUtf8String(path, 4096u), 65536).toUtf8();
      if (outLen) *outLen = static_cast<size_t>(text.size());
      if (!outBuf || cap == 0u) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
      if (cap < static_cast<size_t>(text.size()) + 1u) return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
      if (!text.isEmpty()) std::memcpy(outBuf, text.constData(), static_cast<size_t>(text.size()));
      outBuf[text.size()] = '\0';
      return GRIDLOCK_OK;
    };
    return ops;
  }

  BuildDetectionMatch detect(const QString& dir, const ProjectFileSnapshot& snapshot) const override {
    BuildDetectionMatch m;
    if (!m_cfg.detectFn) return m;
    const QByteArray dirUtf8 = snapshot.normalizePath(dir).toUtf8();
    const gridlock_build_fs_ops_t ops = makeFsOps();
    gridlock_build_detect_result_t res{};
    res.struct_size = static_cast<uint32_t>(sizeof(res));
    GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
    try {
      st = m_cfg.detectFn(m_cfg.userData, dirUtf8.constData(),
                          const_cast<ProjectFileSnapshot*>(&snapshot), &ops, &res);
    } catch (...) {
      return {};
    }
    if (st != GRIDLOCK_OK || !res.matched) return {};
    m.matched = true;
    m.providerId = m_cfg.id;
    m.displayName = m_cfg.displayName;
    m.toolKind = BuildToolKind::Custom;
    m.projectRoot = snapshot.normalizePath(dir);
    const QString manifestName = safeUtf8String(res.manifest_name_utf8, 512u).trimmed();
    m.manifestPath = manifestName.isEmpty()
                         ? m.projectRoot
                         : QDir::cleanPath(m.projectRoot + QLatin1Char('/') + manifestName);
    m.precedence = m_cfg.precedence;
    m.isFallback = res.is_fallback;
    return m;
  }

  QString resolveRoot(const QString& startPath, const ProjectFileSnapshot& snapshot) const override {
    if (!m_cfg.resolveRootFn) return IBuildSystemProvider::resolveRoot(startPath, snapshot);
    QString capturedRoot;
    gridlock_utf8_sink_t sink{};
    sink.struct_size = static_cast<uint32_t>(sizeof(sink));
    sink.sink_ctx = &capturedRoot;
    sink.set_utf8 = +[](void* sc, const char* utf8, size_t len) -> GridLockStatus {
      if (!sc || !utf8 || len > 4096u) return GRIDLOCK_ERR_INVALID_ARG;
      const QString val = QString::fromUtf8(utf8, static_cast<qsizetype>(len)).trimmed();
      if (hasUnsafeControlBytes(val)) return GRIDLOCK_ERR_INVALID_ARG;
      *static_cast<QString*>(sc) = val;
      return GRIDLOCK_OK;
    };
    const QByteArray startUtf8 = snapshot.normalizePath(startPath).toUtf8();
    const gridlock_build_fs_ops_t ops = makeFsOps();
    try {
      if (m_cfg.resolveRootFn(m_cfg.userData, startUtf8.constData(),
                              const_cast<ProjectFileSnapshot*>(&snapshot), &ops, &sink) == GRIDLOCK_OK &&
          !capturedRoot.isEmpty()) {
        return snapshot.normalizePath(capturedRoot);
      }
    } catch (...) {
    }
    return IBuildSystemProvider::resolveRoot(startPath, snapshot);
  }

  QVector<BuildCommandSpec> emitActionSteps(uint32_t actionKind, const BuildContext& ctx) const {
    if (!m_cfg.emitStepsFn) return {};
    const QString trustRoot = core::detail::trustRootForContext(ctx);
    if (!BuildProfileManager::checkWorkspaceTrust(trustRoot, ctx.errorOut)) return {};
    const QString root = core::detail::effectiveRootForContext(ctx);

    const QByteArray targetUtf8 = ctx.targetPath.toUtf8();
    const QByteArray wsUtf8 = trustRoot.toUtf8();
    const QByteArray projUtf8 = root.toUtf8();
    const QByteArray bdirUtf8 = ctx.configuredBuildDir.toUtf8();
    const QByteArray goalUtf8 = ctx.goalOrTarget.toUtf8();

    gridlock_build_ctx_snapshot_t snap{};
    snap.struct_size = static_cast<uint32_t>(sizeof(snap));
    snap.profile = toCProfile(ctx.profile);
    snap.reconfigure = ctx.reconfigure;
    snap.target_path_utf8 = targetUtf8.constData();
    snap.workspace_root_utf8 = wsUtf8.constData();
    snap.project_root_utf8 = projUtf8.constData();
    snap.configured_build_dir_utf8 = bdirUtf8.constData();
    snap.goal_or_target_utf8 = goalUtf8.constData();

    struct SinkState {
      QString providerId;
      QString trustRoot;
      QString projectRoot;
      QVector<BuildCommandSpec> steps;
      QString error;
    } state{m_cfg.id, trustRoot, root, {}, {}};

    gridlock_build_cmd_sink_t sink{};
    sink.struct_size = static_cast<uint32_t>(sizeof(sink));
    sink.sink_ctx = &state;
    sink.emit_command = +[](void* sc, const gridlock_build_cmd_t* cmd) -> GridLockStatus {
      auto* st = static_cast<SinkState*>(sc);
      if (!st || !cmd || cmd->struct_size < sizeof(gridlock_build_cmd_t)) return GRIDLOCK_ERR_INVALID_ARG;
      if (st->steps.size() >= static_cast<qsizetype>(GRIDLOCK_IDE_MAX_BUILD_STEPS_PER_ACTION)) {
        st->error = QStringLiteral("Plugin build provider exceeded max commands per action.");
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      if (!cmd->program_utf8) {
        st->error = QStringLiteral("Plugin build command program must not be null.");
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      const QString program = QString::fromUtf8(cmd->program_utf8);
      if (program.trimmed().isEmpty() || hasUnsafeControlBytes(program)) {
        st->error = QStringLiteral("Plugin build command program is empty or contains control bytes.");
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      if (cmd->arg_count > GRIDLOCK_IDE_MAX_ARGS_PER_COMMAND ||
          (cmd->arg_count > 0u && !cmd->args_utf8)) {
        st->error = QStringLiteral("Plugin build command argument list is invalid.");
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      QStringList args;
      args.reserve(static_cast<qsizetype>(cmd->arg_count));
      for (size_t i = 0u; i < cmd->arg_count; ++i) {
        if (!cmd->args_utf8[i]) {
          st->error = QStringLiteral("Plugin build command contains null argument.");
          return GRIDLOCK_ERR_INVALID_ARG;
        }
        const QString a = QString::fromUtf8(cmd->args_utf8[i]);
        if (hasUnsafeControlBytes(a)) {
          st->error = QStringLiteral("Plugin build command argument contains NUL or newline bytes.");
          return GRIDLOCK_ERR_INVALID_ARG;
        }
        args.append(a);
      }
      if (isDisallowedShellCommand(program, args)) {
        st->error = QStringLiteral("Plugin build command must be structured argv-only (no /bin/sh -c).");
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
      QString workDir = st->projectRoot;
      if (cmd->working_dir_utf8 && cmd->working_dir_utf8[0] != '\0') {
        const QString rawWd = QString::fromUtf8(cmd->working_dir_utf8);
        if (!validateContainedWorkspacePath(rawWd, st->trustRoot, &workDir, &st->error)) {
          return GRIDLOCK_ERR_PERMISSION_DENIED;
        }
      }
      if (cmd->env_count > GRIDLOCK_IDE_MAX_ENV_VARS_PER_COMMAND ||
          (cmd->env_count > 0u && !cmd->env_kvs)) {
        st->error = QStringLiteral("Plugin build command environment list is invalid.");
        return GRIDLOCK_ERR_INVALID_ARG;
      }
      BuildCommandSpec spec = core::detail::makeNativeBuildSpec(
          BuildToolKind::Custom, st->providerId, program.trimmed(), args, workDir, workDir);
      for (size_t i = 0u; i < cmd->env_count; ++i) {
        if (!cmd->env_kvs[i].key_utf8 || !cmd->env_kvs[i].value_utf8) {
          st->error = QStringLiteral("Plugin build command env entry has null key/value.");
          return GRIDLOCK_ERR_INVALID_ARG;
        }
        const QString k = QString::fromUtf8(cmd->env_kvs[i].key_utf8).trimmed();
        const QString v = QString::fromUtf8(cmd->env_kvs[i].value_utf8);
        if (k.isEmpty() || hasUnsafeControlBytes(k) || hasUnsafeControlBytes(v)) {
          st->error = QStringLiteral("Plugin build command env entry contains invalid characters.");
          return GRIDLOCK_ERR_INVALID_ARG;
        }
        spec.environmentOverrides.insert(k, v);
      }
      st->steps.append(std::move(spec));
      return GRIDLOCK_OK;
    };

    GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
    try {
      st = m_cfg.emitStepsFn(m_cfg.userData, actionKind, &snap, &sink);
    } catch (...) {
      if (ctx.errorOut) *ctx.errorOut = QStringLiteral("Plugin build provider threw an exception.");
      return {};
    }
    if (st != GRIDLOCK_OK) {
      if (ctx.errorOut && ctx.errorOut->isEmpty()) {
        *ctx.errorOut = !state.error.isEmpty() ? state.error
                                               : QStringLiteral("Plugin build provider rejected step emission.");
      }
      return {};
    }
    return state.steps;
  }

  QVector<BuildCommandSpec> configureSteps(const BuildContext& ctx) const override {
    return emitActionSteps(GRIDLOCK_BUILD_ACTION_CONFIGURE, ctx);
  }
  QVector<BuildCommandSpec> buildSteps(const BuildContext& ctx) const override {
    return emitActionSteps(GRIDLOCK_BUILD_ACTION_BUILD, ctx);
  }
  QVector<BuildCommandSpec> cleanSteps(const BuildContext& ctx) const override {
    return emitActionSteps(GRIDLOCK_BUILD_ACTION_CLEAN, ctx);
  }
  QVector<BuildCommandSpec> testSteps(const BuildContext& ctx) const override {
    return emitActionSteps(GRIDLOCK_BUILD_ACTION_TEST, ctx);
  }

  std::shared_ptr<process::ProcessHandle> probeToolsAsync(
      process::IProcessRunner& runner,
      const BuildContext& ctx,
      std::function<void(ToolProbeResult)> onDone) const override {
    if (!m_cfg.probeToolsFn) {
      return IBuildSystemProvider::probeToolsAsync(runner, ctx, std::move(onDone));
    }
    const QString root = core::detail::effectiveRootForContext(ctx);
    const QString trustRoot = core::detail::trustRootForContext(ctx);
    const QByteArray targetUtf8 = ctx.targetPath.toUtf8();
    const QByteArray wsUtf8 = trustRoot.toUtf8();
    const QByteArray projUtf8 = root.toUtf8();
    const QByteArray bdirUtf8 = ctx.configuredBuildDir.toUtf8();
    const QByteArray goalUtf8 = ctx.goalOrTarget.toUtf8();

    gridlock_build_ctx_snapshot_t snap{};
    snap.struct_size = static_cast<uint32_t>(sizeof(snap));
    snap.profile = toCProfile(ctx.profile);
    snap.reconfigure = ctx.reconfigure;
    snap.target_path_utf8 = targetUtf8.constData();
    snap.workspace_root_utf8 = wsUtf8.constData();
    snap.project_root_utf8 = projUtf8.constData();
    snap.configured_build_dir_utf8 = bdirUtf8.constData();
    snap.goal_or_target_utf8 = goalUtf8.constData();

    struct RunnerBridge {
      process::IProcessRunner* runner = nullptr;
      QString workDir;
      QString wsRoot;
    } rb{&runner, root, trustRoot};

    gridlock_probe_runner_ops_t rOps{};
    rOps.struct_size = static_cast<uint32_t>(sizeof(rOps));
    rOps.runner_ctx = &rb;
    rOps.run_argv_sync = +[](void* rc, const char* programUtf8, const char* const* argsUtf8,
                             size_t argCount, uint32_t timeoutMs, int32_t* outExit, bool* outStarted,
                             char* outStdout, size_t stdoutCap, size_t* outStdoutLen,
                             char* outErr, size_t errCap, size_t* outErrLen) -> GridLockStatus {
      auto* b = static_cast<RunnerBridge*>(rc);
      if (!b || !b->runner || !programUtf8) return GRIDLOCK_ERR_INVALID_ARG;
      const QString prog = QString::fromUtf8(programUtf8).trimmed();
      if (prog.isEmpty() || hasUnsafeControlBytes(prog)) return GRIDLOCK_ERR_INVALID_ARG;
      bool argsOk = true;
      const QStringList args = copyBoundedStrings(argsUtf8, argCount, GRIDLOCK_IDE_MAX_ARGS_PER_COMMAND, &argsOk);
      if (!argsOk || isDisallowedShellCommand(prog, args)) return GRIDLOCK_ERR_INVALID_ARG;

      process::ProcessRequest req;
      req.program = prog;
      req.args = args;
      req.workingDir = b->workDir;
      req.workspaceRoot = b->wsRoot;
      req.trustPolicy = process::ProcessTrustPolicy::WorkspaceTrustedRequired;
      req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
      req.timeoutMs = static_cast<int>(std::clamp<uint32_t>(timeoutMs == 0u ? 5000u : timeoutMs, 100u, 15000u));
      req.maxStdoutBytes = 65536;
      req.maxStderrBytes = 65536;
      const process::ProcessResult pr = b->runner->runBoundedSync(req);
      if (outStarted) *outStarted = pr.started;
      if (outExit) *outExit = pr.exitCode;
      auto copyBuf = [](const QByteArray& src, char* dst, size_t cap, size_t* lenOut) {
        if (lenOut) *lenOut = static_cast<size_t>(src.size());
        if (!dst || cap == 0u) return;
        const size_t n = (std::min)(cap - 1u, static_cast<size_t>(src.size()));
        if (n > 0u) std::memcpy(dst, src.constData(), n);
        dst[n] = '\0';
      };
      copyBuf(pr.stdoutBytes, outStdout, stdoutCap, outStdoutLen);
      const QByteArray errBytes = !pr.errorString.isEmpty() ? pr.errorString.toUtf8() : pr.stderrBytes;
      copyBuf(errBytes, outErr, errCap, outErrLen);
      return pr.trustBlocked ? GRIDLOCK_ERR_PERMISSION_DENIED : GRIDLOCK_OK;
    };

    ToolProbeResult result;
    result.providerId = m_cfg.id;
    result.toolName = m_cfg.displayName;
    bool reported = false;

    struct DiagCtx {
      ToolProbeResult* res = nullptr;
      bool* reported = nullptr;
    } dctx{&result, &reported};

    gridlock_probe_diag_sink_t dSink{};
    dSink.struct_size = static_cast<uint32_t>(sizeof(dSink));
    dSink.sink_ctx = &dctx;
    dSink.report = +[](void* sc, bool available, bool versionWarning, const char* toolName,
                       const char* toolPath, const char* version, const char* message) -> GridLockStatus {
      auto* dc = static_cast<DiagCtx*>(sc);
      if (!dc || !dc->res) return GRIDLOCK_ERR_INVALID_ARG;
      dc->res->ok = available;
      dc->res->available = available;
      dc->res->versionWarning = versionWarning;
      if (toolName && toolName[0] != '\0') dc->res->toolName = safeUtf8String(toolName, 256u);
      if (toolPath) dc->res->toolPath = safeUtf8String(toolPath, 1024u);
      if (version) dc->res->versionText = safeUtf8String(version, 256u);
      if (message) dc->res->message = safeUtf8String(message, 2048u);
      *dc->reported = true;
      return GRIDLOCK_OK;
    };

    try {
      (void)m_cfg.probeToolsFn(m_cfg.userData, &snap, &rOps, &dSink);
    } catch (...) {
      result.ok = false;
      result.available = false;
      result.message = QStringLiteral("Plugin tool probe raised an exception.");
    }
    if (!reported && result.message.isEmpty()) {
      result.ok = false;
      result.available = false;
      result.message = QStringLiteral("Plugin tool probe returned no diagnostics.");
    }
    if (onDone) onDone(std::move(result));
    return std::make_shared<process::ProcessHandle>();
  }

 private:
  Config m_cfg;
};

// --- Hook 2: RefactorProvider & RefactorAction adapters ---

refactor::ActionInputKind mapInputKind(uint32_t kind) noexcept {
  switch (kind) {
    case GRIDLOCK_REFACTOR_INPUT_RENAME_SYMBOL: return refactor::ActionInputKind::RenameSymbol;
    case GRIDLOCK_REFACTOR_INPUT_EXTRACT_VARIABLE: return refactor::ActionInputKind::ExtractVariable;
    case GRIDLOCK_REFACTOR_INPUT_EXTRACT_FUNCTION: return refactor::ActionInputKind::ExtractFunction;
    case GRIDLOCK_REFACTOR_INPUT_CUSTOM_IDENTIFIER: return refactor::ActionInputKind::CustomIdentifier;
    case GRIDLOCK_REFACTOR_INPUT_TARGET_FILE_PATH: return refactor::ActionInputKind::TargetFilePath;
    case GRIDLOCK_REFACTOR_INPUT_NONE:
    default: return refactor::ActionInputKind::None;
  }
}

refactor::AvailabilityState mapAvailability(uint32_t st) noexcept {
  switch (st) {
    case GRIDLOCK_REFACTOR_AVAIL_AVAILABLE: return refactor::AvailabilityState::Available;
    case GRIDLOCK_REFACTOR_AVAIL_INVALID_SELECTION: return refactor::AvailabilityState::InvalidSelection;
    case GRIDLOCK_REFACTOR_AVAIL_MISSING_BACKEND: return refactor::AvailabilityState::MissingBackend;
    case GRIDLOCK_REFACTOR_AVAIL_READ_ONLY: return refactor::AvailabilityState::ReadOnly;
    case GRIDLOCK_REFACTOR_AVAIL_UNSAFE: return refactor::AvailabilityState::Unsafe;
    case GRIDLOCK_REFACTOR_AVAIL_AMBIGUOUS: return refactor::AvailabilityState::Ambiguous;
    case GRIDLOCK_REFACTOR_AVAIL_UNSUPPORTED:
    default: return refactor::AvailabilityState::Unsupported;
  }
}

QString extractTextArg(const refactor::ActionArguments& args) {
  if (const auto* r = std::get_if<refactor::RenameArgs>(&args)) return r->newName;
  if (const auto* v = std::get_if<refactor::ExtractVariableArgs>(&args)) return v->variableName;
  if (const auto* f = std::get_if<refactor::ExtractFunctionArgs>(&args)) return f->functionName;
  if (const auto* c = std::get_if<refactor::CustomActionArgs>(&args)) return c->payload;
  return {};
}

class PluginRefactorAction final : public refactor::IRefactorAction {
 public:
  PluginRefactorAction(refactor::ActionDescriptor desc,
                       bool defaultPreview,
                       void* userData,
                       gridlock_refactor_check_availability_fn_t checkFn,
                       gridlock_refactor_plan_action_fn_t planFn)
      : m_desc(std::move(desc)),
        m_defaultPreview(defaultPreview),
        m_userData(userData),
        m_checkFn(checkFn),
        m_planFn(planFn) {}

  refactor::ActionDescriptor descriptor() const override { return m_desc; }

  refactor::Availability availability(const refactor::RefactorContext& ctx) const override {
    if (ctx.readOnly) {
      return {refactor::AvailabilityState::ReadOnly, QStringLiteral("Buffer is read-only.")};
    }
    if (!m_checkFn) return {refactor::AvailabilityState::Available, {}};

    const QByteArray textUtf8 = ctx.document.materializeUtf8();
    const QByteArray fileUtf8 = ctx.document.id.filePath.toUtf8();
    const QString wsRoot = !ConfigManager::instance().workspacePath().trimmed().isEmpty()
                               ? ConfigManager::instance().workspacePath().trimmed()
                               : QFileInfo(ctx.document.id.filePath).absolutePath();
    const QByteArray wsUtf8 = wsRoot.toUtf8();
    const QByteArray langUtf8 = ctx.language.languageId.toUtf8();
    const QByteArray actionIdUtf8 = m_desc.id.toUtf8();

    gridlock_refactor_ctx_snapshot_t snap{};
    snap.struct_size = static_cast<uint32_t>(sizeof(snap));
    snap.read_only = ctx.readOnly;
    snap.revision = ctx.document.revision.version;
    snap.file_path_utf8 = fileUtf8.constData();
    snap.workspace_root_utf8 = wsUtf8.constData();
    snap.language_id_utf8 = langUtf8.constData();
    snap.utf8_text = textUtf8.constData();
    snap.byte_len = static_cast<size_t>(textUtf8.size());
    snap.selection_start_byte = ctx.selection.begin.value;
    snap.selection_end_byte = ctx.selection.end.value;

    uint32_t availCode = GRIDLOCK_REFACTOR_AVAIL_UNSUPPORTED;
    QString reason;
    gridlock_utf8_sink_t sink{};
    sink.struct_size = static_cast<uint32_t>(sizeof(sink));
    sink.sink_ctx = &reason;
    sink.set_utf8 = +[](void* sc, const char* utf8, size_t len) -> GridLockStatus {
      if (!sc || !utf8 || len > 4096u) return GRIDLOCK_ERR_INVALID_ARG;
      *static_cast<QString*>(sc) = QString::fromUtf8(utf8, static_cast<qsizetype>(len));
      return GRIDLOCK_OK;
    };

    try {
      const GridLockStatus st = m_checkFn(m_userData, actionIdUtf8.constData(), &snap, &availCode, &sink);
      if (st != GRIDLOCK_OK) {
        return {refactor::AvailabilityState::Unsupported,
                reason.isEmpty() ? QStringLiteral("Plugin availability check failed.") : reason};
      }
    } catch (...) {
      return {refactor::AvailabilityState::Unsupported, QStringLiteral("Plugin availability check threw.")};
    }
    return {mapAvailability(availCode), reason};
  }

  refactor::PlanResult plan(const refactor::RefactorContext& ctx,
                            const refactor::ActionArguments& args,
                            std::stop_token stop) const override {
    if (ctx.readOnly) {
      return std::unexpected(refactor::RefactorError{refactor::RefactorErrorCode::Unsupported,
                                                     QStringLiteral("Buffer is read-only.")});
    }
    if (stop.stop_requested()) {
      return std::unexpected(refactor::RefactorError{refactor::RefactorErrorCode::Cancelled,
                                                     QStringLiteral("Refactoring cancelled.")});
    }
    if (!m_planFn) {
      return std::unexpected(refactor::RefactorError{refactor::RefactorErrorCode::Unsupported,
                                                     QStringLiteral("Plugin refactor action has no planner.")});
    }

    const QByteArray textUtf8 = ctx.document.materializeUtf8();
    const QByteArray fileUtf8 = ctx.document.id.filePath.toUtf8();
    const QString wsRoot = !ConfigManager::instance().workspacePath().trimmed().isEmpty()
                               ? ConfigManager::instance().workspacePath().trimmed()
                               : QFileInfo(ctx.document.id.filePath).absolutePath();
    const QByteArray wsUtf8 = wsRoot.toUtf8();
    const QByteArray langUtf8 = ctx.language.languageId.toUtf8();
    const QByteArray actionIdUtf8 = m_desc.id.toUtf8();
    const QByteArray argUtf8 = extractTextArg(args).toUtf8();

    gridlock_refactor_ctx_snapshot_t snap{};
    snap.struct_size = static_cast<uint32_t>(sizeof(snap));
    snap.read_only = ctx.readOnly;
    snap.revision = ctx.document.revision.version;
    snap.file_path_utf8 = fileUtf8.constData();
    snap.workspace_root_utf8 = wsUtf8.constData();
    snap.language_id_utf8 = langUtf8.constData();
    snap.utf8_text = textUtf8.constData();
    snap.byte_len = static_cast<size_t>(textUtf8.size());
    snap.selection_start_byte = ctx.selection.begin.value;
    snap.selection_end_byte = ctx.selection.end.value;

    gridlock_refactor_args_snapshot_t cArgs{};
    cArgs.struct_size = static_cast<uint32_t>(sizeof(cArgs));
    cArgs.text_arg_utf8 = argUtf8.constData();

    volatile bool cancelFlag = stop.stop_requested();

    struct PlanSinkState {
      refactor::DocumentId primaryDoc;
      refactor::DocumentRevision primaryRev;
      QString workspaceRoot;
      refactor::RefactorPlan plan;
      QString error;
      bool hasError = false;
      size_t editCount = 0u;
    } state;
    state.primaryDoc = ctx.document.id;
    state.primaryRev = ctx.document.revision;
    state.workspaceRoot = wsRoot;
    state.plan.title = m_desc.title;
    state.plan.requiresPreview = m_defaultPreview;

    gridlock_refactor_plan_sink_t sink{};
    sink.struct_size = static_cast<uint32_t>(sizeof(sink));
    sink.sink_ctx = &state;
    sink.set_metadata = +[](void* sc, const char* title, const char* desc, bool reqPrev) -> GridLockStatus {
      auto* s = static_cast<PlanSinkState*>(sc);
      if (!s) return GRIDLOCK_ERR_INVALID_ARG;
      if (title && title[0] != '\0') s->plan.title = safeUtf8String(title, 512u);
      if (desc) s->plan.description = safeUtf8String(desc, 2048u);
      s->plan.requiresPreview = reqPrev;
      return GRIDLOCK_OK;
    };
    sink.add_text_edit = +[](void* sc, const char* pathUtf8, uint64_t startByte, uint64_t endByte,
                             const char* replUtf8, size_t replLen) -> GridLockStatus {
      auto* s = static_cast<PlanSinkState*>(sc);
      if (!s || endByte < startByte || (replLen > 0u && !replUtf8)) return GRIDLOCK_ERR_INVALID_ARG;
      if (s->editCount >= GRIDLOCK_IDE_MAX_TEXT_EDITS_PER_PLAN) return GRIDLOCK_ERR_INVALID_ARG;
      refactor::DocumentId targetDoc = s->primaryDoc;
      refactor::DocumentRevision targetRev = s->primaryRev;
      if (pathUtf8 && pathUtf8[0] != '\0') {
        const QString rawPath = safeUtf8String(pathUtf8, 4096u);
        QString resolved;
        if (!validateContainedWorkspacePath(rawPath, s->workspaceRoot, &resolved, &s->error)) {
          s->hasError = true;
          return GRIDLOCK_ERR_PERMISSION_DENIED;
        }
        if (QDir::cleanPath(resolved) != QDir::cleanPath(s->primaryDoc.filePath)) {
          targetDoc = refactor::DocumentId::fromPath(resolved);
          targetRev = {};
        }
      }
      refactor::DocumentEdit* docEdit = nullptr;
      for (auto& d : s->plan.documents) {
        if (d.document == targetDoc) {
          docEdit = &d;
          break;
        }
      }
      if (!docEdit) {
        s->plan.documents.push_back(refactor::DocumentEdit{targetDoc, targetRev, {}});
        docEdit = &s->plan.documents.back();
      }
      docEdit->edits.push_back(refactor::TextEdit{
          refactor::ByteRange{refactor::ByteOffset{startByte}, refactor::ByteOffset{endByte}},
          replLen > 0u ? QByteArray(replUtf8, static_cast<qsizetype>(replLen)) : QByteArray{}});
      ++s->editCount;
      return GRIDLOCK_OK;
    };
    sink.add_file_op = +[](void* sc, uint32_t kind, const char* pathUtf8, const char* newPathUtf8,
                           const char* contentUtf8, size_t contentLen, bool overwrite) -> GridLockStatus {
      auto* s = static_cast<PlanSinkState*>(sc);
      if (!s || !pathUtf8 || (contentLen > 0u && !contentUtf8)) return GRIDLOCK_ERR_INVALID_ARG;
      if (s->plan.fileOperations.size() >= GRIDLOCK_IDE_MAX_FILE_OPS_PER_PLAN) return GRIDLOCK_ERR_INVALID_ARG;
      QString resolvedPath;
      if (!validateContainedWorkspacePath(safeUtf8String(pathUtf8, 4096u), s->workspaceRoot, &resolvedPath,
                                          &s->error)) {
        s->hasError = true;
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
      QString resolvedNew;
      if (kind == GRIDLOCK_REFACTOR_FILE_RENAME) {
        if (!newPathUtf8 || !validateContainedWorkspacePath(safeUtf8String(newPathUtf8, 4096u),
                                                            s->workspaceRoot, &resolvedNew, &s->error)) {
          s->hasError = true;
          return GRIDLOCK_ERR_PERMISSION_DENIED;
        }
      }
      refactor::FileOperation op;
      op.kind = (kind == GRIDLOCK_REFACTOR_FILE_RENAME)
                    ? refactor::FileOperationKind::Rename
                    : (kind == GRIDLOCK_REFACTOR_FILE_DELETE ? refactor::FileOperationKind::Delete
                                                             : refactor::FileOperationKind::Create);
      op.path = resolvedPath;
      op.newPath = resolvedNew;
      if (contentLen > 0u) op.initialContentUtf8 = QByteArray(contentUtf8, static_cast<qsizetype>(contentLen));
      op.overwrite = overwrite;
      s->plan.fileOperations.push_back(std::move(op));
      return GRIDLOCK_OK;
    };
    sink.add_warning = +[](void* sc, const char* warnUtf8) -> GridLockStatus {
      auto* s = static_cast<PlanSinkState*>(sc);
      if (!s || !warnUtf8) return GRIDLOCK_ERR_INVALID_ARG;
      if (s->plan.diagnostics.size() >= GRIDLOCK_IDE_MAX_WARNINGS_PER_PLAN) return GRIDLOCK_ERR_INVALID_ARG;
      s->plan.diagnostics.push_back(safeUtf8String(warnUtf8, 1024u));
      return GRIDLOCK_OK;
    };
    sink.set_selection_after = +[](void*, uint64_t, uint64_t) -> GridLockStatus { return GRIDLOCK_OK; };
    sink.set_error = +[](void* sc, const char* errUtf8) -> GridLockStatus {
      auto* s = static_cast<PlanSinkState*>(sc);
      if (!s || !errUtf8) return GRIDLOCK_ERR_INVALID_ARG;
      s->hasError = true;
      s->error = safeUtf8String(errUtf8, 2048u);
      return GRIDLOCK_OK;
    };

    GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
    try {
      st = m_planFn(m_userData, actionIdUtf8.constData(), &snap, &cArgs, &cancelFlag, &sink);
    } catch (...) {
      return std::unexpected(refactor::RefactorError{refactor::RefactorErrorCode::InternalError,
                                                     QStringLiteral("Plugin refactor planner threw.")});
    }
    if (st == GRIDLOCK_ERR_CANCELLED) {
      return std::unexpected(refactor::RefactorError{refactor::RefactorErrorCode::Cancelled,
                                                     QStringLiteral("Refactoring cancelled.")});
    }
    if (st != GRIDLOCK_OK || state.hasError) {
      return std::unexpected(refactor::RefactorError{
          st == GRIDLOCK_ERR_PERMISSION_DENIED ? refactor::RefactorErrorCode::InvalidEdits
                                               : refactor::RefactorErrorCode::InternalError,
          !state.error.isEmpty() ? state.error : QStringLiteral("Plugin refactor planner failed.")});
    }
    return state.plan;
  }

 private:
  refactor::ActionDescriptor m_desc;
  bool m_defaultPreview = true;
  void* m_userData = nullptr;
  gridlock_refactor_check_availability_fn_t m_checkFn = nullptr;
  gridlock_refactor_plan_action_fn_t m_planFn = nullptr;
};

class PluginLanguageRefactorProvider final : public refactor::ILanguageRefactorProvider {
 public:
  PluginLanguageRefactorProvider(QString langId,
                                 QStringList extensions,
                                 std::vector<std::shared_ptr<const refactor::IRefactorAction>> actions,
                                 QHash<QString, QString> intentMap)
      : m_languageId(std::move(langId)),
        m_extensions(std::move(extensions)),
        m_actions(std::move(actions)),
        m_intentMap(std::move(intentMap)) {}

  QString languageId() const override { return m_languageId; }
  QStringList supportedExtensions() const override { return m_extensions; }
  std::span<const std::shared_ptr<const refactor::IRefactorAction>> actions() const override {
    return m_actions;
  }

  QString canonicalActionIntent(QStringView idOrTitle, QStringView lspKind) const override {
    const QString key = idOrTitle.toString().trimmed().toLower();
    if (auto it = m_intentMap.constFind(key); it != m_intentMap.constEnd()) {
      return it.value();
    }
    const QString kindKey = lspKind.toString().trimmed().toLower();
    if (!kindKey.isEmpty()) {
      if (auto it = m_intentMap.constFind(kindKey); it != m_intentMap.constEnd()) {
        return it.value();
      }
    }
    return ILanguageRefactorProvider::canonicalActionIntent(idOrTitle, lspKind);
  }

 private:
  QString m_languageId;
  QStringList m_extensions;
  std::vector<std::shared_ptr<const refactor::IRefactorAction>> m_actions;
  QHash<QString, QString> m_intentMap;
};

}  // namespace

bool hasUnsafeControlBytes(const QString& s) noexcept {
  for (const QChar ch : s) {
    if (ch == QChar(0) || ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) return true;
  }
  return false;
}

bool validateContainedWorkspacePath(const QString& rawPath,
                                    const QString& workspaceRoot,
                                    QString* resolvedOut,
                                    QString* errorOut) {
  if (hasUnsafeControlBytes(rawPath)) {
    if (errorOut) *errorOut = QStringLiteral("Path contains NUL or newline characters.");
    return false;
  }
  const QFileInfo rootFi(workspaceRoot.trimmed());
  const QString canonRoot = (rootFi.exists() && !rootFi.canonicalFilePath().isEmpty())
                                ? QDir::cleanPath(rootFi.canonicalFilePath())
                                : QDir::cleanPath(rootFi.absoluteFilePath());
  if (canonRoot.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Workspace root is empty.");
    return false;
  }
  const QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) {
    if (resolvedOut) *resolvedOut = canonRoot;
    return true;
  }
  const QString joined = QDir::isAbsolutePath(trimmed) ? trimmed : QDir(canonRoot).filePath(trimmed);
  const QString cleaned = QDir::cleanPath(joined);
  if (!isWithinRoot(cleaned, canonRoot)) {
    if (errorOut) *errorOut = QStringLiteral("Path '%1' escapes workspace root '%2'.").arg(trimmed, canonRoot);
    return false;
  }
  QString cur = cleaned;
  for (int depth = 0; depth < 64; ++depth) {
    const QFileInfo fi(cur);
    if (fi.isSymLink()) {
      const QString target = fi.canonicalFilePath().isEmpty() ? fi.symLinkTarget() : fi.canonicalFilePath();
      if (target.isEmpty() || !isWithinRoot(target, canonRoot)) {
        if (errorOut) *errorOut = QStringLiteral("Path '%1' escapes workspace root via symlink.").arg(trimmed);
        return false;
      }
    } else if (fi.exists()) {
      const QString canonCur = fi.canonicalFilePath();
      if (!canonCur.isEmpty() && !isWithinRoot(canonCur, canonRoot)) {
        if (errorOut) *errorOut = QStringLiteral("Path '%1' resolves outside workspace root.").arg(trimmed);
        return false;
      }
      break;
    }
    if (cur == canonRoot) break;
    const QString parent = QDir::cleanPath(fi.absolutePath());
    if (parent.isEmpty() || parent == cur) break;
    cur = parent;
  }
  if (resolvedOut) *resolvedOut = cleaned;
  return true;
}

std::shared_ptr<IBuildSystemProvider> makePluginBuildSystemProvider(
    const gridlock_build_provider_desc_t& desc,
    QString* errorOut) {
  if (desc.struct_size < sizeof(gridlock_build_provider_desc_t) || !desc.provider_id_utf8 ||
      !desc.display_name_utf8 || !desc.detect || !desc.emit_steps) {
    if (errorOut) *errorOut = QStringLiteral("Invalid build provider descriptor.");
    return nullptr;
  }
  bool markersOk = true, ignoredOk = true, outOk = true, ccOk = true;
  PluginBuildSystemProvider::Config cfg;
  cfg.id = safeUtf8String(desc.provider_id_utf8, 128u).trimmed().toLower();
  cfg.displayName = safeUtf8String(desc.display_name_utf8, 256u).trimmed();
  cfg.precedence = desc.precedence;
  cfg.supportsReconfigure = desc.supports_reconfigure;
  cfg.isProjectBuildSystem = desc.is_project_build_system;
  cfg.manifestMarkers = copyBoundedStrings(desc.manifest_markers_utf8, desc.manifest_marker_count,
                                           GRIDLOCK_IDE_MAX_MARKERS_PER_PROVIDER, &markersOk);
  cfg.ignoredBuildDirs = copyBoundedStrings(desc.ignored_build_dirs_utf8, desc.ignored_build_dir_count,
                                            GRIDLOCK_IDE_MAX_DIRS_PER_PROVIDER, &ignoredOk);
  cfg.outputBinaryDirs = copyBoundedStrings(desc.output_binary_dirs_utf8, desc.output_binary_dir_count,
                                            GRIDLOCK_IDE_MAX_DIRS_PER_PROVIDER, &outOk);
  cfg.compileCommandsDirs = copyBoundedStrings(desc.compile_commands_dirs_utf8, desc.compile_commands_dir_count,
                                               GRIDLOCK_IDE_MAX_DIRS_PER_PROVIDER, &ccOk);
  if (cfg.id.isEmpty() || cfg.displayName.isEmpty() || hasUnsafeControlBytes(cfg.id) ||
      hasUnsafeControlBytes(cfg.displayName) || !markersOk || !ignoredOk || !outOk || !ccOk) {
    if (errorOut) *errorOut = QStringLiteral("Invalid strings or cap exceeded in build provider descriptor.");
    return nullptr;
  }
  for (const QString& d : cfg.ignoredBuildDirs) {
    if (d == QLatin1String(".") || d == QLatin1String("..") || d.contains(QLatin1Char('/'))) {
      if (errorOut) *errorOut = QStringLiteral("ignored_build_dirs must not contain '.', '..', or slashes.");
      return nullptr;
    }
  }
  cfg.userData = desc.user_data;
  cfg.detectFn = desc.detect;
  cfg.resolveRootFn = desc.resolve_root;
  cfg.emitStepsFn = desc.emit_steps;
  cfg.probeToolsFn = desc.probe_tools;
  return std::make_shared<PluginBuildSystemProvider>(std::move(cfg));
}

std::unique_ptr<refactor::ILanguageRefactorProvider> makePluginRefactorProvider(
    const gridlock_refactor_provider_desc_t& desc,
    QString* errorOut) {
  if (desc.struct_size < sizeof(gridlock_refactor_provider_desc_t) || !desc.provider_id_utf8 ||
      !desc.language_id_utf8 || !desc.plan_action || desc.action_count == 0u ||
      desc.action_count > GRIDLOCK_IDE_MAX_REFACTOR_ACTIONS || !desc.actions) {
    if (errorOut) *errorOut = QStringLiteral("Invalid refactor provider descriptor.");
    return nullptr;
  }
  bool extsOk = true;
  const QString langId = safeUtf8String(desc.language_id_utf8, 128u).trimmed().toLower();
  const QStringList exts = copyBoundedStrings(desc.extensions_utf8, desc.extension_count,
                                              GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER, &extsOk);
  if (langId.isEmpty() || hasUnsafeControlBytes(langId) || !extsOk) {
    if (errorOut) *errorOut = QStringLiteral("Invalid language ID or extensions in refactor provider.");
    return nullptr;
  }
  std::vector<std::shared_ptr<const refactor::IRefactorAction>> actions;
  actions.reserve(desc.action_count);
  QHash<QString, QString> intentMap;
  for (size_t i = 0u; i < desc.action_count; ++i) {
    const auto& ad = desc.actions[i];
    if (ad.struct_size < sizeof(gridlock_refactor_action_desc_t) || !ad.action_id_utf8 || !ad.title_utf8) {
      if (errorOut) *errorOut = QStringLiteral("Invalid refactor action descriptor.");
      return nullptr;
    }
    refactor::ActionDescriptor cppDesc;
    cppDesc.id = safeUtf8String(ad.action_id_utf8, 256u).trimmed();
    cppDesc.title = safeUtf8String(ad.title_utf8, 256u).trimmed();
    cppDesc.category = ad.category_utf8 ? safeUtf8String(ad.category_utf8, 128u).trimmed() : QStringLiteral("Refactor");
    cppDesc.requirement = refactor::AnalysisRequirement::SyntaxTree;
    cppDesc.supportsMultiFile = ad.supports_multi_file;
    if (cppDesc.id.isEmpty() || cppDesc.title.isEmpty() || hasUnsafeControlBytes(cppDesc.id) ||
        hasUnsafeControlBytes(cppDesc.title)) {
      if (errorOut) *errorOut = QStringLiteral("Refactor action id/title invalid.");
      return nullptr;
    }
    if (ad.input_spec.struct_size >= sizeof(gridlock_refactor_input_spec_t)) {
      cppDesc.inputSpec.kind = mapInputKind(ad.input_spec.kind);
      cppDesc.inputSpec.promptTitle = safeUtf8String(ad.input_spec.prompt_title_utf8, 256u);
      cppDesc.inputSpec.promptLabel = safeUtf8String(ad.input_spec.prompt_label_utf8, 256u);
      cppDesc.inputSpec.defaultValue = safeUtf8String(ad.input_spec.default_value_utf8, 256u);
      cppDesc.inputSpec.allowEmpty = ad.input_spec.allow_empty;
      cppDesc.inputSpec.seedFromSelection = ad.input_spec.seed_from_selection;
    }
    const QString intent = safeUtf8String(ad.canonical_intent_utf8, 256u).trimmed().toLower();
    if (!intent.isEmpty()) {
      intentMap.insert(cppDesc.id.toLower(), intent);
      intentMap.insert(cppDesc.title.toLower(), intent);
      intentMap.insert(intent, intent);
    }
    actions.push_back(std::make_shared<PluginRefactorAction>(
        std::move(cppDesc), ad.requires_preview, desc.user_data, desc.check_availability, desc.plan_action));
  }
  return std::make_unique<PluginLanguageRefactorProvider>(langId, exts, std::move(actions), std::move(intentMap));
}

}  // namespace gridlock::core::plugins::ide_detail
