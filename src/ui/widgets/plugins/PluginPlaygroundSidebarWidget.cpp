/**
 * @file PluginPlaygroundSidebarWidget.cpp
 * @brief Implementation of the opt-in Plugin Playground sidebar with starter Lua/C99 templates,
 *        reload/unload controls, external file loader, and theme-styled execution log.
 */

#include "PluginPlaygroundSidebarWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

namespace gridlock::ui {

PluginPlaygroundSidebarWidget::PluginPlaygroundSidebarWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("PluginPlaygroundSidebar"));
  seedTemplates();
  setupUi();
  reloadStyle();
  connect(&gridlock::core::ThemeManager::instance(), &gridlock::core::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void PluginPlaygroundSidebarWidget::seedTemplates() {
  m_templates = {
      {
          QStringLiteral("lua_blank_scratchpad"),
          QStringLiteral("Blank Scratchpad (Lua)"),
          QStringLiteral("lua"),
          QStringLiteral("playground://scratch.lua"),
          QStringLiteral(
              "-- Blank Lua Playground Scratchpad\n"
              "-- APIs: gl.api (log, defer), gl.buf (open_buffer, set_lines, set_extmark),\n"
              "--       gl.keymap (register_command, set), gl.ui (create_canvas, open_popup)\n"
              "-- Press Ctrl+Alt+Shift+R to run, Ctrl+S to save to disk.\n\n"
              "gl.api.log('info', 'Lua scratchpad ready')\n"),
      },
      {
          QStringLiteral("c99_blank_scratchpad"),
          QStringLiteral("Blank Plugin (C99)"),
          QStringLiteral("c"),
          QStringLiteral("playground://scratch.c"),
          QStringLiteral(
              "/* Blank C99 v2.0 Plugin Scratchpad */\n"
              "#include \"gridlock/plugin_api.h\"\n"
              "\n"
              "static void GRIDLOCK_CALL scratch_shutdown(void* ctx, const gridlock_host_api_t* host) {\n"
              "  (void)ctx; (void)host;\n"
              "}\n"
              "\n"
              "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
              "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* desc) {\n"
              "  if (!host || !desc) return GRIDLOCK_ERR_INVALID_ARG;\n"
              "  if (host->core && host->core->log_message) {\n"
              "    (void)host->core->log_message(host->host_ctx, GRIDLOCK_LOG_INFO, \"C99 scratchpad ready\");\n"
              "  }\n"
              "  desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
              "  desc->struct_size = (uint32_t)sizeof(*desc);\n"
              "  desc->plugin_id_utf8 = \"org.gridlock.playground.c99\";\n"
              "  desc->plugin_name_utf8 = \"Blank C99 Scratchpad\";\n"
              "  desc->plugin_version_utf8 = \"2.0.0\";\n"
              "  desc->shutdown = &scratch_shutdown;\n"
              "  return GRIDLOCK_OK;\n"
              "}\n"),
      },
      {
          QStringLiteral("lua_stack_popup"),
          QStringLiteral("Live Stack Memory Popup (Lua)"),
          QStringLiteral("lua"),
          QStringLiteral("playground://stack_popup.lua"),
          QStringLiteral(
              "-- Live Stack Memory Popup (Lua Playground)\n"
              "-- Press Ctrl+Alt+Shift+R or right-click this tab -> Reload Playground Plugin.\n"
              "local buf = gl.buf.open_buffer('gridlock://pg-stack-mem', 'Stack Memory Notes', { readonly = true, scratch = true })\n"
              "gl.buf.set_lines(buf, 0, -1, {\n"
              "  'Rank 0 Stack Snapshot',\n"
              "  'RSP: 0x7fffffffd840 | Frame: solve_stencil()',\n"
              "  'Halo buffer size: 4096 bytes',\n"
              "})\n"
              "gl.ui.open_popup({\n"
              "  title = 'Stack Frame Summary',\n"
              "  body = 'Frame 0: 4096 B active halo scratch',\n"
              "  buffer_id = buf, line = 2, col = 0, width = 280, height = 78, border = true,\n"
              "})\n"
              "gl.api.log('info', 'Playground: Live Stack Memory Popup active')\n"),
      },
      {
          QStringLiteral("lua_mpi_telemetry"),
          QStringLiteral("MPI Rank Telemetry Panel (Lua)"),
          QStringLiteral("lua"),
          QStringLiteral("playground://mpi_telemetry.lua"),
          QStringLiteral(
              "-- MPI Rank Telemetry Panel (Lua Playground)\n"
              "local panel = gl.ui.create_panel({\n"
              "  key = 'pg.mpi_telemetry', title = 'PG MPI Telemetry', kind = 'table', dock = 'bottom',\n"
              "  columns = { 'Rank', 'State', 'Reason' },\n"
              "})\n"
              "gl.ui.update_panel_rows(panel, {\n"
              "  { id = 'r0', cells = { '0', 'STOPPED', 'breakpoint-hit' }, color = 'warning' },\n"
              "  { id = 'r1', cells = { '1', 'RUNNING', 'active' }, color = 'success' },\n"
              "})\n"
              "gl.autocmd.create('RankStopped', {\n"
              "  pattern = '*', priority = 10, group = 'pg.mpi',\n"
              "  callback = function(ev)\n"
              "    gl.ui.update_panel_rows(panel, {\n"
              "      { id = 'live', cells = { tostring(ev.rank_id), 'STOPPED', tostring(ev.reason) }, color = 'warning' },\n"
              "    })\n"
              "  end,\n"
              "})\n"
              "gl.ui.set_status_segment('pg.mpi', 'PG MPI: Ready', { color = 'accent' })\n"),
      },
      {
          QStringLiteral("lua_extmarks_chords"),
          QStringLiteral("Extmarks & Chord Keymaps (Lua)"),
          QStringLiteral("lua"),
          QStringLiteral("playground://extmarks_chords.lua"),
          QStringLiteral(
              "-- Extmarks & Chord Keymaps (Lua Playground)\n"
              "local buf = gl.buf.open_buffer('gridlock://pg-extmarks', 'PG Extmarks', { readonly = true, scratch = true })\n"
              "gl.buf.set_lines(buf, 0, -1, { 'Line 1: Normal', 'Line 2: Annotated by Lua', 'Line 3: Ready' })\n"
              "local ns = gl.buf.create_namespace('pg.extmarks')\n"
              "gl.buf.set_extmark(buf, ns, {\n"
              "  line = 2, col = 0, sign_text = 'PG', sign_hl = 'accent',\n"
              "  virt_text = '[live playground extmark]', virt_text_hl = 'warning',\n"
              "})\n"
              "gl.keymap.register_command('pg.chord_ping', 'Playground: Chord Ping', function(args)\n"
              "  gl.api.log('info', 'Playground chord fired: ' .. tostring(args))\n"
              "end)\n"
              "gl.keymap.set('global', 'C-c p p', 'pg.chord_ping', { args = 'emacs_chord' })\n"),
      },
      {
          QStringLiteral("c99_sparse_viz"),
          QStringLiteral("Custom SparseMatrix Visualizer (C99)"),
          QStringLiteral("c"),
          QStringLiteral("playground://sparse_matrix_viz.c"),
          QStringLiteral(
              "/* Custom SparseMatrix Visualizer (C99 v2.0 Playground) */\n"
              "#include \"gridlock/plugin_api.h\"\n"
              "#include <stdio.h>\n"
              "#include <string.h>\n"
              "\n"
              "static GridLockStatus GRIDLOCK_CALL pg_fmt(\n"
              "    void* ctx, const gridlock_host_api_t* host,\n"
              "    const gridlock_visualizer_input_t* in, gridlock_visualizer_output_t* out) {\n"
              "  (void)ctx; (void)host;\n"
              "  if (!in || !out || !out->set_summary || !out->add_child) return GRIDLOCK_ERR_INVALID_ARG;\n"
              "  (void)out->set_summary(out->writer_ctx, \"12 x 12, nnz=36 (playground)\");\n"
              "  (void)out->add_child(out->writer_ctx, \"rows\", \"12\", \"int\");\n"
              "  (void)out->add_child(out->writer_ctx, \"nnz\", \"36\", \"int\");\n"
              "  return GRIDLOCK_OK;\n"
              "}\n"
              "\n"
              "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL gridlock_plugin_init(\n"
              "    const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* desc) {\n"
              "  gridlock_type_visualizer_desc_t vis;\n"
              "  if (!host || !desc || !host->dbg) return GRIDLOCK_ERR_INVALID_ARG;\n"
              "  memset(&vis, 0, sizeof(vis));\n"
              "  vis.struct_size = (uint32_t)sizeof(vis);\n"
              "  vis.visualizer_id_utf8 = \"pg.sparse_viz\";\n"
              "  vis.type_regex_utf8 = \"SparseMatrix\";\n"
              "  vis.priority = 30;\n"
              "  vis.format_fn = &pg_fmt;\n"
              "  (void)host->dbg->register_type_visualizer(host->host_ctx, &vis);\n"
              "  desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
              "  desc->struct_size = (uint32_t)sizeof(*desc);\n"
              "  desc->plugin_id_utf8 = \"org.gridlock.playground.c99\";\n"
              "  desc->plugin_name_utf8 = \"Playground SparseMatrix Visualizer\";\n"
              "  desc->plugin_version_utf8 = \"2.0.0\";\n"
              "  return GRIDLOCK_OK;\n"
              "}\n"),
      },
  };
}

void PluginPlaygroundSidebarWidget::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 6, 6, 6);
  root->setSpacing(6);

  auto* hdr = new QLabel(tr("Starter Templates"), this);
  hdr->setObjectName(QStringLiteral("playgroundTemplatesHeader"));
  root->addWidget(hdr);

  m_templateList = new QListWidget(this);
  m_templateList->setObjectName(QStringLiteral("playgroundTemplateList"));
  m_templateList->setMaximumHeight(140);
  for (const auto& t : m_templates) {
    m_templateList->addItem(t.title);
  }
  if (m_templateList->count() > 0) m_templateList->setCurrentRow(0);
  root->addWidget(m_templateList);

  auto* row1 = new QHBoxLayout();
  row1->setSpacing(4);
  m_openBtn = new QPushButton(tr("Open in Editor"), this);
  m_openBtn->setObjectName(QStringLiteral("playgroundOpenBtn"));
  m_reloadBtn = new QPushButton(tr("Run / Reload"), this);
  m_reloadBtn->setObjectName(QStringLiteral("playgroundReloadBtn"));
  m_reloadBtn->setToolTip(tr("Reload active Playground buffer (Ctrl+Alt+Shift+R)"));
  row1->addWidget(m_openBtn, 1);
  row1->addWidget(m_reloadBtn, 1);
  root->addLayout(row1);

  auto* row2 = new QHBoxLayout();
  row2->setSpacing(4);
  m_unloadBtn = new QPushButton(tr("Unload"), this);
  m_unloadBtn->setObjectName(QStringLiteral("playgroundUnloadBtn"));
  m_unloadBtn->setToolTip(tr("Unload the active Playground plugin from the session"));
  m_loadExternalBtn = new QPushButton(tr("Load..."), this);
  m_loadExternalBtn->setObjectName(QStringLiteral("playgroundLoadFileBtn"));
  m_loadExternalBtn->setToolTip(tr("Load an external Lua or C99 script file into the Playground"));
  m_saveFileBtn = new QPushButton(tr("Save..."), this);
  m_saveFileBtn->setObjectName(QStringLiteral("playgroundSaveFileButton"));
  m_saveFileBtn->setToolTip(tr("Save active Playground script to a file on disk"));
  row2->addWidget(m_unloadBtn, 1);
  row2->addWidget(m_loadExternalBtn, 1);
  row2->addWidget(m_saveFileBtn, 1);
  root->addLayout(row2);

  m_statusLabel = new QLabel(tr("Status: Idle (zero config writes)"), this);
  m_statusLabel->setObjectName(QStringLiteral("playgroundStatusLabel"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);

  auto* logHdrRow = new QHBoxLayout();
  logHdrRow->setContentsMargins(0, 0, 0, 0);
  logHdrRow->setSpacing(6);
  auto* logHdr = new QLabel(tr("Playground Execution Log"), this);
  logHdr->setObjectName(QStringLiteral("playgroundLogHeader"));
  logHdrRow->addWidget(logHdr, 1);

  m_autoClearCheck = new QCheckBox(tr("Clear on Reload"), this);
  m_autoClearCheck->setObjectName(QStringLiteral("playgroundAutoClearCheck"));
  m_autoClearCheck->setChecked(true);
  m_autoClearCheck->setToolTip(tr("Automatically clear the execution log before each Run / Reload"));
  logHdrRow->addWidget(m_autoClearCheck);

  m_clearLogBtn = new QToolButton(this);
  m_clearLogBtn->setObjectName(QStringLiteral("playgroundClearLogButton"));
  m_clearLogBtn->setText(tr("Clear"));
  m_clearLogBtn->setToolTip(tr("Clear the Playground Execution Log"));
  m_clearLogBtn->setAutoRaise(false);
  logHdrRow->addWidget(m_clearLogBtn);
  root->addLayout(logHdrRow);

  m_logView = new QPlainTextEdit(this);
  m_logView->setObjectName(QStringLiteral("playgroundLogView"));
  m_logView->setReadOnly(true);
  m_logView->setContextMenuPolicy(Qt::CustomContextMenu);
  root->addWidget(m_logView, 1);

  connect(m_openBtn, &QPushButton::clicked, this, [this]() {
    openTemplateByIndex(m_templateList ? m_templateList->currentRow() : 0);
  });
  connect(m_templateList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
    if (m_templateList && item) openTemplateByIndex(m_templateList->row(item));
  });
  connect(m_reloadBtn, &QPushButton::clicked, this, &PluginPlaygroundSidebarWidget::onRunReloadClicked);
  connect(m_unloadBtn, &QPushButton::clicked, this, &PluginPlaygroundSidebarWidget::unloadActiveRequested);
  connect(m_saveFileBtn, &QPushButton::clicked, this, &PluginPlaygroundSidebarWidget::saveActiveRequested);
  connect(m_clearLogBtn, &QToolButton::clicked, this, &PluginPlaygroundSidebarWidget::clearExecutionLog);
  connect(m_logView, &QWidget::customContextMenuRequested,
          this, &PluginPlaygroundSidebarWidget::showLogContextMenu);
  connect(m_loadExternalBtn, &QPushButton::clicked, this, [this]() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Open Lua or C99 Playground Plugin"), QString(),
        tr("Plugin Scripts (*.lua *.c);;All Files (*)"));
    if (!path.isEmpty()) emit loadExternalFileRequested(path);
  });
}

