/**
 * @file SourceCodeTypes.hpp
 * @brief Lightweight value types, hook aliases, and gutter widget declaration for SourceCodeView.
 */

#pragma once

#include <cstdlib>
#include <functional>
#include <optional>

#include <QColor>
#include <QFont>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QWidget>

#include "../../../core/editor/AnchorStore.hpp"
#include "../../editor/EditorGutter.hpp"

class QContextMenuEvent;
class QEvent;
class QMenu;
class QMouseEvent;
class QPaintEvent;

namespace gridlock::ui {

class SourceCodeView;

/**
 * @brief Visual and rank-filtering metadata stored for an active 1-based breakpoint line.
 */
struct SourceBreakpointVisualInfo {
    QString condition;         ///< Optional C/C++ boolean condition predicate.
    QString logMessage;        ///< Non-empty trace expression message for non-suspending Logpoints.
    QStringList commands = {}; ///< Automated GDB commands executed on hit (`commands ... end`).
    int rankFilter = -1;       ///< -1 for All Ranks, or >= 0 for a specific 0-based MPI rank.
    int ignoreCount = 0;       ///< Number of hits to ignore before stopping (0 = stop immediately).
    bool enabled = true;       ///< False when breakpoint is non-destructively disabled (hollow gutter ring).
    bool temporary = false;    ///< True for one-shot temporary (`tbreak`) breakpoints.

    SourceBreakpointVisualInfo() = default;
    SourceBreakpointVisualInfo(int rf,
                               QString cond = {},
                               int ign = 0,
                               QString logMsg = {},
                               bool en = true,
                               bool temp = false,
                               QStringList cmds = {})
        : condition(std::move(cond)),
          logMessage(std::move(logMsg)),
          commands(std::move(cmds)),
          rankFilter(rf),
          ignoreCount(ign),
          enabled(en),
          temporary(temp) {}
};

/**
 * @enum SourceGitLineState
 * @brief Per-line unified Git diff change state rendered in the SourceCodeView gutter.
 */
enum class SourceGitLineState { Unchanged, Added, Modified, Deleted };

/**
 * @enum GutterMarkerState
 * @brief Strongly typed composite marker state rendered in the SourceCodeView gutter.
 */
enum class GutterMarkerState {
    None,
    HoverPreview,
    ExecutionPc,
    Breakpoint,
    ConditionalBreakpoint,
    DisabledBreakpoint,
    TemporaryBreakpoint,
    BreakpointAndExecutionPc,
    TimepointStart,
    TimepointEnd,
};

/** @brief Serializes a GutterMarkerState to its stable diagnostic string token. */
inline QString toString(GutterMarkerState state) {
    switch (state) {
        case GutterMarkerState::None:                     return QStringLiteral("None");
        case GutterMarkerState::HoverPreview:             return QStringLiteral("HoverPreview");
        case GutterMarkerState::ExecutionPc:              return QStringLiteral("ExecutionPc");
        case GutterMarkerState::Breakpoint:               return QStringLiteral("Breakpoint");
        case GutterMarkerState::ConditionalBreakpoint:    return QStringLiteral("ConditionalBreakpoint");
        case GutterMarkerState::DisabledBreakpoint:       return QStringLiteral("DisabledBreakpoint");
        case GutterMarkerState::TemporaryBreakpoint:      return QStringLiteral("TemporaryBreakpoint");
        case GutterMarkerState::BreakpointAndExecutionPc: return QStringLiteral("BreakpointAndExecutionPc");
        case GutterMarkerState::TimepointStart:           return QStringLiteral("TimepointStart");
        case GutterMarkerState::TimepointEnd:             return QStringLiteral("TimepointEnd");
    }
    return QStringLiteral("None");
}

/** @brief Parses a GutterMarkerState token if recognized. */
inline std::optional<GutterMarkerState> gutterMarkerStateFromString(QStringView text) noexcept {
    if (text == u"None") return GutterMarkerState::None;
    if (text == u"HoverPreview") return GutterMarkerState::HoverPreview;
    if (text == u"ExecutionPc") return GutterMarkerState::ExecutionPc;
    if (text == u"Breakpoint") return GutterMarkerState::Breakpoint;
    if (text == u"ConditionalBreakpoint") return GutterMarkerState::ConditionalBreakpoint;
    if (text == u"DisabledBreakpoint") return GutterMarkerState::DisabledBreakpoint;
    if (text == u"TemporaryBreakpoint") return GutterMarkerState::TemporaryBreakpoint;
    if (text == u"BreakpointAndExecutionPc") return GutterMarkerState::BreakpointAndExecutionPc;
    if (text == u"TimepointStart") return GutterMarkerState::TimepointStart;
    if (text == u"TimepointEnd") return GutterMarkerState::TimepointEnd;
    return std::nullopt;
}

/**
 * @brief Inline plugin diagnostic/badge annotation rendered alongside source text on a 1-based line.
 */
struct SourcePluginLineAnnotation {
    QString pluginId;
    QString annotationId;
    int line = 0;
    QString badgeText;
    QString detailText;
    QString colorToken;
};

/**
 * @brief Native viewport highlight/underline span rendered over `EditorViewport` (zero `QTextDocument`).
 */
struct SourceOverlaySpan {
    int lineOneBased = 1;
    int startCol = 0;        ///< 0-based UTF-8 byte column within `lineOneBased`.
    int endCol = 0;          ///< 0-based exclusive UTF-8 byte column within `lineOneBased`.
    bool fullWidth = false;
    bool isCurrentLine = false;
    bool waveUnderline = false;
    QColor background;
    QColor underlineColor;
    QString toolTip;
};

struct SourceBreakpointPopoverResult {
    QString condition;
    QString suspendScope;
    int lineOneBased = 0;
    bool wasPreviouslySet = false;
    bool accepted = false;
    bool enabledChecked = true;
    bool removeRequested = false;
};

struct SourceAnchoredBreakpoint {
    core::editor::AnchorId anchorId = core::editor::kInvalidAnchorId;
    int requestedLineOneBased = 1;
    SourceBreakpointVisualInfo info;
    QString suspendScope = QStringLiteral("All");
};

struct SourceProbedLineCodeActions {
    int docVersion = -1;
    int totalActions = 0;
    int quickFixCount = 0;
    int refactorCount = 0;
    bool hasPreferred = false;
};

struct SourceRankBadgeMetrics {
    int laneW = 0;
    qreal pillH = 13.0;
    QFont font;
};

SourceRankBadgeMetrics computeRankBadgeMetrics(const QFont& baseFont,
                                               const std::vector<editor::RankLocation>& locs);

using EditorPluginMenuHook = std::function<void(QMenu*, const QString&, int, int, const QString&, const QString&)>;
using BreakpointPluginMenuHook = std::function<void(QMenu*, const QString&, int, int)>;

[[nodiscard]] inline QString formatGutterLineNumber(int lineOneBased, int cursorLineOneBased, bool relative) {
    if (!relative || cursorLineOneBased <= 0 || lineOneBased == cursorLineOneBased) {
        return QString::number(lineOneBased);
    }
    return QString::number(std::abs(lineOneBased - cursorLineOneBased));
}

/**
 * @class LineNumberArea
 * @brief Gutter widget subclassing `editor::EditorGutter` for line numbers, hover previews,
 *        breakpoints, fold chevrons, Git diff bars, and MPI rank badges.
 */
class LineNumberArea : public editor::EditorGutter {
    Q_OBJECT
public:
    explicit LineNumberArea(SourceCodeView* editor);
    QSize sizeHint() const override;

