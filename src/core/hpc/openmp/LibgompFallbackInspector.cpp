/**
 * @file LibgompFallbackInspector.cpp
 * @brief Implementation of GCC `libgomp` DWARF/symbol fallback inspection and `.omp_data_*` outlined variable unpacking.
 */

#include "LibgompFallbackInspector.hpp"

#include <algorithm>
#include <functional>

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace gridlock::core::hpc {

namespace {

bool extractScalarField(const QString& text, const QString& fieldName, QString* outValue) {
    if (!outValue) return false;
    const QRegularExpression re(
        QStringLiteral("(?:^|[,{\\s])%1\\s*=\\s*(?:\"([^\"]*)\"|([^,}]+))").arg(QRegularExpression::escape(fieldName)));
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch()) return false;
    *outValue = m.captured(1).isNull() ? m.captured(2).trimmed() : m.captured(1).trimmed();
    return !outValue->isEmpty();
}

bool extractNestedBraceBlock(const QString& text, const QString& fieldName, QString* outBlock) {
    if (!outBlock) return false;
    const QRegularExpression re(
        QStringLiteral("(?:^|[,{\\s])%1\\s*=\\s*\\{").arg(QRegularExpression::escape(fieldName)));
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch()) return false;
    const int openPos = static_cast<int>(m.capturedEnd()) - 1;
    int depth = 0;
    bool inStr = false;
    for (int i = openPos; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == QLatin1Char('"') && (i == 0 || text.at(i - 1) != QLatin1Char('\\'))) {
            inStr = !inStr;
            continue;
        }
        if (inStr) continue;
        if (c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char('}')) {
            --depth;
            if (depth == 0) {
                *outBlock = text.mid(openPos, i - openPos + 1);
                return true;
            }
        }
    }
    return false;
}

uint64_t parseHexOrDecU64(const QString& raw) {
    static const QRegularExpression kHexRe(QStringLiteral("0x[0-9a-fA-F]+"));
    if (const auto m = kHexRe.match(raw); m.hasMatch()) {
        bool ok = false;
        const uint64_t v = m.captured(0).toULongLong(&ok, 16);
        if (ok) return v;
    }
    static const QRegularExpression kDecRe(QStringLiteral("\\b(\\d+)\\b"));
    if (const auto m = kDecRe.match(raw); m.hasMatch()) {
        bool ok = false;
        const uint64_t v = m.captured(1).toULongLong(&ok, 10);
        if (ok) return v;
    }
    return 0ULL;
}

bool parseBoolToken(const QString& raw) {
    const QString low = raw.trimmed().toLower();
    if (low == QLatin1String("true") || low == QLatin1String("yes")) return true;
    if (low == QLatin1String("false") || low == QLatin1String("no") || low == QLatin1String("0")) return false;
    return parseHexOrDecU64(low) != 0ULL;
}

void appendIcvEntries(const GompIcvState& icv,
                      OmpIcvScope scope,
                      uint64_t entityId,
                      const QString& entityLabel,
                      QVector<OmpIcvEntry>* entityBucket,
                      QVector<OmpIcvEntry>* snapBucket) {
    auto add = [&](const QString& name, const QString& val, bool isStr) {
        if (val.isEmpty()) return;
        OmpIcvEntry e;
        e.name = name;
        e.scope = scope;
        e.value = val;
        e.scopeEntityId = entityId;
        e.scopeEntityLabel = entityLabel;
        e.isStringValue = isStr;
        if (entityBucket) entityBucket->append(e);
        if (snapBucket) snapBucket->append(e);
    };

    if (!icv.nthreadsList.isEmpty()) {
        add(QStringLiteral("nthreads-var"), icv.nthreadsList, true);
    } else if (icv.nthreadsVar > 0) {
        add(QStringLiteral("nthreads-var"), QString::number(icv.nthreadsVar), false);
    }
    add(QStringLiteral("dyn-var"), icv.dynVar ? QStringLiteral("true") : QStringLiteral("false"), false);
    if (scope == OmpIcvScope::Global) {
        add(QStringLiteral("nest-var"),
            (icv.nestVar || icv.maxActiveLevelsVar > 1) ? QStringLiteral("true") : QStringLiteral("false"), false);
        add(QStringLiteral("max-active-levels-var"), QString::number(icv.maxActiveLevelsVar), false);
    }
    if (!icv.runSchedVar.isEmpty()) add(QStringLiteral("run-sched-var"), icv.runSchedVar, true);
    if (!icv.bindVar.isEmpty()) add(QStringLiteral("bind-var"), icv.bindVar, true);
    if (!icv.placePartitionVar.isEmpty()) add(QStringLiteral("place-partition-var"), icv.placePartitionVar, true);
}

