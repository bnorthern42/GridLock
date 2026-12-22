/**
 * @file MainWindowAddressNavBar.cpp
 * @brief Interactive binary section AddressSpaceNavBar widget and factory.
 */

#include "MainWindow.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QVariant>

#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

namespace {

/**
 * @class AddressSpaceNavBar
 * @brief Interactive visual ribbon depicting memory and binary section segments.
 *
 * Visualizes .plt, .text, .rodata, .data, and stack sections with proportional
 * weights, highlighting the active instruction pointer / seek address marker.
 *
 * @par Coordinate & Layout Invariants
 * Allocates horizontal segment widths from `Segment::weight` and scales ribbon height from
 * `QFontMetrics(segmentFont())`, eliding labels with `Qt::ElideRight` and supporting keyboard
 * Left/Right/Enter navigation with a focus ring.
 *
 * @par Rendering & Cache Behavior
 * Resolves light/dark polarity fills and borders dynamically from `ThemeManager::activePalette()`.
 */
class AddressSpaceNavBar : public QWidget {
public:
    /** @brief Describes a discrete memory region with address bounds and polarity-aware accents. */
    struct Segment {
        QString name;
        uint64_t baseAddr;
        uint64_t endAddr;
        int weight;
        const char* darkFill;
        const char* darkFg;
        const char* lightFg;
    };

    static QFont segmentFont() {
        QFont f = gridlock::core::ThemeManager::codeFont();
        f.setPointSizeF((std::max)(8.0, f.pointSizeF() - 1.5));
        f.setWeight(QFont::DemiBold);
        f.setStyleHint(QFont::Monospace);
        return f;
    }

    static int computeBarHeight() {
        return (std::max)(20, QFontMetrics(segmentFont()).height() + 6);
    }

    static QString formatSegmentTooltip(const Segment& seg) {
        if (seg.baseAddr == 0ULL) return seg.name;
        return QStringLiteral("%1 [0x%2 - 0x%3]")
            .arg(seg.name)
            .arg(seg.baseAddr, 8, 16, QChar('0'))
            .arg(seg.endAddr, 8, 16, QChar('0'));
    }

    /**
     * @brief Constructs the navigation ribbon with standard ELF sections.
     * @param onSeek Callback invoked when user activates a memory segment.
     * @param parent Optional parent QWidget.
     */
    explicit AddressSpaceNavBar(std::function<void(uint64_t)> onSeek, QWidget* parent = nullptr)
        : QWidget(parent), m_onSeek(std::move(onSeek)) {
        setObjectName("addressNavBar");
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setFixedHeight(computeBarHeight());
        setCursor(Qt::PointingHandCursor);
        m_segments = {
            {QStringLiteral(".plt 0x401000"), 0x00401000ULL, 0x0040111fULL, 14, "#2c2238", "#c586c0", "#9b1c1c"},
            {QStringLiteral(".text 0x401120 (sym.main)"), 0x00401120ULL, 0x00401fffULL, 34, "#1e3038", "#4ec9b0", "#1d4ed8"},
            {QStringLiteral(".rodata 0x402000"), 0x00402000ULL, 0x00403fffULL, 18, "#1e2836", "#569cd6", "#0b5e58"},
            {QStringLiteral(".data 0x404000"), 0x00404000ULL, 0x00405fffULL, 16, "#2f291e", "#dcdcaa", "#116329"},
            {QStringLiteral("stack 0x7fffffffe000"), 0x7fffffffe000ULL, 0x7fffffffffffULL, 18, "#332222", "#ce9178", "#9a3412"},
        };
        setFocusedSegment(1);
    }

    QSize sizeHint() const override { return {320, computeBarHeight()}; }
    QSize minimumSizeHint() const override { return {120, computeBarHeight()}; }

    /**
     * @brief Updates the active instruction pointer / seek address indicator.
     * @param addr Memory address in hex.
     */
    void setCurrentAddress(uint64_t addr) {
        if (addr != 0ULL) {
            m_currentAddr = addr;
            setProperty("currentAddress", QVariant::fromValue<qulonglong>(addr));
            for (size_t i = 0; i < m_segments.size(); ++i) {
                if (addr >= m_segments[i].baseAddr && addr <= m_segments[i].endAddr) {
                    setFocusedSegment(static_cast<int>(i));
                    break;
                }
            }
            update();
        }
    }

protected:
    void changeEvent(QEvent* ev) override {
        if (ev && (ev->type() == QEvent::FontChange || ev->type() == QEvent::StyleChange ||
                   ev->type() == QEvent::PaletteChange)) {
            setFixedHeight(computeBarHeight());
            updateGeometry();
            update();
        }
        QWidget::changeEvent(ev);
    }

