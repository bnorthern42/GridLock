/**
 * @file MakeAutotoolsDetector.cpp
 * @brief Implementation of pure filesystem Make/Autotools detection, static Makefile parsing,
 *        GNU Make database parsing, Autotools help/config.status parsing, and settings persistence.
 */

#include "MakeAutotoolsDetector.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>

#include <sstream>
#include <toml++/toml.hpp>

namespace gridlock::core {

namespace {

QString cleanCanonOrAbs(const QString& path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) return {};
  const QFileInfo fi(trimmed);
  if (fi.exists() && !fi.canonicalFilePath().isEmpty()) {
    return QDir::cleanPath(fi.canonicalFilePath());
  }
  return QDir::cleanPath(fi.absoluteFilePath());
}

QString findMakefileInDir(const QDir& dir) {
  for (const QString& name : {QStringLiteral("GNUmakefile"), QStringLiteral("makefile"), QStringLiteral("Makefile")}) {
    if (dir.exists(name)) return cleanCanonOrAbs(dir.filePath(name));
  }
  return {};
}

QString findConfigureAcInDir(const QDir& dir) {
  for (const QString& name : {QStringLiteral("configure.ac"), QStringLiteral("configure.in")}) {
    if (dir.exists(name)) return cleanCanonOrAbs(dir.filePath(name));
  }
  return {};
}

bool fileContainsAcConfigSubdirs(const QString& configureAcPath) {
  if (configureAcPath.isEmpty()) return false;
  QFile f(configureAcPath);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
  const QString text = QString::fromUtf8(f.read(256 * 1024));
  return text.contains(QStringLiteral("AC_CONFIG_SUBDIRS"));
}

bool isSpecialMakeTarget(const QString& name) {
  static const QSet<QString> kSpecial = {
      QStringLiteral(".PHONY"),        QStringLiteral(".SUFFIXES"),
      QStringLiteral(".DEFAULT"),      QStringLiteral(".PRECIOUS"),
      QStringLiteral(".INTERMEDIATE"), QStringLiteral(".SECONDARY"),
      QStringLiteral(".SECONDEXPANSION"), QStringLiteral(".DELETE_ON_ERROR"),
      QStringLiteral(".IGNORE"),       QStringLiteral(".LOW_RESOLUTION_TIME"),
      QStringLiteral(".SILENT"),       QStringLiteral(".EXPORT_ALL_VARIABLES"),
      QStringLiteral(".NOTPARALLEL"),  QStringLiteral(".ONESHELL"),
      QStringLiteral(".POSIX"),        QStringLiteral(".NOEXPORT"),
      QStringLiteral(".MAKE"),
  };
  return kSpecial.contains(name);
}

QString stripMakeComment(const QString& line) {
  bool inSingle = false;
  bool inDouble = false;
  for (int i = 0; i < line.size(); ++i) {
    const QChar c = line.at(i);
    if (c == QLatin1Char('\\') && i + 1 < line.size()) {
      ++i;
      continue;
    }
    if (c == QLatin1Char('\'') && !inDouble) inSingle = !inSingle;
    else if (c == QLatin1Char('"') && !inSingle) inDouble = !inDouble;
    else if (c == QLatin1Char('#') && !inSingle && !inDouble) {
      return line.left(i);
    }
  }
  return line;
}

void parseStaticFileRec(const QString& filePath,
                        int depth,
                        int maxDepth,
                        QSet<QString>& visited,
                        QSet<QString>& phonyTargets,
                        QHash<QString, int>& targetIndexByName,
                        QHash<QString, int>& varIndexByName,
                        MakeParseResult* out) {
  if (depth > maxDepth) {
    out->warnings.append(QStringLiteral("Max include recursion depth (%1) reached at %2").arg(maxDepth).arg(filePath));
    return;
  }
  const QString canon = cleanCanonOrAbs(filePath);
  if (canon.isEmpty() || visited.contains(canon)) return;
  QFile f(canon);
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;

  visited.insert(canon);
  if (depth > 0) out->includedFiles.append(canon);

  const QDir baseDir = QFileInfo(canon).dir();
  QTextStream in(&f);
  int lineNo = 0;
  QString logicalLine;
  int logicalStartLine = 0;

  static const QRegularExpression kIncludeRe(QStringLiteral("^\\s*(?:-?include|sinclude)\\s+(.+)$"));
  static const QRegularExpression kVarRe(
      QStringLiteral("^\\s*(?:(?:export|override)\\s+)*([A-Za-z_][A-Za-z0-9_.-]*)\\s*(:?:=|\\?=|\\+=|=)(.*)$"));
  static const QRegularExpression kRuleRe(QStringLiteral("^([^\\t:=#]+?):(?!=)(.*)$"));

  auto processLogicalLine = [&](const QString& raw, int startLine) {
    if (raw.startsWith(QLatin1Char('\t'))) return;  // Recipe line.
    const QString noComment = stripMakeComment(raw);
    const QString trimmed = noComment.trimmed();
    if (trimmed.isEmpty()) return;

    // 1. include / -include / sinclude directives
    if (const auto incMatch = kIncludeRe.match(noComment); incMatch.hasMatch()) {
      const QStringList pats = incMatch.captured(1).split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
      for (const QString& rawPat : pats) {
        if (rawPat.contains(QLatin1Char('$'))) continue;  // Dynamic variable include cannot be expanded statically.
        if (rawPat.contains(QLatin1Char('*')) || rawPat.contains(QLatin1Char('?'))) {
          const QFileInfo patFi(baseDir.filePath(rawPat));
          const QStringList matches = patFi.dir().entryList({patFi.fileName()}, QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
          for (const QString& m : matches) {
            parseStaticFileRec(patFi.dir().filePath(m), depth + 1, maxDepth, visited, phonyTargets,
                               targetIndexByName, varIndexByName, out);
          }
        } else {
          const QString incPath = QDir::isAbsolutePath(rawPat) ? rawPat : baseDir.filePath(rawPat);
          if (QFileInfo::exists(incPath)) {
            parseStaticFileRec(incPath, depth + 1, maxDepth, visited, phonyTargets,
                               targetIndexByName, varIndexByName, out);
          }
        }
      }
      return;
    }

    // 2. Variable assignments (VAR = / := / ?= / +=)
    if (const auto vm = kVarRe.match(noComment); vm.hasMatch()) {
      const QString name = vm.captured(1).trimmed();
      const QString val = vm.captured(3).trimmed();
      if (!name.isEmpty()) {
        MakeVariableInfo info;
        info.name = name;
        info.value = val;
        info.definingFile = canon;
        info.definingLine = startLine;
        info.origin = QStringLiteral("static");
        if (const auto it = varIndexByName.constFind(name); it != varIndexByName.constEnd()) {
          out->variables[*it] = std::move(info);
        } else {
          varIndexByName.insert(name, out->variables.size());
          out->variables.append(std::move(info));
        }
      }
      return;
    }

    // 3. Explicit target rules (lhs: deps)
    if (const auto rm = kRuleRe.match(noComment); rm.hasMatch()) {
      const QString lhs = rm.captured(1).trimmed();
      QString rhs = rm.captured(2);
      if (const int semi = rhs.indexOf(QLatin1Char(';')); semi >= 0) {
        rhs = rhs.left(semi);
      }
      if (rhs.startsWith(QLatin1Char(':'))) rhs = rhs.mid(1);  // Double-colon rule `foo:: bar`.
      const QStringList deps = rhs.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
      const QStringList targets = lhs.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);

      for (const QString& t : targets) {
        if (t == QLatin1String(".PHONY")) {
          for (const QString& d : deps) {
            if (!d.contains(QLatin1Char('$')) && !d.contains(QLatin1Char('%'))) {
              phonyTargets.insert(d);
            }
          }
          continue;
        }
        if (t.isEmpty() || t.contains(QLatin1Char('%')) || t.contains(QLatin1Char('$')) ||
            isSpecialMakeTarget(t) || t.startsWith(QLatin1Char('.'))) {
          continue;
        }
        if (const auto it = targetIndexByName.constFind(t); it != targetIndexByName.constEnd()) {
          for (const QString& d : deps) {
            if (!out->targets[*it].prerequisites.contains(d)) out->targets[*it].prerequisites.append(d);
          }
        } else {
          MakeTargetInfo ti;
          ti.name = t;
          ti.prerequisites = deps;
          ti.definingFile = canon;
          ti.definingLine = startLine;
          ti.isPhony = phonyTargets.contains(t);
          ti.isStatic = true;
          targetIndexByName.insert(t, out->targets.size());
          out->targets.append(std::move(ti));
        }
      }
    }
  };

  while (!in.atEnd()) {
    ++lineNo;
    QString line = in.readLine();
    if (logicalLine.isEmpty()) logicalStartLine = lineNo;
    if (line.endsWith(QLatin1Char('\\'))) {
      line.chop(1);
      logicalLine.append(line);
      logicalLine.append(QLatin1Char(' '));
      continue;
    }
    logicalLine.append(line);
    processLogicalLine(logicalLine, logicalStartLine);
    logicalLine.clear();
  }
  if (!logicalLine.isEmpty()) {
    processLogicalLine(logicalLine, logicalStartLine);
  }
}

QString resolveRelativeFile(const QString& raw, const QString& baseDir) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty() || QDir::isAbsolutePath(trimmed) || baseDir.isEmpty()) return QDir::cleanPath(trimmed);
  return QDir::cleanPath(QDir(baseDir).filePath(trimmed));
}

}  // namespace

