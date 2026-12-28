#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/FileColorHighlightService.hpp"
#include "ui/utils/FileColorHighlightUi.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

namespace {

class ScopedCwdGuard {
public:
  explicit ScopedCwdGuard(const QString& targetDir) : m_prevDir(QDir::currentPath()) {
    m_changed = QDir::setCurrent(targetDir);
  }
  ~ScopedCwdGuard() {
    if (!m_prevDir.isEmpty()) {
      (void)QDir::setCurrent(m_prevDir);
    }
  }
  ScopedCwdGuard(const ScopedCwdGuard&) = delete;
  ScopedCwdGuard& operator=(const ScopedCwdGuard&) = delete;

  [[nodiscard]] bool changed() const noexcept { return m_changed; }

private:
  QString m_prevDir;
  bool m_changed = false;
};

bool writeTextFile(const QString& filePath, const QString& content) {
  const QFileInfo fi(filePath);
  if (!QDir().mkpath(fi.absolutePath())) return false;
  QFile f(filePath);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return false;
  const QByteArray bytes = content.toUtf8();
  return f.write(bytes) == bytes.size();
}

QString canonicalCleanPath(const QString& path) {
  const QFileInfo fi(path);
  const QString resolved = fi.exists() && !fi.canonicalFilePath().isEmpty()
                               ? fi.canonicalFilePath()
                               : fi.absoluteFilePath();
  return QDir::cleanPath(QDir::fromNativeSeparators(resolved));
}

}  // namespace

class TestExplorerBuildRegAndHighlightRoot : public QObject {
  Q_OBJECT

private slots:
  void testInitialCwdHighlightRoot() {
    QTemporaryDir isolatedHome;
    QVERIFY(isolatedHome.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", isolatedHome.path().toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCfgGuard("XDG_CONFIG_HOME", isolatedHome.filePath("cfg").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgStateGuard("XDG_STATE_HOME", isolatedHome.filePath("state").toUtf8());
    const gridlock::ui_test::ScopedEnvGuard xdgCacheGuard("XDG_CACHE_HOME", isolatedHome.filePath("cache").toUtf8());

    QTemporaryDir ws1;
    QTemporaryDir ws2;
    QVERIFY(ws1.isValid());
    QVERIFY(ws2.isValid());

    const QString mainCpp = ws1.filePath(QStringLiteral("src/main.cpp"));
    QVERIFY(writeTextFile(mainCpp, QStringLiteral("int main() { return 0; }\n")));

    auto& svc = gridlock::core::FileColorHighlightService::instance();
    const bool prevEnabled = svc.isEnabled();
    struct RestoreHighlightState {
      gridlock::core::FileColorHighlightService& svc;
      bool prevEnabled = false;
      ~RestoreHighlightState() {
        svc.setProjectRoot(QString());
        svc.setEnabled(prevEnabled, false);
      }
    } restoreState{svc, prevEnabled};

    svc.setProjectRoot(QString());
    svc.setEnabled(true, false);
    QVERIFY(svc.projectRoot().isEmpty());

    const ScopedCwdGuard cwdGuard(ws1.path());
    QVERIFY(cwdGuard.changed());

    gridlock::ui::ProjectExplorerWidget explorer;
    QCoreApplication::processEvents();

    const QString expectedWs1 = canonicalCleanPath(ws1.path());
    QCOMPARE(svc.projectRoot(), expectedWs1);
    QCOMPARE(svc.configFilePath(), QDir(expectedWs1).filePath(QStringLiteral(".gridlock/highlighted_files.json")));

    // Constructing the explorer must not eagerly create .gridlock/ or highlighted_files.json.
    QVERIFY(!QFileInfo::exists(QDir(expectedWs1).filePath(QStringLiteral(".gridlock"))));
    QVERIFY(!QFileInfo::exists(svc.configFilePath()));

    // Setting a highlight color persists relative keys into <cwd>/.gridlock/highlighted_files.json.
    svc.setColor(mainCpp, QColor(QStringLiteral("#E06C75")), true);
    QVERIFY(QFileInfo::exists(svc.configFilePath()));

    QFile jsonFile(svc.configFilePath());
    QVERIFY(jsonFile.open(QIODevice::ReadOnly));
    const QJsonDocument doc = QJsonDocument::fromJson(jsonFile.readAll());
    QVERIFY(doc.isObject());
    const QJsonObject colorsObj = doc.object().value(QStringLiteral("colors")).toObject();
    QVERIFY(colorsObj.contains(QStringLiteral("src/main.cpp")));
    QCOMPARE(colorsObj.size(), 1);

    // Manage dialog displays relative path and enables Open Config File.
    gridlock::ui::FileColorHighlightManageDialog manageDlg;
    auto* table = manageDlg.findChild<QTableWidget*>(QStringLiteral("highlightRulesTable"));
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 1);
    QCOMPARE(table->item(0, 0)->text(), QStringLiteral("src/main.cpp"));
    auto* openCfgBtn = manageDlg.findChild<QPushButton*>(QStringLiteral("highlightOpenConfigBtn"));
    QVERIFY(openCfgBtn != nullptr);
    QVERIFY(openCfgBtn->isEnabled());

    // Switching workspace via setRootPath updates FileColorHighlightService cleanly.
    explorer.setRootPath(ws2.path());
    const QString expectedWs2 = canonicalCleanPath(ws2.path());
    QCOMPARE(svc.projectRoot(), expectedWs2);
    QVERIFY(!QFileInfo::exists(QDir(expectedWs2).filePath(QStringLiteral(".gridlock"))));
    QVERIFY(QFileInfo::exists(QDir(expectedWs1).filePath(QStringLiteral(".gridlock/highlighted_files.json"))));

    // Constructing another explorer while an explicit valid project root is already set must not clobber it.
    gridlock::ui::ProjectExplorerWidget secondExplorer;
    QCoreApplication::processEvents();
    QCOMPARE(svc.projectRoot(), expectedWs2);
  }
};

QTEST_MAIN(TestExplorerBuildRegAndHighlightRoot)
#include "test_explorer_build_reg_and_highlight_root.moc"
