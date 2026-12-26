/**
 * @file WorkspaceEditApplier.cpp
 * @brief Implementation of `textDocument/codeAction` protocol helpers and transactional `WorkspaceEditApplier`.
 */

#include "WorkspaceEditApplier.hpp"
#include "../utils/ErrorLog.hpp"

#include "ClangdLspClient.hpp"
#include "FortlsLspClient.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gridlock::core {

namespace {

[[nodiscard]] bool posLess(LspPosition a, LspPosition b) noexcept {
  return (a.line != b.line) ? (a.line < b.line) : (a.character < b.character);
}

[[nodiscard]] bool posLessOrEqual(LspPosition a, LspPosition b) noexcept {
  return !posLess(b, a);
}

[[nodiscard]] QString rawLocalPathFromUriOrPath(const QString& uriOrPath) {
  const QString trimmed = uriOrPath.trimmed();
  if (trimmed.isEmpty()) return {};
  if (trimmed.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
    QString local = QUrl(trimmed).toLocalFile();
    if (local.isEmpty()) local = QUrl::fromPercentEncoding(trimmed.mid(7).toUtf8());
    return local;
  }
  return trimmed;
}

[[nodiscard]] QVector<LspTextEdit> parseTextEditArray(const QJsonArray& arr) {
  QVector<LspTextEdit> edits;
  edits.reserve(arr.size());
  for (const QJsonValue& val : arr) {
    if (!val.isObject()) continue;
    const QJsonObject obj = val.toObject();
    if (obj.contains(QStringLiteral("range"))) {
      edits.append(LspTextEdit::fromJson(obj));
    } else if (obj.contains(QStringLiteral("insert"))) {
      // Support InsertReplaceEdit fallback by honoring `replace` or `insert`.
      LspTextEdit te;
      te.newText = obj.value(QStringLiteral("newText")).toString();
      const QJsonObject rangeObj = obj.contains(QStringLiteral("replace"))
                                       ? obj.value(QStringLiteral("replace")).toObject()
                                       : obj.value(QStringLiteral("insert")).toObject();
      te.range = LspRange::fromJson(rangeObj);
      edits.append(std::move(te));
    }
  }
  return edits;
}

}  // namespace

LspRange LspRange::fromJson(const QJsonObject& obj) {
  const QJsonObject s = obj.value(QStringLiteral("start")).toObject();
  const QJsonObject e = obj.value(QStringLiteral("end")).toObject();
  LspRange r;
  r.start.line = (std::max)(0, s.value(QStringLiteral("line")).toInt(0));
  r.start.character = (std::max)(0, s.value(QStringLiteral("character")).toInt(0));
  r.end.line = (std::max)(0, e.value(QStringLiteral("line")).toInt(r.start.line));
  r.end.character = (std::max)(0, e.value(QStringLiteral("character")).toInt(r.start.character));
  return r;
}

QJsonObject LspRange::toJson() const {
  return QJsonObject{
      {QStringLiteral("start"),
       QJsonObject{{QStringLiteral("line"), start.line},
                   {QStringLiteral("character"), start.character}}},
      {QStringLiteral("end"),
       QJsonObject{{QStringLiteral("line"), end.line},
                   {QStringLiteral("character"), end.character}}},
  };
}

bool LspRange::overlaps(const LspRange& other) const noexcept {
  // Include point/line intersection so cursor carets on a diagnosed line match its diagnostics.
  if (end.line < other.start.line || other.end.line < start.line) return false;
  if (start == end) {
    if (start.line > other.start.line && start.line < other.end.line) return true;
    if (start.line == other.start.line && start.line == other.end.line) {
      return true;  // Caret anywhere on the same line surfaces quick fixes for that line.
    }
  }
  return posLessOrEqual(start, other.end) && posLessOrEqual(other.start, end);
}

LspTextEdit LspTextEdit::fromJson(const QJsonObject& obj) {
  LspTextEdit te;
  te.range = LspRange::fromJson(obj.value(QStringLiteral("range")).toObject());
  te.newText = obj.value(QStringLiteral("newText")).toString();
  return te;
}

QJsonObject LspTextEdit::toJson() const {
  return QJsonObject{
      {QStringLiteral("range"), range.toJson()},
      {QStringLiteral("newText"), newText},
  };
}

