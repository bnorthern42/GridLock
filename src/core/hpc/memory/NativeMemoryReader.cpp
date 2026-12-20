/**
 * @file NativeMemoryReader.cpp
 * @brief Implementation of Linux `process_vm_readv` cross-process memory transfers.
 */

#include "NativeMemoryReader.hpp"
#include "MemoryBoundsValidator.hpp"

#ifdef __linux__
#include <sys/uio.h>
#endif

#include <cerrno>
#include <cstring>

#include <QDebug>

/**
 * @brief Transfers @p count IEEE-754 doubles from @p targetPid at @p baseAddress.
 *
 * Constructs single-element local and remote `iovec` descriptors and invokes the
 * Linux `process_vm_readv` syscall to copy directly between virtual address spaces.
 */
std::vector<double> NativeMemoryReader::readDoubles(pid_t targetPid,
                                                    uintptr_t baseAddress,
                                                    size_t count) {
  std::vector<double> result;
  if (count == 0 || targetPid <= 0 ||
      count > gridlock::hpc::MemoryBoundsValidator::MAX_SAFE_IPC_BYTES / sizeof(double)) {
    return result;
  }
  std::string boundsErr;
  if (!gridlock::hpc::MemoryBoundsValidator::validateBounds(
          baseAddress, gridlock::hpc::MemoryBoundsValidator::MAX_SAFE_IPC_BYTES,
          0, count * sizeof(double), boundsErr)) {
    return result;
  }

  // Pre-allocate destination buffer for the kernel to populate directly.
  result.resize(count);

#ifdef __linux__
  // Describe the destination buffer in the debugger's own address space.
  struct iovec local[1];
  local[0].iov_base = result.data();
  local[0].iov_len = count * sizeof(double);

  // Describe the source buffer in the target MPI rank's address space.
  struct iovec remote[1];
  remote[0].iov_base = reinterpret_cast<void*>(baseAddress);
  remote[0].iov_len = count * sizeof(double);

  // Perform a single kernel-assisted cross-process memory copy.
  const ssize_t bytesRead = process_vm_readv(targetPid, local, 1, remote, 1, 0);

  if (bytesRead < 0) {
    qDebug() << "[NativeMemory] process_vm_readv failed. Errno:" << errno << "-"
             << strerror(errno);
    return std::vector<double>();
  }

  // Reject partial reads so callers never visualize half-populated arrays.
  if (static_cast<size_t>(bytesRead) != count * sizeof(double)) {
    qDebug() << "[NativeMemory] process_vm_readv partial read. Expected:"
             << (count * sizeof(double)) << "Got:" << bytesRead;
    return std::vector<double>();
  }
#else
  throw std::runtime_error("NativeMemoryReader is only supported on Linux");
#endif

  return result;
}

NativeMemoryReader::NativeReadResult NativeMemoryReader::readBytesDetailed(pid_t targetPid,
                                                                           uintptr_t baseAddress,
                                                                           size_t byteCount) {
  NativeReadResult out;
  if (byteCount == 0 || targetPid <= 0) {
    out.errorCode = EINVAL;
    out.errorDetail = (targetPid <= 0) ? "Invalid PID" : "Zero byte length";
    return out;
  }
  std::string boundsErr;
  if (!gridlock::hpc::MemoryBoundsValidator::validateBounds(
          baseAddress, gridlock::hpc::MemoryBoundsValidator::MAX_SAFE_IPC_BYTES,
          0, byteCount, boundsErr)) {
    out.errorCode = EINVAL;
    out.errorDetail = boundsErr.empty() ? "Invalid address" : boundsErr;
    return out;
  }

  out.bytes.resize(byteCount);

#ifdef __linux__
  struct iovec local[1];
  local[0].iov_base = out.bytes.data();
  local[0].iov_len = byteCount;

  struct iovec remote[1];
  remote[0].iov_base = reinterpret_cast<void*>(baseAddress);
  remote[0].iov_len = byteCount;

  errno = 0;
  const ssize_t bytesRead = process_vm_readv(targetPid, local, 1, remote, 1, 0);
  if (bytesRead < 0) {
    out.errorCode = errno;
    out.bytes.clear();
    switch (out.errorCode) {
      case EPERM: out.errorDetail = "EPERM"; break;
      case ESRCH: out.errorDetail = "ESRCH"; break;
      case EFAULT: out.errorDetail = "EFAULT"; break;
      case EINVAL: out.errorDetail = "EINVAL"; break;
      default:
        out.errorDetail = std::string("errno=") + std::to_string(out.errorCode) + " (" + strerror(out.errorCode) + ")";
        break;
    }
    return out;
  }
  out.bytesRead = static_cast<size_t>(bytesRead);
  if (out.bytesRead != byteCount) {
    out.partialRead = true;
    out.bytes.resize(out.bytesRead);
    out.errorDetail = "Partial read (" + std::to_string(out.bytesRead) + "/" + std::to_string(byteCount) + ")";
    return out;
  }
#else
  out.errorCode = ENOSYS;
  out.bytes.clear();
  out.errorDetail = "process_vm_readv unsupported on this platform";
#endif
  return out;
}

std::vector<uint8_t> NativeMemoryReader::readBytes(pid_t targetPid,
                                                   uintptr_t baseAddress,
                                                   size_t byteCount) {
  NativeReadResult res = readBytesDetailed(targetPid, baseAddress, byteCount);
  if (!res.ok()) {
    qDebug() << "[NativeMemory] process_vm_readv (bytes) failed:" << QString::fromStdString(res.errorDetail);
    return {};
  }
  return std::move(res.bytes);
}
