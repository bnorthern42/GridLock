/**
 * @file test_refactor_registry.cpp
 * @brief Headless unit tests for polymorphic IRefactorAction, ILanguageRefactorProvider,
 *        RefactorRegistry, and RefactorService (extensibility, read-only guard, cancellation,
 *        and preflight plan validation).
 */

#include "core/refactor/ILanguageRefactorProvider.hpp"
#include "core/refactor/RefactorAction.hpp"
#include "core/refactor/RefactorRegistry.hpp"
#include "core/refactor/RefactorService.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>
#include <span>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>

using namespace gridlock::core::refactor;

namespace {

class PrefixWordAction final : public IRefactorAction {
 public:
  explicit PrefixWordAction(QString id, QString title, QByteArray prefix)
      : m_id(std::move(id)), m_title(std::move(title)), m_prefix(std::move(prefix)) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{m_id, m_title, QStringLiteral("Custom"), AnalysisRequirement::Text, false};
  }

  [[nodiscard]] Availability availability(const RefactorContext& ctx) const override {
    if (ctx.selection.isEmpty()) {
      return Availability{AvailabilityState::InvalidSelection, QStringLiteral("Select text first.")};
    }
    return Availability{AvailabilityState::Available, QString()};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments& args,
                                std::stop_token stop) const override {
    ++planCalls;
    if (stop.stop_requested()) {
      return std::unexpected(RefactorError{RefactorErrorCode::Cancelled, QStringLiteral("Cancelled.")});
    }
    QByteArray prefix = m_prefix;
    if (const auto* custom = std::get_if<CustomActionArgs>(&args); custom && !custom->payload.isEmpty()) {
      prefix = custom->payload.toUtf8();
    }
    RefactorPlan out;
    out.title = m_title;
    DocumentEdit docEdit;
    docEdit.document = ctx.document.id;
    docEdit.expectedRevision = ctx.document.revision;
    docEdit.edits.push_back(TextEdit{ByteRange{ctx.selection.begin, ctx.selection.begin}, prefix});
    out.documents.push_back(std::move(docEdit));
    return out;
  }

  mutable std::atomic<int> planCalls{0};

 private:
  QString m_id;
  QString m_title;
  QByteArray m_prefix;
};

class BuggyMockAction final : public IRefactorAction {
 public:
  enum class FaultMode { StaleRevision, OverlappingEdits, MidUtf8Split, MissingBackend, CancelInFlight };

  explicit BuggyMockAction(QString id, FaultMode mode, std::stop_source* triggerCancel = nullptr)
      : m_id(std::move(id)), m_mode(mode), m_triggerCancel(triggerCancel) {}

  [[nodiscard]] ActionDescriptor descriptor() const override {
    return ActionDescriptor{m_id, QStringLiteral("Buggy Mock"), QStringLiteral("Test"),
                            AnalysisRequirement::SemanticModel, false};
  }

  [[nodiscard]] Availability availability(const RefactorContext&) const override {
    if (m_mode == FaultMode::MissingBackend) {
      return Availability{AvailabilityState::MissingBackend,
                          QStringLiteral("Language server not installed.")};
    }
    return Availability{AvailabilityState::Available, QString()};
  }

  [[nodiscard]] PlanResult plan(const RefactorContext& ctx,
                                const ActionArguments&,
                                std::stop_token) const override {
    if (m_mode == FaultMode::CancelInFlight && m_triggerCancel) {
      m_triggerCancel->request_stop();
    }
    RefactorPlan out;
    out.title = QStringLiteral("Faulty Plan");
    DocumentEdit docEdit;
    docEdit.document = ctx.document.id;
    if (m_mode == FaultMode::StaleRevision) {
      docEdit.expectedRevision = DocumentRevision::fromVersion(ctx.document.revision.version + 99);
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{0}, ByteOffset{1}}, QByteArrayLiteral("X")});
    } else if (m_mode == FaultMode::OverlappingEdits) {
      docEdit.expectedRevision = ctx.document.revision;
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{0}, ByteOffset{4}}, QByteArrayLiteral("A")});
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{2}, ByteOffset{5}}, QByteArrayLiteral("B")});
    } else if (m_mode == FaultMode::MidUtf8Split) {
      docEdit.expectedRevision = ctx.document.revision;
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{1}, ByteOffset{4}}, QByteArrayLiteral("?")});
    } else {
      docEdit.expectedRevision = ctx.document.revision;
      docEdit.edits.push_back(TextEdit{ByteRange{ByteOffset{0}, ByteOffset{0}}, QByteArrayLiteral("ok")});
    }
    out.documents.push_back(std::move(docEdit));
    return out;
  }

 private:
  QString m_id;
  FaultMode m_mode;
  std::stop_source* m_triggerCancel = nullptr;
};