bool LspWorkspaceEdit::isMultiFileOrDestructive() const noexcept {
  if (!resourceOperations.isEmpty()) return true;
  QSet<QString> distinct;
  for (const auto& doc : documentEdits) {
    const QString key = !doc.filePath.isEmpty() ? doc.filePath : doc.uri;
    if (!key.isEmpty()) distinct.insert(key);
    if (distinct.size() > 1) return true;
  }
  return false;
}

int LspWorkspaceEdit::totalEditCount() const noexcept {
  int total = 0;
  for (const auto& doc : documentEdits) total += static_cast<int>(doc.edits.size());
  return total;
}

LspWorkspaceEdit LspWorkspaceEdit::fromJson(const QJsonObject& obj) {
  LspWorkspaceEdit out;
  if (obj.contains(QStringLiteral("documentChanges")) &&
      obj.value(QStringLiteral("documentChanges")).isArray()) {
    const QJsonArray docChanges = obj.value(QStringLiteral("documentChanges")).toArray();
    for (const QJsonValue& entryVal : docChanges) {
      if (!entryVal.isObject()) continue;
      const QJsonObject entryObj = entryVal.toObject();
      const QString kind = entryObj.value(QStringLiteral("kind")).toString().trimmed().toLower();
      if (kind == QLatin1String("create") || kind == QLatin1String("rename") ||
          kind == QLatin1String("delete")) {
        LspResourceOperation op;
        const QJsonObject opts = entryObj.value(QStringLiteral("options")).toObject();
        if (kind == QLatin1String("create")) {
          op.kind = LspResourceOpKind::Create;
          op.uri = entryObj.value(QStringLiteral("uri")).toString();
          op.rawFilePath = rawLocalPathFromUriOrPath(op.uri);
          op.filePath = lsp_code_action::normalizeUriOrPath(op.uri);
          op.overwrite = opts.value(QStringLiteral("overwrite")).toBool(false);
          op.ignoreIfExists = opts.value(QStringLiteral("ignoreIfExists")).toBool(false);
        } else if (kind == QLatin1String("rename")) {
          op.kind = LspResourceOpKind::Rename;
          op.uri = entryObj.value(QStringLiteral("oldUri")).toString();
          op.newUri = entryObj.value(QStringLiteral("newUri")).toString();
          op.rawFilePath = rawLocalPathFromUriOrPath(op.uri);
          op.rawNewFilePath = rawLocalPathFromUriOrPath(op.newUri);
          op.filePath = lsp_code_action::normalizeUriOrPath(op.uri);
          op.newFilePath = lsp_code_action::normalizeUriOrPath(op.newUri);
          op.overwrite = opts.value(QStringLiteral("overwrite")).toBool(false);
          op.ignoreIfExists = opts.value(QStringLiteral("ignoreIfExists")).toBool(false);
        } else {
          op.kind = LspResourceOpKind::Delete;
          op.uri = entryObj.value(QStringLiteral("uri")).toString();
          op.rawFilePath = rawLocalPathFromUriOrPath(op.uri);
          op.filePath = lsp_code_action::normalizeUriOrPath(op.uri);
          op.recursive = opts.value(QStringLiteral("recursive")).toBool(false);
          op.ignoreIfNotExists = opts.value(QStringLiteral("ignoreIfNotExists")).toBool(false);
        }
        const int opIdx = static_cast<int>(out.resourceOperations.size());
        out.resourceOperations.append(std::move(op));
        out.orderedSteps.append(LspDocumentChangeStep{true, opIdx});
        continue;
      }

      if (!entryObj.contains(QStringLiteral("textDocument"))) continue;
      const QJsonObject td = entryObj.value(QStringLiteral("textDocument")).toObject();
      const QString uri = td.value(QStringLiteral("uri")).toString();
      if (uri.isEmpty()) continue;
      LspTextDocumentEdit docEdit;
      docEdit.uri = uri;
      docEdit.rawFilePath = rawLocalPathFromUriOrPath(uri);
      docEdit.filePath = lsp_code_action::normalizeUriOrPath(uri);
      if (td.contains(QStringLiteral("version")) && !td.value(QStringLiteral("version")).isNull()) {
        docEdit.expectedVersion = td.value(QStringLiteral("version")).toInt();
      }
      docEdit.edits = parseTextEditArray(entryObj.value(QStringLiteral("edits")).toArray());
      if (!docEdit.edits.isEmpty()) {
        const int docIdx = static_cast<int>(out.documentEdits.size());
        out.documentEdits.append(std::move(docEdit));
        out.orderedSteps.append(LspDocumentChangeStep{false, docIdx});
      }
    }
    if (!out.isEmpty()) return out;
    if (!docChanges.isEmpty()) {
      glLogWarn("lsp", QStringLiteral("WorkspaceEdit documentChanges yielded 0 valid edits"),
                QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }
  }

  if (obj.contains(QStringLiteral("changes")) && obj.value(QStringLiteral("changes")).isObject()) {
    const QJsonObject changesObj = obj.value(QStringLiteral("changes")).toObject();
    QStringList uris = changesObj.keys();
    uris.sort();
    for (const QString& uri : uris) {
      LspTextDocumentEdit docEdit;
      docEdit.uri = uri;
      docEdit.rawFilePath = rawLocalPathFromUriOrPath(uri);
      docEdit.filePath = lsp_code_action::normalizeUriOrPath(uri);
      docEdit.edits = parseTextEditArray(changesObj.value(uri).toArray());
      if (!docEdit.edits.isEmpty()) {
        const int docIdx = static_cast<int>(out.documentEdits.size());
        out.documentEdits.append(std::move(docEdit));
        out.orderedSteps.append(LspDocumentChangeStep{false, docIdx});
      }
    }
    if (out.isEmpty() && !changesObj.isEmpty()) {
      glLogWarn("lsp", QStringLiteral("WorkspaceEdit changes map yielded 0 valid edits"),
                QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }
  }
  return out;
}

QJsonObject LspWorkspaceEdit::toJson() const {
  QJsonArray docChanges;
  auto emitDocEdit = [&](const LspTextDocumentEdit& doc) {
    QJsonObject td{{QStringLiteral("uri"),
                    doc.uri.isEmpty() ? lsp_code_action::toFileUri(doc.filePath) : doc.uri}};
    if (doc.expectedVersion.has_value()) {
      td.insert(QStringLiteral("version"), *doc.expectedVersion);
    } else {
      td.insert(QStringLiteral("version"), QJsonValue::Null);
    }
    QJsonArray editsArr;
    for (const auto& e : doc.edits) editsArr.append(e.toJson());
    docChanges.append(
        QJsonObject{{QStringLiteral("textDocument"), td}, {QStringLiteral("edits"), editsArr}});
  };
  auto emitResourceOp = [&](const LspResourceOperation& op) {
    if (op.kind == LspResourceOpKind::Create) {
      docChanges.append(QJsonObject{
          {QStringLiteral("kind"), QStringLiteral("create")},
          {QStringLiteral("uri"), op.uri.isEmpty() ? lsp_code_action::toFileUri(op.filePath) : op.uri},
          {QStringLiteral("options"),
           QJsonObject{{QStringLiteral("overwrite"), op.overwrite},
                       {QStringLiteral("ignoreIfExists"), op.ignoreIfExists}}},
      });
    } else if (op.kind == LspResourceOpKind::Rename) {
      docChanges.append(QJsonObject{
          {QStringLiteral("kind"), QStringLiteral("rename")},
          {QStringLiteral("oldUri"), op.uri.isEmpty() ? lsp_code_action::toFileUri(op.filePath) : op.uri},
          {QStringLiteral("newUri"),
           op.newUri.isEmpty() ? lsp_code_action::toFileUri(op.newFilePath) : op.newUri},
          {QStringLiteral("options"),
           QJsonObject{{QStringLiteral("overwrite"), op.overwrite},
                       {QStringLiteral("ignoreIfExists"), op.ignoreIfExists}}},
      });
    } else {
      docChanges.append(QJsonObject{
          {QStringLiteral("kind"), QStringLiteral("delete")},
          {QStringLiteral("uri"), op.uri.isEmpty() ? lsp_code_action::toFileUri(op.filePath) : op.uri},
          {QStringLiteral("options"),
           QJsonObject{{QStringLiteral("recursive"), op.recursive},
                       {QStringLiteral("ignoreIfNotExists"), op.ignoreIfNotExists}}},
      });
    }
  };

  if (!orderedSteps.isEmpty()) {
    for (const auto& step : orderedSteps) {
      if (step.isResourceOp && step.index >= 0 && step.index < resourceOperations.size()) {
        emitResourceOp(resourceOperations.at(step.index));
      } else if (!step.isResourceOp && step.index >= 0 && step.index < documentEdits.size()) {
        emitDocEdit(documentEdits.at(step.index));
      }
    }
  } else {
    for (const auto& op : resourceOperations) emitResourceOp(op);
    for (const auto& doc : documentEdits) emitDocEdit(doc);
  }
  return QJsonObject{{QStringLiteral("documentChanges"), docChanges}};
}

LspCodeActionCategory LspCodeActionItem::classifyKind(const QString& kindStr) noexcept {
  const QString k = kindStr.trimmed().toLower();
  if (k.startsWith(QStringLiteral("refactor"))) return LspCodeActionCategory::Refactor;
  if (k.startsWith(QStringLiteral("source"))) return LspCodeActionCategory::SourceAction;
  return LspCodeActionCategory::QuickFix;
}

QString LspCodeActionItem::categoryDisplayName(LspCodeActionCategory cat) {
  switch (cat) {
    case LspCodeActionCategory::QuickFix:
      return QStringLiteral("Quick Fix");
    case LspCodeActionCategory::Refactor:
      return QStringLiteral("Refactor");
    case LspCodeActionCategory::SourceAction:
      return QStringLiteral("Source Action");
  }
  return QStringLiteral("Quick Fix");
}

QString LspCodeActionItem::previewTooltip() const {
  QStringList lines;
  lines.append(QStringLiteral("[%1] %2%3")
                   .arg(categoryDisplayName(category), title,
                        isPreferred ? QStringLiteral(" (Preferred)") : QString()));
  if (hasEdit && !edit.isEmpty()) {
    for (qsizetype d = 0; d < edit.documentEdits.size() && d < 4; ++d) {
      const auto& doc = edit.documentEdits.at(d);
      const QString base = doc.filePath.isEmpty() ? doc.uri : QFileInfo(doc.filePath).fileName();
      lines.append(QStringLiteral("• %1 (%2 edit%3)")
                       .arg(base)
                       .arg(doc.edits.size())
                       .arg(doc.edits.size() == 1 ? QString() : QStringLiteral("s")));
      for (qsizetype e = 0; e < doc.edits.size() && e < 3; ++e) {
        const auto& te = doc.edits.at(e);
        QString snippet = te.newText;
        snippet.replace(QLatin1Char('\r'), QString());
        snippet.replace(QLatin1Char('\n'), QStringLiteral(" ↵ "));
        if (snippet.size() > 72) snippet = snippet.left(69) + QStringLiteral("...");
        lines.append(QStringLiteral("    L%1:%2 → %3")
                         .arg(te.range.start.line + 1)
                         .arg(te.range.start.character)
                         .arg(snippet.isEmpty() ? QStringLiteral("<delete>") : snippet));
      }
    }
    if (edit.documentEdits.size() > 4) {
      lines.append(QStringLiteral("• ... +%1 more file(s)").arg(edit.documentEdits.size() - 4));
    }
  } else if (needsResolve) {
    lines.append(QStringLiteral("Applies refactoring or fix on selection."));
  } else if (commandId == QLatin1String("clangd.applyTweak")) {
    lines.append(QStringLiteral("Applies C++ refactoring directly in editor."));
  } else if (!commandId.isEmpty()) {
    lines.append(QStringLiteral("Executes server action."));
  }
  return lines.join(QLatin1Char('\n'));
}

namespace lsp_code_action {

QJsonObject buildClientCapabilityJson() {
  return QJsonObject{
      {QStringLiteral("dynamicRegistration"), false},
      {QStringLiteral("isPreferredSupport"), true},
      {QStringLiteral("dataSupport"), true},
      {QStringLiteral("resolveSupport"),
       QJsonObject{{QStringLiteral("properties"),
                    QJsonArray{QStringLiteral("edit"), QStringLiteral("command")}}}},
      {QStringLiteral("codeActionLiteralSupport"),
       QJsonObject{{QStringLiteral("codeActionKind"),
                    QJsonObject{{QStringLiteral("valueSet"),
                                 QJsonArray{
                                     QStringLiteral(""),
                                     QStringLiteral("quickfix"),
                                     QStringLiteral("refactor"),
                                     QStringLiteral("refactor.extract"),
                                     QStringLiteral("refactor.inline"),
                                     QStringLiteral("refactor.rewrite"),
                                     QStringLiteral("source"),
                                     QStringLiteral("source.organizeImports"),
                                     QStringLiteral("source.fixAll"),
                                 }}}}}},
  };
}

QString normalizeUriOrPath(const QString& uriOrPath) {
  const QString trimmed = uriOrPath.trimmed();
  if (trimmed.isEmpty()) return {};
  QString local = trimmed;
  if (trimmed.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
    local = QUrl(trimmed).toLocalFile();
    if (local.isEmpty()) {
      local = QUrl::fromPercentEncoding(trimmed.mid(7).toUtf8());
    }
  }
  if (local.isEmpty()) return {};
  const QFileInfo fi(local);
  if (fi.exists()) {
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty()) return canon;
  }
  const QString canonParent = fi.dir().canonicalPath();
  if (!canonParent.isEmpty() && !fi.fileName().isEmpty()) {
    return QDir::cleanPath(canonParent + QLatin1Char('/') + fi.fileName());
  }
  return QDir::cleanPath(fi.absoluteFilePath());
}

QString toFileUri(const QString& filePath) {
  const QString clean = normalizeUriOrPath(filePath);
  return clean.isEmpty() ? QString() : QUrl::fromLocalFile(clean).toString();
}

QJsonObject buildCodeActionRequestJson(int requestId,
                                       const QString& filePath,
                                       const LspRange& range,
                                       const QVector<LspDiagnostic>& diagnostics,
                                       const QStringList& onlyKinds,
                                       const QJsonArray& rawPublishDiagnostics) {
  QJsonArray diagArr;
  if (!rawPublishDiagnostics.isEmpty()) {
    for (const QJsonValue& rawVal : rawPublishDiagnostics) {
      if (!rawVal.isObject()) continue;
      const QJsonObject rawObj = rawVal.toObject();
      const LspRange dRange = LspRange::fromJson(rawObj.value(QStringLiteral("range")).toObject());
      if (range.overlaps(dRange)) {
        diagArr.append(rawObj);
      }
    }
  } else {
    for (const LspDiagnostic& d : diagnostics) {
      if (d.line <= 0) continue;
      const int zeroLine = d.line - 1;
      const int startCol = (std::max)(0, d.column);
      const int endCol = (std::max)(startCol, d.endColumn);
      const LspRange dRange{{zeroLine, startCol}, {zeroLine, endCol}};
      if (!range.overlaps(dRange)) continue;
      diagArr.append(QJsonObject{
          {QStringLiteral("range"), dRange.toJson()},
          {QStringLiteral("severity"), std::clamp(d.severity, 1, 4)},
          {QStringLiteral("message"), d.message},
      });
    }
  }

  QJsonObject contextObj{
      {QStringLiteral("diagnostics"), diagArr},
      {QStringLiteral("triggerKind"), 1},  // CodeActionTriggerKind.Invoked = 1
  };
  if (!onlyKinds.isEmpty()) {
    QJsonArray onlyArr;
    for (const QString& k : onlyKinds) onlyArr.append(k);
    contextObj.insert(QStringLiteral("only"), onlyArr);
  }

  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("textDocument/codeAction")},
      {QStringLiteral("params"),
       QJsonObject{
           {QStringLiteral("textDocument"), QJsonObject{{QStringLiteral("uri"), toFileUri(filePath)}}},
           {QStringLiteral("range"), range.toJson()},
           {QStringLiteral("context"), contextObj},
       }},
  };
}

