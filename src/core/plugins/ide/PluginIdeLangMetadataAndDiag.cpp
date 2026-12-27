/**
 * @file PluginIdeLangMetadataAndDiag.cpp
 * @brief Implementation of ABI v2.2 Hook 6 (Language Metadata / Identity) and
 *        Hook 7 (Compiler / Tool Diagnostic Parser) with strict trust gating,
 *        built-in ID hijack protection, path-traversal guards, and pre-`dlclose()` teardown.
 */

#include "PluginIdeProviderRegistry.hpp"
#include "../PluginLanguagePackStores.hpp"

#include <QDir>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <cstring>

namespace gridlock::core::plugins {

static_assert(kMaxTotalParsedDiagnostics == GRIDLOCK_IDE_MAX_TOTAL_DIAGNOSTICS,
              "Diagnostic cap must match ABI constant");

namespace {

QString safeUtf8Bounded(const char* raw, size_t maxBytes) {
  if (!raw) return {};
  return QString::fromUtf8(raw, static_cast<qsizetype>(strnlen(raw, maxBytes)));
}

bool hasAnyControlByte(const QString& s) noexcept {
  for (const QChar ch : s) {
    const ushort u = ch.unicode();
    if (u < 0x20u || u == 0x7Fu) return true;
  }
  return false;
}

bool isValidIdentifierSlug(const QString& id) noexcept {
  if (id.isEmpty() || id.size() > 64) return false;
  for (const QChar ch : id) {
    const ushort u = ch.unicode();
    const bool ok = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') ||
                    u == '_' || u == '-' || u == '.' || u == '+';
    if (!ok) return false;
  }
  return true;
}

bool readBoundedStringArray(const char* const* arr, size_t count, size_t maxCount, QStringList& out) {
  out.clear();
  if (count > maxCount || (count > 0u && !arr)) return false;
  for (size_t i = 0u; i < count; ++i) {
    if (!arr[i]) return false;
    const QString item = safeUtf8Bounded(arr[i], 256u).trimmed();
    if (item.isEmpty() || hasAnyControlByte(item)) return false;
    if (!out.contains(item)) out.append(item);
  }
  return true;
}

bool isReservedLanguageMetadataId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("c"),        QStringLiteral("cpp"),      QStringLiteral("c++"),
      QStringLiteral("cxx"),      QStringLiteral("fortran"),  QStringLiteral("rust"),
      QStringLiteral("odin"),     QStringLiteral("zig"),      QStringLiteral("asm"),
      QStringLiteral("nasm"),     QStringLiteral("python"),   QStringLiteral("lua"),
      QStringLiteral("org"),      QStringLiteral("markdown"), QStringLiteral("md"),
      QStringLiteral("json"),     QStringLiteral("toml"),     QStringLiteral("yaml"),
      QStringLiteral("yml"),      QStringLiteral("cmake"),    QStringLiteral("meson"),
      QStringLiteral("make"),     QStringLiteral("makefile"), QStringLiteral("bash"),
      QStringLiteral("sh"),       QStringLiteral("shell"),    QStringLiteral("cuda"),
      QStringLiteral("cu"),       QStringLiteral("glsl"),     QStringLiteral("hlsl"),
      QStringLiteral("xml"),      QStringLiteral("html"),     QStringLiteral("css"),
      QStringLiteral("plaintext"), QStringLiteral("text"),
  };
  return kBuiltins.contains(low);
}

bool isReservedDiagnosticParserId(const QString& low) {
  static const QSet<QString> kBuiltins = {
      QStringLiteral("gcc"),       QStringLiteral("clang"),     QStringLiteral("g++"),
      QStringLiteral("clang++"),   QStringLiteral("msvc"),      QStringLiteral("gfortran"),
      QStringLiteral("ifx"),       QStringLiteral("ifort"),     QStringLiteral("nvfortran"),
      QStringLiteral("ftn"),       QStringLiteral("rustc"),     QStringLiteral("cargo"),
      QStringLiteral("zig"),       QStringLiteral("odin"),      QStringLiteral("cmake"),
      QStringLiteral("meson"),     QStringLiteral("make"),      QStringLiteral("ninja"),
      QStringLiteral("ld"),        QStringLiteral("lld"),       QStringLiteral("collect2"),
      QStringLiteral("as"),        QStringLiteral("gas"),       QStringLiteral("nasm"),
  };
  return kBuiltins.contains(low);
}

void invokeDestroyDiagSafe(gridlock_ide_user_data_destroy_fn_t fn, void* ud) noexcept {
  if (!fn) return;
  try {
    fn(ud);
  } catch (...) {
  }
}

