/**
 * @file SnippetRegistry.cpp
 * @brief Implementation of `SnippetRegistry`.
 */

#include "SnippetRegistry.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace gridlock::core::editor {

QString SnippetRegistry::languageKeyForFile(const QString& filePath) {
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QLatin1String("f90") || ext == QLatin1String("f95") ||
      ext == QLatin1String("f03") || ext == QLatin1String("f08") ||
      ext == QLatin1String("f") || ext == QLatin1String("for")) {
    return QStringLiteral("fortran");
  }
  if (ext == QLatin1String("lua")) {
    return QStringLiteral("lua");
  }
  if (ext == QLatin1String("c") || ext == QLatin1String("cc") ||
      ext == QLatin1String("cpp") || ext == QLatin1String("cxx") ||
      ext == QLatin1String("h") || ext == QLatin1String("hh") ||
      ext == QLatin1String("hpp") || ext == QLatin1String("hxx") ||
      ext == QLatin1String("cu") || ext == QLatin1String("hip")) {
    return QStringLiteral("cpp");
  }
  return {};
}

QVector<SnippetTemplate> SnippetRegistry::builtInSnippets(const QString& language) {
  if (language == QLatin1String("cpp")) {
    return {
        {QStringLiteral("forr"), QStringLiteral("forr (range-based for)"),
         QStringLiteral("C++ range-based for loop"),
         QStringLiteral("for (const auto& ${1:item} : ${2:container}) {\n  $0\n}"),
         QStringLiteral("cpp")},
        {QStringLiteral("fori"), QStringLiteral("fori (indexed for)"),
         QStringLiteral("Indexed for loop"),
         QStringLiteral("for (size_t ${1:i} = 0; $1 < ${2:n}; ++$1) {\n  $0\n}"),
         QStringLiteral("cpp")},
        {QStringLiteral("struct"), QStringLiteral("struct"),
         QStringLiteral("C++ struct declaration"),
         QStringLiteral("struct ${1:Name} {\n  $0\n};"),
         QStringLiteral("cpp")},
        {QStringLiteral("class"), QStringLiteral("class"),
         QStringLiteral("C++ class declaration"),
         QStringLiteral("class ${1:Name} {\n public:\n  ${1:Name}() = default;\n  $0\n};"),
         QStringLiteral("cpp")},
        {QStringLiteral("ns"), QStringLiteral("ns (namespace)"),
         QStringLiteral("C++ namespace block"),
         QStringLiteral("namespace ${1:name} {\n$0\n}  // namespace $1"),
         QStringLiteral("cpp")},
        {QStringLiteral("guard"), QStringLiteral("guard (#pragma once)"),
         QStringLiteral("Header include guard"),
         QStringLiteral("#pragma once\n\n$0"),
         QStringLiteral("cpp")},
        {QStringLiteral("dox"), QStringLiteral("dox (Doxygen comment)"),
         QStringLiteral("Doxygen brief/param/return block"),
         QStringLiteral("/**\n * @brief ${1:Summary}\n * @param ${2:arg} ${3:Description}\n * @return ${4:Result}\n */$0"),
         QStringLiteral("cpp")},
        {QStringLiteral("omp_par"), QStringLiteral("omp_par (OpenMP parallel for)"),
         QStringLiteral("OpenMP parallel for loop"),
         QStringLiteral("#pragma omp parallel for schedule(${1|static,dynamic,guided|})\nfor (int ${2:i} = 0; $2 < ${3:n}; ++$2) {\n  $0\n}"),
         QStringLiteral("cpp")},
        {QStringLiteral("mpi_init"), QStringLiteral("mpi_init (MPI boilerplate)"),
         QStringLiteral("MPI_Init / rank / size / MPI_Finalize scaffold"),
         QStringLiteral("MPI_Init(&argc, &argv);\nint ${1:rank} = 0, ${2:size} = 1;\nMPI_Comm_rank(MPI_COMM_WORLD, &$1);\nMPI_Comm_size(MPI_COMM_WORLD, &$2);\n$0\nMPI_Finalize();"),
         QStringLiteral("cpp")},
    };
  }
  if (language == QLatin1String("fortran")) {
    return {
        {QStringLiteral("sub"), QStringLiteral("sub (subroutine)"),
         QStringLiteral("Fortran subroutine"),
         QStringLiteral("subroutine ${1:name}(${2:args})\n  implicit none\n  $0\nend subroutine $1"),
         QStringLiteral("fortran")},
        {QStringLiteral("func"), QStringLiteral("func (function)"),
         QStringLiteral("Fortran function"),
         QStringLiteral("function ${1:name}(${2:args}) result(${3:res})\n  implicit none\n  ${4:real} :: $3\n  $0\nend function $1"),
         QStringLiteral("fortran")},
        {QStringLiteral("mod"), QStringLiteral("mod (module)"),
         QStringLiteral("Fortran module"),
         QStringLiteral("module ${1:mod_name}\n  implicit none\ncontains\n  $0\nend module $1"),
         QStringLiteral("fortran")},
        {QStringLiteral("do_loop"), QStringLiteral("do_loop (do i = 1, n)"),
         QStringLiteral("Fortran counted do loop"),
         QStringLiteral("do ${1:i} = ${2:1}, ${3:n}\n  $0\nend do"),
         QStringLiteral("fortran")},
        {QStringLiteral("omp_do"), QStringLiteral("omp_do (!$omp parallel do)"),
         QStringLiteral("Fortran OpenMP parallel do loop"),
         QStringLiteral("!$omp parallel do schedule(${1|static,dynamic,guided|})\ndo ${2:i} = ${3:1}, ${4:n}\n  $0\nend do\n!$omp end parallel do"),
         QStringLiteral("fortran")},
    };
  }
  if (language == QLatin1String("lua")) {
    return {
        {QStringLiteral("bp_cb"), QStringLiteral("bp_cb (GridLock breakpoint callback)"),
         QStringLiteral("GridLock Lua breakpoint action callback"),
         QStringLiteral("function ${1:on_hit}(ctx)\n  gl.log.info(\"hit rank=\" .. tostring(ctx.rank))\n  $0\nend"),
         QStringLiteral("lua")},
    };
  }
  return {};
}