bool isPointerOrRefType(const QString& type) {
    const QString t = type.trimmed();
    return t.contains(QLatin1Char('*')) || t.contains(QLatin1Char('&')) || t.contains(QLatin1Char('['));
}

bool looksLikeHexAddress(const QString& val) {
    static const QRegularExpression kAddrRe(QStringLiteral("^(?:\\([^)]*\\)\\s*)?0x[0-9a-fA-F]{4,}\\b"));
    return kAddrRe.match(val.trimmed()).hasMatch();
}

bool isThreadprivateMarker(const QString& name, const QString& type) {
    const QString lowN = name.toLower();
    const QString lowT = type.toLower();
    return lowN.contains(QStringLiteral("threadprivate")) ||
           lowN.contains(QStringLiteral("._omp_tp")) ||
           lowN.contains(QStringLiteral("__tls_")) ||
           lowN.contains(QStringLiteral("gomp_tls")) ||
           lowT.contains(QStringLiteral("threadprivate")) ||
           lowT.contains(QStringLiteral("__thread")) ||
           lowT.contains(QStringLiteral("thread_local"));
}

}  // namespace

bool LibgompFallbackInspector::hasLibgompSymbols(const QStringList& symbolsOrLibraries) {
    for (const QString& entry : symbolsOrLibraries) {
        const QString s = entry.trimmed();
        if (s.isEmpty()) continue;
        if (s.contains(QStringLiteral("libgomp"), Qt::CaseInsensitive) ||
            s.contains(QStringLiteral("gomp_tls_data")) ||
            s.contains(QStringLiteral("gomp_global_icv")) ||
            s.contains(QStringLiteral("gomp_thread_start")) ||
            s.contains(QStringLiteral("GOMP_parallel"))) {
            return true;
        }
    }
    return false;
}

QStringList LibgompFallbackInspector::gdbProbeExpressions() {
    return {
        QStringLiteral("gomp_global_icv"),
        QStringLiteral("gomp_max_active_levels_var"),
        QStringLiteral("gomp_tls_data"),
        QStringLiteral("*(struct gomp_team *)gomp_tls_data.ts.team"),
        QStringLiteral("*(struct gomp_task *)gomp_tls_data.task"),
    };
}

QString LibgompFallbackInspector::formatScheduleEnum(const QString& rawToken, int chunkSize) {
    const QString low = rawToken.trimmed().toLower();
    QString kind;
    if (low.contains(QStringLiteral("static")) || low == QLatin1String("1")) {
        kind = QStringLiteral("static");
    } else if (low.contains(QStringLiteral("dynamic")) || low == QLatin1String("2")) {
        kind = QStringLiteral("dynamic");
    } else if (low.contains(QStringLiteral("guided")) || low == QLatin1String("3")) {
        kind = QStringLiteral("guided");
    } else if (low.contains(QStringLiteral("auto")) || low == QLatin1String("4")) {
        kind = QStringLiteral("auto");
    } else if (low.contains(QStringLiteral("runtime")) || low == QLatin1String("5")) {
        kind = QStringLiteral("runtime");
    } else if (!low.isEmpty()) {
        kind = rawToken.trimmed();
    }
    if (!kind.isEmpty() && chunkSize > 0) {
        return QStringLiteral("%1,%2").arg(kind).arg(chunkSize);
    }
    return kind;
}