bool normalizeDiagnosticPath(const QString& rawPath,
                             const QString& workingDir,
                             QString* resolvedOut) {
  if (hasAnyControlByte(rawPath) || ide_detail::hasUnsafeControlBytes(rawPath)) return false;
  QString trimmed = rawPath.trimmed();
  if (trimmed.isEmpty()) {
    if (resolvedOut) resolvedOut->clear();
    return true;
  }
  trimmed.replace(QLatin1Char('\\'), QLatin1Char('/'));

  // Reject any path component traversal when no working directory is anchored, or validate
  // strict workspace containment when a working directory is supplied.
  const QStringList parts = trimmed.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  const QString cleanWorkDir = workingDir.trimmed();
  if (!cleanWorkDir.isEmpty()) {
    QString contained;
    if (!ide_detail::validateContainedWorkspacePath(trimmed, cleanWorkDir, &contained, nullptr)) {
      return false;
    }
    if (resolvedOut) *resolvedOut = contained;
    return true;
  }

  if (parts.contains(QStringLiteral(".."))) return false;
  if (resolvedOut) *resolvedOut = QDir::cleanPath(trimmed);
  return true;
}

struct DiagSinkState {
  QString workingDir;
  QVector<PluginParsedDiagnostic>* outDiags = nullptr;
  bool hadRejectedDiagnostic = false;
};

