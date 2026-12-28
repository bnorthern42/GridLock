#include <elf.h>

#include <cstring>

#include <QApplication>
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "core/managers/ConfigManager.hpp"
#include "support/FakeBackendCoordinator.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/mainwindow/DisasmHeaderFormatter.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyCfgBuilder.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"

using gridlock::RankExecutionState;
using gridlock::RankState;
using gridlock::core::ConfigManager;
using gridlock::testing::FakeBackendCoordinator;
using gridlock::ui::CallStackDockWidget;
using gridlock::ui::DisassemblyView;
using gridlock::ui::MainWindow;

namespace {

struct ScopedIsolatedConfig {
  QTemporaryDir cfgDir;

  ScopedIsolatedConfig() {
    QStandardPaths::setTestModeEnabled(true);
    if (cfgDir.isValid()) {
      ConfigManager::setConfigDirectoryOverride(cfgDir.path());
      ConfigManager::instance().loadConfig();
    }
  }

  ~ScopedIsolatedConfig() {
    ConfigManager::setConfigDirectoryOverride(QString());
  }
};

// Builds a minimal valid little-endian ELF64 executable with .shstrtab, .text, .strtab, .symtab.
QString writeMinimalElf64(const QString& dirPath,
                          const QString& fileName,
                          uint16_t eMachine,
                          uint64_t textVaddr,
                          const QByteArray& textBytes,
                          const QByteArray& funcSymName) {
  QByteArray shstrtab;
  shstrtab.append('\0');
  const uint32_t shTextName = static_cast<uint32_t>(shstrtab.size());
  shstrtab.append(".text", 6);
  const uint32_t shStrtabName = static_cast<uint32_t>(shstrtab.size());
  shstrtab.append(".strtab", 8);
  const uint32_t shSymtabName = static_cast<uint32_t>(shstrtab.size());
  shstrtab.append(".symtab", 8);
  const uint32_t shShstrtabName = static_cast<uint32_t>(shstrtab.size());
  shstrtab.append(".shstrtab", 10);

  QByteArray strtab;
  strtab.append('\0');
  const uint32_t fnNameOff = static_cast<uint32_t>(strtab.size());
  strtab.append(funcSymName);
  strtab.append('\0');

  Elf64_Sym syms[2];
  std::memset(syms, 0, sizeof(syms));
  syms[1].st_name = fnNameOff;
  syms[1].st_info = ELF64_ST_INFO(STB_GLOBAL, STT_FUNC);
  syms[1].st_shndx = 1;  // .text
  syms[1].st_value = textVaddr;
  syms[1].st_size = static_cast<uint64_t>(textBytes.size());

  QByteArray img;
  img.resize(sizeof(Elf64_Ehdr));
  std::memset(img.data(), 0, sizeof(Elf64_Ehdr));

  auto align8 = [&img]() {
    while ((img.size() % 8) != 0) img.append('\0');
  };

  align8();
  const uint64_t textOff = static_cast<uint64_t>(img.size());
  img.append(textBytes);

  align8();
  const uint64_t strtabOff = static_cast<uint64_t>(img.size());
  img.append(strtab);

  align8();
  const uint64_t symtabOff = static_cast<uint64_t>(img.size());
  img.append(reinterpret_cast<const char*>(syms), sizeof(syms));

  align8();
  const uint64_t shstrtabOff = static_cast<uint64_t>(img.size());
  img.append(shstrtab);

  align8();
  const uint64_t shOff = static_cast<uint64_t>(img.size());

  Elf64_Shdr shdrs[5];
  std::memset(shdrs, 0, sizeof(shdrs));
  // [1] .text
  shdrs[1].sh_name = shTextName;
  shdrs[1].sh_type = SHT_PROGBITS;
  shdrs[1].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
  shdrs[1].sh_addr = textVaddr;
  shdrs[1].sh_offset = textOff;
  shdrs[1].sh_size = static_cast<uint64_t>(textBytes.size());
  shdrs[1].sh_addralign = 16;
  // [2] .strtab
  shdrs[2].sh_name = shStrtabName;
  shdrs[2].sh_type = SHT_STRTAB;
  shdrs[2].sh_offset = strtabOff;
  shdrs[2].sh_size = static_cast<uint64_t>(strtab.size());
  shdrs[2].sh_addralign = 1;
  // [3] .symtab
  shdrs[3].sh_name = shSymtabName;
  shdrs[3].sh_type = SHT_SYMTAB;
  shdrs[3].sh_offset = symtabOff;
  shdrs[3].sh_size = sizeof(syms);
  shdrs[3].sh_link = 2;  // .strtab
  shdrs[3].sh_info = 1;  // first non-local symbol index
  shdrs[3].sh_addralign = 8;
  shdrs[3].sh_entsize = sizeof(Elf64_Sym);
  // [4] .shstrtab
  shdrs[4].sh_name = shShstrtabName;
  shdrs[4].sh_type = SHT_STRTAB;
  shdrs[4].sh_offset = shstrtabOff;
  shdrs[4].sh_size = static_cast<uint64_t>(shstrtab.size());
  shdrs[4].sh_addralign = 1;

  img.append(reinterpret_cast<const char*>(shdrs), sizeof(shdrs));

  Elf64_Ehdr ehdr;
  std::memset(&ehdr, 0, sizeof(ehdr));
  ehdr.e_ident[EI_MAG0] = ELFMAG0;
  ehdr.e_ident[EI_MAG1] = ELFMAG1;
  ehdr.e_ident[EI_MAG2] = ELFMAG2;
  ehdr.e_ident[EI_MAG3] = ELFMAG3;
  ehdr.e_ident[EI_CLASS] = ELFCLASS64;
  ehdr.e_ident[EI_DATA] = ELFDATA2LSB;
  ehdr.e_ident[EI_VERSION] = EV_CURRENT;
  ehdr.e_type = ET_EXEC;
  ehdr.e_machine = eMachine;
  ehdr.e_version = EV_CURRENT;
  ehdr.e_entry = textVaddr;
  ehdr.e_shoff = shOff;
  ehdr.e_ehsize = sizeof(Elf64_Ehdr);
  ehdr.e_shentsize = sizeof(Elf64_Shdr);
  ehdr.e_shnum = 5;
  ehdr.e_shstrndx = 4;
  std::memcpy(img.data(), &ehdr, sizeof(ehdr));

  const QString outPath = dirPath + QLatin1Char('/') + fileName;
  QFile f(outPath);
  if (f.open(QIODevice::WriteOnly)) {
    f.write(img);
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    f.close();
  }
  return outPath;
}

class TestDisasmHeaderArchAndSymbol : public QObject {
  Q_OBJECT