QString MakeAutotoolsDetector::projectKindLabel(MakeAutotoolsProjectKind kind) {
  switch (kind) {
    case MakeAutotoolsProjectKind::PlainMake: return QStringLiteral("Plain Make");
    case MakeAutotoolsProjectKind::AutotoolsUnconfigured: return QStringLiteral("Autotools (Unconfigured)");
    case MakeAutotoolsProjectKind::AutotoolsConfigured: return QStringLiteral("Autotools (Configured)");
    case MakeAutotoolsProjectKind::None:
    default: return QStringLiteral("None");
  }
}

MakeAutotoolsDetection MakeAutotoolsDetector::detectProject(const QString& targetPath,
                                                            const QString& workspaceRoot,
                                                            const QString& configuredBuildDir) {
  MakeAutotoolsDetection det;
  const QString wsClean = cleanCanonOrAbs(workspaceRoot);
  const QString rawStart = targetPath.trimmed().isEmpty() ? wsClean : targetPath.trimmed();
  if (rawStart.isEmpty()) return det;

  const QFileInfo startFi(rawStart);
  const QString leafDir = cleanCanonOrAbs(startFi.exists() && startFi.isFile() ? startFi.absolutePath() : rawStart);
  if (leafDir.isEmpty() || !QDir(leafDir).exists()) return det;

  // Build ancestor chain from leafDir up to wsClean (if inside workspaceRoot).
  QStringList chain;
  const bool inWs = !wsClean.isEmpty() && (leafDir == wsClean || leafDir.startsWith(wsClean + QLatin1Char('/')));
  if (inWs) {
    QString cur = leafDir;
    for (int i = 0; i < 32; ++i) {
      chain.append(cur);
      if (cur == wsClean) break;
      QDir up(cur);
      if (!up.cdUp()) break;
      const QString next = cleanCanonOrAbs(up.absolutePath());
      if (next.isEmpty() || next == cur) break;
      cur = next;
    }
  } else {
    chain.append(leafDir);
    if (!wsClean.isEmpty() && wsClean != leafDir) chain.append(wsClean);
  }

  // Pass 1: Prefer an Autotools root (`configure.ac` / `configure.in`) so an out-of-tree build
  // subdir's generated Makefile is never mistaken for a standalone PlainMake project.
  QString autotoolsRoot;
  QString plainMakeRoot;
  for (const QString& dirPath : chain) {
    const QDir d(dirPath);
    if (autotoolsRoot.isEmpty() && !findConfigureAcInDir(d).isEmpty()) {
      autotoolsRoot = dirPath;
    }
    if (plainMakeRoot.isEmpty() && !findMakefileInDir(d).isEmpty()) {
      plainMakeRoot = dirPath;
    }
  }

  // Pass 2: If a configured out-of-tree VPATH dir was passed directly (has `config.status` but no `configure.ac`),
  // resolve its parent autotools root if present.
  if (autotoolsRoot.isEmpty()) {
    const QDir leaf(leafDir);
    if (leaf.exists(QStringLiteral("config.status"))) {
      det.kind = MakeAutotoolsProjectKind::AutotoolsConfigured;
      det.projectRoot = leafDir;
      det.buildDirectory = leafDir;
      det.configStatusPath = cleanCanonOrAbs(leaf.filePath(QStringLiteral("config.status")));
      det.makefilePath = findMakefileInDir(leaf);
      return det;
    }
  }

  if (!autotoolsRoot.isEmpty()) {
    const QDir rootDir(autotoolsRoot);
    det.projectRoot = autotoolsRoot;
    det.configureAcPath = findConfigureAcInDir(rootDir);
    det.hasConfigSubdirs = fileContainsAcConfigSubdirs(det.configureAcPath);
    if (rootDir.exists(QStringLiteral("configure"))) {
      det.configureScriptPath = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("configure")));
    }
    if (rootDir.exists(QStringLiteral("Makefile.am"))) {
      det.makefileAmPath = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("Makefile.am")));
    }
    if (rootDir.exists(QStringLiteral("aclocal.m4"))) {
      det.aclocalM4Path = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("aclocal.m4")));
    }
    if (rootDir.exists(QStringLiteral("Makefile.in"))) {
      det.makefileInPath = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("Makefile.in")));
    }
    if (rootDir.exists(QStringLiteral("config.h.in"))) {
      det.configHInPath = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("config.h.in")));
    }

    // Collect immediate nested subproject dirs (containing configure.ac or Makefile.am).
    for (const QString& sub : rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
      if (sub.startsWith(QLatin1Char('.')) || sub == QLatin1String("build") || sub.startsWith(QLatin1String("build-"))) {
        continue;
      }
      const QDir subDir(rootDir.filePath(sub));
      if (!findConfigureAcInDir(subDir).isEmpty() || subDir.exists(QStringLiteral("Makefile.am"))) {
        det.subprojectDirs.append(cleanCanonOrAbs(subDir.absolutePath()));
      }
    }

    // Resolve active build directory: explicit setting -> existing VPATH build dir -> existing in-tree -> default `build`.
    QString chosenBuildDir;
    const QString trimmedCfg = configuredBuildDir.trimmed();
    if (!trimmedCfg.isEmpty()) {
      chosenBuildDir = cleanCanonOrAbs(QDir::isAbsolutePath(trimmedCfg) ? trimmedCfg : rootDir.filePath(trimmedCfg));
    } else if (rootDir.exists(QStringLiteral("config.status"))) {
      // Honor an existing in-tree build without clobbering it.
      chosenBuildDir = autotoolsRoot;
    } else {
      for (const QString& candName : {QStringLiteral("build"), QStringLiteral("builddir"), QStringLiteral("build-autotools")}) {
        if (rootDir.exists(candName + QStringLiteral("/config.status"))) {
          chosenBuildDir = cleanCanonOrAbs(rootDir.filePath(candName));
          break;
        }
      }
      if (chosenBuildDir.isEmpty()) {
        chosenBuildDir = cleanCanonOrAbs(rootDir.filePath(QStringLiteral("build")));
      }
    }

    det.buildDirectory = chosenBuildDir;
    det.isOutOfTree = (chosenBuildDir != autotoolsRoot);
    const QDir bDir(chosenBuildDir);
    if (bDir.exists(QStringLiteral("config.status"))) {
      det.configStatusPath = cleanCanonOrAbs(bDir.filePath(QStringLiteral("config.status")));
      det.makefilePath = findMakefileInDir(bDir);
      det.kind = MakeAutotoolsProjectKind::AutotoolsConfigured;
    } else {
      det.makefilePath = findMakefileInDir(rootDir);
      det.kind = MakeAutotoolsProjectKind::AutotoolsUnconfigured;
    }
    return det;
  }

  if (!plainMakeRoot.isEmpty()) {
    const QDir rootDir(plainMakeRoot);
    det.kind = MakeAutotoolsProjectKind::PlainMake;
    det.projectRoot = plainMakeRoot;
    det.buildDirectory = configuredBuildDir.trimmed().isEmpty()
                             ? plainMakeRoot
                             : cleanCanonOrAbs(QDir::isAbsolutePath(configuredBuildDir.trimmed())
                                                   ? configuredBuildDir.trimmed()
                                                   : rootDir.filePath(configuredBuildDir.trimmed()));
    det.isOutOfTree = (det.buildDirectory != plainMakeRoot);
    det.makefilePath = findMakefileInDir(QDir(det.buildDirectory));
    if (det.makefilePath.isEmpty()) det.makefilePath = findMakefileInDir(rootDir);
    return det;
  }

  return det;
}

