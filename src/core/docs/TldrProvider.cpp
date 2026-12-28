/**
 * @file TldrProvider.cpp
 * @brief Implementation of safe offline-first tldr-pages lookup, parser, async CLI fallback, and HTML renderer.
 */

#include "TldrProvider.hpp"

#include "../process/TrustedProcessRunner.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace gridlock::core::docs {

namespace {

constexpr qint64 kMaxTldrPageBytes = 1024LL * 1024LL;
constexpr int kMaxCommandTokens = 6;

bool isAllowedCommandChar(QChar ch) {
  const char16_t u = ch.unicode();
  if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')) return true;
  return u == '_' || u == '.' || u == '+' || u == ':' || u == '-';
}

bool containsControlOrNul(const QString& text) {
  for (qsizetype i = 0; i < text.size(); ++i) {
    const char16_t u = text.at(i).unicode();
    if (u < 0x20u || u == 0x7Fu) return true;
  }
  return false;
}

void appendCandidateRootVariants(QStringList& out, const QString& baseDir) {
  const QString trimmed = baseDir.trimmed();
  if (trimmed.isEmpty()) return;
  const QDir d(trimmed);
  const QStringList variants = {
      d.absolutePath(),
      d.filePath(QStringLiteral("pages")),
      d.filePath(QStringLiteral("tldr-pages/pages")),
      d.filePath(QStringLiteral("tldr-pages")),
  };
  for (const QString& v : variants) {
    const QString clean = QDir::cleanPath(v);
    if (!clean.isEmpty() && !out.contains(clean)) {
      out.append(clean);
    }
  }
}

QStringList platformSearchOrder(const QString& normalizedPlatform) {
  QStringList order;
  const QString host = TldrProvider::hostPlatform();
  if (normalizedPlatform.isEmpty() || normalizedPlatform == QLatin1String("auto")) {
    order << host;
    if (!order.contains(QStringLiteral("common"))) order << QStringLiteral("common");
    return order;
  }
  order << normalizedPlatform;
  if (normalizedPlatform != QLatin1String("common")) {
    order << QStringLiteral("common");
  }
  return order;
}

QStringList localizedPageRootVariants(const QString& rootPath) {
  QStringList roots;
  const QFileInfo rootFi(rootPath);
  if (!rootFi.exists() || !rootFi.isDir()) return roots;

  // Prefer localized sibling `pages.<lang>` only when rootPath ends with `/pages`.
  if (rootFi.fileName() == QLatin1String("pages")) {
    const QString localeName = QLocale::system().name();  // e.g. "en_US" or "fr_FR"
    const QString langOnly = localeName.section(QLatin1Char('_'), 0, 0).toLower();
    const QDir parentDir = rootFi.dir();
    if (!localeName.isEmpty() && langOnly != QLatin1String("en") && langOnly != QLatin1String("c")) {
      const QString fullLoc = parentDir.filePath(QStringLiteral("pages.%1").arg(localeName));
      if (QFileInfo::exists(fullLoc)) roots << fullLoc;
      const QString shortLoc = parentDir.filePath(QStringLiteral("pages.%1").arg(langOnly));
      if (QFileInfo::exists(shortLoc) && !roots.contains(shortLoc)) roots << shortLoc;
    }
  }
  roots << rootPath;
  return roots;
}

bool readConfinedPageFile(const QString& rootDir,
                          const QString& platformDir,
                          const QString& fileName,
                          QString* outContent,
                          QString* outCanonicalPath) {
  const QString canonRoot = QFileInfo(rootDir).canonicalFilePath();
  if (canonRoot.isEmpty()) return false;
  const QString candidatePath =
      QDir(rootDir).filePath(platformDir + QLatin1Char('/') + fileName);
  const QFileInfo fi(candidatePath);
  if (!fi.exists() || !fi.isFile() || fi.size() <= 0 || fi.size() > kMaxTldrPageBytes) {
    return false;
  }
  const QString canonFile = fi.canonicalFilePath();
  if (canonFile.isEmpty() || !canonFile.startsWith(canonRoot + QLatin1Char('/'))) {
    return false;
  }
  QFile f(canonFile);
  if (!f.open(QIODevice::ReadOnly)) return false;
  const QByteArray bytes = f.read(kMaxTldrPageBytes + 1);
  if (bytes.size() > kMaxTldrPageBytes) return false;
  if (outContent) *outContent = QString::fromUtf8(bytes);
  if (outCanonicalPath) *outCanonicalPath = canonFile;
  return true;
}

QString extractValidHttpUrl(const QString& line) {
  static const QRegularExpression kAngleUrlRx(QStringLiteral("<(https?://[^>\\s\"']+)>"));
  if (const auto m = kAngleUrlRx.match(line); m.hasMatch()) {
    const QUrl u(m.captured(1));
    if (u.isValid() && (u.scheme() == QLatin1String("http") || u.scheme() == QLatin1String("https"))) {
      return u.toString(QUrl::FullyEncoded);
    }
  }
  static const QRegularExpression kBareUrlRx(QStringLiteral("(https?://[^\\s<>\"']+)"));
  if (const auto m = kBareUrlRx.match(line); m.hasMatch()) {
    const QUrl u(m.captured(1));
    if (u.isValid() && (u.scheme() == QLatin1String("http") || u.scheme() == QLatin1String("https"))) {
      return u.toString(QUrl::FullyEncoded);
    }
  }
  return {};
}

QString sanitizeCssAttrValue(const QString& raw) {
  QString out;
  out.reserve(raw.size());
  for (qsizetype i = 0; i < raw.size(); ++i) {
    const QChar ch = raw.at(i);
    if (ch == QLatin1Char('"')) {
      out += QLatin1Char('\'');
    } else if (ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('\r') ||
               ch == QLatin1Char('\n')) {
      continue;
    } else if (ch == QLatin1Char('&')) {
      out += QStringLiteral("&amp;");
    } else {
      out += ch;
    }
  }
  return out;
}

QString escapeHtmlAttrValue(const QString& raw) {
  QString out = raw.toHtmlEscaped();
  out.replace(QLatin1Char('\''), QStringLiteral("&#39;"));
  return out;
}

QString renderSegmentsHtml(const QVector<TldrCommandSegment>& segments, const TldrThemeColors& colors) {
  QString out;
  const QString phBg = colors.isDark ? QStringLiteral("rgba(245, 158, 11, 0.16)")
                                     : QStringLiteral("rgba(180, 83, 9, 0.12)");
  const QString phFg = sanitizeCssAttrValue(colors.isDark ? colors.warningHex : colors.accentHex);
  for (const auto& seg : segments) {
    const QString escaped = seg.text.toHtmlEscaped();
    if (seg.isPlaceholder) {
      out += QStringLiteral(
                 "<span class=\"tldr-placeholder\" style=\"color:%1;background:%2;"
                 "padding:0 3px;border-radius:3px;font-weight:600;\">%3</span>")
                 .arg(phFg, phBg, escaped);
    } else {
      out += escaped;
    }
  }
  return out;
}

}  // namespace