bool PluginPlaygroundSidebarWidget::openTemplateByIndex(int index) {
  if (index < 0 || index >= m_templates.size()) return false;
  if (m_templateList) m_templateList->setCurrentRow(index);
  const auto& t = m_templates.at(index);
  emit openTemplateRequested(t.virtualUri, t.title, t.sourceCode);
  return true;
}

QString PluginPlaygroundSidebarWidget::logText() const {
  return m_logView ? m_logView->toPlainText() : QString();
}

bool PluginPlaygroundSidebarWidget::isAutoClearOnReload() const {
  return m_autoClearCheck && m_autoClearCheck->isChecked();
}

void PluginPlaygroundSidebarWidget::appendLog(const QString& text, bool isError) {
  if (!m_logView) return;
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QString prefix = isError ? QStringLiteral("[ERR] ") : QString();
  const bool wasEmpty = m_logView->document()->isEmpty();
  const int startBlock = wasEmpty ? 0 : m_logView->document()->blockCount();
  m_logView->appendPlainText(prefix + text);
  QTextCharFormat fmt;
  fmt.setForeground(QColor(isError ? pal.errorHex : pal.textHex));
  QTextCursor cursor(m_logView->document());
  for (int b = startBlock; b < m_logView->document()->blockCount(); ++b) {
    QTextBlock block = m_logView->document()->findBlockByNumber(b);
    if (!block.isValid()) continue;
    block.setUserState(isError ? 1 : 0);
    cursor.setPosition(block.position());
    const int endPos = block.position() + (block.length() > 0 ? block.length() - 1 : 0);
    cursor.setPosition(endPos, QTextCursor::KeepAnchor);
    cursor.setCharFormat(fmt);
  }
}