 private slots:
  void testPureHeaderFormatterAndPercentSafety();
  void testIdleHeaderDoesNotHardcodeX86OrSymMain();
  void testElfBinaryArchSwitchAndStaticSeekSymbol();
  void testPausedSessionDynamicArchFrameSwitchAndPercentSafety();
  void testCfgObjdumpBranchTargetsAndDecompilerBinaryPerspective();
};

void TestDisasmHeaderArchAndSymbol::testPureHeaderFormatterAndPercentSafety() {
  using gridlock::core::hpc::CpuArch;
  using gridlock::ui::DisasmContextHeaderInputs;
  using gridlock::ui::formatDisasmContextHeader;
  using gridlock::ui::sanitizeDisasmSymbolName;

  // Idle / unknown arch must never hardcode x86_64 or sym.main.
  {
    DisasmContextHeaderInputs in;
    in.arch = CpuArch::Unknown;
    in.debugSessionActive = false;
    in.rank = 0;
    in.pcOrSeek = QStringLiteral("0x00000000");
    in.targetState = QStringLiteral("IDLE");
    const QString txt = formatDisasmContextHeader(in);
    QVERIFY(txt.contains(QStringLiteral("ARCH: --")));
    QVERIFY(!txt.contains(QStringLiteral("x86_64")));
    QVERIFY(!txt.contains(QStringLiteral("sym.main")));
  }

  // AArch64 paused in worker_step at 0x401200.
  {
    DisasmContextHeaderInputs in;
    in.arch = CpuArch::AArch64;
    in.debugSessionActive = true;
    in.rank = 0;
    in.pcOrSeek = QStringLiteral("0x401200");
    in.symbolName = QStringLiteral("sym.sym.worker_step");
    in.targetState = QStringLiteral("STOPPED");
    const QString txt = formatDisasmContextHeader(in);
    QVERIFY(txt.contains(QStringLiteral("ARCH: aarch64")));
    QVERIFY(txt.contains(QStringLiteral("worker_step @ 0x401200")));
    QVERIFY(!txt.contains(QStringLiteral("sym.sym.")));
    QVERIFY(!txt.contains(QStringLiteral("x86_64")));
    QVERIFY(!txt.contains(QStringLiteral("sym.main")));
  }

  // Symbol containing %1 / operator% must not be corrupted by QString::arg().
  {
    DisasmContextHeaderInputs in;
    in.arch = CpuArch::X86_64;
    in.debugSessionActive = true;
    in.rank = 1;
    in.pcOrSeek = QStringLiteral("0x401100");
    in.symbolName = QStringLiteral("BigInt::operator%(int)%1");
    in.targetState = QStringLiteral("STOPPED");
    const QString txt = formatDisasmContextHeader(in);
    QVERIFY(txt.contains(QStringLiteral("BigInt::operator%(int)%1 @ 0x401100")));
    QVERIFY(txt.contains(QStringLiteral("RANK 1 [WORKER]")));
  }

  // Stripped / ?? symbol falls back honestly without sym.main or sym.??.
  QVERIFY(sanitizeDisasmSymbolName(QStringLiteral("??")).isEmpty());
  QVERIFY(sanitizeDisasmSymbolName(QStringLiteral("sym.??")).isEmpty());
  {
    DisasmContextHeaderInputs in;
    in.arch = CpuArch::RiscV64;
    in.debugSessionActive = true;
    in.rank = 0;
    in.pcOrSeek = QStringLiteral("0x10400");
    in.symbolName = QStringLiteral("??");
    in.targetState = QStringLiteral("STOPPED");
    const QString txt = formatDisasmContextHeader(in);
    QVERIFY(txt.contains(QStringLiteral("ARCH: riscv64")));
    QVERIFY(txt.contains(QStringLiteral("<unknown> @ 0x10400")));
    QVERIFY(!txt.contains(QStringLiteral("sym.main")));
    QVERIFY(!txt.contains(QStringLiteral("sym.??")));
  }
}

void TestDisasmHeaderArchAndSymbol::testIdleHeaderDoesNotHardcodeX86OrSymMain() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid());

  MainWindow mw;
  QApplication::processEvents();
  auto* telemetry = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
  QVERIFY(telemetry != nullptr);
  const QString txt = telemetry->text();
  QVERIFY2(txt.contains(QStringLiteral("ARCH: --")), qPrintable(txt));
  QVERIFY2(!txt.contains(QStringLiteral("ARCH: x86_64")), qPrintable(txt));
  QVERIFY2(!txt.contains(QStringLiteral("sym.main")), qPrintable(txt));
}