QString docsManualProviderToString(DocsManualProvider provider) {
  switch (provider) {
    case DocsManualProvider::TldrFallbackMan:
      return QStringLiteral("tldr_fallback_man");
    case DocsManualProvider::TldrOnly:
      return QStringLiteral("tldr");
    case DocsManualProvider::Man:
    default:
      return QStringLiteral("man");
  }
}

DocsManualProvider docsManualProviderFromString(const QString& raw) {
  const QString key = raw.trimmed().toLower();
  if (key == QLatin1String("tldr_fallback_man") || key == QLatin1String("tldr-fallback-man")) {
    return DocsManualProvider::TldrFallbackMan;
  }
  if (key == QLatin1String("tldr") || key == QLatin1String("tldr_only")) {
    return DocsManualProvider::TldrOnly;
  }
  return DocsManualProvider::Man;
}

bool TldrProvider::validateAndNormalizeCommand(const QString& rawCommand, QString* outNormalized) {
  if (outNormalized) outNormalized->clear();
  if (rawCommand.isEmpty() || rawCommand.size() > kMaxCommandLength) return false;
  if (containsControlOrNul(rawCommand)) return false;

  const QString trimmed = rawCommand.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > kMaxCommandLength) return false;
  if (trimmed.startsWith(QLatin1Char('-'))) return false;

  const QStringList rawTokens = trimmed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  if (rawTokens.isEmpty() || rawTokens.size() > kMaxCommandTokens) return false;

  for (const QString& tok : rawTokens) {
    if (tok.isEmpty() || tok.startsWith(QLatin1Char('-'))) return false;
    if (tok.contains(QStringLiteral(".."))) return false;
    for (qsizetype i = 0; i < tok.size(); ++i) {
      if (!isAllowedCommandChar(tok.at(i))) return false;
    }
  }

  const QString normalized = rawTokens.join(QLatin1Char(' '));
  if (normalized.size() > kMaxCommandLength) return false;
  if (outNormalized) *outNormalized = normalized;
  return true;
}