void PluginPlaygroundSidebarWidget::clearExecutionLog() {
  if (m_logView) m_logView->clear();
}

void PluginPlaygroundSidebarWidget::onRunReloadClicked() {
  if (isAutoClearOnReload()) clearExecutionLog();
  emit reloadActiveRequested();
}

void PluginPlaygroundSidebarWidget::showLogContextMenu(const QPoint& pos) {
  if (!m_logView) return;
  QMenu menu(this);
  QAction* clearAct = menu.addAction(tr("Clear Log"));
  clearAct->setObjectName(QStringLiteral("playgroundContextClearLog"));
  clearAct->setEnabled(!m_logView->toPlainText().isEmpty());
  connect(clearAct, &QAction::triggered, this, &PluginPlaygroundSidebarWidget::clearExecutionLog);

  QAction* copyAct = menu.addAction(tr("Copy All"));
  copyAct->setObjectName(QStringLiteral("playgroundContextCopyAllLog"));
  copyAct->setEnabled(!m_logView->toPlainText().isEmpty());
  connect(copyAct, &QAction::triggered, this, [this]() {
    if (m_logView && QApplication::clipboard()) {
      QApplication::clipboard()->setText(m_logView->toPlainText());
    }
  });
  menu.exec(m_logView->viewport()->mapToGlobal(pos));
}

