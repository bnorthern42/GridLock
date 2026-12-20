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
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QWidget>
#include <QtTest/QtTest>

#include <cstring>

#include "core/editor/BufferEngine.hpp"
#include "core/hpc/analysis/FortranArrayDescriptorResolver.hpp"
#include "core/lsp/FortlsLspClient.hpp"
#include "core/lsp/WorkspaceEditApplier.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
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

  void testFortlsMockServerCrashRecoveryAndMalformedUtf16WorkspaceEdits() {
    // 1. Mock fortls shim verifying live handshake, crash detection, and automatic restart recovery.
    const QString python3 = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (!python3.isEmpty()) {
      QTemporaryDir ws;
      QVERIFY(ws.isValid());
      const QString countPath = ws.filePath(QStringLiteral("launches.txt"));
      const QString mockFortls = ws.filePath(QStringLiteral("mock_fortls.py"));
      {
        QFile f(mockFortls);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        const QString script = QStringLiteral(
            "#!%1\n"
            "import json, os, sys\n"
            "count_file = %2\n"
            "n = 0\n"
            "if os.path.exists(count_file):\n"
            "    try:\n"
            "        n = int(open(count_file).read().strip() or '0')\n"
            "    except Exception:\n"
            "        n = 0\n"
            "n += 1\n"
            "with open(count_file, 'w') as cf:\n"
            "    cf.write(str(n))\n"
            "def send(obj):\n"
            "    body = json.dumps(obj).encode('utf-8')\n"
            "    sys.stdout.buffer.write(f'Content-Length: {len(body)}\\r\\n\\r\\n'.encode('ascii') + body)\n"
            "    sys.stdout.buffer.flush()\n"
            "def read_msg():\n"
            "    headers = {}\n"
            "    while True:\n"
            "        line = sys.stdin.buffer.readline()\n"
            "        if not line:\n"
            "            return None\n"
            "        s = line.decode('ascii', errors='ignore').strip()\n"
            "        if s == '':\n"
            "            break\n"
            "        if ':' in s:\n"
            "            k, v = s.split(':', 1)\n"
            "            headers[k.strip().lower()] = v.strip()\n"
            "    length = int(headers.get('content-length', '0'))\n"
            "    if length <= 0:\n"
            "        return None\n"
            "    raw = sys.stdin.buffer.read(length)\n"
            "    return json.loads(raw.decode('utf-8'))\n"
            "while True:\n"
            "    msg = read_msg()\n"
            "    if msg is None:\n"
            "        break\n"
            "    method = msg.get('method', '')\n"
            "    req_id = msg.get('id')\n"
            "    if method == 'initialize':\n"
            "        send({'jsonrpc': '2.0', 'id': req_id, 'result': {'capabilities': {'completionProvider': {}}}})\n"
            "    elif method == 'textDocument/didChange':\n"
            "        changes = msg.get('params', {}).get('contentChanges', [])\n"
            "        if changes and 'CRASH_MOCK_FORTLS' in changes[0].get('text', ''):\n"
            "            os._exit(139)\n"
            "    elif method == 'textDocument/completion':\n"
            "        send({'jsonrpc': '2.0', 'id': req_id, 'result': [\n"
            "            {'label': f'mock_launch_{n}', 'kind': 2, 'detail': 'subroutine'}\n"
            "        ]})\n"
            "    elif method == 'textDocument/documentSymbol':\n"
            "        send({'jsonrpc': '2.0', 'id': req_id, 'result': [\n"
            "            {'name': f'recovered_mod_{n}', 'kind': 2,\n"
            "             'selectionRange': {'start': {'line': 0, 'character': 7}}}\n"
            "        ]})\n")
            .arg(python3, QJsonDocument(QJsonArray{countPath}).toJson(QJsonDocument::Compact).mid(1).chopped(1));
        f.write(script.toUtf8());
        f.close();
        QVERIFY(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
      }

      FortlsLspClient client;
      client.setWorkspaceRoot(ws.path());
      client.setFortlsExecutableOverride(mockFortls);

      const QString f90Path = ws.filePath(QStringLiteral("kernel.f90"));
      const QString initialSrc = QStringLiteral("module kernel_mod\nend module kernel_mod\n");
      QSignalSpy compSpy(&client, &FortlsLspClient::completionReady);

      const quint64 seq1 = client.requestDocumentCompletionAsync(f90Path, initialSrc, 0, 7);
      QVERIFY(seq1 > 0);
      QTRY_COMPARE_WITH_TIMEOUT(compSpy.count(), 1, 5000);
      QVERIFY(client.isRunning());
      const auto items1 = compSpy.takeFirst().at(1).value<QVector<FortlsLspClient::LspCompletionItem>>();
      QCOMPARE(items1.size(), 1);
      QCOMPARE(items1.first().label, QStringLiteral("mock_launch_1"));

      // Trigger abrupt server exit and verify client marks server down cleanly.
      client.syncDocument(f90Path, QStringLiteral("module kernel_mod\n! CRASH_MOCK_FORTLS\nend module kernel_mod\n"));
      QTRY_VERIFY_WITH_TIMEOUT(!client.isRunning(), 5000);

      // Next request must transparently respawn fortls, re-handshake, and serve fresh results.
      const quint64 seq2 = client.requestDocumentCompletionAsync(f90Path, initialSrc, 0, 7);
      QVERIFY(seq2 > 0);
      QTRY_COMPARE_WITH_TIMEOUT(compSpy.count(), 1, 5000);
      QVERIFY(client.isRunning());
      const auto items2 = compSpy.takeFirst().at(1).value<QVector<FortlsLspClient::LspCompletionItem>>();
      QCOMPARE(items2.size(), 1);
      QCOMPARE(items2.first().label, QStringLiteral("mock_launch_2"));

      const auto syms = client.requestDocumentSymbols(f90Path, initialSrc);
      QCOMPARE(syms.size(), 1);
      QCOMPARE(syms.first().name, QStringLiteral("recovered_mod_2"));

      client.shutdown();
      QVERIFY(!client.isRunning());
    }

    // 2. Malformed UTF-16 WorkspaceEdit clamping and overlapping/stale rejection via FortlsLspClient.
    QTemporaryDir editDir;
    QVERIFY(editDir.isValid());
    const QString fPath = editDir.filePath(QStringLiteral("utf16_case.f90"));
    // Line 0 has a 4-byte UTF-8 / 2 UTF-16 code-unit emoji: "! a🚀b"
    // UTF-16 indices: 0='!', 1=' ', 2='a', 3=high-surrogate, 4=low-surrogate, 5='b'
    const QString utf16Src = QString::fromUtf8("! a\xF0\x9F\x9A\x80""b\ninteger :: x = 1\n");
    const QByteArray utf16Bytes = utf16Src.toUtf8();
    editor::BufferEngine engine(
        std::string_view(utf16Bytes.constData(), static_cast<size_t>(utf16Bytes.size())));

    // Direct UTF-16 offset clamping checks (negative, out-of-bounds, and mid-surrogate-pair).
    QCOMPARE(WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{-5, -3}), size_t{0});
    QCOMPARE(WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{999, 50}), engine.byte_length());
    QCOMPARE(WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{0, 999}),
             engine.line_range(0).start_byte + engine.line_text(0).size());
    const size_t beforeEmoji = WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{0, 3});
    const size_t midSurrogate = WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{0, 4});
    const size_t afterEmoji = WorkspaceEditApplier::lspPositionToByteOffset(engine, LspPosition{0, 5});
    QCOMPARE(beforeEmoji, size_t{3});
    QCOMPARE(midSurrogate, beforeEmoji);  // Must clamp to UTF-8 boundary rather than splitting 4-byte sequence.
    QCOMPARE(afterEmoji, size_t{7});

    WorkspaceEditApplier::registerOpenBuffer(fPath, &engine, []() { return std::optional<int>(2); });
    auto unregGuard = qScopeGuard([&engine]() { WorkspaceEditApplier::unregisterOpenBuffer(&engine); });

    FortlsLspClient client;
    client.setOutboundCaptureEnabledForTest(true);
    QSignalSpy applySpy(&client, &FortlsLspClient::workspaceEditApplied);

    const QString uri = lsp_code_action::toFileUri(fPath);

    // 2a. Overlapping TextEdit ranges must be rejected with zero buffer mutation and applied=false reply.
    const QJsonObject overlapReq{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), 701},
        {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
        {QStringLiteral("params"),
         QJsonObject{
             {QStringLiteral("label"), QStringLiteral("Bad Overlap Edit")},
             {QStringLiteral("edit"),
              QJsonObject{
                  {QStringLiteral("changes"),
                   QJsonObject{
                       {uri,
                        QJsonArray{
                            QJsonObject{
                                {QStringLiteral("range"), LspRange{{1, 0}, {1, 10}}.toJson()},
                                {QStringLiteral("newText"), QStringLiteral("real")},
                            },
                            QJsonObject{
                                {QStringLiteral("range"), LspRange{{1, 5}, {1, 12}}.toJson()},
                                {QStringLiteral("newText"), QStringLiteral("double")},
                            },
                        }},
                   }},
              }},
         }},
    };
    client.feedRawServerOutputForTest(FortlsLspClient::encodeLspMessage(overlapReq));
    QCOMPARE(applySpy.count(), 1);
    QCOMPARE(applySpy.last().at(3).toBool(), false);
    QVERIFY(applySpy.last().at(4).toString().contains(QStringLiteral("overlapping"), Qt::CaseInsensitive));
    QCOMPARE(QString::fromStdString(engine.text()), utf16Src);
    const auto overlapReplies = client.takeCapturedOutboundMessagesForTest();
    QCOMPARE(overlapReplies.size(), 1);
    QCOMPARE(overlapReplies.first().value(QStringLiteral("result")).toObject().value(QStringLiteral("applied")).toBool(), false);

    // 2b. Malformed UTF-16 range (mid-surrogate + inverted bounds + past-EOL) clamps cleanly without corrupting UTF-8.
    const QJsonObject clampedReq{
        {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
        {QStringLiteral("id"), 702},
        {QStringLiteral("method"), QStringLiteral("workspace/applyEdit")},
        {QStringLiteral("params"),
         QJsonObject{
             {QStringLiteral("label"), QStringLiteral("Clamped UTF-16 Edit")},
             {QStringLiteral("edit"),
              QJsonObject{
                  {QStringLiteral("changes"),
                   QJsonObject{
                       {uri,
                        QJsonArray{
                            // Mid-surrogate character=4 on line 0: inserts "X" cleanly before emoji.
                            QJsonObject{
                                {QStringLiteral("range"), LspRange{{0, 4}, {0, 4}}.toJson()},
                                {QStringLiteral("newText"), QStringLiteral("X")},
                            },
                            // Inverted & past-EOL range on line 1: [1:999, 1:11) swaps & clamps to [1:11, EOL).
                            QJsonObject{
                                {QStringLiteral("range"), LspRange{{1, 999}, {1, 11}}.toJson()},
                                {QStringLiteral("newText"), QStringLiteral("y = 42")},
                            },
                        }},
                   }},
              }},
         }},
    };
    client.feedRawServerOutputForTest(FortlsLspClient::encodeLspMessage(clampedReq));
    QCOMPARE(applySpy.count(), 2);
    QVERIFY2(applySpy.last().at(3).toBool(), qPrintable(applySpy.last().at(4).toString()));
    const QString expectedAfterClamp = QString::fromUtf8("! aX\xF0\x9F\x9A\x80""b\ninteger :: y = 42\n");
    QCOMPARE(QString::fromStdString(engine.text()), expectedAfterClamp);
    const auto clampedReplies = client.takeCapturedOutboundMessagesForTest();
    QCOMPARE(clampedReplies.size(), 1);
    QCOMPARE(clampedReplies.first().value(QStringLiteral("result")).toObject().value(QStringLiteral("applied")).toBool(), true);
  }

  void testLspCompletionPopupKeyboardNavigationAndEscapeCancel() {
    // Hidden parent must prevent popup from showing (canShowPopup guard).
    {
      QWidget hiddenParent;
      gridlock::ui::LspCompletionPopup guarded(&hiddenParent);
      QVERIFY(!guarded.canShowPopup());
      guarded.show();
      QVERIFY(!guarded.isVisible());
    }

    gridlock::ui::LspCompletionPopup popup;
    popup.setFortranContext(true);

    auto makeItem = [](const QString& label, const QString& insertText, const QString& kind,
                       const QString& detail, const QString& doc, bool isSnippet = false) {
      ClangdLspClient::LspCompletionItem it;
      it.label = label;
      it.insertText = insertText;
      it.kindLabel = kind;
      it.detailType = detail;
      it.documentation = doc;
      it.isSnippet = isSnippet;
      return it;
    };
    QVector<ClangdLspClient::LspCompletionItem> items;
    items.append(makeItem(QStringLiteral("advance_step"), QStringLiteral("advance_step"),
                          QStringLiteral("Subroutine"), QStringLiteral("subroutine advance_step(u)"),
                          QStringLiteral("Advances one time step.")));
    items.append(makeItem(QStringLiteral("allocate"), QStringLiteral("allocate($1)"),
                          QStringLiteral("Keyword"), QStringLiteral("Fortran intrinsic"),
                          QStringLiteral("Allocates an allocatable array."), true));
    items.append(makeItem(QStringLiteral("stencil_norm"), QStringLiteral("stencil_norm"),
                          QStringLiteral("Function"), QStringLiteral("real(8) function stencil_norm(u)"),
                          QStringLiteral("Computes L2 norm.")));

    popup.setItems(items);
    popup.positionBelow(QPoint(40, 60), 360, 24);
    popup.show();
    QApplication::processEvents();
    QVERIFY(popup.isVisible());
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 0);

    // Keyboard boundary clamping & up/down navigation.
    popup.selectPrevious();
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 0);
    QTest::keyClick(&popup, Qt::Key_Down);
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 1);
    QTest::keyClick(&popup, Qt::Key_Down);
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 2);
    popup.selectNext();
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 2);
    QTest::keyClick(&popup, Qt::Key_Up);
    QCOMPARE(popup.indexOfTopLevelItem(popup.currentItem()), 1);

    // Ctrl+Space toggles the preview drawer state cleanly without closing the popup.
    const bool drawerBefore = popup.isPreviewDrawerEnabled();
    QTest::keyClick(&popup, Qt::Key_Space, Qt::ControlModifier);
    QCOMPARE(popup.isPreviewDrawerEnabled(), !drawerBefore);
    QVERIFY(popup.isVisible());
    QTest::keyClick(&popup, Qt::Key_Space, Qt::ControlModifier);
    QCOMPARE(popup.isPreviewDrawerEnabled(), drawerBefore);

    // Escape cancels completion: hides popup without emitting itemChosen or completionAccepted.
    QSignalSpy chosenSpy(&popup, &gridlock::ui::LspCompletionPopup::itemChosen);
    QSignalSpy acceptedSpy(&popup, &gridlock::ui::LspCompletionPopup::completionAccepted);
    QTest::keyClick(&popup, Qt::Key_Escape);
    QApplication::processEvents();
    QVERIFY(!popup.isVisible());
    QCOMPARE(chosenSpy.count(), 0);
    QCOMPARE(acceptedSpy.count(), 0);

    // Re-show, navigate to item 2, and confirm with Enter.
    popup.show();
    QApplication::processEvents();
    QVERIFY(popup.isVisible());
    popup.setCurrentItem(popup.topLevelItem(0));
    QTest::keyClick(&popup, Qt::Key_Down);
    QTest::keyClick(&popup, Qt::Key_Down);
    QTest::keyClick(&popup, Qt::Key_Return);
    QApplication::processEvents();
    QVERIFY(!popup.isVisible());
    QCOMPARE(chosenSpy.count(), 1);
    QCOMPARE(chosenSpy.first().at(0).toString(), QStringLiteral("stencil_norm"));
    QCOMPARE(acceptedSpy.count(), 1);
    QCOMPARE(acceptedSpy.first().at(0).value<ClangdLspClient::LspCompletionItem>().label,
             QStringLiteral("stencil_norm"));

    // Re-show and confirm item 0 with Tab.
    popup.show();
    QApplication::processEvents();
    popup.setCurrentItem(popup.topLevelItem(0));
    QTest::keyClick(&popup, Qt::Key_Tab);
    QApplication::processEvents();
    QVERIFY(!popup.isVisible());
    QCOMPARE(chosenSpy.count(), 2);
    QCOMPARE(chosenSpy.last().at(0).toString(), QStringLiteral("advance_step"));
  }
};

QTEST_MAIN(TestFortranToolchain)
#include "test_fortran_toolchain.moc"