QString TldrProvider::normalizePlatform(const QString& rawPlatform) {
  const QString key = rawPlatform.trimmed().toLower();
  for (const QString& allowed : supportedPlatforms()) {
    if (key == allowed) return allowed;
  }
  return QStringLiteral("auto");
}

QString TldrProvider::hostPlatform() {
#if defined(Q_OS_MACOS)
  return QStringLiteral("osx");
#elif defined(Q_OS_WIN)
  return QStringLiteral("windows");
#elif defined(Q_OS_FREEBSD)
  return QStringLiteral("freebsd");
#elif defined(Q_OS_OPENBSD)
  return QStringLiteral("openbsd");
#elif defined(Q_OS_NETBSD)
  return QStringLiteral("netbsd");
#else
  return QStringLiteral("linux");
#endif
}

QStringList TldrProvider::supportedPlatforms() {
  return {
      QStringLiteral("auto"),
      QStringLiteral("linux"),
      QStringLiteral("common"),
      QStringLiteral("osx"),
      QStringLiteral("windows"),
      QStringLiteral("freebsd"),
      QStringLiteral("netbsd"),
      QStringLiteral("openbsd"),
      QStringLiteral("sunos"),
      QStringLiteral("android"),
  };
}

QString TldrProvider::stripAnsiEscapes(const QString& raw) {
  static const QRegularExpression kAnsiCsiRx(QStringLiteral("\x1B\\[[0-9;?]*[ -/]*[@-~]"));
  static const QRegularExpression kAnsiOscRx(QStringLiteral("\x1B\\][^\x07\x1B]*(?:\x07|\x1B\\\\)"));
  QString out = raw;
  out.remove(kAnsiOscRx);
  out.remove(kAnsiCsiRx);
  out.remove(QLatin1Char('\r'));
  return out;
}

QVector<TldrCommandSegment> TldrProvider::parseCommandSegments(const QString& rawCommand) {
  QVector<TldrCommandSegment> out;
  auto pushSegment = [&out](const QString& text, bool isPlaceholder) {
    if (text.isEmpty()) return;
    if (!out.isEmpty() && out.back().isPlaceholder == isPlaceholder) {
      out.back().text += text;
    } else {
      out.append(TldrCommandSegment{text, isPlaceholder});
    }
  };

  const qsizetype n = rawCommand.size();
  qsizetype i = 0;
  bool inPlaceholder = false;
  int nestedSingleBraces = 0;
  QString buf;

  while (i < n) {
    // Handle tldr-pages escaped double braces `\{\{` and `\}\}` -> literal `{{` / `}}`.
    if (i + 3 < n && rawCommand.at(i) == QLatin1Char('\\') &&
        rawCommand.at(i + 1) == QLatin1Char('{') &&
        rawCommand.at(i + 2) == QLatin1Char('\\') &&
        rawCommand.at(i + 3) == QLatin1Char('{')) {
      buf += QStringLiteral("{{");
      i += 4;
      continue;
    }
    if (i + 3 < n && rawCommand.at(i) == QLatin1Char('\\') &&
        rawCommand.at(i + 1) == QLatin1Char('}') &&
        rawCommand.at(i + 2) == QLatin1Char('\\') &&
        rawCommand.at(i + 3) == QLatin1Char('}')) {
      buf += QStringLiteral("}}");
      i += 4;
      continue;
    }

    if (!inPlaceholder) {
      if (i + 1 < n && rawCommand.at(i) == QLatin1Char('{') &&
          rawCommand.at(i + 1) == QLatin1Char('{')) {
        pushSegment(buf, false);
        buf.clear();
        inPlaceholder = true;
        nestedSingleBraces = 0;
        i += 2;
        continue;
      }
      buf += rawCommand.at(i);
      ++i;
    } else {
      const QChar c = rawCommand.at(i);
      if (c == QLatin1Char('{')) {
        ++nestedSingleBraces;
        buf += c;
        ++i;
      } else if (c == QLatin1Char('}')) {
        if (nestedSingleBraces > 0) {
          --nestedSingleBraces;
          buf += c;
          ++i;
        } else if (i + 1 < n && rawCommand.at(i + 1) == QLatin1Char('}')) {
          pushSegment(buf, true);
          buf.clear();
          inPlaceholder = false;
          i += 2;
        } else {
          buf += c;
          ++i;
        }
      } else {
        buf += c;
        ++i;
      }
    }
  }

  if (!buf.isEmpty()) {
    if (inPlaceholder) {
      // Unclosed `{{` is treated conservatively as literal text.
      pushSegment(QStringLiteral("{{") + buf, false);
    } else {
      pushSegment(buf, false);
    }
  }
  return out;
}