class FakeFutureLangProvider final : public ILanguageRefactorProvider {
 public:
  explicit FakeFutureLangProvider(std::vector<std::shared_ptr<const IRefactorAction>> actions)
      : m_actions(std::move(actions)) {}

  [[nodiscard]] QString languageId() const override { return QStringLiteral("futurelang"); }
  [[nodiscard]] QStringList supportedExtensions() const override {
    return {QStringLiteral(".fl"), QStringLiteral("flx")};
  }
  [[nodiscard]] std::span<const std::shared_ptr<const IRefactorAction>> actions() const override {
    return m_actions;
  }

 private:
  std::vector<std::shared_ptr<const IRefactorAction>> m_actions;
};

RefactorContext makeContext(const QString& langId,
                            const QString& path,
                            const QByteArray& bytes,
                            ByteRange selection,
                            bool readOnly = false) {
  RefactorContext ctx;
  ctx.document = DocumentSnapshot::fromUtf8(
      DocumentId::fromPath(path), DocumentRevision::fromVersion(1), bytes);
  ctx.language.languageId = langId;
  ctx.selection = selection;
  ctx.readOnly = readOnly;
  return ctx;
}

}  // namespace

class TestRefactorRegistry final : public QObject {
  Q_OBJECT

 private slots:
  void testUnregisteredLanguagesReturnNullptrWithoutCrashing() {
    RefactorRegistry registry;
    QVERIFY(registry.providerForLanguage(QStringLiteral("zig")) == nullptr);
    QVERIFY(registry.providerForLanguage(QStringLiteral("odin")) == nullptr);
    QVERIFY(registry.providerForLanguage(QStringLiteral("rs")) == nullptr);
    QVERIFY(registry.providerForExtension(QStringLiteral(".zig")) == nullptr);
    QVERIFY(registry.providerForExtension(QStringLiteral("odin")) == nullptr);
    QVERIFY(registry.providerForExtension(QStringLiteral("rs")) == nullptr);

    const RefactorContext zigCtx = makeContext(
        QStringLiteral("zig"), QStringLiteral("/proj/main.zig"), QByteArrayLiteral("pub fn main() void {}\n"),
        ByteRange{ByteOffset{0}, ByteOffset{3}});
    QVERIFY(registry.providerForContext(zigCtx.language, zigCtx.document.id.filePath) == nullptr);

    RefactorService service(registry);
    QVERIFY(service.listActions(zigCtx).empty());
    QCOMPARE(service.checkAvailability(zigCtx, QStringLiteral("rename")).state,
             AvailabilityState::Unsupported);
    const PlanResult res = service.planAction(zigCtx, QStringLiteral("rename"));
    QVERIFY(!res.has_value());
    QCOMPARE(res.error().code, RefactorErrorCode::Unsupported);
  }