QJsonObject buildCodeActionResolveRequestJson(int requestId, const LspCodeActionItem& item) {
  QJsonObject params = item.rawActionJson;
  if (params.isEmpty()) {
    params.insert(QStringLiteral("title"), item.title);
    if (!item.kind.isEmpty()) params.insert(QStringLiteral("kind"), item.kind);
  }
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("codeAction/resolve")},
      {QStringLiteral("params"), params},
  };
}

namespace {

[[nodiscard]] LspCodeActionItem parseSingleCodeActionObject(const QJsonObject& obj) {
  LspCodeActionItem item;
  item.rawActionJson = obj;
  item.title = obj.value(QStringLiteral("title")).toString().trimmed();

  // Distinguish legacy `Command` (`{ title, command: string, arguments?: [...] }`) from `CodeAction`.
  const bool commandIsString = obj.value(QStringLiteral("command")).isString();
  const bool hasCodeActionFields = obj.contains(QStringLiteral("kind")) ||
                                   obj.contains(QStringLiteral("edit")) ||
                                   obj.contains(QStringLiteral("isPreferred")) ||
                                   obj.contains(QStringLiteral("diagnostics")) ||
                                   obj.contains(QStringLiteral("data"));
  if (commandIsString && !hasCodeActionFields) {
    item.isLegacyCommand = true;
    item.commandId = obj.value(QStringLiteral("command")).toString().trimmed();
    item.commandTitle = item.title;
    item.commandArguments = obj.value(QStringLiteral("arguments")).toArray();
    item.kind = QStringLiteral("quickfix");
    item.category = LspCodeActionCategory::QuickFix;
    // Some servers encode a WorkspaceEdit directly as the first argument of a legacy applyEdit Command.
    if (!item.commandArguments.isEmpty() && item.commandArguments.first().isObject()) {
      const QJsonObject firstArg = item.commandArguments.first().toObject();
      if (firstArg.contains(QStringLiteral("changes")) ||
          firstArg.contains(QStringLiteral("documentChanges"))) {
        item.edit = LspWorkspaceEdit::fromJson(firstArg);
        item.hasEdit = !item.edit.isEmpty();
      }
    }
    return item;
  }

  item.kind = obj.value(QStringLiteral("kind")).toString().trimmed();
  item.category = LspCodeActionItem::classifyKind(item.kind);
  item.isPreferred = obj.value(QStringLiteral("isPreferred")).toBool(false);

  if (obj.contains(QStringLiteral("edit")) && obj.value(QStringLiteral("edit")).isObject()) {
    item.edit = LspWorkspaceEdit::fromJson(obj.value(QStringLiteral("edit")).toObject());
    item.hasEdit = !item.edit.isEmpty();
  }

  if (obj.contains(QStringLiteral("command"))) {
    const QJsonValue cmdVal = obj.value(QStringLiteral("command"));
    if (cmdVal.isObject()) {
      const QJsonObject cmdObj = cmdVal.toObject();
      item.commandId = cmdObj.value(QStringLiteral("command")).toString().trimmed();
      item.commandTitle = cmdObj.value(QStringLiteral("title")).toString().trimmed();
      item.commandArguments = cmdObj.value(QStringLiteral("arguments")).toArray();
    } else if (cmdVal.isString()) {
      item.commandId = cmdVal.toString().trimmed();
    }
  }

  item.needsResolve = !item.hasEdit && item.commandId.isEmpty() &&
                      (obj.contains(QStringLiteral("data")) || !obj.contains(QStringLiteral("edit")));
  return item;
}

}  // namespace