void TestDisasmHeaderArchAndSymbol::testElfBinaryArchSwitchAndStaticSeekSymbol() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid());
  QTemporaryDir binDir;
  QVERIFY(binDir.isValid());

  const QByteArray x86Code("\x55\x48\x89\xe5\x31\xc0\x5d\xc3", 8);
  const QByteArray arm64Code("\x00\x00\x80\xd2\xc0\x03\x5f\xd6", 8);
  const QString x86Path = writeMinimalElf64(binDir.path(), QStringLiteral("x86_demo"),
                                            EM_X86_64, 0x401000ULL, x86Code, "worker_step");
  const QString arm64Path = writeMinimalElf64(binDir.path(), QStringLiteral("arm64_demo"),
                                              EM_AARCH64, 0x401200ULL, arm64Code, "aarch64_kernel");

  MainWindow mw;
  auto* telemetry = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
  QVERIFY(telemetry != nullptr);

  QVERIFY(mw.loadBinaryTarget(x86Path));
  QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("0x00401000")));
  QApplication::processEvents();
  {
    const QString txt = telemetry->text();
    QVERIFY2(txt.contains(QStringLiteral("ARCH: x86_64")), qPrintable(txt));
    QVERIFY2(txt.contains(QStringLiteral("worker_step")), qPrintable(txt));
    QVERIFY2(!txt.contains(QStringLiteral("sym.main")), qPrintable(txt));
  }

  // Switching to an AArch64 ELF binary must update ARCH and static symbol immediately.
  QVERIFY(mw.loadBinaryTarget(arm64Path));
  QVERIFY(mw.seekToAddressOrExpression(QStringLiteral("0x00401200")));
  QApplication::processEvents();
  {
    const QString txt = telemetry->text();
    QVERIFY2(txt.contains(QStringLiteral("ARCH: aarch64")), qPrintable(txt));
    QVERIFY2(!txt.contains(QStringLiteral("ARCH: x86_64")), qPrintable(txt));
    QVERIFY2(txt.contains(QStringLiteral("aarch64_kernel")), qPrintable(txt));
    QVERIFY2(!txt.contains(QStringLiteral("sym.main")), qPrintable(txt));
  }
}

