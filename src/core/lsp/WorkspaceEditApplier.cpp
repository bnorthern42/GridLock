/**
 * @file WorkspaceEditApplier.cpp
 * @brief Implementation of `textDocument/codeAction` protocol helpers and transactional `WorkspaceEditApplier`.
 */

#include "WorkspaceEditApplier.hpp"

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

struct ResolvedByteEdit {
  size_t startByte = 0;
  size_t endByte = 0;
  size_t originalIndex = 0;
  std::string replacementUtf8;
};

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

[[nodiscard]] bool resolveAndSortByteEdits(const editor::BufferEngine& engine,
                                           const QVector<LspTextEdit>& edits,
                                           std::vector<ResolvedByteEdit>* outSorted,
                                           QString* outError) {
  outSorted->clear();
  outSorted->reserve(static_cast<size_t>(edits.size()));
  for (qsizetype i = 0; i < edits.size(); ++i) {
    const LspTextEdit& te = edits.at(i);
    size_t s = WorkspaceEditApplier::lspPositionToByteOffset(engine, te.range.start);
    size_t e = WorkspaceEditApplier::lspPositionToByteOffset(engine, te.range.end);
    if (e < s) std::swap(s, e);
    outSorted->push_back(ResolvedByteEdit{
        .startByte = s,
        .endByte = e,
        .originalIndex = static_cast<size_t>(i),
        .replacementUtf8 = te.newText.toStdString(),
    });
  }

  // Sort ascending first to detect overlapping edits, then reverse to descending bottom-up order.
  std::stable_sort(outSorted->begin(), outSorted->end(),
                   [](const ResolvedByteEdit& a, const ResolvedByteEdit& b) {
                     if (a.startByte != b.startByte) return a.startByte < b.startByte;
                     if (a.endByte != b.endByte) return a.endByte < b.endByte;
                     return a.originalIndex < b.originalIndex;
                   });
  for (size_t i = 1; i < outSorted->size(); ++i) {
    if ((*outSorted)[i].startByte < (*outSorted)[i - 1].endByte) {
      if (outError) {
        *outError = QStringLiteral("WorkspaceEdit contains overlapping TextEdit ranges.");
      }
      return false;
    }
  }

  // Reverse so edits at higher byte offsets apply first; for same-offset pure insertions,
  // preserve LSP array order by applying later insertions before earlier ones at that offset.
  std::reverse(outSorted->begin(), outSorted->end());
  return true;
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
      // Ignore non-TextDocumentEdit resource ops (`kind: create/rename/delete`) safely if absent `textDocument`.
      if (!entryObj.contains(QStringLiteral("textDocument"))) continue;
      const QJsonObject td = entryObj.value(QStringLiteral("textDocument")).toObject();
      const QString uri = td.value(QStringLiteral("uri")).toString();
      if (uri.isEmpty()) continue;
      LspTextDocumentEdit docEdit;
      docEdit.uri = uri;
      docEdit.filePath = lsp_code_action::normalizeUriOrPath(uri);
      if (td.contains(QStringLiteral("version")) && !td.value(QStringLiteral("version")).isNull()) {
        docEdit.expectedVersion = td.value(QStringLiteral("version")).toInt();
      }
      docEdit.edits = parseTextEditArray(entryObj.value(QStringLiteral("edits")).toArray());
      if (!docEdit.edits.isEmpty()) out.documentEdits.append(std::move(docEdit));
    }
    return out;
  }

  if (obj.contains(QStringLiteral("changes")) && obj.value(QStringLiteral("changes")).isObject()) {
    const QJsonObject changesObj = obj.value(QStringLiteral("changes")).toObject();
    QStringList uris = changesObj.keys();
    uris.sort();
    for (const QString& uri : uris) {
      LspTextDocumentEdit docEdit;
      docEdit.uri = uri;
      docEdit.filePath = lsp_code_action::normalizeUriOrPath(uri);
      docEdit.edits = parseTextEditArray(changesObj.value(uri).toArray());
      if (!docEdit.edits.isEmpty()) out.documentEdits.append(std::move(docEdit));
    }
  }
  return out;
}

