/**
 * @file SafeFileLoader.cpp
 * @brief Implementation of POSIX non-blocking file inspection, strict UTF-8 decoding, and atomic saves.
 */

#include "SafeFileLoader.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringDecoder>
#include <algorithm>

namespace gridlock::core::utils {
namespace {

QString describeSpecialMode(mode_t mode) {
  if (S_ISFIFO(mode)) return QStringLiteral("named pipe (FIFO)");
  if (S_ISSOCK(mode)) return QStringLiteral("Unix domain socket");
  if (S_ISCHR(mode)) return QStringLiteral("character device");
  if (S_ISBLK(mode)) return QStringLiteral("block device");
  if (S_ISDIR(mode)) return QStringLiteral("directory");
  return QStringLiteral("non-regular special file");
}

SafeFileLoadResult statRegularPath(const QString& filePath, qint64 maxBytes, bool allowTruncated) {
  SafeFileLoadResult res;
  if (filePath.trimmed().isEmpty()) {
    res.status = SafeFileStatus::NotFound;
    res.errorMessage = QStringLiteral("File path is empty.");
    return res;
  }

  const QByteArray nativePath = QFile::encodeName(filePath);
  struct stat lst {};
  if (::lstat(nativePath.constData(), &lst) != 0) {
    const int err = errno;
    res.status = (err == ENOENT) ? SafeFileStatus::NotFound : SafeFileStatus::SpecialOrUnreadableFile;
    res.errorMessage = (err == ELOOP)
                           ? QStringLiteral("Circular symbolic link detected (ELOOP).")
                           : QString::fromLocal8Bit(std::strerror(err));
    return res;
  }

  struct stat st = lst;
  if (S_ISLNK(lst.st_mode)) {
    if (::stat(nativePath.constData(), &st) != 0) {
      const int err = errno;
      res.status = SafeFileStatus::SpecialOrUnreadableFile;
      if (err == ELOOP) {
        res.errorMessage = QStringLiteral("Circular symbolic link detected (ELOOP).");
      } else if (err == ENOENT) {
        res.errorMessage = QStringLiteral("Broken symbolic link target does not exist.");
      } else {
        res.errorMessage = QString::fromLocal8Bit(std::strerror(err));
      }
      return res;
    }
  }

  if (!S_ISREG(st.st_mode)) {
    res.status = SafeFileStatus::SpecialOrUnreadableFile;
    res.errorMessage = QStringLiteral("Refused to open %1: %2.")
                           .arg(describeSpecialMode(st.st_mode), filePath);
    return res;
  }

  res.fileSizeBytes = static_cast<qint64>(st.st_size);
  if (!allowTruncated && maxBytes > 0 && res.fileSizeBytes > maxBytes) {
    res.status = SafeFileStatus::FileTooLarge;
    res.errorMessage = QStringLiteral("File size (%1 MiB) exceeds safe text limit (%2 MiB).")
                           .arg(static_cast<double>(res.fileSizeBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                           .arg(static_cast<double>(maxBytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return res;
  }

  res.status = SafeFileStatus::Ok;
  return res;
}

}  // namespace

SafeFileLoadResult SafeFileLoader::inspectRegularFile(const QString& filePath, qint64 maxBytes) {
  return statRegularPath(filePath, maxBytes, false);
}

SafeFileLoadResult SafeFileLoader::inspectAndRead(const QString& filePath,
                                                  const SafeFileLoadOptions& options) {
  SafeFileLoadResult res = statRegularPath(filePath, options.maxBytes, options.allowTruncatedPreview);
  if (!res.isOk()) return res;

  const QByteArray nativePath = QFile::encodeName(filePath);
  const int fd = ::open(nativePath.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    const int err = errno;
    res.status = (err == ENOENT) ? SafeFileStatus::NotFound : SafeFileStatus::SpecialOrUnreadableFile;
    res.errorMessage = QString::fromLocal8Bit(std::strerror(err));
    return res;
  }

  struct stat fst {};
  if (::fstat(fd, &fst) != 0 || !S_ISREG(fst.st_mode)) {
    ::close(fd);
    res.status = SafeFileStatus::SpecialOrUnreadableFile;
    res.errorMessage = QStringLiteral("Target changed to a non-regular file during open.");
    return res;
  }

  const qint64 liveSize = static_cast<qint64>(fst.st_size);
  res.fileSizeBytes = liveSize;
  if (!options.allowTruncatedPreview && options.maxBytes > 0 && liveSize > options.maxBytes) {
    ::close(fd);
    res.status = SafeFileStatus::FileTooLarge;
    res.errorMessage = QStringLiteral("File size (%1 MiB) exceeds safe text limit (%2 MiB).")
                           .arg(static_cast<double>(liveSize) / (1024.0 * 1024.0), 0, 'f', 1)
                           .arg(static_cast<double>(options.maxBytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return res;
  }

  const qint64 readCap = (options.maxBytes > 0) ? options.maxBytes : liveSize;
  const qint64 targetRead = (liveSize > 0 && readCap > 0) ? (std::min)(liveSize, readCap) : readCap;
  res.truncated = (options.allowTruncatedPreview && options.maxBytes > 0 && liveSize > options.maxBytes);

  QByteArray raw;
  if (targetRead > 0) raw.reserve(static_cast<qsizetype>(targetRead));

  char buf[65536];
  while (options.maxBytes <= 0 || raw.size() < options.maxBytes) {
    const size_t chunk = (options.maxBytes > 0)
                             ? static_cast<size_t>((std::min<qint64>)(sizeof(buf), options.maxBytes - raw.size()))
                             : sizeof(buf);
    const ssize_t n = ::read(fd, buf, chunk);
    if (n > 0) {
      raw.append(buf, static_cast<qsizetype>(n));
    } else if (n == 0) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      const int err = errno;
      ::close(fd);
      res.status = SafeFileStatus::ReadError;
      res.errorMessage = QString::fromLocal8Bit(std::strerror(err));
      return res;
    }
  }
  if (options.maxBytes > 0 && raw.size() == options.maxBytes) {
    char probeByte = 0;
    ssize_t extra = 0;
    do {
      extra = ::read(fd, &probeByte, 1);
    } while (extra < 0 && errno == EINTR);
    if (extra < 0) {
      const int err = errno;
      ::close(fd);
      res.status = SafeFileStatus::ReadError;
      res.errorMessage = QString::fromLocal8Bit(std::strerror(err));
      return res;
    }
    if (extra > 0) {
      if (!options.allowTruncatedPreview) {
        ::close(fd);
        res.status = SafeFileStatus::FileTooLarge;
        res.errorMessage = QStringLiteral("File exceeds safe text limit (%1 bytes).")
                               .arg(options.maxBytes);
        return res;
      }
      res.truncated = true;
    }
  }
  ::close(fd);

  res.rawBytes = std::move(raw);
  if (!res.rawBytes.isEmpty() &&
      std::memchr(res.rawBytes.constData(), '\0', static_cast<size_t>(res.rawBytes.size())) != nullptr) {
    res.isBinary = true;
    if (!options.allowBinary) {
      res.status = SafeFileStatus::BinaryContentDetected;
      res.errorMessage = QStringLiteral("Binary content detected (embedded NUL byte).");
      return res;
    }
  }

  QByteArrayView payload(res.rawBytes);
  if (payload.size() >= 3 &&
      static_cast<unsigned char>(payload[0]) == 0xEF &&
      static_cast<unsigned char>(payload[1]) == 0xBB &&
      static_cast<unsigned char>(payload[2]) == 0xBF) {
    res.hasBom = true;
    payload = payload.sliced(3);
  }

  QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
  QString decoded = decoder.decode(payload);
  res.hasInvalidUtf8 = decoder.hasError();
  if (res.hasInvalidUtf8 && !options.allowInvalidUtf8) {
    res.status = SafeFileStatus::ReadError;
    res.errorMessage = QStringLiteral("File contains invalid UTF-8 byte sequences.");
    return res;
  }

  if (options.normalizeCrLf) {
    decoded.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  }
  res.text = std::move(decoded);
  res.status = SafeFileStatus::Ok;
  return res;
}

SafeFileWriteResult SafeFileLoader::writeAtomicChecked(const QString& filePath,
                                                       const QByteArray& bytes,
                                                       const SafeFileWriteOptions& options) {
  SafeFileWriteResult res;
  if (filePath.trimmed().isEmpty()) {
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = QStringLiteral("Target file path is empty.");
    return res;
  }
  if (options.sourceHadInvalidUtf8 && !options.allowLossyUtf8Overwrite) {
    res.status = SafeFileStatus::LossySaveRefused;
    res.errorMessage = QStringLiteral(
        "Refused lossy save: file originally contained invalid UTF-8 bytes and saving would replace them with U+FFFD.");
    return res;
  }

  // Reject overwriting special files, circular symlinks, or read-only targets (even as root in CI).
  const QByteArray nativePath = QFile::encodeName(filePath);
  struct stat lst {};
  if (::lstat(nativePath.constData(), &lst) == 0) {
    struct stat st = lst;
    bool targetExists = true;
    if (S_ISLNK(lst.st_mode)) {
      if (::stat(nativePath.constData(), &st) != 0) {
        if (errno != ENOENT) {
          res.status = SafeFileStatus::SpecialOrUnreadableFile;
          res.errorMessage = QString::fromLocal8Bit(std::strerror(errno));
          return res;
        }
        targetExists = false;
      }
    }
    if (targetExists && !S_ISREG(st.st_mode)) {
      res.status = SafeFileStatus::SpecialOrUnreadableFile;
      res.errorMessage = QStringLiteral("Refused to write to %1.").arg(describeSpecialMode(st.st_mode));
      return res;
    }
    if (targetExists &&
        ((st.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) == 0 || !QFileInfo(filePath).isWritable())) {
      res.status = SafeFileStatus::WriteError;
      res.errorMessage = QStringLiteral("Target file is read-only.");
      return res;
    }
  } else if (errno == ELOOP) {
    res.status = SafeFileStatus::SpecialOrUnreadableFile;
    res.errorMessage = QStringLiteral("Circular symbolic link detected (ELOOP).");
    return res;
  }

  const QString parentDir = QFileInfo(filePath).absolutePath();
  const QFileInfo parentInfo(parentDir);
  struct stat pst {};
  const bool parentStatOk = (::stat(QFile::encodeName(parentDir).constData(), &pst) == 0);
  if (!parentInfo.exists() || !parentInfo.isDir() || !parentInfo.isWritable() ||
      (parentStatOk && (pst.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) == 0)) {
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = QStringLiteral("Parent directory does not exist or is not writable.");
    return res;
  }

  QSaveFile saveFile(filePath);
  if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = saveFile.errorString();
    return res;
  }

  if (options.simulateWriteFailure) {
    saveFile.cancelWriting();
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = QStringLiteral("Simulated write failure (ENOSPC).");
    return res;
  }

  const qint64 written = saveFile.write(bytes);
  if (written != bytes.size()) {
    saveFile.cancelWriting();
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = saveFile.errorString().isEmpty()
                           ? QStringLiteral("Short write (%1 of %2 bytes).").arg(written).arg(bytes.size())
                           : saveFile.errorString();
    return res;
  }

  if (!saveFile.commit()) {
    res.status = SafeFileStatus::WriteError;
    res.errorMessage = saveFile.errorString();
    return res;
  }

  res.status = SafeFileStatus::Ok;
  res.bytesWritten = written;
  return res;
}

SafeFileWriteResult SafeFileLoader::writeTextAtomicChecked(const QString& filePath,
                                                           const QString& text,
                                                           const SafeFileWriteOptions& options) {
  QByteArray payload;
  if (options.preserveUtf8Bom) {
    payload.append("\xEF\xBB\xBF", 3);
  }
  payload.append(text.toUtf8());
  return writeAtomicChecked(filePath, payload, options);
}

}  // namespace gridlock::core::utils
