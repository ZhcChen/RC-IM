import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking

// 023 兑换码 / FR-009、FR-012：“我的订阅”页的状态。
// - 当前套餐：取 `EntitlementsController` 的 `plans`（`GET /users/me/entitlements`），只列未到期的；
// - 兑换：输入自动规范化并按 4 位分组显示，提交 `POST /api/redeem-codes/redeem`；成功后刷新权益，
//   刷新完成前（或刷新失败时）先把兑换结果并入列表，避免“兑换成功但列表没有”；
// - 失败按合同错误码映射为 `RedeemCodeFailure`，界面显示本地化提示。

@MainActor
public final class MySubscriptionController: ObservableObject {
    public enum Phase: Equatable, Sendable {
        case idle
        case submitting
        case succeeded(RedeemCodeResult)
        case failed(RedeemCodeFailure)
    }

    /// 输入框内容（已规范化并按 4 位分组）。
    @Published public private(set) var input = ""
    @Published public private(set) var phase: Phase = .idle
    /// 当前有效套餐（到期时间早的在前，长期在后）。
    @Published public private(set) var plans: [EntitlementPlan] = []

    private let api: (any RedeemCodeAPIService)?
    private let entitlements: EntitlementsController?
    private let token: @MainActor () -> String?
    private let now: @Sendable () -> Date
    /// 兑换成功且套餐为中文特供版（`zh_customer`）时回调，由装配层决定是否切换界面语言。
    private let onZhCustomerActivated: (@MainActor () -> Void)?
    /// 兑换成功、但权益里还没出现的套餐（权益刷新后出现即清掉）。
    private var pendingPlans: [EntitlementPlan] = []
    private var latestEntitlementPlans: [EntitlementPlan] = []
    private var cancellable: AnyCancellable?

    public init(
        api: (any RedeemCodeAPIService)?,
        entitlements: EntitlementsController?,
        token: @escaping @MainActor () -> String?,
        now: @escaping @Sendable () -> Date = Date.init,
        onZhCustomerActivated: (@MainActor () -> Void)? = nil
    ) {
        self.onZhCustomerActivated = onZhCustomerActivated
        self.api = api
        self.entitlements = entitlements
        self.token = token
        self.now = now
        if let entitlements {
            latestEntitlementPlans = entitlements.entitlements.plans
            cancellable = entitlements.$entitlements
                .map(\.plans)
                .removeDuplicates()
                .sink { [weak self] plans in
                    MainActor.assumeIsolated { self?.entitlementPlansChanged(plans) }
                }
        }
        rebuildPlans()
    }

    /// 中文特供版套餐编码。
    static let zhCustomerPlanCode = "zh_customer"

    /// 规范化后的码（提交用）。
    public var normalizedCode: String { RedeemCode.normalize(input) }

    public var isSubmitting: Bool { phase == .submitting }

    public var canSubmit: Bool { !normalizedCode.isEmpty && !isSubmitting }

    /// 输入变化：规范化 + 分组；改动输入时清掉上一次的失败提示。
    public func updateInput(_ raw: String) {
        let formatted = RedeemCode.grouped(raw)
        if formatted != input { input = formatted }
        if case .failed = phase { phase = .idle }
    }

    /// 进入页面时重新读取权益。
    public func refresh() async {
        await entitlements?.refresh()
        rebuildPlans()
    }

    /// 兑换。成功后清空输入并刷新权益；失败保留输入，便于修改后重试。
    public func redeem() async {
        let code = normalizedCode
        guard !code.isEmpty, !isSubmitting else { return }
        guard let api else {
            phase = .failed(.unsupported)
            return
        }
        guard let token = token(), !token.isEmpty else {
            phase = .failed(.unknown(serverCode: nil))
            return
        }
        phase = .submitting
        do {
            let result = try await api.redeem(code: code, token: token)
            input = ""
            remember(result)
            // 先切语言再给出成功状态，成功提示即按切换后的语言显示。
            if result.plan.code == Self.zhCustomerPlanCode { onZhCustomerActivated?() }
            phase = .succeeded(result)
            await entitlements?.refresh()
            rebuildPlans()
        } catch {
            if (error as? NetworkFailure)?.kind == .cancelled || error is CancellationError {
                phase = .idle
            } else {
                AppLog.warn("redeem", "redeem failed", error: error)
                phase = .failed(RedeemCodeFailure(error))
            }
        }
    }

    /// 关掉成功 / 失败提示。
    public func dismissResult() {
        switch phase {
        case .succeeded, .failed: phase = .idle
        case .idle, .submitting: break
        }
    }

    // MARK: 内部

    private func remember(_ result: RedeemCodeResult) {
        guard result.rewardType == "subscription_plan", !result.plan.code.isEmpty else { return }
        let plan = EntitlementPlan(
            code: result.plan.code,
            name: result.plan.name,
            startsAt: nil,
            expiresAt: result.permanent ? nil : result.expiresAt
        )
        pendingPlans.removeAll { $0.code == plan.code }
        pendingPlans.append(plan)
        rebuildPlans()
    }

    private func entitlementPlansChanged(_ plans: [EntitlementPlan]) {
        latestEntitlementPlans = plans
        rebuildPlans()
    }