void TestDisasmHeaderArchAndSymbol::testPausedSessionDynamicArchFrameSwitchAndPercentSafety() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid());
  QTemporaryDir binDir;
  QVERIFY(binDir.isValid());

  const QByteArray arm64Code("\x00\x00\x80\xd2\xc0\x03\x5f\xd6", 8);
  const QString arm64Path = writeMinimalElf64(binDir.path(), QStringLiteral("arm64_live"),
                                              EM_AARCH64, 0x401200ULL, arm64Code, "worker_step");

  MainWindow mw;
  QVERIFY(mw.loadBinaryTarget(arm64Path));

  auto* telemetry = mw.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
  QVERIFY(telemetry != nullptr);

  // While idle (no active debug session), StepI/NextI must remain safely disabled.
  mw.setWorkspacePerspective(QStringLiteral("Binary"));
  QApplication::processEvents();
  auto* stepiBtn = mw.findChild<QPushButton*>(QStringLiteral("disasmStepiBtn"));
  auto* nextiBtn = mw.findChild<QPushButton*>(QStringLiteral("disasmNextiBtn"));
  QVERIFY(stepiBtn != nullptr && nextiBtn != nullptr);
  QVERIFY(!stepiBtn->isEnabled());
  QVERIFY(!nextiBtn->isEnabled());

  // Attach active fake coordinator -> session active, StepI/NextI enabled.
  FakeBackendCoordinator fakeCoord(1);
  mw.setCoordinator(&fakeCoord);
  QApplication::processEvents();

  // Drive live stopped rank state via coordinator + stack frames.
  RankState st;
  st.rankId = 0;
  st.setExecutionState(RankExecutionState::Stopped);
  st.currentFunction = QStringLiteral("worker_step");
  st.registers[16] = QStringLiteral("0x401200");
  fakeCoord.setRankState(0, st);
  mw.onRankStateChanged(0, st);

  auto makeFrame = [](int lvl, quint64 addr, const QString& fn) {
    StackFrameEntry f;
    f.level = lvl;
    f.frameId = lvl;
    f.address = addr;
    f.function = fn;
    return f;
  };
  QVector<StackFrameEntry> frames;
  frames.append(makeFrame(0, 0x401200ULL, QStringLiteral("worker_step")));
  frames.append(makeFrame(1, 0x401180ULL, QStringLiteral("bar")));
  frames.append(makeFrame(2, 0x401100ULL, QStringLiteral("operator%")));
  frames.append(makeFrame(3, 0x401080ULL, QStringLiteral("??")));
  emit fakeCoord.stackTraceUpdated(0, frames);
  QApplication::processEvents();

  // Verify AArch64 + worker_step (never hardcoded x86_64 or sym.main).
  {
    const QString txt = telemetry->text();
    QVERIFY2(txt.contains(QStringLiteral("ARCH: aarch64")), qPrintable(txt));
    QVERIFY2(!txt.contains(QStringLiteral("ARCH: x86_64")), qPrintable(txt));
    QVERIFY2(txt.contains(QStringLiteral("worker_step")), qPrintable(txt));
    QVERIFY2(!txt.contains(QStringLiteral("sym.main")), qPrintable(txt));
  }

  // Switch selected frame in CallStackDockWidget to bar, operator%, and stripped ??.
  auto* callStack = mw.findChild<CallStackDockWidget*>();
  QVERIFY(callStack != nullptr);

  emit callStack->frameActivated(1, 1, QString(), 0, 0x401180ULL);
  QApplication::processEvents();
  QVERIFY2(telemetry->text().contains(QStringLiteral("bar")), qPrintable(telemetry->text()));
  QVERIFY2(telemetry->text().contains(QStringLiteral("0x401180")), qPrintable(telemetry->text()));

  emit callStack->frameActivated(1, 2, QString(), 0, 0x401100ULL);
  QApplication::processEvents();
  QVERIFY2(telemetry->text().contains(QStringLiteral("operator%")), qPrintable(telemetry->text()));
  QVERIFY2(telemetry->text().contains(QStringLiteral("0x401100")), qPrintable(telemetry->text()));

  emit callStack->frameActivated(1, 3, QString(), 0, 0x401080ULL);
  QApplication::processEvents();
  QVERIFY2(!telemetry->text().contains(QStringLiteral("sym.main")), qPrintable(telemetry->text()));
  QVERIFY2(!telemetry->text().contains(QStringLiteral("sym.??")), qPrintable(telemetry->text()));
  QVERIFY2(telemetry->text().contains(QStringLiteral("0x401080")), qPrintable(telemetry->text()));
}

