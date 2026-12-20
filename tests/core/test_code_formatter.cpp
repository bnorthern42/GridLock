/**
 * @file test_code_formatter.cpp
 * @brief Focused behavioral tests for `CodeFormatterService`: minimal line-diff application,
 *        single-step undo restoration, `AnchorStore` breakpoint preservation, and missing-binary handling.
 */

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstring>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "core/editor/AnchorStore.hpp"
#include "core/editor/BufferEngine.hpp"
#include "services/editor/CodeFormatterService.hpp"
#include "services/editor/MappedFileLoader.hpp"

using gridlock::core::editor::AnchorCategory;
using gridlock::core::editor::AnchorId;
using gridlock::core::editor::BufferEngine;
using gridlock::core::editor::Gravity;
using gridlock::services::editor::CodeFormatterService;
using gridlock::services::editor::FormatOptions;
using gridlock::services::editor::FormatResult;
using gridlock::services::editor::FormatterLanguage;
using gridlock::services::editor::MappedFileLoader;

namespace {

QString writeExecutableShim(const QTemporaryDir& dir, const QString& name, const QByteArray& scriptBody) {
  const QString path = dir.filePath(name);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) return {};
  f.write(scriptBody);
  f.close();
  QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                  QFileDevice::ReadGroup | QFileDevice::ExeGroup);
  return path;
}

}  // namespace

class TestCodeFormatter : public QObject {
  Q_OBJECT

