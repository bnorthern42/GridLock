/**
 * @file test_file_trust_workspace.cpp
 * @brief Verifies File -> Project & Config -> Trust Workspace / Manage Workspace Trust
 *        menu placement, depth-1 cap, explicit confirmation/revocation, and live banner sync.
 */
#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/WorkspaceTrustBannerWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"

namespace {

int countVisibleDirectItems(const QMenu* menu) {
  int count = 0;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    ++count;
  }
  return count;
}

int maxSubmenuDepth(const QMenu* menu, int depth = 0) {
  int deepest = depth;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    if (QMenu* sub = act->menu()) {
      deepest = (std::max)(deepest, maxSubmenuDepth(sub, depth + 1));
    }
  }
  return deepest;
}

QString stripMnemonics(QString s) {
  s.replace(QStringLiteral("&&"), QStringLiteral("\x01"));
  s.remove(QLatin1Char('&'));
  s.replace(QLatin1Char('\x01'), QLatin1Char('&'));
  return s;
}

}  // namespace

class TestFileTrustWorkspace : public QObject {
  Q_OBJECT

 private slots:
  void testFileMenuTrustWorkspaceLifecycleAndPropagation() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    // 1. Placement under File -> Project & Config, preserving <= 12 direct items and max depth 1.
    auto* fileMenu = mw.findChild<QMenu*>(QStringLiteral("menuFile"));
    QVERIFY(fileMenu != nullptr);
    auto* projCfgMenu = fileMenu->findChild<QMenu*>(QStringLiteral("menuFileProjectConfig"));
    QVERIFY(projCfgMenu != nullptr);
    QCOMPARE(maxSubmenuDepth(fileMenu), 1);
    QVERIFY2(countVisibleDirectItems(fileMenu) <= 12,
             qPrintable(QStringLiteral("File menu has %1 direct items (limit <= 12)")
                            .arg(countVisibleDirectItems(fileMenu))));

    auto* trustAct = projCfgMenu->findChild<QAction*>(QStringLiteral("actionFileTrustWorkspace"));
    QVERIFY2(trustAct != nullptr,
             "actionFileTrustWorkspace must live inside File -> Project & Config");

    // 2. No workspace open -> disabled.
    emit projCfgMenu->aboutToShow();
    QVERIFY2(!trustAct->isEnabled(), "Trust Workspace action must be disabled when no workspace is open");
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Trust Workspace..."));

    // 3. Open untrusted workspace -> enabled with "Trust Workspace...".
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
    QVERIFY(!cfg.isWorkspaceTrusted(wsDir.path()));
    emit projCfgMenu->aboutToShow();
    QVERIFY(trustAct->isEnabled());
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Trust Workspace..."));

    // Open a WorkspaceTrustBannerWidget bound to the same workspace to verify live banner propagation.
    gridlock::ui::WorkspaceTrustBannerWidget banner(&mw);
    banner.setWorkspaceRoot(wsDir.path());
    banner.show();
    QApplication::processEvents();
    QVERIFY(!banner.isHidden());

    auto triggerDialogAndClick = [&](const QString& buttonObjName, bool* outSawPath = nullptr,
                                     bool* outSawCapabilities = nullptr) {
      bool dialogSeen = false;
      QTimer::singleShot(0, &mw, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) box = mw.findChild<QMessageBox*>(QStringLiteral("WorkspaceTrustConfirmDialog"));
        if (!box) return;
        dialogSeen = true;
        const QString fullText = box->text() + QLatin1Char('\n') + box->informativeText();
        if (outSawPath) *outSawPath = fullText.contains(QDir::cleanPath(wsDir.path()));
        if (outSawCapabilities) {
          *outSawCapabilities = fullText.contains(QStringLiteral("LSP"), Qt::CaseInsensitive) &&
                                fullText.contains(QStringLiteral("formatter"), Qt::CaseInsensitive) &&
                                fullText.contains(QStringLiteral("gdbinit"), Qt::CaseInsensitive);
        }
        auto* btn = box->findChild<QPushButton*>(buttonObjName);
        if (btn) {
          btn->click();
        } else {
          box->reject();
        }
      });
      trustAct->trigger();
      QApplication::processEvents();
      QVERIFY2(dialogSeen, "Clicking actionFileTrustWorkspace must open explicit confirmation dialog");
    };

    // 4. Canceling confirmation leaves workspace untrusted (never auto-trusts silently).
    bool sawPath = false;
    bool sawCaps = false;
    triggerDialogAndClick(QStringLiteral("workspaceTrustCancelBtn"), &sawPath, &sawCaps);
    QVERIFY2(sawPath, "Trust confirmation dialog must display the exact workspace path");
    QVERIFY2(sawCaps, "Trust confirmation dialog must list LSP, formatters, and debugger init scripts");
    QVERIFY(!cfg.isWorkspaceTrusted(wsDir.path()));
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Trust Workspace..."));
    QVERIFY(!banner.isHidden());

    // 5. Confirming trust updates trust store, switches label, and hides untrusted banner.
    triggerDialogAndClick(QStringLiteral("workspaceTrustConfirmBtn"));
    QVERIFY(cfg.isWorkspaceTrusted(wsDir.path()));
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Manage Workspace Trust..."));
    QVERIFY(banner.isHidden());

    // 6. Keep Trusted leaves workspace trusted; Revoke Trust revokes and restores banner.
    triggerDialogAndClick(QStringLiteral("workspaceTrustKeepBtn"));
    QVERIFY(cfg.isWorkspaceTrusted(wsDir.path()));
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Manage Workspace Trust..."));

    triggerDialogAndClick(QStringLiteral("workspaceTrustRevokeBtn"));
    QVERIFY(!cfg.isWorkspaceTrusted(wsDir.path()));
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Trust Workspace..."));
    QVERIFY(!banner.isHidden());

    // 7. External trust/revoke calls (e.g. from banner or Preferences) synchronize the File action.
    cfg.trustWorkspace(wsDir.path());
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Manage Workspace Trust..."));
    QVERIFY(banner.isHidden());

    cfg.revokeWorkspaceTrust(wsDir.path());
    QCOMPARE(stripMnemonics(trustAct->text()), QStringLiteral("Trust Workspace..."));
    QVERIFY(!banner.isHidden());

    mw.close();
  }
};

QTEST_MAIN(TestFileTrustWorkspace)
#include "test_file_trust_workspace.moc"