QJsonObject LspWorkspaceEdit::toJson() const {
  QJsonArray docChanges;
  for (const auto& doc : documentEdits) {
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
    lines.append(QStringLiteral(" Workspace edit will be resolved on selection (codeAction/resolve)."));
  } else if (!commandId.isEmpty()) {
    lines.append(QStringLiteral("Command: %1").arg(commandId));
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
  }
  if (local.isEmpty()) return {};
  const QFileInfo fi(local);
  if (fi.exists()) {
    const QString canon = fi.canonicalFilePath();
    if (!canon.isEmpty()) return canon;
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
  if (params.contains(QStringLiteral("edit")) && params.value(QStringLiteral("edit")).isObject()) {
    return LspWorkspaceEdit::fromJson(params.value(QStringLiteral("edit")).toObject());
  }
  return LspWorkspaceEdit::fromJson(params);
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

size_t WorkspaceEditApplier::lspPositionToByteOffset(const editor::BufferEngine& engine,
                                                      LspPosition pos) {
  if (engine.line_count() == 0) return 0;
  if (pos.line < 0) return 0;
  const size_t zeroLine = static_cast<size_t>(pos.line);
  if (zeroLine >= engine.line_count()) {
    return engine.byte_length();
  }
  const editor::LineRange lr = engine.line_range(zeroLine);
  if (pos.character <= 0) return lr.start_byte;
  const std::string lineUtf8 = engine.line_text(zeroLine);
  const QString lineUtf16 =
      QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size()));
  const qsizetype clampedChar =
      std::clamp<qsizetype>(pos.character, 0, lineUtf16.size());
  const QByteArray prefixUtf8 = lineUtf16.left(clampedChar).toUtf8();
  return lr.start_byte + static_cast<size_t>(prefixUtf8.size());
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::apply(const LspWorkspaceEdit& workspaceEdit,
                                                              const BufferResolverFn& resolver) {
  ApplyResult result;
  if (workspaceEdit.isEmpty()) {
    result.success = true;
    return result;
  }

  // Coalesce multiple TextDocumentEdit blocks targeting the same canonical file path in sequence,
  // while checking version guards before mutating anything.
  struct StagedDocumentPlan {
    QString filePath;
    editor::BufferEngine* openEngine = nullptr;
    QVector<QVector<LspTextEdit>> editBatches;
    QByteArray originalDiskBytes;
    bool isOpenBuffer = false;
  };

  QVector<StagedDocumentPlan> plans;
  QHash<QString, int> planIndexByPath;

  for (const LspTextDocumentEdit& docEdit : workspaceEdit.documentEdits) {
    const QString path = docEdit.filePath.isEmpty()
                             ? lsp_code_action::normalizeUriOrPath(docEdit.uri)
                             : lsp_code_action::normalizeUriOrPath(docEdit.filePath);
    if (path.isEmpty()) {
      result.errorMessage = QStringLiteral("WorkspaceEdit contains an invalid or empty target URI.");
      return result;
    }

    OpenBufferTarget openTarget{};
    if (resolver) openTarget = resolver(path);

    if (docEdit.expectedVersion.has_value() && openTarget.engine != nullptr &&
        openTarget.documentVersion.has_value() &&
        *docEdit.expectedVersion != *openTarget.documentVersion) {
      result.errorMessage =
          QStringLiteral("Version mismatch for '%1': WorkspaceEdit expects v%2, buffer is at v%3.")
              .arg(QFileInfo(path).fileName())
              .arg(*docEdit.expectedVersion)
              .arg(*openTarget.documentVersion);
      return result;
    }

    int planIdx = planIndexByPath.value(path, -1);
    if (planIdx < 0) {
      StagedDocumentPlan plan;
      plan.filePath = path;
      plan.openEngine = openTarget.engine;
      plan.isOpenBuffer = (openTarget.engine != nullptr);
      if (!plan.isOpenBuffer) {
        QFile f(path);
        if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
          result.errorMessage =
              QStringLiteral("Target workspace file '%1' could not be opened for reading.")
                  .arg(path);
          return result;
        }
        plan.originalDiskBytes = f.readAll();
      }
      planIdx = static_cast<int>(plans.size());
      planIndexByPath.insert(path, planIdx);
      plans.append(std::move(plan));
    }
    plans[planIdx].editBatches.append(docEdit.edits);
  }

  // Pre-validate every open buffer batch and compute updated disk payloads in temporary BufferEngines
  // before committing a single mutation to open buffers or disk.
  struct DiskCommitPayload {
    QString filePath;
    QByteArray updatedBytes;
    int editCount = 0;
  };
  QVector<DiskCommitPayload> stagedDiskCommits;

  for (const StagedDocumentPlan& plan : plans) {
    if (plan.isOpenBuffer) {
      // Simulate on a scratch BufferEngine if there are multiple sequential batches, or validate directly.
      editor::BufferEngine scratch(plan.openEngine->text());
      for (const QVector<LspTextEdit>& batch : plan.editBatches) {
        std::vector<ResolvedByteEdit> sorted;
        if (!resolveAndSortByteEdits(scratch, batch, &sorted, &result.errorMessage)) {
          return result;
        }
        for (const auto& re : sorted) {
          scratch.replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
        }
      }
    } else {
      editor::BufferEngine diskScratch(
          std::string_view(plan.originalDiskBytes.constData(),
                           static_cast<size_t>(plan.originalDiskBytes.size())));
      int fileEditCount = 0;
      for (const QVector<LspTextEdit>& batch : plan.editBatches) {
        std::vector<ResolvedByteEdit> sorted;
        if (!resolveAndSortByteEdits(diskScratch, batch, &sorted, &result.errorMessage)) {
          return result;
        }
        for (const auto& re : sorted) {
          diskScratch.replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
          ++fileEditCount;
        }
      }
      const std::string updatedUtf8 = diskScratch.text();
      stagedDiskCommits.append(DiskCommitPayload{
          .filePath = plan.filePath,
          .updatedBytes =
              QByteArray(updatedUtf8.data(), static_cast<qsizetype>(updatedUtf8.size())),
          .editCount = fileEditCount,
      });
    }
  }

  // Phase 1: Commit open BufferEngine transactions inside single compound undo groups.
  QVector<editor::BufferEngine*> committedOpenEngines;
  for (const StagedDocumentPlan& plan : plans) {
    if (!plan.isOpenBuffer || plan.openEngine == nullptr) continue;
    editor::BufferEngine* eng = plan.openEngine;
    eng->seal_undo_coalescing();
    eng->begin_undo_group();
    int bufEdits = 0;
    for (const QVector<LspTextEdit>& batch : plan.editBatches) {
      std::vector<ResolvedByteEdit> sorted;
      QString unusedErr;
      (void)resolveAndSortByteEdits(*eng, batch, &sorted, &unusedErr);
      for (const auto& re : sorted) {
        eng->replace_range(re.startByte, re.endByte - re.startByte, re.replacementUtf8);
        ++bufEdits;
      }
    }
    eng->end_undo_group();
    eng->seal_undo_coalescing();
    if (bufEdits > 0) {
      committedOpenEngines.append(eng);
      result.appliedEditCount += bufEdits;
      result.modifiedFiles.append(plan.filePath);
    }
  }

  // Phase 2: Commit unopened disk files atomically via QSaveFile; roll back on error.
  QVector<std::pair<QString, QByteArray>> committedDiskBackups;
  for (const DiskCommitPayload& dc : stagedDiskCommits) {
    QByteArray backup;
    {
      QFile orig(dc.filePath);
      if (orig.open(QIODevice::ReadOnly)) backup = orig.readAll();
    }
    QSaveFile saveFile(dc.filePath);
    if (!saveFile.open(QIODevice::WriteOnly) ||
        saveFile.write(dc.updatedBytes) != dc.updatedBytes.size() || !saveFile.commit()) {
      result.errorMessage =
          QStringLiteral("Failed to write WorkspaceEdit changes to '%1'.").arg(dc.filePath);
      for (const auto& [prevPath, prevBytes] : committedDiskBackups) {
        QSaveFile rollbackFile(prevPath);
        if (rollbackFile.open(QIODevice::WriteOnly)) {
          rollbackFile.write(prevBytes);
          rollbackFile.commit();
        }
      }
      for (editor::BufferEngine* eng : committedOpenEngines) {
        (void)eng->undo();
      }
      result.modifiedFiles.clear();
      result.modifiedDiskFiles.clear();
      result.appliedEditCount = 0;
      return result;
    }
    committedDiskBackups.append({dc.filePath, std::move(backup)});
    result.appliedEditCount += dc.editCount;
    result.modifiedFiles.append(dc.filePath);
    result.modifiedDiskFiles.append(dc.filePath);
  }

  result.success = true;
  return result;
}

