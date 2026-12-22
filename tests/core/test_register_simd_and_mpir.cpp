/**
 * @file test_register_simd_and_mpir.cpp
 * @brief Unit and offscreen Qt6 UI tests for:
 *        1. Dynamic multi-architecture register discovery (`x86-64`, `AArch64`, `RISC-V`),
 *        2. SIMD vector lane decoding (`f32`/`f64`/`i32`/`i64`/`hex`), per-lane step diffing,
 *           AVX-512 opmask (`k0`-`k7`) toggling, decoded `RFLAGS`/`MXCSR`/`NZCV`/`FPCR`/`fcsr`
 *           status bitfields, typed `x/FMT` memory jumps, and hardware watchpoint shortcuts,
 *        3. `MpirMessageQueueAdapter` (`mqs_*` C callback bridge + mock `IMpiQueueProvider`),
 *           Posted Receives, Pending Sends, Unexpected Messages, and 2D Comm Matrix filtering.
 */

#include "core/hpc/analysis/RegisterCatalog.hpp"
#include "core/hpc/mpir/MpirMessageQueueAdapter.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/views/memory/RegisterView.hpp"
#include "ui/widgets/mpi/MpiMessageQueueWidget.hpp"

#include <QAction>
#include <QMenu>
#include <QSignalSpy>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <algorithm>
#include <cstring>
#include <memory>

namespace {

using namespace gridlock::core;
using namespace gridlock::core::hpc;
using namespace gridlock::core::mpir;

// Mock C `mqs_*` entrypoints exercising the real `mqs_image_callbacks` + `mqs_process_callbacks`.
struct MockMqsState {
  const mqs_image_callbacks* imgCb = nullptr;
  const mqs_process_callbacks* procCb = nullptr;
  int currentOpClass = 0;
  int opCursor = 0;
  uint64_t resolvedSymAddr = 0;
  uint64_t fetchedWord = 0;
  bool nullAddrProbeOk = false;
  bool missingSymFailed = false;
  bool badFetchFailed = false;
};

MockMqsState g_mockMqs;

int mockMqsVersion() { return MQS_INTERFACE_COMPATIBILITY; }
int mockMqsSetupBasic(const mqs_basic_callbacks*) { return MQS_OK; }
int mockMqsSetupImage(mqs_image* img, const mqs_image_callbacks* cb) {
  g_mockMqs.imgCb = cb;
  mqs_taddr_t symAddr = 0;
  char symName[] = "MPIR_proctable";
  if (cb && cb->mqs_find_symbol_fp) {
    if (cb->mqs_find_symbol_fp(img, symName, &symAddr) == MQS_OK) g_mockMqs.resolvedSymAddr = symAddr;
    g_mockMqs.nullAddrProbeOk = (cb->mqs_find_symbol_fp(img, symName, nullptr) == MQS_OK);
    char missing[] = "MPIR_does_not_exist";
    g_mockMqs.missingSymFailed = (cb->mqs_find_symbol_fp(img, missing, &symAddr) != MQS_OK);
  }
  return MQS_OK;
}
int mockMqsImageHasQueues(mqs_image*, char**) { return MQS_OK; }
int mockMqsSetupProcess(mqs_process* proc, const mqs_process_callbacks* cb) {
  g_mockMqs.procCb = cb;
  if (cb && cb->mqs_fetch_data_fp && g_mockMqs.resolvedSymAddr != 0) {
    uint64_t raw = 0;
    if (cb->mqs_fetch_data_fp(proc, g_mockMqs.resolvedSymAddr, sizeof(raw), &raw) == MQS_OK) {
      uint64_t hostWord = 0;
      cb->mqs_target_to_host_fp(proc, &raw, &hostWord, sizeof(raw));
      g_mockMqs.fetchedWord = hostWord;
    }
    uint64_t bad = 0;
    g_mockMqs.badFetchFailed = (cb->mqs_fetch_data_fp(proc, 0xDEADULL, sizeof(bad), &bad) != MQS_OK);
  }
  return MQS_OK;
}
int mockMqsSetupOpIter(mqs_process*, int opClass) {
  g_mockMqs.currentOpClass = opClass;
  g_mockMqs.opCursor = 0;
  return MQS_OK;
}
int mockMqsNextOp(mqs_process* proc, mqs_pending_operation* op) {
  const int rank = (g_mockMqs.procCb && g_mockMqs.procCb->mqs_get_global_rank_fp)
                       ? g_mockMqs.procCb->mqs_get_global_rank_fp(proc)
                       : 0;
  if (g_mockMqs.opCursor > 0) return MQS_NO_MORE_OPS;
  g_mockMqs.opCursor++;
  std::memset(op, 0, sizeof(*op));
  if (g_mockMqs.currentOpClass == mqs_pending_receives && rank == 1) {
    op->status = mqs_st_pending;
    op->desired_global_rank = 0;
    op->desired_tag = 42;
    op->desired_length = 1024;
    op->buffer = 0x7fff10000040ULL;
    return MQS_OK;
  }
  if (g_mockMqs.currentOpClass == mqs_pending_sends && rank == 0) {
    op->status = mqs_st_pending;
    op->desired_global_rank = 1;
    op->desired_tag = 42;
    op->desired_length = 1024;
    op->buffer = 0x7fff20000080ULL;
    return MQS_OK;
  }
  if (g_mockMqs.currentOpClass == mqs_unexpected_messages && rank == 2) {
    op->status = mqs_st_pending;
    op->desired_global_rank = 0;
    op->desired_tag = 99;
    op->desired_length = 512;
    op->buffer = 0x7fff300000c0ULL;
    std::strncpy(op->extra_text[0], "Tag 99 unmatched on Rank 2", sizeof(op->extra_text[0]) - 1);
    return MQS_OK;
  }
  return MQS_NO_MORE_OPS;
}

class MockQueueProvider final : public IMpiQueueProvider {
 public:
  QString providerName() const override { return QStringLiteral("MockProvider"); }
  MpiQueueSnapshot collectQueues(const QVector<int>&) override { return snap; }
  MpiQueueSnapshot snap;
};

QString hexFromFloats(const QVector<float>& vals) {
  QByteArray le;
  le.reserve(vals.size() * 4);
  for (float v : vals) {
    char buf[4];
    std::memcpy(buf, &v, 4);
    le.append(buf, 4);
  }
  std::reverse(le.begin(), le.end());
  return QStringLiteral("0x") + QString::fromLatin1(le.toHex());
}

}  // namespace

