/**
 * @file test_ompd_hierarchy.cpp
 * @brief Unit tests for OMPD `omp-tools.h` handle traversal (`address_space` -> `thread` -> enclosing `parallel`
 *        chain -> generating/scheduling `task` handles), multi-scope ICV queries, and nested fallback/JSON teams.
 */

#include <cstring>
#include <unordered_map>

#include <QtTest/QtTest>

#include "../../src/core/hpc/openmp/LibgompFallbackInspector.hpp"
#include "../../src/core/hpc/openmp/OmpdInspector.hpp"
#include "../../src/core/models/VariableTreeModel.hpp"

namespace {

using namespace gridlock::core::hpc;

struct MockOmpdState {
    int allocAspace = 0;
    int relAspace = 0;
    int allocThread = 0;
    int relThread = 0;
    int allocParallel = 0;
    int relParallel = 0;
    int allocTask = 0;
    int relTask = 0;
};

struct MockAspaceHandle {
    MockOmpdState* state = nullptr;
};

struct MockThreadHandle {
    MockOmpdState* state = nullptr;
    qint64 lwp = 0;
    int ompTid = 0;
    int parallelId = 0;
    int taskId = 0;
    ompd_word_t omptState = 0x001;
};

struct MockParallelHandle {
    MockOmpdState* state = nullptr;
    int id = 0;  // 1 = outer team (L1), 2 = nested team (L2)
};

struct MockTaskHandle {
    MockOmpdState* state = nullptr;
    int id = 0;  // 101 = implicit outer, 102 = explicit child, 103 = generating parent, 104 = scheduling task
};

struct MockIcvSpec {
    ompd_icv_id_t id;
    const char* name;
    ompd_scope_t scope;
};

constexpr MockIcvSpec kMockIcvs[] = {
    {1, "max-active-levels-var", ompd_scope_global},
    {2, "nest-var", ompd_scope_global},
    {3, "place-partition-var", ompd_scope_address_space},
    {4, "nthreads-var", ompd_scope_parallel},
    {5, "bind-var", ompd_scope_parallel},
    {6, "dyn-var", ompd_scope_task},
    {7, "run-sched-var", ompd_scope_task},
    {8, "nthreads-var", ompd_scope_thread},
    {9, "place-partition-var", ompd_scope_thread},
    {10, "thread-num-var", ompd_scope_thread},
    {11, "implicit-task-var", ompd_scope_task},
};

ompd_rc_t mockProcessInit(ompd_address_space_context_t* ctx, ompd_address_space_handle_t** handle) {
    auto* st = reinterpret_cast<MockOmpdState*>(ctx);
    if (!st || !handle) return ompd_rc_bad_input;
    ++st->allocAspace;
    *handle = reinterpret_cast<ompd_address_space_handle_t*>(new MockAspaceHandle{st});
    return ompd_rc_ok;
}

ompd_rc_t mockRelAspace(ompd_address_space_handle_t* handle) {
    auto* h = reinterpret_cast<MockAspaceHandle*>(handle);
    if (!h) return ompd_rc_bad_input;
    ++h->state->relAspace;
    delete h;
    return ompd_rc_ok;
}

ompd_rc_t mockGetThreadHandle(ompd_address_space_handle_t* aspace,
                              ompd_thread_id_t kind,
                              ompd_size_t sizeofId,
                              const void* threadId,
                              ompd_thread_handle_t** out) {
    auto* as = reinterpret_cast<MockAspaceHandle*>(aspace);
    if (!as || !threadId || !out || kind != kOmpdThreadIdLwp || sizeofId != sizeof(qint64)) {
        return ompd_rc_unavailable;
    }
    qint64 lwp = 0;
    std::memcpy(&lwp, threadId, sizeof(lwp));
    auto* th = new MockThreadHandle{};
    th->state = as->state;
    th->lwp = lwp;
    if (lwp == 9001) {
        th->ompTid = 0;
        th->parallelId = 1;
        th->taskId = 101;
        th->omptState = 0x001;
    } else if (lwp == 9002) {
        th->ompTid = 0;
        th->parallelId = 2;
        th->taskId = 102;
        th->omptState = 0x001;
    } else if (lwp == 9003) {
        th->ompTid = 1;
        th->parallelId = 2;
        th->taskId = 101;
        th->omptState = 0x014;  // Explicit barrier
    } else {
        delete th;
        return ompd_rc_unavailable;
    }
    ++as->state->allocThread;
    *out = reinterpret_cast<ompd_thread_handle_t*>(th);
    return ompd_rc_ok;
}

ompd_rc_t mockRelThread(ompd_thread_handle_t* handle) {
    auto* h = reinterpret_cast<MockThreadHandle*>(handle);
    if (!h) return ompd_rc_bad_input;
    ++h->state->relThread;
    delete h;
    return ompd_rc_ok;
}

ompd_rc_t mockGetState(ompd_thread_handle_t* handle, ompd_word_t* state, ompd_wait_id_t* waitId) {
    auto* h = reinterpret_cast<MockThreadHandle*>(handle);
    if (!h || !state) return ompd_rc_bad_input;
    *state = h->omptState;
    if (waitId) *waitId = 0;
    return ompd_rc_ok;
}

ompd_rc_t mockGetCurrParallel(ompd_thread_handle_t* handle, ompd_parallel_handle_t** out) {
    auto* h = reinterpret_cast<MockThreadHandle*>(handle);
    if (!h || !out || h->parallelId == 0) return ompd_rc_unavailable;
    ++h->state->allocParallel;
    *out = reinterpret_cast<ompd_parallel_handle_t*>(new MockParallelHandle{h->state, h->parallelId});
    return ompd_rc_ok;
}

ompd_rc_t mockGetEnclosingParallel(ompd_parallel_handle_t* handle, ompd_parallel_handle_t** out) {
    auto* p = reinterpret_cast<MockParallelHandle*>(handle);
    if (!p || !out) return ompd_rc_bad_input;
    if (p->id == 2) {
        ++p->state->allocParallel;
        *out = reinterpret_cast<ompd_parallel_handle_t*>(new MockParallelHandle{p->state, 1});
        return ompd_rc_ok;
    }
    *out = nullptr;
    return ompd_rc_unavailable;
}

ompd_rc_t mockGetTaskParallel(ompd_task_handle_t* taskHandle, ompd_parallel_handle_t** out) {
    auto* t = reinterpret_cast<MockTaskHandle*>(taskHandle);
    if (!t || !out) return ompd_rc_bad_input;
    const int pid = (t->id == 102 || t->id == 103 || t->id == 104) ? 2 : 1;
    ++t->state->allocParallel;
    *out = reinterpret_cast<ompd_parallel_handle_t*>(new MockParallelHandle{t->state, pid});
    return ompd_rc_ok;
}

ompd_rc_t mockRelParallel(ompd_parallel_handle_t* handle) {
    auto* p = reinterpret_cast<MockParallelHandle*>(handle);
    if (!p) return ompd_rc_bad_input;
    ++p->state->relParallel;
    delete p;
    return ompd_rc_ok;
}

ompd_rc_t mockCompareParallel(ompd_parallel_handle_t* a, ompd_parallel_handle_t* b, int* cmp) {
    auto* pa = reinterpret_cast<MockParallelHandle*>(a);
    auto* pb = reinterpret_cast<MockParallelHandle*>(b);
    if (!pa || !pb || !cmp) return ompd_rc_bad_input;
    *cmp = (pa->id < pb->id) ? -1 : (pa->id > pb->id ? 1 : 0);
    return ompd_rc_ok;
}

ompd_rc_t mockGetCurrTask(ompd_thread_handle_t* handle, ompd_task_handle_t** out) {
    auto* h = reinterpret_cast<MockThreadHandle*>(handle);
    if (!h || !out || h->taskId == 0) return ompd_rc_unavailable;
    ++h->state->allocTask;
    *out = reinterpret_cast<ompd_task_handle_t*>(new MockTaskHandle{h->state, h->taskId});
    return ompd_rc_ok;
}

ompd_rc_t mockGetGeneratingTask(ompd_task_handle_t* handle, ompd_task_handle_t** out) {
    auto* t = reinterpret_cast<MockTaskHandle*>(handle);
    if (!t || !out) return ompd_rc_bad_input;
    if (t->id == 102) {
        ++t->state->allocTask;
        *out = reinterpret_cast<ompd_task_handle_t*>(new MockTaskHandle{t->state, 103});
        return ompd_rc_ok;
    }
    return ompd_rc_unavailable;
}

ompd_rc_t mockGetSchedulingTask(ompd_task_handle_t* handle, ompd_task_handle_t** out) {
    auto* t = reinterpret_cast<MockTaskHandle*>(handle);
    if (!t || !out) return ompd_rc_bad_input;
    if (t->id == 102) {
        ++t->state->allocTask;
        *out = reinterpret_cast<ompd_task_handle_t*>(new MockTaskHandle{t->state, 104});
        return ompd_rc_ok;
    }
    return ompd_rc_unavailable;
}

ompd_rc_t mockRelTask(ompd_task_handle_t* handle) {
    auto* t = reinterpret_cast<MockTaskHandle*>(handle);
    if (!t) return ompd_rc_bad_input;
    ++t->state->relTask;
    delete t;
    return ompd_rc_ok;
}

ompd_rc_t mockCompareTask(ompd_task_handle_t* a, ompd_task_handle_t* b, int* cmp) {
    auto* ta = reinterpret_cast<MockTaskHandle*>(a);
    auto* tb = reinterpret_cast<MockTaskHandle*>(b);
    if (!ta || !tb || !cmp) return ompd_rc_bad_input;
    *cmp = (ta->id < tb->id) ? -1 : (ta->id > tb->id ? 1 : 0);
    return ompd_rc_ok;
}

ompd_rc_t mockGetTaskFunction(ompd_task_handle_t* handle, ompd_address_t* entry) {
    auto* t = reinterpret_cast<MockTaskHandle*>(handle);
    if (!t || !entry) return ompd_rc_bad_input;
    entry->segment = 0;
    entry->address = 0x500000ULL + static_cast<uint64_t>(t->id) * 0x100ULL;
    return ompd_rc_ok;
}

ompd_rc_t mockGetTaskFrame(ompd_task_handle_t* handle,
                           ompd_frame_info_t* exitFrame,
                           ompd_frame_info_t* enterFrame) {
    auto* t = reinterpret_cast<MockTaskHandle*>(handle);
    if (!t || !exitFrame || !enterFrame) return ompd_rc_bad_input;
    exitFrame->frame_address = {0, 0x7fff0000ULL + static_cast<uint64_t>(t->id) * 0x20ULL};
    enterFrame->frame_address = {0, 0x600000ULL + static_cast<uint64_t>(t->id) * 0x10ULL};
    return ompd_rc_ok;
}

ompd_rc_t mockEnumerateIcvs(ompd_address_space_handle_t*,
                            ompd_icv_id_t current,
                            ompd_icv_id_t* nextId,
                            const char** nextName,
                            ompd_scope_t* nextScope,
                            int* more) {
    constexpr int count = static_cast<int>(sizeof(kMockIcvs) / sizeof(kMockIcvs[0]));
    int idx = 0;
    if (current != kOmpdIcvUndefined) {
        idx = count;
        for (int i = 0; i < count; ++i) {
            if (kMockIcvs[i].id == current) {
                idx = i + 1;
                break;
            }
        }
    }
    if (idx >= count) {
        *more = 0;
        return ompd_rc_unavailable;
    }
    *nextId = kMockIcvs[idx].id;
    *nextName = kMockIcvs[idx].name;
    *nextScope = kMockIcvs[idx].scope;
    *more = (idx + 1 < count) ? 1 : 0;
    return ompd_rc_ok;
}

ompd_rc_t mockGetIcvFromScope(void* handle, ompd_scope_t scope, ompd_icv_id_t icvId, ompd_word_t* outVal) {
    if (!handle || !outVal) return ompd_rc_bad_input;
    switch (icvId) {
        case 1:  // max-active-levels-var (global)
            if (scope != ompd_scope_global) return ompd_rc_bad_input;
            *outVal = 3;
            return ompd_rc_ok;
        case 2:  // nest-var (global)
            if (scope != ompd_scope_global) return ompd_rc_bad_input;
            *outVal = 1;
            return ompd_rc_ok;
        case 3:  // place-partition-var (string-valued)
        case 4:  // nthreads-var (parallel string list)
        case 7:  // run-sched-var (task string "guided,8")
        case 9:  // place-partition-var (thread string)
            return ompd_rc_incompatible;
        case 5: {  // bind-var (parallel)
            auto* p = reinterpret_cast<MockParallelHandle*>(handle);
            *outVal = (p->id == 1) ? 4 : 3;  // spread on L1, close on L2
            return ompd_rc_ok;
        }
        case 6:  // dyn-var (task)
            *outVal = 0;
            return ompd_rc_ok;
        case 8:  // nthreads-var (thread)
            *outVal = 2;
            return ompd_rc_ok;
        case 10: {  // thread-num-var (thread)
            auto* th = reinterpret_cast<MockThreadHandle*>(handle);
            *outVal = th->ompTid;
            return ompd_rc_ok;
        }
        case 11: {  // implicit-task-var (task)
            auto* tk = reinterpret_cast<MockTaskHandle*>(handle);
            *outVal = (tk->id == 101) ? 1 : 0;
            return ompd_rc_ok;
        }
        default:
            return ompd_rc_unavailable;
    }
}

ompd_rc_t mockGetIcvStringFromScope(void* handle, ompd_scope_t, ompd_icv_id_t icvId, const char** outStr) {
    if (!handle || !outStr) return ompd_rc_bad_input;
    switch (icvId) {
        case 3:
            *outStr = "{0:4},{4:4}";
            return ompd_rc_ok;
        case 4: {
            auto* p = reinterpret_cast<MockParallelHandle*>(handle);
            *outStr = (p->id == 1) ? "4,2" : "2";
            return ompd_rc_ok;
        }
        case 7:
            *outStr = "guided,8";
            return ompd_rc_ok;
        case 9:
            *outStr = "{0:2}";
            return ompd_rc_ok;
        default:
            return ompd_rc_unavailable;
    }
}

OmpdFunctionTable makeMockOmpdAbi() {
    OmpdFunctionTable abi;
    abi.process_initialize = &mockProcessInit;
    abi.rel_address_space_handle = &mockRelAspace;
    abi.get_thread_handle = &mockGetThreadHandle;
    abi.rel_thread_handle = &mockRelThread;
    abi.get_state = &mockGetState;
    abi.get_curr_parallel_handle = &mockGetCurrParallel;
    abi.get_enclosing_parallel_handle = &mockGetEnclosingParallel;
    abi.get_task_parallel_handle = &mockGetTaskParallel;
    abi.rel_parallel_handle = &mockRelParallel;
    abi.parallel_handle_compare = &mockCompareParallel;
    abi.get_curr_task_handle = &mockGetCurrTask;
    abi.get_generating_task_handle = &mockGetGeneratingTask;
    abi.get_scheduling_task_handle = &mockGetSchedulingTask;
    abi.rel_task_handle = &mockRelTask;
    abi.task_handle_compare = &mockCompareTask;
    abi.get_task_function = &mockGetTaskFunction;
    abi.get_task_frame = &mockGetTaskFrame;
    abi.enumerate_icvs = &mockEnumerateIcvs;
    abi.get_icv_from_scope = &mockGetIcvFromScope;
    abi.get_icv_string_from_scope = &mockGetIcvStringFromScope;
    return abi;
}

}  // namespace