TldrPage TldrProvider::parseTldrMarkdown(const QString& markdown,
                                         const QString& fallbackTitle,
                                         const QString& platform) {
  TldrPage page;
  page.platform = platform;
  QString pendingDesc;

  const QStringList lines = markdown.split(QLatin1Char('\n'));
  for (QString rawLine : lines) {
    if (rawLine.endsWith(QLatin1Char('\r'))) rawLine.chop(1);
    const QString line = rawLine.trimmed();
    if (line.isEmpty()) continue;

    if (line.startsWith(QStringLiteral("# ")) && page.title.isEmpty()) {
      page.title = line.mid(2).trimmed();
      continue;
    }
    if (line.startsWith(QLatin1Char('>'))) {
      const QString desc = line.mid(1).trimmed();
      if (!desc.isEmpty()) {
        const QString url = extractValidHttpUrl(desc);
        if (desc.startsWith(QStringLiteral("More information:"), Qt::CaseInsensitive) && !url.isEmpty()) {
          if (!page.seeAlsoLinks.contains(url)) page.seeAlsoLinks.append(url);
        } else {
          page.descriptionLines.append(desc);
          if (!url.isEmpty() && !page.seeAlsoLinks.contains(url)) {
            page.seeAlsoLinks.append(url);
          }
        }
      }
      continue;
    }
    if (line.startsWith(QStringLiteral("- "))) {
      pendingDesc = line.mid(2).trimmed();
      if (pendingDesc.endsWith(QLatin1Char(':'))) pendingDesc.chop(1);
      continue;
    }
    if (line.startsWith(QLatin1Char('`')) && line.endsWith(QLatin1Char('`')) && line.size() >= 2) {
      const QString inner = line.mid(1, line.size() - 2);
      TldrExample ex;
      ex.description = pendingDesc;
      ex.segments = parseCommandSegments(inner);
      for (const auto& seg : ex.segments) ex.commandPlain += seg.text;
      page.examples.append(std::move(ex));
      pendingDesc.clear();
      continue;
    }
  }

  if (page.title.isEmpty()) page.title = fallbackTitle;
  return page;
}

TldrPage TldrProvider::parseTldrPlainText(const QString& plainText,
                                          const QString& fallbackTitle,
                                          const QString& platform) {
  const QString cleaned = stripAnsiEscapes(plainText);
  // If the CLI happens to return CommonMark tldr format, parse it directly.
  if (cleaned.trimmed().startsWith(QStringLiteral("# ")) && cleaned.contains(QLatin1Char('`'))) {
    TldrPage mdPage = parseTldrMarkdown(cleaned, fallbackTitle, platform);
    mdPage.fromCliFallback = true;
    return mdPage;
  }

  TldrPage page;
  page.title = fallbackTitle;
  page.platform = platform;
  page.rawPlainText = cleaned.trimmed();
  page.fromCliFallback = true;

  QString pendingDesc;
  bool seenExample = false;
  const QStringList lines = cleaned.split(QLatin1Char('\n'));
  for (const QString& rawLine : lines) {
    const QString trimmed = rawLine.trimmed();
    if (trimmed.isEmpty()) continue;

    if (trimmed.startsWith(QStringLiteral("- ")) || trimmed.startsWith(QStringLiteral("• "))) {
      seenExample = true;
      pendingDesc = trimmed.mid(2).trimmed();
      if (pendingDesc.endsWith(QLatin1Char(':'))) pendingDesc.chop(1);
      continue;
    }
    if (!pendingDesc.isEmpty() && (rawLine.startsWith(QLatin1Char(' ')) || rawLine.startsWith(QLatin1Char('\t')))) {
      TldrExample ex;
      ex.description = pendingDesc;
      ex.segments = parseCommandSegments(trimmed);
      for (const auto& seg : ex.segments) ex.commandPlain += seg.text;
      page.examples.append(std::move(ex));
      pendingDesc.clear();
      continue;
    }
    if (!seenExample) {
      if (trimmed.compare(fallbackTitle, Qt::CaseInsensitive) == 0) {
        page.title = trimmed;
      } else {
        const QString url = extractValidHttpUrl(trimmed);
        if (trimmed.startsWith(QStringLiteral("More information:"), Qt::CaseInsensitive) && !url.isEmpty()) {
          if (!page.seeAlsoLinks.contains(url)) page.seeAlsoLinks.append(url);
        } else {
          page.descriptionLines.append(trimmed);
        }
      }
    }
  }
  return page;
}