MakeParseResult MakeAutotoolsDetector::parseMakefileStatic(const QString& makefilePath, int maxIncludeDepth) {
  MakeParseResult res;
  const QString canon = cleanCanonOrAbs(makefilePath);
  if (canon.isEmpty() || !QFileInfo::exists(canon)) {
    res.ok = false;
    res.errorMessage = QStringLiteral("Makefile not found: %1").arg(makefilePath);
    return res;
  }

  QSet<QString> visited;
  QSet<QString> phonyTargets;
  QHash<QString, int> targetIndexByName;
  QHash<QString, int> varIndexByName;
  parseStaticFileRec(canon, 0, (std::max)(0, maxIncludeDepth), visited, phonyTargets,
                     targetIndexByName, varIndexByName, &res);

  for (auto& t : res.targets) {
    if (phonyTargets.contains(t.name)) t.isPhony = true;
  }
  res.ok = true;
  res.fromIntrospection = false;
  return res;
}

MakeParseResult MakeAutotoolsDetector::parseMakeDatabaseOutput(const QString& databaseText,
                                                               const QString& baseDirectory) {
  MakeParseResult res;
  res.ok = true;
  res.fromIntrospection = true;

  QSet<QString> phonyTargets;
  QHash<QString, int> targetIdx;
  QHash<QString, int> varIdx;

  enum class Section { None, Variables, Files };
  Section section = Section::None;

  static const QRegularExpression kVarOriginRe(
      QStringLiteral("^#\\s+(makefile|environment|environment override|command line|override|file)"
                     "(?:\\s+\\(from\\s+'(.+?)',\\s+line\\s+(\\d+)\\))?\\s*$"));
  static const QRegularExpression kVarAssignRe(QStringLiteral("^([A-Za-z_][A-Za-z0-9_.-]*)\\s*(:?:=|\\?=|\\+=|=)\\s*(.*)$"));
  static const QRegularExpression kRuleRe(QStringLiteral("^([^#\\s][^:=]*?):(?!=)(.*)$"));
  static const QRegularExpression kRecipeFromRe(QStringLiteral("^#\\s+recipe to execute\\s+\\(from\\s+'(.+?)',\\s+line\\s+(\\d+)\\):"));

  QString pendingVarOrigin;
  QString pendingVarFile;
  int pendingVarLine = 0;
  bool nextTargetIsNotATarget = false;
  int currentTargetIdx = -1;

  const QStringList lines = databaseText.split(QLatin1Char('\n'));
  for (QString line : lines) {
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);

    if (line == QLatin1String("# Variables")) {
      section = Section::Variables;
      currentTargetIdx = -1;
      continue;
    }
    if (line == QLatin1String("# Files")) {
      section = Section::Files;
      currentTargetIdx = -1;
      continue;
    }
    if (line.startsWith(QLatin1String("# Directories")) ||
        line.startsWith(QLatin1String("# Implicit Rules")) ||
        line.startsWith(QLatin1String("# Pattern-specific Variable Values")) ||
        line.startsWith(QLatin1String("# VPATH Search Paths"))) {
      section = Section::None;
      currentTargetIdx = -1;
      continue;
    }

    if (section == Section::Variables) {
      if (const auto om = kVarOriginRe.match(line); om.hasMatch()) {
        pendingVarOrigin = om.captured(1);
        pendingVarFile = om.captured(2).isEmpty() ? QString() : resolveRelativeFile(om.captured(2), baseDirectory);
        pendingVarLine = om.captured(3).isEmpty() ? 0 : om.captured(3).toInt();
        continue;
      }
      if (!pendingVarOrigin.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
        if (const auto vm = kVarAssignRe.match(line); vm.hasMatch()) {
          const QString name = vm.captured(1);
          if (pendingVarOrigin == QLatin1String("makefile") || pendingVarOrigin == QLatin1String("command line") ||
              pendingVarOrigin == QLatin1String("override") || pendingVarOrigin == QLatin1String("file")) {
            MakeVariableInfo vi;
            vi.name = name;
            vi.value = vm.captured(3).trimmed();
            vi.definingFile = pendingVarFile;
            vi.definingLine = pendingVarLine;
            vi.origin = pendingVarOrigin;
            if (const auto it = varIdx.constFind(name); it != varIdx.constEnd()) {
              res.variables[*it] = std::move(vi);
            } else {
              varIdx.insert(name, res.variables.size());
              res.variables.append(std::move(vi));
            }
          }
        }
        pendingVarOrigin.clear();
        pendingVarFile.clear();
        pendingVarLine = 0;
      }
      continue;
    }

    if (section == Section::Files) {
      if (line.trimmed().isEmpty()) {
        nextTargetIsNotATarget = false;
        currentTargetIdx = -1;
        continue;
      }
      if (line == QLatin1String("# Not a target:")) {
        nextTargetIsNotATarget = true;
        currentTargetIdx = -1;
        continue;
      }
      if (line.startsWith(QLatin1Char('#'))) {
        if (currentTargetIdx >= 0 && currentTargetIdx < res.targets.size()) {
          if (line.contains(QLatin1String("Phony target"))) {
            res.targets[currentTargetIdx].isPhony = true;
            phonyTargets.insert(res.targets[currentTargetIdx].name);
          } else if (const auto rf = kRecipeFromRe.match(line); rf.hasMatch()) {
            res.targets[currentTargetIdx].definingFile = resolveRelativeFile(rf.captured(1), baseDirectory);
            res.targets[currentTargetIdx].definingLine = rf.captured(2).toInt();
          }
        }
        continue;
      }
      if (line.startsWith(QLatin1Char('\t'))) continue;

      if (const auto rm = kRuleRe.match(line); rm.hasMatch()) {
        const QString name = rm.captured(1).trimmed();
        QString rhs = rm.captured(2);
        if (rhs.startsWith(QLatin1Char(':'))) rhs = rhs.mid(1);
        const QStringList deps = rhs.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);

        if (name == QLatin1String(".PHONY")) {
          for (const QString& d : deps) phonyTargets.insert(d);
          nextTargetIsNotATarget = false;
          currentTargetIdx = -1;
          continue;
        }
        if (nextTargetIsNotATarget || name.isEmpty() || name.contains(QLatin1Char('%')) ||
            isSpecialMakeTarget(name) || name.startsWith(QLatin1Char('.'))) {
          nextTargetIsNotATarget = false;
          currentTargetIdx = -1;
          continue;
        }

        if (const auto it = targetIdx.constFind(name); it != targetIdx.constEnd()) {
          currentTargetIdx = *it;
          for (const QString& d : deps) {
            if (!res.targets[currentTargetIdx].prerequisites.contains(d)) {
              res.targets[currentTargetIdx].prerequisites.append(d);
            }
          }
        } else {
          MakeTargetInfo ti;
          ti.name = name;
          ti.prerequisites = deps;
          ti.isPhony = phonyTargets.contains(name);
          ti.isStatic = false;
          currentTargetIdx = res.targets.size();
          targetIdx.insert(name, currentTargetIdx);
          res.targets.append(std::move(ti));
        }
        nextTargetIsNotATarget = false;
      }
    }
  }

  for (auto& t : res.targets) {
    if (phonyTargets.contains(t.name)) t.isPhony = true;
  }
  return res;
}