QString LibgompFallbackInspector::formatBindEnum(const QString& rawToken) {
    const QString low = rawToken.trimmed().toLower();
    if (low.contains(QStringLiteral("spread")) || low == QLatin1String("4")) return QStringLiteral("spread");
    if (low.contains(QStringLiteral("close")) || low == QLatin1String("3")) return QStringLiteral("close");
    if (low.contains(QStringLiteral("master")) || low.contains(QStringLiteral("primary")) || low == QLatin1String("2")) {
        return QStringLiteral("master");
    }
    if (low.contains(QStringLiteral("true")) || low == QLatin1String("1")) return QStringLiteral("true");
    if (low.contains(QStringLiteral("false")) || low == QLatin1String("0")) return QStringLiteral("false");
    return rawToken.trimmed();
}

bool LibgompFallbackInspector::parseGompIcvText(const QString& gdbStructText,
                                                GompIcvState* outIcv,
                                                unsigned long maxActiveLevels) {
    if (!outIcv || gdbStructText.trimmed().isEmpty()) return false;
    GompIcvState parsed;
    bool matchedAny = false;

    QString tok;
    if (extractScalarField(gdbStructText, QStringLiteral("nthreads_var"), &tok)) {
        parsed.nthreadsVar = static_cast<unsigned long>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("dyn_var"), &tok)) {
        parsed.dynVar = parseBoolToken(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("nest_var"), &tok)) {
        parsed.nestVar = parseBoolToken(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("max_active_levels_var"), &tok)) {
        parsed.maxActiveLevelsVar = static_cast<unsigned long>(parseHexOrDecU64(tok));
        matchedAny = true;
    } else if (maxActiveLevels > 0) {
        parsed.maxActiveLevelsVar = maxActiveLevels;
    }
    if (parsed.maxActiveLevelsVar > 1) parsed.nestVar = true;

    int chunkSize = 0;
    if (extractScalarField(gdbStructText, QStringLiteral("run_sched_chunk_size"), &tok) ||
        extractScalarField(gdbStructText, QStringLiteral("run_sched_modifier"), &tok)) {
        chunkSize = static_cast<int>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("run_sched_var"), &tok)) {
        parsed.runSchedVar = formatScheduleEnum(tok, chunkSize);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("bind_var"), &tok)) {
        parsed.bindVar = formatBindEnum(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("place_partition_var"), &tok)) {
        parsed.placePartitionVar = tok.remove(QLatin1Char('"')).trimmed();
        matchedAny = true;
    }
    if (!matchedAny) return false;
    *outIcv = std::move(parsed);
    return true;
}