QStringList TldrProvider::candidateCacheRoots(const TldrLookupOptions& options) {
  QStringList roots;
  if (!options.customCacheDir.trimmed().isEmpty()) {
    appendCandidateRootVariants(roots, options.customCacheDir);
  }
  if (options.skipStandardCacheDirs) {
    return roots;
  }

  const QString envCache = qEnvironmentVariable("TLDR_CACHE_DIR").trimmed();
  if (!envCache.isEmpty()) {
    appendCandidateRootVariants(roots, envCache);
  }

  const QString xdgCache = qEnvironmentVariable("XDG_CACHE_HOME").trimmed();
  const QString xdgData = qEnvironmentVariable("XDG_DATA_HOME").trimmed();
  const QString home = QDir::homePath();

  const QString cacheBase = xdgCache.isEmpty() ? QDir(home).filePath(QStringLiteral(".cache")) : xdgCache;
  const QString dataBase = xdgData.isEmpty() ? QDir(home).filePath(QStringLiteral(".local/share")) : xdgData;

  appendCandidateRootVariants(roots, QDir(cacheBase).filePath(QStringLiteral("tealdeer/tldr-pages/pages")));
  appendCandidateRootVariants(roots, QDir(cacheBase).filePath(QStringLiteral("tealdeer/tldr-pages")));
  appendCandidateRootVariants(roots, QDir(cacheBase).filePath(QStringLiteral("tlrc/pages")));
  appendCandidateRootVariants(roots, QDir(cacheBase).filePath(QStringLiteral("tldr/pages")));
  appendCandidateRootVariants(roots, QDir(dataBase).filePath(QStringLiteral("tldr/pages")));
  appendCandidateRootVariants(roots, QDir(home).filePath(QStringLiteral(".tldr/cache/pages")));
  appendCandidateRootVariants(roots, QDir(home).filePath(QStringLiteral(".tldr/tldr/pages")));
  return roots;
}

TldrLookupResult TldrProvider::lookupCachedPage(const QString& rawCommand,
                                                const TldrLookupOptions& options) {
  TldrLookupResult result;
  if (!validateAndNormalizeCommand(rawCommand, &result.normalizedCommand)) {
    result.invalidQuery = true;
    result.errorMessage = QStringLiteral("Invalid command name (must not start with '-' or contain path/shell characters).");
    return result;
  }

  const QString normPlatform = normalizePlatform(options.platform);
  const QStringList platforms = platformSearchOrder(normPlatform);
  const QString slugLower = QString(result.normalizedCommand).replace(QLatin1Char(' '), QLatin1Char('-')).toLower();
  const QString slugExact = QString(result.normalizedCommand).replace(QLatin1Char(' '), QLatin1Char('-'));

  QStringList candidateFiles;
  candidateFiles << (slugLower + QStringLiteral(".md"));
  if (slugExact != slugLower) candidateFiles << (slugExact + QStringLiteral(".md"));

  const QStringList roots = candidateCacheRoots(options);
  for (const QString& baseRoot : roots) {
    for (const QString& root : localizedPageRootVariants(baseRoot)) {
      for (const QString& plat : platforms) {
        for (const QString& fileName : candidateFiles) {
          QString mdContent;
          QString canonPath;
          if (readConfinedPageFile(root, plat, fileName, &mdContent, &canonPath)) {
            result.found = true;
            result.page = parseTldrMarkdown(mdContent, result.normalizedCommand, plat);
            result.page.sourcePath = canonPath;
            return result;
          }
        }
      }
    }
  }

  return result;
}