  void testRegisterMockFutureLangProviderAndSecondActionWithoutCoreChanges() {
    auto act1 = std::make_shared<PrefixWordAction>(
        QStringLiteral("future.prefix_const"), QStringLiteral("Prefix const"), QByteArrayLiteral("const "));
    auto act2 = std::make_shared<PrefixWordAction>(
        QStringLiteral("future.prefix_pub"), QStringLiteral("Prefix pub"), QByteArrayLiteral("pub "));

    RefactorRegistry registry;
    QVERIFY(!registry.registerProvider(nullptr));
    QVERIFY(registry.registerProvider(std::make_unique<FakeFutureLangProvider>(
        std::vector<std::shared_ptr<const IRefactorAction>>{act1, act2})));

    QCOMPARE(registry.registeredLanguages(), QStringList{QStringLiteral("futurelang")});
    QVERIFY(registry.providerForLanguage(QStringLiteral("FutureLang")) != nullptr);
    QVERIFY(registry.providerForExtension(QStringLiteral("fl")) != nullptr);
    QVERIFY(registry.providerForExtension(QStringLiteral(".FLX")) != nullptr);

    // Extension fallback works even when languageId is empty.
    const RefactorContext ctx = makeContext(
        QString(), QStringLiteral("/proj/demo.fl"), QByteArrayLiteral("fn compute() {}\n"),
        ByteRange{ByteOffset{0}, ByteOffset{2}});
    RefactorService service(registry);

    const auto listed = service.listActions(ctx);
    QCOMPARE(listed.size(), std::size_t{2});
    QCOMPARE(listed[0].descriptor.id, QStringLiteral("future.prefix_const"));
    QCOMPARE(listed[1].descriptor.id, QStringLiteral("future.prefix_pub"));
    QVERIFY(listed[0].availability.isAvailable());
    QVERIFY(listed[1].availability.isAvailable());

    const PlanResult p1 = service.planAction(ctx, QStringLiteral("future.prefix_pub"));
    QVERIFY2(p1.has_value(), qPrintable(p1.has_value() ? QString() : p1.error().message));
    const auto applied = RefactorValidator::applyDocumentEdit(p1->documents[0], ctx.document);
    QVERIFY(applied.has_value());
    QCOMPARE(*applied, QByteArrayLiteral("pub fn compute() {}\n"));

    // Custom typed argument override works cleanly on second action too.
    const PlanResult p2 = service.planAction(
        ctx, QStringLiteral("future.prefix_const"), CustomActionArgs{QStringLiteral("inline ")});
    QVERIFY(p2.has_value());
    const auto applied2 = RefactorValidator::applyDocumentEdit(p2->documents[0], ctx.document);
    QVERIFY(applied2.has_value());
    QCOMPARE(*applied2, QByteArrayLiteral("inline fn compute() {}\n"));
  }

  void testReadOnlyContextYieldsReadOnlyAndBlocksPlanning() {
    auto act = std::make_shared<PrefixWordAction>(
        QStringLiteral("future.prefix"), QStringLiteral("Prefix"), QByteArrayLiteral("mut "));
    RefactorRegistry registry;
    QVERIFY(registry.registerProvider(std::make_unique<FakeFutureLangProvider>(
        std::vector<std::shared_ptr<const IRefactorAction>>{act})));
    RefactorService service(registry);

    const RefactorContext roCtx = makeContext(
        QStringLiteral("futurelang"), QStringLiteral("/proj/locked.fl"), QByteArrayLiteral("let x = 1;\n"),
        ByteRange{ByteOffset{4}, ByteOffset{5}}, /*readOnly=*/true);

    const auto listed = service.listActions(roCtx);
    QCOMPARE(listed.size(), std::size_t{1});
    QCOMPARE(listed[0].availability.state, AvailabilityState::ReadOnly);
    QCOMPARE(service.checkAvailability(roCtx, QStringLiteral("future.prefix")).state,
             AvailabilityState::ReadOnly);

    const PlanResult planned = service.planAction(roCtx, QStringLiteral("future.prefix"));
    QVERIFY(!planned.has_value());
    QCOMPARE(planned.error().code, RefactorErrorCode::Unsupported);
    QCOMPARE(act->planCalls.load(), 0);
  }

