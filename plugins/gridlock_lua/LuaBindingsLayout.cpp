/**
 * @file LuaBindingsLayout.cpp
 * @brief Lua `gl.layout.*` (and `gl.ui.panes.*` alias) bindings for querying, moving, popping out,
 *        and redocking detachable Git panes via safe QMetaObject invocation on the host controller.
 */

#include "LuaBindingHelpers.hpp"

#include <QCoreApplication>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

namespace gridlock::lua_host {

namespace {

constexpr const char* kControllerProp = "_gridlock_pane_layout_controller";

QObject* hostLayoutController() {
  QCoreApplication* app = QCoreApplication::instance();
  if (!app) return nullptr;
  return app->property(kControllerProp).value<QObject*>();
}

bool readOptionalStringArg(lua_State* L, int idx, QString* out) {
  if (!lua_isstring(L, idx)) return false;
  size_t len = 0u;
  const char* raw = lua_tolstring(L, idx, &len);
  if (!raw) return false;
  *out = QString::fromUtf8(raw, static_cast<qsizetype>(len)).trimmed();
  return !out->isEmpty();
}

int pushFalseWithError(lua_State* L, const QString& err) {
  lua_pushboolean(L, 0);
  const QByteArray utf8 = err.toUtf8();
  lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
  return 2;
}

int pushNilWithError(lua_State* L, const QString& err) {
  lua_pushnil(L);
  const QByteArray utf8 = err.toUtf8();
  lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
  return 2;
}

int lLayoutListPanes(lua_State* L) {
  lua_newtable(L);
  QObject* ctrl = hostLayoutController();
  if (!ctrl) return 1;
  QStringList ids;
  const bool ok = QMetaObject::invokeMethod(
      ctrl, "listPanes", Qt::DirectConnection, Q_RETURN_ARG(QStringList, ids));
  if (!ok) return 1;
  int idx = 1;
  for (const QString& id : ids) {
    const QByteArray utf8 = id.toUtf8();
    lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int lLayoutGetPaneLocation(lua_State* L) {
  QString paneId;
  if (!readOptionalStringArg(L, 1, &paneId)) {
    return pushNilWithError(L, QStringLiteral("gl.layout.get_pane_location: pane_id must be a non-empty string"));
  }
  QObject* ctrl = hostLayoutController();
  if (!ctrl) {
    return pushNilWithError(L, QStringLiteral("gl.layout.get_pane_location: layout controller unavailable"));
  }
  QVariantMap res;
  const bool invoked = QMetaObject::invokeMethod(
      ctrl, "getPaneLocation", Qt::DirectConnection,
      Q_RETURN_ARG(QVariantMap, res), Q_ARG(QString, paneId));
  if (!invoked) {
    return pushNilWithError(L, QStringLiteral("gl.layout.get_pane_location: host invocation failed"));
  }
  if (!res.value(QStringLiteral("ok")).toBool()) {
    const QString err = res.value(QStringLiteral("error"), QStringLiteral("unknown pane id")).toString();
    return pushNilWithError(L, err);
  }
  const QByteArray loc = res.value(QStringLiteral("location")).toString().toUtf8();
  lua_pushlstring(L, loc.constData(), static_cast<size_t>(loc.size()));
  return 1;
}

int lLayoutMovePane(lua_State* L) {
  QString paneId;
  if (!readOptionalStringArg(L, 1, &paneId)) {
    return pushFalseWithError(L, QStringLiteral("gl.layout.move_pane: pane_id must be a non-empty string"));
  }
  QString area;
  if (!readOptionalStringArg(L, 2, &area)) {
    return pushFalseWithError(
        L, QStringLiteral("gl.layout.move_pane: area must be one of bottom, left, right, or floating"));
  }
  QObject* ctrl = hostLayoutController();
  if (!ctrl) {
    return pushFalseWithError(L, QStringLiteral("gl.layout.move_pane: layout controller unavailable"));
  }
  QVariantMap res;
  const bool invoked = QMetaObject::invokeMethod(
      ctrl, "movePane", Qt::DirectConnection,
      Q_RETURN_ARG(QVariantMap, res), Q_ARG(QString, paneId), Q_ARG(QString, area));
  if (!invoked) {
    return pushFalseWithError(L, QStringLiteral("gl.layout.move_pane: host invocation failed"));
  }
  if (!res.value(QStringLiteral("ok")).toBool()) {
    return pushFalseWithError(
        L, res.value(QStringLiteral("error"), QStringLiteral("move failed")).toString());
  }
  lua_pushboolean(L, 1);
  return 1;
}

int invokeSinglePaneAction(lua_State* L, const char* luaName, const char* slotName) {
  QString paneId;
  if (!readOptionalStringArg(L, 1, &paneId)) {
    return pushFalseWithError(
        L, QStringLiteral("%1: pane_id must be a non-empty string").arg(QLatin1String(luaName)));
  }
  QObject* ctrl = hostLayoutController();
  if (!ctrl) {
    return pushFalseWithError(
        L, QStringLiteral("%1: layout controller unavailable").arg(QLatin1String(luaName)));
  }
  QVariantMap res;
  const bool invoked = QMetaObject::invokeMethod(
      ctrl, slotName, Qt::DirectConnection,
      Q_RETURN_ARG(QVariantMap, res), Q_ARG(QString, paneId));
  if (!invoked) {
    return pushFalseWithError(
        L, QStringLiteral("%1: host invocation failed").arg(QLatin1String(luaName)));
  }
  if (!res.value(QStringLiteral("ok")).toBool()) {
    return pushFalseWithError(
        L, res.value(QStringLiteral("error"), QStringLiteral("operation failed")).toString());
  }
  lua_pushboolean(L, 1);
  return 1;
}

int lLayoutPopOut(lua_State* L) {
  return invokeSinglePaneAction(L, "gl.layout.pop_out", "popOutPane");
}

int lLayoutRedock(lua_State* L) {
  return invokeSinglePaneAction(L, "gl.layout.redock", "redockPane");
}

}  // namespace

void registerLuaLayoutBindings(lua_State* L, LuaVmRuntime* /*rt*/, int glTableIdx) {
  static const luaL_Reg kLayoutFuncs[] = {
      {"list_panes", lLayoutListPanes},
      {"get_pane_location", lLayoutGetPaneLocation},
      {"move_pane", lLayoutMovePane},
      {"pop_out", lLayoutPopOut},
      {"redock", lLayoutRedock},
      {nullptr, nullptr},
  };

  lua_newtable(L);
  const int layoutIdx = lua_gettop(L);
  for (const luaL_Reg* r = kLayoutFuncs; r->name != nullptr; ++r) {
    lua_pushcfunction(L, r->func);
    lua_setfield(L, layoutIdx, r->name);
  }

  // Expose as `gl.layout` and alias as `gl.ui.panes` if `gl.ui` is registered.
  lua_getfield(L, glTableIdx, "ui");
  if (lua_istable(L, -1)) {
    lua_pushvalue(L, layoutIdx);
    lua_setfield(L, -2, "panes");
  }
  lua_pop(L, 1);

  lua_setfield(L, glTableIdx, "layout");
}

}  // namespace gridlock::lua_host