std::shared_ptr<process::ProcessHandle> TldrProvider::lookupAsync(
    const QString& rawCommand,
    const TldrLookupOptions& options,
    process::IProcessRunner* runner,
    std::function<void(TldrLookupResult)> onDone) {
  TldrLookupResult cached = lookupCachedPage(rawCommand, options);
  if (cached.invalidQuery || cached.found) {
    if (onDone) onDone(std::move(cached));
    return std::make_shared<process::ProcessHandle>();
  }

  const QString exe = options.customExecutable.trimmed().isEmpty()
                          ? QStringLiteral("tldr")
                          : options.customExecutable.trimmed();
  if (containsControlOrNul(exe)) {
    cached.cliFailed = true;
    cached.errorMessage = QStringLiteral("Configured tldr executable path contains invalid characters.");
    if (onDone) onDone(std::move(cached));
    return std::make_shared<process::ProcessHandle>();
  }

  process::IProcessRunner* effectiveRunner =
      runner ? runner : &process::TrustedProcessRunner::sharedDefault();

  process::ProcessRequest req;
  req.program = exe;
  const QString normPlat = normalizePlatform(options.platform);
  if (normPlat != QLatin1String("auto")) {
    req.args << QStringLiteral("--platform") << normPlat;
  }
  req.args.append(cached.normalizedCommand.split(QLatin1Char(' '), Qt::SkipEmptyParts));
  req.extraEnv.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
  req.trustPolicy = process::ProcessTrustPolicy::SystemToolReadOnly;
  req.localePolicy = process::ProcessLocalePolicy::MachineParseUtf8;
  req.timeoutMs = 8000;
  req.maxStdoutBytes = kMaxTldrPageBytes;
  req.maxStderrBytes = 256LL * 1024LL;

  const QString normalizedCmd = cached.normalizedCommand;
  return effectiveRunner->runAsync(req, [normalizedCmd, normPlat, onDone = std::move(onDone)](
                                            process::ProcessResult procRes) mutable {
    TldrLookupResult out;
    out.normalizedCommand = normalizedCmd;
    if (procRes.canceled) {
      out.cliFailed = true;
      out.errorMessage = QStringLiteral("Lookup canceled.");
      if (onDone) onDone(std::move(out));
      return;
    }
    if (!procRes.started) {
      out.binaryMissing = true;
      out.errorMessage = procRes.errorString.trimmed().isEmpty()
                             ? QStringLiteral("Local 'tldr' executable was not found.")
                             : procRes.errorString.trimmed();
      if (onDone) onDone(std::move(out));
      return;
    }
    const QString stdoutText = stripAnsiEscapes(QString::fromUtf8(procRes.stdoutBytes)).trimmed();
    const QString stderrText = stripAnsiEscapes(QString::fromUtf8(procRes.stderrBytes)).trimmed();
    if (procRes.succeeded() && !stdoutText.isEmpty()) {
      const QString platTag = (normPlat == QLatin1String("auto")) ? QStringLiteral("cli") : normPlat;
      out.page = parseTldrPlainText(stdoutText, normalizedCmd, platTag);
      out.found = out.page.isValid();
    } else {
      out.cliFailed = true;
      out.errorMessage = !stderrText.isEmpty()
                             ? stderrText
                             : (!procRes.errorString.trimmed().isEmpty()
                                    ? procRes.errorString.trimmed()
                                    : QStringLiteral("No tldr entry found for '%1'.").arg(normalizedCmd));
    }
    if (onDone) onDone(std::move(out));
  });
}