AutotoolsConfigureHelp MakeAutotoolsDetector::parseConfigureHelp(const QString& helpText) {
  AutotoolsConfigureHelp out;
  out.rawHelp = helpText;
  out.ok = !helpText.trimmed().isEmpty();

  AutotoolsOptionCategory section = AutotoolsOptionCategory::Standard;
  static const QRegularExpression kFlagRe(
      QStringLiteral("^\\s{1,4}(--?(?:enable|disable|with|without|[a-zA-Z0-9][a-zA-Z0-9-]*)(?:[=\\[][^\\s]+)?)(?:,\\s+(--?[a-zA-Z0-9-]+(?:=[^\\s]+)?))?(?:\\s{2,}(.+)|\\s*)$"));
  static const QRegularExpression kEnvRe(QStringLiteral("^\\s{1,4}([A-Z][A-Z0-9_]{1,31})\\s{2,}(.+)$"));

  const QStringList lines = helpText.split(QLatin1Char('\n'));
  for (QString line : lines) {
    if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty()) continue;

    if (trimmed.startsWith(QLatin1String("Optional Features:"))) {
      section = AutotoolsOptionCategory::Feature;
      continue;
    }
    if (trimmed.startsWith(QLatin1String("Optional Packages:"))) {
      section = AutotoolsOptionCategory::Package;
      continue;
    }
    if (trimmed.startsWith(QLatin1String("Some influential environment variables:"))) {
      section = AutotoolsOptionCategory::EnvVar;
      continue;
    }
    if (trimmed.startsWith(QLatin1String("Installation directories:")) ||
        trimmed.startsWith(QLatin1String("Fine tuning of the installation directories:")) ||
        trimmed.startsWith(QLatin1String("Configuration:")) ||
        trimmed.startsWith(QLatin1String("System types:"))) {
      section = AutotoolsOptionCategory::Standard;
      continue;
    }
    if (trimmed.contains(QLatin1String("AC_CONFIG_SUBDIRS")) ||
        trimmed.startsWith(QLatin1String("Configuration of ")) ||
        trimmed.contains(QLatin1String("--help=recursive"))) {
      out.hasSubdirs = true;
    }

    // Continuation line (indented >= 10 spaces).
    if (line.startsWith(QStringLiteral("          ")) && !out.options.isEmpty()) {
      if (!out.options.last().description.isEmpty()) out.options.last().description.append(QLatin1Char(' '));
      out.options.last().description.append(trimmed);
      continue;
    }

    if (section == AutotoolsOptionCategory::EnvVar) {
      if (const auto em = kEnvRe.match(line); em.hasMatch()) {
        AutotoolsOptionInfo opt;
        opt.flag = em.captured(1);
        opt.category = AutotoolsOptionCategory::EnvVar;
        opt.description = em.captured(2).trimmed();
        out.options.append(std::move(opt));
      }
      continue;
    }

    if (const auto fm = kFlagRe.match(line); fm.hasMatch()) {
      const QString rawFlag = fm.captured(1).trimmed();
      // Skip help boilerplates like `--enable-FEATURE[=ARG]` or `--with-PACKAGE[=ARG]`
      if (rawFlag.contains(QLatin1String("FEATURE")) || rawFlag.contains(QLatin1String("PACKAGE"))) {
        continue;
      }
      AutotoolsOptionInfo opt;
      const int eqIdx = rawFlag.indexOf(QLatin1Char('='));
      const int brIdx = rawFlag.indexOf(QLatin1Char('['));
      int splitIdx = -1;
      if (eqIdx > 0 && brIdx > 0) splitIdx = (std::min)(eqIdx, brIdx);
      else if (eqIdx > 0) splitIdx = eqIdx;
      else if (brIdx > 0) splitIdx = brIdx;

      if (splitIdx > 0) {
        opt.flag = rawFlag.left(splitIdx);
        opt.argHint = rawFlag.mid(splitIdx);
      } else {
        opt.flag = rawFlag;
      }
      if (opt.flag.startsWith(QLatin1String("--enable-")) || opt.flag.startsWith(QLatin1String("--disable-"))) {
        opt.category = AutotoolsOptionCategory::Feature;
      } else if (opt.flag.startsWith(QLatin1String("--with-")) || opt.flag.startsWith(QLatin1String("--without-"))) {
        opt.category = AutotoolsOptionCategory::Package;
      } else {
        opt.category = section;
      }
      opt.description = fm.captured(3).trimmed();
      out.options.append(std::move(opt));
    }
  }
  return out;
}

