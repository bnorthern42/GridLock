/**
 * @file test_concurrency_and_marshaling.cpp
 * @brief Regression tests for seqlock SHM hardening, POSIX mmap worker-thread ownership,
 *        and off-thread GUI marshaling across DeclarativeUiRegistry, DebuggerExtensionRegistry,
 *        AutocmdDispatcher, and KeymapTrieEngine.
 */

#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#include <QCoreApplication>
#include <QFile>
#include <QPointer>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>

#include "core/execution_control/EventPointRegistry.hpp"
#include "core/hpc/analysis/MpiQueueAnalyzer.hpp"
#include "core/hpc/pmpi/GridlockPmpiShm.h"
#include "core/hpc/system/TelemetryObfuscator.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/autocmds/AutocmdDispatcher.hpp"
#include "core/plugins/debugger/DebuggerExtensionRegistry.hpp"
#include "core/plugins/keymaps/KeymapTrieEngine.hpp"
#include "core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "core/plugins/ui_surfaces/PluginPanelModel.hpp"
#include "gridlock/plugin_api.h"
#include "services/editor/MappedFileLoader.hpp"

namespace {

struct ScopedPosixShm {
  QByteArray name;
  gridlock_pmpi_rank_shm_t* ptr = nullptr;

  bool create(const QString& shmName) {
    name = shmName.toUtf8();
    ::shm_unlink(name.constData());
    const int fd = ::shm_open(name.constData(), O_CREAT | O_RDWR | O_EXCL, 0600);
    if (fd < 0) return false;
    if (::ftruncate(fd, static_cast<off_t>(sizeof(gridlock_pmpi_rank_shm_t))) != 0) {
      ::close(fd);
      ::shm_unlink(name.constData());
      return false;
    }
    void* m = ::mmap(nullptr, sizeof(gridlock_pmpi_rank_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (m == MAP_FAILED) {
      ::shm_unlink(name.constData());
      return false;
    }
    ptr = static_cast<gridlock_pmpi_rank_shm_t*>(m);
    std::memset(ptr, 0, sizeof(*ptr));
    return true;
  }

  ~ScopedPosixShm() {
    if (ptr != nullptr) {
      ::munmap(ptr, sizeof(gridlock_pmpi_rank_shm_t));
      ptr = nullptr;
    }
    if (!name.isEmpty()) {
      ::shm_unlink(name.constData());
    }
  }
};

struct AutocmdCapture {
  QThread* expectedThread = nullptr;
  std::atomic<int> modeChangedHits{0};
  std::atomic<int> themeChangedHits{0};
  std::atomic<bool> allOnGuiThread{true};
};

GridLockStatus GRIDLOCK_CALL captureAutocmdHook(void* userData,
                                                const gridlock_autocmd_event_t* ev) noexcept {
  auto* cap = static_cast<AutocmdCapture*>(userData);
  if (cap == nullptr || ev == nullptr) return GRIDLOCK_OK;
  if (QThread::currentThread() != cap->expectedThread) {
    cap->allOnGuiThread.store(false, std::memory_order_release);
  }
  if (ev->event_kind == GRIDLOCK_AUTOCMD_MODE_CHANGED) {
    cap->modeChangedHits.fetch_add(1, std::memory_order_acq_rel);
  } else if (ev->event_kind == GRIDLOCK_AUTOCMD_THEME_CHANGED) {
    cap->themeChangedHits.fetch_add(1, std::memory_order_acq_rel);
  }
  return GRIDLOCK_OK;
}

template <typename Pred>
bool pumpEventsUntil(Pred&& pred, int timeoutMs = 5000) {
  QElapsedTimer timer;
  timer.start();
  while (!pred()) {
    if (timer.elapsed() > timeoutMs) return false;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(5);
  }
  return true;
}

}  // namespace

class ConcurrencyAndMarshalingTest : public QObject {
  Q_OBJECT

