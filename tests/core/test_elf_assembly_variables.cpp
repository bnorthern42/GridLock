/**
 * @file test_elf_assembly_variables.cpp
 * @brief Unit and offscreen Qt6 UI tests for `ElfBinaryInspector` data-symbol filtering and
 *        address symbolization, `AssemblyVariableProvider` caching and 128-symbol capping,
 *        and `VariablesDockWidget` synthetic register/ELF/stack inspection groups.
 */

#include "core/binary/ElfBinaryInspector.hpp"
#include "core/models/AssemblyVariableProvider.hpp"
#include "ui/docks/VariablesDockWidget.hpp"

#include <elf.h>
#include <QAction>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QSignalSpy>
#include <QSortFilterProxyModel>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest/QtTest>

#include <cstring>
#include <memory>

namespace {
using namespace gridlock::core;
using namespace gridlock::core::hpc;
}  // namespace

class TestElfAssemblyVariables : public QObject {
  Q_OBJECT

 private slots:
  void testElfDataSymbolsCachingAndAssemblyVariableProvider() {
    struct SymDef {
      QByteArray name;
      uint16_t shndx;
      uint64_t addr;
      uint64_t size;
      uint8_t bind;
      uint8_t type;
    };
    auto buildSyntheticElf64 = [](uint16_t eMachine, const QByteArray& dataBytes,
                                  const QVector<SymDef>& extraSyms) -> QByteArray {
      // Sections: 0=NULL, 1=.text, 2=.plt, 3=.got, 4=.data, 5=.symtab, 6=.strtab, 7=.shstrtab
      QByteArray shstrtab;
      shstrtab.append('\0');
      auto addShStr = [&](const char* s) -> uint32_t {
        const uint32_t off = static_cast<uint32_t>(shstrtab.size());
        shstrtab.append(s);
        shstrtab.append('\0');
        return off;
      };
      const uint32_t shTextName = addShStr(".text");
      const uint32_t shPltName = addShStr(".plt");
      const uint32_t shGotName = addShStr(".got");
      const uint32_t shDataName = addShStr(".data");
      const uint32_t shSymName = addShStr(".symtab");
      const uint32_t shStrName = addShStr(".strtab");
      const uint32_t shShStrName = addShStr(".shstrtab");

      QByteArray strtab;
      strtab.append('\0');
      QVector<Elf64_Sym> syms;
      Elf64_Sym nullSym{};
      syms.append(nullSym);
      for (const auto& sd : extraSyms) {
        Elf64_Sym s{};
        s.st_name = static_cast<uint32_t>(strtab.size());
        strtab.append(sd.name);
        strtab.append('\0');
        s.st_info = ELF64_ST_INFO(sd.bind, sd.type);
        s.st_shndx = sd.shndx;
        s.st_value = sd.addr;
        s.st_size = sd.size;
        syms.append(s);
      }

      QByteArray img;
      img.resize(static_cast<int>(sizeof(Elf64_Ehdr)));
      img.fill('\0');

      auto appendBlob = [&](const QByteArray& blob) -> uint64_t {
        while ((img.size() % 8) != 0) img.append('\0');
        const uint64_t off = static_cast<uint64_t>(img.size());
        img.append(blob);
        return off;
      };

      const QByteArray textBlob(64, '\x90');
      const QByteArray pltBlob(16, '\x90');
      const QByteArray gotBlob(16, '\x00');
      const uint64_t textOff = appendBlob(textBlob);
      const uint64_t pltOff = appendBlob(pltBlob);
      const uint64_t gotOff = appendBlob(gotBlob);
      const uint64_t dataOff = appendBlob(dataBytes);
      QByteArray symBlob(reinterpret_cast<const char*>(syms.constData()),
                         static_cast<int>(syms.size() * sizeof(Elf64_Sym)));
      const uint64_t symOff = appendBlob(symBlob);
      const uint64_t strOff = appendBlob(strtab);
      const uint64_t shstrOff = appendBlob(shstrtab);

      while ((img.size() % 8) != 0) img.append('\0');
      const uint64_t shoff = static_cast<uint64_t>(img.size());

      Elf64_Shdr shdrs[8]{};
      shdrs[1].sh_name = shTextName;
      shdrs[1].sh_type = SHT_PROGBITS;
      shdrs[1].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
      shdrs[1].sh_addr = 0x401000ULL;
      shdrs[1].sh_offset = textOff;
      shdrs[1].sh_size = static_cast<uint64_t>(textBlob.size());

      shdrs[2].sh_name = shPltName;
      shdrs[2].sh_type = SHT_PROGBITS;
      shdrs[2].sh_flags = SHF_ALLOC | SHF_EXECINSTR;
      shdrs[2].sh_addr = 0x402000ULL;
      shdrs[2].sh_offset = pltOff;
      shdrs[2].sh_size = static_cast<uint64_t>(pltBlob.size());

      shdrs[3].sh_name = shGotName;
      shdrs[3].sh_type = SHT_PROGBITS;
      shdrs[3].sh_flags = SHF_ALLOC | SHF_WRITE;
      shdrs[3].sh_addr = 0x403000ULL;
      shdrs[3].sh_offset = gotOff;
      shdrs[3].sh_size = static_cast<uint64_t>(gotBlob.size());

      shdrs[4].sh_name = shDataName;
      shdrs[4].sh_type = SHT_PROGBITS;
      shdrs[4].sh_flags = SHF_ALLOC | SHF_WRITE;
      shdrs[4].sh_addr = 0x404000ULL;
      shdrs[4].sh_offset = dataOff;
      shdrs[4].sh_size = static_cast<uint64_t>(dataBytes.size());

      shdrs[5].sh_name = shSymName;
      shdrs[5].sh_type = SHT_SYMTAB;
      shdrs[5].sh_offset = symOff;
      shdrs[5].sh_size = static_cast<uint64_t>(symBlob.size());
      shdrs[5].sh_link = 6;
      shdrs[5].sh_entsize = sizeof(Elf64_Sym);

      shdrs[6].sh_name = shStrName;
      shdrs[6].sh_type = SHT_STRTAB;
      shdrs[6].sh_offset = strOff;
      shdrs[6].sh_size = static_cast<uint64_t>(strtab.size());

      shdrs[7].sh_name = shShStrName;
      shdrs[7].sh_type = SHT_STRTAB;
      shdrs[7].sh_offset = shstrOff;
      shdrs[7].sh_size = static_cast<uint64_t>(shstrtab.size());

      img.append(reinterpret_cast<const char*>(shdrs), static_cast<int>(sizeof(shdrs)));

      auto* ehdr = reinterpret_cast<Elf64_Ehdr*>(img.data());
      ehdr->e_ident[EI_MAG0] = ELFMAG0;
      ehdr->e_ident[EI_MAG1] = ELFMAG1;
      ehdr->e_ident[EI_MAG2] = ELFMAG2;
      ehdr->e_ident[EI_MAG3] = ELFMAG3;
      ehdr->e_ident[EI_CLASS] = ELFCLASS64;
      ehdr->e_ident[EI_DATA] = ELFDATA2LSB;
      ehdr->e_ident[EI_VERSION] = EV_CURRENT;
      ehdr->e_type = ET_EXEC;
      ehdr->e_machine = eMachine;
      ehdr->e_version = EV_CURRENT;
      ehdr->e_entry = 0x401000ULL;
      ehdr->e_shoff = shoff;
      ehdr->e_ehsize = sizeof(Elf64_Ehdr);
      ehdr->e_shentsize = sizeof(Elf64_Shdr);
      ehdr->e_shnum = 8;
      ehdr->e_shstrndx = 7;
      return img;
    };

    QByteArray dataBlob(32, '\0');
    const uint64_t counterVal = 0x1122334455667788ULL;
    const uint32_t flagsVal = 42U;
    const uint64_t asmTableVal = 0xdeadbeefcafebabeULL;
    std::memcpy(dataBlob.data() + 0, &counterVal, 8);
    std::memcpy(dataBlob.data() + 8, &flagsVal, 4);
    std::memcpy(dataBlob.data() + 16, &asmTableVal, 8);

    const QVector<SymDef> syms = {
        {"kernel_entry", 1, 0x401000ULL, 0x40, STB_GLOBAL, STT_FUNC},
        {"plt_stub", 2, 0x402000ULL, 8, STB_GLOBAL, STT_OBJECT},
        {"got_slot", 3, 0x403000ULL, 8, STB_GLOBAL, STT_OBJECT},
        {"g_counter", 4, 0x404000ULL, 8, STB_GLOBAL, STT_OBJECT},
        {"g_flags", 4, 0x404008ULL, 4, STB_LOCAL, STT_OBJECT},
        {"asm_table", 4, 0x404010ULL, 0, STB_GLOBAL, STT_NOTYPE},
        {"__dso_handle", 4, 0x404018ULL, 8, STB_LOCAL, STT_OBJECT},
        {"_edata", 4, 0x404020ULL, 0, STB_GLOBAL, STT_NOTYPE},
    };

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString binPath = tmpDir.filePath(QStringLiteral("asm_test.elf"));
    {
      QFile f(binPath);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write(buildSyntheticElf64(EM_X86_64, dataBlob, syms));
    }

    ElfBinaryInspector inspector;
    QVERIFY(inspector.loadFile(binPath));
    QVERIFY(inspector.binaryMtimeMs() > 0);

    // 1. Verify ELF data symbol filtering & address symbolization.
    QStringList dataNames;
    for (const auto& ds : inspector.dataSymbols()) dataNames.append(ds.name);
    QVERIFY(dataNames.contains(QStringLiteral("g_counter")));
    QVERIFY(dataNames.contains(QStringLiteral("g_flags")));
    QVERIFY(dataNames.contains(QStringLiteral("asm_table")));
    QVERIFY(!dataNames.contains(QStringLiteral("kernel_entry")));
    QVERIFY(!dataNames.contains(QStringLiteral("plt_stub")));
    QVERIFY(!dataNames.contains(QStringLiteral("got_slot")));
    QVERIFY(!dataNames.contains(QStringLiteral("__dso_handle")));
    QVERIFY(!dataNames.contains(QStringLiteral("_edata")));

    QCOMPARE(inspector.symbolizeAddress(0x401018ULL), QStringLiteral("kernel_entry+0x18"));
    QCOMPARE(inspector.symbolizeAddress(0x404000ULL), QStringLiteral("g_counter"));

    // 2. Verify (path, mtimeMs) caching + bounded 128-symbol cap note.
    gridlock::models::AssemblyVariableProvider provider;
    int totalCount = 0;
    QCOMPARE(provider.cachedDataSymbols(&inspector, &totalCount).size(), 3);
    QCOMPARE(provider.cacheMisses(), 1);
    QCOMPARE(provider.cacheHits(), 0);
    QCOMPARE(provider.cachedDataSymbols(&inspector, &totalCount).size(), 3);
    QCOMPARE(provider.cacheMisses(), 1);
    QCOMPARE(provider.cacheHits(), 1);

    QVector<SymDef> manySyms;
    manySyms.reserve(140);
    for (int i = 0; i < 140; ++i) {
      manySyms.append({QByteArray("sym_") + QByteArray::number(i), 4, 0x404000ULL + static_cast<uint64_t>(i * 8),
                       8, STB_GLOBAL, STT_OBJECT});
    }
    ElfBinaryInspector largeInspector;
    QVERIFY(largeInspector.loadFromData(buildSyntheticElf64(EM_X86_64, QByteArray(140 * 8, '\0'), manySyms)));
    gridlock::models::AssemblyInspectionContext capCtx;
    capCtx.elfInspector = &largeInspector;
    capCtx.arch = CpuArch::X86_64;
    auto capRoot = provider.buildSyntheticRoot(capCtx, nullptr);
    QVERIFY(capRoot != nullptr);
    QCOMPARE(static_cast<int>(capRoot->children.size()), 1);
    const auto& elfGroup = capRoot->children[0];
    QCOMPARE(elfGroup->name, QStringLiteral("ELF Symbols"));
    QCOMPARE(static_cast<int>(elfGroup->children.size()),
             gridlock::models::AssemblyVariableProvider::kMaxDisplayedElfDataSymbols + 1);
    QVERIFY(elfGroup->children.back()->name.contains(QStringLiteral("12 more symbols")));

    // 3. Verify VariablesDockWidget synthetic group population, C/C++ cleanliness, delta highlight,
    //    double-click promotion, and context menu actions.
    gridlock::VariablesDockWidget dock;
    dock.setElfInspector(&inspector);
    const uint64_t spBase = 0x7fffffffe000ULL;
    QByteArray stackMem(64, '\0');
    const uint64_t slot0 = 0x401018ULL;  // kernel_entry+0x18
    const uint64_t slot1 = 0x404000ULL;  // g_counter
    const uint64_t slot2 = 0x1234ULL;
    std::memcpy(stackMem.data() + 0, &slot0, 8);
    std::memcpy(stackMem.data() + 8, &slot1, 8);
    std::memcpy(stackMem.data() + 16, &slot2, 8);
    dock.setMemoryReader([&](int, uint64_t addr, int len) -> QByteArray {
      if (addr == spBase && len <= stackMem.size()) return stackMem.left(len);
      return inspector.readVirtualMemory(addr, static_cast<size_t>(len));
    });

    const QList<std::pair<QString, QString>> regs1 = {
        {QStringLiteral("rax"), QStringLiteral("0xffffffffffffffff")},
        {QStringLiteral("rbx"), QStringLiteral("0x0000000000000007")},
        {QStringLiteral("rsp"), QStringLiteral("0x00007fffffffe000")},
        {QStringLiteral("rip"), QStringLiteral("0x0000000000401000")},
        {QStringLiteral("eflags"), QStringLiteral("0x246")},
    };

    auto* model = dock.variableModel();
    auto* tree = dock.findChild<QTreeView*>();
    QVERIFY(model && tree);
    auto* proxy = qobject_cast<QSortFilterProxyModel*>(tree->model());
    QVERIFY(proxy != nullptr);

    // Case A: Standard C/C++ frame WITH DWARF locals -> NO synthetic clutter!
    QJsonArray cppLocals;
    cppLocals.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("zeta_var")},
                                 {QStringLiteral("value"), QStringLiteral("10")},
                                 {QStringLiteral("type"), QStringLiteral("int")}});
    dock.updateAssemblyInspectionContext(0, false, CpuArch::X86_64, regs1);
    QVERIFY(dock.applyLocalsForRank(0, cppLocals));
    QVERIFY(!model->hasAssemblyInspectionGroup());
    QCOMPARE(model->rowCount(), 1);

    // Case B: Frame where DWARF locals return 0 entries -> synthetic group auto-populates!
    QVERIFY(dock.applyLocalsForRank(0, QJsonArray{}));
    QVERIFY(model->hasAssemblyInspectionGroup());
    const QModelIndex synthRootIdx = model->assemblyInspectionRootIndex();
    QVERIFY(synthRootIdx.isValid());
    QCOMPARE(model->data(synthRootIdx, Qt::DisplayRole).toString(),
             QStringLiteral("[Registers & ELF Symbols]"));
    QCOMPARE(model->rowCount(synthRootIdx), 3);  // Registers, ELF Symbols, Stack [$rsp]

    const QModelIndex regsIdx = model->index(0, 0, synthRootIdx);
    const QModelIndex elfIdx = model->index(1, 0, synthRootIdx);
    const QModelIndex stackIdx = model->index(2, 0, synthRootIdx);
    QCOMPARE(model->data(regsIdx, Qt::DisplayRole).toString(), QStringLiteral("Registers"));
    QCOMPARE(model->data(elfIdx, Qt::DisplayRole).toString(), QStringLiteral("ELF Symbols"));
    QCOMPARE(model->data(stackIdx, Qt::DisplayRole).toString(), QStringLiteral("Stack [$rsp]"));

    // Verify signed/unsigned decimal formatting on rax (-1 / 18446744073709551615u).
    const QModelIndex raxIdx = model->index(0, 0, regsIdx);
    QCOMPARE(model->data(raxIdx, Qt::DisplayRole).toString(), QStringLiteral("rax"));
    const QString raxVal = model->data(raxIdx.siblingAtColumn(1), Qt::DisplayRole).toString();
    QVERIFY2(raxVal.contains(QStringLiteral("0xffffffffffffffff")) && raxVal.contains(QStringLiteral("-1")),
             qPrintable(raxVal));

    // Verify ELF symbol address, byte size, and memory word preview.
    const QModelIndex gCounterIdx = model->index(0, 0, elfIdx);
    QCOMPARE(model->data(gCounterIdx, Qt::DisplayRole).toString(), QStringLiteral("g_counter"));
    QVERIFY(model->data(gCounterIdx.siblingAtColumn(1), Qt::DisplayRole).toString()
                .contains(QStringLiteral("0x1122334455667788")));
    QVERIFY(model->data(gCounterIdx.siblingAtColumn(2), Qt::DisplayRole).toString()
                .contains(QStringLiteral("8 B")));

    // Verify stack slots 0..7 and ELF symbolization.
    QCOMPARE(model->rowCount(stackIdx), 8);
    const QModelIndex sp0Idx = model->index(0, 0, stackIdx);
    const QModelIndex sp1Idx = model->index(1, 0, stackIdx);
    QCOMPARE(model->data(sp0Idx, Qt::DisplayRole).toString(), QStringLiteral("[sp + 0x00]"));
    QVERIFY(model->data(sp0Idx.siblingAtColumn(1), Qt::DisplayRole).toString()
                .contains(QStringLiteral("<kernel_entry+0x18>")));
    QCOMPARE(model->data(sp1Idx, Qt::DisplayRole).toString(), QStringLiteral("[sp + 0x08]"));
    QVERIFY(model->data(sp1Idx.siblingAtColumn(1), Qt::DisplayRole).toString()
                .contains(QStringLiteral("<g_counter>")));

    // Case C: Assembly frame WITH DWARF locals -> synthetic root stays BELOW DWARF locals even under sorting!
    dock.updateAssemblyInspectionContext(0, true, CpuArch::X86_64, regs1);
    QVERIFY(dock.applyLocalsForRank(0, cppLocals));
    QCOMPARE(proxy->rowCount(), 2);
    QCOMPARE(proxy->data(proxy->index(0, 0)).toString(), QStringLiteral("zeta_var"));
    QCOMPARE(proxy->data(proxy->index(1, 0)).toString(), QStringLiteral("[Registers & ELF Symbols]"));

    // Case D: Step mutation highlights changed register (rax) but not unchanged register (rbx).
    QList<std::pair<QString, QString>> regs2 = regs1;
    regs2[0].second = QStringLiteral("0x0000000000000099");
    dock.updateAssemblyInspectionContext(0, true, CpuArch::X86_64, regs2);
    const QModelIndex synthRoot2 = model->assemblyInspectionRootIndex();
    const QModelIndex regs2Idx = model->index(0, 0, synthRoot2);
    const QModelIndex rax2Idx = model->index(0, 0, regs2Idx);
    const QModelIndex rbx2Idx = model->index(1, 0, regs2Idx);
    QVERIFY(model->data(rax2Idx.siblingAtColumn(1), Qt::BackgroundRole).isValid());
    QVERIFY(!model->data(rbx2Idx.siblingAtColumn(1), Qt::BackgroundRole).isValid());

    // Case E: Double-clicking synthetic leaves promotes watch expressions directly.
    QSignalSpy watchSpy(&dock, &gridlock::VariablesDockWidget::watchExpressionRequested);
    QSignalSpy memSpy(&dock, &gridlock::VariablesDockWidget::openMemoryAtAddressRequested);

    const QModelIndex elf2Idx = model->index(1, 0, synthRoot2);
    const QModelIndex stack2Idx = model->index(2, 0, synthRoot2);
    const QModelIndex proxyRax = proxy->mapFromSource(rax2Idx);
    const QModelIndex proxyCounter = proxy->mapFromSource(model->index(0, 0, elf2Idx));
    const QModelIndex proxySp8 = proxy->mapFromSource(model->index(1, 0, stack2Idx));
    QVERIFY(proxyRax.isValid() && proxyCounter.isValid() && proxySp8.isValid());

    emit tree->doubleClicked(proxyRax);
    emit tree->doubleClicked(proxyCounter);
    emit tree->doubleClicked(proxySp8);
    QCOMPARE(watchSpy.count(), 3);
    QCOMPARE(watchSpy.at(0).at(0).toString(), QStringLiteral("$rax"));
    QCOMPARE(watchSpy.at(1).at(0).toString(), QStringLiteral("*(uint64_t*)0x404000"));
    QCOMPARE(watchSpy.at(2).at(0).toString(), QStringLiteral("*(uint64_t*)($rsp + 8)"));

    // Case F: Context menu on ELF symbol provides Jump in MemView, Track Across Ranks, and Add Typed Watch.
    std::unique_ptr<QMenu> menu(dock.createContextMenuForIndex(proxyCounter, &dock));
    QVERIFY(menu != nullptr);
    QAction* jumpAct = menu->findChild<QAction*>(QStringLiteral("varJumpMemViewAction"));
    QAction* trackAct = menu->findChild<QAction*>(QStringLiteral("varTrackDifferentialGridAction"));
    QAction* typedAct = menu->findChild<QAction*>(QStringLiteral("varAddTypedWatchAction"));
    QVERIFY(jumpAct && trackAct && typedAct);
    jumpAct->trigger();
    trackAct->trigger();
    QCOMPARE(memSpy.count(), 1);
    QCOMPARE(memSpy.at(0).at(0).toULongLong(), static_cast<qulonglong>(0x404000ULL));
    QCOMPARE(watchSpy.count(), 4);
    QCOMPARE(watchSpy.at(3).at(0).toString(), QStringLiteral("*(uint64_t*)0x404000"));

    // Case G: 32-bit ARM registers & stack stride (0x00..0x1c).
    gridlock::models::AssemblyInspectionContext armCtx;
    armCtx.arch = CpuArch::Arm32;
    armCtx.registers = {
        {QStringLiteral("r0"), QStringLiteral("0x00000005")},
        {QStringLiteral("sp"), QStringLiteral("0xbefff000")},
        {QStringLiteral("pc"), QStringLiteral("0x00010400")},
        {QStringLiteral("cpsr"), QStringLiteral("0x60000010")},
    };
    auto armRoot = provider.buildSyntheticRoot(armCtx, nullptr);
    QVERIFY(armRoot != nullptr);
    QCOMPARE(static_cast<int>(armRoot->children.size()), 2);
    const auto& armStack = armRoot->children[1];
    QCOMPARE(armStack->name, QStringLiteral("Stack [$sp]"));
    QCOMPARE(static_cast<int>(armStack->children.size()), 8);
    QCOMPARE(armStack->children[7]->name, QStringLiteral("[sp + 0x1c]"));
    QCOMPARE(armStack->children[1]->watchExpression, QStringLiteral("*(uint32_t*)($sp + 4)"));
  }
};

QTEST_MAIN(TestElfAssemblyVariables)
#include "test_elf_assembly_variables.moc"
