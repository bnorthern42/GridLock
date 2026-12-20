/**
 * @file test_snippets.cpp
 * @brief Behavioral tests for SnippetEngine, SnippetSession, TOML SnippetRegistry,
 *        duplicate-trigger detection / trigger renaming, and multi-forge SnippetPackImporter.
 */

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QTableWidget>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QtTest/QtTest>

#include "core/editor/BufferEngine.hpp"
#include "core/editor/SnippetEngine.hpp"
#include "core/editor/SnippetPackImporter.hpp"
#include "core/editor/SnippetRegistry.hpp"
#include "core/input/KeyChordTrie.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/managers/ConfigManager.hpp"
#include "ui/dialogs/preferences/SnippetSettingsPage.hpp"
#include "ui/views/editor/SnippetSyntaxHighlighter.hpp"

using namespace gridlock::core::editor;

class TestSnippets : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_isolatedCfgDir;

 private slots:
  void initTestCase() {
    QVERIFY(m_isolatedCfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", m_isolatedCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();
  }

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

    QVERIFY(session.editActivePlaceholder(engine, "idx"));
    QVERIFY(engine.text().find("for (size_t idx = 0; idx < n; ++idx)") != std::string::npos);

    QVERIFY(session.advanceTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 2);
    QVERIFY(session.editActivePlaceholder(engine, "count"));
    QVERIFY(engine.text().find("idx < count; ++idx") != std::string::npos);

    QVERIFY(session.previousTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 1);

    QVERIFY(session.advanceTabStop(engine));
    QCOMPARE(session.activeTabStopIndex(), 2);
    QVERIFY(session.advanceTabStop(engine));
    QVERIFY(!session.isActive());

    QVERIFY(engine.undo());
  }

  void tomlRoundTripMultilineLiteralSlugAndTripleQuoteFallback() {
    QCOMPARE(SnippetRegistry::extractSlugFromFileName(
                 QStringLiteral("/tmp/snippets-mpi_collectives_cpp.toml")),
             QStringLiteral("mpi_collectives_cpp"));
    QCOMPARE(SnippetRegistry::extractSlugFromFileName(
                 QStringLiteral("snippets-fortran_openmp_helpers.toml")),
             QStringLiteral("fortran_openmp_helpers"));

    SnippetPackDocument doc;
    doc.hasPackHeader = true;
    doc.pack.slug = QStringLiteral("mpi_collectives_cpp");
    doc.pack.title = QStringLiteral("MPI Collectives & Halo Exchange");
    doc.pack.description = QStringLiteral("Non-blocking MPI_Isend/Irecv templates");
    doc.pack.language = QStringLiteral("cpp");
    doc.pack.author = QStringLiteral("bnorthern42");
    doc.pack.version = QStringLiteral("1.2.0");

    SnippetTemplate s1;
    s1.label = QStringLiteral("Non-Blocking Halo Exchange");
    s1.prefix = QStringLiteral("mpi_halo");
    s1.language = QStringLiteral("cpp");
    s1.version = QStringLiteral("1.2.0");
    s1.description = QStringLiteral("Posted Irecv/Isend pair");
    s1.enabled = true;
    s1.body = QStringLiteral(
        "MPI_Request reqs[4];\n"
        "MPI_Irecv(${1:recv_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[0]);\n"
        "$0");
    doc.snippets.append(s1);

    // Body containing literal ''' tests fallback to """..."""
    SnippetTemplate s2;
    s2.label = QStringLiteral("Triple Quote Edge");
    s2.prefix = QStringLiteral("tq_edge");
    s2.language = QStringLiteral("cpp");
    s2.enabled = false;
    s2.body = QStringLiteral("const char* s = \"'''\";\n$0");
    doc.snippets.append(s2);

    const QString serialized = SnippetRegistry::serializeTomlString(doc);
    QVERIFY(serialized.contains(QStringLiteral("'''\nMPI_Request reqs[4];")));

    QString err;
    const auto parsed = SnippetRegistry::parseTomlString(
        serialized, QStringLiteral("/tmp/snippets-mpi_collectives_cpp.toml"),
        SnippetOrigin::ImportedPack, &err);
    QVERIFY2(parsed.has_value(), qPrintable(err));
    QCOMPARE(parsed->pack.title, QStringLiteral("MPI Collectives & Halo Exchange"));
    QCOMPARE(parsed->pack.author, QStringLiteral("bnorthern42"));
    QCOMPARE(parsed->snippets.size(), 2);
    QCOMPARE(parsed->snippets[0].prefix, QStringLiteral("mpi_halo"));
    QCOMPARE(parsed->snippets[0].body, s1.body);
    QVERIFY(parsed->snippets[0].enabled);
    QCOMPARE(parsed->snippets[1].prefix, QStringLiteral("tq_edge"));
    QCOMPARE(parsed->snippets[1].body, s2.body);
    QVERIFY(!parsed->snippets[1].enabled);
  }

  void workspacePrecedenceDisabledFilteringDuplicatesAndTriggerRename() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. First-run global seeding creates snippets.toml
    QVERIFY(SnippetRegistry::ensureGlobalSnippetsSeeded());
    QVERIFY(QFileInfo::exists(SnippetRegistry::globalSnippetsTomlPath()));

    // 2. Install two packs sharing duplicate trigger 'mpi_dup'
    SnippetPackDocument packA;
    packA.hasPackHeader = true;
    packA.pack.slug = QStringLiteral("pack_alpha");
    SnippetTemplate dupA;
    dupA.prefix = QStringLiteral("mpi_dup");
    dupA.label = QStringLiteral("Alpha Dup");
    dupA.language = QStringLiteral("cpp");
    dupA.body = QStringLiteral("// alpha $0");
    packA.snippets.append(dupA);

    QString packAPath;
    QVERIFY(SnippetPackImporter::installPackAtomically(
        packA, /*workspaceScope=*/false, QStringLiteral("pack_alpha"), wsDir.path(), &packAPath));

    SnippetPackDocument packB;
    packB.hasPackHeader = true;
    packB.pack.slug = QStringLiteral("pack_beta");
    SnippetTemplate dupB = dupA;
    dupB.label = QStringLiteral("Beta Dup");
    dupB.body = QStringLiteral("// beta $0");
    packB.snippets.append(dupB);

    QString packBPath;
    QVERIFY(SnippetPackImporter::installPackAtomically(
        packB, /*workspaceScope=*/false, QStringLiteral("pack_beta"), wsDir.path(), &packBPath));

    // Duplicate detection flags both entries in allEditableSnippets
    const auto editable = SnippetRegistry::allEditableSnippets(wsDir.path());
    int flaggedDups = 0;
    int betaEntryIdx = -1;
    SnippetTemplate betaCopy;
    for (const auto& sn : editable) {
      if (sn.prefix == QStringLiteral("mpi_dup")) {
        QVERIFY(sn.hasDuplicateTrigger);
        ++flaggedDups;
        if (sn.packSlug == QStringLiteral("pack_beta")) {
          betaEntryIdx = sn.entryIndexInFile;
          betaCopy = sn;
        }
      }
    }
    QCOMPARE(flaggedDups, 2);
    QCOMPARE(SnippetRegistry::suggestUniqueTrigger(
                 QStringLiteral("mpi_dup"), QStringLiteral("cpp"), editable),
             QStringLiteral("mpi_dup_2"));

    // 3. Change trigger of pack_beta's snippet in-place ('mpi_dup' -> 'mpi_beta_custom')
    betaCopy.prefix = QStringLiteral("mpi_beta_custom");
    QVERIFY(SnippetRegistry::updateSnippetInTomlFile(packBPath, betaEntryIdx, betaCopy));

    const auto afterRename = SnippetRegistry::allEditableSnippets(wsDir.path());
    int remainingDups = 0;
    bool foundRenamed = false;
    for (const auto& sn : afterRename) {
      if (sn.prefix == QStringLiteral("mpi_dup") && sn.hasDuplicateTrigger) ++remainingDups;
      if (sn.prefix == QStringLiteral("mpi_beta_custom")) foundRenamed = true;
    }
    QCOMPARE(remainingDups, 0);
    QVERIFY(foundRenamed);

    // 4. Workspace snippets.toml overrides Global 'forr' and disables 'fori'
    SnippetPackDocument wsDoc;
    wsDoc.hasPackHeader = true;
    wsDoc.pack.slug = QStringLiteral("workspace");
    SnippetTemplate wsForr;
    wsForr.prefix = QStringLiteral("forr");
    wsForr.label = QStringLiteral("Workspace Custom Range For");
    wsForr.language = QStringLiteral("cpp");
    wsForr.body = QStringLiteral("for (auto&& ${1:x} : ${2:rng}) { $0 }");
    wsForr.enabled = true;
    wsDoc.snippets.append(wsForr);

    SnippetTemplate wsForiOff;
    wsForiOff.prefix = QStringLiteral("fori");
    wsForiOff.label = QStringLiteral("Disabled Indexed For");
    wsForiOff.language = QStringLiteral("cpp");
    wsForiOff.body = QStringLiteral("// disabled");
    wsForiOff.enabled = false;
    wsDoc.snippets.append(wsForiOff);

    QVERIFY(SnippetRegistry::saveTomlFileAtomically(
        SnippetRegistry::workspaceSnippetsTomlPath(wsDir.path()), wsDoc));

    const auto matchesForr = SnippetRegistry::matchingSnippetsForFile(
        QStringLiteral("/tmp/kernel.cpp"), QStringLiteral("forr"), QString(), wsDir.path());
    QCOMPARE(matchesForr.size(), 1);
    QCOMPARE(matchesForr[0].body, wsForr.body);

    const auto matchesFori = SnippetRegistry::matchingSnippetsForFile(
        QStringLiteral("/tmp/kernel.cpp"), QStringLiteral("fori"), QString(), wsDir.path());
    QCOMPARE(matchesFori.size(), 0);
  }

  void multiForgeUrlNormalizationParity() {
    // 1. GitHub repo, tree subdir, blob, and raw
    const auto ghRepo = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://github.com/bnorthern42/hpc-snippets/tree/main/packs"));
    QVERIFY(ghRepo.valid);
    QCOMPARE(ghRepo.forgeType, QStringLiteral("github"));
    QCOMPARE(ghRepo.strategy, SnippetFetchStrategy::GitShallowClone);
    QCOMPARE(ghRepo.fetchUrl, QStringLiteral("https://github.com/bnorthern42/hpc-snippets.git"));
    QCOMPARE(ghRepo.inferredBranch, QStringLiteral("main"));
    QCOMPARE(ghRepo.subDirectory, QStringLiteral("packs"));

    const auto ghBlob = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://github.com/bnorthern42/hpc-snippets/blob/main/snippets-mpi_rma.toml"));
    QVERIFY(ghBlob.valid);
    QCOMPARE(ghBlob.forgeType, QStringLiteral("github"));
    QCOMPARE(ghBlob.strategy, SnippetFetchStrategy::DirectRawHttp);
    QCOMPARE(ghBlob.fetchUrl,
             QStringLiteral("https://raw.githubusercontent.com/bnorthern42/hpc-snippets/main/snippets-mpi_rma.toml"));
    QCOMPARE(ghBlob.suggestedSlug, QStringLiteral("mpi_rma"));

    // 2. GitLab blob & repo
    const auto glBlob = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://gitlab.com/hpc-team/fortran-packs/-/blob/develop/snippets-omp_do.toml"));
    QVERIFY(glBlob.valid);
    QCOMPARE(glBlob.forgeType, QStringLiteral("gitlab"));
    QCOMPARE(glBlob.strategy, SnippetFetchStrategy::DirectRawHttp);
    QCOMPARE(glBlob.fetchUrl,
             QStringLiteral("https://gitlab.com/hpc-team/fortran-packs/-/raw/develop/snippets-omp_do.toml"));
    QCOMPARE(glBlob.suggestedSlug, QStringLiteral("omp_do"));

    // 3. Codeberg file & repo
    const auto cbFile = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://codeberg.org/sci/templates/src/branch/main/snippets-linalg.toml"));
    QVERIFY(cbFile.valid);
    QCOMPARE(cbFile.forgeType, QStringLiteral("codeberg"));
    QCOMPARE(cbFile.strategy, SnippetFetchStrategy::DirectRawHttp);
    QCOMPARE(cbFile.fetchUrl,
             QStringLiteral("https://codeberg.org/sci/templates/raw/branch/main/snippets-linalg.toml"));
    QCOMPARE(cbFile.suggestedSlug, QStringLiteral("linalg"));

    // 4. Self-hosted Gitea / Forgejo
    const auto giteaFile = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://git.lab.example.org/team/snips/src/branch/v1/snippets-cuda_kernels.toml"));
    QVERIFY(giteaFile.valid);
    QCOMPARE(giteaFile.forgeType, QStringLiteral("gitea"));
    QCOMPARE(giteaFile.strategy, SnippetFetchStrategy::DirectRawHttp);
    QCOMPARE(giteaFile.fetchUrl,
             QStringLiteral("https://git.lab.example.org/team/snips/raw/branch/v1/snippets-cuda_kernels.toml"));
    QCOMPARE(giteaFile.suggestedSlug, QStringLiteral("cuda_kernels"));

    // 5. Custom Git SSH & HTTPS .git
    const auto sshGit = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("git@git.internal.org:hpc/team-snippets.git"));
    QVERIFY(sshGit.valid);
    QCOMPARE(sshGit.forgeType, QStringLiteral("git"));
    QCOMPARE(sshGit.strategy, SnippetFetchStrategy::GitShallowClone);

    // 6. GitHub Gist
    const auto gist = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://gist.github.com/bnorthern42/0123456789abcdef0123"));
    QVERIFY(gist.valid);
    QCOMPARE(gist.forgeType, QStringLiteral("gist"));
    QCOMPARE(gist.strategy, SnippetFetchStrategy::GitHubGistApi);
    QCOMPARE(gist.fetchUrl, QStringLiteral("https://api.github.com/gists/0123456789abcdef0123"));

    // 7. Pastebin
    const auto paste = SnippetPackImporter::resolveSourceUrl(
        QStringLiteral("https://pastebin.com/AbCdEf12"));
    QVERIFY(paste.valid);
    QCOMPARE(paste.forgeType, QStringLiteral("pastebin"));
    QCOMPARE(paste.strategy, SnippetFetchStrategy::DirectRawHttp);
    QCOMPARE(paste.fetchUrl, QStringLiteral("https://pastebin.com/raw/AbCdEf12"));
    QVERIFY(paste.requiresSlugPrompt);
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

  void multiPackDiscoverySlugDisambiguationAndInvalidTomlIsolation() {
    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    const QDir root(repoDir.path());
    QVERIFY(root.mkpath(QStringLiteral("cpp")));
    QVERIFY(root.mkpath(QStringLiteral("fortran")));
    QVERIFY(root.mkpath(QStringLiteral("broken")));

    auto writeText = [](const QString& path, const QByteArray& data) {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(data), data.size());
      f.close();
    };

    writeText(root.filePath(QStringLiteral("cpp/snippets-mpi.toml")),
              "[pack]\ntitle = \"C++ MPI\"\nlanguage = \"cpp\"\nversion = \"1.1.0\"\n\n"
              "[[snippet]]\nname = \"Allreduce\"\nprefix = \"mpi_ar\"\nlanguage = \"cpp\"\n"
              "body = '''MPI_Allreduce($1);'''\n");

    writeText(root.filePath(QStringLiteral("fortran/snippets-mpi.toml")),
              "[pack]\ntitle = \"Fortran MPI\"\nlanguage = \"fortran\"\nversion = \"1.0.0\"\n\n"
              "[[snippet]]\nname = \"Fortran Barrier\"\nprefix = \"fmpi_bar\"\nlanguage = \"fortran\"\n"
              "body = '''call MPI_Barrier(MPI_COMM_WORLD, ierr)'''\n");

    writeText(root.filePath(QStringLiteral("broken/snippets-bad.toml")),
              "[pack\ntitle = \"Unterminated header\"\n");

    const auto src = SnippetPackImporter::resolveSourceUrl(repoDir.path());
    QVERIFY(src.valid);

    const auto discovered = SnippetPackImporter::scanDirectoryForDiscoveredPacks(
        repoDir.path(), QString(), src, QStringLiteral("main"));
    QCOMPARE(discovered.size(), 3);

    int validCount = 0;
    int invalidCount = 0;
    QSet<QString> validSlugs;
    for (const auto& d : discovered) {
      if (d.valid) {
        ++validCount;
        QVERIFY(d.selected);
        validSlugs.insert(d.slug);
      } else {
        ++invalidCount;
        QVERIFY(!d.selected);
        QVERIFY(!d.errorMessage.isEmpty());
        QCOMPARE(d.relativePath, QStringLiteral("broken/snippets-bad.toml"));
      }
    }
    QCOMPARE(validCount, 2);
    QCOMPARE(invalidCount, 1);
    // Duplicate filename `snippets-mpi.toml` in `cpp/` and `fortran/` must get distinct slugs.
    QCOMPARE(validSlugs.size(), 2);
    QVERIFY(validSlugs.contains(QStringLiteral("cpp_mpi")));
    QVERIFY(validSlugs.contains(QStringLiteral("fortran_mpi")));

    // Verify GitHub & GitLab recursive tree API JSON parsers discover all snippets-*.toml files.
    const QByteArray ghTreeJson =
        R"({"tree":[
            {"path":"README.md","type":"blob"},
            {"path":"snippets-cpp_mpi.toml","type":"blob"},
            {"path":"asm/snippets-arm_neon.toml","type":"blob"},
            {"path":".git/snippets-ignored.toml","type":"blob"}
        ]})";
    const QStringList ghPaths =
        SnippetPackImporter::parseForgeTreeApiJson(ghTreeJson, QStringLiteral("github"));
    QCOMPARE(ghPaths, (QStringList{QStringLiteral("asm/snippets-arm_neon.toml"),
                                   QStringLiteral("snippets-cpp_mpi.toml")}));

    const QByteArray glTreeJson =
        R"([
            {"path":"packs/snippets-fortran_omp.toml","type":"blob"},
            {"path":"packs/snippets-avx2.toml","type":"blob"},
            {"path":"packs","type":"tree"}
        ])";
    const QStringList glPaths = SnippetPackImporter::parseForgeTreeApiJson(
        glTreeJson, QStringLiteral("gitlab"), QStringLiteral("packs"));
    QCOMPARE(glPaths, (QStringList{QStringLiteral("packs/snippets-avx2.toml"),
                                   QStringLiteral("packs/snippets-fortran_omp.toml")}));
  }

  void batchInstallSelectedPacksPreservesEditsAndMetadata() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QTemporaryDir repoDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid() && repoDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QDir root(repoDir.path());
    auto writePack = [&](const QString& name, const QByteArray& data) {
      QFile f(root.filePath(name));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(data), data.size());
      f.close();
    };
    writePack(QStringLiteral("snippets-cpp_mpi.toml"),
              "[pack]\ntitle = \"MPI C++\"\nauthor = \"hpc\"\nversion = \"1.0.0\"\n\n"
              "[[snippet]]\nname = \"Halo\"\nprefix = \"mpi_halo\"\nlanguage = \"cpp\"\n"
              "body = '''MPI_Irecv($1);'''\n");
    writePack(QStringLiteral("snippets-fortran_omp.toml"),
              "[pack]\ntitle = \"Fortran OMP\"\nauthor = \"hpc\"\nversion = \"2.0.0\"\n\n"
              "[[snippet]]\nname = \"OMP Do\"\nprefix = \"fomp_do\"\nlanguage = \"fortran\"\n"
              "body = '''!$omp parallel do\n$0\n!$omp end parallel do'''\n");
    writePack(QStringLiteral("snippets-skip_me.toml"),
              "[pack]\ntitle = \"Skip Pack\"\nversion = \"1.0.0\"\n\n"
              "[[snippet]]\nname = \"Skip\"\nprefix = \"skip_trig\"\nlanguage = \"cpp\"\n"
              "body = '''// skip'''\n");

    ResolvedSnippetSource src =
        SnippetPackImporter::resolveSourceUrl(QStringLiteral("https://github.com/org/hpc-packs"));
    auto discovered = SnippetPackImporter::scanDirectoryForDiscoveredPacks(
        repoDir.path(), QString(), src, QStringLiteral("main"), wsDir.path());
    QCOMPARE(discovered.size(), 3);

    // Edit metadata & trigger on cpp_mpi, uncheck skip_me, keep fortran_omp selected.
    for (auto& d : discovered) {
      if (d.slug == QStringLiteral("cpp_mpi")) {
        d.document.pack.title = QStringLiteral("Custom MPI C++");
        d.document.pack.version = QStringLiteral("1.2.0");
        d.document.snippets[0].prefix = QStringLiteral("mpi_halo_custom");
      } else if (d.slug == QStringLiteral("skip_me")) {
        d.selected = false;
      }
    }

    const auto batchRes =
        SnippetPackImporter::installSelectedPacksAtomically(discovered, true, wsDir.path());
    QCOMPARE(batchRes.installedCount, 2);
    QCOMPARE(batchRes.failedCount, 0);
    QCOMPARE(batchRes.installedPaths.size(), 2);

    const auto installed = SnippetRegistry::discoverInstalledPacks(wsDir.path());
    QCOMPARE(installed.size(), 2);

    bool foundEditedCpp = false;
    bool foundFortran = false;
    for (const auto& inst : installed) {
      if (inst.pack.slug == QStringLiteral("cpp_mpi")) {
        foundEditedCpp = true;
        QCOMPARE(inst.pack.title, QStringLiteral("Custom MPI C++"));
        QCOMPARE(inst.pack.version, QStringLiteral("1.2.0"));
        QCOMPARE(inst.pack.sourceUrl, QStringLiteral("https://github.com/org/hpc-packs"));
        QCOMPARE(inst.pack.relativePath, QStringLiteral("snippets-cpp_mpi.toml"));
        QCOMPARE(inst.pack.gitRef, QStringLiteral("main"));
        QCOMPARE(inst.pack.forgeType, QStringLiteral("github"));
        QVERIFY(!inst.pack.installedAt.isEmpty());
        QCOMPARE(inst.snippets.size(), 1);
        QCOMPARE(inst.snippets[0].prefix, QStringLiteral("mpi_halo_custom"));
      } else if (inst.pack.slug == QStringLiteral("fortran_omp")) {
        foundFortran = true;
        QCOMPARE(inst.pack.relativePath, QStringLiteral("snippets-fortran_omp.toml"));
      }
    }
    QVERIFY(foundEditedCpp);
    QVERIFY(foundFortran);

    // Re-annotating discovered packs detects already-installed status & versions.
    SnippetPackImporter::annotateInstalledStatus(discovered, wsDir.path());
    for (const auto& d : discovered) {
      if (d.slug == QStringLiteral("cpp_mpi")) {
        QVERIFY(d.alreadyInstalled);
        QCOMPARE(d.installedVersion, QStringLiteral("1.2.0"));
      } else if (d.slug == QStringLiteral("skip_me")) {
        QVERIFY(!d.alreadyInstalled);
      }
    }
  }

  void snippetSettingsPagePopulatesImmediatelyOnConstruction() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::SnippetSettingsPage page;
    auto* table = page.findChild<QTableWidget*>(QStringLiteral("installedSnippetsTable"));
    QVERIFY(table != nullptr);
    const auto expected = SnippetRegistry::allEditableSnippets();
    QVERIFY(expected.size() >= 14);
    QCOMPARE(table->rowCount(), expected.size());
  }

  void whatKeySnippetsHaveCleanLabelsAndUpdateDynamically() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::core::input::KeyChordTrie trie;
    trie.populateDefaults(QStringLiteral("Space"), wsDir.path());

    const auto leaderS = gridlock::core::input::KeyStroke::parseSequence(
        QStringLiteral("<leader> s"), trie.leaderStrokes());
    const auto eval1 = trie.evaluate(leaderS, true);
    QCOMPARE(eval1.disposition, gridlock::core::input::KeyChordDisposition::PendingPrefix);
    QVERIFY(eval1.children.size() >= 14);

    bool foundPicker = false;
    for (const auto& child : eval1.children) {
      QVERIFY2(!child.label.startsWith(QStringLiteral("Expand "), Qt::CaseInsensitive),
               qPrintable(child.label));
      if (child.keycap == QStringLiteral("i") &&
          child.label == QStringLiteral("Insert Snippet Picker")) {
        foundPicker = true;
      }
    }
    QVERIFY(foundPicker);

    // Add a new workspace snippet and verify <leader> s picks it up dynamically without "Expand ".
    SnippetPackDocument wsDoc;
    wsDoc.hasPackHeader = true;
    wsDoc.pack.slug = QStringLiteral("workspace");
    SnippetTemplate customSn;
    customSn.prefix = QStringLiteral("zvec");
    customSn.label = QStringLiteral("Zeroed Vector");
    customSn.language = QStringLiteral("cpp");
    customSn.body = QStringLiteral("std::vector<double> ${1:v}(${2:n}, 0.0);");
    customSn.enabled = true;
    wsDoc.snippets.append(customSn);
    QVERIFY(SnippetRegistry::saveTomlFileAtomically(
        SnippetRegistry::workspaceSnippetsTomlPath(wsDir.path()), wsDoc));

    trie.populateDefaults(QStringLiteral("Space"), wsDir.path());
    const auto eval2 = trie.evaluate(leaderS, true);
    bool foundCustom = false;
    for (const auto& child : eval2.children) {
      QVERIFY(!child.label.startsWith(QStringLiteral("Expand "), Qt::CaseInsensitive));
      if (child.isSnippet && child.snippetPrefix == QStringLiteral("zvec")) {
        foundCustom = true;
        QCOMPARE(child.label, QStringLiteral("Zeroed Vector (zvec)"));
      }
    }
    QVERIFY(foundCustom);
  }

  void snippetPreviewSyntaxHighlighterFormatsFunctionsMacrosTypesAndKeywords() {
    QTextDocument doc;
    doc.setPlainText(QStringLiteral(
        "#include <mpi.h>\n"
        "const int rank = 0;\n"
        "MPI_Init(&argc, &argv);\n"
        "MPI_Comm_rank(MPI_COMM_WORLD, &rank);\n"));

    gridlock::ui::SnippetSyntaxHighlighter hl(&doc, QStringLiteral("cpp"));
    hl.rehighlight();

    auto colorAtToken = [&](int blockIdx, const QString& token) -> QColor {
      const QTextBlock blk = doc.findBlockByNumber(blockIdx);
      const int pos = blk.text().indexOf(token);
      if (pos < 0) return {};
      const auto ranges = blk.layout()->formats();
      for (const auto& r : ranges) {
        if (pos >= r.start && pos < r.start + r.length) {
          return r.format.foreground().color();
        }
      }
      return {};
    };

    const QColor preprocCol = colorAtToken(0, QStringLiteral("#include"));
    const QColor kwCol = colorAtToken(1, QStringLiteral("const"));
    const QColor typeCol = colorAtToken(1, QStringLiteral("int"));
    const QColor funcCol = colorAtToken(2, QStringLiteral("MPI_Init"));
    const QColor macroCol = colorAtToken(3, QStringLiteral("MPI_COMM_WORLD"));

    QVERIFY(preprocCol.isValid());
    QVERIFY(kwCol.isValid());
    QVERIFY(typeCol.isValid());
    QVERIFY(funcCol.isValid());
    QVERIFY(macroCol.isValid());
    QVERIFY(kwCol != typeCol);
    QVERIFY(funcCol != kwCol);
    QVERIFY(funcCol != macroCol);
    QVERIFY(macroCol != typeCol);
  }

  void offlineNetworkFailureMalformedJsonTomlAndImportTabConflicts() {
    QTemporaryDir cfgDir;
    QTemporaryDir repoDir;
    QVERIFY(cfgDir.isValid() && repoDir.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    const auto restoreCfg = qScopeGuard([&]() {
      if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      gridlock::core::ConfigManager::s_configDirOverride().clear();
    });
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
    gridlock::core::ConfigManager::s_configDirOverride().clear();

    // 1. Malformed forge tree API JSON inputs return empty cleanly without crashing.
    QVERIFY(SnippetPackImporter::parseForgeTreeApiJson("{not valid json", QStringLiteral("github")).isEmpty());
    QVERIFY(SnippetPackImporter::parseForgeTreeApiJson("[1,2,3]", QStringLiteral("github")).isEmpty());
    QVERIFY(SnippetPackImporter::parseForgeTreeApiJson("{\"tree\":\"not-array\"}", QStringLiteral("github")).isEmpty());
    QVERIFY(SnippetPackImporter::parseForgeTreeApiJson("{\"not\":\"array\"}", QStringLiteral("gitlab")).isEmpty());
    QVERIFY(SnippetPackImporter::parseForgeTreeApiJson(
                R"({"tree":[{"type":"tree","path":"snippets-dir.toml"},{"type":"blob"}]})",
                QStringLiteral("github"))
                .isEmpty());

    // 2. Malformed, empty, and incomplete TOML snippet packs are rejected with diagnostics.
    const ResolvedSnippetSource dummySrc = SnippetPackImporter::resolveSourceUrl(repoDir.path());
    SnippetPackDocument doc;
    QString err;
    QVERIFY(!SnippetPackImporter::validatePackToml(QStringLiteral("[pack\nunterminated"), dummySrc,
                                                   QStringLiteral("main"), &doc, &err));
    QVERIFY(!err.isEmpty());
    err.clear();
    QVERIFY(!SnippetPackImporter::validatePackToml(QStringLiteral("[pack]\ntitle = \"Empty\"\n"), dummySrc,
                                                   QStringLiteral("main"), &doc, &err));
    QVERIFY(!err.isEmpty());
    err.clear();
    QVERIFY(!SnippetPackImporter::validatePackToml(
        QStringLiteral("[[snippet]]\nname = \"NoBody\"\nprefix = \"nb\"\n"), dummySrc,
        QStringLiteral("main"), &doc, &err));
    QVERIFY(!err.isEmpty());

    // 3. Offline HTTP network failure & immediate cancellation via ephemeral closed localhost port.
    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const quint16 closedPort = portProbe.serverPort();
    portProbe.close();
    const QString offlineUrl =
        QStringLiteral("http://127.0.0.1:%1/snippets-offline.toml").arg(closedPort);

    {
      SnippetPackImporter importer;
      QList<SnippetImportPreviewResult> received;
      QObject::connect(&importer, &SnippetPackImporter::previewReady, &importer,
                       [&](const SnippetImportPreviewResult& r) { received.append(r); });
      QVERIFY(importer.startFetchPreview(offlineUrl));
      QTRY_VERIFY_WITH_TIMEOUT(received.size() == 1, 5000);
      const auto res = received.takeFirst();
      QVERIFY(!res.success);
      QVERIFY2(res.error.contains(QStringLiteral("HTTP fetch failed"), Qt::CaseInsensitive),
               qPrintable(res.error));
      QVERIFY(!importer.isRunning());

      // Immediate cancellation resets running state and suppresses stale previewReady delivery.
      QVERIFY(importer.startFetchPreview(offlineUrl));
      importer.cancel();
      QVERIFY(!importer.isRunning());
      QTest::qWait(80);
      QCOMPARE(received.size(), 0);

      // Invalid/empty source URL fails synchronously with clean error emission.
      QVERIFY(!importer.startFetchPreview(QStringLiteral("   ")));
      QCOMPARE(received.size(), 1);
      const auto badRes = received.takeFirst();
      QVERIFY(!badRes.success);
      QVERIFY(!badRes.error.isEmpty());
    }

    // 4. SnippetSettingsImportTab: malformed pack rejection, duplicate-prefix conflict detection & rename resolution.
    auto writeFile = [&](const QString& name, const QByteArray& content) {
      QFile f(repoDir.filePath(name));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(content), content.size());
      f.close();
    };
    writeFile(QStringLiteral("snippets-conflict.toml"),
              "[pack]\ntitle = \"Conflict Pack\"\nlanguage = \"cpp\"\nversion = \"1.0.0\"\n\n"
              "[[snippet]]\nname = \"Colliding Loop\"\nprefix = \"fori\"\nlanguage = \"cpp\"\n"
              "body = '''for (int i = 0; i < ${1:N}; ++i) { $0 }'''\n");
    writeFile(QStringLiteral("snippets-corrupt.toml"), "[pack\ntitle = \"Broken\"\n");

    gridlock::ui::SnippetSettingsPage page;
    auto* urlEdit = page.findChild<QLineEdit*>(QStringLiteral("snippetImportUrlEdit"));
    auto* fetchBtn = page.findChild<QPushButton*>(QStringLiteral("snippetFetchPreviewBtn"));
    auto* discTable = page.findChild<QTableWidget*>(QStringLiteral("discoveredSnippetPacksTable"));
    auto* previewTable = page.findChild<QTableWidget*>(QStringLiteral("snippetImportPreviewTable"));
    auto* installBtn = page.findChild<QPushButton*>(QStringLiteral("snippetInstallSelectedBtn"));
    auto* installedTable = page.findChild<QTableWidget*>(QStringLiteral("installedSnippetPacksTable"));
    QVERIFY(urlEdit && fetchBtn && discTable && previewTable && installBtn && installedTable);

    urlEdit->setText(repoDir.path());
    fetchBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(discTable->rowCount() == 2, 3000);

    int validRow = -1;
    bool sawInvalidRow = false;
    for (int r = 0; r < discTable->rowCount(); ++r) {
      const QString statusTxt = discTable->item(r, 5) ? discTable->item(r, 5)->text() : QString();
      if (statusTxt.contains(QStringLiteral("Invalid"), Qt::CaseInsensitive)) {
        sawInvalidRow = true;
      } else {
        validRow = r;
      }
    }
    QVERIFY(sawInvalidRow);
    QVERIFY(validRow >= 0);

    discTable->setCurrentCell(validRow, 1);
    QTRY_VERIFY_WITH_TIMEOUT(previewTable->rowCount() == 1, 2000);
    QTableWidgetItem* trigItem = previewTable->item(0, 0);
    QVERIFY(trigItem != nullptr);
    QCOMPARE(trigItem->text(), QStringLiteral("fori"));
    QVERIFY2(trigItem->toolTip().contains(QStringLiteral("already exists"), Qt::CaseInsensitive),
             qPrintable(trigItem->toolTip()));

    // Resolve duplicate-prefix conflict by renaming in-place, verify re-selection clears warning, then install.
    trigItem->setText(QStringLiteral("fori_resolved"));
    QApplication::processEvents();
    discTable->setCurrentCell(validRow == 0 ? 1 : 0, 1);
    discTable->setCurrentCell(validRow, 1);
    QApplication::processEvents();
    QVERIFY(previewTable->item(0, 0) != nullptr);
    QCOMPARE(previewTable->item(0, 0)->text(), QStringLiteral("fori_resolved"));
    QVERIFY(!previewTable->item(0, 0)->toolTip().contains(QStringLiteral("already exists"), Qt::CaseInsensitive));
    QVERIFY(installBtn->isEnabled());
    installBtn->click();
    QApplication::processEvents();

    const auto packs = SnippetRegistry::discoverInstalledPacks();
    QCOMPARE(packs.size(), 1);
    QCOMPARE(packs[0].snippets.size(), 1);
    QCOMPARE(packs[0].snippets[0].prefix, QStringLiteral("fori_resolved"));
    QCOMPARE(installedTable->rowCount(), 1);

    // Offline HTTP fetch via UI disables install button and reports failure cleanly.
    urlEdit->setText(offlineUrl);
    fetchBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(!installBtn->isEnabled() && discTable->rowCount() == 0, 5000);
  }
};

QTEST_MAIN(TestSnippets)
#include "test_snippets.moc"
