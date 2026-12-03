/**
 * @file test_filesystem_resilience.cpp
 * @brief Headless QTest suite verifying SafeFileLoader guardrails against special files,
 *        symlink loops, oversized/binary files, malformed UTF-8 lossy saves, and atomic write failures.
 */

#include <sys/stat.h>
#include <unistd.h>

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDevice>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/utils/SafeFileLoader.hpp"
#include "../../src/core/utils/WorkspaceReplaceEngine.hpp"

using gridlock::core::utils::SafeFileLoader;
using gridlock::core::utils::SafeFileLoadOptions;
using gridlock::core::utils::SafeFileStatus;
using gridlock::core::utils::SafeFileWriteOptions;
using gridlock::core::utils::WorkspaceReplaceEngine;
using gridlock::core::utils::WorkspaceReplaceRequest;

class TestFilesystemResilience : public QObject {
    Q_OBJECT

private slots:
    void testNonBlockingSpecialFilesAndSymlinkLoops() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // 1. POSIX named pipe (FIFO) with no writer must never block open()/read().
        const QString fifoPath = tmpDir.filePath(QStringLiteral("blocking_pipe.fifo"));
        QCOMPARE(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600), 0);

        QElapsedTimer timer;
        timer.start();
        const auto fifoRes = SafeFileLoader::inspectAndRead(fifoPath);
        QVERIFY2(timer.elapsed() < 100, qPrintable(QStringLiteral("FIFO check took %1ms").arg(timer.elapsed())));
        QCOMPARE(fifoRes.status, SafeFileStatus::SpecialOrUnreadableFile);
        QVERIFY(!fifoRes.errorMessage.isEmpty());

        // 2. Character device /dev/zero must be rejected without reading.
        timer.restart();
        const auto devZeroRes = SafeFileLoader::inspectAndRead(QStringLiteral("/dev/zero"));
        QVERIFY2(timer.elapsed() < 100, qPrintable(QStringLiteral("/dev/zero check took %1ms").arg(timer.elapsed())));
        QCOMPARE(devZeroRes.status, SafeFileStatus::SpecialOrUnreadableFile);

        // 3. Broken symlink must return SpecialOrUnreadableFile quickly.
        const QString brokenLink = tmpDir.filePath(QStringLiteral("broken_link.cpp"));
        QCOMPARE(::symlink(QFile::encodeName(tmpDir.filePath(QStringLiteral("nonexistent_target.cpp"))).constData(),
                           QFile::encodeName(brokenLink).constData()),
                 0);
        timer.restart();
        const auto brokenRes = SafeFileLoader::inspectAndRead(brokenLink);
        QVERIFY(timer.elapsed() < 100);
        QCOMPARE(brokenRes.status, SafeFileStatus::SpecialOrUnreadableFile);

        // 4. Circular symlink chain (a -> b -> a) must return SpecialOrUnreadableFile (ELOOP).
        const QString loopA = tmpDir.filePath(QStringLiteral("loop_a.cpp"));
        const QString loopB = tmpDir.filePath(QStringLiteral("loop_b.cpp"));
        QCOMPARE(::symlink(QFile::encodeName(loopB).constData(), QFile::encodeName(loopA).constData()), 0);
        QCOMPARE(::symlink(QFile::encodeName(loopA).constData(), QFile::encodeName(loopB).constData()), 0);
        timer.restart();
        const auto loopRes = SafeFileLoader::inspectAndRead(loopA);
        QVERIFY(timer.elapsed() < 100);
        QCOMPARE(loopRes.status, SafeFileStatus::SpecialOrUnreadableFile);
    }

    void testOversizedSparseAndBinaryFileGuardrails() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // 1. Sparse 500 MB file must be rejected by size cap without allocating 500 MB.
        const QString sparsePath = tmpDir.filePath(QStringLiteral("huge_sparse.log"));
        {
            QFile sf(sparsePath);
            QVERIFY(sf.open(QIODevice::WriteOnly));
            QVERIFY(sf.resize(500LL * 1024 * 1024));
            sf.close();
        }
        QElapsedTimer timer;
        timer.start();
        const auto hugeRes = SafeFileLoader::inspectAndRead(sparsePath);
        QVERIFY2(timer.elapsed() < 100, qPrintable(QStringLiteral("Sparse check took %1ms").arg(timer.elapsed())));
        QCOMPARE(hugeRes.status, SafeFileStatus::FileTooLarge);
        QVERIFY(hugeRes.rawBytes.isEmpty());
        QVERIFY(hugeRes.fileSizeBytes >= 500LL * 1024 * 1024);

        // 2. Binary ELF-like file with embedded NUL bytes must be flagged as BinaryContentDetected.
        const QString binPath = tmpDir.filePath(QStringLiteral("sample_elf.bin"));
        {
            QFile bf(binPath);
            QVERIFY(bf.open(QIODevice::WriteOnly));
            QByteArray payload("\x7f""ELF\x02\x01\x01\x00\x00\x00\x00\x00""hello\x00world", 23);
            QCOMPARE(bf.write(payload), payload.size());
            bf.close();
        }
        const auto binRes = SafeFileLoader::inspectAndRead(binPath);
        QCOMPARE(binRes.status, SafeFileStatus::BinaryContentDetected);
        QVERIFY(binRes.isBinary);
        QVERIFY(!binRes.errorMessage.isEmpty());
    }

    void testMalformedUtf8AndLossySavePrevention() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        // 1. Invalid UTF-8 bytes (0xFF 0xFE and truncated 3-byte sequence 0xE2 0x82) must set hasInvalidUtf8.
        const QString badUtf8Path = tmpDir.filePath(QStringLiteral("bad_utf8.txt"));
        const QByteArray originalBytes = QByteArrayLiteral("int value = 1;\n")
                                         + QByteArray("\xFF\xFE", 2)
                                         + QByteArrayLiteral("\ntail ")
                                         + QByteArray("\xE2\x82", 2);
        {
            QFile f(badUtf8Path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(originalBytes), originalBytes.size());
            f.close();
        }

        const auto loaded = SafeFileLoader::inspectAndRead(badUtf8Path);
        QCOMPARE(loaded.status, SafeFileStatus::Ok);
        QVERIFY(loaded.hasInvalidUtf8);
        QCOMPARE(loaded.rawBytes, originalBytes);

        // Refusing silent lossy overwrite leaves original bytes untouched on disk.
        SafeFileWriteOptions strictOpts;
        strictOpts.sourceHadInvalidUtf8 = loaded.hasInvalidUtf8;
        strictOpts.allowLossyUtf8Overwrite = false;
        const auto refusedWrite = SafeFileLoader::writeTextAtomicChecked(badUtf8Path, loaded.text, strictOpts);
        QCOMPARE(refusedWrite.status, SafeFileStatus::LossySaveRefused);
        {
            QFile verify(badUtf8Path);
            QVERIFY(verify.open(QIODevice::ReadOnly));
            QCOMPARE(verify.readAll(), originalBytes);
        }

        // WorkspaceReplaceEngine must also skip malformed UTF-8 files so bulk replace never corrupts them.
        WorkspaceReplaceRequest req;
        req.workspaceRoot = tmpDir.path();
        req.query = QStringLiteral("value");
        req.replacement = QStringLiteral("renamed");
        const auto preview = WorkspaceReplaceEngine::preview(req);
        QVERIFY(preview.valid);
        QCOMPARE(preview.totalMatchCount, 0);

        // 2. Saving to a read-only (0444) file (even inside a writable directory or as root in CI) preserves original bytes.
        const QString roPath = tmpDir.filePath(QStringLiteral("readonly.cpp"));
        const QByteArray roOriginal("int immutable = 42;\n");
        {
            QFile f(roPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(roOriginal), roOriginal.size());
            f.close();
            QVERIFY(::chmod(QFile::encodeName(roPath).constData(), 0444) == 0);
        }
        const auto roFileRes = SafeFileLoader::writeTextAtomicChecked(roPath, QStringLiteral("int clobbered = 7;\n"));
        QCOMPARE(roFileRes.status, SafeFileStatus::WriteError);
        {
            QFile verify(roPath);
            QVERIFY(verify.open(QIODevice::ReadOnly));
            QCOMPARE(verify.readAll(), roOriginal);
        }
        // Writing into a read-only (0555) directory with a 0444 target must also return WriteError.
        const QString roSubDir = tmpDir.filePath(QStringLiteral("ro_dir"));
        QVERIFY(QDir().mkpath(roSubDir));
        const QString roDirFile = roSubDir + QStringLiteral("/locked.cpp");
        {
            QFile f(roDirFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(roOriginal), roOriginal.size());
            f.close();
            QVERIFY(::chmod(QFile::encodeName(roDirFile).constData(), 0444) == 0);
            QVERIFY(::chmod(QFile::encodeName(roSubDir).constData(), 0555) == 0);
        }
        const auto roWriteRes = SafeFileLoader::writeTextAtomicChecked(roDirFile, QStringLiteral("int mutated = 99;\n"));
        QCOMPARE(roWriteRes.status, SafeFileStatus::WriteError);
        if (::geteuid() != 0) {
            const auto roNewInLockedDir = SafeFileLoader::writeTextAtomicChecked(
                roSubDir + QStringLiteral("/new_file.cpp"), QStringLiteral("int blocked = 1;\n"));
            QCOMPARE(roNewInLockedDir.status, SafeFileStatus::WriteError);
        }
        QVERIFY(::chmod(QFile::encodeName(roSubDir).constData(), 0755) == 0);
        {
            QFile verify(roDirFile);
            QVERIFY(verify.open(QIODevice::ReadOnly));
            QCOMPARE(verify.readAll(), roOriginal);
        }

        // 3. Simulated ENOSPC / write failure cancels QSaveFile and preserves original bytes.
        const QString enospcPath = tmpDir.filePath(QStringLiteral("enospc_target.cpp"));
        {
            QFile f(enospcPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QCOMPARE(f.write(roOriginal), roOriginal.size());
            f.close();
        }
        SafeFileWriteOptions simFail;
        simFail.simulateWriteFailure = true;
        const auto failRes = SafeFileLoader::writeTextAtomicChecked(enospcPath, QStringLiteral("corrupted"), simFail);
        QCOMPARE(failRes.status, SafeFileStatus::WriteError);
        {
            QFile verify(enospcPath);
            QVERIFY(verify.open(QIODevice::ReadOnly));
            QCOMPARE(verify.readAll(), roOriginal);
        }
    }
};

QTEST_GUILESS_MAIN(TestFilesystemResilience)
#include "test_filesystem_resilience.moc"