  void testCooperativeCancellationReturnsCancelled() {
    std::stop_source inFlightStop;
    auto normalAct = std::make_shared<PrefixWordAction>(
        QStringLiteral("future.normal"), QStringLiteral("Normal"), QByteArrayLiteral("pub "));
    auto cancelMidAct = std::make_shared<BuggyMockAction>(
        QStringLiteral("future.cancel_mid"), BuggyMockAction::FaultMode::CancelInFlight, &inFlightStop);

    RefactorRegistry registry;
    QVERIFY(registry.registerProvider(std::make_unique<FakeFutureLangProvider>(
        std::vector<std::shared_ptr<const IRefactorAction>>{normalAct, cancelMidAct})));
    RefactorService service(registry);

    const RefactorContext ctx = makeContext(
        QStringLiteral("futurelang"), QStringLiteral("/proj/c.fl"), QByteArrayLiteral("fn f() {}\n"),
        ByteRange{ByteOffset{0}, ByteOffset{2}});

    // 1. Pre-cancelled stop token aborts before invoking action::plan.
    std::stop_source preStopped;
    preStopped.request_stop();
    const PlanResult r1 =
        service.planAction(ctx, QStringLiteral("future.normal"), NoArgs{}, preStopped.get_token());
    QVERIFY(!r1.has_value());
    QCOMPARE(r1.error().code, RefactorErrorCode::Cancelled);
    QCOMPARE(normalAct->planCalls.load(), 0);

    // 2. Cancellation triggered during planning is caught by RefactorService before returning.
    const PlanResult r2 =
        service.planAction(ctx, QStringLiteral("future.cancel_mid"), NoArgs{}, inFlightStop.get_token());
    QVERIFY(!r2.has_value());
    QCOMPARE(r2.error().code, RefactorErrorCode::Cancelled);
  }

  void testBuggyPlansAndMissingBackendRejectedByRefactorService() {
    auto staleAct = std::make_shared<BuggyMockAction>(
        QStringLiteral("bug.stale"), BuggyMockAction::FaultMode::StaleRevision);
    auto overlapAct = std::make_shared<BuggyMockAction>(
        QStringLiteral("bug.overlap"), BuggyMockAction::FaultMode::OverlappingEdits);
    auto utf8Act = std::make_shared<BuggyMockAction>(
        QStringLiteral("bug.utf8"), BuggyMockAction::FaultMode::MidUtf8Split);
    auto missingAct = std::make_shared<BuggyMockAction>(
        QStringLiteral("bug.missing_backend"), BuggyMockAction::FaultMode::MissingBackend);

    RefactorRegistry registry;
    QVERIFY(registry.registerProvider(std::make_unique<FakeFutureLangProvider>(
        std::vector<std::shared_ptr<const IRefactorAction>>{staleAct, overlapAct, utf8Act, missingAct})));
    RefactorService service(registry);

    const RefactorContext ctx = makeContext(
        QStringLiteral("futurelang"), QStringLiteral("/proj/bug.fl"),
        QByteArrayLiteral("🚀abcdef\n"), ByteRange{ByteOffset{0}, ByteOffset{4}});

    const PlanResult staleRes = service.planAction(ctx, QStringLiteral("bug.stale"));
    QVERIFY(!staleRes.has_value());
    QCOMPARE(staleRes.error().code, RefactorErrorCode::StaleSnapshot);

    const PlanResult overlapRes = service.planAction(ctx, QStringLiteral("bug.overlap"));
    QVERIFY(!overlapRes.has_value());
    QCOMPARE(overlapRes.error().code, RefactorErrorCode::InvalidEdits);

    const PlanResult utf8Res = service.planAction(ctx, QStringLiteral("bug.utf8"));
    QVERIFY(!utf8Res.has_value());
    QCOMPARE(utf8Res.error().code, RefactorErrorCode::InvalidEdits);

    QCOMPARE(service.checkAvailability(ctx, QStringLiteral("bug.missing_backend")).state,
             AvailabilityState::MissingBackend);
    const PlanResult missingRes = service.planAction(ctx, QStringLiteral("bug.missing_backend"));
    QVERIFY(!missingRes.has_value());
    QCOMPARE(missingRes.error().code, RefactorErrorCode::BackendUnavailable);
  }
};

QTEST_MAIN(TestRefactorRegistry)
#include "test_refactor_registry.moc"