QVector<SnippetTemplate> SnippetRegistry::loadUserSnippets(const QString& language,
                                                           const QString& directoryPath) {
  QVector<SnippetTemplate> out;
  const QString dirPath = directoryPath.isEmpty()
                              ? (QDir::homePath() + QStringLiteral("/.config/gridlock/snippets"))
                              : directoryPath;
  const QDir dir(dirPath);
  if (!dir.exists()) return out;

  const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  for (const QString& fileName : files) {
    const QString stem = QFileInfo(fileName).completeBaseName().toLower();
    if (!language.isEmpty() && stem != language && stem != QLatin1String("global") &&
        stem != QLatin1String("all")) {
      continue;
    }
    QFile f(dir.filePath(fileName));
    if (!f.open(QIODevice::ReadOnly)) continue;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) continue;
    const QJsonObject root = doc.object();
    for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
      if (!it.value().isObject()) continue;
      const QJsonObject obj = it.value().toObject();
      const QString prefix = obj.value(QStringLiteral("prefix")).toString().trimmed();
      if (prefix.isEmpty()) continue;
      QString body;
      const QJsonValue bodyVal = obj.value(QStringLiteral("body"));
      if (bodyVal.isString()) {
        body = bodyVal.toString();
      } else if (bodyVal.isArray()) {
        QStringList lines;
        for (const QJsonValue& lv : bodyVal.toArray()) lines.append(lv.toString());
        body = lines.join(QLatin1Char('\n'));
      }
      if (body.isEmpty()) continue;
      out.append(SnippetTemplate{
          .prefix = prefix,
          .label = it.key(),
          .description = obj.value(QStringLiteral("description")).toString(),
          .body = body,
          .language = language,
      });
    }
  }
  return out;
}

QVector<SnippetTemplate> SnippetRegistry::matchingSnippetsForFile(const QString& filePath,
                                                                  const QString& prefix,
                                                                  const QString& userSnippetsDir) {
  const QString lang = languageKeyForFile(filePath);
  if (lang.isEmpty()) return {};
  QVector<SnippetTemplate> all = builtInSnippets(lang);
  all.append(loadUserSnippets(lang, userSnippetsDir));

  if (prefix.trimmed().isEmpty()) return all;
  const QString q = prefix.trimmed();
  QVector<SnippetTemplate> matched;
  for (const auto& tpl : all) {
    if (tpl.prefix.startsWith(q, Qt::CaseInsensitive) ||
        tpl.prefix.contains(q, Qt::CaseInsensitive)) {
      matched.append(tpl);
    }
  }
  return matched;
}

}  // namespace gridlock::core::editor
