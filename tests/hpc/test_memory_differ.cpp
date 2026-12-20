/**
 * @file test_memory_differ.cpp
 * @brief Unit tests for MemoryDiffer and NativeMemoryReader cross-process memory operations.
 *
 * Exercises identical buffers, single-byte flips, multi-region diffs, mismatched mapped
 * regions (partial reads), empty/invalid inputs, and Linux process_vm_readv error paths
 * (EPERM, ESRCH, EFAULT, invalid PID/address, and partial read rejection).
 */

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#ifdef __linux__
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <QScopeGuard>
#include <QtTest/QtTest>

#include "../../src/core/hpc/memory/MemoryBoundsValidator.hpp"
#include "../../src/core/hpc/memory/MemoryDiffer.hpp"
#include "../../src/core/hpc/memory/NativeMemoryReader.hpp"

using gridlock::core::hpc::CompareResult;
using gridlock::core::hpc::MemoryDiffer;
using gridlock::hpc::MemoryBoundsValidator;

namespace {

#ifdef __linux__
bool writeByteExact(int fd, char b) {
  ssize_t n = -1;
  do {
    n = ::write(fd, &b, 1);
  } while (n == -1 && errno == EINTR);
  return n == 1;
}

bool readByteExact(int fd, char* out) {
  ssize_t n = -1;
  do {
    n = ::read(fd, out, 1);
  } while (n == -1 && errno == EINTR);
  return n == 1;
}
#endif

}  // namespace

class TestMemoryDifferAndReader : public QObject {
  Q_OBJECT

 private slots:
  void testMemoryDifferGuardsAndEmptyBuffers() {
    uint8_t localBuf[64] = {};
    const pid_t selfPid =
#ifdef __linux__
        ::getpid();
#else
        1;
#endif

    // Empty length returns failure with empty buffers.
    const CompareResult emptyRes = MemoryDiffer::compareMemory(selfPid, selfPid, localBuf, 0);
    QVERIFY(!emptyRes.success);
    QVERIFY(emptyRes.baselineBuffer.empty());
    QVERIFY(emptyRes.targetBuffer.empty());
    QVERIFY(emptyRes.diffMask.empty());

    // Invalid PIDs (<= 0) rejected before syscall.
    QVERIFY(!MemoryDiffer::compareMemory(0, selfPid, localBuf, 16).success);
    QVERIFY(!MemoryDiffer::compareMemory(selfPid, 0, localBuf, 16).success);
    QVERIFY(!MemoryDiffer::compareMemory(-1, -2, localBuf, 16).success);

    // Null and low guard-page addresses rejected via MemoryBoundsValidator.
    QVERIFY(!MemoryDiffer::compareMemory(selfPid, selfPid, nullptr, 16).success);
    QVERIFY(!MemoryDiffer::compareMemory(selfPid, selfPid, reinterpret_cast<void*>(0x100), 16).success);
    QVERIFY(!MemoryDiffer::compareMemory(selfPid, selfPid, reinterpret_cast<void*>(0xfff), 16).success);

    // Oversized length exceeding MAX_SAFE_IPC_BYTES rejected without allocation.
    QVERIFY(!MemoryDiffer::compareMemory(
                 selfPid, selfPid, localBuf, MemoryBoundsValidator::MAX_SAFE_IPC_BYTES + 1u)
                 .success);
  }

