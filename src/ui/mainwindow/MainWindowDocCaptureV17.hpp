/**
 * @file MainWindowDocCaptureV17.hpp
 * @brief 2x HiDPI offscreen screenshot captures for GridLock v0.17 UI features:
 *        Snippets Manager & Multi-Pack Importer, LSP Completion Preview Drawer + SnippetHoverCard,
 *        What-Key Multi-Stroke Chord Overlay, Multi-Pane Git Blame Gutter & Popovers,
 *        Theme Customizer + Interactive Color Picker, and Bottom Code Diagnostics Dock.
 */

#pragma once

#include "MainWindow.hpp"
#include "MainWindowDocCaptureHelpers.hpp"

#include <QApplication>
#include <QColorDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>

#include "../../core/editor/SnippetRegistry.hpp"
#include "../../core/git/GitGutterWorker.hpp"
#include "../../core/input/KeyChordTrie.hpp"
#include "../../core/lsp/ClangdLspClient.hpp"
#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../EditorTabManager.hpp"
#include "../dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../dialogs/preferences/AppearanceSettingsPage.hpp"
#include "../dialogs/preferences/PreferencesDialog.hpp"
#include "../dialogs/preferences/SnippetSettingsPage.hpp"
#include "../views/CodeDiagnosticsPanel.hpp"
#include "../views/editor/GitGutterPopovers.hpp"
#include "../views/editor/SnippetHoverCard.hpp"
#include "../views/editor/SourceCodeView.hpp"
#include "../widgets/WhatKeyPopup.hpp"