    private func rebuildPlans() {
        let reference = now()
        // 服务端权益已覆盖兑换结果（长期，或到期不早于兑换结果）时以服务端为准；
        // 否则（顺延 / 改长期后刷新失败、推送未到）用兑换结果替换同一套餐的旧值。
        pendingPlans.removeAll { pending in
            latestEntitlementPlans.contains { server in
                guard server.code == pending.code else { return false }
                guard let serverExpiry = server.expiresAt else { return true }
                guard let pendingExpiry = pending.expiresAt else { return false }
                return serverExpiry >= pendingExpiry
            }
        }
        let pendingCodes = Set(pendingPlans.map(\.code))
        let server = latestEntitlementPlans.filter { !pendingCodes.contains($0.code) }
        let merged = (server + pendingPlans).filter { plan in
            guard let expiresAt = plan.expiresAt else { return true }
            return expiresAt > reference
        }
        let sorted = merged.sorted { lhs, rhs in
            switch (lhs.expiresAt, rhs.expiresAt) {
            case let (l?, r?): return l < r
            case (.some, nil): return true
            case (nil, .some): return false
            case (nil, nil): return lhs.code < rhs.code
            }
        }
        if sorted != plans { plans = sorted }
    }
}

// MARK: - 文案

public enum MySubscriptionText {
    /// 套餐显示名：没有名称时用代码。
    public static func planName(_ plan: EntitlementPlan) -> String {
        plan.name.isEmpty ? plan.code : plan.name
    }

    /// 套餐有效期：“2027年1月6日 到期” / “长期”。
    public static func validity(_ expiresAt: Date?, language: AppLanguage? = nil) -> String {
        guard let expiresAt else { return RedCodeL10n.string("my_subscription_permanent", language: language) }
        // 行右侧空间有限，只显示日期（成功提示里带时间）。
        return format("my_subscription_expires_at", date(expiresAt, includesTime: false, language: language), language: language)
    }

    /// 成功提示正文。
    public static func success(_ result: RedeemCodeResult, language: AppLanguage? = nil) -> String {
        let name = result.plan.displayName
        var text: String
        if result.permanent || result.expiresAt == nil {
            text = format("redeem_success_permanent", name, language: language)
        } else {
            text = format("redeem_success_expires", name, date(result.expiresAt!, language: language), language: language)
        }
        // 改为长期时服务端同样回 extended=true：只说“长期有效”，不再提“顺延”
        if result.extended, !(result.permanent || result.expiresAt == nil) {
            text += "\n" + RedCodeL10n.string("redeem_success_extended", language: language)
        }
        return text
    }

    /// 输入框下方的规范化预览：“将兑换：ABCD-EFGH”。
    public static func preview(_ grouped: String, language: AppLanguage? = nil) -> String {
        format("redeem_code_preview", grouped, language: language)
    }

    /// 失败提示。
    public static func failure(_ failure: RedeemCodeFailure, language: AppLanguage? = nil) -> String {
        switch failure {
        case .notFound: return RedCodeL10n.string("redeem_error_not_found", language: language)
        case .notStarted(let startsAt?):
            return format("redeem_error_not_started_at", date(startsAt, language: language), language: language)
        case .notStarted(nil): return RedCodeL10n.string("redeem_error_not_started", language: language)
        case .expired: return RedCodeL10n.string("redeem_error_expired", language: language)
        case .exhausted: return RedCodeL10n.string("redeem_error_exhausted", language: language)
        case .voided: return RedCodeL10n.string("redeem_error_voided", language: language)
        case .alreadyRedeemed: return RedCodeL10n.string("redeem_error_already_redeemed", language: language)
        case .alreadyPermanent: return RedCodeL10n.string("redeem_error_already_permanent", language: language)
        case .planUnavailable: return RedCodeL10n.string("redeem_error_plan_unavailable", language: language)
        case .rateLimited(let seconds?) where seconds > 0:
            return format("redeem_error_rate_limited_retry", duration(seconds, language: language), language: language)
        case .rateLimited: return RedCodeL10n.string("redeem_error_rate_limited", language: language)
        case .invalidFormat: return RedCodeL10n.string("redeem_error_invalid_format", language: language)
        case .unsupported: return RedCodeL10n.string("redeem_error_unsupported", language: language)
        case .network: return RedCodeL10n.string("redeem_error_network", language: language)
        case .unknown: return RedCodeL10n.string("redeem_error_unknown", language: language)
        }
    }

    /// 日期（默认含时间，按界面语言）。
    public static func date(_ date: Date, includesTime: Bool = true, language: AppLanguage? = nil) -> String {
        let formatter = DateFormatter()
        formatter.locale = (language ?? RedCodeL10n.effectiveLanguage).locale
        formatter.dateStyle = .medium
        formatter.timeStyle = includesTime ? .short : .none
        return formatter.string(from: date)
    }

    /// 等待时长（“5 分钟” / “30 秒”，按界面语言）。
    public static func duration(_ seconds: Int, language: AppLanguage? = nil) -> String {
        let formatter = DateComponentsFormatter()
        var calendar = Calendar(identifier: .gregorian)
        calendar.locale = (language ?? RedCodeL10n.effectiveLanguage).locale
        formatter.calendar = calendar
        formatter.unitsStyle = .full
        formatter.maximumUnitCount = 1
        // 不足一分钟显示秒，否则向上取整到分钟（避免“0 分钟”）。
        if seconds < 60 {
            formatter.allowedUnits = [.second]
            return formatter.string(from: TimeInterval(seconds)) ?? "\(seconds)s"
        }
        formatter.allowedUnits = seconds < 3600 ? [.minute] : [.hour, .minute]
        formatter.maximumUnitCount = seconds < 3600 ? 1 : 2
        let rounded = seconds < 3600 ? ((seconds + 59) / 60) * 60 : seconds
        return formatter.string(from: TimeInterval(rounded)) ?? "\(seconds)s"
    }

    private static func format(_ key: String, _ arguments: CVarArg..., language: AppLanguage?) -> String {
        String(
            format: RedCodeL10n.string(key, language: language),
            locale: (language ?? RedCodeL10n.effectiveLanguage).locale,
            arguments: arguments
        )
    }
}
