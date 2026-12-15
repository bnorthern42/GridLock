/**
 * @file test_snippets.cpp
 * @brief Behavioral tests for SnippetEngine, SnippetSession, SnippetRegistry, and LSP snippet completions.
 */

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/SnippetEngine.hpp"
#include "core/editor/SnippetRegistry.hpp"
#include "core/lsp/FortlsLspClient.hpp"

using namespace gridlock::core::editor;

class TestSnippets : public QObject {
  Q_OBJECT

 private slots:
  void parsePlaceholdersChoicesEscapesAndIndent() {
    const std::string tmpl =
        "for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n"
        "  // cost \\$100 ${3|add,sub,mul|}\n"
        "  $0\n"
        "}";
    const ParsedSnippet parsed = SnippetEngine::parse(tmpl, "    ");
    QCOMPARE(QString::fromStdString(parsed.expandedText),
             QStringLiteral("for (size_t i = 0; i < n; ++i) {\n"
                            "      // cost $100 add\n"
                            "      \n"
                            "    }"));
    // Tab-stop order: 1, 2, 3, 0
    QCOMPARE(parsed.tabStops.size(), static_cast<size_t>(4));
    QCOMPARE(parsed.tabStops[0].index, 1);
    QCOMPARE(parsed.tabStops[1].index, 2);
    QCOMPARE(parsed.tabStops[2].index, 3);
    QCOMPARE(parsed.tabStops[3].index, 0);
  }

  void sessionMirroredEditTabShiftTabAndUndo() {
    BufferEngine engine("int main() {\n  fori\n}\n");
    const size_t start = engine.text().find("fori");
    QVERIFY(start != std::string::npos);

    SnippetSession session;
    const std::string tmpl = "for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n  $0\n}";
    QVERIFY(session.start(engine, start, start + 4, tmpl, "  "));
    QVERIFY(session.isActive());
    QCOMPARE(session.activeTabStopIndex(), 1);

    // Edit placeholder $1 -> all 3 mirrored occurrences update live.
    QVERIFY(session.editActivePlaceholder(engine, "idx"));
    QVERIFY(engine.text().find("for (size_t idx = 0; idx < n; ++idx)") != std::string::npos);

    // Advance Tab -> $2
    QVERIFY(session.advanceTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 2);
    QVERIFY(session.editActivePlaceholder(engine, "count"));
    QVERIFY(engine.text().find("idx < count; ++idx") != std::string::npos);

    // Shift+Tab -> back to $1
    QVERIFY(session.previousTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 1);

    // Advance twice -> $2 -> $0 (advances to $0 and exits session)
    QVERIFY(session.advanceTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 2);
    QVERIFY(session.advanceTabStop(engine));
    QVERIFY(!session.isActive());

    // Undo reverts the session cleanly.
    QVERIFY(engine.undo());
  }

  void sessionEscapeAndOutsideCancel() {
    BufferEngine engine("hello\n");
    SnippetSession session;
    QVERIFY(session.start(engine, 5, 5, " ${1:a} ${2:b} $0", ""));
    QVERIFY(session.isActive());
    session.cancelIfOutside(0);
    QVERIFY(!session.isActive());

    QVERIFY(session.start(engine, 0, 0, "${1:x}$0", ""));
    QVERIFY(session.isActive());
    session.cancel();
    QVERIFY(!session.isActive());
  }

  void registryBuiltinsAndUserJson() {
    const auto cppSnips = SnippetRegistry::matchingSnippetsForFile(QStringLiteral("/tmp/demo.cpp"), QStringLiteral("omp"));
    bool foundOmp = false;
    for (const auto& s : cppSnips) {
      if (s.prefix == QStringLiteral("omp_par")) foundOmp = true;
    }
    QVERIFY(foundOmp);

    const auto fortranSnips = SnippetRegistry::matchingSnippetsForFile(QStringLiteral("/tmp/solver.f90"), QStringLiteral("sub"));
    bool foundSub = false;
    for (const auto& s : fortranSnips) {
      if (s.prefix == QStringLiteral("sub")) foundSub = true;
    }
    QVERIFY(foundSub);

    const auto luaSnips = SnippetRegistry::matchingSnippetsForFile(QStringLiteral("/tmp/hook.lua"), QStringLiteral("bp"));
    bool foundBp = false;
    for (const auto& s : luaSnips) {
      if (s.prefix == QStringLiteral("bp_cb")) foundBp = true;
    }
    QVERIFY(foundBp);

    // User JSON snippet loading
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QFile f(tmp.filePath(QStringLiteral("cpp.json")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("{\n"
            "  \"My Custom Macro\": {\n"
            "    \"prefix\": \"my_custom_snip\",\n"
            "    \"language\": \"cpp\",\n"
            "    \"body\": [\"// $1\", \"int ${1:val} = ${2:0};$0\"],\n"
            "    \"description\": \"Custom test snippet\"\n"
            "  }\n"
            "}\n");
    f.close();

    const auto custom = SnippetRegistry::matchingSnippetsForFile(
        QStringLiteral("/tmp/demo.cpp"), QStringLiteral("my_custom"), tmp.path());
    QCOMPARE(custom.size(), 1);
    QCOMPARE(custom[0].prefix, QStringLiteral("my_custom_snip"));
  }

  void lspSnippetInsertTextFormatParsed() {
    QJsonObject itemObj;
    itemObj.insert(QStringLiteral("label"), QStringLiteral("do_loop"));
    itemObj.insert(QStringLiteral("insertText"), QStringLiteral("do ${1:i} = 1, ${2:n}\n  $0\nend do"));
    itemObj.insert(QStringLiteral("insertTextFormat"), 2);
    itemObj.insert(QStringLiteral("kind"), 15);
    QJsonArray arr;
    arr.append(itemObj);
    const auto parsed = gridlock::core::FortlsLspClient::parseCompletionItems(arr);
    QCOMPARE(parsed.size(), 1);
    QVERIFY(parsed[0].isSnippet);
  }
};

QTEST_MAIN(TestSnippets)
#include "test_snippets.moc"