QStringList MakeAutotoolsDetector::parseShellQuotedArgs(const QString& rawLine) {
  QStringList out;
  QString cur;
  bool inSingle = false;
  bool inDouble = false;
  bool hasToken = false;

  for (int i = 0; i < rawLine.size(); ++i) {
    const QChar ch = rawLine.at(i);
    if (inSingle) {
      if (ch == QLatin1Char('\'')) {
        inSingle = false;
      } else {
        cur.append(ch);
      }
      continue;
    }
    if (inDouble) {
      if (ch == QLatin1Char('"')) {
        inDouble = false;
      } else if (ch == QLatin1Char('\\') && i + 1 < rawLine.size()) {
        cur.append(rawLine.at(++i));
      } else {
        cur.append(ch);
      }
      continue;
    }
    if (ch.isSpace()) {
      if (hasToken) {
        out.append(cur);
        cur.clear();
        hasToken = false;
      }
      continue;
    }
    hasToken = true;
    if (ch == QLatin1Char('\'')) {
      inSingle = true;
    } else if (ch == QLatin1Char('"')) {
      inDouble = true;
    } else if (ch == QLatin1Char('\\') && i + 1 < rawLine.size()) {
      cur.append(rawLine.at(++i));
    } else {
      cur.append(ch);
    }
  }
  if (hasToken) out.append(cur);
  return out;
}