QVector<LspCodeActionItem> parseCodeActionsResult(const QJsonValue& resultVal) {
  QVector<LspCodeActionItem> items;
  if (!resultVal.isArray()) return items;
  const QJsonArray arr = resultVal.toArray();
  items.reserve(arr.size());
  for (const QJsonValue& val : arr) {
    if (!val.isObject()) continue;
    const QJsonObject obj = val.toObject();
    // Skip disabled CodeActions (`disabled: { reason: ... }`) per LSP 3.16+.
    if (obj.contains(QStringLiteral("disabled")) && obj.value(QStringLiteral("disabled")).isObject()) {
      continue;
    }
    LspCodeActionItem item = parseSingleCodeActionObject(obj);
    if (!item.title.isEmpty()) items.append(std::move(item));
  }

  // Stable order: QuickFix -> Refactor -> SourceAction, with `isPreferred` floated to top of its group.
  std::stable_sort(items.begin(), items.end(),
                   [](const LspCodeActionItem& a, const LspCodeActionItem& b) {
                     if (a.category != b.category) {
                       return static_cast<uint8_t>(a.category) < static_cast<uint8_t>(b.category);
                     }
                     if (a.isPreferred != b.isPreferred) return a.isPreferred > b.isPreferred;
                     return false;
                   });
  return items;
}