void PluginPlaygroundSidebarWidget::setActiveStatus(bool active, const QString& label) {
  if (!m_statusLabel) return;
  m_statusLabel->setText(active ? tr("Active: %1").arg(label) : tr("Status: Idle (zero config writes)"));
}

void PluginPlaygroundSidebarWidget::reloadStyle() {
  const auto pal = gridlock::core::ThemeManager::activePalette();
  const QFont uiF = gridlock::core::ThemeManager::uiFont();
  const QFont codeF = gridlock::core::ThemeManager::codeFont();
  const qreal baseUiPt = uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0;
  const qreal baseCodePt = codeF.pointSizeF() > 0.0 ? codeF.pointSizeF() : 8.5;
  const QString uiPtStr = QString::number((std::max)(8.0, baseUiPt), 'f', 1);
  const QString smallPtStr = QString::number((std::max)(8.0, baseUiPt - 0.5), 'f', 1);
  const QString codePtStr = QString::number((std::max)(8.0, baseCodePt - 0.5), 'f', 1);
  const QString uiStack = gridlock::core::ThemeManager::uiFontCssStack();
  const QString codeStack = gridlock::core::ThemeManager::codeFontCssStack();
  if (m_logView) m_logView->setFont(gridlock::core::ThemeManager::codeFont((std::max)(8.0, baseCodePt - 0.5)));
  setStyleSheet(
      QStringLiteral(
          "QWidget#PluginPlaygroundSidebar { background: %1; color: %2; font-family: %5; font-size: %12pt; }"
          "QListWidget#playgroundTemplateList { background: %3; color: %2; border: 1px solid %4; font-size: %13pt; }"
          "QListWidget#playgroundTemplateList::item:hover { background: %6; }"
          "QListWidget#playgroundTemplateList::item:selected { background: %10; color: %11; }"
          "QWidget#PluginPlaygroundSidebar QPushButton, QToolButton#playgroundClearLogButton { background: %3; color: %2; border: 1px solid %4; border-radius: 3px; padding: 2px 7px; font-size: %13pt; }"
          "QWidget#PluginPlaygroundSidebar QPushButton:hover, QToolButton#playgroundClearLogButton:hover { background: %6; border-color: %7; }"
          "QWidget#PluginPlaygroundSidebar QPushButton:pressed, QToolButton#playgroundClearLogButton:pressed { background: %4; border-color: %7; }"
          "QWidget#PluginPlaygroundSidebar QPushButton:focus, QToolButton#playgroundClearLogButton:focus { border: 1.5px solid %7; outline: none; }"
          "QWidget#PluginPlaygroundSidebar QPushButton:disabled, QToolButton#playgroundClearLogButton:disabled { background: %15; color: %16; border-color: %4; }"
          "QCheckBox#playgroundAutoClearCheck { color: %9; font-size: %13pt; spacing: 4px; }"
          "QPlainTextEdit#playgroundLogView { background: %1; color: %2; border: 1px solid %4; font-family: %8; font-size: %14pt; }"
          "QLabel#playgroundStatusLabel { color: %9; font-size: %13pt; }")
          .arg(pal.canvasHex, pal.textHex, pal.surfaceHex, pal.borderHex,
               uiStack, pal.hoverHex, pal.accentHex, codeStack, pal.mutedTextHex)
          .arg(pal.selectionBgHex, pal.selectionTextHex, uiPtStr, smallPtStr, codePtStr,
               pal.disabledBgHex, pal.disabledTextHex));

  if (m_logView && !m_logView->document()->isEmpty()) {
    QTextCharFormat errFmt;
    errFmt.setForeground(QColor(pal.errorHex));
    QTextCharFormat okFmt;
    okFmt.setForeground(QColor(pal.textHex));
    QTextCursor cursor(m_logView->document());
    for (QTextBlock block = m_logView->document()->begin(); block.isValid(); block = block.next()) {
      const bool isErr = (block.userState() == 1) || block.text().startsWith(QStringLiteral("[ERR] "));
      cursor.setPosition(block.position());
      const int endPos = block.position() + (block.length() > 0 ? block.length() - 1 : 0);
      cursor.setPosition(endPos, QTextCursor::KeepAnchor);
      cursor.setCharFormat(isErr ? errFmt : okFmt);
    }
  }
}

}  // namespace gridlock::ui