  void testMemoryDifferIdenticalSingleFlipMultiRegionAndMismatchedSizes() {
#ifdef __linux__
    const long rawPageSize = ::sysconf(_SC_PAGESIZE);
    QVERIFY(rawPageSize > 0);
    const size_t pageSize = static_cast<size_t>(rawPageSize);
    const size_t totalBytes = pageSize * 2u;

    void* rawMap = ::mmap(nullptr, totalBytes, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    QVERIFY(rawMap != MAP_FAILED);
    auto unmapGuard = qScopeGuard([&]() { (void)::munmap(rawMap, totalBytes); });

    auto* buf = static_cast<uint8_t*>(rawMap);
    for (size_t i = 0; i < totalBytes; ++i) {
      buf[i] = static_cast<uint8_t>(i & 0xFFu);
    }

    // 1. Identical buffers (self vs self): zero differing bytes.
    const CompareResult selfRes = MemoryDiffer::compareMemory(::getpid(), ::getpid(), buf, 256);
    QVERIFY(selfRes.success);
    QCOMPARE(selfRes.baselineBuffer.size(), size_t{256});
    QCOMPARE(selfRes.targetBuffer.size(), size_t{256});
    QCOMPARE(selfRes.diffMask.size(), size_t{256});
    for (size_t i = 0; i < 256; ++i) {
      QCOMPARE(selfRes.baselineBuffer[i], static_cast<uint8_t>(i & 0xFFu));
      QCOMPARE(selfRes.targetBuffer[i], selfRes.baselineBuffer[i]);
      QVERIFY(!selfRes.diffMask[i]);
    }

    // 2. Cross-process diffs via forked child sharing the exact virtual address `buf`.
    int p2c[2] = {-1, -1};
    int c2p[2] = {-1, -1};
    QCOMPARE(::pipe(p2c), 0);
    QCOMPARE(::pipe(c2p), 0);

    const pid_t childPid = ::fork();
    QVERIFY(childPid >= 0);

    if (childPid == 0) {
      // Child process: strictly async-signal-safe POSIX operations only.
      (void)::close(p2c[1]);
      (void)::close(c2p[0]);

      char cmd = 0;
      // Phase A: single-byte flip at offset 42.
      buf[42] ^= 0x01u;
      (void)writeByteExact(c2p[1], 'A');
      if (!readByteExact(p2c[0], &cmd)) ::_exit(1);

      // Phase B: multi-region diffs at [0..7], [64..79], and [240..255] (restore 42 first).
      buf[42] ^= 0x01u;
      for (size_t i = 0; i < 8; ++i) buf[i] ^= 0xFFu;
      for (size_t i = 64; i < 80; ++i) buf[i] = static_cast<uint8_t>(buf[i] + 17u);
      for (size_t i = 240; i < 256; ++i) buf[i] ^= 0x5Au;
      (void)writeByteExact(c2p[1], 'B');
      if (!readByteExact(p2c[0], &cmd)) ::_exit(1);

      // Phase C: shrink child's readable mapping to 1 page (mismatched readable size vs parent's 2 pages).
      (void)::mprotect(buf + pageSize, pageSize, PROT_NONE);
      (void)writeByteExact(c2p[1], 'C');
      (void)readByteExact(p2c[0], &cmd);

      (void)::close(p2c[0]);
      (void)::close(c2p[1]);
      ::_exit(0);
    }

    (void)::close(p2c[0]);
    (void)::close(c2p[1]);
    auto cleanupChild = qScopeGuard([&]() {
      (void)writeByteExact(p2c[1], 'Q');
      (void)::close(p2c[1]);
      (void)::close(c2p[0]);
      int status = 0;
      (void)::waitpid(childPid, &status, 0);
    });

    // Phase A verification: single-byte flip at offset 42.
    char ack = 0;
    QVERIFY(readByteExact(c2p[0], &ack));
    QCOMPARE(ack, 'A');
    const CompareResult singleFlip = MemoryDiffer::compareMemory(::getpid(), childPid, buf, 256);
    QVERIFY(singleFlip.success);
    for (size_t i = 0; i < 256; ++i) {
      if (i == 42) {
        QVERIFY(singleFlip.diffMask[i]);
        QCOMPARE(singleFlip.targetBuffer[i], static_cast<uint8_t>(singleFlip.baselineBuffer[i] ^ 0x01u));
      } else {
        QVERIFY(!singleFlip.diffMask[i]);
      }
    }

    // Phase B verification: three disjoint diff regions [0..7], [64..79], [240..255].
    QVERIFY(writeByteExact(p2c[1], 'N'));
    QVERIFY(readByteExact(c2p[0], &ack));
    QCOMPARE(ack, 'B');
    const CompareResult multiRegion = MemoryDiffer::compareMemory(::getpid(), childPid, buf, 256);
    QVERIFY(multiRegion.success);
    size_t diffCount = 0;
    for (size_t i = 0; i < 256; ++i) {
      const bool expectedDiff = (i < 8) || (i >= 64 && i < 80) || (i >= 240 && i < 256);
      QCOMPARE(static_cast<bool>(multiRegion.diffMask[i]), expectedDiff);
      if (multiRegion.diffMask[i]) ++diffCount;
    }
    QCOMPARE(diffCount, size_t{8 + 16 + 16});

    // Phase C verification: mismatched mapped sizes (parent 2 pages, child 1 page -> partial read rejected).
    QVERIFY(writeByteExact(p2c[1], 'N'));
    QVERIFY(readByteExact(c2p[0], &ack));
    QCOMPARE(ack, 'C');
    const CompareResult mismatched = MemoryDiffer::compareMemory(::getpid(), childPid, buf, totalBytes);
    QVERIFY(!mismatched.success);
#else
    QSKIP("MemoryDiffer requires Linux process_vm_readv");
#endif
  }

  void testNativeMemoryReaderErrorPathsAndPartialReads() {
#ifdef __linux__
    const pid_t selfPid = ::getpid();
    std::vector<double> sampleDoubles = {-3.5, 0.0, 42.25, std::numeric_limits<double>::infinity()};
    const uintptr_t validAddr = reinterpret_cast<uintptr_t>(sampleDoubles.data());

    // 1. Happy path: exact bytes and doubles from self process.
    const auto readD = NativeMemoryReader::readDoubles(selfPid, validAddr, sampleDoubles.size());
    QCOMPARE(readD.size(), sampleDoubles.size());
    for (size_t i = 0; i < sampleDoubles.size(); ++i) {
      QCOMPARE(readD[i], sampleDoubles[i]);
    }
    const auto readB = NativeMemoryReader::readBytes(selfPid, validAddr, sampleDoubles.size() * sizeof(double));
    QCOMPARE(readB.size(), sampleDoubles.size() * sizeof(double));
    QCOMPARE(std::memcmp(readB.data(), sampleDoubles.data(), readB.size()), 0);

    // 2. Invalid PIDs (<= 0), zero counts, and oversized counts exceeding MAX_SAFE_IPC_BYTES.
    QVERIFY(NativeMemoryReader::readBytes(0, validAddr, 16).empty());
    QVERIFY(NativeMemoryReader::readBytes(-1, validAddr, 16).empty());
    QVERIFY(NativeMemoryReader::readDoubles(0, validAddr, 2).empty());
    QVERIFY(NativeMemoryReader::readDoubles(-42, validAddr, 2).empty());
    QVERIFY(NativeMemoryReader::readBytes(selfPid, validAddr, 0).empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, validAddr, 0).empty());
    QVERIFY(NativeMemoryReader::readBytes(selfPid, validAddr, MemoryBoundsValidator::MAX_SAFE_IPC_BYTES + 1u).empty());
    QVERIFY(NativeMemoryReader::readDoubles(
                selfPid, validAddr, (MemoryBoundsValidator::MAX_SAFE_IPC_BYTES / sizeof(double)) + 1u)
                .empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, validAddr, std::numeric_limits<size_t>::max()).empty());