namespace gridlock::ui::doc_capture {

inline void drawSubPixmapAt(QPixmap& canvas, const QPixmap& sub, const QPoint& logicalPos) {
  if (canvas.isNull() || sub.isNull()) return;
  QPainter p(&canvas);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  p.drawPixmap(logicalPos, sub);
  p.end();
}

inline void seedAsmAndHpcSnippetsForCapture() {
  const QString globalPath = core::editor::SnippetRegistry::globalSnippetsTomlPath();
  QString err;
  auto loaded = core::editor::SnippetRegistry::loadTomlFile(
      globalPath, core::editor::SnippetOrigin::Global, &err);
  core::editor::SnippetPackDocument doc =
      loaded.value_or(core::editor::SnippetPackDocument{});
  if (doc.snippets.isEmpty()) {
    doc.snippets = core::editor::SnippetRegistry::builtInSnippets();
  }
  auto hasPrefix = [&](const QString& pfx) {
    for (const auto& s : doc.snippets) {
      if (s.prefix == pfx) return true;
    }
    return false;
  };
  if (!hasPrefix(QStringLiteral("avx2_fma"))) {
    core::editor::SnippetTemplate x86;
    x86.label = QStringLiteral("AVX2 FMA Vector Loop");
    x86.prefix = QStringLiteral("avx2_fma");
    x86.language = QStringLiteral("x86_asm");
    x86.version = QStringLiteral("1.0.0");
    x86.description = QStringLiteral("4-wide double-precision AVX2 vfmadd231pd inner kernel");
    x86.enabled = true;
    x86.body = QStringLiteral(
        ".L${1:vec_loop}:\n"
        "    vmovupd   ymm0, [${2:rdi} + ${3:rcx}*8]\n"
        "    vfmadd231pd ymm2, ymm0, [${4:rsi} + ${3:rcx}*8]\n"
        "    add       ${3:rcx}, 4\n"
        "    cmp       ${3:rcx}, ${5:rdx}\n"
        "    jl        .L${1:vec_loop}\n$0");
    doc.snippets.prepend(x86);
  }
  if (!hasPrefix(QStringLiteral("neon_fmla"))) {
    core::editor::SnippetTemplate arm;
    arm.label = QStringLiteral("ARMv8 NEON FMLA Stencil");
    arm.prefix = QStringLiteral("neon_fmla");
    arm.language = QStringLiteral("arm_asm");
    arm.version = QStringLiteral("1.0.0");
    arm.description = QStringLiteral("AArch64 ASIMD 2x float64 fmla vector accumulate");
    arm.enabled = true;
    arm.body = QStringLiteral(
        "1:\n"
        "    ld1   {v0.2d}, [${1:x0}], #16\n"
        "    ld1   {v1.2d}, [${2:x1}], #16\n"
        "    fmla  v2.2d, v0.2d, v1.2d\n"
        "    subs  ${3:x2}, ${3:x2}, #2\n"
        "    b.gt  1b\n$0");
    doc.snippets.prepend(arm);
  }
  if (!hasPrefix(QStringLiteral("mpi_halo"))) {
    core::editor::SnippetTemplate halo;
    halo.label = QStringLiteral("MPI Non-Blocking Halo Exchange");
    halo.prefix = QStringLiteral("mpi_halo");
    halo.language = QStringLiteral("cpp");
    halo.version = QStringLiteral("1.2.0");
    halo.description = QStringLiteral("Non-blocking MPI_Irecv / MPI_Isend halo exchange with MPI_Waitall");
    halo.enabled = true;
    halo.body = QStringLiteral(
        "MPI_Request reqs[4];\n"
        "MPI_Irecv(${1:recv_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[0]);\n"
        "MPI_Irecv(${6:recv_right}, ${2:count}, ${3:MPI_DOUBLE}, ${7:right_rank}, 1, ${5:MPI_COMM_WORLD}, &reqs[1]);\n"
        "MPI_Isend(${8:send_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 1, ${5:MPI_COMM_WORLD}, &reqs[2]);\n"
        "MPI_Isend(${9:send_right}, ${2:count}, ${3:MPI_DOUBLE}, ${7:right_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[3]);\n"
        "MPI_Waitall(4, reqs, MPI_STATUSES_IGNORE);\n$0");
    doc.snippets.prepend(halo);
  }
  (void)core::editor::SnippetRegistry::saveTomlFileAtomically(globalPath, doc, &err);
  core::editor::SnippetRegistry::instance().reloadAndWatch();
}

inline bool seedTempMultiPackSnippetGitRepo(const QString& dirPath) {
  auto writePack = [&](const QString& rel, const QByteArray& content) {
    const QString abs = QDir(dirPath).filePath(rel);
    QDir().mkpath(QFileInfo(abs).absolutePath());
    QFile f(abs);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(content);
    return true;
  };
  if (!writePack(QStringLiteral("snippets-mpi_collectives_cpp.toml"),
                 "[pack]\n"
                 "slug = \"mpi_collectives_cpp\"\n"
                 "title = \"MPI-4 Collectives & Non-Blocking Halo Kernels\"\n"
                 "description = \"Production MPI_Iallreduce, halo exchange, and RMA fence templates\"\n"
                 "language = \"cpp\"\n"
                 "author = \"bnorthern42\"\n"
                 "version = \"1.4.0\"\n\n"
                 "[[snippet]]\n"
                 "name = \"Non-Blocking Allreduce Residual\"\n"
                 "prefix = \"mpi_iallred\"\n"
                 "language = \"cpp\"\n"
                 "version = \"1.4.0\"\n"
                 "description = \"Overlap global L2 residual reduction with interior stencil work\"\n"
                 "body = '''\n"
                 "MPI_Request red_req;\n"
                 "MPI_Iallreduce(&${1:local_norm}, &${2:global_norm}, 1, MPI_DOUBLE, MPI_SUM, ${3:MPI_COMM_WORLD}, &red_req);\n"
                 "compute_interior(${4:grid});\n"
                 "MPI_Wait(&red_req, MPI_STATUS_IGNORE);\n"
                 "$0\n'''\n\n"
                 "[[snippet]]\n"
                 "name = \"Cartesian 2D Ghost Exchange\"\n"
                 "prefix = \"mpi_cart2d\"\n"
                 "language = \"cpp\"\n"
                 "version = \"1.4.0\"\n"
                 "description = \"MPI_Cart_shift 4-neighbor non-blocking exchange\"\n"
                 "body = '''\n"
                 "int north, south, west, east;\n"
                 "MPI_Cart_shift(${1:cart_comm}, 0, 1, &north, &south);\n"
                 "MPI_Cart_shift(${1:cart_comm}, 1, 1, &west, &east);\n"
                 "$0\n'''\n")) {
    return false;
  }
  if (!writePack(QStringLiteral("snippets-fortran_openmp.toml"),
                 "[pack]\n"
                 "slug = \"fortran_openmp\"\n"
                 "title = \"Fortran 2018 OpenMP & Do-Concurrent Stencils\"\n"
                 "description = \"SIMD-aligned !$omp parallel do collapse and team offload loops\"\n"
                 "language = \"fortran\"\n"
                 "author = \"bnorthern42\"\n"
                 "version = \"1.2.0\"\n\n"
                 "[[snippet]]\n"
                 "name = \"OpenMP Collapse(2) Stencil\"\n"
                 "prefix = \"omp_stencil2d\"\n"
                 "language = \"fortran\"\n"
                 "version = \"1.2.0\"\n"
                 "description = \"2D Jacobi update with SIMD reduction\"\n"
                 "body = '''\n"
                 "!$omp parallel do collapse(2) reduction(max:${1:err}) schedule(static)\n"
                 "do j = 2, ${2:ny} - 1\n"
                 "  do i = 2, ${3:nx} - 1\n"
                 "    ${4:u_new}(i,j) = 0.25d0 * (${5:u}(i-1,j) + ${5:u}(i+1,j) + ${5:u}(i,j-1) + ${5:u}(i,j+1))\n"
                 "  end do\n"
                 "end do\n"
                 "!$omp end parallel do\n'''\n")) {
    return false;
  }
  if (!writePack(QStringLiteral("asm/snippets-arm64_neon_asm.toml"),
                 "[pack]\n"
                 "slug = \"arm64_neon_asm\"\n"
                 "title = \"ARMv8-A NEON & SVE Vector Microkernels\"\n"
                 "description = \"AArch64 ld1/fmla/st1 and prologue/epilogue templates\"\n"
                 "language = \"arm_asm\"\n"
                 "author = \"bnorthern42\"\n"
                 "version = \"1.1.0\"\n\n"
                 "[[snippet]]\n"
                 "name = \"AArch64 AAPCS64 Frame Prologue\"\n"
                 "prefix = \"arm_prologue\"\n"
                 "language = \"arm_asm\"\n"
                 "version = \"1.1.0\"\n"
                 "description = \"Save x29/x30 frame record and callee-saved x19-x20\"\n"
                 "body = '''\n"
                 "stp x29, x30, [sp, #-32]!\n"
                 "mov x29, sp\n"
                 "stp x19, x20, [sp, #16]\n"
                 "$0\n"
                 "ldp x19, x20, [sp, #16]\n"
                 "ldp x29, x30, [sp], #32\n"
                 "ret\n'''\n")) {
    return false;
  }

  auto runGit = [&](const QStringList& args) {
    QProcess p;
    p.setWorkingDirectory(dirPath);
    p.start(QStringLiteral("git"), args);
    return p.waitForStarted(3000) && p.waitForFinished(5000) && p.exitCode() == 0;
  };
  return runGit({QStringLiteral("init")}) &&
         runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("bnorthern42")}) &&
         runGit({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("hpc@gridlock.dev")}) &&
         runGit({QStringLiteral("add"), QStringLiteral(".")}) &&
         runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Seed multi-pack snippets")});
}