LspCodeActionItem mergeResolvedCodeAction(const LspCodeActionItem& baseItem,
                                          const QJsonValue& resolvedResultVal) {
  if (!resolvedResultVal.isObject()) return baseItem;
  LspCodeActionItem resolved = parseSingleCodeActionObject(resolvedResultVal.toObject());
  if (resolved.title.isEmpty()) resolved.title = baseItem.title;
  if (resolved.kind.isEmpty()) {
    resolved.kind = baseItem.kind;
    resolved.category = baseItem.category;
  }
  if (resolved.commandId.isEmpty() && !baseItem.commandId.isEmpty()) {
    resolved.commandId = baseItem.commandId;
    resolved.commandTitle = baseItem.commandTitle;
    resolved.commandArguments = baseItem.commandArguments;
  }
  if (baseItem.isPreferred) resolved.isPreferred = true;
  resolved.needsResolve = false;
  return resolved;
}

QJsonObject buildExecuteCommandRequestJson(int requestId,
                                           const QString& command,
                                           const QJsonArray& arguments) {
  QJsonObject params{{QStringLiteral("command"), command.trimmed()}};
  if (!arguments.isEmpty()) {
    params.insert(QStringLiteral("arguments"), arguments);
  }
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("method"), QStringLiteral("workspace/executeCommand")},
      {QStringLiteral("params"), params},
  };
}