    // 3. Invalid / guard-page / address-wraparound base addresses.
    QVERIFY(NativeMemoryReader::readBytes(selfPid, 0x0, 16).empty());
    QVERIFY(NativeMemoryReader::readBytes(selfPid, 0xfff, 16).empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, 0x100, 2).empty());
    QVERIFY(NativeMemoryReader::readBytes(selfPid, std::numeric_limits<uintptr_t>::max() - 4u, 16).empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, std::numeric_limits<uintptr_t>::max() - 4u, 2).empty());

    // 4. ESRCH: fork and immediately reap a short-lived child to obtain a guaranteed dead PID.
    pid_t deadPid = ::fork();
    QVERIFY(deadPid >= 0);
    if (deadPid == 0) {
      ::_exit(0);
    }
    int status = 0;
    QCOMPARE(::waitpid(deadPid, &status, 0), deadPid);
    QVERIFY(::kill(deadPid, 0) == -1 && errno == ESRCH);
    QVERIFY(NativeMemoryReader::readBytes(deadPid, validAddr, 16).empty());
    QVERIFY(NativeMemoryReader::readDoubles(deadPid, validAddr, 2).empty());

    // 5. EPERM: reading init (PID 1) as non-root fails cleanly with empty return.
    if (::geteuid() != 0) {
      QVERIFY(NativeMemoryReader::readBytes(1, validAddr, 16).empty());
      QVERIFY(NativeMemoryReader::readDoubles(1, validAddr, 2).empty());
    }

    // 6. EFAULT and partial read rejection across a readable page + PROT_NONE guard page.
    const long rawPageSize = ::sysconf(_SC_PAGESIZE);
    QVERIFY(rawPageSize > 0);
    const size_t pageSize = static_cast<size_t>(rawPageSize);
    void* twoPages = ::mmap(nullptr, pageSize * 2u, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    QVERIFY(twoPages != MAP_FAILED);
    auto unmapTwo = qScopeGuard([&]() { (void)::munmap(twoPages, pageSize * 2u); });

    std::memset(twoPages, 0xAB, pageSize);
    const uintptr_t page0Addr = reinterpret_cast<uintptr_t>(twoPages);
    const uintptr_t page1Addr = page0Addr + pageSize;
    QCOMPARE(::mprotect(reinterpret_cast<void*>(page1Addr), pageSize, PROT_NONE), 0);

    // Pure EFAULT starting on PROT_NONE page.
    QVERIFY(NativeMemoryReader::readBytes(selfPid, page1Addr, 64).empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, page1Addr, 8).empty());

    // Partial read spanning page0 (readable) into page1 (PROT_NONE): kernel returns partial
    // byte count < requested, which NativeMemoryReader must reject as empty.
    const uintptr_t straddleAddr = page1Addr - 32u;
    QVERIFY(NativeMemoryReader::readBytes(selfPid, straddleAddr, 64u).empty());
    QVERIFY(NativeMemoryReader::readDoubles(selfPid, straddleAddr, 8u).empty());
#else
    QSKIP("NativeMemoryReader is only supported on Linux");
#endif
  }
};

int run_memory_differ(int argc, char** argv) {
  TestMemoryDifferAndReader tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_memory_differ.moc"
