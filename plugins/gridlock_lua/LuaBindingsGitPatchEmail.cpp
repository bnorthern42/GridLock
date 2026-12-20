/**
 * @file LuaBindingsGitPatchEmail.cpp
 * @brief Lua `gl.git.*` bindings exposing GitPatchEmailService (format_patch, apply_patch,
 *        am, send_email, and send_email_available) with async callbacks and dry-run-by-default safety.
 */

#include "LuaBindingHelpers.hpp"
#include "core/git/GitPatchEmailService.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <memory>
#include <string>
#include <unordered_map>

namespace gridlock::lua_host {

namespace {

using core::git::GitPatchEmailResult;
using core::git::GitPatchEmailService;

struct PendingGitCallback {
  void* cbHandle = nullptr;
  bool dryRun = false;
  QStringList generatedFiles;
};

struct RuntimeGitContext {
  std::unique_ptr<GitPatchEmailService> service;
  std::unordered_map<uint64_t, PendingGitCallback> pending;
};

std::unordered_map<LuaVmRuntime*, std::unique_ptr<RuntimeGitContext>>& runtimeGitContexts() {
  static std::unordered_map<LuaVmRuntime*, std::unique_ptr<RuntimeGitContext>> s_map;
  return s_map;
}

void pushResultTable(lua_State* L,
                     const GitPatchEmailResult& res,
                     bool dryRun,
                     const QStringList& files) {
  lua_newtable(L);
  lua_pushboolean(L, res.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");

  const QByteArray outUtf8 = res.stdoutText.toUtf8();
  lua_pushlstring(L, outUtf8.constData(), static_cast<size_t>(outUtf8.size()));
  lua_setfield(L, -2, "stdout");

  const QByteArray errUtf8 = res.stderrText.toUtf8();
  lua_pushlstring(L, errUtf8.constData(), static_cast<size_t>(errUtf8.size()));
  lua_setfield(L, -2, "stderr");

  lua_pushinteger(L, static_cast<lua_Integer>(res.exitCode));
  lua_setfield(L, -2, "exit_code");

  const QByteArray opUtf8 = res.op.toUtf8();
  lua_pushlstring(L, opUtf8.constData(), static_cast<size_t>(opUtf8.size()));
  lua_setfield(L, -2, "op");

  lua_pushboolean(L, dryRun ? 1 : 0);
  lua_setfield(L, -2, "dry_run");

  lua_pushboolean(L, res.helperMissing ? 1 : 0);
  lua_setfield(L, -2, "helper_missing");

  if (!res.errorMessage.isEmpty()) {
    const QByteArray msgUtf8 = res.errorMessage.toUtf8();
    lua_pushlstring(L, msgUtf8.constData(), static_cast<size_t>(msgUtf8.size()));
    lua_setfield(L, -2, "error");
  }

  if (!files.isEmpty()) {
    lua_newtable(L);
    for (qsizetype i = 0; i < files.size(); ++i) {
      const QByteArray fUtf8 = files.at(i).toUtf8();
      lua_pushlstring(L, fUtf8.constData(), static_cast<size_t>(fUtf8.size()));
      lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    lua_setfield(L, -2, "files");
  }
}

void invokeLuaGitCallback(void* cbHandle,
                          const GitPatchEmailResult& res,
                          bool dryRun,
                          const QStringList& files) {
  if (!cbHandle) return;
  const auto resolved = LuaVmRuntime::resolveCallback(cbHandle);
  if (!resolved.has_value()) {
    LuaVmRuntime::releaseCallbackHandle(cbHandle);
    return;
  }
  LuaVmRuntime* rt = resolved->runtime;
  lua_State* L = resolved->state;
  if (!rt || !L || !rt->isStateActive(L, resolved->generation)) {
    LuaVmRuntime::releaseCallbackHandle(cbHandle);
    return;
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, resolved->luaFuncRef);
  if (!lua_isfunction(L, -1)) {
    lua_pop(L, 1);
    LuaVmRuntime::releaseCallbackHandle(cbHandle);
    return;
  }
  lua_pushboolean(L, res.ok ? 1 : 0);
  pushResultTable(L, res, dryRun, files);
  (void)rt->runProtectedCall(2, 0, "gl.git callback");
  LuaVmRuntime::releaseCallbackHandle(cbHandle);
}

RuntimeGitContext* ensureRuntimeGitContext(LuaVmRuntime* rt) {
  if (!rt) return nullptr;
  auto& map = runtimeGitContexts();
  auto it = map.find(rt);
  if (it != map.end() && it->second && it->second->service) {
    return it->second.get();
  }

  auto ctx = std::make_unique<RuntimeGitContext>();
  ctx->service = std::make_unique<GitPatchEmailService>(nullptr);
  RuntimeGitContext* rawCtx = ctx.get();

  QObject::connect(
      rawCtx->service.get(), &GitPatchEmailService::patchFormatted,
      [rawCtx](quint64 reqId, const QStringList& files, const GitPatchEmailResult&) {
        auto pit = rawCtx->pending.find(static_cast<uint64_t>(reqId));
        if (pit != rawCtx->pending.end()) {
          pit->second.generatedFiles = files;
        }
      });

  QObject::connect(
      rawCtx->service.get(), &GitPatchEmailService::operationFinished,
      [rawCtx](quint64 reqId, const QString&, const GitPatchEmailResult& res) {
        auto pit = rawCtx->pending.find(static_cast<uint64_t>(reqId));
        if (pit == rawCtx->pending.end()) return;
        PendingGitCallback entry = std::move(pit->second);
        rawCtx->pending.erase(pit);
        invokeLuaGitCallback(entry.cbHandle, res, entry.dryRun, entry.generatedFiles);
      });

  map[rt] = std::move(ctx);
  return rawCtx;
}

bool isSendEmailHelperAvailableFast() {
  if (!QStandardPaths::findExecutable(QStringLiteral("git-send-email")).isEmpty()) {
    return true;
  }
  QStringList candidateDirs;
  const QByteArray envExec = qgetenv("GIT_EXEC_PATH");
  if (!envExec.isEmpty()) candidateDirs << QString::fromUtf8(envExec);

  const QString gitExe = QStandardPaths::findExecutable(QStringLiteral("git"));
  if (!gitExe.isEmpty()) {
    QDir prefixDir(QFileInfo(gitExe).absolutePath());
    if (prefixDir.cdUp()) {
      candidateDirs << prefixDir.filePath(QStringLiteral("libexec/git-core"));
      candidateDirs << prefixDir.filePath(QStringLiteral("lib/git-core"));
    }
  }
  candidateDirs << QStringLiteral("/usr/libexec/git-core")
                << QStringLiteral("/usr/lib/git-core")
                << QStringLiteral("/usr/local/libexec/git-core");

  for (const QString& dir : candidateDirs) {
    if (dir.isEmpty()) continue;
    if (QFileInfo::exists(QDir(dir).filePath(QStringLiteral("git-send-email")))) {
      return true;
    }
  }
  return false;
}

QString requireOptString(lua_State* L, int optsIdx, const char* key, const char* fnName) {
  std::string storage;
  const char* val = optFieldString(L, optsIdx, key, storage);
  if (!val || storage.empty()) {
    luaL_error(L, "%s: required string field '%s' is missing or empty", fnName, key);
  }
  return QString::fromUtf8(storage.data(), static_cast<qsizetype>(storage.size()));
}

QString optionalOptString(lua_State* L, int optsIdx, const char* key, const QString& fallback = {}) {
  std::string storage;
  const char* val = optFieldString(L, optsIdx, key, storage);
  if (!val) return fallback;
  return QString::fromUtf8(storage.data(), static_cast<qsizetype>(storage.size()));
}

QStringList extractStringOrArray(lua_State* L, int optsIdx, const char* key) {
  QStringList out;
  lua_getfield(L, optsIdx, key);
  if (lua_isstring(L, -1)) {
    size_t len = 0u;
    const char* s = lua_tolstring(L, -1, &len);
    if (s && len > 0u) out.append(QString::fromUtf8(s, static_cast<qsizetype>(len)));
  } else if (lua_istable(L, -1)) {
    const size_t n = glLuaRawLen(L, -1);
    for (size_t i = 1u; i <= n; ++i) {
      lua_rawgeti(L, -1, static_cast<int>(i));
      if (lua_isstring(L, -1)) {
        size_t len = 0u;
        const char* s = lua_tolstring(L, -1, &len);
        if (s && len > 0u) out.append(QString::fromUtf8(s, static_cast<qsizetype>(len)));
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
  return out;
}

void requireOptsAndCallback(lua_State* L, const char* fnName) {
  if (!lua_istable(L, 1)) {
    luaL_error(L, "%s: first argument (opts) must be a table", fnName);
  }
  if (!lua_isfunction(L, 2)) {
    luaL_error(L, "%s: second argument (callback) must be a function", fnName);
  }
}

bool isInteractiveGuiSession() {
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app) return false;
  const QString plat = QGuiApplication::platformName().toLower();
  return plat != QLatin1String("offscreen") && plat != QLatin1String("minimal") &&
         plat != QLatin1String("minimalegl");
}

int lGitSendEmailAvailable(lua_State* L) {
  lua_pushboolean(L, isSendEmailHelperAvailableFast() ? 1 : 0);
  return 1;
}

int lGitFormatPatch(lua_State* L) {
  requireOptsAndCallback(L, "gl.git.format_patch");
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  RuntimeGitContext* ctx = ensureRuntimeGitContext(rt);
  if (!ctx) return luaL_error(L, "gl.git.format_patch: Lua runtime unavailable");

  const QString repoRoot = requireOptString(L, 1, "repo_root", "gl.git.format_patch");
  const QString outDir = requireOptString(L, 1, "out_dir", "gl.git.format_patch");
  const QString range = optionalOptString(L, 1, "range", QStringLiteral("-1"));
  const bool coverLetter = optFieldBool(L, 1, "cover_letter", false);
  const int rerollCount = static_cast<int>(optFieldInt(L, 1, "reroll_count", 0));
  const QString subjectPrefix = optionalOptString(L, 1, "subject_prefix");

  void* cbHandle = rt->retainCallback(2, "git.format_patch");
  const uint64_t reqId =
      ctx->service->formatPatch(repoRoot, range, outDir, coverLetter, rerollCount, subjectPrefix);
  ctx->pending.emplace(reqId, PendingGitCallback{cbHandle, false, {}});
  lua_pushboolean(L, 1);
  return 1;
}

int lGitApplyPatch(lua_State* L) {
  requireOptsAndCallback(L, "gl.git.apply_patch");
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  RuntimeGitContext* ctx = ensureRuntimeGitContext(rt);
  if (!ctx) return luaL_error(L, "gl.git.apply_patch: Lua runtime unavailable");

  const QString repoRoot = requireOptString(L, 1, "repo_root", "gl.git.apply_patch");
  const QString patchPath = requireOptString(L, 1, "patch_path", "gl.git.apply_patch");
  const bool checkOnly = optFieldBool(L, 1, "check_only", true);
  const bool cached = optFieldBool(L, 1, "cached", false);
  const bool reverse = optFieldBool(L, 1, "reverse", false);
  const bool threeWay = optFieldBool(L, 1, "three_way", false);

  void* cbHandle = rt->retainCallback(2, "git.apply_patch");
  const uint64_t reqId =
      ctx->service->applyPatch(repoRoot, patchPath, checkOnly, cached, reverse, threeWay);
  ctx->pending.emplace(reqId, PendingGitCallback{cbHandle, false, {}});
  lua_pushboolean(L, 1);
  return 1;
}

int lGitAm(lua_State* L) {
  requireOptsAndCallback(L, "gl.git.am");
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  RuntimeGitContext* ctx = ensureRuntimeGitContext(rt);
  if (!ctx) return luaL_error(L, "gl.git.am: Lua runtime unavailable");

  const QString repoRoot = requireOptString(L, 1, "repo_root", "gl.git.am");
  const QString action = optionalOptString(L, 1, "action").trimmed().toLower();

  uint64_t reqId = 0;
  void* cbHandle = nullptr;
  if (action == QLatin1String("continue")) {
    cbHandle = rt->retainCallback(2, "git.am");
    reqId = ctx->service->amContinue(repoRoot);
  } else if (action == QLatin1String("skip")) {
    cbHandle = rt->retainCallback(2, "git.am");
    reqId = ctx->service->amSkip(repoRoot);
  } else if (action == QLatin1String("abort")) {
    cbHandle = rt->retainCallback(2, "git.am");
    reqId = ctx->service->amAbort(repoRoot);
  } else if (action.isEmpty()) {
    QStringList patches = extractStringOrArray(L, 1, "patch_paths");
    if (patches.isEmpty()) patches = extractStringOrArray(L, 1, "patches");
    if (patches.isEmpty()) {
      return luaL_error(L, "gl.git.am: required field 'patch_paths' (or 'patches') is missing or empty");
    }
    const bool threeWay = optFieldBool(L, 1, "three_way", true);
    const bool signOff = optFieldBool(L, 1, "sign_off", false);
    cbHandle = rt->retainCallback(2, "git.am");
    reqId = ctx->service->applyMailbox(repoRoot, patches, threeWay, signOff);
  } else {
    return luaL_error(L, "gl.git.am: unsupported action '%s' (expected continue, skip, or abort)",
                      action.toUtf8().constData());
  }

  ctx->pending.emplace(reqId, PendingGitCallback{cbHandle, false, {}});
  lua_pushboolean(L, 1);
  return 1;
}

int lGitSendEmail(lua_State* L) {
  requireOptsAndCallback(L, "gl.git.send_email");
  LuaVmRuntime* rt = LuaVmRuntime::fromLua(L);
  RuntimeGitContext* ctx = ensureRuntimeGitContext(rt);
  if (!ctx) return luaL_error(L, "gl.git.send_email: Lua runtime unavailable");

  const QString repoRoot = requireOptString(L, 1, "repo_root", "gl.git.send_email");
  QStringList patches = extractStringOrArray(L, 1, "patch_paths");
  if (patches.isEmpty()) patches = extractStringOrArray(L, 1, "patches");
  if (patches.isEmpty()) patches = extractStringOrArray(L, 1, "patch_path");
  if (patches.isEmpty()) {
    return luaL_error(L, "gl.git.send_email: required field 'patch_paths' (or 'patches') is missing or empty");
  }

  const QStringList to = extractStringOrArray(L, 1, "to");
  if (to.isEmpty()) {
    return luaL_error(L, "gl.git.send_email: required field 'to' is missing or empty");
  }
  const QStringList cc = extractStringOrArray(L, 1, "cc");

  // Dry-run-by-default safety: stay in dry-run unless opts.dry_run is explicitly boolean false.
  bool dryRun = true;
  lua_getfield(L, 1, "dry_run");
  if (lua_isboolean(L, -1) && lua_toboolean(L, -1) == 0) {
    dryRun = false;
  }
  lua_pop(L, 1);

  const bool smtpConfigCheck = optFieldBool(L, 1, "smtp_config_check", true);
  void* cbHandle = rt->retainCallback(2, "git.send_email");

  if (!dryRun) {
    if (!isInteractiveGuiSession()) {
      QTimer::singleShot(0, ctx->service.get(), [cbHandle]() {
        GitPatchEmailResult res;
        res.ok = false;
        res.exitCode = -1;
        res.op = QStringLiteral("send-email");
        res.errorMessage = QObject::tr(
            "Refused live git send-email (dry_run=false) in non-interactive mode without user confirmation.");
        res.stderrText = res.errorMessage;
        invokeLuaGitCallback(cbHandle, res, false, {});
      });
      lua_pushboolean(L, 1);
      return 1;
    }

    const auto ans = QMessageBox::warning(
        QApplication::activeWindow(),
        QObject::tr("Confirm Lua Plugin Git Send-Email"),
        QObject::tr("A Lua plugin requested sending %1 patch file(s) via git send-email to:\n%2\n\nSend real email now?")
            .arg(patches.size())
            .arg(to.join(QStringLiteral(", "))),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (ans != QMessageBox::Yes) {
      QTimer::singleShot(0, ctx->service.get(), [cbHandle]() {
        GitPatchEmailResult res;
        res.ok = false;
        res.exitCode = -1;
        res.op = QStringLiteral("send-email");
        res.errorMessage = QObject::tr("Live git send-email cancelled by user.");
        res.stderrText = res.errorMessage;
        invokeLuaGitCallback(cbHandle, res, false, {});
      });
      lua_pushboolean(L, 1);
      return 1;
    }
  }

  const uint64_t reqId =
      ctx->service->sendEmail(repoRoot, patches, to, cc, dryRun, smtpConfigCheck);
  ctx->pending.emplace(reqId, PendingGitCallback{cbHandle, dryRun, {}});
  lua_pushboolean(L, 1);
  return 1;
}

}  // namespace

void registerLuaGitPatchEmailBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static const luaL_Reg kGitFuncs[] = {
      {"send_email_available", lGitSendEmailAvailable},
      {"format_patch", lGitFormatPatch},
      {"apply_patch", lGitApplyPatch},
      {"am", lGitAm},
      {"send_email", lGitSendEmail},
      {nullptr, nullptr},
  };
  lua_newtable(L);
  glLuaSetFuncs(L, kGitFuncs, 0);
  lua_setfield(L, glTableIdx, "git");
}

void cancelLuaGitPatchEmailOps(LuaVmRuntime* rt) noexcept {
  if (!rt) return;
  auto& map = runtimeGitContexts();
  auto it = map.find(rt);
  if (it == map.end()) return;
  if (it->second) {
    if (it->second->service) {
      it->second->service->cancelAll();
    }
    for (auto& [_, entry] : it->second->pending) {
      if (entry.cbHandle) {
        LuaVmRuntime::releaseCallbackHandle(entry.cbHandle);
      }
    }
    it->second->pending.clear();
  }
  map.erase(it);
}

}  // namespace gridlock::lua_host
