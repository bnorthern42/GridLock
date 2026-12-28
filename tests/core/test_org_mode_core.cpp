/**
 * @file test_org_mode_core.cpp
 * @brief Headless verification suite for built-in core Org-mode support:
 *        language detection & metadata, clangd exclusion, full syntax highlighting with
 *        false-positive guards, #+begin_src embedded language injection, hierarchical outline
 *        & editor folding, 20k-char/50k-line scale safety, and dark/light theme polarity.
 */

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QModelIndex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest/QtTest>

#include <string>
#include <vector>

#include "core/editor/PieceTable.hpp"
#include "core/lsp/ClangdLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/org/OrgDocumentParser.hpp"
#include "core/utils/SearchEverywhereEngine.hpp"
#include "core/utils/SourceFileDialogFilters.hpp"
#include "services/editor/TreeSitterLexer.hpp"
#include "services/editor/TreeSitterService.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/views/editor/AstOutlineWidget.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"

using gridlock::core::ClangdLspClient;
using gridlock::core::ConfigManager;
using gridlock::core::ThemeManager;
using gridlock::core::editor::PieceTable;
using gridlock::core::org::OrgDocument;
using gridlock::core::org::OrgFoldKind;
using gridlock::core::org::parseOrgDocument;
using gridlock::core::utils::SearchEverywhereEngine;
using gridlock::core::utils::SourceFileDialogFilters;
using gridlock::services::editor::EditorLanguage;
using gridlock::services::editor::HighlightSpan;
namespace HighlightStyle = gridlock::services::editor::HighlightStyle;
using gridlock::services::editor::LexerLanguageRegistry;
using gridlock::services::editor::SyntaxPalette;
using gridlock::services::editor::TokenKind;
using gridlock::services::editor::TreeSitterService;
using gridlock::services::editor::detail::lex_snapshot_range;
using gridlock::services::editor::detail::lex_snippet_for_language;
using gridlock::ui::AstOutlinePanel;
using gridlock::ui::FileIconProvider;
using gridlock::ui::SourceCodeView;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

bool hasSpanAt(const std::vector<HighlightSpan>& spans,
               std::string_view line,
               std::string_view needle,
               TokenKind expectedKind,
               uint8_t requiredStyleMask = HighlightStyle::None) {
  const size_t pos = line.find(needle);
  if (pos == std::string_view::npos) return false;
  const size_t end = pos + needle.size();
  for (const auto& sp : spans) {
    const size_t spEnd = sp.byte_start + sp.byte_len;
    if (sp.byte_start <= pos && spEnd >= end && sp.kind == expectedKind &&
        (sp.style_flags & requiredStyleMask) == requiredStyleMask) {
      return true;
    }
  }
  return false;
}

bool hasAnySpanCovering(const std::vector<HighlightSpan>& spans,
                        std::string_view line,
                        std::string_view needle,
                        uint8_t forbiddenStyleBit) {
  const size_t pos = line.find(needle);
  if (pos == std::string_view::npos) return false;
  const size_t end = pos + needle.size();
  for (const auto& sp : spans) {
    const size_t spEnd = sp.byte_start + sp.byte_len;
    if (sp.byte_start < end && spEnd > pos && (sp.style_flags & forbiddenStyleBit) != 0) {
      return true;
    }
  }
  return false;
}

}  // namespace