bool LibgompFallbackInspector::parseGompThreadText(const QString& gdbStructText, GompThreadRecord* outThread) {
    if (!outThread || gdbStructText.trimmed().isEmpty()) return false;
    bool matchedAny = false;
    QString tok;
    if (extractScalarField(gdbStructText, QStringLiteral("fn"), &tok)) {
        outThread->fnAddress = parseHexOrDecU64(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("data"), &tok)) {
        outThread->dataAddress = parseHexOrDecU64(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("task"), &tok)) {
        outThread->taskAddress = parseHexOrDecU64(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("place"), &tok)) {
        outThread->placeIndex = static_cast<int>(parseHexOrDecU64(tok));
        matchedAny = true;
    }

    QString tsBlock;
    const QString& tsSrc = extractNestedBraceBlock(gdbStructText, QStringLiteral("ts"), &tsBlock)
                               ? tsBlock
                               : gdbStructText;
    if (extractScalarField(tsSrc, QStringLiteral("team"), &tok)) {
        outThread->teamAddress = parseHexOrDecU64(tok);
        matchedAny = true;
    }
    if (extractScalarField(tsSrc, QStringLiteral("team_id"), &tok)) {
        outThread->teamIdNum = static_cast<int>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    if (extractScalarField(tsSrc, QStringLiteral("level"), &tok)) {
        outThread->level = static_cast<int>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    if (extractScalarField(tsSrc, QStringLiteral("active_level"), &tok)) {
        outThread->activeLevel = static_cast<int>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    return matchedAny;
}

bool LibgompFallbackInspector::parseGompTeamText(const QString& gdbStructText,
                                                 uint64_t teamAddress,
                                                 GompTeamStateRecord* outTeam) {
    if (!outTeam || gdbStructText.trimmed().isEmpty()) return false;
    outTeam->teamAddress = teamAddress;
    bool matchedAny = false;
    QString tok;
    if (extractScalarField(gdbStructText, QStringLiteral("nthreads"), &tok)) {
        outTeam->nthreads = static_cast<uint32_t>(parseHexOrDecU64(tok));
        matchedAny = true;
    }
    QString prevTs;
    if (extractNestedBraceBlock(gdbStructText, QStringLiteral("prev_ts"), &prevTs)) {
        if (extractScalarField(prevTs, QStringLiteral("team"), &tok)) {
            outTeam->prevTeamAddress = parseHexOrDecU64(tok);
            matchedAny = true;
        }
        if (extractScalarField(prevTs, QStringLiteral("level"), &tok)) {
            outTeam->level = static_cast<uint32_t>(parseHexOrDecU64(tok)) + 1U;
            matchedAny = true;
        }
        if (extractScalarField(prevTs, QStringLiteral("active_level"), &tok)) {
            outTeam->activeLevel = static_cast<uint32_t>(parseHexOrDecU64(tok)) + 1U;
            matchedAny = true;
        }
    }
    QString icvBlock;
    if (extractNestedBraceBlock(gdbStructText, QStringLiteral("icv"), &icvBlock)) {
        outTeam->hasIcvOverride = parseGompIcvText(icvBlock, &outTeam->icv);
        matchedAny = matchedAny || outTeam->hasIcvOverride;
    }
    return matchedAny;
}

bool LibgompFallbackInspector::parseGompTaskText(const QString& gdbStructText,
                                                 uint64_t taskAddress,
                                                 GompTaskRecord* outTask) {
    if (!outTask || gdbStructText.trimmed().isEmpty()) return false;
    outTask->taskAddress = taskAddress;
    bool matchedAny = false;
    QString tok;
    if (extractScalarField(gdbStructText, QStringLiteral("parent"), &tok)) {
        outTask->parentTaskAddress = parseHexOrDecU64(tok);
        matchedAny = true;
    }
    if (extractScalarField(gdbStructText, QStringLiteral("kind"), &tok)) {
        const QString low = tok.toLower();
        if (low.contains(QStringLiteral("implicit"))) outTask->kind = QStringLiteral("implicit");
        else if (low.contains(QStringLiteral("waiting"))) outTask->kind = QStringLiteral("waiting");
        else if (low.contains(QStringLiteral("undeferred"))) outTask->kind = QStringLiteral("undeferred");
        else if (low.contains(QStringLiteral("tied"))) outTask->kind = QStringLiteral("tied");
        else outTask->kind = tok;
        matchedAny = true;
    }
    QString icvBlock;
    if (extractNestedBraceBlock(gdbStructText, QStringLiteral("icv"), &icvBlock)) {
        outTask->hasIcv = parseGompIcvText(icvBlock, &outTask->icv);
        matchedAny = matchedAny || outTask->hasIcv;
    }
    return matchedAny;
}

OmpdSnapshot LibgompFallbackInspector::buildSnapshot(const GompProbeSnapshot& probe,
                                                     const QString& diagnosticNote) {
    OmpdSnapshot snap;
    snap.ompdLibraryLoaded = false;
    snap.ompdApiVersion = 0;
    snap.backendMode = QStringLiteral("libgomp-fallback");
    snap.libraryPath = QStringLiteral("libgomp.so (DWARF/symbol fallback)");
    snap.statusMessage = diagnosticNote.isEmpty()
                             ? QStringLiteral("GCC libgomp DWARF/symbol fallback (libompd.so unavailable)")
                             : diagnosticNote;

    if (!probe.hasGlobalIcv && probe.teams.isEmpty() && probe.threads.isEmpty() && probe.tasks.isEmpty()) {
        snap.hasOpenmpRuntime = false;
        return snap;
    }
    snap.hasOpenmpRuntime = true;

    if (probe.hasGlobalIcv) {
        appendIcvEntries(probe.globalIcv, OmpIcvScope::Global, 0, QStringLiteral("Global (gomp_global_icv)"),
                         nullptr, &snap.icvs);
    }

    // 1. Canonicalize gomp_team* addresses to sequential teamIds and wire parentTeamId via prev_ts.team.
    QHash<uint64_t, uint64_t> addrToTeamId;
    QHash<uint64_t, OmpTeamInfo> teamById;
    QHash<uint64_t, uint64_t> teamIdToPrevAddr;
    uint64_t nextTeamId = 1;

    auto ensureTeam = [&](uint64_t teamAddr, uint64_t prevAddr, int level, uint64_t fnAddr,
                          const QString& fnName, const QString& loc) -> uint64_t {
        if (teamAddr == 0ULL) return 0ULL;
        if (addrToTeamId.contains(teamAddr)) {
            const uint64_t existingId = addrToTeamId.value(teamAddr);
            if (prevAddr != 0ULL && !teamIdToPrevAddr.contains(existingId)) {
                teamIdToPrevAddr.insert(existingId, prevAddr);
            }
            if (level > teamById[existingId].parallelLevel) {
                teamById[existingId].parallelLevel = level;
            }
            return existingId;
        }
        const uint64_t tid = nextTeamId++;
        addrToTeamId.insert(teamAddr, tid);
        OmpTeamInfo info;
        info.teamId = tid;
        info.parallelLevel = (std::max)(1, level);
        QString resolvedName = fnName;
        if (resolvedName.isEmpty() && fnAddr != 0ULL) resolvedName = probe.symbolByAddress.value(fnAddr);
        info.regionName = resolvedName.isEmpty() ? QStringLiteral("gomp_team@0x%1").arg(teamAddr, 0, 16)
                                                 : resolvedName;
        info.sourceLocation = loc;
        teamById.insert(tid, std::move(info));
        if (prevAddr != 0ULL) teamIdToPrevAddr.insert(tid, prevAddr);
        return tid;
    };

    for (const auto& tRec : probe.teams) {
        const uint64_t tid = ensureTeam(tRec.teamAddress, tRec.prevTeamAddress, static_cast<int>(tRec.level),
                                        tRec.fnAddress, tRec.fnName, tRec.sourceLocation);
        if (tid != 0ULL && (tRec.hasIcvOverride || tRec.nthreads > 0)) {
            GompIcvState teamIcv = tRec.icv;
            if (teamIcv.nthreadsVar == 0 && tRec.nthreads > 0) teamIcv.nthreadsVar = tRec.nthreads;
            appendIcvEntries(teamIcv, OmpIcvScope::Parallel, tid,
                             QStringLiteral("Team #%1 (Level %2)").arg(tid).arg(teamById[tid].parallelLevel),
                             &teamById[tid].icvs, &snap.icvs);
        }
    }

    for (const auto& thRec : probe.threads) {
        if (thRec.prevTeamAddress != 0ULL && !addrToTeamId.contains(thRec.prevTeamAddress)) {
            (void)ensureTeam(thRec.prevTeamAddress, 0ULL, (std::max)(1, thRec.level - 1), 0ULL, QString(), QString());
        }
        (void)ensureTeam(thRec.teamAddress, thRec.prevTeamAddress, thRec.level, thRec.fnAddress, QString(), QString());
    }

    for (auto it = teamIdToPrevAddr.constBegin(); it != teamIdToPrevAddr.constEnd(); ++it) {
        const uint64_t childId = it.key();
        const uint64_t parentId = addrToTeamId.value(it.value(), 0ULL);
        if (parentId != 0ULL && parentId != childId && teamById.contains(childId)) {
            teamById[childId].parentTeamId = parentId;
        }
    }

    // 2. Canonicalize gomp_task* addresses -> OmpTaskInfo with parent lineage and Task-scope ICVs.
    QHash<uint64_t, uint64_t> addrToTaskId;
    uint64_t nextTaskId = 1;
    for (const auto& tk : probe.tasks) {
        if (tk.taskAddress != 0ULL && !addrToTaskId.contains(tk.taskAddress)) {
            addrToTaskId.insert(tk.taskAddress, nextTaskId++);
        }
    }
    for (const auto& tk : probe.tasks) {
        OmpTaskInfo info;
        info.taskId = addrToTaskId.value(tk.taskAddress, nextTaskId++);
        info.parentTaskId = addrToTaskId.value(tk.parentTaskAddress, 0ULL);
        info.generatingTaskId = info.parentTaskId;
        info.teamId = addrToTeamId.value(tk.teamAddress, 0ULL);
        info.ompThreadNum = tk.ompThreadNum;
        info.isImplicit = (tk.kind.compare(QStringLiteral("implicit"), Qt::CaseInsensitive) == 0);
        info.state = (tk.kind.compare(QStringLiteral("waiting"), Qt::CaseInsensitive) == 0)
                         ? QStringLiteral("suspended")
                         : QStringLiteral("executing");
        info.label = tk.label.isEmpty()
                         ? QStringLiteral("gomp_task@0x%1 (%2)")
                               .arg(tk.taskAddress, 0, 16)
                               .arg(tk.kind.isEmpty() ? QStringLiteral("task") : tk.kind)
                         : tk.label;
        if (tk.hasIcv) {
            appendIcvEntries(tk.icv, OmpIcvScope::Task, info.taskId,
                             QStringLiteral("Task #%1 (%2)").arg(info.taskId).arg(info.label),
                             &info.icvs, &snap.icvs);
        }
        snap.tasks.append(std::move(info));
    }

    // 3. Populate threads into their active gomp_team and emit Thread-scope ICVs.
    for (const auto& thRec : probe.threads) {
        const uint64_t tid = addrToTeamId.value(thRec.teamAddress, 0ULL);
        if (tid == 0ULL || !teamById.contains(tid)) continue;
        OmpTeamInfo& team = teamById[tid];

        OmpThreadInfo info;
        info.debuggerThreadId = thRec.debuggerThreadId;
        info.osTid = thRec.osTid > 0 ? thRec.osTid : static_cast<qint64>(thRec.debuggerThreadId);
        info.ompThreadNum = thRec.teamIdNum >= 0 ? thRec.teamIdNum : team.threads.size();
        info.teamId = tid;
        info.parallelLevel = team.parallelLevel;
        info.isMaster = (info.ompThreadNum == 0);
        info.activeTaskId = addrToTaskId.value(thRec.taskAddress, 0ULL);
        info.barrierState = OmpdInspector::classifyBarrierFromFrames(thRec.frames, &info.barrierLabel);

        // Build enclosingTeamIds chain outermost -> innermost.
        QVector<uint64_t> chain;
        uint64_t cur = tid;
        QSet<uint64_t> visited;
        while (cur != 0ULL && !visited.contains(cur) && teamById.contains(cur)) {
            visited.insert(cur);
            chain.append(cur);
            cur = teamById[cur].parentTeamId;
        }
        std::reverse(chain.begin(), chain.end());
        info.enclosingTeamIds = chain;

        for (const auto& fr : thRec.frames) {
            if (OmpdInspector::isOpenMpRuntimeFrame(fr.function)) continue;
            info.activeFunction = fr.function;
            info.sourceFile = fr.file;
            info.sourceLine = fr.line;
            info.pcAddress = fr.address;
            break;
        }
        if (info.activeFunction.isEmpty() && thRec.fnAddress != 0ULL) {
            info.activeFunction = probe.symbolByAddress.value(thRec.fnAddress);
            info.pcAddress = thRec.fnAddress;
        }
        if (team.sourceLocation.isEmpty() && !info.sourceFile.isEmpty()) {
            const QString base = QFileInfo(info.sourceFile).fileName();
            team.sourceLocation = (info.sourceLine > 0) ? QStringLiteral("%1:%2").arg(base).arg(info.sourceLine) : base;
        }

        GompIcvState thIcv = thRec.icv;
        if (thRec.placeIndex >= 0 && thIcv.placePartitionVar.isEmpty()) {
            thIcv.placePartitionVar = QStringLiteral("{%1}").arg(thRec.placeIndex);
        }
        if (thRec.hasIcv || thRec.placeIndex >= 0) {
            appendIcvEntries(thIcv, OmpIcvScope::Thread, static_cast<uint64_t>(info.debuggerThreadId),
                             QStringLiteral("OMP Thread #%1 (GDB #%2)").arg(info.ompThreadNum).arg(info.debuggerThreadId),
                             &info.icvs, &snap.icvs);
        }
        team.threads.append(std::move(info));
    }

    // 4. Assemble nested team hierarchy (Level 1 roots -> nestedTeams children).
    QHash<uint64_t, QVector<uint64_t>> childrenByParent;
    QVector<uint64_t> rootIds;
    for (auto it = teamById.constBegin(); it != teamById.constEnd(); ++it) {
        if (it.value().parentTeamId == 0ULL) {
            rootIds.append(it.key());
        } else {
            childrenByParent[it.value().parentTeamId].append(it.key());
        }
    }
    std::function<OmpTeamInfo(uint64_t)> assemble = [&](uint64_t teamId) -> OmpTeamInfo {
        OmpTeamInfo node = teamById.value(teamId);
        QVector<uint64_t> cids = childrenByParent.value(teamId);
        std::sort(cids.begin(), cids.end());
        for (uint64_t cid : cids) {
            node.nestedTeams.append(assemble(cid));
        }
        return node;
    };

    std::sort(rootIds.begin(), rootIds.end());
    uint64_t nextRegId = 1;
    for (uint64_t rid : rootIds) {
        OmpTeamInfo rootTeam = assemble(rid);
        OmpParallelRegion reg;
        reg.regionId = nextRegId++;
        reg.name = rootTeam.regionName;
        reg.location = rootTeam.sourceLocation;
        reg.teams.append(std::move(rootTeam));
        snap.regions.append(std::move(reg));
    }
    return snap;
}

bool LibgompFallbackInspector::isOutlinedOmpDataStruct(const QString& varName, const QString& varType) {
    const QString n = varName.trimmed();
    static const QRegularExpression kNameRe(QStringLiteral("^(?:\\.|__)omp_data_[iso](?:[._]\\d+)?$"));
    if (kNameRe.match(n).hasMatch()) return true;
    const QString t = varType.trimmed();
    return t.contains(QStringLiteral(".omp_data_s")) ||
           t.contains(QStringLiteral(".omp_data_i")) ||
           t.contains(QStringLiteral(".omp_data_o"));
}

QString LibgompFallbackInspector::sharingKindTag(OmpDataSharingKind kind) {
    switch (kind) {
        case OmpDataSharingKind::None: return QString();
        case OmpDataSharingKind::Shared: return QStringLiteral("shared");
        case OmpDataSharingKind::Private: return QStringLiteral("private");
        case OmpDataSharingKind::Firstprivate: return QStringLiteral("firstprivate");
        case OmpDataSharingKind::Threadprivate: return QStringLiteral("threadprivate");
    }
    return QString();
}

OmpDataSharingKind LibgompFallbackInspector::parseSharingTag(const QString& text) {
    const QString low = text.trimmed().toLower();
    if (low == QLatin1String("shared")) return OmpDataSharingKind::Shared;
    if (low == QLatin1String("firstprivate")) return OmpDataSharingKind::Firstprivate;
    if (low == QLatin1String("threadprivate")) return OmpDataSharingKind::Threadprivate;
    if (low == QLatin1String("private") || low == QLatin1String("lastprivate")) return OmpDataSharingKind::Private;
    return OmpDataSharingKind::None;
}

OmpDataSharingKind LibgompFallbackInspector::classifyVariableSharing(const QString& containerName,
                                                                     const QString& fieldName,
                                                                     const QString& fieldType,
                                                                     const QString& fieldValue,
                                                                     const QString& explicitHint) {
    if (const OmpDataSharingKind hinted = parseSharingTag(explicitHint); hinted != OmpDataSharingKind::None) {
        return hinted;
    }
    if (isThreadprivateMarker(fieldName, fieldType)) {
        return OmpDataSharingKind::Threadprivate;
    }
    const QString cName = containerName.trimmed();
    if (isOutlinedOmpDataStruct(cName)) {
        if (cName.contains(QStringLiteral("omp_data_o"))) {
            return OmpDataSharingKind::Shared;
        }
        if (isPointerOrRefType(fieldType) || (fieldType.trimmed().isEmpty() && looksLikeHexAddress(fieldValue))) {
            return OmpDataSharingKind::Shared;
        }
        return OmpDataSharingKind::Firstprivate;
    }
    return OmpDataSharingKind::Private;
}

QString LibgompFallbackInspector::buildOutlinedWatchExpression(const QString& containerName,
                                                               const QString& containerType,
                                                               const QString& fieldName) {
    const QString cName = containerName.trimmed();
    const QString fName = fieldName.trimmed();
    if (cName.isEmpty() || fName.isEmpty()) return fName;
    const bool isPtr = containerType.contains(QLatin1Char('*')) || cName.contains(QStringLiteral("omp_data_i"));
    return isPtr ? QStringLiteral("(%1)->%2").arg(cName, fName)
                 : QStringLiteral("(%1).%2").arg(cName, fName);
}

QVector<UnpackedOmpVariable> LibgompFallbackInspector::parseInlineStructMembers(const QString& containerName,
                                                                                const QString& containerType,
                                                                                const QString& rawStructValue) {
    QVector<UnpackedOmpVariable> out;
    const int openIdx = rawStructValue.indexOf(QLatin1Char('{'));
    const int closeIdx = rawStructValue.lastIndexOf(QLatin1Char('}'));
    if (openIdx < 0 || closeIdx <= openIdx + 1) return out;

    const QString body = rawStructValue.mid(openIdx + 1, closeIdx - openIdx - 1).trimmed();
    if (body.isEmpty() || body == QLatin1String("...")) return out;

    QStringList entries;
    int braceDepth = 0;
    int parenDepth = 0;
    bool inStr = false;
    int segStart = 0;
    for (int i = 0; i < body.size(); ++i) {
        const QChar c = body.at(i);
        if (c == QLatin1Char('"') && (i == 0 || body.at(i - 1) != QLatin1Char('\\'))) {
            inStr = !inStr;
            continue;
        }
        if (inStr) continue;
        if (c == QLatin1Char('{')) ++braceDepth;
        else if (c == QLatin1Char('}')) --braceDepth;
        else if (c == QLatin1Char('(')) ++parenDepth;
        else if (c == QLatin1Char(')')) --parenDepth;
        else if (c == QLatin1Char(',') && braceDepth == 0 && parenDepth == 0) {
            entries.append(body.mid(segStart, i - segStart).trimmed());
            segStart = i + 1;
        }
    }
    if (segStart < body.size()) {
        entries.append(body.mid(segStart).trimmed());
    }

    for (const QString& entry : entries) {
        const int eqIdx = entry.indexOf(QLatin1Char('='));
        if (eqIdx <= 0) continue;
        const QString fName = entry.left(eqIdx).trimmed();
        const QString fVal = entry.mid(eqIdx + 1).trimmed();
        if (fName.isEmpty()) continue;

        QString inferredType;
        if (fVal.startsWith(QLatin1Char('('))) {
            const int endParen = fVal.indexOf(QLatin1Char(')'));
            if (endParen > 1) inferredType = fVal.mid(1, endParen - 1).trimmed();
        }
        UnpackedOmpVariable var;
        var.name = fName;
        var.value = fVal;
        var.type = inferredType;
        var.watchExpression = buildOutlinedWatchExpression(containerName, containerType, fName);
        var.sharing = classifyVariableSharing(containerName, fName, inferredType, fVal);
        out.append(std::move(var));
    }
    return out;
}

}  // namespace gridlock::core::hpc