    bool event(QEvent* ev) override {
        if (ev && ev->type() == QEvent::ToolTip) {
            auto* he = static_cast<QHelpEvent*>(ev);
            QRect segRect;
            const int idx = segmentAtX(he->pos().x(), &segRect);
            if (idx >= 0 && idx < static_cast<int>(m_segments.size())) {
                const QString tip = formatSegmentTooltip(m_segments[static_cast<size_t>(idx)]);
                setToolTip(tip);
                QToolTip::showText(he->globalPos(), tip, this, segRect);
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QWidget::event(ev);
    }

    void mouseMoveEvent(QMouseEvent* ev) override {
        const int idx = segmentAtX(static_cast<int>(ev->position().x()), nullptr);
        if (idx >= 0 && idx < static_cast<int>(m_segments.size())) {
            setToolTip(formatSegmentTooltip(m_segments[static_cast<size_t>(idx)]));
        }
        QWidget::mouseMoveEvent(ev);
    }

    void focusInEvent(QFocusEvent* ev) override {
        if (m_focusedIndex < 0 || m_focusedIndex >= static_cast<int>(m_segments.size())) setFocusedSegment(0);
        update();
        QWidget::focusInEvent(ev);
    }

    void focusOutEvent(QFocusEvent* ev) override {
        update();
        QWidget::focusOutEvent(ev);
    }

    void keyPressEvent(QKeyEvent* ev) override {
        const int n = static_cast<int>(m_segments.size());
        if (n <= 0) { QWidget::keyPressEvent(ev); return; }
        if (ev->key() == Qt::Key_Left) {
            setFocusedSegment(((std::max)(0, m_focusedIndex) + n - 1) % n);
            update();
            ev->accept();
            return;
        }
        if (ev->key() == Qt::Key_Right) {
            setFocusedSegment(((std::max)(0, m_focusedIndex) + 1) % n);
            update();
            ev->accept();
            return;
        }
        if (ev->key() == Qt::Key_Home) {
            setFocusedSegment(0);
            update();
            ev->accept();
            return;
        }
        if (ev->key() == Qt::Key_End) {
            setFocusedSegment(n - 1);
            update();
            ev->accept();
            return;
        }
        if (ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter || ev->key() == Qt::Key_Space) {
            const int idx = std::clamp(m_focusedIndex, 0, n - 1);
            const uint64_t target = m_segments[static_cast<size_t>(idx)].baseAddr;
            if (target != 0ULL) {
                setCurrentAddress(target);
                if (m_onSeek) m_onSeek(target);
            }
            ev->accept();
            return;
        }
        QWidget::keyPressEvent(ev);
    }

    /** @brief Renders polarity-aware proportional segment blocks, elided labels, focus ring, and position needles. */
    void paintEvent(QPaintEvent* /*event*/) override {
        const QVariant prop = property("currentAddress");
        if (prop.isValid()) {
            const uint64_t propAddr = prop.toULongLong();
            if (propAddr != 0ULL) m_currentAddr = propAddr;
        }
        const auto pal = gridlock::core::ThemeManager::activePalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(rect(), QColor(pal.isDark ? pal.canvasHex : pal.headerHex));

        int totalWeight = 0;
        for (const auto& seg : m_segments) totalWeight += seg.weight;
        if (totalWeight <= 0) return;

        const int w = width();
        const int h = height();
        int x = 0;
        int activeCursorX = -1;

        p.setFont(segmentFont());
        const QFontMetrics fm(p.font());

        for (size_t i = 0; i < m_segments.size(); ++i) {
            const auto& seg = m_segments[i];
            const int segW = (i + 1 == m_segments.size()) ? (w - x) : (w * seg.weight) / totalWeight;
            const bool inSeg = (m_currentAddr >= seg.baseAddr && m_currentAddr <= seg.endAddr);
            const QRect segRect(x, 1, (std::max)(1, segW - 1), (std::max)(2, h - 2));
            const QColor fill = pal.isDark ? QColor(QLatin1String(seg.darkFill))
                                           : QColor(inSeg ? pal.canvasHex : pal.headerHex);
            QColor fg = QColor(QLatin1String(pal.isDark ? seg.darkFg : seg.lightFg));
            if (gridlock::core::ThemeManager::ThemePalette::wcagContrastRatio(fg, fill) < 4.5) {
                fg = QColor(pal.contrastTextFor(fill.name()));
            }
            p.fillRect(segRect, fill);
            if (!pal.isDark) {
                p.fillRect(QRect(segRect.left(), segRect.bottom() - 1, segRect.width(), 2), fg);
            }
            p.setPen(QColor(pal.borderHex));
            p.drawRect(segRect.adjusted(0, 0, -1, -1));

            const QRect textRect = segRect.adjusted(6, 0, -6, 0);
            if (textRect.width() > 4) {
                p.setPen(fg);
                p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                           fm.elidedText(seg.name, Qt::ElideRight, textRect.width()));
            }

            if (hasFocus() && static_cast<int>(i) == m_focusedIndex) {
                p.save();
                QPen focusPen(QColor(pal.accentHex));
                focusPen.setWidthF(1.5);
                p.setPen(focusPen);
                p.setBrush(Qt::NoBrush);
                p.drawRect(segRect.adjusted(1, 1, -2, -2));
                p.restore();
            }

            if (inSeg) {
                double ratio = 0.25;
                if (seg.endAddr > seg.baseAddr) {
                    ratio = std::clamp(static_cast<double>(m_currentAddr - seg.baseAddr) /
                                           static_cast<double>(std::min<uint64_t>(0x200ULL, seg.endAddr - seg.baseAddr)),
                                       0.08, 0.92);
                }
                activeCursorX = x + static_cast<int>(segW * ratio);
            }
            x += segW;
        }

        if (activeCursorX < 0 && !m_segments.empty()) {
            activeCursorX = (w * m_segments[0].weight) / totalWeight + 18;
        }

        if (activeCursorX >= 0) {
            const QColor needle = pal.isDark ? QColor(pal.warningHex) : QColor(pal.accentHex);
            p.setPen(QPen(needle, 1));
            p.drawLine(activeCursorX, 0, activeCursorX, 4);
            p.drawLine(activeCursorX, h - 4, activeCursorX, h);
            QPolygon topMarker;
            topMarker << QPoint(activeCursorX - 4, 0) << QPoint(activeCursorX + 4, 0) << QPoint(activeCursorX, 4);
            QPolygon botMarker;
            botMarker << QPoint(activeCursorX - 4, h) << QPoint(activeCursorX + 4, h) << QPoint(activeCursorX, h - 4);
            p.setBrush(needle);
            p.setPen(Qt::NoPen);
            p.drawPolygon(topMarker);
            p.drawPolygon(botMarker);
        }
    }

    /** @brief Translates user mouse clicks on ribbon segments into address seek events. */
    void mousePressEvent(QMouseEvent* event) override {
        const int idx = segmentAtX(static_cast<int>(event->position().x()), nullptr);
        if (idx >= 0 && idx < static_cast<int>(m_segments.size())) {
            setFocusedSegment(idx);
            const auto& seg = m_segments[static_cast<size_t>(idx)];
            setCurrentAddress(seg.baseAddr);
            if (m_onSeek) m_onSeek(seg.baseAddr);
        }
    }

private:
    int segmentAtX(int px, QRect* outRect) const {
        int totalWeight = 0;
        for (const auto& seg : m_segments) totalWeight += seg.weight;
        if (totalWeight <= 0) return -1;
        const int w = (std::max)(1, width());
        const int h = height();
        int x = 0;
        for (size_t i = 0; i < m_segments.size(); ++i) {
            const int segW = (i + 1 == m_segments.size()) ? (w - x) : (w * m_segments[i].weight) / totalWeight;
            if (px >= x && px <= x + segW) {
                if (outRect) *outRect = QRect(x, 0, segW, h);
                return static_cast<int>(i);
            }
            x += segW;
        }
        return -1;
    }

    void setFocusedSegment(int idx) {
        if (m_segments.empty()) return;
        m_focusedIndex = std::clamp(idx, 0, static_cast<int>(m_segments.size()) - 1);
        const auto& seg = m_segments[static_cast<size_t>(m_focusedIndex)];
        setProperty("focusedSegmentIndex", m_focusedIndex);
        setProperty("focusedSegmentName", seg.name);
        setToolTip(formatSegmentTooltip(seg));
    }

    std::vector<Segment> m_segments;
    uint64_t m_currentAddr = 0x00401120ULL;
    int m_focusedIndex = 1;
    std::function<void(uint64_t)> m_onSeek;
};

}  // namespace

/**
 * @brief Constructs and configures the interactive address-space ribbon widget.
 * @param window The hosting MainWindow instance.
 * @param parent Optional parent widget (e.g. toolbar).
 * @return Configured QWidget pointer.
 */
QWidget* createAddressSpaceNavBar(MainWindow* window, QWidget* parent) {
    auto* nav = new AddressSpaceNavBar(
        [window](uint64_t addr) {
            window->seekToAddressOrExpression(QStringLiteral("0x%1").arg(addr, 8, 16, QChar('0')));
        },
        parent);
    return nav;
}

}  // namespace gridlock::ui
