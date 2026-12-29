import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

private final class SubscriptionEntitlementsAPI: EntitlementsAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private var value: AccountEntitlements
    private var failure: Error?
    private(set) var calls = 0

    init(_ value: AccountEntitlements) { self.value = value }

    func set(_ value: AccountEntitlements, failure: Error? = nil) {
        lock.withLock {
            self.value = value
            self.failure = failure
        }
    }

    func fetchEntitlements(token: String) async throws -> AccountEntitlements {
        try lock.withLock {
            calls += 1
            if let failure { throw failure }
            return value
        }
    }
}

private final class FakeRedeemAPI: RedeemCodeAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private var outcome: Result<RedeemCodeResult, Error>
    private(set) var codes: [String] = []
    /// 兑换成功后服务端权益的变化（模拟“开通后再拉取能读到”）。
    var onSuccess: (() -> Void)?

    init(_ outcome: Result<RedeemCodeResult, Error>) { self.outcome = outcome }

    func set(_ outcome: Result<RedeemCodeResult, Error>) { lock.withLock { self.outcome = outcome } }

    func redeem(code: String, token: String) async throws -> RedeemCodeResult {
        let current = lock.withLock { () -> Result<RedeemCodeResult, Error> in
            codes.append(code)
            return outcome
        }
        let result = try current.get()
        onSuccess?()
        return result
    }
}

private let now = Date(timeIntervalSince1970: 1_800_000_000)

private func plan(_ code: String, name: String = "", days: Double?) -> EntitlementPlan {
    EntitlementPlan(code: code, name: name, expiresAt: days.map { now.addingTimeInterval($0 * 86_400) })
}

private func result(permanent: Bool = false, extended: Bool = false, days: Double = 30) -> RedeemCodeResult {
    RedeemCodeResult(
        plan: RedeemedPlan(code: "zh_customer", name: "中文客户套餐"),
        durationDays: permanent ? nil : Int(days),
        expiresAt: permanent ? nil : now.addingTimeInterval(days * 86_400),
        permanent: permanent,
        extended: extended
    )
}