QString TldrProvider::renderTldrPageHtml(const TldrPage& page,
                                         const TldrThemeColors& colors,
                                         bool showOpenManLink) {
  const QString titleEsc = page.title.toHtmlEscaped();
  const QString platEsc = page.platform.isEmpty() ? QStringLiteral("common") : page.platform.toHtmlEscaped();
  const QString encodedCmd = escapeHtmlAttrValue(QString::fromUtf8(QUrl::toPercentEncoding(page.title)));
  const QString canvasHex = sanitizeCssAttrValue(colors.canvasHex);
  const QString surfaceHex = sanitizeCssAttrValue(colors.surfaceHex);
  const QString borderHex = sanitizeCssAttrValue(colors.borderHex);
  const QString textHex = sanitizeCssAttrValue(colors.textHex);
  const QString mutedTextHex = sanitizeCssAttrValue(colors.mutedTextHex);
  const QString accentHex = sanitizeCssAttrValue(colors.accentHex);
  const QString altRowHex = sanitizeCssAttrValue(colors.altRowHex);
  const QString uiFontCss = sanitizeCssAttrValue(colors.uiFontCss);
  const QString codeFontCss = sanitizeCssAttrValue(colors.codeFontCss);

  QString html;
  html += QStringLiteral("<html><body style=\"margin:0;padding:12px 16px;background:%1;color:%2;font-family:%3;\">")
              .arg(canvasHex, textHex, uiFontCss);

  // Header row with title, platform pill, and optional "Open full man page" action link.
  html += QStringLiteral(
              "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\" style=\"border-bottom:1px solid %1;margin-bottom:10px;\">"
              "<tr><td style=\"padding-bottom:8px;\">"
              "<span style=\"font-size:16pt;font-weight:700;color:%2;\">%3</span>"
              "&nbsp;&nbsp;<span style=\"font-size:8.5pt;font-weight:600;color:%4;background:%5;"
              "border:1px solid %1;padding:1px 6px;border-radius:3px;\">tldr &middot; %6</span>"
              "</td>")
              .arg(borderHex, textHex, titleEsc, accentHex, surfaceHex, platEsc);

  if (showOpenManLink && !page.title.isEmpty()) {
    html += QStringLiteral(
                "<td align=\"right\" style=\"padding-bottom:8px;white-space:nowrap;\">"
                "<a href=\"tldr-open-man:%1\" style=\"color:%2;text-decoration:none;font-size:9pt;font-weight:600;\">"
                "Open full man page &rarr;</a></td>")
                .arg(encodedCmd, accentHex);
  }
  html += QStringLiteral("</tr></table>");

  // Summary description lines.
  if (!page.descriptionLines.isEmpty()) {
    html += QStringLiteral("<div style=\"margin-bottom:12px;color:%1;font-size:10pt;\">")
                .arg(mutedTextHex);
    for (const QString& desc : page.descriptionLines) {
      html += QStringLiteral("<div style=\"margin:2px 0;\">%1</div>").arg(desc.toHtmlEscaped());
    }
    html += QStringLiteral("</div>");
  }

  // Structured command examples with per-example Copy links.
  if (!page.examples.isEmpty()) {
    for (int i = 0; i < page.examples.size(); ++i) {
      const auto& ex = page.examples.at(i);
      const QString descEsc = ex.description.isEmpty()
                                  ? QStringLiteral("Example %1").arg(i + 1)
                                  : ex.description.toHtmlEscaped();
      const QString cmdHtml = renderSegmentsHtml(ex.segments, colors);
      html += QStringLiteral(
                  "<div style=\"margin-bottom:10px;padding:8px 10px;background:%1;"
                  "border:1px solid %2;border-radius:4px;\">"
                  "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr>"
                  "<td style=\"color:%3;font-size:9.5pt;font-weight:600;padding-bottom:4px;\">%4</td>"
                  "<td align=\"right\" style=\"padding-bottom:4px;white-space:nowrap;\">"
                  "<a href=\"tldr-copy:%5\" style=\"color:%6;text-decoration:none;font-size:8.5pt;font-weight:600;\">"
                  "[Copy]</a></td></tr></table>"
                  "<div style=\"background:%7;border:1px solid %2;border-radius:3px;padding:6px 8px;"
                  "font-family:%8;font-size:9.5pt;color:%3;\"><code>%9</code></div>"
                  "</div>")
                  .arg(surfaceHex, borderHex, textHex, descEsc, QString::number(i),
                       accentHex, altRowHex, codeFontCss, cmdHtml);
    }
  } else if (!page.rawPlainText.isEmpty()) {
    html += QStringLiteral(
                "<pre style=\"background:%1;border:1px solid %2;border-radius:4px;padding:10px;"
                "font-family:%3;color:%4;white-space:pre-wrap;\">%5</pre>")
                .arg(surfaceHex, borderHex, codeFontCss,
                     textHex, page.rawPlainText.toHtmlEscaped());
  }

  // Validated external "More information" links.
  if (!page.seeAlsoLinks.isEmpty()) {
    html += QStringLiteral("<div style=\"margin-top:10px;padding-top:8px;border-top:1px solid %1;font-size:9pt;color:%2;\">"
                           "More information: ")
                .arg(borderHex, mutedTextHex);
    for (int i = 0; i < page.seeAlsoLinks.size(); ++i) {
      if (i > 0) html += QStringLiteral(" &middot; ");
      const QString safeUrl = escapeHtmlAttrValue(page.seeAlsoLinks.at(i));
      html += QStringLiteral("<a href=\"%1\" style=\"color:%2;\">%1</a>").arg(safeUrl, accentHex);
    }
    html += QStringLiteral("</div>");
  }

  html += QStringLiteral("</body></html>");
  return html;
}