 private slots:
  void testMpiQueueAnalyzerRejectsOddSeqlockAndBoundsStrings() {
    const QString prefix =
        QStringLiteral("/gridlock_test_seqlock_%1").arg(static_cast<qint64>(::getpid()));

    ScopedPosixShm seg0;
    ScopedPosixShm seg1;
    QVERIFY(seg0.create(prefix + QStringLiteral("_r0")));
    QVERIFY(seg1.create(prefix + QStringLiteral("_r1")));

    // Rank 0: odd sequence counter simulates an in-progress torn write that never stabilizes.
    seg0.ptr->magic = GRIDLOCK_PMPI_SHM_MAGIC;
    seg0.ptr->version = GRIDLOCK_PMPI_SHM_VERSION;
    seg0.ptr->rank = 0;
    seg0.ptr->world_size = 2;
    seg0.ptr->seq = 3u;
    seg0.ptr->slot_count = 1u;
    seg0.ptr->entries[0].state = GRIDLOCK_PMPI_SLOT_ACTIVE;
    seg0.ptr->entries[0].op_kind = GRIDLOCK_PMPI_OP_ISEND;
    seg0.ptr->entries[0].rank = 0;
    seg0.ptr->entries[0].peer = 1;
    seg0.ptr->entries[0].tag = 77;
    seg0.ptr->entries[0].bytes = 256u;

    // Rank 1: even stable sequence counter with completely full, non-NUL-terminated char buffers.
    seg1.ptr->magic = GRIDLOCK_PMPI_SHM_MAGIC;
    seg1.ptr->version = GRIDLOCK_PMPI_SHM_VERSION;
    seg1.ptr->rank = 1;
    seg1.ptr->world_size = 2;
    seg1.ptr->seq = 4u;
    seg1.ptr->slot_count = 1u;
    auto& e1 = seg1.ptr->entries[0];
    e1.state = GRIDLOCK_PMPI_SLOT_ACTIVE;
    e1.op_kind = GRIDLOCK_PMPI_OP_ISEND;
    e1.rank = 1;
    e1.peer = 0;
    e1.tag = 99;
    e1.bytes = 512u;
    e1.request_ptr = 0x1000u;
    std::memset(e1.func_utf8, 'F', sizeof(e1.func_utf8));
    std::memset(e1.module_utf8, 'M', sizeof(e1.module_utf8));
    std::memset(e1.comm_utf8, 'C', sizeof(e1.comm_utf8));

    gridlock::core::MpiQueueAnalyzer analyzer;
    QVERIFY(analyzer.ingestSharedMemorySession(prefix, 2));

    const auto snap = analyzer.snapshot();
    QCOMPARE(snap.activeSends.size(), 1);
    QCOMPARE(snap.activeSends[0].rank, 1);
    QCOMPARE(snap.activeSends[0].tag, 99);
    QCOMPARE(snap.activeSends[0].callsiteFunc.size(), static_cast<qsizetype>(sizeof(e1.func_utf8)));
    QCOMPARE(snap.activeSends[0].comm.size(), static_cast<qsizetype>(sizeof(e1.comm_utf8)));
    QCOMPARE(snap.activeSends[0].callsiteFunc, QString(static_cast<qsizetype>(sizeof(e1.func_utf8)), QLatin1Char('F')));
    QCOMPARE(snap.activeSends[0].comm, QString(static_cast<qsizetype>(sizeof(e1.comm_utf8)), QLatin1Char('C')));
  }

  void testMappedFileLoaderReleasesPosixMmapOnWorkerThread() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString path = tmpDir.filePath(QStringLiteral("large_source.cpp"));
    const size_t totalSize = gridlock::services::editor::MappedFileLoader::kMinMmapBytes + 4096u;
    QByteArray payload(static_cast<qsizetype>(totalSize), 'A');
    payload[0] = 'X';
    payload[payload.size() - 1] = 'Z';
    {
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QCOMPARE(f.write(payload), payload.size());
    }

    QString err;
    auto mapped = gridlock::services::editor::MappedFileLoader::load(path, &err);
    QVERIFY2(mapped.has_value(), qPrintable(err));
    QVERIFY(mapped->is_memory_mapped);
    QCOMPARE(mapped->size, totalSize);
    QVERIFY(mapped->data != nullptr);
    QCOMPARE(mapped->data[0], 'X');
    QCOMPARE(mapped->data[totalSize - 1u], 'Z');

    // Move final ownership of the MappedBuffer onto a background std::thread and release it there.
    static std::atomic<int> affinityWarnings{0};
    affinityWarnings.store(0, std::memory_order_release);
    const QtMessageHandler prevHandler = qInstallMessageHandler(
        [](QtMsgType type, const QMessageLogContext&, const QString& msg) {
          if (type >= QtWarningMsg &&
              (msg.contains(QStringLiteral("different thread"), Qt::CaseInsensitive) ||
               msg.contains(QStringLiteral("QObject"), Qt::CaseInsensitive))) {
            affinityWarnings.fetch_add(1, std::memory_order_acq_rel);
          }
        });