/// 023 兑换码 iOS：“我的订阅”控制器状态、规范化、刷新权益与本地化提示。
@MainActor
final class MySubscriptionControllerTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    private func makeController(
        plans: [EntitlementPlan] = [],
        redeem: Result<RedeemCodeResult, Error> = .success(result()),
        token: String? = "t"
    ) async -> (MySubscriptionController, FakeRedeemAPI, SubscriptionEntitlementsAPI, EntitlementsController) {
        let entitlementsAPI = SubscriptionEntitlementsAPI(AccountEntitlements(version: "1", plans: plans))
        let entitlements = EntitlementsController(api: entitlementsAPI, now: { now })
        await entitlements.activate(accountID: "u1") { token }
        let api = FakeRedeemAPI(redeem)
        let controller = MySubscriptionController(api: api, entitlements: entitlements, token: { token }, now: { now })
        return (controller, api, entitlementsAPI, entitlements)
    }

    // MARK: 当前套餐

    func testPlansComeFromEntitlementsActiveOnlySorted() async {
        let (controller, _, _, _) = await makeController(plans: [
            plan("forever", name: "长期套餐", days: nil),
            plan("late", name: "B", days: 40),
            plan("expired", name: "过期", days: -1),
            plan("soon", name: "A", days: 3),
        ])
        XCTAssertEqual(controller.plans.map(\.code), ["soon", "late", "forever"], "过期的不显示；有到期时间的按时间先后，长期在后")
    }

    func testEmptyWhenNoPlansAndFollowsEntitlementPush() async {
        let (controller, _, _, entitlements) = await makeController()
        XCTAssertTrue(controller.plans.isEmpty)
        // WS `entitlements_update` 推送后页面跟随。
        entitlements.apply(EntitlementsUpdateEvent(
            reason: "granted",
            planCode: "zh_customer",
            entitlements: AccountEntitlements(version: "2", plans: [plan("zh_customer", name: "中文客户套餐", days: 10)])
        ))
        XCTAssertEqual(controller.plans.map(\.code), ["zh_customer"])
    }

    // MARK: 输入

    func testInputIsNormalizedAndGrouped() async {
        let (controller, _, _, _) = await makeController()
        XCTAssertFalse(controller.canSubmit, "空输入不可提交")
        controller.updateInput(" abcd efgh-jkmn pqrs ")
        XCTAssertEqual(controller.input, "ABCD-EFGH-JKMN-PQRS")
        XCTAssertEqual(controller.normalizedCode, "ABCDEFGHJKMNPQRS")
        XCTAssertTrue(controller.canSubmit)
        controller.updateInput(" - ")
        XCTAssertEqual(controller.input, "")
        XCTAssertFalse(controller.canSubmit)
    }

    // MARK: 兑换成功

    func testSuccessClearsInputRefreshesEntitlementsAndShowsPlan() async {
        let (controller, api, entitlementsAPI, entitlements) = await makeController()
        let callsBefore = entitlementsAPI.calls
        api.onSuccess = {
            entitlementsAPI.set(AccountEntitlements(version: "2", plans: [plan("zh_customer", name: "中文客户套餐", days: 30)]))
        }
        controller.updateInput("abcd-efgh-jkmn-pqrs")
        await controller.redeem()
        XCTAssertEqual(api.codes, ["ABCDEFGHJKMNPQRS"], "提交规范化后的码")
        XCTAssertEqual(controller.phase, .succeeded(result()))
        XCTAssertEqual(controller.input, "")
        XCTAssertEqual(entitlementsAPI.calls, callsBefore + 1, "成功后重新拉取权益")
        XCTAssertEqual(entitlements.entitlements.version, "2")
        XCTAssertEqual(controller.plans.map(\.code), ["zh_customer"])
        controller.dismissResult()
        XCTAssertEqual(controller.phase, .idle)
    }

    /// 权益刷新失败（或服务端还没反映）时，先把兑换结果并入列表；之后权益里出现同一套餐即以服务端为准。
    func testSuccessShowsRedeemedPlanEvenIfRefreshFails() async {
        let (controller, _, entitlementsAPI, entitlements) = await makeController(redeem: .success(result(permanent: true)))
        entitlementsAPI.set(.none, failure: NetworkFailure(kind: .offline, message: "offline"))
        controller.updateInput("PERM")
        await controller.redeem()
        XCTAssertEqual(controller.plans, [EntitlementPlan(code: "zh_customer", name: "中文客户套餐", expiresAt: nil)])

        entitlements.apply(EntitlementsUpdateEvent(
            reason: "granted",
            planCode: "zh_customer",
            entitlements: AccountEntitlements(version: "3", plans: [plan("zh_customer", name: "服务端名称", days: nil)])
        ))
        XCTAssertEqual(controller.plans.map(\.name), ["服务端名称"])
    }

    /// 已有套餐时顺延 / 改长期成功，但刷新失败且无推送：列表显示兑换后的到期，而不是旧值；
    /// 服务端旧值（早于兑换结果）推来时仍以兑换结果为准，追上后再以服务端为准。
    func testExtendShowsNewExpiryWhenRefreshFails() async {
        let (controller, _, entitlementsAPI, entitlements) = await makeController(
            plans: [plan("zh_customer", name: "中文客户套餐", days: 5)],
            redeem: .success(result(extended: true, days: 35))
        )
        XCTAssertEqual(controller.plans.first?.expiresAt, now.addingTimeInterval(5 * 86_400))
        entitlementsAPI.set(.none, failure: NetworkFailure(kind: .offline, message: "offline"))
        controller.updateInput("ABCDEFGH")
        await controller.redeem()
        XCTAssertEqual(controller.plans.count, 1)
        XCTAssertEqual(controller.plans.first?.expiresAt, now.addingTimeInterval(35 * 86_400))

        entitlements.apply(EntitlementsUpdateEvent(
            reason: "granted", planCode: "zh_customer",
            entitlements: AccountEntitlements(version: "2", plans: [plan("zh_customer", name: "旧", days: 5)])
        ))
        XCTAssertEqual(controller.plans.first?.expiresAt, now.addingTimeInterval(35 * 86_400), "旧值不覆盖兑换结果")

        entitlements.apply(EntitlementsUpdateEvent(
            reason: "granted", planCode: "zh_customer",
            entitlements: AccountEntitlements(version: "3", plans: [plan("zh_customer", name: "服务端名称", days: 35)])
        ))
        XCTAssertEqual(controller.plans.map(\.name), ["服务端名称"])
    }

    func testUpgradeToPermanentShowsPermanentWhenRefreshFails() async {
        let (controller, _, entitlementsAPI, _) = await makeController(
            plans: [plan("zh_customer", name: "中文客户套餐", days: 5)],
            redeem: .success(result(permanent: true))
        )
        entitlementsAPI.set(.none, failure: NetworkFailure(kind: .offline, message: "offline"))
        controller.updateInput("ABCDEFGH")
        await controller.redeem()
        XCTAssertEqual(controller.plans.count, 1)
        XCTAssertNil(controller.plans.first?.expiresAt)
    }

    // MARK: 兑换失败

    func testFailureKeepsInputAndEditingClearsError() async {
        let error = NetworkFailure.http(statusCode: 409, message: "x", serverCode: 40931)
        let (controller, _, entitlementsAPI, _) = await makeController(redeem: .failure(error))
        let callsBefore = entitlementsAPI.calls
        controller.updateInput("abcd")
        await controller.redeem()
        XCTAssertEqual(controller.phase, .failed(.alreadyRedeemed))
        XCTAssertEqual(controller.input, "ABCD", "失败保留输入")
        XCTAssertEqual(entitlementsAPI.calls, callsBefore, "失败不刷新权益")
        XCTAssertTrue(controller.canSubmit, "失败后可重试")
        controller.updateInput("abcde")
        XCTAssertEqual(controller.phase, .idle, "修改输入清掉错误")
    }

    func testRateLimitAndMissingEndpoint() async {
        let (controller, api, _, _) = await makeController(redeem: .failure(
            NetworkFailure.http(statusCode: 429, message: "x", serverCode: 42901, retryAfterSeconds: 300)
        ))
        controller.updateInput("abcd")
        await controller.redeem()
        XCTAssertEqual(controller.phase, .failed(.rateLimited(retryAfter: 300)))

        api.set(.failure(NetworkFailure.http(statusCode: 404, message: "HTTP 404")))
        await controller.redeem()
        XCTAssertEqual(controller.phase, .failed(.unsupported), "服务端未上线")

        api.set(.failure(NetworkFailure(kind: .offline, message: "offline")))
        await controller.redeem()
        XCTAssertEqual(controller.phase, .failed(.network))

        api.set(.failure(NetworkFailure(kind: .cancelled, message: "cancelled")))
        await controller.redeem()
        XCTAssertEqual(controller.phase, .idle, "取消不提示")
    }

    func testWithoutAPIOrTokenFailsGracefully() async {
        let noAPI = MySubscriptionController(api: nil, entitlements: nil, token: { "t" }, now: { now })
        noAPI.updateInput("abcd")
        await noAPI.redeem()
        XCTAssertEqual(noAPI.phase, .failed(.unsupported))
        XCTAssertTrue(noAPI.plans.isEmpty)

        let (noToken, api, _, _) = await makeController(token: nil)
        noToken.updateInput("abcd")
        await noToken.redeem()
        XCTAssertEqual(noToken.phase, .failed(.unknown(serverCode: nil)))
        XCTAssertTrue(api.codes.isEmpty, "没有令牌不发请求")
    }

    func testEmptyInputDoesNotSubmit() async {
        let (controller, api, _, _) = await makeController()
        await controller.redeem()
        XCTAssertTrue(api.codes.isEmpty)
        XCTAssertEqual(controller.phase, .idle)
    }

    // MARK: 文案

    static let allFailures: [RedeemCodeFailure] = [
        .notFound, .notStarted(startsAt: nil), .notStarted(startsAt: now), .expired, .exhausted, .voided,
        .alreadyRedeemed, .alreadyPermanent, .planUnavailable, .rateLimited(retryAfter: nil), .rateLimited(retryAfter: 300),
        .invalidFormat, .unsupported, .network, .unknown(serverCode: 50000),
    ]

    func testEveryFailureHasLocalizedDistinctMessageInAllLanguages() {
        for language in AppLanguage.allCases {
            let messages = Self.allFailures.map { MySubscriptionText.failure($0, language: language) }
            for (failure, message) in zip(Self.allFailures, messages) {
                XCTAssertFalse(message.hasPrefix("redeem_"), "\(language) \(failure) 未本地化")
                XCTAssertFalse(message.contains("%"), "\(language) \(failure) 占位符未替换")
            }
            XCTAssertEqual(Set(messages).count, messages.count, "\(language) 各失败提示应可区分")
        }
    }

    func testMessagesInChineseAndSpanish() {
        XCTAssertEqual(MySubscriptionText.failure(.notFound, language: .simplifiedChinese), "兑换码不存在，请检查后重新输入")
        XCTAssertEqual(MySubscriptionText.failure(.unsupported, language: .simplifiedChinese), "当前服务器暂不支持兑换码，请稍后再试")
        XCTAssertTrue(MySubscriptionText.failure(.rateLimited(retryAfter: 300), language: .simplifiedChinese).contains("5"))
        XCTAssertTrue(MySubscriptionText.failure(.rateLimited(retryAfter: 45), language: .english).contains("45"))
        XCTAssertTrue(MySubscriptionText.failure(.notStarted(startsAt: now), language: .spanish).hasPrefix("Este código se podrá canjear"))

        let timed = MySubscriptionText.success(result(extended: true), language: .simplifiedChinese)
        XCTAssertTrue(timed.hasPrefix("已获得“中文客户套餐”，有效期至 "))
        XCTAssertTrue(timed.hasSuffix("已在原有效期上顺延"))
        XCTAssertEqual(MySubscriptionText.success(result(permanent: true), language: .simplifiedChinese), "已获得“中文客户套餐”，长期有效")
        XCTAssertEqual(MySubscriptionText.success(result(permanent: true, extended: true), language: .simplifiedChinese),
                       "已获得“中文客户套餐”，长期有效", "时长套餐改为长期：不提“顺延”")
        XCTAssertEqual(MySubscriptionText.validity(nil, language: .spanish), "Permanente")
        XCTAssertTrue(MySubscriptionText.validity(now, language: .english).hasPrefix("Expires "))
        XCTAssertEqual(MySubscriptionText.planName(EntitlementPlan(code: "zh_customer")), "zh_customer")
        XCTAssertEqual(MySubscriptionText.preview("ABCD-EFGH", language: .simplifiedChinese), "将兑换：ABCD-EFGH")
    }

    func testDurationRoundsUpToMinutes() {
        XCTAssertTrue(MySubscriptionText.duration(61, language: .english).contains("2"), "61 秒按 2 分钟显示")
        XCTAssertTrue(MySubscriptionText.duration(30, language: .english).contains("30"))
    }

    /// 新表 `L10nRedeem` 9 种语言 key 一致，且入口标题命中本语言。
    func testRedeemTableHasSameKeysInAllLanguages() throws {
        var reference: Set<String>?
        for language in AppLanguage.allCases {
            let bundle = try XCTUnwrap(RedCodeL10n.bundle(for: language), "\(language)")
            let url = try XCTUnwrap(bundle.url(forResource: "L10nRedeem", withExtension: "strings"), "\(language) 缺 L10nRedeem")
            let keys = Set(try XCTUnwrap(NSDictionary(contentsOf: url) as? [String: String]).keys)
            if let reference { XCTAssertEqual(keys, reference, "\(language)") } else { reference = keys }
            XCTAssertNotEqual(RedCodeL10n.string("my_subscription_title", language: language), "my_subscription_title")
        }
        XCTAssertEqual(RedCodeL10n.string("my_subscription_title", language: .simplifiedChinese), "我的订阅")
        XCTAssertEqual(RedCodeL10n.string("my_subscription_title", language: .traditionalChinese), "我的訂閱")
    }

    /// 设置首页：“我的订阅”在首组（收藏 / 设备之后）；没有兑换接口依赖时隐藏。
    func testSettingsEntryPlacement() {
        let sections = V4SettingsEntry.visibleSections(edition: .normal, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true)
        XCTAssertEqual(sections.first, [.favorites, .devices, .subscription])
        let hidden = V4SettingsEntry.visibleSections(
            edition: .normal, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true, hasSubscription: false
        )
        XCTAssertFalse(hidden.joined().contains(.subscription))
        XCTAssertEqual(V4SettingsEntry.subscription.title, "Mi suscripción", "默认语言西语")
    }

    // MARK: 中文特供版套餐自动切简体中文

    private func makeLanguageStore(
        policy: AppLanguagePolicy,
        selected: AppLanguage?,
        suite: String = #function
    ) -> AppLanguageStore {
        let defaults = UserDefaults(suiteName: "MySubscriptionLanguage.\(suite)")!
        defaults.removePersistentDomain(forName: "MySubscriptionLanguage.\(suite)")
        let store = AppLanguageStore(defaults: defaults, systemLanguages: { ["en-US"] }, policy: policy)
        if let selected { store.select(selected) }
        return store
    }

    private func makeSwitchingController(
        store: AppLanguageStore,
        redeem: Result<RedeemCodeResult, Error>
    ) async -> MySubscriptionController {
        let entitlementsAPI = SubscriptionEntitlementsAPI(AccountEntitlements(version: "1", plans: []))
        let entitlements = EntitlementsController(api: entitlementsAPI, now: { now })
        await entitlements.activate(accountID: "u1") { "t" }
        let controller = MySubscriptionController(
            api: FakeRedeemAPI(redeem),
            entitlements: entitlements,
            token: { "t" },
            now: { now },
            onZhCustomerActivated: { store.activateSimplifiedChineseForZhCustomer() }
        )
        controller.updateInput("ABCDEFGHJKMNPQRS")
        return controller
    }

    private func otherPlanResult() -> RedeemCodeResult {
        RedeemCodeResult(
            plan: RedeemedPlan(code: "vip", name: "VIP"),
            durationDays: 30,
            expiresAt: now.addingTimeInterval(30 * 86_400),
            permanent: false,
            extended: false
        )
    }

    func testZhCustomerRedeemSwitchesToSimplifiedChineseOverridingChoice() async {
        let store = makeLanguageStore(policy: .standard, selected: .english)
        let controller = await makeSwitchingController(store: store, redeem: .success(result()))
        await controller.redeem()
        XCTAssertEqual(store.selection, .simplifiedChinese)
        XCTAssertEqual(store.effectiveLanguage, .simplifiedChinese)
        XCTAssertEqual(RedCodeL10n.override, .simplifiedChinese)
        XCTAssertEqual(ServerMessageLanguage.current, "zh")
    }

    func testZhCustomerRedeemWhenAlreadySimplifiedChineseDoesNotReselect() async {
        let store = makeLanguageStore(policy: .standard, selected: .simplifiedChinese)
        XCTAssertFalse(store.activateSimplifiedChineseForZhCustomer())
        let controller = await makeSwitchingController(store: store, redeem: .success(result()))
        await controller.redeem()
        XCTAssertEqual(store.effectiveLanguage, .simplifiedChinese)
    }

    func testOtherPlanRedeemDoesNotSwitchLanguage() async {
        let store = makeLanguageStore(policy: .standard, selected: .english)
        let controller = await makeSwitchingController(store: store, redeem: .success(otherPlanResult()))
        await controller.redeem()
        XCTAssertEqual(store.selection, .english)
    }

    func testFailedRedeemDoesNotSwitchLanguage() async {
        let store = makeLanguageStore(policy: .standard, selected: .english)
        let controller = await makeSwitchingController(
            store: store,
            redeem: .failure(NetworkFailure(kind: .server, message: "x"))
        )
        await controller.redeem()
        XCTAssertEqual(store.selection, .english)
    }

    func testSpanishFixedEditionDoesNotSwitchLanguage() async {
        let store = makeLanguageStore(policy: .spanishFixed, selected: nil)
        let controller = await makeSwitchingController(store: store, redeem: .success(result()))
        await controller.redeem()
        XCTAssertNil(store.selection)
        XCTAssertEqual(store.effectiveLanguage, .spanish)
    }
}
