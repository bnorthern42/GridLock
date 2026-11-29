/**
 * @file RemoteTargetConfig.cpp
 * @brief Implementation of remote endpoint range expansion and `remote.toml` preset persistence.
 */

#include "RemoteTargetConfig.hpp"

#include <optional>
#include <string>

#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>
#include <QTextStream>
#include <toml++/toml.hpp>

namespace gridlock {

QList<RemoteTargetSpec> RemoteTargetConfig::expandRemoteEndpoints(
    const QString& specText,
    const QString& localSymbolBinary,
    const QString& gdbBinary,
    bool extendedRemote,
    const QList<QPair<QString, QString>>& pathSubstitutions) {
  QList<RemoteTargetSpec> specs;
  const QString trimmedSpec = specText.trimmed();
  if (trimmedSpec.isEmpty()) return {};

  const QString cleanSym = localSymbolBinary.trimmed();
  const QString cleanGdb = gdbBinary.trimmed().isEmpty()
                               ? QStringLiteral("gdb")
                               : gdbBinary.trimmed();

  const QStringList segments = trimmedSpec.split(QLatin1Char(','));
  for (const QString& rawSeg : segments) {
    const QString seg = rawSeg.trimmed();
    if (seg.isEmpty()) return {};
    const int colonIdx = seg.lastIndexOf(QLatin1Char(':'));
    if (colonIdx < 0) return {};

    QString host = seg.left(colonIdx).trimmed();
    if (host.isEmpty()) host = QStringLiteral("localhost");
    if (host.contains(QRegularExpression(QStringLiteral("\\s")))) return {};

    const QString portPart = seg.mid(colonIdx + 1).trimmed();
    if (portPart.isEmpty()) return {};

    int startPort = -1;
    int endPort = -1;
    if (portPart.contains(QStringLiteral(".."))) {
      const QStringList bounds = portPart.split(QStringLiteral(".."));
      if (bounds.size() != 2) return {};
      bool ok1 = false;
      bool ok2 = false;
      startPort = bounds[0].trimmed().toInt(&ok1);
      endPort = bounds[1].trimmed().toInt(&ok2);
      if (!ok1 || !ok2) return {};
    } else if (portPart.contains(QLatin1Char('-'))) {
      const QStringList bounds = portPart.split(QLatin1Char('-'));
      if (bounds.size() != 2) return {};
      bool ok1 = false;
      bool ok2 = false;
      startPort = bounds[0].trimmed().toInt(&ok1);
      endPort = bounds[1].trimmed().toInt(&ok2);
      if (!ok1 || !ok2) return {};
    } else {
      bool ok = false;
      startPort = portPart.toInt(&ok);
      if (!ok) return {};
      endPort = startPort;
    }

    if (startPort < 1 || startPort > 65535 || endPort < 1 || endPort > 65535 ||
        startPort > endPort || (endPort - startPort) > 1024) {
      return {};
    }

    for (int p = startPort; p <= endPort; ++p) {
      RemoteTargetSpec item;
      item.endpoint = QStringLiteral("%1:%2").arg(host).arg(p);
      item.localSymbolBinary = cleanSym;
      item.gdbBinary = cleanGdb;
      item.extendedRemote = extendedRemote;
      item.mpiRank = specs.size();
      item.pathSubstitutions = pathSubstitutions;
      specs.append(item);
    }
  }
  return specs;
}

bool RemoteTargetConfig::loadRemoteTomlPreset(const QString& filePath,
                                              RemoteTargetDialogState* outState,
                                              QString* outError) {
  auto fail = [&](const QString& msg) {
    if (outError) *outError = msg;
    return false;
  };
  const QString trimmedPath = filePath.trimmed();
  if (trimmedPath.isEmpty() || !QFileInfo::exists(trimmedPath)) {
    return fail(QStringLiteral("File not found: %1").arg(trimmedPath));
  }
  toml::table root;
  try {
    root = toml::parse_file(trimmedPath.toStdString());
  } catch (const toml::parse_error& err) {
    const auto desc = err.description();
    return fail(QStringLiteral("TOML syntax error: %1")
                    .arg(QString::fromUtf8(desc.data(), static_cast<qsizetype>(desc.size()))));
  }

  if (const auto verNode = root["version"]; verNode) {
    const auto verInt = verNode.value<int64_t>();
    if (!verInt.has_value() || *verInt != 1) {
      return fail(QStringLiteral("Unsupported remote.toml version (expected version = 1)"));
    }
  }
  const toml::table* targetTbl = root["target"].as_table();
  if (!targetTbl) return fail(QStringLiteral("Missing required [target] table in remote.toml"));

  const toml::node* epNode = targetTbl->get("endpoints");
  if (!epNode) return fail(QStringLiteral("Missing required target.endpoints field in remote.toml"));

  QString endpointsStr;
  if (const auto epStr = epNode->value<std::string>(); epStr.has_value()) {
    endpointsStr = QString::fromStdString(*epStr).trimmed();
  } else if (const toml::array* epArr = epNode->as_array()) {
    QStringList items;
    for (const toml::node& elem : *epArr) {
      const auto s = elem.value<std::string>();
      if (!s.has_value() || QString::fromStdString(*s).trimmed().isEmpty()) {
        return fail(QStringLiteral("target.endpoints array must contain non-empty host:port strings"));
      }
      items.append(QString::fromStdString(*s).trimmed());
    }
    if (items.isEmpty()) return fail(QStringLiteral("target.endpoints array must not be empty"));
    endpointsStr = items.join(QStringLiteral(", "));
  } else {
    return fail(QStringLiteral("Invalid target.endpoints type (expected string or string array)"));
  }

  bool extendedRemote = false;
  if (const toml::node* protoNode = targetTbl->get("protocol_mode")) {
    const auto protoStr = protoNode->value<std::string>();
    if (!protoStr.has_value()) {
      return fail(QStringLiteral("Invalid target.protocol_mode type (expected 'remote' or 'extended-remote')"));
    }
    const QString proto = QString::fromStdString(*protoStr).trimmed();
    if (proto == QStringLiteral("remote")) extendedRemote = false;
    else if (proto == QStringLiteral("extended-remote")) extendedRemote = true;
    else return fail(QStringLiteral("Invalid target.protocol_mode '%1' (expected 'remote' or 'extended-remote')").arg(proto));
  }

  const QString targetName = QString::fromStdString(
      targetTbl->get_as<std::string>("name") ? targetTbl->get_as<std::string>("name")->get() : std::string()).trimmed();
  const QString symBin = QString::fromStdString(
      targetTbl->get_as<std::string>("symbol_binary") ? targetTbl->get_as<std::string>("symbol_binary")->get() : std::string()).trimmed();
  QString gdbBin = QString::fromStdString(
      targetTbl->get_as<std::string>("gdb_binary") ? targetTbl->get_as<std::string>("gdb_binary")->get() : std::string("gdb")).trimmed();
  if (gdbBin.isEmpty()) gdbBin = QStringLiteral("gdb");
  const bool autoConnect = targetTbl->get_as<bool>("auto_connect") ? targetTbl->get_as<bool>("auto_connect")->get() : false;

  QList<QPair<QString, QString>> pathSubs;
  if (const toml::node* pathsNode = root.get("paths")) {
    const toml::table* pathsTbl = pathsNode->as_table();
    if (!pathsTbl) return fail(QStringLiteral("Invalid [paths] section in remote.toml (expected table)"));
    if (const toml::node* subNode = pathsTbl->get("substitute")) {
      const toml::array* subArr = subNode->as_array();
      if (!subArr) return fail(QStringLiteral("Invalid paths.substitute field (expected array of { from, to } tables)"));
      for (const toml::node& entry : *subArr) {
        const toml::table* pairTbl = entry.as_table();
        if (!pairTbl) return fail(QStringLiteral("Each paths.substitute entry must be an inline table { from = '...', to = '...' }"));
        const auto fromVal = pairTbl->get("from") ? pairTbl->get("from")->value<std::string>() : std::nullopt;
        const auto toVal = pairTbl->get("to") ? pairTbl->get("to")->value<std::string>() : std::nullopt;
        const QString fromStr = fromVal.has_value() ? QString::fromStdString(*fromVal).trimmed() : QString();
        const QString toStr = toVal.has_value() ? QString::fromStdString(*toVal).trimmed() : QString();
        if (fromStr.isEmpty() || toStr.isEmpty() || fromStr.contains(QLatin1Char('\n')) || toStr.contains(QLatin1Char('\n'))) {
          return fail(QStringLiteral("paths.substitute entries require non-empty 'from' and 'to' paths"));
        }
        pathSubs.append({fromStr, toStr});
      }
    }
  }

  if (expandRemoteEndpoints(endpointsStr, symBin, gdbBin, extendedRemote, pathSubs).isEmpty()) {
    return fail(QStringLiteral("Invalid target.endpoints '%1' (expected host:port or host:start..end)").arg(endpointsStr));
  }

  if (outState) {
    RemoteTargetDialogState st;
    st.targetName = targetName;
    st.endpoints = endpointsStr;
    st.localSymbolBinary = symBin;
    st.gdbBinary = gdbBin;
    st.extendedRemote = extendedRemote;
    st.autoConnect = autoConnect;
    st.remoteTabActive = true;
    st.initialized = true;
    st.pathSubstitutions = pathSubs;
    *outState = st;
  }
  if (outError) outError->clear();
  return true;
}

bool RemoteTargetConfig::saveRemoteTomlPreset(const QString& filePath,
                                              const RemoteTargetDialogState& state,
                                              QString* outError) {
  auto escToml = [](const QString& raw) {
    QString out;
    out.reserve(raw.size());
    for (const QChar ch : raw) {
      const ushort code = ch.unicode();
      if (ch == QLatin1Char('\\')) out += QStringLiteral("\\\\");
      else if (ch == QLatin1Char('"')) out += QStringLiteral("\\\"");
      else if (ch == QLatin1Char('\n')) out += QStringLiteral("\\n");
      else if (ch == QLatin1Char('\r')) out += QStringLiteral("\\r");
      else if (ch == QLatin1Char('\t')) out += QStringLiteral("\\t");
      else if (ch == QLatin1Char('\b')) out += QStringLiteral("\\b");
      else if (ch == QLatin1Char('\f')) out += QStringLiteral("\\f");
      else if (code < 0x20 || code == 0x7F) {
        out += QStringLiteral("\\u%1").arg(code, 4, 16, QLatin1Char('0'));
      } else {
        out += ch;
      }
    }
    return out;
  };
  if (expandRemoteEndpoints(state.endpoints, state.localSymbolBinary, state.gdbBinary, state.extendedRemote).isEmpty()) {
    if (outError) *outError = QStringLiteral("Cannot export invalid endpoint specification.");
    return false;
  }
  QSaveFile out(filePath);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
    if (outError) *outError = QStringLiteral("Cannot write to %1").arg(filePath);
    return false;
  }
  QTextStream ts(&out);
  ts << "version = 1\n\n[target]\n";
  if (!state.targetName.trimmed().isEmpty()) ts << "name = \"" << escToml(state.targetName.trimmed()) << "\"\n";
  ts << "endpoints = \"" << escToml(state.endpoints.trimmed()) << "\"\n"
     << "symbol_binary = \"" << escToml(state.localSymbolBinary.trimmed()) << "\"\n"
     << "gdb_binary = \"" << escToml(state.gdbBinary.trimmed().isEmpty() ? QStringLiteral("gdb") : state.gdbBinary.trimmed()) << "\"\n"
     << "protocol_mode = \"" << (state.extendedRemote ? QStringLiteral("extended-remote") : QStringLiteral("remote")) << "\"\n"
     << "auto_connect = " << (state.autoConnect ? QStringLiteral("true") : QStringLiteral("false")) << "\n";
  if (!state.pathSubstitutions.isEmpty()) {
    ts << "\n[paths]\nsubstitute = [\n";
    for (int i = 0; i < state.pathSubstitutions.size(); ++i) {
      ts << "  { from = \"" << escToml(state.pathSubstitutions[i].first) << "\", to = \""
         << escToml(state.pathSubstitutions[i].second) << "\" }"
         << (i + 1 < state.pathSubstitutions.size() ? "," : "") << "\n";
    }
    ts << "]\n";
  }
  if (!out.commit()) {
    if (outError) *outError = QStringLiteral("Failed committing %1").arg(filePath);
    return false;
  }
  if (outError) outError->clear();
  return true;
}

}  // namespace gridlock