class TestOmpdHierarchy : public QObject {
    Q_OBJECT

private slots:
    void testOmpdHandleTraversalAndMultiScopeIcvs() {
        MockOmpdState state;
        OmpdInspector inspector(makeMockOmpdAbi(), 201811ULL, QStringLiteral("mock-ompd"));
        QVERIFY(inspector.isOmpdLibraryAvailable());
        QVERIFY(inspector.hasFullOmpdTraversal());
        QCOMPARE(inspector.ompdApiVersion(), 201811ULL);

        OmpdTargetContext ctx;
        ctx.addressSpaceContext = reinterpret_cast<ompd_address_space_context_t*>(&state);

        ThreadEntry t1;
        t1.threadId = 1;
        t1.name = QStringLiteral("Thread 1 (LWP 9001)");
        t1.topFrameSummary = QStringLiteral("outer_loop._omp_fn.0");
        ThreadEntry t2;
        t2.threadId = 2;
        t2.name = QStringLiteral("Thread 2 (LWP 9002)");
        t2.topFrameSummary = QStringLiteral("inner_tile._omp_fn.1");
        ThreadEntry t3;
        t3.threadId = 3;
        t3.name = QStringLiteral("Thread 3 (LWP 9003)");
        t3.topFrameSummary = QStringLiteral("inner_tile._omp_fn.1");
        ctx.threads = {t1, t2, t3};

        ctx.symbolNameByAddress.insert(0x506500ULL, QStringLiteral("implicit_outer_task"));
        ctx.symbolNameByAddress.insert(0x506600ULL, QStringLiteral("explicit_child_task"));
        ctx.symbolNameByAddress.insert(0x506700ULL, QStringLiteral("generator_parent_task"));
        ctx.symbolNameByAddress.insert(0x506800ULL, QStringLiteral("suspended_scheduler_task"));

        const OmpdSnapshot snap = inspector.inspectFromOmpdAddressSpace(ctx);

        // Zero handle leaks across all OMPD handle kinds.
        QCOMPARE(state.allocAspace, 1);
        QCOMPARE(state.relAspace, state.allocAspace);
        QCOMPARE(state.allocThread, 3);
        QCOMPARE(state.relThread, state.allocThread);
        QVERIFY(state.allocParallel >= 3);
        QCOMPARE(state.relParallel, state.allocParallel);
        QVERIFY(state.allocTask >= 4);
        QCOMPARE(state.relTask, state.allocTask);

        // Verify nested parallel hierarchy: L1 outer team -> L2 nested team.
        QVERIFY(snap.hasOpenmpRuntime);
        QVERIFY(snap.ompdLibraryLoaded);
        QCOMPARE(snap.maxParallelDepth(), 2);
        QCOMPARE(snap.totalOmpThreads(), 3);
        QCOMPARE(snap.totalBarrierWaiters(), 1);
        QCOMPARE(snap.regions.size(), 1);
        QCOMPARE(snap.regions[0].teams.size(), 1);

        const OmpTeamInfo& outer = snap.regions[0].teams[0];
        QCOMPARE(outer.parallelLevel, 1);
        QCOMPARE(outer.parentTeamId, 0ULL);
        QCOMPARE(outer.threads.size(), 1);
        QCOMPARE(outer.nestedTeams.size(), 1);

        const OmpTeamInfo& inner = outer.nestedTeams[0];
        QCOMPARE(inner.parallelLevel, 2);
        QCOMPARE(inner.parentTeamId, outer.teamId);
        QCOMPARE(inner.threads.size(), 2);
        QCOMPARE(inner.threads[0].enclosingTeamIds.size(), 2);
        QCOMPARE(inner.threads[0].enclosingTeamIds[0], outer.teamId);
        QCOMPARE(inner.threads[0].enclosingTeamIds[1], inner.teamId);
        QCOMPARE(inner.threads[1].barrierState, OmpBarrierState::ExplicitBarrier);

        // Verify generating & scheduling task lineage.
        bool foundChildTask = false;
        for (const auto& tk : snap.tasks) {
            if (tk.label == QStringLiteral("explicit_child_task")) {
                foundChildTask = true;
                QVERIFY(tk.generatingTaskId != 0ULL);
                QVERIFY(tk.schedulingTaskId != 0ULL);
                QVERIFY(tk.generatingTaskId != tk.schedulingTaskId);
                QCOMPARE(tk.parentTaskId, tk.generatingTaskId);
                QCOMPARE(tk.teamId, inner.teamId);
                QVERIFY(tk.entryAddress == 0x506600ULL);
                QVERIFY(tk.enterFrameAddress != 0ULL);
                QVERIFY(tk.exitFrameAddress != 0ULL);
                QVERIFY(!tk.isImplicit);
            }
        }
        QVERIFY2(foundChildTask, "Expected explicit_child_task with generating & scheduling lineage");

        // Verify all 4 ICV scopes & all 7 required OpenMP ICV names.
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Global).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Parallel).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Task).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Thread).isEmpty());

        QSet<QString> observedIcvNames;
        QHash<QString, QString> firstValueByKey;
        for (const auto& icv : snap.icvs) {
            observedIcvNames.insert(icv.name);
            const QString key = QStringLiteral("%1:%2").arg(OmpdInspector::icvScopeName(icv.scope), icv.name);
            if (!firstValueByKey.contains(key)) firstValueByKey.insert(key, icv.value);
        }
        for (const QString& req : OmpdInspector::trackedIcvNames()) {
            QVERIFY2(observedIcvNames.contains(req), qPrintable(QStringLiteral("Missing ICV: %1").arg(req)));
        }
        QCOMPARE(firstValueByKey.value(QStringLiteral("Global:max-active-levels-var")), QStringLiteral("3"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Global:nest-var")), QStringLiteral("true"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Global:place-partition-var")), QStringLiteral("{0:4},{4:4}"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Parallel:nthreads-var")), QStringLiteral("4,2"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Parallel:bind-var")), QStringLiteral("spread"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Task:dyn-var")), QStringLiteral("false"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Task:run-sched-var")), QStringLiteral("guided,8"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Thread:nthreads-var")), QStringLiteral("2"));
        QCOMPARE(firstValueByKey.value(QStringLiteral("Thread:place-partition-var")), QStringLiteral("{0:2}"));
    }

    void testFallbackNestedParallelDiscoveryAndJsonParsing() {
        OmpdInspector fallback(QStringLiteral("/nonexistent/libompd.so"));
        QVERIFY(!fallback.isOmpdLibraryAvailable());

        auto mkFrame = [](int lvl, const QString& fn, const QString& file, int line, uint64_t addr) {
            StackFrameEntry f;
            f.level = lvl;
            f.function = fn;
            f.file = file;
            f.line = line;
            f.address = addr;
            return f;
        };

        ThreadEntry t1; t1.threadId = 1; t1.name = QStringLiteral("Thread 1 (LWP 1101)");
        ThreadEntry t2; t2.threadId = 2; t2.name = QStringLiteral("Thread 2 (LWP 1102)");
        ThreadEntry t3; t3.threadId = 3; t3.name = QStringLiteral("Thread 3 (LWP 1103)");

        QHash<int, QVector<StackFrameEntry>> stacks;
        stacks[1] = {
            mkFrame(0, QStringLiteral("outer_solver._omp_fn.0"), QStringLiteral("/src/solver.cpp"), 25, 0x401000ULL),
            mkFrame(1, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 100, 0x7f1000ULL),
            mkFrame(2, QStringLiteral("main"), QStringLiteral("/src/solver.cpp"), 10, 0x400f00ULL),
        };
        stacks[2] = {
            mkFrame(0, QStringLiteral("inner_tile._omp_fn.1"), QStringLiteral("/src/solver.cpp"), 42, 0x401200ULL),
            mkFrame(1, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 100, 0x7f1000ULL),
            mkFrame(2, QStringLiteral("outer_solver._omp_fn.0"), QStringLiteral("/src/solver.cpp"), 31, 0x401080ULL),
            mkFrame(3, QStringLiteral("GOMP_parallel"), QStringLiteral("parallel.c"), 100, 0x7f1000ULL),
        };
        stacks[3] = stacks[2];

        const OmpdSnapshot snap = fallback.inspectFromDebuggerThreads({t1, t2, t3}, stacks);
        QVERIFY(snap.hasOpenmpRuntime);
        QCOMPARE(snap.maxParallelDepth(), 2);
        QCOMPARE(snap.totalOmpThreads(), 3);
        QCOMPARE(snap.regions.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].threads.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].nestedTeams.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].nestedTeams[0].parallelLevel, 2);
        QCOMPARE(snap.regions[0].teams[0].nestedTeams[0].threads.size(), 2);
        QVERIFY(snap.icvs.size() >= 7);

        // Structured JSON with flat parent_team_id linking + multi-scope ICVs + generating/scheduling tasks.
        const QByteArray nestedJson = R"({
          "api_version": 201811,
          "icvs": [
            {"scope": "global", "name": "max-active-levels-var", "value": 3, "entity_label": "Global"},
            {"scope": "global", "name": "nest-var", "value": true, "entity_label": "Global"}
          ],
          "regions": [{
            "id": 1, "name": "outer_solver._omp_fn.0", "location": "solver.cpp:25",
            "teams": [
              {
                "team_id": 10, "parallel_level": 1, "region_name": "outer_solver._omp_fn.0",
                "icvs": [{"name": "nthreads-var", "value": "4,2"}],
                "threads": [{"debugger_tid": 1, "os_tid": 5001, "omp_thread_num": 0, "is_master": true, "function": "outer_solver._omp_fn.0", "file": "solver.cpp", "line": 28}]
              },
              {
                "team_id": 20, "parent_team_id": 10, "parallel_level": 2, "region_name": "inner_tile._omp_fn.1",
                "icvs": [{"name": "bind-var", "value": "close"}],
                "threads": [
                  {"debugger_tid": 2, "os_tid": 5002, "omp_thread_num": 0, "is_master": true, "function": "inner_tile._omp_fn.1", "file": "solver.cpp", "line": 44,
                   "icvs": [{"name": "place-partition-var", "value": "{0:2}"}]}
                ]
              }
            ]
          }],
          "tasks": [{
            "task_id": 55, "generating_task_id": 12, "scheduling_task_id": 19, "team_id": 20,
            "omp_thread_num": 0, "state": "executing", "label": "tile_task",
            "icvs": [{"name": "run-sched-var", "value": "dynamic,4"}]
          }]
        })";

        const OmpdSnapshot parsed = OmpdInspector::parseStructuredOmpdJson(nestedJson, true);
        QCOMPARE(parsed.maxParallelDepth(), 2);
        QCOMPARE(parsed.regions.size(), 1);
        QCOMPARE(parsed.regions[0].teams.size(), 1);
        QCOMPARE(parsed.regions[0].teams[0].nestedTeams.size(), 1);
        QCOMPARE(parsed.regions[0].teams[0].nestedTeams[0].teamId, 20ULL);
        QCOMPARE(parsed.tasks.size(), 1);
        QCOMPARE(parsed.tasks[0].generatingTaskId, 12ULL);
        QCOMPARE(parsed.tasks[0].schedulingTaskId, 19ULL);
        QCOMPARE(parsed.tasks[0].teamId, 20ULL);
        QVERIFY(!parsed.icvsForScope(OmpIcvScope::Global).isEmpty());
        QVERIFY(!parsed.icvsForScope(OmpIcvScope::Parallel).isEmpty());
        QVERIFY(!parsed.icvsForScope(OmpIcvScope::Task).isEmpty());
        QVERIFY(!parsed.icvsForScope(OmpIcvScope::Thread).isEmpty());

        // Host libompd.so resolution sanity check when installed on this machine.
        OmpdInspector hostInspector;
        if (hostInspector.isOmpdLibraryAvailable()) {
            QVERIFY(hostInspector.hasFullOmpdTraversal());
            QVERIFY(hostInspector.ompdAbi().hasIcvQuerySymbols());
        }
    }

    void testLibgompFallbackAndOutlinedVariableUnpacking() {
        QVERIFY(LibgompFallbackInspector::hasLibgompSymbols({QStringLiteral("/usr/lib64/libgomp.so.1")}));
        QVERIFY(LibgompFallbackInspector::hasLibgompSymbols({QStringLiteral("gomp_tls_data")}));
        QVERIFY(!LibgompFallbackInspector::hasLibgompSymbols({QStringLiteral("/usr/lib64/libmpi.so.40")}));
        QVERIFY(LibgompFallbackInspector::gdbProbeExpressions().contains(QStringLiteral("gomp_global_icv")));
        QVERIFY(LibgompFallbackInspector::gdbProbeExpressions().contains(QStringLiteral("gomp_tls_data")));

        // 1. Parse real GCC libgomp DWARF struct text for gomp_global_icv, gomp_team, gomp_thread, and gomp_task.
        GompProbeSnapshot probe;
        probe.hasGlobalIcv = LibgompFallbackInspector::parseGompIcvText(
            QStringLiteral("{nthreads_var = 4, run_sched_var = GFS_GUIDED, run_sched_chunk_size = 8, "
                           "default_device_var = 0, dyn_var = false, bind_var = omp_proc_bind_spread, "
                           "place_partition_var = \"{0:4}\"}"),
            &probe.globalIcv, 3);
        QVERIFY(probe.hasGlobalIcv);
        QCOMPARE(probe.globalIcv.nthreadsVar, 4UL);
        QCOMPARE(probe.globalIcv.maxActiveLevelsVar, 3UL);
        QVERIFY(probe.globalIcv.nestVar);
        QCOMPARE(probe.globalIcv.runSchedVar, QStringLiteral("guided,8"));
        QCOMPARE(probe.globalIcv.bindVar, QStringLiteral("spread"));
        QCOMPARE(probe.globalIcv.placePartitionVar, QStringLiteral("{0:4}"));

        GompTeamStateRecord outerTeam;
        QVERIFY(LibgompFallbackInspector::parseGompTeamText(
            QStringLiteral("{nthreads = 2, prev_ts = {team = 0x0, level = 0, active_level = 0}}"),
            0x7f001000ULL, &outerTeam));
        outerTeam.fnAddress = 0x401100ULL;
        outerTeam.fnName = QStringLiteral("outer_sweep._omp_fn.0");

        GompTeamStateRecord innerTeam;
        QVERIFY(LibgompFallbackInspector::parseGompTeamText(
            QStringLiteral("{nthreads = 2, prev_ts = {team = 0x7f001000, level = 1, active_level = 1}, "
                           "icv = {nthreads_var = 2, dyn_var = false, bind_var = omp_proc_bind_close}}"),
            0x7f002000ULL, &innerTeam));
        innerTeam.fnAddress = 0x401200ULL;
        innerTeam.fnName = QStringLiteral("inner_tile._omp_fn.1");
        probe.teams = {outerTeam, innerTeam};

        GompThreadRecord th1;
        th1.debuggerThreadId = 1;
        th1.osTid = 7101;
        QVERIFY(LibgompFallbackInspector::parseGompThreadText(
            QStringLiteral("{fn = 0x401100, data = 0x7fff0100, ts = {team = 0x7f001000, team_id = 0, level = 1, active_level = 1}, "
                           "task = 0x7f009000, place = 0}"),
            &th1));

        GompThreadRecord th2;
        th2.debuggerThreadId = 2;
        th2.osTid = 7102;
        QVERIFY(LibgompFallbackInspector::parseGompThreadText(
            QStringLiteral("{fn = 0x401200, data = 0x7fff0200, ts = {team = 0x7f002000, team_id = 0, level = 2, active_level = 2}, "
                           "task = 0x7f009100, place = 2}"),
            &th2));
        StackFrameEntry barFr;
        barFr.level = 0; barFr.function = QStringLiteral("GOMP_barrier"); barFr.file = QStringLiteral("barrier.c"); barFr.line = 42;
        StackFrameEntry usrFr;
        usrFr.level = 1; usrFr.function = QStringLiteral("inner_tile._omp_fn.1"); usrFr.file = QStringLiteral("/src/tile.cpp"); usrFr.line = 64;
        th2.frames = {barFr, usrFr};
        probe.threads = {th1, th2};

        GompTaskRecord rootTask;
        QVERIFY(LibgompFallbackInspector::parseGompTaskText(
            QStringLiteral("{parent = 0x0, kind = GOMP_TASK_IMPLICIT}"), 0x7f009000ULL, &rootTask));
        rootTask.teamAddress = 0x7f001000ULL;
        rootTask.ompThreadNum = 0;

        GompTaskRecord childTask;
        QVERIFY(LibgompFallbackInspector::parseGompTaskText(
            QStringLiteral("{parent = 0x7f009000, kind = GOMP_TASK_TIED, "
                           "icv = {nthreads_var = 2, dyn_var = true, run_sched_var = GFS_DYNAMIC, run_sched_chunk_size = 4}}"),
            0x7f009100ULL, &childTask));
        childTask.teamAddress = 0x7f002000ULL;
        childTask.ompThreadNum = 0;
        childTask.label = QStringLiteral("tile_task");
        probe.tasks = {rootTask, childTask};

        const OmpdSnapshot snap = LibgompFallbackInspector::buildSnapshot(probe);
        QVERIFY(snap.hasOpenmpRuntime);
        QVERIFY(!snap.ompdLibraryLoaded);
        QCOMPARE(snap.backendMode, QStringLiteral("libgomp-fallback"));
        QCOMPARE(snap.maxParallelDepth(), 2);
        QCOMPARE(snap.totalOmpThreads(), 2);
        QCOMPARE(snap.totalBarrierWaiters(), 1);
        QCOMPARE(snap.regions.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].nestedTeams.size(), 1);
        QCOMPARE(snap.regions[0].teams[0].nestedTeams[0].threads[0].enclosingTeamIds.size(), 2);
        QCOMPARE(snap.tasks.size(), 2);
        QCOMPARE(snap.tasks[1].parentTaskId, snap.tasks[0].taskId);
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Global).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Parallel).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Task).isEmpty());
        QVERIFY(!snap.icvsForScope(OmpIcvScope::Thread).isEmpty());

        // 2. Verify compiler-outlined .omp_data_* variable unpacking across DAP & GDB/MI paths.
        QVERIFY(LibgompFallbackInspector::isOutlinedOmpDataStruct(QStringLiteral(".omp_data_i")));
        QVERIFY(LibgompFallbackInspector::isOutlinedOmpDataStruct(QStringLiteral(".omp_data_s.0")));
        QVERIFY(LibgompFallbackInspector::isOutlinedOmpDataStruct(QStringLiteral(".omp_data_o")));
        QVERIFY(!LibgompFallbackInspector::isOutlinedOmpDataStruct(QStringLiteral("grid_data")));

        gridlock::VariableTreeModel model(nullptr);
        QJsonArray dapLocals;
        dapLocals.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral(".omp_data_i")},
            {QStringLiteral("type"), QStringLiteral("struct .omp_data_s.0 *")},
            {QStringLiteral("value"), QStringLiteral("{grid = (double *) 0x7fff1000, alpha = 2.5}")}
        });
        dapLocals.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral(".omp_data_s")},
            {QStringLiteral("type"), QStringLiteral("struct .omp_data_s.1")},
            {QStringLiteral("children"), QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("tile_n")},
                            {QStringLiteral("type"), QStringLiteral("int")},
                            {QStringLiteral("value"), QStringLiteral("64")}}
            }}
        });
        dapLocals.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral(".omp_data_o")},
            {QStringLiteral("type"), QStringLiteral("struct .omp_data_o.0")},
            {QStringLiteral("children"), QJsonArray{
                QJsonObject{{QStringLiteral("name"), QStringLiteral("out_sum")},
                            {QStringLiteral("type"), QStringLiteral("double")},
                            {QStringLiteral("value"), QStringLiteral("12.0")}}
            }}
        });
        dapLocals.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("local_idx")},
            {QStringLiteral("type"), QStringLiteral("int")},
            {QStringLiteral("value"), QStringLiteral("3")}
        });
        dapLocals.append(QJsonObject{
            {QStringLiteral("name"), QStringLiteral("tls_accum")},
            {QStringLiteral("type"), QStringLiteral("__thread double")},
            {QStringLiteral("value"), QStringLiteral("9.5")}
        });

        model.onLocalsUpdated(0, 0, dapLocals);
        QCOMPARE(model.rowCount(), 6);
        QHash<QString, QString> tagByName;
        QHash<QString, QString> exprByName;
        for (int r = 0; r < model.rowCount(); ++r) {
            const QModelIndex idx = model.index(r, 0);
            const QString nm = model.data(idx, Qt::DisplayRole).toString();
            tagByName.insert(nm, model.ompSharingTag(idx));
            exprByName.insert(nm, model.expressionPath(idx));
        }
        QVERIFY(!tagByName.contains(QStringLiteral(".omp_data_i")));
        QVERIFY(!tagByName.contains(QStringLiteral(".omp_data_s")));
        QVERIFY(!tagByName.contains(QStringLiteral(".omp_data_o")));
        QCOMPARE(tagByName.value(QStringLiteral("grid")), QStringLiteral("shared"));
        QCOMPARE(tagByName.value(QStringLiteral("alpha")), QStringLiteral("firstprivate"));
        QCOMPARE(tagByName.value(QStringLiteral("tile_n")), QStringLiteral("firstprivate"));
        QCOMPARE(tagByName.value(QStringLiteral("out_sum")), QStringLiteral("shared"));
        QCOMPARE(tagByName.value(QStringLiteral("local_idx")), QStringLiteral("private"));
        QCOMPARE(tagByName.value(QStringLiteral("tls_accum")), QStringLiteral("threadprivate"));
        QCOMPARE(exprByName.value(QStringLiteral("grid")), QStringLiteral("(.omp_data_i)->grid"));
        QCOMPARE(exprByName.value(QStringLiteral("tile_n")), QStringLiteral("(.omp_data_s).tile_n"));
        QCOMPARE(exprByName.value(QStringLiteral("out_sum")), QStringLiteral("(.omp_data_o).out_sum"));

        // GDB/MI lazy varobj children unpacking path.
        model.clear();
        model.loadLocals(0);
        model.onVariableObjectCreated(0, QStringLiteral("var_1_i"), QStringLiteral("i"), QStringLiteral("int"), QStringLiteral("7"), 0);
        model.onVariableObjectCreated(0, QStringLiteral("var_1_omp"), QStringLiteral(".omp_data_i"),
                                      QStringLiteral("struct .omp_data_s.0 *"), QStringLiteral("0x7fff0100"), 2);
        QVariantList gdbChildren = {
            QVariantMap{{QStringLiteral("varobjName"), QStringLiteral("var_1_omp.arr")},
                        {QStringLiteral("exp"), QStringLiteral("arr")},
                        {QStringLiteral("type"), QStringLiteral("double *")},
                        {QStringLiteral("value"), QStringLiteral("0x55550000")},
                        {QStringLiteral("numchild"), 1}},
            QVariantMap{{QStringLiteral("varobjName"), QStringLiteral("var_1_omp.scale")},
                        {QStringLiteral("exp"), QStringLiteral("scale")},
                        {QStringLiteral("type"), QStringLiteral("double")},
                        {QStringLiteral("value"), QStringLiteral("1.5")},
                        {QStringLiteral("numchild"), 0}},
        };
        model.onVariableObjectChildrenListed(0, QStringLiteral("var_1_omp"), gdbChildren);
        QCOMPARE(model.rowCount(), 3);
        QHash<QString, QString> gdbTags;
        for (int r = 0; r < model.rowCount(); ++r) {
            const QModelIndex idx = model.index(r, 0);
            gdbTags.insert(model.data(idx, Qt::DisplayRole).toString(), model.ompSharingTag(idx));
        }
        QCOMPARE(gdbTags.value(QStringLiteral("arr")), QStringLiteral("shared"));
        QCOMPARE(gdbTags.value(QStringLiteral("scale")), QStringLiteral("firstprivate"));
        QCOMPARE(gdbTags.value(QStringLiteral("i")), QStringLiteral("private"));

        // 3. Verify runtime frame recognition for __kmpc_fork_call, GOMP_parallel, and gomp_thread_start.
        QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("__kmpc_fork_call")));
        QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("__kmpc_fork_call@plt")));
        QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("GOMP_parallel")));
        QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("gomp_thread_start")));
        QVERIFY(OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("libgomp.so.1!gomp_thread_start (xdata=0x7fff00)")));
        QVERIFY(!OmpdInspector::isOpenMpRuntimeFrame(QStringLiteral("inner_tile._omp_fn.1")));
    }
};

int run_ompd_hierarchy(int argc, char** argv) {
    TestOmpdHierarchy tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "test_ompd_hierarchy.moc"
