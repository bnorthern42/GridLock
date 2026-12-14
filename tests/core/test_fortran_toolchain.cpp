/**
 * @file test_fortran_toolchain.cpp
 * @brief Unit & offscreen UI tests for `fortls` LSP integration, `FortranArrayDescriptorResolver`
 *        (`gfortran` & Intel `ifx`), `DifferentialGrid`/`ArrayPlotDialog`/`VariableTreeModel` Fortran
 *        slicing, and HPC Fortran compiler profiles & diagnostics (`gfortran`/`ifx`/`nvfortran`/`ftn`).
 */

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstring>

#include "core/hpc/analysis/FortranArrayDescriptorResolver.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"

using namespace gridlock::core;
using namespace gridlock::core::hpc;

namespace {

void writeU64Le(QByteArray& buf, int offset, uint64_t val) {
  std::memcpy(buf.data() + offset, &val, sizeof(val));
}

void writeI64Le(QByteArray& buf, int offset, int64_t val) {
  std::memcpy(buf.data() + offset, &val, sizeof(val));
}

}  // namespace

class TestFortranToolchain : public QObject {
  Q_OBJECT

 private slots:
  void testFortlsLspFramingDiscoveryAndFallback() {
    QVERIFY(FortlsLspClient::isFortranFile(QStringLiteral("solver.f90")));
    QVERIFY(FortlsLspClient::isFortranFile(QStringLiteral("legacy.F")));
    QVERIFY(FortlsLspClient::isFortranFile(QStringLiteral("fixed.for")));
    QVERIFY(FortlsLspClient::isFortranFile(QStringLiteral("modern.f08")));
    QVERIFY(!FortlsLspClient::isFortranFile(QStringLiteral("main.cpp")));

    // .fortls.json discovery and CLI argument synthesis.
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    const QString cfgPath = ws.filePath(QStringLiteral(".fortls.json"));
    {
      QFile f(cfgPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
      f.write("{\"lowercase_intrinsics\": true}\n");
    }
    const QString subDir = ws.filePath(QStringLiteral("src/kernels"));
    QVERIFY(QDir().mkpath(subDir));
    QCOMPARE(FortlsLspClient::discoverFortlsConfigFile(subDir), QFileInfo(cfgPath).absoluteFilePath());
    const QStringList args = FortlsLspClient::buildLaunchArguments(subDir);
    QVERIFY(args.contains(QStringLiteral("--notify_init")));
    QVERIFY(args.contains(QStringLiteral("--config")));
    QVERIFY(args.contains(QFileInfo(cfgPath).absoluteFilePath()));

    // JSON-RPC 2.0 Content-Length framing & publishDiagnostics dispatch.
    FortlsLspClient client;
    client.setFortlsExecutableOverride(QStringLiteral("/nonexistent/fortls_missing"));
    QSignalSpy diagSpy(&client, &FortlsLspClient::diagnosticsPublished);
    const QString fPath = ws.filePath(QStringLiteral("src/kernels/demo.f90"));
    const QJsonObject diagMsg{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("method"), QStringLiteral("textDocument/publishDiagnostics")},
        {QStringLiteral("params"),
         QJsonObject{
             {QStringLiteral("uri"), QUrl::fromLocalFile(fPath).toString()},
             {QStringLiteral("diagnostics"),
              QJsonArray{QJsonObject{
                  {QStringLiteral("severity"), 1},
                  {QStringLiteral("message"), QStringLiteral("Variable 'foo' has no IMPLICIT type")},
                  {QStringLiteral("range"),
                   QJsonObject{
                       {QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 11}, {QStringLiteral("character"), 4}}},
                       {QStringLiteral("end"), QJsonObject{{QStringLiteral("line"), 11}, {QStringLiteral("character"), 7}}},
                   }},
              }}},
         }},
    };
    client.feedRawServerOutputForTest(FortlsLspClient::encodeLspMessage(diagMsg));
    QCOMPARE(diagSpy.count(), 1);
    const auto cached = client.cachedDiagnosticsForFile(fPath);
    QCOMPARE(cached.size(), 1);
    QCOMPARE(cached[0].line, 12);
    QCOMPARE(cached[0].column, 4);
    QVERIFY(cached[0].message.contains(QStringLiteral("IMPLICIT")));

    // Hover, DocumentSymbol, Completion, and Definition JSON parsers.
    QCOMPARE(FortlsLspClient::parseHoverMarkdown(QJsonObject{
                 {QStringLiteral("contents"), QJsonObject{{QStringLiteral("value"), QStringLiteral("SUBROUTINE stencil_step(src, dst)")}}}}),
             QStringLiteral("SUBROUTINE stencil_step(src, dst)"));

    const auto parsedSyms = FortlsLspClient::parseDocumentSymbols(QJsonArray{QJsonObject{
        {QStringLiteral("name"), QStringLiteral("stencil_kernel_mod")},
        {QStringLiteral("kind"), 2},
        {QStringLiteral("selectionRange"),
         QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 0}, {QStringLiteral("character"), 7}}}}},
        {QStringLiteral("children"),
         QJsonArray{QJsonObject{
             {QStringLiteral("name"), QStringLiteral("stencil_step")},
             {QStringLiteral("kind"), 6},
             {QStringLiteral("selectionRange"),
              QJsonObject{{QStringLiteral("start"), QJsonObject{{QStringLiteral("line"), 14}, {QStringLiteral("character"), 13}}}}},
         }}},
    }});
    QCOMPARE(parsedSyms.size(), 2);
    QCOMPARE(parsedSyms[0].kind, QStringLiteral("Module"));
    QCOMPARE(parsedSyms[1].name, QStringLiteral("stencil_step"));
    QCOMPARE(parsedSyms[1].line, 15);

    // Graceful offline fallback when fortls is absent.
    const QString sampleF90 = QStringLiteral(
        "module phys_mod\n"
        "  type :: state_t\n"
        "    real(8) :: rho\n"
        "  end type state_t\n"
        "contains\n"
        "  subroutine advance_step(u)\n"
        "    real(8), intent(inout) :: u(:,:)\n"
        "  end subroutine advance_step\n"
        "end module phys_mod\n"
        "program main\n"
        "  call advance_step(grid)\n"
        "end program main\n");
    const auto localSyms = client.requestDocumentSymbols(fPath, sampleF90);
    QVERIFY(localSyms.size() >= 3);
    const auto defLoc = client.findDefinition(fPath, sampleF90, 10, 9);
    QCOMPARE(defLoc.line, 6);

    QSignalSpy compSpy(&client, &FortlsLspClient::completionReady);
    const quint64 seq = client.requestDocumentCompletionAsync(fPath, sampleF90, 10, 10);
    QVERIFY(seq > 0);
    QCOMPARE(compSpy.count(), 1);
  }

  void testGfortranAndIfxDescriptorDecodingAndSlicing() {
    // 1. gfortran 2D REAL(8) descriptor with custom negative/zero lower bounds: (0:3, -2:0) -> 4x3 = 12 elements.
    QByteArray gfcBytes(40 + 2 * 24, '\0');
    writeU64Le(gfcBytes, 0, 0x00007f0000100000ULL);  // base_addr
    writeI64Le(gfcBytes, 8, 0);                      // offset
    writeU64Le(gfcBytes, 16, 8);                     // elem_len = 8 (REAL(8))
    gfcBytes[28] = static_cast<char>(2);             // rank = 2
    gfcBytes[29] = static_cast<char>(2);             // BT_REAL = 2
    writeI64Le(gfcBytes, 32, 8);                     // span = 8
    // dim[0]: stride=1, lbound=0, ubound=3
    writeI64Le(gfcBytes, 40, 1);
    writeI64Le(gfcBytes, 48, 0);
    writeI64Le(gfcBytes, 56, 3);
    // dim[1]: stride=4, lbound=-2, ubound=0
    writeI64Le(gfcBytes, 64, 4);
    writeI64Le(gfcBytes, 72, -2);
    writeI64Le(gfcBytes, 80, 0);

    const auto gfc = FortranArrayDescriptorResolver::decodeGfortranDescriptorBytes(gfcBytes);
    QVERIFY(gfc.valid && gfc.allocated);
    QCOMPARE(gfc.abi, FortranDescriptorAbi::Gfortran);
    QCOMPARE(gfc.rank, 2);
    QCOMPARE(gfc.elementType, QStringLiteral("REAL(8)"));
    QCOMPARE(gfc.boundsSummary(), QStringLiteral("(0:3, -2:0)"));
    QCOMPARE(gfc.extentsSummary(), QStringLiteral("4x3"));
    QCOMPARE(gfc.totalElements(), uint64_t{12});
    // Column-major: (2, -1) -> (2 - 0)*1 + (-1 - (-2))*4 = 2 + 4 = 6.
    QCOMPARE(gfc.columnMajorElementOffset({2, -1}).value_or(-1), int64_t{6});
    QCOMPARE(gfc.dims[0].stride, int64_t{1});
    QCOMPARE(gfc.dims[0].byteStride, int64_t{8});
    QCOMPARE(gfc.dims[1].stride, int64_t{4});
    QCOMPARE(gfc.dims[1].byteStride, int64_t{32});

    // Unallocated (base_addr == 0) and zero-sized (ubound < lbound) descriptors must never resolve offsets/slices.
    QByteArray unallocBytes = gfcBytes;
    writeU64Le(unallocBytes, 0, 0ULL);
    const auto unalloc = FortranArrayDescriptorResolver::decodeGfortranDescriptorBytes(unallocBytes);
    QVERIFY(unalloc.valid && !unalloc.allocated);
    QCOMPARE(unalloc.totalElements(), uint64_t{0});
    QVERIFY(!unalloc.columnMajorElementOffset({0, -2}).has_value());
    QVERIFY(!FortranArrayDescriptorResolver::resolveSlice(QStringLiteral("u(:, -1)"), unalloc).valid);

    QByteArray zeroSizedBytes = gfcBytes;
    writeI64Le(zeroSizedBytes, 48, 5);  // lbound = 5
    writeI64Le(zeroSizedBytes, 56, 2);  // ubound = 2 (< lbound)
    const auto zeroSized = FortranArrayDescriptorResolver::decodeGfortranDescriptorBytes(zeroSizedBytes);
    QVERIFY(zeroSized.valid && zeroSized.isZeroSized());
    QCOMPARE(zeroSized.totalElements(), uint64_t{0});
    QVERIFY(!FortranArrayDescriptorResolver::resolveSlice(QStringLiteral("u(:, -1)"), zeroSized).valid);

    // 2. Intel ifx DopeVector 2D COMPLEX(8) descriptor: (1:5, -1:2) -> 5x4 = 20 elements.
    QByteArray ifxBytes(48 + 2 * 24, '\0');
    writeU64Le(ifxBytes, 0, 0x00007f0000200000ULL);  // base_addr
    writeU64Le(ifxBytes, 8, 16);                     // elem_len = 16 (COMPLEX(8))
    writeU64Le(ifxBytes, 24, 0x3ULL);                // flags: allocated | contiguous
    writeU64Le(ifxBytes, 32, 2);                     // rank = 2
    writeU64Le(ifxBytes, 40, 3);                     // type_code = COMPLEX
    // dim[0]: extent=5, byte_stride=16, lbound=1
    writeI64Le(ifxBytes, 48, 5);
    writeI64Le(ifxBytes, 56, 16);
    writeI64Le(ifxBytes, 64, 1);
    // dim[1]: extent=4, byte_stride=80, lbound=-1
    writeI64Le(ifxBytes, 72, 4);
    writeI64Le(ifxBytes, 80, 80);
    writeI64Le(ifxBytes, 88, -1);

    const auto ifx = FortranArrayDescriptorResolver::decodeIfxDopeVectorBytes(ifxBytes);
    QVERIFY(ifx.valid && ifx.allocated);
    QCOMPARE(ifx.abi, FortranDescriptorAbi::IntelIfx);
    QCOMPARE(ifx.elementType, QStringLiteral("COMPLEX(8)"));
    QCOMPARE(ifx.boundsSummary(), QStringLiteral("(1:5, -1:2)"));
    QCOMPARE(ifx.dims[1].stride, int64_t{5});
    QCOMPARE(ifx.columnMajorElementOffset({3, 1}).value_or(-1), int64_t{12});

    // 3. GDB raw descriptor printout parsing + DifferentialGrid column-major slicing.
    const QString gdbGfcVal = QStringLiteral(
        "{data = 0x555555600000, offset = -5, dtype = {elem_len = 8, version = 0, rank = 2, type = 2}, "
        "span = 8, dim = {{stride = 1, lbound = 0, ubound = 3}, {stride = 4, lbound = -2, ubound = 0}}}");
    const auto fromGdb = FortranArrayDescriptorResolver::parseFromGdbOutput(QStringLiteral("array_descriptor"), gdbGfcVal);
    QVERIFY(fromGdb.valid && fromGdb.allocated);
    QCOMPARE(fromGdb.boundsSummary(), QStringLiteral("(0:3, -2:0)"));

    const auto slice = FortranArrayDescriptorResolver::resolveSlice(QStringLiteral("u(:, -1)"), fromGdb);
    QVERIFY(slice.valid);
    QCOMPARE(slice.linearOffsets, (QVector<int64_t>{4, 5, 6, 7}));
    QCOMPARE(slice.indexLabels, (QVector<QString>{QStringLiteral("(0, -1)"), QStringLiteral("(1, -1)"),
                                                  QStringLiteral("(2, -1)"), QStringLiteral("(3, -1)")}));

    // 4. UI widgets: VariableTreeModel, DifferentialGrid, ArrayPlotDialog.
    gridlock::ui::DifferentialGrid diffGrid;
    QVector<QString> flatRank0;
    for (int i = 0; i < 12; ++i) flatRank0.append(QString::number(i * 10));
    QVERIFY(diffGrid.populateFortranSlice(0, QStringLiteral("u(:, -1)"), fromGdb, flatRank0));
    QCOMPARE(diffGrid.columnCount(), 5);  // Rank col + 4 slice elements
    QCOMPARE(diffGrid.horizontalHeaderItem(1)->text(), QStringLiteral("u(0, -1)"));
    QCOMPARE(diffGrid.item(1, 1)->text(), QStringLiteral("40"));
    QCOMPARE(diffGrid.item(1, 4)->text(), QStringLiteral("70"));

    gridlock::ui::ArrayPlotDialog plotDlg;
    QVERIFY(plotDlg.configureFromFortranDescriptor(QStringLiteral("u"), fromGdb));
    QCOMPARE(plotDlg.sourceLanguage(), gridlock::SourceLanguage::Fortran);
    QCOMPARE(plotDlg.elementType(), gridlock::ui::ArrayPlotDialog::ElementType::Float64);
    QCOMPARE(plotDlg.fortranLowerBounds(), (QVector<int64_t>{0, -2}));

    gridlock::VariableTreeModel vtm(nullptr);
    vtm.onLocalsUpdated(0, 0, QJsonArray{QJsonObject{
        {QStringLiteral("name"), QStringLiteral("u")},
        {QStringLiteral("type"), QStringLiteral("array_descriptor")},
        {QStringLiteral("value"), gdbGfcVal},
    }});
    QCOMPARE(vtm.rowCount(), 1);
    const QString shown = vtm.data(vtm.index(0, 1), Qt::DisplayRole).toString();
    QVERIFY2(shown.contains(QStringLiteral("REAL(8)")) && shown.contains(QStringLiteral("(0:3, -2:0)")),
             qPrintable(shown));
  }

  void testFortranBuildProfilesDiagnosticsAndTutorial() {
    QVERIFY(BuildProfileManager::isFortranSourceExt(QStringLiteral("f")));
    QVERIFY(BuildProfileManager::isFortranSourceExt(QStringLiteral("for")));
    QVERIFY(BuildProfileManager::isFortranSourceExt(QStringLiteral("f90")));
    QVERIFY(BuildProfileManager::isFortranSourceExt(QStringLiteral("f08")));
    QVERIFY(BuildProfileManager::availableProfiles().contains(QStringLiteral("FP-Trap")));
    QCOMPARE(BuildProfileManager::profileFromString(QStringLiteral("FP-Trap")), BuildProfile::FpTrap);

    // Toolchain detection & flag presets.
    QCOMPARE(BuildProfileManager::detectFortranToolchain(QStringLiteral("/opt/intel/bin/ifx")),
             FortranToolchain::IntelIfx);
    QCOMPARE(BuildProfileManager::detectFortranToolchain(QStringLiteral("/opt/nvidia/hpc_sdk/nvfortran")),
             FortranToolchain::NvidiaNvfortran);
    QCOMPARE(BuildProfileManager::detectFortranToolchain(QStringLiteral("/opt/cray/pe/craype/bin/ftn")),
             FortranToolchain::CrayFtn);
    QCOMPARE(BuildProfileManager::detectFortranToolchain(QStringLiteral("/usr/bin/gfortran")),
             FortranToolchain::GFortran);

    const auto gfcDbg = BuildProfileManager::fortranFlagsForProfile(BuildProfile::Debug, FortranToolchain::GFortran);
    QVERIFY(gfcDbg.contains(QStringLiteral("-fcheck=all")) && gfcDbg.contains(QStringLiteral("-fbacktrace")));
    const auto gfcFpe = BuildProfileManager::fortranFlagsForProfile(BuildProfile::FpTrap, FortranToolchain::GFortran);
    QVERIFY(gfcFpe.contains(QStringLiteral("-ffpe-trap=invalid,zero,overflow")));

    const auto ifxDbg = BuildProfileManager::fortranFlagsForProfile(BuildProfile::Debug, FortranToolchain::IntelIfx);
    QVERIFY(ifxDbg.contains(QStringLiteral("-check")) && ifxDbg.contains(QStringLiteral("-traceback")));
    const auto ifxFpe = BuildProfileManager::fortranFlagsForProfile(BuildProfile::FpTrap, FortranToolchain::IntelIfx);
    QVERIFY(ifxFpe.contains(QStringLiteral("-fpe0")));

    const auto nvFpe = BuildProfileManager::fortranFlagsForProfile(BuildProfile::FpTrap, FortranToolchain::NvidiaNvfortran);
    QVERIFY(nvFpe.contains(QStringLiteral("-Ktrap=inv,divz,ovf")));

    // Multi-line gfortran (with caret ruler) + Intel ifx + NVIDIA nvfortran diagnostic parsing.
    const QString transcript = QStringLiteral(
        "kernel.f90:42:15:\n"
        "\n"
        "   42 |     x = y + z_undef\n"
        "      |               1\n"
        "Error: Symbol 'z_undef' at (1) has no IMPLICIT type\n"
        "solver.f90(18): error #6404: This name does not have a type, and must have an explicit type.\n"
        "solver.f90(25): warning #6843: A dummy argument with an explicit INTENT(OUT) declaration is not given an explicit value.\n"
        "NVFORTRAN-S-0038-Symbol, acc, has not been explicitly declared (gpu_step.f90: 77)\n"
        "NVFORTRAN-W-0155-Unused variable tmp (gpu_step.f90: 12)\n");
    const auto diags = CompilerDiagnosticParser::parseOutput(transcript);
    QCOMPARE(diags.size(), 5);
    QCOMPARE(diags[0].filePath, QStringLiteral("kernel.f90"));
    QCOMPARE(diags[0].line, 42);
    QCOMPARE(diags[0].column, 15);
    QCOMPARE(diags[0].severity, DiagnosticSeverity::Error);
    QCOMPARE(diags[1].filePath, QStringLiteral("solver.f90"));
    QCOMPARE(diags[1].line, 18);
    QCOMPARE(diags[1].severity, DiagnosticSeverity::Error);
    QCOMPARE(diags[2].severity, DiagnosticSeverity::Warning);
    QCOMPARE(diags[3].filePath, QStringLiteral("gpu_step.f90"));
    QCOMPARE(diags[3].line, 77);
    QCOMPARE(diags[3].severity, DiagnosticSeverity::Error);
    QCOMPARE(diags[4].severity, DiagnosticSeverity::Warning);

    // Compile & run bundled tutorial/fortran_stencil_demo.f90 if gfortran is installed.
    const QString gfortran = QStandardPaths::findExecutable(QStringLiteral("gfortran"));
    if (!gfortran.isEmpty()) {
      QTemporaryDir tmp;
      QVERIFY(tmp.isValid());
      const QString src = QDir(QStringLiteral(GRIDLOCK_SOURCE_DIR))
                              .filePath(QStringLiteral("tutorial/fortran_stencil_demo.f90"));
      QVERIFY2(QFileInfo::exists(src), qPrintable(src));
      const QString bin = tmp.filePath(QStringLiteral("fortran_stencil_demo"));
      QProcess cc;
      cc.start(gfortran, {QStringLiteral("-g"), QStringLiteral("-O0"), QStringLiteral("-fcheck=all"),
                          QStringLiteral("-fbacktrace"), QStringLiteral("-J"), tmp.path(), src,
                          QStringLiteral("-o"), bin});
      QVERIFY2(cc.waitForFinished(20000), qPrintable(cc.errorString()));
      QVERIFY2(cc.exitCode() == 0, qPrintable(QString::fromUtf8(cc.readAllStandardError())));

      QProcess run;
      run.start(bin, {});
      QVERIFY(run.waitForFinished(5000));
      QCOMPARE(run.exitCode(), 0);
      const QString out = QString::fromUtf8(run.readAllStandardOutput());
      QVERIFY2(out.contains(QStringLiteral("[Fortran Stencil Demo]")) && out.contains(QStringLiteral("shape=(8x7)")),
               qPrintable(out));
    }
  }
};

QTEST_MAIN(TestFortranToolchain)
#include "test_fortran_toolchain.moc"