    std::atomic<bool> workerVerified{false};
    std::thread worker([buf = std::move(*mapped), &workerVerified]() mutable {
      if (buf.data != nullptr && buf.size == totalSize &&
          buf.data[0] == 'X' && buf.data[totalSize - 1u] == 'Z') {
        workerVerified.store(true, std::memory_order_release);
      }
      buf.owner.reset();
    });
    mapped.reset();
    worker.join();
    qInstallMessageHandler(prevHandler);

    QVERIFY(workerVerified.load(std::memory_order_acquire));
    QCOMPARE(affinityWarnings.load(std::memory_order_acquire), 0);
  }

  void testDeclarativeUiRegistryOffThreadPanelAndThemeMarshaling() {
    QThread* guiThread = QThread::currentThread();
    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 41u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.concurrency.ui");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    std::atomic<bool> themeSlotOnGui{false};
    QObject::connect(&bridge, &gridlock::core::plugins::PluginHostBridge::themeInfoRequested, &bridge,
                     [guiThread, &themeSlotOnGui](GridLockThemeInfo* outTheme, bool* handled) {
                       themeSlotOnGui.store(QThread::currentThread() == guiThread, std::memory_order_release);
                       if (outTheme != nullptr) {
                         std::snprintf(outTheme->theme_id_utf8, sizeof(outTheme->theme_id_utf8), "%s",
                                       "gridlock-dark");
                         outTheme->is_dark = 1;
                       }
                       if (handled != nullptr) *handled = true;
                     });

    QPointer<gridlock::core::plugins::PluginPanelModel> observedModel;
    std::atomic<bool> createdOnGui{false};
    std::atomic<bool> modelThreadMatchesGui{false};
    std::atomic<bool> updatedOnGui{false};
    std::atomic<bool> closedOnGuiWithLiveModel{false};
    std::atomic<bool> destroyedOnGuiWithLiveModel{false};

    auto* uiReg = bridge.uiRegistry();
    QObject::connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelCreated, uiReg,
                     [uiReg, guiThread, &observedModel, &createdOnGui, &modelThreadMatchesGui](uint64_t pid) {
                       createdOnGui.store(QThread::currentThread() == guiThread, std::memory_order_release);
                       auto* m = uiReg->panelModel(pid);
                       observedModel = m;
                       modelThreadMatchesGui.store(m != nullptr && m->thread() == guiThread,
                                                   std::memory_order_release);
                     });
    QObject::connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelUpdated, uiReg,
                     [guiThread, &updatedOnGui](uint64_t) {
                       updatedOnGui.store(QThread::currentThread() == guiThread, std::memory_order_release);
                     });
    QObject::connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelClosed, uiReg,
                     [guiThread, &observedModel, &closedOnGuiWithLiveModel](uint64_t, const QString&) {
                       closedOnGuiWithLiveModel.store(
                           QThread::currentThread() == guiThread && !observedModel.isNull(),
                           std::memory_order_release);
                     });
    QObject::connect(uiReg, &gridlock::core::plugins::DeclarativeUiRegistry::panelDestroyed, uiReg,
                     [guiThread, &observedModel, &destroyedOnGuiWithLiveModel](uint64_t) {
                       destroyedOnGuiWithLiveModel.store(
                           QThread::currentThread() == guiThread && !observedModel.isNull(),
                           std::memory_order_release);
                     });

    std::atomic<bool> done{false};
    std::atomic<int> themeStatus{-1};
    std::atomic<int> createStatus{-1};
    std::atomic<int> updateStatus{-1};
    std::atomic<int> closeStatus{-1};
    std::atomic<bool> themeIdOk{false};

    std::thread worker([&]() {
      GridLockThemeInfo info{};
      info.struct_size = sizeof(info);
      themeStatus.store(static_cast<int>(api.ui->get_theme_info(api.host_ctx, &info)),
                        std::memory_order_release);
      themeIdOk.store(std::strcmp(info.theme_id_utf8, "gridlock-dark") == 0 && info.is_dark == 1,
                      std::memory_order_release);

      const char* cols[] = {"Rank", "State"};
      gridlock_panel_desc_t desc{};
      desc.struct_size = sizeof(desc);
      desc.panel_key_utf8 = "concurrency.panel";
      desc.title_utf8 = "Concurrency Panel";
      desc.kind = GRIDLOCK_PANEL_TABLE;
      desc.dock_area = GRIDLOCK_PANEL_DOCK_BOTTOM;
      desc.column_headers_utf8 = cols;
      desc.column_count = 2u;

      gridlock_panel_id_t pid = GRIDLOCK_INVALID_PANEL_ID;
      createStatus.store(static_cast<int>(api.ui->create_panel(api.host_ctx, &desc, &pid)),
                         std::memory_order_release);

      const char* cells0[] = {"0", "RUNNING"};
      gridlock_panel_row_t row{};
      row.struct_size = sizeof(row);
      row.row_id_utf8 = "r0";
      row.cells_utf8 = cells0;
      row.cell_count = 2u;
      updateStatus.store(static_cast<int>(api.ui->update_panel_rows(api.host_ctx, pid, &row, 1u)),
                         std::memory_order_release);

      // Brief pause so the queued update_panel_rows lands before close_panel tears down the panel.
      QThread::msleep(20);
      closeStatus.store(static_cast<int>(api.ui->close_panel(api.host_ctx, pid)),
                        std::memory_order_release);
      done.store(true, std::memory_order_release);
    });

    const bool uiSettled = pumpEventsUntil([&]() { return done.load(std::memory_order_acquire); });
    worker.join();
    QVERIFY(uiSettled);
    QCoreApplication::processEvents();

    QCOMPARE(themeStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QVERIFY(themeIdOk.load(std::memory_order_acquire));
    QVERIFY(themeSlotOnGui.load(std::memory_order_acquire));
    QCOMPARE(createStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(updateStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(closeStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QVERIFY(createdOnGui.load(std::memory_order_acquire));
    QVERIFY(modelThreadMatchesGui.load(std::memory_order_acquire));
    QVERIFY(closedOnGuiWithLiveModel.load(std::memory_order_acquire));
    QVERIFY(destroyedOnGuiWithLiveModel.load(std::memory_order_acquire));
    QVERIFY(observedModel.isNull());
  }

  void testDebuggerAutocmdAndKeymapOffThreadMarshaling() {
    QThread* guiThread = QThread::currentThread();
    auto& epReg = gridlock::core::execution::EventPointRegistry::instance();
    epReg.clear();

    gridlock::core::plugins::PluginHostBridge bridge;
    gridlock::core::plugins::PluginBindingContext ctx;
    ctx.bridge = &bridge;
    ctx.numericPluginId = 42u;
    ctx.pluginId = QStringLiteral("org.gridlock.test.concurrency.dbg");
    const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
    ctx.boundApi = &api;

    AutocmdCapture cap;
    cap.expectedThread = guiThread;
    gridlock_autocmd_desc_t modeDesc{};
    modeDesc.struct_size = sizeof(modeDesc);
    modeDesc.event_kind = GRIDLOCK_AUTOCMD_MODE_CHANGED;
    modeDesc.callback = &captureAutocmdHook;
    modeDesc.plugin_ctx = &cap;
    uint64_t modeHookId = 0u;
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &modeDesc, &modeHookId), GRIDLOCK_OK);

    gridlock_autocmd_desc_t themeDesc{};
    themeDesc.struct_size = sizeof(themeDesc);
    themeDesc.event_kind = GRIDLOCK_AUTOCMD_THEME_CHANGED;
    themeDesc.callback = &captureAutocmdHook;
    themeDesc.plugin_ctx = &cap;
    uint64_t themeHookId = 0u;
    QCOMPARE(api.autocmd->subscribe(api.host_ctx, &themeDesc, &themeHookId), GRIDLOCK_OK);

    std::atomic<bool> done{false};
    std::atomic<int> addEpStatus{-1};
    std::atomic<uint64_t> addedEpId{0u};
    std::atomic<int> queryEpStatus{-1};
    std::atomic<size_t> queriedEpCount{0u};
    std::atomic<int> queryTpStatus{-1};
    std::atomic<int> rankCountStatus{-1};
    std::atomic<int> rankStateStatus{-1};
    std::atomic<int> collStatus{-1};
    std::atomic<int> queueStatus{-1};
    std::atomic<int> setModeStatus{-1};
    std::atomic<int32_t> readBackMode{-1};

    std::thread worker([&]() {
      gridlock_event_point_create_desc_t ep{};
      ep.struct_size = sizeof(ep);
      ep.type_utf8 = "source";
      ep.target_utf8 = "solver.cpp:42";
      uint64_t epId = 0u;
      addEpStatus.store(static_cast<int>(api.dbg->add_event_point(api.host_ctx, &ep, &epId)),
                        std::memory_order_release);
      addedEpId.store(epId, std::memory_order_release);

      gridlock_event_point_record_t recs[8]{};
      size_t epCount = 0u;
      queryEpStatus.store(
          static_cast<int>(api.dbg->query_event_points(api.host_ctx, recs, 8u, &epCount)),
          std::memory_order_release);
      queriedEpCount.store(epCount, std::memory_order_release);

      size_t tpCount = 0u;
      queryTpStatus.store(
          static_cast<int>(api.dbg->query_timepoints(api.host_ctx, nullptr, 0u, &tpCount)),
          std::memory_order_release);

      int32_t ranks = -1;
      rankCountStatus.store(static_cast<int>(api.dbg->rank_count(api.host_ctx, &ranks)),
                            std::memory_order_release);
      char stateBuf[32]{};
      size_t stateLen = 0u;
      rankStateStatus.store(
          static_cast<int>(api.dbg->rank_state(api.host_ctx, 0, stateBuf, sizeof(stateBuf), &stateLen)),
          std::memory_order_release);

      size_t collCount = 0u;
      collStatus.store(
          static_cast<int>(api.dbg->query_mpi_collectives(api.host_ctx, nullptr, 0u, &collCount)),
          std::memory_order_release);
      size_t queueCount = 0u;
      queueStatus.store(
          static_cast<int>(api.dbg->query_mpi_queues(api.host_ctx, -1, nullptr, 0u, &queueCount)),
          std::memory_order_release);

      setModeStatus.store(
          static_cast<int>(api.keymap->set_editor_mode(api.host_ctx, GRIDLOCK_KEYMAP_MODE_NORMAL)),
          std::memory_order_release);
      int32_t mode = -1;
      (void)api.keymap->get_editor_mode(api.host_ctx, &mode);
      readBackMode.store(mode, std::memory_order_release);

      // Direct off-thread AutocmdDispatcher invocations must marshal onto the GUI thread.
      bridge.autocmdDispatcher()->dispatchThemeChanged(QStringLiteral("nord-dark"), true);
      done.store(true, std::memory_order_release);
    });

    const bool settled = pumpEventsUntil([&]() {
      return done.load(std::memory_order_acquire) &&
             cap.modeChangedHits.load(std::memory_order_acquire) >= 1 &&
             cap.themeChangedHits.load(std::memory_order_acquire) >= 1;
    });
    worker.join();
    QVERIFY(settled);

    QCOMPARE(addEpStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QVERIFY(addedEpId.load(std::memory_order_acquire) > 0u);
    QCOMPARE(queryEpStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(queriedEpCount.load(std::memory_order_acquire), static_cast<size_t>(1u));
    QCOMPARE(queryTpStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(rankCountStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(rankStateStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(collStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(queueStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(setModeStatus.load(std::memory_order_acquire), static_cast<int>(GRIDLOCK_OK));
    QCOMPARE(readBackMode.load(std::memory_order_acquire),
             static_cast<int32_t>(GRIDLOCK_KEYMAP_MODE_NORMAL));
    QVERIFY(cap.allOnGuiThread.load(std::memory_order_acquire));

    epReg.clear();
  }

  void testTelemetryObfuscatorReentrantPushInsideDataFlushed() {
    gridlock::core::TelemetryObfuscator obf;
    int flushedCount = 0;
    bool reentrantPushed = false;
    QObject::connect(&obf, &gridlock::core::TelemetryObfuscator::dataFlushed, &obf,
                     [&](const QByteArray& frame) {
                       QCOMPARE(static_cast<size_t>(frame.size()), gridlock::core::TelemetryObfuscator::MTU_THRESHOLD);
                       ++flushedCount;
                       if (!reentrantPushed) {
                         reentrantPushed = true;
                         // Must not deadlock on m_mutex when a direct slot calls pushData().
                         obf.pushData(QByteArrayLiteral("reentrant_payload"));
                       }
                     });
    obf.pushData(QByteArrayLiteral("initial_payload"));
    QVERIFY(QMetaObject::invokeMethod(&obf, "onFlush", Qt::DirectConnection));
    QCOMPARE(flushedCount, 1);
    QVERIFY(reentrantPushed);
    QVERIFY(QMetaObject::invokeMethod(&obf, "onFlush", Qt::DirectConnection));
    QCOMPARE(flushedCount, 2);
  }
};

QTEST_MAIN(ConcurrencyAndMarshalingTest)
#include "test_concurrency_and_marshaling.moc"