QStringList MakeAutotoolsDetector::splitCommandArgs(const QString& rawArgs) {
  return parseShellQuotedArgs(rawArgs);
}

MakeAutotoolsWorkspaceSettings MakeAutotoolsDetector::loadWorkspaceSettings(const QString& workspaceRoot) {
  MakeAutotoolsWorkspaceSettings s;
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return s;
  const QString settingsFile = QDir(root).filePath(QStringLiteral(".gridlock/settings.toml"));
  if (!QFileInfo::exists(settingsFile)) return s;

  try {
    toml::table tbl = toml::parse_file(settingsFile.toStdString());
    if (const auto* ma = tbl["make_autotools"].as_table()) {
      s.buildDirectory = QString::fromStdString((*ma)["build_directory"].value_or(""));
      s.makefile = QString::fromStdString((*ma)["makefile"].value_or(""));
      s.activeGoal = QString::fromStdString((*ma)["active_goal"].value_or(""));
      s.jobs = static_cast<int>((*ma)["jobs"].value_or(int64_t{0}));
      s.extraMakeVars = QString::fromStdString((*ma)["extra_make_vars"].value_or(""));
      s.traceEnabled = (*ma)["trace"].value_or(false);
      s.dryRunEnabled = (*ma)["dry_run"].value_or(false);
      s.configureArgs = QString::fromStdString((*ma)["configure_args"].value_or(""));
      s.compileCommandsTool = QString::fromStdString((*ma)["compile_commands_tool"].value_or("auto"));
      s.bearDryRun = (*ma)["bear_dry_run"].value_or(false);
      s.autoreconfForce = (*ma)["autoreconf_force"].value_or(false);
      s.autoreconfSymlink = (*ma)["autoreconf_symlink"].value_or(false);
      if (const auto* envTbl = (*ma)["configure_env"].as_table()) {
        for (const auto& [k, v] : *envTbl) {
          if (auto sv = v.value<std::string>()) {
            s.configureEnv.insert(QString::fromUtf8(k.str().data(), static_cast<qsizetype>(k.str().size())),
                                  QString::fromStdString(*sv));
          }
        }
      }
    }
  } catch (...) {
  }
  return s;
}

