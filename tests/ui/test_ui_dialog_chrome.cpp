/**
 * @file test_ui_dialog_chrome.cpp
 * @brief Modal dialog chrome, autocomplete, live theme polarity, responsive scroll area,
 *        keyboard navigation, and `QDialogButtonBox` footer regression tests for `TestMainWindowUI`.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QApplication>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QFile>
#include <QFrame>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QTreeWidget>

#include "core/hpc/dwarf/DwarfStructLayoutAnalyzer.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/calculator/ProgrammerCalculatorDialog.hpp"
#include "ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "ui/dialogs/debugger/EventPointEditorDialog.hpp"
#include "ui/dialogs/debugger/SignalCatchpointDialog.hpp"
#include "ui/dialogs/debugger/XrefInspectorDialog.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/dialogs/graph/PointerGraphNodeItem.hpp"
#include "ui/dialogs/memory/StructLayoutDialog.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectSettingsDialog.hpp"

void TestMainWindowUI::testStructLayoutDialogChromeCloseAndAutocomplete() {
    gridlock::ui::StructLayoutDialog dlg;
    dlg.show();
    QApplication::processEvents();

    // 1. Standard window chrome (never frameless) with title bar and close button hint.
    const Qt::WindowFlags flags = dlg.windowFlags();
    QVERIFY(!(flags & Qt::FramelessWindowHint));
    QVERIFY(flags & Qt::WindowTitleHint);
    QVERIFY(flags & Qt::WindowCloseButtonHint);
    QVERIFY(!dlg.windowTitle().trimmed().isEmpty());

    // 2. Explicit visible clickable Close button (#structLayoutCloseBtn).
    auto* closeBtn = dlg.findChild<QPushButton*>(QStringLiteral("structLayoutCloseBtn"));
    QVERIFY2(closeBtn != nullptr, "StructLayoutDialog must expose #structLayoutCloseBtn");
    QVERIFY(closeBtn->isVisible());

    // 3. Case-insensitive QCompleter type autocomplete on the Struct / Class input.
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("structLayoutNameEdit"));
    QVERIFY(nameEdit != nullptr);
    dlg.setAvailableTypes({QStringLiteral("DeeplyNested"), QStringLiteral("Particle"),
                           QStringLiteral("HaloExchangeBuffer"), QStringLiteral("GridCell"),
                           QStringLiteral("Particle")});
    QCompleter* comp = nameEdit->completer();
    QVERIFY2(comp != nullptr, "Struct / Class QLineEdit must attach a QCompleter");
    QCOMPARE(comp->caseSensitivity(), Qt::CaseInsensitive);
    QCOMPARE(comp->filterMode(), Qt::MatchContains);

    comp->setCompletionPrefix(QStringLiteral("deep"));
    QCOMPARE(comp->completionCount(), 1);
    QCOMPARE(comp->currentCompletion(), QStringLiteral("DeeplyNested"));

    comp->setCompletionPrefix(QStringLiteral("Part"));
    QCOMPARE(comp->completionCount(), 1);
    QCOMPARE(comp->currentCompletion(), QStringLiteral("Particle"));

    // Selecting a completion populates the input cleanly.
    QMetaObject::invokeMethod(comp, "activated", Q_ARG(QString, QStringLiteral("HaloExchangeBuffer")));
    QApplication::processEvents();
    QCOMPARE(nameEdit->text(), QStringLiteral("HaloExchangeBuffer"));

    // Clicking Close dismisses the dialog cleanly.
    QTest::mouseClick(closeBtn, Qt::LeftButton);
    QApplication::processEvents();
    QVERIFY(!dlg.isVisible());

    // UX-083, UX-084, UX-085, UX-103 & UX-104: PreferencesDialog live theme preview, font-scaled sidebar/controls,
    // CompilerLogHighlighter live polarity refresh, and Docset Auto-Detect status label feedback.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString origTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(origTheme, false); });

        tm.applyTheme(QStringLiteral("gridlock_slate"), false);
        const auto lightPal = tm.paletteForTheme(QStringLiteral("daylight_light"));

        gridlock::ui::PreferencesDialog prefs;
        prefs.show();
        QApplication::processEvents();

        auto* catTree = prefs.findChild<QTreeWidget*>(QStringLiteral("preferencesCategoryTree"));
        auto* shellNotice = prefs.findChild<QLabel*>(QStringLiteral("terminalShellRestartNoticeLabel"));
        auto* conflictLbl = prefs.findChild<QLabel*>(QStringLiteral("keybindingsConflictLabel"));
        auto* slurmWarn = prefs.findChild<QLabel*>(QStringLiteral("slurmExperimentalWarningLabel"));
        auto* restartBanner = prefs.findChild<QFrame*>(QStringLiteral("pluginRestartBanner"));
        auto* compilerLog = prefs.findChild<QPlainTextEdit*>(QStringLiteral("pluginCompilerLogView"));
        auto* updateAllBtn = prefs.findChild<QPushButton*>(QStringLiteral("pluginUpdateAllBtn"));
        auto* keyTable = prefs.findChild<QTableWidget*>(QStringLiteral("keybindingsTable"));
        auto* detectZealBtn = prefs.findChild<QPushButton*>(QStringLiteral("docsetDetectZealBtn"));
        auto* detectStatus = prefs.findChild<QLabel*>(QStringLiteral("docsetDetectStatusLabel"));
        QVERIFY(catTree && shellNotice && conflictLbl && slurmWarn && restartBanner &&
                compilerLog && updateAllBtn && keyTable && detectZealBtn && detectStatus);

        // UX-083: Semantic role properties with no frozen inline stylesheets.
        QCOMPARE(shellNotice->property("role").toString(), QStringLiteral("warning"));
        QCOMPARE(conflictLbl->property("role").toString(), QStringLiteral("warning"));
        QCOMPARE(slurmWarn->property("role").toString(), QStringLiteral("error"));
        QVERIFY(shellNotice->styleSheet().isEmpty());
        QVERIFY(conflictLbl->styleSheet().isEmpty());
        QVERIFY(slurmWarn->styleSheet().isEmpty());
        QVERIFY(restartBanner->styleSheet().isEmpty());

        // UX-084: Font-scaled resizable sidebar with visible :focus border ring.
        QVERIFY(catTree->minimumWidth() < catTree->maximumWidth());
        QVERIFY(catTree->styleSheet().contains(QStringLiteral(":focus")));
        QVERIFY(!catTree->styleSheet().contains(QStringLiteral("outline: none")));

        // UX-103: Uncapped plugin primary button height and interactive/scaled shortcut column.
        QVERIFY(!updateAllBtn->styleSheet().contains(QStringLiteral("max-height: 26px")));
        QCOMPARE(keyTable->horizontalHeader()->sectionResizeMode(2), QHeaderView::Interactive);
        const QFontMetrics ktFm(keyTable->font());
        QVERIFY(keyTable->columnWidth(2) >= ktFm.horizontalAdvance(QStringLiteral("Ctrl+Shift+Alt+F12")) + 16);

        // UX-085 & UX-083: Live theme preview updates dialog semantic QSS and CompilerLogHighlighter formats.
        compilerLog->setPlainText(QStringLiteral("==> Building plugin\nerror: failed symbol\nwarning: unused"));
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(prefs.styleSheet().contains(lightPal.mutedTextHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.warningHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.errorHex, Qt::CaseInsensitive));
        QVERIFY(prefs.styleSheet().contains(lightPal.warningBgHex, Qt::CaseInsensitive));

        const QTextBlock stepBlk = compilerLog->document()->findBlockByNumber(0);
        const QTextBlock errBlk = compilerLog->document()->findBlockByNumber(1);
        const QTextBlock warnBlk = compilerLog->document()->findBlockByNumber(2);
        QVERIFY(stepBlk.layout() && !stepBlk.layout()->formats().isEmpty());
        QVERIFY(errBlk.layout() && !errBlk.layout()->formats().isEmpty());
        QVERIFY(warnBlk.layout() && !warnBlk.layout()->formats().isEmpty());
        QCOMPARE(stepBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.infoHex));
        QCOMPARE(errBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.errorHex));
        QCOMPARE(warnBlk.layout()->formats().first().format.foreground().color(), QColor(lightPal.warningHex));

        // UX-104: Clicking Auto-Detect Zeal Docsets always surfaces visible status text.
        detectZealBtn->click();
        QApplication::processEvents();
        QVERIFY(!detectStatus->isHidden());
        QVERIFY(!detectStatus->text().trimmed().isEmpty());
        prefs.reject();
    }

    // UX-086, UX-087 & UX-105: ProjectSettingsDialog & LaunchConfigDialog QScrollArea + responsive sizing,
    // plus EnvVarsEditorWidget KEY=VALUE auto-split and Remove button gating.
    {
        QTemporaryDir wsDir;
        QVERIFY(wsDir.isValid());

        const QScreen* scr = QGuiApplication::primaryScreen();
        const QRect avail = (scr && scr->availableGeometry().isValid()) ? scr->availableGeometry()
                                                                        : QRect(0, 0, 1280, 800);

        gridlock::ui::ProjectSettingsDialog psDlg;
        QVERIFY(psDlg.minimumWidth() <= avail.width() && psDlg.minimumHeight() <= avail.height());
        auto* psScroll = psDlg.findChild<QScrollArea*>(QStringLiteral("projectSettingsScrollArea"));
        auto* openCalcBtn = psDlg.findChild<QPushButton*>(QStringLiteral("openProgrammerCalculatorBtn"));
        auto* calcWidthCombo = psDlg.findChild<QComboBox*>(QStringLiteral("calcDefaultWidthCombo"));
        QVERIFY(psScroll && psScroll->widgetResizable() && openCalcBtn && calcWidthCombo);
        QVERIFY(!psDlg.styleSheet().contains(QStringLiteral("max-height: 24px")));
        const QSize psMinHint = psDlg.minimumSizeHint();
        psDlg.resize((std::max)(psDlg.minimumWidth(), psMinHint.width()),
                     (std::max)(psDlg.minimumHeight(), psMinHint.height()));
        psDlg.show();
        QApplication::processEvents();
        QVERIFY2(openCalcBtn->geometry().top() >= calcWidthCombo->geometry().bottom(),
                 "Programmer's Calculator launch button must sit on a second row without overlapping the width combo");
        psDlg.reject();

        gridlock::ui::LaunchConfigDialog lcDlg(wsDir.path());
        QVERIFY(lcDlg.minimumWidth() <= avail.width() && lcDlg.minimumHeight() <= avail.height());
        auto* lcScroll = lcDlg.findChild<QScrollArea*>(QStringLiteral("launchConfigFormScrollArea"));
        QVERIFY(lcScroll && lcScroll->widgetResizable());
        QVERIFY(!lcDlg.styleSheet().contains(QStringLiteral("max-height: 24px")));
        lcDlg.reject();

        gridlock::ui::EnvVarsEditorWidget envEd;
        auto* envTable = envEd.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
        auto* addBtn = envEd.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
        auto* removeBtn = envEd.findChild<QPushButton*>(QStringLiteral("envVarsRemoveBtn"));
        auto* valLbl = envEd.findChild<QLabel*>(QStringLiteral("envVarsValidationLabel"));
        QVERIFY(envTable && addBtn && removeBtn && valLbl);
        QVERIFY(!removeBtn->isEnabled());
        addBtn->click();
        QCOMPARE(envTable->rowCount(), 1);
        QVERIFY(removeBtn->isEnabled());
        envTable->item(0, 0)->setText(QStringLiteral("OMP_NUM_THREADS=8"));
        QCOMPARE(envTable->item(0, 0)->text(), QStringLiteral("OMP_NUM_THREADS"));
        QCOMPARE(envTable->item(0, 1)->text(), QStringLiteral("8"));
        QCOMPARE(envEd.environmentMap().value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("8"));
        QVERIFY(valLbl->isHidden());

        envTable->item(0, 0)->setText(QStringLiteral("=bad_key"));
        QVERIFY(!valLbl->isHidden());
        removeBtn->click();
        QCOMPARE(envTable->rowCount(), 0);
        QVERIFY(!removeBtn->isEnabled());
    }

    // UX-090, UX-106, UX-107: XrefInspectorDialog theme-aware colors, keyboard activation, footer Close,
    // empty-state hints, and ConditionalBreakpointDialog "Default Staged" feedback + unconditional clamping.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&tm, savedTheme]() { tm.applyTheme(savedTheme, false); });
        const auto lightPal = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));

        gridlock::ui::XrefInspectorDialog xrefDlg;
        xrefDlg.show();
        QApplication::processEvents();

        auto* inTable = xrefDlg.findChild<QTableWidget*>(QStringLiteral("xrefIncomingTable"));
        auto* outTable = xrefDlg.findChild<QTableWidget*>(QStringLiteral("xrefOutgoingTable"));
        QVERIFY(inTable != nullptr && outTable != nullptr);
        QVERIFY(!inTable->property("emptyStateText").toString().isEmpty());
        QVERIFY(!outTable->property("emptyStateText").toString().isEmpty());

        auto* footerBox = xrefDlg.findChild<QDialogButtonBox*>(QStringLiteral("xrefInspectorFooterBox"));
        QVERIFY(footerBox != nullptr);
        QPushButton* closeBtn = footerBox->button(QDialogButtonBox::Close);
        QVERIFY(closeBtn != nullptr);

        QVector<gridlock::ui::XrefRecord> incoming;
        gridlock::ui::XrefRecord inRec;
        inRec.type = QStringLiteral("CALL");
        inRec.fromAddress = 0x401000;
        inRec.toAddress = 0x402000;
        inRec.instructionText = QStringLiteral("call 0x402000");
        incoming.append(inRec);

        QVector<gridlock::ui::XrefRecord> outgoing;
        gridlock::ui::XrefRecord outRec;
        outRec.type = QStringLiteral("JMP");
        outRec.fromAddress = 0x402000;
        outRec.toAddress = 0x403000;
        outRec.instructionText = QStringLiteral("jmp 0x403000");
        outgoing.append(outRec);

        xrefDlg.setXrefs(incoming, outgoing);
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QCOMPARE(inTable->item(0, 0)->foreground().color(), QColor(lightPal.warningHex));
        QCOMPARE(outTable->item(0, 0)->foreground().color(), QColor(lightPal.infoHex));

        QSignalSpy actSpy(&xrefDlg, &gridlock::ui::XrefInspectorDialog::addressActivated);
        emit inTable->cellActivated(0, 0);
        QCOMPARE(actSpy.count(), 1);
        QCOMPARE(actSpy.first().first().toULongLong(), uint64_t{0x401000});

        closeBtn->click();
        QCOMPARE(xrefDlg.result(), int(QDialog::Rejected));

        gridlock::ui::ConditionalBreakpointDialog bpDlg(QStringLiteral("rank == 0"));
        bpDlg.positionNearAnchor(QPoint(50000, 50000));
        if (QScreen* scr = QGuiApplication::primaryScreen(); scr && scr->availableGeometry().isValid()) {
            const QRect avail = scr->availableGeometry();
            QVERIFY(bpDlg.pos().x() <= avail.right());
            QVERIFY(bpDlg.pos().y() <= avail.bottom());
            QVERIFY(bpDlg.pos().x() >= avail.left());
            QVERIFY(bpDlg.pos().y() >= avail.top());
        }
        auto* makeDefBtn = bpDlg.findChild<QPushButton*>(QStringLiteral("makeDefaultScopeBtn"));
        QVERIFY(makeDefBtn != nullptr);
        makeDefBtn->click();
        QCOMPARE(makeDefBtn->text(), QStringLiteral("Default Staged"));
        QVERIFY(bpDlg.styleSheet().contains(gridlock::core::ThemeManager::codeFontCssStack()));
    }

    // UX-091, UX-092, UX-093, UX-116: Async /proc attach scan + empty state, idle CheckpointDialog
    // gating + themeModeChanged, SignalCatchpointDialog Enter submit + scroll area, and standardized QDialogButtonBox footers.
    {
        auto& tm = gridlock::core::ThemeManager::instance();
        const QString savedTheme = tm.activeThemeId();
        auto restoreTheme = qScopeGuard([&tm, savedTheme]() { tm.applyTheme(savedTheme, false); });
        const auto lightPal = gridlock::core::ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));

        // UX-091: AttachProcessDialog async /proc scan, 0-match empty state, and Copy sysctl Fix feedback.
        QTemporaryDir fakeProc;
        QVERIFY(fakeProc.isValid());
        const QString fakeSysctl = fakeProc.filePath(QStringLiteral("ptrace_scope"));
        { QFile f(fakeSysctl); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("1\n"); }
        gridlock::ui::AttachProcessDialog attachDlg(nullptr, fakeProc.path(), fakeSysctl);
        QTRY_VERIFY_WITH_TIMEOUT(!attachDlg.isScanningProcesses(), 3000);
        auto* attachTree = attachDlg.findChild<QTreeWidget*>(QStringLiteral("attachProcessTree"));
        auto* attachFilter = attachDlg.findChild<QLineEdit*>(QStringLiteral("attachProcessFilterEdit"));
        auto* attachBtn = attachDlg.findChild<QPushButton*>(QStringLiteral("attachSelectedBtn"));
        auto* copySysctlBtn = attachDlg.findChild<QPushButton*>(QStringLiteral("attachCopySysctlFixBtn"));
        QVERIFY(attachTree && attachFilter && attachBtn && copySysctlBtn);
        attachFilter->setText(QStringLiteral("__nomatch_xyz__"));
        QVERIFY(attachTree->property("emptyStateText").toString().contains(QStringLiteral("__nomatch_xyz__")));
        QVERIFY(!attachBtn->isEnabled() && !attachBtn->toolTip().isEmpty());
        copySysctlBtn->click();
        QCOMPARE(copySysctlBtn->text(), QStringLiteral("Copied!"));

        // UX-092 & UX-116: Idle CheckpointDialog disables Create, refreshes on themeModeChanged, and uses QDialogButtonBox.
        gridlock::ui::CheckpointDialog cpDlg(nullptr);
        auto* cpCreateBtn = cpDlg.findChild<QPushButton*>(QStringLiteral("createCheckpointBtn"));
        auto* cpFooterBox = cpDlg.findChild<QDialogButtonBox*>(QStringLiteral("checkpointFooterBox"));
        QVERIFY(cpCreateBtn && cpFooterBox && cpFooterBox->button(QDialogButtonBox::Close));
        QVERIFY(!cpCreateBtn->isEnabled() && !cpCreateBtn->toolTip().isEmpty());
        QVERIFY(!cpDlg.createCheckpointNow(false));
        QVERIFY(!cpDlg.checkpointTable()->property("emptyStateText").toString().isEmpty());
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(cpDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));

        // UX-093 & UX-116: SignalCatchpointDialog Enter adds catchpoint without closing, scrolls form, and uses QDialogButtonBox.
        gridlock::ui::SignalCatchpointDialog sigDlg(nullptr);
        auto* sigFooterBox = sigDlg.findChild<QDialogButtonBox*>(QStringLiteral("signalDialogFooterBox"));
        auto* sigCloseBtn = sigFooterBox ? sigFooterBox->button(QDialogButtonBox::Close) : nullptr;
        auto* catchScroll = sigDlg.findChild<QScrollArea*>(QStringLiteral("catchpointFormScrollArea"));
        auto* cppRegexEdit = sigDlg.findChild<QLineEdit*>(QStringLiteral("cppRegexEdit"));
        QVERIFY(sigFooterBox && sigCloseBtn && !sigCloseBtn->autoDefault() && catchScroll && catchScroll->widgetResizable() && cppRegexEdit);
        cppRegexEdit->setText(QStringLiteral("std::runtime_error"));
        emit cppRegexEdit->returnPressed();
        QCOMPARE(sigDlg.catchpoints().size(), 1);
        QVERIFY(sigDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));

        // UX-116: Remaining dialogs expose standardized QDialogButtonBox footers.
        gridlock::ui::PointerGraphDialog pgDlg(nullptr);
        auto* pgFooter = pgDlg.findChild<QDialogButtonBox*>(QStringLiteral("pointerGraphFooterBox"));
        QVERIFY(pgFooter && pgFooter->button(QDialogButtonBox::Close));

        gridlock::ui::ArrayPlotDialog apDlg(nullptr);
        auto* apFooter = apDlg.findChild<QDialogButtonBox*>(QStringLiteral("arrayPlotFooterBox"));
        QVERIFY(apFooter && apFooter->button(QDialogButtonBox::Close));

        gridlock::ui::ProgrammerCalculatorDialog calcDlg;
        auto* calcFooter = calcDlg.findChild<QDialogButtonBox*>(QStringLiteral("calcFooterBox"));
        QVERIFY(calcFooter && calcFooter->button(QDialogButtonBox::Close));

        gridlock::ui::EventPointEditorDialog epDlg;
        auto* epFooter = epDlg.findChild<QDialogButtonBox*>(QStringLiteral("eventPointFooterBox"));
        QVERIFY(epFooter && epFooter->button(QDialogButtonBox::Ok) && epFooter->button(QDialogButtonBox::Cancel));

        gridlock::ui::StructLayoutDialog slDlg;
        auto* slFooter = slDlg.findChild<QDialogButtonBox*>(QStringLiteral("structLayoutFooterBox"));
        QVERIFY(slFooter && slFooter->button(QDialogButtonBox::Close));

        // UX-094, UX-095, UX-108: PointerGraph keyboard navigation, ItemIsFocusable, themeModeChanged cache invalidation, export menu & empty state.
        auto* pgView = pgDlg.findChild<QGraphicsView*>(QStringLiteral("pointerGraphView"));
        auto* exportMenuBtn = pgDlg.findChild<QPushButton*>(QStringLiteral("pointerGraphExportMenuBtn"));
        QVERIFY(pgView && exportMenuBtn && exportMenuBtn->menu() && !pgView->property("emptyStateText").toString().isEmpty());
        pgDlg.pinRootExpression(QStringLiteral("head"));
        pgDlg.upsertStructNode(QStringLiteral("head"), QStringLiteral("Node"), QStringLiteral("0x1000"),
                               {{QStringLiteral("next"), QStringLiteral("0x2000"), QStringLiteral("Node*")}});
        pgDlg.upsertStructNode(QStringLiteral("nodeB"), QStringLiteral("Node"), QStringLiteral("0x2000"),
                               {{QStringLiteral("val"), QStringLiteral("42"), QStringLiteral("int")}});
        QVector<gridlock::ui::PointerGraphNodeItem*> graphNodes;
        for (QGraphicsItem* gi : pgView->scene()->items()) {
            if (auto* ni = dynamic_cast<gridlock::ui::PointerGraphNodeItem*>(gi)) {
                QVERIFY(ni->flags().testFlag(QGraphicsItem::ItemIsFocusable));
                graphNodes.append(ni);
            }
        }
        QCOMPARE(graphNodes.size(), 2);
        QTest::keyClick(pgView, Qt::Key_Tab);
        QGraphicsItem* firstFocus = pgView->scene()->focusItem();
        QVERIFY(firstFocus != nullptr);
        QTest::keyClick(pgView, Qt::Key_Tab);
        QVERIFY(pgView->scene()->focusItem() != nullptr && pgView->scene()->focusItem() != firstFocus);
        QTest::keyClick(pgView, Qt::Key_Plus, Qt::ControlModifier);
        QVERIFY(pgDlg.zoomFactor() > 1.05);
        QTest::keyClick(pgView, Qt::Key_0, Qt::ControlModifier);
        QVERIFY(std::abs(pgDlg.zoomFactor() - 1.0) < 0.01);
        tm.applyTheme(QStringLiteral("daylight_light"), false);
        QApplication::processEvents();
        QVERIFY(pgDlg.styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));
        QCOMPARE(pgView->scene()->backgroundBrush().color(), QColor(lightPal.canvasHex));
        QVERIFY(pgDlg.expressionCompleter()->popup()->styleSheet().contains(lightPal.surfaceHex, Qt::CaseInsensitive));

        // UX-111: StructLayoutDialog empty-input gating, vertical QSplitter (uncapped preview), and ThemePalette hole colors.
        auto* slInspectBtn = slDlg.findChild<QPushButton*>(QStringLiteral("structLayoutInspectBtn"));
        auto* slNameEdit = slDlg.findChild<QLineEdit*>(QStringLiteral("structLayoutNameEdit"));
        auto* slSplitter = slDlg.findChild<QSplitter*>(QStringLiteral("structLayoutSplitter"));
        auto* slPreview = slDlg.findChild<QPlainTextEdit*>(QStringLiteral("structLayoutPackedPreview"));
        auto* slTable = slDlg.findChild<QTableWidget*>(QStringLiteral("structLayoutTable"));
        QVERIFY(slInspectBtn && slNameEdit && slSplitter && slPreview && slTable);
        QVERIFY(!slInspectBtn->isEnabled() && !slInspectBtn->toolTip().isEmpty());
        QCOMPARE(slSplitter->orientation(), Qt::Vertical);
        QCOMPARE(slPreview->maximumHeight(), QWIDGETSIZE_MAX);
        slNameEdit->setText(QStringLiteral("Particle"));
        QVERIFY(slInspectBtn->isEnabled());
        gridlock::core::hpc::StructLayoutReport rep;
        rep.structName = QStringLiteral("Particle"); rep.totalSize = 16; rep.naturalAlignment = 8; rep.totalPaddingBytes = 7; rep.cacheLineCount = 1; rep.packedSize = 9;
        decltype(rep.entries)::value_type hole;
        hole.name = QStringLiteral("<padding>"); hole.byteOffset = 1; hole.byteSize = 7; hole.isPaddingHole = true; hole.cacheLineStart = 0; hole.cacheLineEnd = 0;
        rep.entries.push_back(hole);
        slDlg.displayReport(rep);
        QVERIFY(slTable->rowCount() >= 2);
        QCOMPARE(slTable->item(1, 0)->foreground().color(), QColor(lightPal.warningHex));
    }
}