namespace {

struct RegisteredBufferEntry {
  QString normalizedPath;
  editor::BufferEngine* engine = nullptr;
  WorkspaceEditApplier::VersionProviderFn versionProvider;
};

std::mutex& registeredBuffersMutex() {
  static std::mutex s_mutex;
  return s_mutex;
}

QVector<RegisteredBufferEntry>& registeredBuffersList() {
  static QVector<RegisteredBufferEntry> s_entries;
  return s_entries;
}

[[nodiscard]] std::optional<int> defaultOpenDocumentVersion(const QString& normPath) {
  if (normPath.isEmpty()) return std::nullopt;
  if (FortlsLspClient::isFortranFile(normPath)) {
    const int ver = FortlsLspClient::instance().documentVersion(normPath);
    return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
  }
  const int ver = ClangdLspClient::instance().documentVersion(normPath);
  return (ver > 0) ? std::optional<int>(ver) : std::nullopt;
}

}  // namespace

void WorkspaceEditApplier::registerOpenBuffer(const QString& filePath,
                                              editor::BufferEngine* engine,
                                              VersionProviderFn versionProvider) {
  if (engine == nullptr) return;
  const QString norm = lsp_code_action::normalizeUriOrPath(filePath);
  std::lock_guard<std::mutex> lock(registeredBuffersMutex());
  auto& list = registeredBuffersList();
  list.erase(std::remove_if(list.begin(), list.end(),
                            [engine](const RegisteredBufferEntry& e) { return e.engine == engine; }),
             list.end());
  if (!norm.isEmpty()) {
    list.append(RegisteredBufferEntry{norm, engine, std::move(versionProvider)});
  }
}