GridLockStatus GRIDLOCK_CALL cbEmitParsedDiagnostic(
    void* sinkCtx, const gridlock_parsed_diagnostic_t* diag) noexcept {
  auto* st = static_cast<DiagSinkState*>(sinkCtx);
  if (!st || !st->outDiags || !diag ||
      diag->struct_size < sizeof(gridlock_parsed_diagnostic_t)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (static_cast<size_t>(st->outDiags->size()) >= GRIDLOCK_IDE_MAX_DIAGNOSTICS_PER_LINE) {
    return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
  }
  if (diag->severity > GRIDLOCK_DIAG_PARSER_INFO || diag->line < 0 || diag->col < 0) {
    st->hadRejectedDiagnostic = true;
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (!diag->message_utf8) {
    st->hadRejectedDiagnostic = true;
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const size_t msgLen = strnlen(diag->message_utf8, GRIDLOCK_IDE_MAX_DIAG_MESSAGE_BYTES + 1u);
  if (msgLen == 0u) {
    st->hadRejectedDiagnostic = true;
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  const size_t clampedMsgLen = std::min<size_t>(msgLen, GRIDLOCK_IDE_MAX_DIAG_MESSAGE_BYTES);
  QString message = QString::fromUtf8(diag->message_utf8, static_cast<qsizetype>(clampedMsgLen)).trimmed();
  message.replace(QLatin1Char('\r'), QLatin1Char(' '));
  message.replace(QLatin1Char('\n'), QLatin1Char(' '));
  if (message.isEmpty()) {
    st->hadRejectedDiagnostic = true;
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  QString code;
  if (diag->code_utf8 && diag->code_utf8[0] != '\0') {
    const size_t codeLen = strnlen(diag->code_utf8, GRIDLOCK_IDE_MAX_DIAG_CODE_BYTES + 1u);
    if (codeLen > GRIDLOCK_IDE_MAX_DIAG_CODE_BYTES) {
      st->hadRejectedDiagnostic = true;
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    code = QString::fromUtf8(diag->code_utf8, static_cast<qsizetype>(codeLen)).trimmed();
    if (hasAnyControlByte(code)) {
      st->hadRejectedDiagnostic = true;
      return GRIDLOCK_ERR_INVALID_ARG;
    }
  }

  QString rawPath;
  if (diag->file_path_utf8 && diag->file_path_utf8[0] != '\0') {
    const size_t pathLen = strnlen(diag->file_path_utf8, 4096u);
    if (pathLen >= 4096u) {
      st->hadRejectedDiagnostic = true;
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    rawPath = QString::fromUtf8(diag->file_path_utf8, static_cast<qsizetype>(pathLen));
  }

  QString resolvedPath;
  if (!normalizeDiagnosticPath(rawPath, st->workingDir, &resolvedPath)) {
    st->hadRejectedDiagnostic = true;
    return GRIDLOCK_ERR_PERMISSION_DENIED;
  }

  PluginParsedDiagnostic record;
  record.filePath = std::move(resolvedPath);
  record.line = diag->line;
  record.column = diag->col;
  switch (diag->severity) {
    case GRIDLOCK_DIAG_PARSER_WARNING:
      record.severity = PluginDiagSeverity::Warning;
      break;
    case GRIDLOCK_DIAG_PARSER_NOTE:
      record.severity = PluginDiagSeverity::Note;
      break;
    case GRIDLOCK_DIAG_PARSER_INFO:
      record.severity = PluginDiagSeverity::Info;
      break;
    case GRIDLOCK_DIAG_PARSER_ERROR:
    default:
      record.severity = PluginDiagSeverity::Error;
      break;
  }
  record.code = std::move(code);
  record.message = std::move(message);
  st->outDiags->append(std::move(record));
  return GRIDLOCK_OK;
}

}  // namespace

size_t PluginIdeProviderRegistry::languageMetadataCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_langMetadataEntries.size();
}

size_t PluginIdeProviderRegistry::diagnosticParserCount() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_diagParserEntries.size();
}

// --- Hook 6: Language Metadata / Identity ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterLanguageMetadata(
    void* hostCtx, const gridlock_lang_metadata_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle || desc->struct_size < sizeof(gridlock_lang_metadata_desc_t) ||
      desc->reserved_flags != 0u || desc->use_spaces_hint > GRIDLOCK_LANG_USE_SPACES_SPACES ||
      desc->tab_width_hint > 16u) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString langId = safeUtf8Bounded(desc->language_id_utf8, 128u).trimmed().toLower();
  const QString displayName = safeUtf8Bounded(desc->display_name_utf8, 128u).trimmed();
  if (!isValidIdentifierSlug(langId) || displayName.isEmpty() || hasAnyControlByte(displayName)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (isReservedLanguageMetadataId(langId)) {
    return GRIDLOCK_ERR_PERMISSION_DENIED;
  }

  QStringList exts;
  QStringList exactNames;
  if (!readBoundedStringArray(desc->extensions_utf8, desc->extension_count,
                              GRIDLOCK_IDE_MAX_EXTENSIONS_PER_PROVIDER, exts) ||
      !readBoundedStringArray(desc->exact_filenames_utf8, desc->exact_filename_count,
                              GRIDLOCK_IDE_MAX_MARKERS_PER_PROVIDER, exactNames) ||
      (exts.isEmpty() && exactNames.isEmpty())) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString lineComment = safeUtf8Bounded(desc->line_comment_prefix_utf8, 32u).trimmed();
  const QString blockStart = safeUtf8Bounded(desc->block_comment_start_utf8, 32u).trimmed();
  const QString blockEnd = safeUtf8Bounded(desc->block_comment_end_utf8, 32u).trimmed();
  if (hasAnyControlByte(lineComment) || hasAnyControlByte(blockStart) || hasAnyControlByte(blockEnd)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  if (blockStart.isEmpty() != blockEnd.isEmpty()) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  QVector<QPair<QString, QString>> brackets;
  if (desc->bracket_pair_count > GRIDLOCK_IDE_MAX_BRACKET_PAIRS ||
      (desc->bracket_pair_count > 0u && !desc->bracket_pairs)) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }
  brackets.reserve(static_cast<qsizetype>(desc->bracket_pair_count));
  for (size_t i = 0u; i < desc->bracket_pair_count; ++i) {
    const QString openTok = safeUtf8Bounded(desc->bracket_pairs[i].open_utf8, 16u);
    const QString closeTok = safeUtf8Bounded(desc->bracket_pairs[i].close_utf8, 16u);
    if (openTok.isEmpty() || closeTok.isEmpty() || hasAnyControlByte(openTok) ||
        hasAnyControlByte(closeTok)) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    brackets.append(qMakePair(openTok, closeTok));
  }

  PluginLanguageMetadataSpec spec;
  spec.languageId = langId;
  spec.displayName = displayName;
  spec.extensions = std::move(exts);
  spec.exactFileNames = std::move(exactNames);
  spec.lineCommentPrefix = lineComment;
  spec.blockCommentStart = blockStart;
  spec.blockCommentEnd = blockEnd;
  spec.tabWidthHint = desc->tab_width_hint;
  spec.useSpacesHint = desc->use_spaces_hint;
  spec.bracketPairs = std::move(brackets);

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    size_t ownedCount = 0u;
    for (const auto& existing : reg->m_langMetadataEntries) {
      if (existing.ownerPluginId == ctx->numericPluginId) ++ownedCount;
      if (existing.key == langId && existing.ownerPluginId != ctx->numericPluginId) {
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
    }
    if (ownedCount >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    if (!PluginLanguageMetadataStore::instance().registerMetadata(std::move(spec))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_langMetadataEntries.push_back(
        OwnedEntry{handle, ctx->numericPluginId, langId, nullptr, nullptr});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterLanguageMetadata(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_langMetadataEntries.begin(); it != reg->m_langMetadataEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_langMetadataEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)PluginLanguageMetadataStore::instance().unregisterMetadata(removed.key);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

// --- Hook 7: Compiler / Tool Diagnostic Parser ---

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbRegisterDiagnosticParser(
    void* hostCtx, const gridlock_diag_parser_desc_t* desc, uint64_t* outHandle) noexcept {
  if (outHandle) *outHandle = GRIDLOCK_IDE_INVALID_HANDLE;
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, true);
  if (!reg) return GRIDLOCK_ERR_PERMISSION_DENIED;
  if (!desc || !outHandle || desc->struct_size < sizeof(gridlock_diag_parser_desc_t) ||
      !desc->parse_line) {
    return GRIDLOCK_ERR_INVALID_ARG;
  }

  const QString parserId = safeUtf8Bounded(desc->parser_id_utf8, 128u).trimmed().toLower();
  if (!isValidIdentifierSlug(parserId)) return GRIDLOCK_ERR_INVALID_ARG;
  if (isReservedDiagnosticParserId(parserId)) return GRIDLOCK_ERR_PERMISSION_DENIED;

  const QString langId = safeUtf8Bounded(desc->language_id_utf8, 128u).trimmed().toLower();
  const QString buildId = safeUtf8Bounded(desc->build_provider_id_utf8, 128u).trimmed().toLower();
  if (hasAnyControlByte(langId) || hasAnyControlByte(buildId)) return GRIDLOCK_ERR_INVALID_ARG;

  void* const userData = desc->user_data;
  const gridlock_diag_parse_line_fn_t parseFn = desc->parse_line;

  PluginDiagnosticParserSpec spec;
  spec.parserId = parserId;
  spec.languageId = langId;
  spec.buildProviderId = buildId;
  spec.priority = desc->priority;
  spec.parseLine = [userData, parseFn](const QString& line,
                                       const QString& workingDir,
                                       QVector<PluginParsedDiagnostic>& outDiags) -> bool {
    const QByteArray lineUtf8 = line.toUtf8();
    const QByteArray dirUtf8 = workingDir.toUtf8();
    DiagSinkState sinkState;
    sinkState.workingDir = workingDir;
    sinkState.outDiags = &outDiags;

    gridlock_diag_parse_sink_t sink = {};
    sink.struct_size = static_cast<uint32_t>(sizeof(gridlock_diag_parse_sink_t));
    sink.reserved_flags = 0u;
    sink.sink_ctx = &sinkState;
    sink.emit_diagnostic = &cbEmitParsedDiagnostic;

    bool matched = false;
    GridLockStatus st = GRIDLOCK_ERR_UNSUPPORTED;
    try {
      st = parseFn(userData,
                   lineUtf8.constData(),
                   static_cast<size_t>(lineUtf8.size()),
                   dirUtf8.isEmpty() ? "" : dirUtf8.constData(),
                   &sink,
                   &matched);
    } catch (...) {
      outDiags.clear();
      return false;
    }
    if (sinkState.hadRejectedDiagnostic) {
      return true;
    }
    return (st == GRIDLOCK_OK) && matched;
  };

  uint64_t handle = GRIDLOCK_IDE_INVALID_HANDLE;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    size_t ownedCount = 0u;
    for (const auto& existing : reg->m_diagParserEntries) {
      if (existing.ownerPluginId == ctx->numericPluginId) ++ownedCount;
      if (existing.key == parserId && existing.ownerPluginId != ctx->numericPluginId) {
        return GRIDLOCK_ERR_PERMISSION_DENIED;
      }
    }
    if (ownedCount >= GRIDLOCK_IDE_MAX_PROVIDERS_PER_PLUGIN) {
      return GRIDLOCK_ERR_BUFFER_TOO_SMALL;
    }
    if (!PluginDiagnosticParserStore::instance().registerParser(std::move(spec))) {
      return GRIDLOCK_ERR_INVALID_ARG;
    }
    handle = reg->m_nextHandle++;
    reg->m_diagParserEntries.push_back(OwnedEntry{
        handle, ctx->numericPluginId, parserId, desc->user_data, desc->destroy_user_data});
  }
  *outHandle = handle;
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

GridLockStatus GRIDLOCK_CALL PluginIdeProviderRegistry::cbUnregisterDiagnosticParser(
    void* hostCtx, uint64_t handle) noexcept {
  PluginBindingContext* ctx = nullptr;
  auto* reg = resolveRegistry(hostCtx, &ctx, false);
  if (!reg || handle == GRIDLOCK_IDE_INVALID_HANDLE) return GRIDLOCK_ERR_INVALID_ARG;
  OwnedEntry removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(reg->m_mutex);
    for (auto it = reg->m_diagParserEntries.begin(); it != reg->m_diagParserEntries.end(); ++it) {
      if (it->handle == handle && it->ownerPluginId == ctx->numericPluginId) {
        removed = std::move(*it);
        reg->m_diagParserEntries.erase(it);
        found = true;
        break;
      }
    }
  }
  if (!found) return GRIDLOCK_ERR_NOT_FOUND;
  (void)PluginDiagnosticParserStore::instance().unregisterParser(removed.key);
  invokeDestroyDiagSafe(removed.destroyUserData, removed.userData);
  emit reg->ideProvidersChanged(ctx->numericPluginId);
  return GRIDLOCK_OK;
}

}  // namespace gridlock::core::plugins