LspWorkspaceEdit parseWorkspaceApplyEditParams(const QJsonObject& params, QString* outLabel) {
  if (outLabel != nullptr) {
    *outLabel = params.value(QStringLiteral("label")).toString().trimmed();
  }
  const LspWorkspaceEdit out =
      (params.contains(QStringLiteral("edit")) && params.value(QStringLiteral("edit")).isObject())
          ? LspWorkspaceEdit::fromJson(params.value(QStringLiteral("edit")).toObject())
          : LspWorkspaceEdit::fromJson(params);
  if (out.isEmpty()) {
    glLogWarn("lsp", QStringLiteral("workspace/applyEdit params produced empty WorkspaceEdit"),
              QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)));
  }
  return out;
}

QJsonObject buildApplyEditResponseJson(const QJsonValue& requestId,
                                       bool applied,
                                       const QString& failureReason) {
  QJsonObject resultObj{{QStringLiteral("applied"), applied}};
  if (!applied && !failureReason.trimmed().isEmpty()) {
    resultObj.insert(QStringLiteral("failureReason"), failureReason.trimmed());
  }
  return QJsonObject{
      {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
      {QStringLiteral("id"), requestId},
      {QStringLiteral("result"), resultObj},
  };
}

QVector<LspCodeActionItem> synthesizeLocalQuickFixes(const QString& filePath,
                                                     const QString& sourceText,
                                                     const LspRange& range,
                                                     const QVector<LspDiagnostic>& diagnostics) {
  QVector<LspCodeActionItem> out;
  const QString cleanPath = normalizeUriOrPath(filePath);
  const QString uri = toFileUri(cleanPath);
  if (cleanPath.isEmpty()) return out;

  const QStringList lines = sourceText.split(QLatin1Char('\n'));
  const bool isFortran = FortlsLspClient::isFortranFile(cleanPath);

  if (isFortran) {
    int insertLine = 0;
    bool hasImplicitNone = false;
    for (int i = 0; i < lines.size(); ++i) {
      const QString trimmed = lines.at(i).trimmed().toLower();
      if (trimmed.startsWith(QStringLiteral("implicit none"))) {
        hasImplicitNone = true;
        break;
      }
      if (trimmed.startsWith(QStringLiteral("program ")) ||
          trimmed.startsWith(QStringLiteral("module ")) ||
          trimmed.startsWith(QStringLiteral("subroutine ")) ||
          trimmed.startsWith(QStringLiteral("function "))) {
        insertLine = i + 1;
      }
    }
    for (const LspDiagnostic& d : diagnostics) {
      const int zeroLine = d.line - 1;
      if (zeroLine < range.start.line || zeroLine > range.end.line) continue;
      if (!hasImplicitNone &&
          (d.message.contains(QStringLiteral("implicit"), Qt::CaseInsensitive) ||
           d.message.contains(QStringLiteral("undeclared"), Qt::CaseInsensitive) ||
           d.message.contains(QStringLiteral("no implicit type"), Qt::CaseInsensitive))) {
        LspCodeActionItem fix;
        fix.title = QStringLiteral("Insert 'implicit none'");
        fix.kind = QStringLiteral("quickfix");
        fix.category = LspCodeActionCategory::QuickFix;
        fix.isPreferred = true;
        fix.hasEdit = true;
        LspTextDocumentEdit docEdit;
        docEdit.uri = uri;
        docEdit.filePath = cleanPath;
        docEdit.edits.append(LspTextEdit{
            .newText = QStringLiteral("  implicit none\n"),
            .range = LspRange{{insertLine, 0}, {insertLine, 0}},
        });
        fix.edit.documentEdits.append(std::move(docEdit));
        out.append(std::move(fix));
        break;
      }
    }
    return out;
  }

  // C/C++ deterministic missing-#include quick-fix synthesis for common STL / MPI symbols.
  static const QHash<QString, QString> kHeaderBySymbol = {
      {QStringLiteral("vector"), QStringLiteral("<vector>")},
      {QStringLiteral("string"), QStringLiteral("<string>")},
      {QStringLiteral("string_view"), QStringLiteral("<string_view>")},
      {QStringLiteral("optional"), QStringLiteral("<optional>")},
      {QStringLiteral("unique_ptr"), QStringLiteral("<memory>")},
      {QStringLiteral("shared_ptr"), QStringLiteral("<memory>")},
      {QStringLiteral("make_unique"), QStringLiteral("<memory>")},
      {QStringLiteral("make_shared"), QStringLiteral("<memory>")},
      {QStringLiteral("cout"), QStringLiteral("<iostream>")},
      {QStringLiteral("cerr"), QStringLiteral("<iostream>")},
      {QStringLiteral("printf"), QStringLiteral("<cstdio>")},
      {QStringLiteral("uint64_t"), QStringLiteral("<cstdint>")},
      {QStringLiteral("uint32_t"), QStringLiteral("<cstdint>")},
      {QStringLiteral("int64_t"), QStringLiteral("<cstdint>")},
      {QStringLiteral("size_t"), QStringLiteral("<cstddef>")},
      {QStringLiteral("memcpy"), QStringLiteral("<cstring>")},
      {QStringLiteral("MPI_Init"), QStringLiteral("<mpi.h>")},
      {QStringLiteral("MPI_Finalize"), QStringLiteral("<mpi.h>")},
      {QStringLiteral("MPI_Comm_rank"), QStringLiteral("<mpi.h>")},
      {QStringLiteral("MPI_Comm_size"), QStringLiteral("<mpi.h>")},
  };

  int lastIncludeLine = -1;
  for (int i = 0; i < lines.size(); ++i) {
    if (lines.at(i).trimmed().startsWith(QStringLiteral("#include"))) {
      lastIncludeLine = i;
    }
  }
  const int includeInsertLine = (lastIncludeLine >= 0) ? (lastIncludeLine + 1) : 0;

  QSet<QString> addedHeaders;
  static const QRegularExpression kQuotedIdentRe(QStringLiteral(R"(['‘`"]?(?:std::)?([A-Za-z_][A-Za-z0-9_]*)['’`"]?)"));
  for (const LspDiagnostic& d : diagnostics) {
    const int zeroLine = d.line - 1;
    if (zeroLine < range.start.line || zeroLine > range.end.line) continue;
    for (auto it = kHeaderBySymbol.constBegin(); it != kHeaderBySymbol.constEnd(); ++it) {
      if (!d.message.contains(it.key())) continue;
      const QString header = it.value();
      if (addedHeaders.contains(header) || sourceText.contains(header)) continue;
      addedHeaders.insert(header);
      LspCodeActionItem fix;
      fix.title = QStringLiteral("Add #include %1").arg(header);
      fix.kind = QStringLiteral("quickfix");
      fix.category = LspCodeActionCategory::QuickFix;
      fix.isPreferred = (addedHeaders.size() == 1);
      fix.hasEdit = true;
      LspTextDocumentEdit docEdit;
      docEdit.uri = uri;
      docEdit.filePath = cleanPath;
      docEdit.edits.append(LspTextEdit{
          .newText = QStringLiteral("#include %1\n").arg(header),
          .range = LspRange{{includeInsertLine, 0}, {includeInsertLine, 0}},
      });
      fix.edit.documentEdits.append(std::move(docEdit));
      out.append(std::move(fix));
    }
  }
  (void)kQuotedIdentRe;
  return out;
}

}  // namespace lsp_code_action

}  // namespace gridlock::core