QString TldrProvider::renderTldrNotFoundHtml(const QString& command,
                                             const QString& detail,
                                             const TldrThemeColors& colors,
                                             bool showOpenManLink) {
  const QString cmdEsc = command.toHtmlEscaped();
  const QString encodedCmd = escapeHtmlAttrValue(QString::fromUtf8(QUrl::toPercentEncoding(command)));
  const QString canvasHex = sanitizeCssAttrValue(colors.canvasHex);
  const QString surfaceHex = sanitizeCssAttrValue(colors.surfaceHex);
  const QString borderHex = sanitizeCssAttrValue(colors.borderHex);
  const QString textHex = sanitizeCssAttrValue(colors.textHex);
  const QString mutedTextHex = sanitizeCssAttrValue(colors.mutedTextHex);
  const QString accentHex = sanitizeCssAttrValue(colors.accentHex);
  const QString warningHex = sanitizeCssAttrValue(colors.warningHex);
  const QString uiFontCss = sanitizeCssAttrValue(colors.uiFontCss);

  QString html;
  html += QStringLiteral(
              "<html><body style=\"margin:0;padding:16px;background:%1;color:%2;font-family:%3;\">"
              "<div style=\"background:%4;border:1px solid %5;border-radius:6px;padding:14px 16px;\">"
              "<div style=\"font-size:12pt;font-weight:700;color:%6;margin-bottom:6px;\">"
              "Page not found in tldr cache</div>"
              "<p style=\"margin:4px 0 8px 0;color:%2;\">No tldr command examples found for <code>%7</code>.</p>")
              .arg(canvasHex, textHex, uiFontCss,
                   surfaceHex, borderHex, warningHex, cmdEsc);

  if (!detail.trimmed().isEmpty()) {
    html += QStringLiteral("<p style=\"margin:4px 0 8px 0;color:%1;font-size:9pt;\">%2</p>")
                .arg(mutedTextHex, detail.trimmed().toHtmlEscaped());
  }

  html += QStringLiteral(
              "<ul style=\"margin:6px 0 10px 18px;color:%1;font-size:9.5pt;\">"
              "<li>Run <code>tldr --update</code> in a terminal to populate or refresh your local cache.</li>"
              "<li>Or configure a custom local tldr pages folder under <b>Preferences &rarr; Docsets &amp; Manuals</b>.</li>"
              "</ul>")
              .arg(mutedTextHex);

  if (showOpenManLink && !command.trimmed().isEmpty()) {
    html += QStringLiteral(
                "<div style=\"margin-top:8px;\">"
                "<a href=\"tldr-open-man:%1\" style=\"color:%2;font-weight:600;text-decoration:none;\">"
                "Open full man page for %3 &rarr;</a></div>")
                .arg(encodedCmd, accentHex, cmdEsc);
  }

  html += QStringLiteral("</div></body></html>");
  return html;
}

QString TldrProvider::prependFallbackNoticeHtml(const QString& manHtml,
                                                const QString& noticeText,
                                                const TldrThemeColors& colors) {
  if (noticeText.trimmed().isEmpty()) return manHtml;
  const QString banner = QStringLiteral(
                             "<div style=\"margin:0 0 10px 0;padding:6px 10px;background:%1;"
                             "border:1px solid %2;border-left:3px solid %3;border-radius:3px;"
                             "color:%4;font-family:%5;font-size:9pt;\">%6</div>")
                             .arg(sanitizeCssAttrValue(colors.surfaceHex),
                                  sanitizeCssAttrValue(colors.borderHex),
                                  sanitizeCssAttrValue(colors.accentHex),
                                  sanitizeCssAttrValue(colors.mutedTextHex),
                                  sanitizeCssAttrValue(colors.uiFontCss),
                                  noticeText.toHtmlEscaped());

  static const QRegularExpression kBodyOpenRx(QStringLiteral("(<body\\b[^>]*>)"),
                                              QRegularExpression::CaseInsensitiveOption);
  if (const auto m = kBodyOpenRx.match(manHtml); m.hasMatch()) {
    QString out = manHtml;
    out.insert(m.capturedEnd(1), banner);
    return out;
  }
  return banner + manHtml;
}

}  // namespace gridlock::core::docs