bool MakeAutotoolsDetector::saveWorkspaceSettings(const QString& workspaceRoot,
                                                  const MakeAutotoolsWorkspaceSettings& s) {
  const QString root = workspaceRoot.trimmed();
  if (root.isEmpty()) return false;
  QDir dir(root);
  if (!dir.mkpath(QStringLiteral(".gridlock"))) return false;
  const QString settingsFile = dir.filePath(QStringLiteral(".gridlock/settings.toml"));

  toml::table tbl;
  if (QFileInfo::exists(settingsFile)) {
    try {
      tbl = toml::parse_file(settingsFile.toStdString());
    } catch (...) {
      return false;  // Do not clobber malformed user TOML.
    }
  }

  toml::table ma;
  ma.insert_or_assign("build_directory", s.buildDirectory.trimmed().toStdString());
  ma.insert_or_assign("makefile", s.makefile.trimmed().toStdString());
  ma.insert_or_assign("active_goal", s.activeGoal.trimmed().toStdString());
  ma.insert_or_assign("jobs", static_cast<int64_t>((std::max)(0, s.jobs)));
  ma.insert_or_assign("extra_make_vars", s.extraMakeVars.trimmed().toStdString());
  ma.insert_or_assign("trace", s.traceEnabled);
  ma.insert_or_assign("dry_run", s.dryRunEnabled);
  ma.insert_or_assign("configure_args", s.configureArgs.trimmed().toStdString());
  ma.insert_or_assign("compile_commands_tool",
                      (s.compileCommandsTool.trimmed().isEmpty() ? QStringLiteral("auto")
                                                                 : s.compileCommandsTool.trimmed())
                          .toStdString());
  ma.insert_or_assign("bear_dry_run", s.bearDryRun);
  ma.insert_or_assign("autoreconf_force", s.autoreconfForce);
  ma.insert_or_assign("autoreconf_symlink", s.autoreconfSymlink);

  toml::table envTbl;
  for (auto it = s.configureEnv.constBegin(); it != s.configureEnv.constEnd(); ++it) {
    const QString k = it.key().trimmed();
    if (!k.isEmpty()) envTbl.insert_or_assign(k.toStdString(), it.value().toStdString());
  }
  ma.insert_or_assign("configure_env", std::move(envTbl));
  tbl.insert_or_assign("make_autotools", std::move(ma));

  std::ostringstream oss;
  oss << tbl << '\n';
  const std::string outBytes = oss.str();

  QSaveFile out(settingsFile);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
  if (out.write(outBytes.data(), static_cast<qint64>(outBytes.size())) != static_cast<qint64>(outBytes.size())) {
    out.cancelWriting();
    return false;
  }
  return out.commit();
}

}  // namespace gridlock::core