void WorkspaceEditApplier::unregisterOpenBuffer(const editor::BufferEngine* engine) {
  if (engine == nullptr) return;
  std::lock_guard<std::mutex> lock(registeredBuffersMutex());
  auto& list = registeredBuffersList();
  list.erase(std::remove_if(list.begin(), list.end(),
                            [engine](const RegisteredBufferEntry& e) { return e.engine == engine; }),
             list.end());
}

WorkspaceEditApplier::ApplyResult WorkspaceEditApplier::applyWithRegisteredBuffers(
    const LspWorkspaceEdit& workspaceEdit,
    const BufferResolverFn& extraResolver) {
  return apply(workspaceEdit,
               [&extraResolver](const QString& normPath) -> OpenBufferTarget {
                 if (extraResolver) {
                   const OpenBufferTarget t = extraResolver(normPath);
                   if (t.engine != nullptr) return t;
                 }
                 editor::BufferEngine* matchedEngine = nullptr;
                 VersionProviderFn verFn;
                 {
                   std::lock_guard<std::mutex> lock(registeredBuffersMutex());
                   const auto& list = registeredBuffersList();
                   for (int i = list.size() - 1; i >= 0; --i) {
                     if (list.at(i).normalizedPath == normPath && list.at(i).engine != nullptr) {
                       matchedEngine = list.at(i).engine;
                       verFn = list.at(i).versionProvider;
                       break;
                     }
                   }
                 }
                 if (matchedEngine != nullptr) {
                   return OpenBufferTarget{
                       .engine = matchedEngine,
                       .documentVersion = verFn ? verFn() : defaultOpenDocumentVersion(normPath),
                   };
                 }
                 return {nullptr, std::nullopt};
               });
}

}  // namespace gridlock::core