class TestOrgModeCore : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    m_tmpDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmpDir->isValid());
    const QByteArray cfgPath = m_tmpDir->filePath(QStringLiteral("cfg")).toUtf8();
    m_cfgGuard = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", cfgPath);
    m_xdgCfgGuard = std::make_unique<ScopedEnvGuard>("XDG_CONFIG_HOME", cfgPath);
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void testLanguageMetadataIconsFiltersSearchAndClangdExclusion() {
    // 1. Language detection (case-insensitive) for .org and .org_archive
    QCOMPARE(TreeSitterService::detect_from_filename("notes.org"), EditorLanguage::Org);
    QCOMPARE(TreeSitterService::detect_from_filename("NOTES.ORG"), EditorLanguage::Org);
    QCOMPARE(TreeSitterService::detect_from_filename("tasks.org_archive"), EditorLanguage::Org);
    QCOMPARE(TreeSitterService::detect_from_filename("TASKS.ORG_ARCHIVE"), EditorLanguage::Org);
    QCOMPARE(TreeSitterService::language_id(EditorLanguage::Org), std::string_view("org"));
    QCOMPARE(TreeSitterService::language_from_id("org"), EditorLanguage::Org);
    QVERIFY(TreeSitterService::is_data_doc_language(EditorLanguage::Org));

    // 2. Comment prefix is "#" and Editor comment toggle uses "#"
    const auto spec = LexerLanguageRegistry::instance().findById(u"org");
    QVERIFY(spec != nullptr);
    QVERIFY(spec->isDataDoc);
    QCOMPARE(spec->lineCommentPrefixes, QStringList{QStringLiteral("#")});

    // 3. OpenSourceFileFilter + SearchEverywhereEngine recognize .org and .org_archive
    const QString filter = SourceFileDialogFilters::buildOpenSourceFileFilter();
    QVERIFY(filter.contains(QStringLiteral("*.org")));
    QVERIFY(filter.contains(QStringLiteral("*.org_archive")));
    const QSet<QString> exts = SourceFileDialogFilters::supportedExtensions();
    QVERIFY(exts.contains(QStringLiteral("org")));
    QVERIFY(exts.contains(QStringLiteral("org_archive")));

    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    for (const QString& name : {QStringLiteral("plan.org"), QStringLiteral("old.org_archive")}) {
      QFile f(wsDir.filePath(name));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("* TODO Item\n");
    }
    const QStringList scanned = SearchEverywhereEngine::scanWorkspaceFiles(wsDir.path());
    QVERIFY2(scanned.contains(QStringLiteral("plan.org")), qPrintable(scanned.join(QLatin1Char(','))));
    QVERIFY2(scanned.contains(QStringLiteral("old.org_archive")), qPrintable(scanned.join(QLatin1Char(','))));

    // 4. FileIconProvider registers "org" descriptor and renders non-null icons for .org and .org_archive
    FileIconProvider iconProvider;
    QVERIFY(FileIconProvider::findIconDescriptor(u"org").has_value());
    QVERIFY(!iconProvider.icon(QFileInfo(wsDir.filePath(QStringLiteral("plan.org")))).isNull());
    QVERIFY(!iconProvider.icon(QFileInfo(wsDir.filePath(QStringLiteral("old.org_archive")))).isNull());

    // 5. clangd NEVER routes .org or .org_archive and an Org-only workspace has zero clangd evidence
    QVERIFY(ClangdLspClient::languageIdForFile(wsDir.filePath(QStringLiteral("plan.org"))).isEmpty());
    QVERIFY(ClangdLspClient::languageIdForFile(wsDir.filePath(QStringLiteral("old.org_archive"))).isEmpty());
    QVERIFY(!ClangdLspClient::workspaceHasClangdEvidence(wsDir.path()));

    // 6. Editor comment toggle inserts and removes "#" on .org buffer
    SourceCodeView view;
    view.setPlainText(QStringLiteral("Hello Org line\n"));
    view.setCurrentFile(wsDir.filePath(QStringLiteral("plan.org")));
    QCOMPARE(view.languageMode(), EditorLanguage::Org);
    view.toggleLineComment();
    QVERIFY2(view.toPlainText().startsWith(QStringLiteral("# ")), qPrintable(view.toPlainText()));
    view.toggleLineComment();
    QCOMPARE(view.toPlainText(), QStringLiteral("Hello Org line\n"));
  }

  void testHighlightingConstructsCustomTodoAndFalsePositiveGuards() {
    const std::string doc =
        "#+TITLE: HPC Notes\n"
        "#+TODO: BACKLOG(b) WIP(w) | DONE(d) DROP(x)\n"
        "# Plain Org comment line\n"
        "* BACKLOG [#A] Build Pipeline [1/3] :hpc:mpi:\n"
        "SCHEDULED: <2026-12-28 Mon> DEADLINE: <2026-12-31 Thu> CLOSED: [2026-12-27 Sun]\n"
        ":PROPERTIES:\n"
        ":ID: hpc-001\n"
        ":END:\n"
        "** DONE [#B] Finished Task [33%] :done_tag:\n"
        "- [ ] Pending item with *bold*, /italic/, _underline_, +strike+, =verbatim=, ~code~\n"
        "- [X] Checked item [fn:1] [[https://example.com][Example]] [[shell:rm -rf /][Bad]]\n"
        "- [-] Partial item with foo_bar_baz and https://example.com/a/b\n"
        "-----\n"
        "| ColA | ColB |\n"
        "|------+------|\n"
        "| val1 | val2 |\n";

    std::vector<std::vector<HighlightSpan>> spans;
    lex_snippet_for_language(doc, EditorLanguage::Org, spans);
    QCOMPARE(spans.size(), size_t{17});

    // Line 0: #+TITLE: keyword vs value
    QVERIFY(hasSpanAt(spans[0], "#+TITLE: HPC Notes", "#+TITLE:", TokenKind::Preprocessor, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[0], "#+TITLE: HPC Notes", "HPC Notes", TokenKind::String));

    // Line 2: # comment (NOT keyword)
    QVERIFY(hasSpanAt(spans[2], "# Plain Org comment line", "# Plain Org comment line",
                      TokenKind::Comment, HighlightStyle::Italic));

    // Line 3: custom active BACKLOG, [#A], progress cookie [1/3], :hpc:mpi:
    const std::string_view l3 = "* BACKLOG [#A] Build Pipeline [1/3] :hpc:mpi:";
    QVERIFY(hasSpanAt(spans[3], l3, "BACKLOG", TokenKind::Register, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[3], l3, "[#A]", TokenKind::Number, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[3], l3, "[1/3]", TokenKind::Number, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[3], l3, ":hpc:mpi:", TokenKind::Preprocessor, HighlightStyle::Italic));

    // Line 4: planning + active/inactive timestamps
    const std::string_view l4 =
        "SCHEDULED: <2026-12-28 Mon> DEADLINE: <2026-12-31 Thu> CLOSED: [2026-12-27 Sun]";
    QVERIFY(hasSpanAt(spans[4], l4, "SCHEDULED:", TokenKind::Keyword, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[4], l4, "DEADLINE:", TokenKind::Keyword, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[4], l4, "CLOSED:", TokenKind::Keyword, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[4], l4, "<2026-12-28 Mon>", TokenKind::Type, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[4], l4, "[2026-12-27 Sun]", TokenKind::Comment, HighlightStyle::Italic));

    // Lines 5-7: drawer + property key/value
    QVERIFY(hasSpanAt(spans[5], ":PROPERTIES:", ":PROPERTIES:", TokenKind::Preprocessor, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[6], ":ID: hpc-001", ":ID:", TokenKind::Type, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[6], ":ID: hpc-001", "hpc-001", TokenKind::String));
    QVERIFY(hasSpanAt(spans[7], ":END:", ":END:", TokenKind::Preprocessor, HighlightStyle::Bold));

    // Line 8: DONE state + [33%]
    const std::string_view l8 = "** DONE [#B] Finished Task [33%] :done_tag:";
    QVERIFY(hasSpanAt(spans[8], l8, "DONE", TokenKind::String, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[8], l8, "[33%]", TokenKind::Number, HighlightStyle::Bold));

    // Line 9: checkbox + inline markup
    const std::string_view l9 =
        "- [ ] Pending item with *bold*, /italic/, _underline_, +strike+, =verbatim=, ~code~";
    QVERIFY(hasSpanAt(spans[9], l9, "[ ]", TokenKind::Keyword, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[9], l9, "*bold*", TokenKind::Keyword, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[9], l9, "/italic/", TokenKind::Type, HighlightStyle::Italic));
    QVERIFY(hasSpanAt(spans[9], l9, "_underline_", TokenKind::Function, HighlightStyle::Underline));
    QVERIFY(hasSpanAt(spans[9], l9, "+strike+", TokenKind::Comment, HighlightStyle::StrikeOut));
    QVERIFY(hasSpanAt(spans[9], l9, "=verbatim=", TokenKind::String));
    QVERIFY(hasSpanAt(spans[9], l9, "~code~", TokenKind::String));

    // Line 10: [X], [fn:1], safe link vs inert unsafe shell: link
    const std::string_view l10 =
        "- [X] Checked item [fn:1] [[https://example.com][Example]] [[shell:rm -rf /][Bad]]";
    QVERIFY(hasSpanAt(spans[10], l10, "[X]", TokenKind::String, HighlightStyle::Bold));
    QVERIFY(hasSpanAt(spans[10], l10, "[fn:1]", TokenKind::Preprocessor));
    QVERIFY(hasSpanAt(spans[10], l10, "Example", TokenKind::Function, HighlightStyle::Underline));
    QVERIFY(hasSpanAt(spans[10], l10, "shell:rm -rf /", TokenKind::Register, HighlightStyle::StrikeOut));

    // Line 11: false-positive guards (foo_bar_baz NOT underlined, URL slashes NOT italic!)
    const std::string_view l11 = "- [-] Partial item with foo_bar_baz and https://example.com/a/b";
    QVERIFY(!hasAnySpanCovering(spans[11], l11, "foo_bar_baz", HighlightStyle::Underline));
    QVERIFY(!hasAnySpanCovering(spans[11], l11, "https://example.com/a/b", HighlightStyle::Italic));

    // Lines 12-14: horizontal rule + pipe table + separator
    QVERIFY(hasSpanAt(spans[12], "-----", "-----", TokenKind::Operator));
    QVERIFY(hasSpanAt(spans[13], "| ColA | ColB |", "|", TokenKind::Operator));
    QVERIFY(hasSpanAt(spans[14], "|------+------|", "|------+------|", TokenKind::Operator));
  }

  void testSrcBlockInjectionAndBlockBoundaryIsolation() {
    const std::string doc =
        "* Real Heading\n"
        "#+begin_src cpp\n"
        "int main() {\n"
        "*ptr = 1; // note\n"
        "return 0;\n"
        "}\n"
        "#+END_SRC\n"
        "#+begin_src sh\n"
        "if [ -n \"$HOME\" ]; then echo hi; fi\n"
        "#+end_src\n"
        "#+begin_src totallyunknownlang\n"
        "opaque content\n"
        "#+end_src\n"
        "#+begin_comment\n"
        "* Not A Heading Inside Comment\n"
        "#+end_comment\n"
        "* Trailing Real Heading\n";

    std::vector<std::vector<HighlightSpan>> spans;
    lex_snippet_for_language(doc, EditorLanguage::Org, spans);
    QCOMPARE(spans.size(), size_t{18});

    // C++ injection: `int`, `// note`, `return`
    QVERIFY(hasSpanAt(spans[2], "int main() {", "int", TokenKind::Type));
    QVERIFY(hasSpanAt(spans[3], "*ptr = 1; // note", "// note", TokenKind::Comment));
    QVERIFY(hasSpanAt(spans[4], "return 0;", "return", TokenKind::Keyword));
    // Case-insensitive #+END_SRC closes block
    QVERIFY(hasSpanAt(spans[6], "#+END_SRC", "#+END_SRC", TokenKind::Preprocessor, HighlightStyle::Bold));

    // Shell injection: `if`, `then`, `fi`
    QVERIFY(hasSpanAt(spans[8], "if [ -n \"$HOME\" ]; then echo hi; fi", "if", TokenKind::Keyword));
    QVERIFY(hasSpanAt(spans[8], "if [ -n \"$HOME\" ]; then echo hi; fi", "fi", TokenKind::Keyword));

    // Unknown language falls back cleanly to String without crash
    QVERIFY(hasSpanAt(spans[11], "opaque content", "opaque content", TokenKind::String));

    // Mid-file viewport lexing (first_ln > 0) restores src-block state cleanly!
    PieceTable pt;
    pt.insert(0, doc);
    std::vector<std::vector<HighlightSpan>> midSpans(3);
    lex_snapshot_range(pt.snapshot(), EditorLanguage::Org, 3, 3, midSpans);
    QVERIFY(hasSpanAt(midSpans[0], "*ptr = 1; // note", "// note", TokenKind::Comment));
    QVERIFY(hasSpanAt(midSpans[1], "return 0;", "return", TokenKind::Keyword));

    // Parser MUST ignore `*ptr = 1;` and `* Not A Heading Inside Comment`!
    const OrgDocument parsed = parseOrgDocument(doc);
    QCOMPARE(parsed.headings.size(), size_t{2});
    QCOMPARE(parsed.headings[0].title, std::string("Real Heading"));
    QCOMPARE(parsed.headings[1].title, std::string("Trailing Real Heading"));
  }

  void testHierarchicalOutlineFoldingAndDataDocToggle() {
    const std::string doc =
        "#+TITLE: Study\n"
        "* Root A :top:\n"
        ":PROPERTIES:\n"
        ":OWNER: hpc\n"
        ":END:\n"
        "** Child A1\n"
        "#+begin_src python\n"
        "def f():\n"
        "    return 42\n"
        "#+end_src\n"
        "*** Leaf A1a\n"
        "Body text\n"
        "* Root B\n"
        ":UNCLOSED_DRAWER:\n"
        "Still safe\n";

    const OrgDocument parsed = parseOrgDocument(doc);
    QCOMPARE(parsed.headings.size(), size_t{4});
    QCOMPARE(parsed.headings[0].parentIndex, -1);
    QCOMPARE(parsed.headings[0].startLine, size_t{1});
    QCOMPARE(parsed.headings[0].endLine, size_t{11});
    QCOMPARE(parsed.headings[1].parentIndex, 0);
    QCOMPARE(parsed.headings[1].startLine, size_t{5});
    QCOMPARE(parsed.headings[1].endLine, size_t{11});
    QCOMPARE(parsed.headings[2].parentIndex, 1);
    QCOMPARE(parsed.headings[2].startLine, size_t{10});
    QCOMPARE(parsed.headings[2].endLine, size_t{11});
    QCOMPARE(parsed.headings[3].parentIndex, -1);
    QCOMPARE(parsed.headings[3].startLine, size_t{12});

    // Fold spans include headings, closed :PROPERTIES: drawer (2..4), closed src block (6..9), and NO unclosed drawer!
    bool hasPropsFold = false;
    bool hasSrcFold = false;
    bool hasRootAFold = false;
    bool hasUnclosedDrawer = false;
    for (const auto& f : parsed.foldRanges) {
      if (f.kind == OrgFoldKind::Drawer && f.startLine == 2 && f.endLine == 4) hasPropsFold = true;
      if (f.kind == OrgFoldKind::Block && f.startLine == 6 && f.endLine == 9) hasSrcFold = true;
      if (f.kind == OrgFoldKind::Heading && f.startLine == 1 && f.endLine == 11) hasRootAFold = true;
      if (f.kind == OrgFoldKind::Drawer && f.startLine == 13) hasUnclosedDrawer = true;
    }
    QVERIFY(hasPropsFold);
    QVERIFY(hasSrcFold);
    QVERIFY(hasRootAFold);
    QVERIFY(!hasUnclosedDrawer);

    // Wire into SourceCodeView + AstOutlinePanel: verify nested tree + jump-to-line + editor fold tree!
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());
    const QString orgPath = wsDir.filePath(QStringLiteral("study.org"));
    {
      QFile f(orgPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write(doc.data(), static_cast<qint64>(doc.size()));
    }

    SourceCodeView view;
    view.setPlainText(QString::fromUtf8(doc.data(), static_cast<qsizetype>(doc.size())));
    view.setCurrentFile(orgPath);
    QCOMPARE(view.languageMode(), EditorLanguage::Org);
    QVERIFY(!view.bufferEngine().fold_tree().empty());

    AstOutlinePanel outline;
    outline.attachToSourceCodeView(&view);
    outline.syncFromAttachedView();
    const auto* model = outline.model();
    QVERIFY(model != nullptr);
    QCOMPARE(model->rowCount(), 2);  // Root A, Root B
    const QModelIndex rootA = model->index(0, 0);
    QCOMPARE(model->rowCount(rootA), 1);  // Child A1
    const QModelIndex childA1 = model->index(0, 0, rootA);
    QCOMPARE(model->rowCount(childA1), 1);  // Leaf A1a
    const QModelIndex leafA1a = model->index(0, 0, childA1);
    QCOMPARE(model->jumpLineOneBasedForIndex(leafA1a), 11);  // 0-based line 10 -> 1-based line 11
    QSignalSpy jumpSpy(&outline, &AstOutlinePanel::jumpToLineRequested);
    QVERIFY(outline.activateIndex(leafA1a));
    QCOMPARE(jumpSpy.count(), 1);
    QCOMPARE(jumpSpy.at(0).at(0).toInt(), 11);

    // Respect data_doc highlighting toggle
    view.setDataDocHighlightingEnabled(false);
    QVERIFY(!view.dataDocHighlightingEnabled());
    view.setDataDocHighlightingEnabled(true);
    QVERIFY(view.dataDocHighlightingEnabled());
  }

  void testScaleAndThemePolarity() {
    // 1. 20,000-character single line + 50,000-line Org document complete swiftly without hang/crash
    std::string longLine = "* TODO " + std::string(20000, 'a') + " *bold* _under_\n";
    std::vector<std::vector<HighlightSpan>> longSpans;
    QElapsedTimer timer;
    timer.start();
    lex_snippet_for_language(longLine, EditorLanguage::Org, longSpans);
    QVERIFY(!longSpans.empty());
    QVERIFY2(timer.elapsed() < 5000, qPrintable(QStringLiteral("20k-char line took %1ms").arg(timer.elapsed())));

    std::string bigDoc;
    bigDoc.reserve(50000 * 24);
    for (int i = 0; i < 50000; ++i) {
      if (i % 100 == 0) bigDoc += "* Heading " + std::to_string(i) + "\n";
      else if (i % 50 == 0) bigDoc += "** Subheading " + std::to_string(i) + "\n";
      else bigDoc += "- [ ] Task line " + std::to_string(i) + "\n";
    }
    timer.restart();
    const OrgDocument bigParsed = parseOrgDocument(bigDoc);
    QCOMPARE(bigParsed.headings.size(), size_t{1000});
    QVERIFY2(timer.elapsed() < 5000, qPrintable(QStringLiteral("50k-line parse took %1ms").arg(timer.elapsed())));

    // 2. Dark and light ThemeManager palettes produce distinct semantic colors (no hardcoded dark-only hexes)
    const auto darkPal = ThemeManager::paletteForTheme(QStringLiteral("gridlock_slate"));
    const auto lightPal = ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));
    const auto darkSyn = SyntaxPalette::forTheme(QStringLiteral("gridlock_slate"), true,
                                                 QColor(darkPal.canvasHex), QColor(darkPal.textHex),
                                                 QColor(darkPal.accentHex), QColor(darkPal.mutedTextHex));
    const auto lightSyn = SyntaxPalette::forTheme(QStringLiteral("daylight_light"), false,
                                                  QColor(lightPal.canvasHex), QColor(lightPal.textHex),
                                                  QColor(lightPal.accentHex), QColor(lightPal.mutedTextHex));
    QVERIFY(darkSyn.keyword != lightSyn.keyword);
    QVERIFY(darkSyn.string_lit != lightSyn.string_lit);
    QVERIFY(darkSyn.preprocessor != lightSyn.preprocessor);
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
};

QTEST_MAIN(TestOrgModeCore)
#include "test_org_mode_core.moc"
