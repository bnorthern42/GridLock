/**
 * @file ClangdLspPendingTypes.hpp
 * @brief Internal pending-request tracking structs for `ClangdLspClient`.
 */

#pragma once

#include <QPoint>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

#include "ILspClient.hpp"
#include "LspHierarchyTypes.hpp"
#include "LspInlayHintTypes.hpp"
#include "LspSemanticTokenTypes.hpp"
#include "LspSignatureHelpTypes.hpp"
#include "WorkspaceEditApplier.hpp"

namespace gridlock::core::detail {

struct ClangdPendingCompletion {
    quint64 seq = 0;
    QString filePath;
};

struct ClangdPendingHover {
    QString filePath;
    QPoint globalPos;
};

struct ClangdPendingReferences {
    QString filePath;
};

struct ClangdPendingCodeAction {
    QString filePath;
    QString sourceText;
    QVector<LspDiagnostic> diagnostics;
    QStringList onlyKinds;
    quint64 seq = 0;
    LspRange range{};
    QPoint globalPos;
};

struct ClangdPendingInlayHint {
    QString filePath;
    quint64 generation = 0;
    LspRange range{};
};

struct ClangdPendingSignatureHelp {
    QString filePath;
    quint64 generation = 0;
};

struct ClangdPendingHierarchyPrepare {
    QString filePath;
    quint64 seq = 0;
    bool isTypeHierarchy = false;
};

enum class ClangdHierarchyExpandKind : uint8_t {
    IncomingCalls = 0,
    OutgoingCalls = 1,
    Supertypes = 2,
    Subtypes = 3,
};

struct ClangdPendingSemanticTokens {
    QString filePath;
    QString sourceText;
    quint64 generation = 0;
    LspRange range{};
    bool isDelta = false;
    bool isRange = false;
};

struct ClangdCachedSemanticTokens {
    QString resultId;
    QVector<uint32_t> rawData;
};

}  // namespace gridlock::core::detail