    int userGutterWidth() const noexcept { return m_userGutterWidth; }
    void setUserGutterWidth(int px) noexcept { m_userGutterWidth = (px > 0) ? px : 0; }
    bool relativeLineNumbers() const noexcept { return m_relativeLineNumbers; }
    void setRelativeLineNumbers(bool on) noexcept { m_relativeLineNumbers = on; }
    bool isResizingGutter() const noexcept { return m_resizingGutter; }
    void setResizingGutter(bool on) noexcept { m_resizingGutter = on; }
    bool isResizeHandleHovered() const noexcept { return m_resizeHandleHovered; }
    void setResizeHandleHovered(bool on) noexcept { m_resizeHandleHovered = on; }
    int resizeStartGlobalX() const noexcept { return m_resizeStartGlobalX; }
    int resizeStartWidth() const noexcept { return m_resizeStartWidth; }
    void beginResizeDrag(int globalX, int startWidth) noexcept {
        m_resizingGutter = true;
        m_resizeStartGlobalX = globalX;
        m_resizeStartWidth = startWidth;
    }

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    SourceCodeView* sourceCodeView = nullptr;
    int m_userGutterWidth = 0;
    int m_resizeStartGlobalX = 0;
    int m_resizeStartWidth = 0;
    bool m_resizingGutter = false;
    bool m_resizeHandleHovered = false;
    bool m_relativeLineNumbers = false;
};

}  // namespace gridlock::ui