class TestRegisterSimdAndMpir : public QObject {
  Q_OBJECT

 private slots:
  void testDynamicMultiArchDiscoveryAndGrouping() {
    // 1. x86-64 with AVX-512 (zmm0, k1, rflags, mxcsr, st0)
    const QString x86NamesMi = QStringLiteral(
        "^done,register-names=[\"rax\",\"rip\",\"rsp\",\"rflags\",\"st0\",\"xmm0\",\"zmm0\",\"k1\",\"mxcsr\"]");
    const auto x86Names = RegisterCatalog::parseMiRegisterNames(x86NamesMi);
    QCOMPARE(x86Names.size(), 9);
    QCOMPARE(RegisterCatalog::detectArchitecture(x86Names), CpuArch::X86_64);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("rax"), CpuArch::X86_64),
             RegisterGroup::GeneralPurpose);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("rip"), CpuArch::X86_64),
             RegisterGroup::PointerAndFrame);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("rflags"), CpuArch::X86_64),
             RegisterGroup::StatusAndControl);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("st0"), CpuArch::X86_64),
             RegisterGroup::Fpu);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("zmm0"), CpuArch::X86_64),
             RegisterGroup::SimdVector);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("k1"), CpuArch::X86_64),
             RegisterGroup::MaskRegisters);

    // 2. AArch64 (x0, sp, pc, cpsr, v0, fpcr)
    const QString armNamesMi =
        QStringLiteral("^done,register-names=[\"x0\",\"x29\",\"sp\",\"pc\",\"cpsr\",\"v0\",\"fpcr\"]");
    const auto armNames = RegisterCatalog::parseMiRegisterNames(armNamesMi);
    QCOMPARE(RegisterCatalog::detectArchitecture(armNames), CpuArch::AArch64);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("v0"), CpuArch::AArch64),
             RegisterGroup::SimdVector);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("fpcr"), CpuArch::AArch64),
             RegisterGroup::StatusAndControl);

    // 3. RISC-V (ra, sp, a0, pc, f0, v0, fcsr)
    const QString rvNamesMi =
        QStringLiteral("^done,register-names=[\"ra\",\"sp\",\"a0\",\"pc\",\"f0\",\"v0\",\"fcsr\"]");
    const auto rvNames = RegisterCatalog::parseMiRegisterNames(rvNamesMi);
    QCOMPARE(RegisterCatalog::detectArchitecture(rvNames), CpuArch::RiscV64);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("f0"), CpuArch::RiscV64),
             RegisterGroup::Fpu);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("v0"), CpuArch::RiscV64),
             RegisterGroup::SimdVector);
    QCOMPARE(RegisterCatalog::classifyRegisterGroup(QStringLiteral("fcsr"), CpuArch::RiscV64),
             RegisterGroup::StatusAndControl);
  }

  void testSimdLanesStepDiffOpmasksAndStatusBitfields() {
    // 1. Decode 4x f32 lanes and test all 5 lane formats (`f32`, `f64`, `i32`, `i64`, `hex`).
    const QString xmmHex1 = hexFromFloats({1.5f, -2.25f, 4.0f, 8.5f});
    const QByteArray bytes1 = RegisterCatalog::parseRegisterBytes(xmmHex1, 16);
    const auto f32Lanes1 = RegisterCatalog::decodeSimdLanes(bytes1, SimdLaneFormat::Float32);
    QCOMPARE(f32Lanes1.size(), 4);
    QCOMPARE(f32Lanes1[0].formatted, QStringLiteral("1.5"));
    QCOMPARE(f32Lanes1[1].formatted, QStringLiteral("-2.25"));
    QCOMPARE(f32Lanes1[3].formatted, QStringLiteral("8.5"));

    QCOMPARE(RegisterCatalog::decodeSimdLanes(bytes1, SimdLaneFormat::Float64).size(), 2);
    QCOMPARE(RegisterCatalog::decodeSimdLanes(bytes1, SimdLaneFormat::Int32).size(), 4);
    QCOMPARE(RegisterCatalog::decodeSimdLanes(bytes1, SimdLaneFormat::Int64).size(), 2);
    const auto hexLanes = RegisterCatalog::decodeSimdLanes(bytes1, SimdLaneFormat::Hex);
    QCOMPARE(hexLanes.size(), 2);
    QVERIFY(hexLanes[0].formatted.startsWith(QStringLiteral("0x")));

    // 2. Per-lane step diff + AVX-512 opmask active/masked detection.
    QVector<QString> prevStrs;
    for (const auto& lv : f32Lanes1) prevStrs.append(lv.formatted);
    const QString xmmHex2 = hexFromFloats({1.5f, 99.0f, 4.0f, 8.5f});
    const QByteArray bytes2 = RegisterCatalog::parseRegisterBytes(xmmHex2, 16);
    const auto f32Lanes2 =
        RegisterCatalog::decodeSimdLanes(bytes2, SimdLaneFormat::Float32, prevStrs, uint64_t{0b0101});
    QVERIFY(!f32Lanes2[0].changed && f32Lanes2[0].maskedActive);
    QVERIFY(f32Lanes2[1].changed && !f32Lanes2[1].maskedActive);
    QVERIFY(!f32Lanes2[2].changed && f32Lanes2[2].maskedActive);
    QVERIFY(!f32Lanes2[3].changed && !f32Lanes2[3].maskedActive);

    // 3. Decoded RFLAGS, MXCSR, AArch64 NZCV/FPCR, and RISC-V fcsr bitfields.
    // RFLAGS: CF (bit 0) + ZF (bit 6) + IF (bit 9) + OF (bit 11)
    const uint64_t rflagsVal = (1ULL << 0) | (1ULL << 6) | (1ULL << 9) | (1ULL << 11);
    const auto rf = RegisterCatalog::decodeRflags(rflagsVal);
    QCOMPARE(rf.size(), 9);
    QVERIFY(rf[0].name == QStringLiteral("CF") && rf[0].active);
    QVERIFY(rf[3].name == QStringLiteral("ZF") && rf[3].active);
    QVERIFY(rf[8].name == QStringLiteral("OF") && rf[8].active);
    QVERIFY(rf[1].name == QStringLiteral("PF") && !rf[1].active);

    // MXCSR: ZE (bit 2) + DAZ (bit 6) + RC=2 (RU, bits 14:13) + FTZ (bit 15)
    const uint64_t mxcsrVal = (1ULL << 2) | (1ULL << 6) | (2ULL << 13) | (1ULL << 15);
    const auto mx = RegisterCatalog::decodeMxcsr(mxcsrVal);
    QCOMPARE(mx.size(), 15);
    QVERIFY(mx[2].name == QStringLiteral("ZE") && mx[2].active);
    QVERIFY(mx[6].name == QStringLiteral("DAZ") && mx[6].active);
    QVERIFY(mx[13].name == QStringLiteral("RC") && mx[13].valueText.contains(QStringLiteral("RU")));
    QVERIFY(mx[14].name == QStringLiteral("FTZ") && mx[14].active);

    QCOMPARE(RegisterCatalog::decodeAArch64Nzcv(1ULL << 30).size(), 4);
    const uint64_t fpcrVal = (1ULL << 19) | (2ULL << 22) | (1ULL << 24) | (1ULL << 25);
    const auto fpcrBits = RegisterCatalog::decodeAArch64Fpcr(fpcrVal);
    QCOMPARE(fpcrBits.size(), 5);
    QVERIFY(fpcrBits[0].name == QStringLiteral("FZ16") && fpcrBits[0].active);
    QVERIFY(fpcrBits[1].name == QStringLiteral("RMode") && fpcrBits[1].valueText.contains(QStringLiteral("RM")));
    QVERIFY(fpcrBits[2].name == QStringLiteral("FZ") && fpcrBits[2].active);
    QVERIFY(fpcrBits[3].name == QStringLiteral("DN") && fpcrBits[3].active);
    QVERIFY(fpcrBits[4].name == QStringLiteral("AHP") && !fpcrBits[4].active);

    const uint64_t fpsrVal = (1ULL << 0) | (1ULL << 1) | (1ULL << 2) | (1ULL << 3) | (1ULL << 4) | (1ULL << 27);
    const auto fpsrBits = RegisterCatalog::decodeStatusRegister(QStringLiteral("fpsr"), fpsrVal, CpuArch::AArch64);
    QCOMPARE(fpsrBits.size(), 7);
    QVERIFY(RegisterCatalog::isStatusBitfieldRegister(QStringLiteral("fpsr")));
    QVERIFY(RegisterCatalog::isStatusBitfieldRegister(QStringLiteral("pstate")));
    QVERIFY(fpsrBits[0].name == QStringLiteral("IOC") && fpsrBits[0].active);
    QVERIFY(fpsrBits[1].name == QStringLiteral("DZC") && fpsrBits[1].active);
    QVERIFY(fpsrBits[2].name == QStringLiteral("OFC") && fpsrBits[2].active);
    QVERIFY(fpsrBits[3].name == QStringLiteral("UFC") && fpsrBits[3].active);
    QVERIFY(fpsrBits[4].name == QStringLiteral("IXC") && fpsrBits[4].active);
    QVERIFY(fpsrBits[5].name == QStringLiteral("IDC") && !fpsrBits[5].active);
    QVERIFY(fpsrBits[6].name == QStringLiteral("QC") && fpsrBits[6].active);

    // AArch64 GDB NEON nested compound value (`b = {u = {...}}`) & `.16b`/`.8h` lane decoding.
    const QString armNeonMi = QStringLiteral(
        "{d = {f = {1.5, 2.5}, u = {0x3ff8000000000000, 0x4004000000000000}}, "
        "b = {u = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, "
        "0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10}}, "
        "q = {u = {0x100f0e0d0c0b0a090807060504030201}}}");
    const QByteArray neonBytes = RegisterCatalog::parseRegisterBytes(armNeonMi, 16);
    QCOMPARE(neonBytes.size(), 16);
    QCOMPARE(static_cast<uint8_t>(neonBytes.at(0)), uint8_t{0x01});
    QCOMPARE(static_cast<uint8_t>(neonBytes.at(15)), uint8_t{0x10});
    QCOMPARE(RegisterCatalog::decodeSimdLanes(neonBytes, SimdLaneFormat::Int8).size(), 16);
    QCOMPARE(RegisterCatalog::decodeSimdLanes(neonBytes, SimdLaneFormat::Int16).size(), 8);
    QCOMPARE(RegisterCatalog::decodeSimdLanes(neonBytes, SimdLaneFormat::Int32).size(), 4);
    QCOMPARE(RegisterCatalog::decodeSimdLanes(neonBytes, SimdLaneFormat::Int64).size(), 2);

    // std::from_chars hex-aware scalar parsing with trailing GDB annotations.
    uint64_t parsedScalar = 0;
    QVERIFY(RegisterCatalog::parseScalarValue(QStringLiteral("0x01000000 [ FZ ]"), &parsedScalar));
    QCOMPARE(parsedScalar, 0x01000000ULL);
    QVERIFY(RegisterCatalog::parseScalarValue(QStringLiteral("0x4005c0 <main>"), &parsedScalar));
    QCOMPARE(parsedScalar, 0x4005c0ULL);

    QCOMPARE(RegisterCatalog::decodeRiscVFcsr((1ULL << 3) | (1ULL << 5)).size(), 6);

    // 4. RegisterView UI integration: dynamic MI update, AVX-512 opmask bit toggle, typed x/FMT + watchpoint menu.
    gridlock::ui::RegisterView rv;
    rv.resize(480, 640);
    const QString namesMi = QStringLiteral(
        "^done,register-names=[\"rax\",\"rip\",\"rflags\",\"mxcsr\",\"zmm0\",\"k1\"]");
    const QString valsMi = QStringLiteral(
        "^done,register-values=["
        "{number=\"0\",value=\"0x00007fff00001000\"},"
        "{number=\"1\",value=\"0x0000000000401200\"},"
        "{number=\"2\",value=\"0x0000000000000246\"},"
        "{number=\"3\",value=\"0x0000000000001f80\"},"
        "{number=\"4\",value=\"%1\"},"
        "{number=\"5\",value=\"0x0005\"}]")
                               .arg(xmmHex1);
    rv.updateFromMiPayloads(namesMi, valsMi, QStringLiteral("^done,changed-registers=[\"0\",\"4\"]"));
    QCOMPARE(rv.detectedArchitecture(), CpuArch::X86_64);
    QVERIFY(rv.registerTree() != nullptr && rv.registerTree()->topLevelItemCount() >= 4);
    QVERIFY(rv.opmaskCombo() != nullptr && rv.opmaskCombo()->count() >= 2);

    // Toggle k1 bit 1 -> 0x0005 ^ 0x0002 = 0x0007 and emits registerEditRequested.
    QSignalSpy editSpy(&rv, &gridlock::ui::RegisterView::registerEditRequested);
    QVERIFY(rv.toggleOpmaskBit(QStringLiteral("k1"), 1));
    QCOMPARE(editSpy.count(), 1);
    QCOMPARE(editSpy.last().at(1).toString(), QStringLiteral("k1"));
    QCOMPARE(editSpy.last().at(2).toString(), QStringLiteral("0x7"));

    // Verify per-lane SIMD step diff highlights survive MI changed-registers, opmask toggle, and format switches (f32 -> i32).
    const QString valsMiStep2 = QStringLiteral(
        "^done,register-values=["
        "{number=\"0\",value=\"0x00007fff00001000\"},"
        "{number=\"1\",value=\"0x0000000000401204\"},"
        "{number=\"2\",value=\"0x0000000000000246\"},"
        "{number=\"3\",value=\"0x0000000000001f80\"},"
        "{number=\"4\",value=\"%1\"},"
        "{number=\"5\",value=\"0x0007\"}]")
                                    .arg(xmmHex2);
    rv.updateFromMiPayloads(namesMi, valsMiStep2, QStringLiteral("^done,changed-registers=[\"1\",\"4\"]"));
    auto isZmm0LaneHighlighted = [&](int laneIdx) -> bool {
      auto* tree = rv.registerTree();
      if (!tree) return false;
      for (int g = 0; g < tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem* grp = tree->topLevelItem(g);
        for (int r = 0; r < grp->childCount(); ++r) {
          QTreeWidgetItem* regItem = grp->child(r);
          if (regItem->text(0) == QLatin1String("zmm0") && laneIdx < regItem->childCount()) {
            return regItem->child(laneIdx)->background(1).style() != Qt::NoBrush;
          }
        }
      }
      return false;
    };
    QVERIFY2(isZmm0LaneHighlighted(1), "Changed SIMD lane 1 must be highlighted after step 2 MI update");
    QVERIFY(!isZmm0LaneHighlighted(0));
    QVERIFY(rv.toggleOpmaskBit(QStringLiteral("k1"), 2));
    QVERIFY2(isZmm0LaneHighlighted(1), "Changed SIMD lane 1 highlight must survive AVX-512 opmask toggle");
    rv.setSimdLaneFormat(SimdLaneFormat::Int32);
    QVERIFY2(isZmm0LaneHighlighted(1), "Changed SIMD lane 1 highlight must survive lane format switch (f32 -> i32)");
    QVERIFY(!isZmm0LaneHighlighted(0));

    // Context menu exposes typed x/FMT memory view and hardware watchpoint shortcuts.
    QSignalSpy typedMemSpy(&rv, &gridlock::ui::RegisterView::openTypedMemoryAtAddressRequested);
    QSignalSpy wpSpy(&rv, &gridlock::ui::RegisterView::setAddressWatchpointRequested);
    std::unique_ptr<QMenu> menu(
        rv.createRegisterContextMenu(QStringLiteral("rax"), 0x00007fff00001000ULL, true));
    QVERIFY(menu != nullptr);
    QAction* float32MemAct = nullptr;
    QAction* readWriteWpAct = nullptr;
    for (QAction* a : menu->actions()) {
      if (QMenu* sub = a->menu()) {
        for (QAction* sa : sub->actions()) {
          if (sa->text().contains(QStringLiteral("x/16fx"))) float32MemAct = sa;
          if (sa->text().contains(QStringLiteral("-break-watch -a"))) readWriteWpAct = sa;
        }
      }
    }
    QVERIFY(float32MemAct != nullptr && readWriteWpAct != nullptr);
    float32MemAct->trigger();
    readWriteWpAct->trigger();
    QCOMPARE(typedMemSpy.count(), 1);
    QCOMPARE(typedMemSpy.last().at(1).toString(), QStringLiteral("x/16fx"));
    QCOMPARE(wpSpy.count(), 1);
    QCOMPARE(wpSpy.last().at(2).toString(), QStringLiteral("readwrite"));

    gridlock::ui::MemView mv;
    QVERIFY(mv.applyExamineFormat(0x00007fff00001000ULL, QStringLiteral("x/16fx")));
    QCOMPARE(mv.activeExamineFormat(), QStringLiteral("x/16fx"));
  }

  void testMpirAdapterCallbackBridgeAndCommMatrixWidget() {
    g_mockMqs = {};
    MpirMessageQueueAdapter adapter;

    // Bridge target memory reads and MPIR symbol lookups.
    const uint64_t kSentinelAddr = 0x555555600000ULL;
    const uint64_t kSentinelWord = 0xCAFEBABE12345678ULL;
    adapter.setDebuggerCallbacks(
        [&](int, uint64_t addr, size_t len) -> QByteArray {
          if (addr == kSentinelAddr && len == sizeof(kSentinelWord)) {
            return QByteArray(reinterpret_cast<const char*>(&kSentinelWord), sizeof(kSentinelWord));
          }
          return {};
        },
        [&](const QString& sym) -> std::optional<uint64_t> {
          if (sym == QLatin1String("MPIR_proctable")) return kSentinelAddr;
          return std::nullopt;
        });

    mqs_basic_entrypoints ep{};
    ep.version_compatibility = &mockMqsVersion;
    ep.setup_basic_callbacks = &mockMqsSetupBasic;
    ep.setup_image = &mockMqsSetupImage;
    ep.image_has_queues = &mockMqsImageHasQueues;
    ep.setup_process = &mockMqsSetupProcess;
    ep.setup_operation_iterator = &mockMqsSetupOpIter;
    ep.next_operation = &mockMqsNextOp;

    QCOMPARE(static_cast<int>(mqs_pending_receives), 0);
    QCOMPARE(static_cast<int>(mqs_unexpected_messages), 1);
    QCOMPARE(static_cast<int>(mqs_pending_sends), 2);
    const MpiQueueSnapshot snap = adapter.collectFromEntrypoints(ep, {0, 1, 2});
    QCOMPARE(g_mockMqs.resolvedSymAddr, kSentinelAddr);
    QCOMPARE(g_mockMqs.fetchedWord, kSentinelWord);
    QVERIFY(g_mockMqs.nullAddrProbeOk);
    QVERIFY(g_mockMqs.missingSymFailed);
    QVERIFY(g_mockMqs.badFetchFailed);
    QCOMPARE(snap.postedReceives.size(), 1);
    QCOMPARE(snap.activeSends.size(), 1);
    QCOMPARE(snap.unexpectedMessages.size(), 1);
    QCOMPARE(snap.postedReceives[0].bufferAddr, 0x7fff10000040ULL);
    QCOMPARE(snap.unexpectedMessages[0].ageOrMatchHint,
             QStringLiteral("Tag 99 unmatched on Rank 2"));

    // Verify mock IMpiQueueProvider hook as well.
    auto mockProv = std::make_shared<MockQueueProvider>();
    mockProv->snap = snap;
    adapter.setMockProvider(mockProv);
    QCOMPARE(adapter.collectSnapshot({0, 1, 2}).unexpectedMessages.size(), 1);

    // Verify 2D Comm Matrix cell aggregation:
    // (0 -> 1) has 1 send + 1 posted recv (matched = 1, unmatched = 0)
    // (0 -> 2) has 1 unexpected (unmatched = 1)
    const CommMatrix mat = MpirMessageQueueAdapter::computeCommMatrix(snap);
    QCOMPARE(mat.rankCount, 3);
    const auto c01 = mat.cellAt(0, 1);
    QCOMPARE(c01.pendingSendCount, 1);
    QCOMPARE(c01.postedRecvCount, 1);
    QCOMPARE(c01.matchedCount, 1);
    QCOMPARE(c01.unmatchedCount, 0);
    const auto c02 = mat.cellAt(0, 2);
    QCOMPARE(c02.unexpectedCount, 1);
    QVERIFY(c02.hasUnmatchedTraffic());

    // Verify MpiMessageQueueWidget MPIR tabs, 2D matrix click-to-filter, and Buffer Addr memory jump.
    gridlock::ui::MpiMessageQueueWidget w;
    w.updateSnapshot(snap);
    QCOMPARE(w.postedReceivesTable()->rowCount(), 1);
    QCOMPARE(w.pendingSendsTable()->rowCount(), 1);
    QCOMPARE(w.unexpectedMessagesTable()->rowCount(), 1);
    QCOMPARE(w.commMatrixTable()->rowCount(), 3);
    QCOMPARE(w.commMatrixTable()->columnCount(), 3);

    // Clicking Buffer Addr column (col 4) emits openMemoryAtAddressRequested(rank, bufferAddr).
    QSignalSpy memSpy(&w, &gridlock::ui::MpiMessageQueueWidget::openMemoryAtAddressRequested);
    emit w.postedReceivesTable()->cellClicked(0, 4);
    QCOMPARE(memSpy.count(), 1);
    QCOMPARE(memSpy.last().at(0).toInt(), 1);
    QCOMPARE(memSpy.last().at(1).toULongLong(), 0x7fff10000040ULL);

    // Clicking matrix cell (0, 2) filters tables to Sender 0 -> Receiver 2 (leaving only unexpected msg).
    emit w.commMatrixTable()->cellClicked(0, 2);
    QCOMPARE(w.filterSenderRank(), 0);
    QCOMPARE(w.filterReceiverRank(), 2);
    QCOMPARE(w.postedReceivesTable()->rowCount(), 0);
    QCOMPARE(w.pendingSendsTable()->rowCount(), 0);
    QCOMPARE(w.unexpectedMessagesTable()->rowCount(), 1);

    w.clearRankPairFilter();
    QCOMPARE(w.postedReceivesTable()->rowCount(), 1);
    QCOMPARE(w.pendingSendsTable()->rowCount(), 1);
  }

  void testMpirUnexpectedActualFieldsProcessHasQueuesAndBoundedStrings() {
    using namespace gridlock::core::mpir;

    struct FakeMpirState {
      int activeRank = -1;
      int commIter = 0;
      int opClass = -1;
      int opIter = 0;
      int processHasQueuesCalls = 0;
    };
    static FakeMpirState g_state;
    g_state = {};

    mqs_basic_entrypoints ep{};
    static const mqs_process_callbacks* g_procCbs = nullptr;
    ep.setup_process = [](mqs_process* proc, const mqs_process_callbacks* cbs) -> int {
      g_procCbs = cbs;
      g_state.activeRank = (cbs && cbs->mqs_get_global_rank_fp) ? cbs->mqs_get_global_rank_fp(proc) : 0;
      return MQS_OK;
    };
    ep.process_has_queues = [](mqs_process* proc, char** msg) -> int {
      ++g_state.processHasQueuesCalls;
      const int r = (g_procCbs && g_procCbs->mqs_get_global_rank_fp) ? g_procCbs->mqs_get_global_rank_fp(proc) : 0;
      if (r == 1) {
        static char kNoQueues[] = "rank 1 has no queues";
        if (msg) *msg = kNoQueues;
        return MQS_FIRST_USER_CODE;
      }
      return MQS_OK;
    };
    ep.setup_communicator_iterator = [](mqs_process*) -> int {
      g_state.commIter = 0;
      return MQS_OK;
    };
    ep.get_communicator = [](mqs_process*, mqs_communicator* comm) -> int {
      if (g_state.commIter > 0) return MQS_END_OF_LIST;
      std::memset(comm->name, 'C', sizeof(comm->name));  // Intentionally non-NUL-terminated 64-byte field.
      return MQS_OK;
    };
    ep.next_communicator = [](mqs_process*) -> int {
      ++g_state.commIter;
      return MQS_END_OF_LIST;
    };
    ep.setup_operation_iterator = [](mqs_process*, int opClass) -> int {
      g_state.opClass = opClass;
      g_state.opIter = 0;
      return MQS_OK;
    };
    ep.next_operation = [](mqs_process*, mqs_pending_operation* op) -> int {
      if (g_state.opClass != static_cast<int>(mqs_unexpected_messages) || g_state.opIter > 0) {
        return MQS_NO_MORE_OPS;
      }
      ++g_state.opIter;
      op->status = mqs_st_pending;
      op->desired_global_rank = 99;
      op->actual_global_rank = 3;
      op->tag_wild = 1;
      op->desired_tag = -1;
      op->actual_tag = 42;
      op->desired_length = 0;
      op->actual_length = 512;
      op->buffer = 0x7fff9000ULL;
      std::memset(op->extra_text[0], 'H', sizeof(op->extra_text[0]));  // Intentionally non-NUL-terminated 64-byte field.
      return MQS_OK;
    };

    MpirMessageQueueAdapter adapter;
    const auto snap = adapter.collectFromEntrypoints(ep, {0, 1});
    QCOMPARE(g_state.processHasQueuesCalls, 2);
    QCOMPARE(snap.unexpectedMessages.size(), 1);
    const auto& u = snap.unexpectedMessages[0];
    QCOMPARE(u.rank, 0);
    QCOMPARE(u.peer, 3);
    QCOMPARE(u.tag, 42);
    QCOMPARE(u.bytes, 512ULL);
    QCOMPARE(u.comm.size(), 64);
    QCOMPARE(u.comm, QString(64, QLatin1Char('C')));
    QCOMPARE(u.ageOrMatchHint.size(), 64);
    QCOMPARE(u.ageOrMatchHint, QString(64, QLatin1Char('H')));
  }
};

QTEST_MAIN(TestRegisterSimdAndMpir)
#include "test_register_simd_and_mpir.moc"