 private slots:
  void testLanguageDetectionAndMissingBinaryHandling() {
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/main.cpp")),
             FormatterLanguage::Cpp);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/header.hpp")),
             FormatterLanguage::Cpp);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/stencil.f90")),
             FormatterLanguage::Fortran);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/legacy.for")),
             FormatterLanguage::Fortran);
    QCOMPARE(CodeFormatterService::detectLanguage(QStringLiteral("/tmp/notes.md")),
             FormatterLanguage::Unsupported);

    FormatOptions cppMissing;
    cppMissing.filePath = QStringLiteral("/tmp/demo.cpp");
    cppMissing.sourceText = QStringLiteral("int main(){return 0;}\n");
    cppMissing.binaryOverride = QStringLiteral("gridlock_nonexistent_clang_format_bin");
    const auto cppRes = CodeFormatterService::formatSync(cppMissing);
    QVERIFY(!cppRes.ok);
    QVERIFY(cppRes.binaryMissing);
    QCOMPARE(cppRes.missingBinaryName, QStringLiteral("clang-format"));
    QVERIFY(cppRes.errorMessage.contains(QStringLiteral("clang-format")));

    FormatOptions fortranMissing;
    fortranMissing.filePath = QStringLiteral("/tmp/demo.f90");
    fortranMissing.sourceText = QStringLiteral("program p\nend program\n");
    fortranMissing.binaryOverride = QStringLiteral("gridlock_nonexistent_fprettify_bin");
    const auto fRes = CodeFormatterService::formatSync(fortranMissing);
    QVERIFY(!fRes.ok);
    QVERIFY(fRes.binaryMissing);
    QCOMPARE(fRes.missingBinaryName, QStringLiteral("fprettify"));
    QVERIFY(fRes.errorMessage.contains(QStringLiteral("fprettify")));
  }

  void testMinimalLineDiffSingleStepUndoAndBreakpointPreservation() {
    const std::string original =
        "#include <cstdio>\n"
        "int main(){\n"
        "int a=1;\n"
        "  // untouched interior line\n"
        "int b=2;\n"
        "  return a + b;\n"
        "}\n";

    // Formatting expands line 2 into 2 lines and reformats lines 3 and 5 while keeping line 4 & 6 intact.
    const std::string formatted =
        "#include <cstdio>\n"
        "int main()\n"
        "{\n"
        "  int a = 1;\n"
        "  // untouched interior line\n"
        "  int b = 2;\n"
        "  return a + b;\n"
        "}\n";

    // 1. Minimal line diff produces 2 separate hunks (leaving `  // untouched interior line` untouched!).
    const auto hunks = CodeFormatterService::computeMinimalLineDiffEdits(original, formatted);
    QCOMPARE(hunks.size(), size_t{2});

    // 2. Place AnchorStore breakpoints on line 1 (`#include`), line 4 (`// untouched interior line`),
    //    and line 6 (`return a + b;`).
    BufferEngine engine(original);
    const AnchorId bpTop = engine.create_anchor(
        engine.line_range(0).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 1);
    const AnchorId bpMid = engine.create_anchor(
        engine.line_range(3).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 2);
    const AnchorId bpBot = engine.create_anchor(
        engine.line_range(5).start_byte, Gravity::Right, AnchorCategory::Breakpoint, 3);

    const size_t applied = CodeFormatterService::applyFormattedTextToBuffer(engine, formatted);
    QCOMPARE(applied, size_t{2});
    QCOMPARE(engine.text(), formatted);

    // Verify all 3 breakpoints shifted cleanly to their exact target lines (+0, +1, +1).
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpTop)).line, size_t{0});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpMid)).line, size_t{4});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpBot)).line, size_t{6});

    // 3. Single undo restores the entire original text AND original breakpoint lines atomically!
    QVERIFY(engine.undo());
    QCOMPARE(engine.text(), original);
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpTop)).line, size_t{0});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpMid)).line, size_t{3});
    QCOMPARE(engine.offset_to_point(*engine.anchor_offset(bpBot)).line, size_t{5});
  }

  void testFormatterShimExitCodesTimeoutAndStrippedPath() {
    QTemporaryDir emptyPathDir;
    QTemporaryDir shimDir;
    QVERIFY(emptyPathDir.isValid() && shimDir.isValid());

    // 1. Stripped PATH with empty binaryOverride must report binaryMissing for both C++ and Fortran.
    {
      const QByteArray prevPath = qgetenv("PATH");
      const bool hadPath = qEnvironmentVariableIsSet("PATH");
      const auto restorePath = qScopeGuard([&]() {
        if (hadPath) qputenv("PATH", prevPath);
        else qunsetenv("PATH");
      });
      qputenv("PATH", emptyPathDir.path().toUtf8());

      FormatOptions cppOpts;
      cppOpts.filePath = shimDir.filePath(QStringLiteral("main.cpp"));
      cppOpts.sourceText = QStringLiteral("int main(){return 0;}\n");
      const FormatResult cppRes = CodeFormatterService::formatSync(cppOpts);
      QVERIFY(!cppRes.ok);
      QVERIFY(cppRes.binaryMissing);
      QCOMPARE(cppRes.missingBinaryName, QStringLiteral("clang-format"));

      FormatOptions fOpts;
      fOpts.filePath = shimDir.filePath(QStringLiteral("kernel.f90"));
      fOpts.sourceText = QStringLiteral("program k\nend program\n");
      const FormatResult fRes = CodeFormatterService::formatSync(fOpts);
      QVERIFY(!fRes.ok);
      QVERIFY(fRes.binaryMissing);
      QCOMPARE(fRes.missingBinaryName, QStringLiteral("fprettify"));
    }

    // 2. Unsupported language returns clean non-missing failure.
    {
      FormatOptions mdOpts;
      mdOpts.filePath = shimDir.filePath(QStringLiteral("README.md"));
      mdOpts.sourceText = QStringLiteral("# heading\n");
      const FormatResult mdRes = CodeFormatterService::formatSync(mdOpts);
      QVERIFY(!mdRes.ok);
      QVERIFY(!mdRes.binaryMissing);
      QVERIFY(mdRes.errorMessage.contains(QStringLiteral("clang-format"), Qt::CaseInsensitive));
    }

    // 3. Non-zero exit code with stderr message and with silent stderr.
    const QString failWithStderr = writeExecutableShim(
        shimDir, QStringLiteral("clang-format-fail-stderr.sh"),
        "#!/bin/sh\n"
        "cat >/dev/null\n"
        "echo 'clang-format: invalid YAML config at line 3' >&2\n"
        "exit 2\n");
    QVERIFY(!failWithStderr.isEmpty());
    {
      FormatOptions opts;
      opts.filePath = shimDir.filePath(QStringLiteral("bad.cpp"));
      opts.sourceText = QStringLiteral("int x=1;\n");
      opts.binaryOverride = failWithStderr;
      const FormatResult res = CodeFormatterService::formatSync(opts);
      QVERIFY(!res.ok);
      QVERIFY(!res.binaryMissing);
      QVERIFY2(res.errorMessage.contains(QStringLiteral("invalid YAML config")),
               qPrintable(res.errorMessage));
    }

    const QString failSilent = writeExecutableShim(
        shimDir, QStringLiteral("clang-format-fail-silent.sh"),
        "#!/bin/sh\n"
        "cat >/dev/null\n"
        "exit 7\n");
    QVERIFY(!failSilent.isEmpty());
    {
      FormatOptions opts;
      opts.filePath = shimDir.filePath(QStringLiteral("silent.cpp"));
      opts.sourceText = QStringLiteral("int x=1;\n");
      opts.binaryOverride = failSilent;
      const FormatResult res = CodeFormatterService::formatSync(opts);
      QVERIFY(!res.ok);
      QVERIFY(!res.binaryMissing);
      QVERIFY2(res.errorMessage.contains(QStringLiteral("7")), qPrintable(res.errorMessage));
    }

    // 4. Stdin/stdout timeout kills hung formatter subprocess cleanly within budget.
    const QString hangShim = writeExecutableShim(
        shimDir, QStringLiteral("clang-format-hang.sh"),
        "#!/bin/sh\n"
        "exec sleep 5\n");
    QVERIFY(!hangShim.isEmpty());
    {
      FormatOptions opts;
      opts.filePath = shimDir.filePath(QStringLiteral("hang.cpp"));
      opts.sourceText = QStringLiteral("int main(){return 0;}\n");
      opts.binaryOverride = hangShim;
      opts.timeoutMs = 250;
      QElapsedTimer timer;
      timer.start();
      const FormatResult res = CodeFormatterService::formatSync(opts);
      QVERIFY(!res.ok);
      QVERIFY(!res.binaryMissing);
      QVERIFY2(res.errorMessage.contains(QStringLiteral("timed out"), Qt::CaseInsensitive),
               qPrintable(res.errorMessage));
      QVERIFY2(timer.elapsed() < 3000, qPrintable(QStringLiteral("elapsed=%1ms").arg(timer.elapsed())));
    }

    // 5. Working shim verifies stdin->stdout round-trip, CRLF preservation, and formatAsync delivery.
    const QString echoShim = writeExecutableShim(
        shimDir, QStringLiteral("clang-format-ok.sh"),
        "#!/bin/sh\n"
        "sed 's/int x=1;/int x = 1;/'\n");
    QVERIFY(!echoShim.isEmpty());
    {
      FormatOptions opts;
      opts.filePath = shimDir.filePath(QStringLiteral("ok.cpp"));
      opts.sourceText = QStringLiteral("int x=1;\r\nreturn x;\r\n");
      opts.binaryOverride = echoShim;
      const FormatResult res = CodeFormatterService::formatSync(opts);
      QVERIFY2(res.ok, qPrintable(res.errorMessage));
      QCOMPARE(res.formattedText, QStringLiteral("int x = 1;\r\nreturn x;\r\n"));

      QObject receiver;
      bool callbackRan = false;
      FormatResult asyncRes;
      CodeFormatterService::formatAsync(&receiver, opts, [&](FormatResult r) {
        callbackRan = true;
        asyncRes = std::move(r);
      });
      QTRY_VERIFY_WITH_TIMEOUT(callbackRan, 3000);
      QVERIFY(asyncRes.ok);
      QCOMPARE(asyncRes.formattedText, QStringLiteral("int x = 1;\r\nreturn x;\r\n"));
    }
  }

  void testMappedFileLoaderEdgeCases() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    // 1. Non-existent path fails cleanly with diagnostic error string.
    {
      QString err;
      const auto res = MappedFileLoader::load(tempDir.filePath(QStringLiteral("does_not_exist.bin")), &err);
      QVERIFY(!res.has_value());
      QVERIFY(!err.isEmpty());
    }

    // 2. Empty 0-byte file succeeds with null data, size 0, and non-mmap backing.
    {
      const QString emptyPath = tempDir.filePath(QStringLiteral("empty.txt"));
      QFile f(emptyPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.close();

      QString err;
      const auto res = MappedFileLoader::load(emptyPath, &err);
      QVERIFY2(res.has_value(), qPrintable(err));
      QCOMPARE(res->size, size_t{0});
      QVERIFY(res->data == nullptr);
      QVERIFY(!res->is_memory_mapped);
      QVERIFY(err.isEmpty());
    }

    // 3. Unreadable file permissions fail cleanly with diagnostic error string (non-root only).
#ifndef _WIN32
    if (::geteuid() != 0) {
      const QString unreadablePath = tempDir.filePath(QStringLiteral("no_read.dat"));
      QFile f(unreadablePath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("secret\n");
      f.close();
      QVERIFY(QFile::setPermissions(unreadablePath, QFileDevice::Permissions{}));
      const auto restorePerms = qScopeGuard([&]() {
        QFile::setPermissions(unreadablePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
      });

      QString err;
      const auto res = MappedFileLoader::load(unreadablePath, &err);
      QVERIFY(!res.has_value());
      QVERIFY(!err.isEmpty());
    }
#endif

    // 4. Small file (< 64 KiB) loads into heap buffer; large file (>= 64 KiB) uses mmap and supports moves.
    {
      const QString smallPath = tempDir.filePath(QStringLiteral("small.cpp"));
      const QByteArray smallPayload("int main() { return 42; }\n");
      QFile f(smallPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write(smallPayload);
      f.close();

      QString err;
      auto res = MappedFileLoader::load(smallPath, &err);
      QVERIFY2(res.has_value(), qPrintable(err));
      QVERIFY(!res->is_memory_mapped);
      QCOMPARE(res->size, static_cast<size_t>(smallPayload.size()));
      QCOMPARE(std::memcmp(res->data, smallPayload.constData(), res->size), 0);
    }

    {
      const QString largePath = tempDir.filePath(QStringLiteral("large.dat"));
      const QByteArray largePayload(72 * 1024, 'G');
      QFile f(largePath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write(largePayload);
      f.close();

      QString err;
      auto res = MappedFileLoader::load(largePath, &err);
      QVERIFY2(res.has_value(), qPrintable(err));
      QVERIFY(res->is_memory_mapped);
      QCOMPARE(res->size, static_cast<size_t>(largePayload.size()));
      QCOMPARE(std::memcmp(res->data, largePayload.constData(), res->size), 0);

      // Verify move semantics transfer shared_ptr owner cleanly without double unmap.
      auto moved = std::move(*res);
      QVERIFY(res->owner == nullptr);
      QVERIFY(moved.owner != nullptr);
      QVERIFY(moved.is_memory_mapped);
      QCOMPARE(moved.size, static_cast<size_t>(largePayload.size()));
      QCOMPARE(moved.data[0], 'G');
      QCOMPARE(moved.data[moved.size - 1], 'G');
    }
  }
};

QTEST_MAIN(TestCodeFormatter)
#include "test_code_formatter.moc"