void TestDisasmHeaderArchAndSymbol::testCfgObjdumpBranchTargetsAndDecompilerBinaryPerspective() {
  ScopedIsolatedConfig env;
  QVERIFY(env.cfgDir.isValid());

  // Verify objdump-style branch operands with <main+0x49> resolve target 0x0040054c, not 0x49.
  const QString sampleAsm = QStringLiteral(
      "0x00400503 <main+0>: push rbp\n"
      "0x00400504 <main+1>: mov rbp, rsp\n"
      "0x0040053e <main+59>: cmp qword ptr [rbp-0x58], 0x0\n"
      "0x00400543 <main+64>: je 0x0040054c <main+0x49>\n"
      "0x00400545 <main+66>: mov eax, 0x1\n"
      "0x0040054c <main+73>: mov eax, 0x0\n"
      "0x00400551 <main+78>: pop rbp\n"
      "0x00400552 <main+79>: ret\n");

  const auto cfg = gridlock::ui::buildDisassemblyCfg(sampleAsm, QString());
  QVERIFY(cfg.hasInstructions);
  QVERIFY2(!cfg.branchArcs.isEmpty(), "Expected CFG branch edge for je 0x0040054c <main+0x49>");
  QCOMPARE(cfg.branchArcs.first().toAddr, 0x0040054cULL);

  MainWindow mw;
  mw.resize(1400, 900);
  mw.setWorkspacePerspective(QStringLiteral("Binary"));
  QApplication::processEvents();

  auto* dv = mw.findChild<DisassemblyView*>();
  QVERIFY(dv != nullptr);
  dv->updateDisassembly(sampleAsm);
  QApplication::processEvents();

  auto* decompEdit = dv->findChild<QPlainTextEdit*>(QStringLiteral("cutterDecompilerView"));
  QVERIFY(decompEdit != nullptr);
  const QString decompText = decompEdit->toPlainText();
  QVERIFY2(dv->isDecompilerVisible(), "Decompiler pane must be visible in BINARY perspective");
  QVERIFY2(!decompText.isEmpty(), "Decompiler text must not be empty");
  QVERIFY2(decompText.contains(QStringLiteral("goto loc_0x0040054c;")), qPrintable(decompText));
  QVERIFY2(!decompText.contains(QStringLiteral("goto loc_0x00000049;")), qPrintable(decompText));
  QVERIFY2(decompText.contains(QStringLiteral("return")), qPrintable(decompText));
  QVERIFY(!decompEdit->accessibleName().isEmpty());

  // Also verify AArch64 cbz/tbz branch target ignores trailing <sym+0x14> offset.
  const QString arm64Asm = QStringLiteral(
      "0x00401200 <worker_step+0>: cbz x0, 0x0040120c <worker_step+0xc>\n"
      "0x00401204 <worker_step+4>: mov x0, #0x1\n"
      "0x00401208 <worker_step+8>: ret\n"
      "0x0040120c <worker_step+12>: mov x0, #0x0\n"
      "0x00401210 <worker_step+16>: ret\n");
  const auto armCfg = gridlock::ui::buildDisassemblyCfg(arm64Asm, QString());
  QVERIFY(armCfg.hasInstructions);
  QVERIFY(!armCfg.branchArcs.isEmpty());
  QCOMPARE(armCfg.branchArcs.first().toAddr, 0x0040120cULL);
}

}  // namespace

QTEST_MAIN(TestDisasmHeaderArchAndSymbol)
#include "test_disasm_header_arch_and_symbol.moc"