inline bool captureV17FeatureScreenshots(MainWindow* mw, const QDir& dir,
                                         const QString& suffix, const QString& /*deadlockSrc*/) {
  if (!mw) return false;
  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor accent(pal.accentHex);
  const QColor canvasBg(pal.canvasHex);
  const bool isDark = pal.isDark;
  auto outPath = [&](const QString& base) {
    return dir.filePath(base + suffix + QStringLiteral(".png"));
  };

  seedAsmAndHpcSnippetsForCapture();

  // 1 & 2. Preferences -> Snippets (Installed Snippets + Multi-Pack Import) & Theme Customizer + Color Picker
  {
    PreferencesDialog prefsDlg(mw);
    prefsDlg.resize(1160, 740);
    prefsDlg.show();
    QApplication::processEvents();

    // 1a. Installed Snippets tab
    prefsDlg.selectCategoryPage(12);
    QApplication::processEvents();
    if (SnippetSettingsPage* sp = prefsDlg.snippetPage()) {
      if (sp->tabWidget()) sp->tabWidget()->setCurrentIndex(0);
      sp->refreshAll();
      QApplication::processEvents();
      if (auto* tbl = sp->findChild<QTableWidget*>(QStringLiteral("snippetInstalledTable"))) {
        if (tbl->rowCount() > 0) tbl->selectRow(0);
      }
      QApplication::processEvents();
      if (!frameStandaloneDialogHiDpi(prefsDlg.grab(), canvasBg, accent, isDark, 2200)
               .save(outPath(QStringLiteral("prefs_snippets_installed")), "PNG", 88)) {
        return false;
      }

      // 1b. Import Snippet Packs tab (multi-pack repository discovery)
      QTemporaryDir tmpRepo;
      if (tmpRepo.isValid() && seedTempMultiPackSnippetGitRepo(tmpRepo.path())) {
        if (sp->tabWidget()) sp->tabWidget()->setCurrentIndex(1);
        QApplication::processEvents();
        auto* urlEdit = sp->findChild<QLineEdit*>(QStringLiteral("snippetImportUrlEdit"));
        auto* refEdit = sp->findChild<QLineEdit*>(QStringLiteral("snippetImportRefEdit"));
        auto* fetchBtn = sp->findChild<QPushButton*>(QStringLiteral("snippetFetchPreviewBtn"));
        auto* discTbl = sp->findChild<QTableWidget*>(QStringLiteral("snippetDiscoveredPacksTable"));
        if (urlEdit && fetchBtn) {
          urlEdit->setText(QStringLiteral("file://") + tmpRepo.path());
          if (refEdit) refEdit->setText(QStringLiteral("main"));
          fetchBtn->click();
          QElapsedTimer waitTimer;
          waitTimer.start();
          while (waitTimer.elapsed() < 4000) {
            QApplication::processEvents(QEventLoop::AllEvents, 40);
            if (discTbl && discTbl->rowCount() >= 3) break;
          }
          urlEdit->setText(QStringLiteral("https://github.com/bnorthern42/gridlock-hpc-snippets"));
          if (discTbl && discTbl->rowCount() > 0) discTbl->selectRow(0);
          QApplication::processEvents();
        }
        if (!frameStandaloneDialogHiDpi(prefsDlg.grab(), canvasBg, accent, isDark, 2200)
                 .save(outPath(QStringLiteral("prefs_snippets_import")), "PNG", 88)) {
          return false;
        }
      }
    }

    // 1c. Theme Customizer & Interactive Color Picker (Preferences -> Appearance + QColorDialog)
    prefsDlg.selectCategoryPage(0);
    QApplication::processEvents();
    QColorDialog colorDlg(QColor(pal.accentHex), &prefsDlg);
    colorDlg.setOption(QColorDialog::DontUseNativeDialog, true);
    colorDlg.setWindowTitle(QStringLiteral("Customize Accent Swatch - GridLock"));
    colorDlg.setCurrentColor(QColor(pal.accentHex));
    colorDlg.resize(520, 420);
    colorDlg.show();
    QApplication::processEvents();
    QPixmap prefsPix = compositeCenteredDialogSpotlight(mw->grab(), prefsDlg.grab(), accent, isDark, 48);
    const QPixmap pickerPix = colorDlg.grab();
    const QSizeF winLog = prefsPix.deviceIndependentSize();
    const QSizeF pickLog = pickerPix.deviceIndependentSize();
    const QPoint pickerPos(
        std::max(24, static_cast<int>(winLog.width() - pickLog.width() - 72)),
        std::max(24, static_cast<int>((winLog.height() - pickLog.height()) / 2 + 36)));
    drawSubPixmapAt(prefsPix, pickerPix, pickerPos);
    if (!prefsPix.save(outPath(QStringLiteral("theme_customizer_color_picker")), "PNG", 88)) {
      return false;
    }
    colorDlg.hide();
    prefsDlg.close();
  }

  // 3. Bottom Code Diagnostics Dock (`Build` vertical rail category + Quick Fix + Fix All + status pill)
  if (CodeDiagnosticsPanel* diagPanel = mw->codeDiagnosticsPanel()) {
    const QString diagFile = QDir::current().absoluteFilePath(QStringLiteral("tutorial/deadlock_ring.cpp"));
    QVector<core::LspDiagnostic> sampleDiags = {
        {24, 18, 32, 1, QStringLiteral("expected ';' after MPI_Send expression [clangd:expected_semi]")},
        {31, 8, 22, 2, QStringLiteral("unused variable 'staging_tag' in ring exchange [clangd:-Wunused-variable]")},
        {38, 12, 29, 2, QStringLiteral("implicit conversion changes signedness: 'int' to 'size_t' [clangd:-Wsign-conversion]")},
    };
    diagPanel->setDiagnosticsForFile(QStringLiteral("clangd"), diagFile, sampleDiags);
    if (auto* sv = mw->editorTabManager() ? mw->editorTabManager()->currentSourceCodeView() : nullptr) {
      sv->setDiagnostics(sampleDiags);
    }
    mw->activateBottomTab(diagPanel);
    mw->updateCodeDiagnosticsUi();
    diagPanel->show();
    QApplication::processEvents();
    if (!mw->grab().save(outPath(QStringLiteral("code_diagnostics_bottom_dock")), "PNG", 88)) {
      return false;
    }
    diagPanel->clearAll();
    mw->updateCodeDiagnosticsUi();
    clearAllEditorDiagnostics(mw);
  }

  // 4. In-Editor LSP Completion Preview Drawer + Floating SnippetHoverCard
  if (auto* sv = mw->editorTabManager() ? mw->editorTabManager()->currentSourceCodeView() : nullptr) {
    mw->setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    QApplication::processEvents();

    LspCompletionPopup compPopup(mw);
    compPopup.setPreviewDrawerEnabled(true, false);
    core::ClangdLspClient::LspCompletionItem haloItem;
    haloItem.label = QStringLiteral("mpi_halo");
    haloItem.insertText = QStringLiteral(
        "MPI_Request reqs[4];\n"
        "MPI_Irecv(${1:recv_left}, ${2:count}, ${3:MPI_DOUBLE}, ${4:left_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[0]);\n"
        "MPI_Isend(${6:send_right}, ${2:count}, ${3:MPI_DOUBLE}, ${7:right_rank}, 0, ${5:MPI_COMM_WORLD}, &reqs[1]);\n"
        "MPI_Waitall(2, reqs, MPI_STATUSES_IGNORE);");
    haloItem.kindLabel = QStringLiteral("Snippet");
    haloItem.detailType = QStringLiteral("MPI Halo Template");
    haloItem.isSnippet = true;
    haloItem.documentation = QStringLiteral("Non-blocking 1D/2D ghost-zone exchange using posted Irecv/Isend + Waitall.");
    haloItem.snippetName = QStringLiteral("MPI Non-Blocking Halo Exchange");
    haloItem.snippetVersion = QStringLiteral("1.2.0");
    haloItem.snippetLanguage = QStringLiteral("cpp");
    haloItem.snippetPackOrigin = QStringLiteral("snippets-mpi_collectives_cpp.toml");

    core::ClangdLspClient::LspCompletionItem allredItem;
    allredItem.label = QStringLiteral("MPI_Allreduce");
    allredItem.insertText = QStringLiteral("MPI_Allreduce");
    allredItem.kindLabel = QStringLiteral("Function");
    allredItem.detailType = QStringLiteral("int (const void*, void*, int, MPI_Datatype, MPI_Op, MPI_Comm)");

    core::ClangdLspClient::LspCompletionItem armItem;
    armItem.label = QStringLiteral("neon_fmla");
    armItem.insertText = QStringLiteral("ld1 {v0.2d}, [x0], #16\nfmla v2.2d, v0.2d, v1.2d");
    armItem.kindLabel = QStringLiteral("Snippet");
    armItem.detailType = QStringLiteral("ARMv8 NEON");
    armItem.isSnippet = true;

    compPopup.setItems({haloItem, allredItem, armItem});
    const QPoint svTopLeft = sv->mapTo(mw, QPoint(80, 120));
    compPopup.positionBelow(mw->mapToGlobal(svTopLeft), 390, 22);
    compPopup.show();
    QApplication::processEvents();

    QPixmap basePix = mw->grab();
    drawSubPixmapAt(basePix, compPopup.grab(), mw->mapFromGlobal(compPopup.pos()));
    if (QWidget* drawer = compPopup.previewDrawerWidget(); drawer && drawer->isVisible()) {
      drawSubPixmapAt(basePix, drawer->grab(), mw->mapFromGlobal(drawer->pos()));
    }
    if (!basePix.save(outPath(QStringLiteral("lsp_completion_preview_drawer")), "PNG", 88)) {
      return false;
    }
    compPopup.hide();
    QApplication::processEvents();

    // Standalone SnippetHoverCard screenshot (never shown simultaneously with LspCompletionPopup)
    SnippetHoverCard hoverCard(mw);
    core::editor::SnippetTemplate hoverSnip;
    hoverSnip.label = QStringLiteral("ARMv8 NEON FMLA Stencil");
    hoverSnip.prefix = QStringLiteral("neon_fmla");
    hoverSnip.language = QStringLiteral("arm_asm");
    hoverSnip.version = QStringLiteral("1.0.0");
    hoverSnip.origin = core::editor::SnippetOrigin::ImportedPack;
    hoverSnip.packSlug = QStringLiteral("arm64_neon_asm");
    hoverSnip.description = QStringLiteral("AArch64 ASIMD 2x float64 fmla vector accumulate microkernel");
    hoverSnip.body = QStringLiteral(
        "1:\n"
        "    ld1   {v0.2d}, [${1:x0}], #16\n"
        "    ld1   {v1.2d}, [${2:x1}], #16\n"
        "    fmla  v2.2d, v0.2d, v1.2d\n"
        "    subs  ${3:x2}, ${3:x2}, #2\n"
        "    b.gt  1b");
    hoverCard.showSnippet(hoverSnip, mw->mapToGlobal(svTopLeft + QPoint(80, 40)));
    QApplication::processEvents();
    QPixmap hoverPix = mw->grab();
    drawSubPixmapAt(hoverPix, hoverCard.grab(), mw->mapFromGlobal(hoverCard.pos()));
    if (!hoverPix.save(outPath(QStringLiteral("snippet_hover_card")), "PNG", 88)) {
      return false;
    }
    hoverCard.hide();
  }

  // 5. Multi-Stroke What-Key Chord Overlay (`<leader> s -`)
  {
    WhatKeyPopup wk(mw);
    QVector<core::input::KeyChordChildEntry> entries;
    auto mkEntry = [](const char* key, const char* lbl, const char* cat, bool group, bool snip, const char* pfx = "") {
      core::input::KeyChordChildEntry e;
      e.keycap = QLatin1String(key);
      e.label = QLatin1String(lbl);
      e.category = QLatin1String(cat);
      e.isGroup = group;
      e.isSnippet = snip;
      e.snippetPrefix = QLatin1String(pfx);
      return e;
    };
    entries.push_back(mkEntry("h", "MPI Non-Blocking Halo Exchange [mpi_halo]", "Snippets", false, true, "mpi_halo"));
    entries.push_back(mkEntry("f", "For Loop (size_t) [fori]", "Snippets", false, true, "fori"));
    entries.push_back(mkEntry("o", "OpenMP Parallel For [omp_par]", "Snippets", false, true, "omp_par"));
    entries.push_back(mkEntry("n", "ARMv8 NEON FMLA Stencil [neon_fmla]", "Snippets", false, true, "neon_fmla"));
    entries.push_back(mkEntry("a", "AVX2 FMA Vector Loop [avx2_fma]", "Snippets", false, true, "avx2_fma"));
    entries.push_back(mkEntry("m", "Manage Snippets (Preferences)...", "Snippets", false, false));
    entries.push_back(mkEntry("i", "Import Community Snippet Pack...", "Snippets", false, false));
    entries.push_back(mkEntry("t", "Open snippets.toml in Editor", "Snippets", false, false));
    wk.showChordMenu(QStringLiteral("SPC s - (+Snippets)"), entries);
    QApplication::processEvents();

    QPixmap wkBase = mw->grab();
    drawSubPixmapAt(wkBase, wk.grab(), mw->mapFromGlobal(wk.pos()));
    if (!wkBase.save(outPath(QStringLiteral("what_key_chord_popup")), "PNG", 88)) {
      return false;
    }
    wk.dismiss();
  }

  // 6. Multi-Pane Git Blame Gutter & Commit/Hunk Popovers + Right-Click `Git -> Hide Git Blame`
  if (mw->editorTabManager()) {
    mw->setEditorViewMode(MainWindow::EditorViewMode::SourceOnly);
    const QString repoFile = QDir::current().exists(QStringLiteral("tutorial/deadlock_ring.cpp"))
                                 ? QDir::current().absoluteFilePath(QStringLiteral("tutorial/deadlock_ring.cpp"))
                                 : QDir(QDir::currentPath() + QStringLiteral("/..")).absoluteFilePath(QStringLiteral("tutorial/deadlock_ring.cpp"));
    mw->editorTabManager()->openFile(repoFile);
    mw->editorTabManager()->splitEditor(Qt::Horizontal);
    QApplication::processEvents();

    core::ConfigManager::instance().setShowGitBlameGutter(true);
    QApplication::processEvents();

    QHash<int, core::git::GitBlameLine> seededBlame;
    for (int ln = 1; ln <= 140; ++ln) {
      core::git::GitBlameLine bl;
      bl.lineOneBased = ln;
      const int band = ((ln - 1) / 6) % 3;
      if (band == 0) {
        bl.fullHash = QStringLiteral("8ab1fbbe49ec1eb43dd4a2e6c157857f643e61%1").arg(ln / 18, 2, 16, QLatin1Char('0'));
        bl.shortHash = bl.fullHash.left(7);
        bl.author = QStringLiteral("Brandon Northern");
        bl.authorLastName = QStringLiteral("Northern");
        bl.formattedDate = QStringLiteral("12/02/26");
        bl.summary = QStringLiteral("feat(mpi): initialize Cartesian ring communicator");
        bl.ageBucket = 1;
      } else if (band == 1) {
        bl.fullHash = QStringLiteral("3c472aa68183615b49fe8129c372f7f1c5fd13%1").arg(ln / 18, 2, 16, QLatin1Char('0'));
        bl.shortHash = bl.fullHash.left(7);
        bl.author = QStringLiteral("Ada Lovelace");
        bl.authorLastName = QStringLiteral("Lovelace");
        bl.formattedDate = QStringLiteral("12/11/26");
        bl.summary = QStringLiteral("perf(halo): switch ring exchange to non-blocking Isend/Irecv");
        bl.ageBucket = 3;
      } else {
        bl.fullHash = QStringLiteral("6e0a4db17e91e26ef9d025913a2fa801469a0a%1").arg(ln / 18, 2, 16, QLatin1Char('0'));
        bl.shortHash = bl.fullHash.left(7);
        bl.author = QStringLiteral("Brandon Northern");
        bl.authorLastName = QStringLiteral("Northern");
        bl.formattedDate = QStringLiteral("12/15/26");
        bl.summary = QStringLiteral("fix(mpi): guard MPI_Waitall status check across ranks");
        bl.ageBucket = 4;
      }
      seededBlame.insert(ln, bl);
    }

    core::git::GitDiffHunk sampleHunk;
    sampleHunk.kind = core::git::GitDiffKind::Modified;
    sampleHunk.startLine = 16;
    sampleHunk.lineCount = 3;
    sampleHunk.oldLines = {
        QStringLiteral("  MPI_Send(&local_val, 1, MPI_INT, next, 0, MPI_COMM_WORLD);"),
        QStringLiteral("  MPI_Recv(&neighbor_val, 1, MPI_INT, prev, 0, MPI_COMM_WORLD, MPI_STATUS_IGNORE);"),
    };
    sampleHunk.newLines = {
        QStringLiteral("  MPI_Isend(&local_val, 1, MPI_INT, next, 0, MPI_COMM_WORLD, &reqs[0]);"),
        QStringLiteral("  MPI_Irecv(&neighbor_val, 1, MPI_INT, prev, 0, MPI_COMM_WORLD, &reqs[1]);"),
        QStringLiteral("  MPI_Waitall(2, reqs, MPI_STATUSES_IGNORE);"),
    };

    const auto views = mw->editorTabManager()->openViews();
    for (SourceCodeView* v : views) {
      if (!v) continue;
      v->setGitBlameGutterEnabled(true);
      v->setGitBlameByLine(seededBlame);
      v->setGitDiffHunks({sampleHunk});
      v->setCursorPosition(16, 0);
      if (v->viewport()) v->viewport()->update();
    }
    QApplication::processEvents();

    QPixmap splitPix = mw->grab();
    if (!views.isEmpty() && views.first()) {
      SourceCodeView* leftPane = views.first();
      const QPoint leftOrigin = leftPane->mapTo(mw, QPoint(0, 0));

      std::unique_ptr<QMenu> ctxMenu(leftPane->createBreakpointContextMenuAtLine(16));
      if (ctxMenu) {
        if (QMenu* gitMenu = ctxMenu->findChild<QMenu*>(QStringLiteral("editorGitSubmenu"))) {
          gitMenu->ensurePolished();
          gitMenu->adjustSize();
          const QPixmap gitPix = gitMenu->grab();
          const QPoint gitPos(leftOrigin.x() + leftPane->lineNumberAreaWidth() + 180,
                              leftOrigin.y() + 28);
          drawSubPixmapAt(splitPix, gitPix, gitPos);
        }
      }

      GitBlameCommitCard commitCard(mw);
      commitCard.showCommit(seededBlame.value(16), leftPane->mapToGlobal(QPoint(18, 250)));
      QApplication::processEvents();
      drawSubPixmapAt(splitPix, commitCard.grab(),
                      QPoint(leftOrigin.x() + 14, leftOrigin.y() + 260));
      commitCard.hide();
    }
    if (views.size() >= 2 && views[1]) {
      SourceCodeView* rightPane = views[1];
      const QPoint rightOrigin = rightPane->mapTo(mw, QPoint(0, 0));
      GitHunkPopover hunkPop(mw);
      hunkPop.showHunk(sampleHunk, rightPane->mapToGlobal(QPoint(180, 190)));
      QApplication::processEvents();
      drawSubPixmapAt(splitPix, hunkPop.grab(),
                      QPoint(rightOrigin.x() + rightPane->lineNumberAreaWidth() + 36,
                             rightOrigin.y() + 190));
      hunkPop.hide();
    }

    if (!splitPix.save(outPath(QStringLiteral("git_blame_split_panes")), "PNG", 88)) {
      return false;
    }

    core::ConfigManager::instance().setShowGitBlameGutter(false);
    mw->editorTabManager()->closeSplit();
    QApplication::processEvents();
  }

  return true;
}

}  // namespace gridlock::ui::doc_capture
