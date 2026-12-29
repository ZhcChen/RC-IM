import SwiftUI
import RedCodeCore
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif

// 023 兑换码 / FR-009：设置 → 我的订阅。原型（ui-v4）没有此页，按现有 v4 设置子页组件拼：
// 分组卡片列出当前有效套餐（名称 + 到期时间或“长期”），下方表单输入兑换码与全宽主按钮，结果以卡片 / 输入框错误提示显示。
// iPad：设置在左栏内 push（021 首版口径），页面内容宽度受限居中，宽窗口下不拉满。

/// 显示部件（快照与真实页面共用）。
struct V4SubscriptionContent: View {
    let plans: [EntitlementPlan]
    @Binding var input: String
    /// 规范化分组后的码（与输入框原文不同时显示“将兑换：…”）。
    var preview: String? = nil
    let phase: MySubscriptionController.Phase
    let canSubmit: Bool
    let onSubmit: () -> Void

    @Environment(\.v4Theme) private var theme

    /// 宽窗口（iPad 横屏全屏）下内容最大宽度。
    static let maxContentWidth: CGFloat = 640

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("my_subscription_current")) {
                if plans.isEmpty {
                    HStack(spacing: 12) {
                        V4Icon("crown", size: .sm)
                            .foregroundColor(.white)
                            .frame(width: 30, height: 30)
                            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(V4IconTint.gray.color))
                        Text(verbatim: RedCodeL10n.string("my_subscription_empty"))
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.textSecondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                    .accessibilityElement(children: .combine)
                    .accessibilityIdentifier("subscription-empty")
                } else {
                    ForEach(Array(plans.enumerated()), id: \.element.code) { index, plan in
                        // 有效期放副标题：iPad 左栏等窄宽度下右侧值会被截断。
                        V4SettingsRow(
                            MySubscriptionText.planName(plan),
                            subtitle: MySubscriptionText.validity(plan.expiresAt),
                            leading: .tinted("crown", .indigo),
                            separator: index > 0
                        )
                        .accessibilityElement(children: .combine)
                        .accessibilityIdentifier("subscription-plan-\(plan.code)")
                    }
                }
            }
            V4RedeemCodeField(
                text: $input,
                hint: preview.map { MySubscriptionText.preview($0) } ?? RedCodeL10n.string("redeem_code_hint"),
                error: failureMessage,
                onSubmit: { if canSubmit { onSubmit() } }
            )
            .padding(.top, 6)
            .padding(.bottom, 8)
            V4AccountFooterButton(
                title: RedCodeL10n.string(phase == .submitting ? "redeem_code_submitting" : "redeem_code_submit"),
                enabled: canSubmit,
                busy: phase == .submitting,
                identifier: "redeem-code-submit",
                action: onSubmit
            )
            if case .succeeded(let result) = phase {
                successCard(result)
            }
        }
        .frame(maxWidth: Self.maxContentWidth)
        .frame(maxWidth: .infinity)
    }

    private var failureMessage: String? {
        guard case .failed(let failure) = phase else { return nil }
        return MySubscriptionText.failure(failure)
    }

    private func successCard(_ result: RedeemCodeResult) -> some View {
        V4Section {
            HStack(alignment: .top, spacing: 12) {
                V4Icon("check_circle", size: .md)
                    .foregroundColor(theme.colors.success)
                VStack(alignment: .leading, spacing: 4) {
                    Text(verbatim: RedCodeL10n.string("redeem_success_title"))
                        .font(theme.font(.md, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                    Text(verbatim: MySubscriptionText.success(result))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .lineSpacing(3)
                        .fixedSize(horizontal: false, vertical: true)
                }
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(14)
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("redeem-result-success")
    }
}

/// 兑换码输入框（样式同 `V4FormField`）：键盘默认大写、关闭自动更正。
/// 输入中不改写原文（iOS 在输入中改写 TextField 会与键盘预测 / 快速输入交错，iPad 上会反复刷新）；
/// 规范化分组结果显示在下方提示里，提交的是规范化后的码（原文保留，失败后便于修改）。
private struct V4RedeemCodeField: View {
    @Binding var text: String
    let hint: String
    let error: String?
    let onSubmit: () -> Void

    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(verbatim: RedCodeL10n.string("redeem_code_section"))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .padding(.horizontal, 20)
                .padding(.bottom, 6)
            input
                .padding(.horizontal, 16)
                .frame(minHeight: 48)
                .background(RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous).fill(theme.surfaces.section))
                .overlay(
                    RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                        .stroke(theme.colors.danger, lineWidth: error == nil ? 0 : 1)
                )
                .padding(.horizontal, 16)
            Text(verbatim: error ?? hint)
                .font(theme.font(.sm))
                .foregroundColor(error != nil ? theme.colors.danger : theme.colors.textSecondary)
                .lineSpacing(3)
                .padding(.horizontal, 20)
                .padding(.top, 8)
                .fixedSize(horizontal: false, vertical: true)
                .accessibilityIdentifier(error != nil ? "redeem-code-input-error" : "redeem-code-input-hint")
        }
    }

    @ViewBuilder
    private var input: some View {
        let placeholder = RedCodeL10n.string("redeem_code_placeholder")
        if staticRendering {
            Text(verbatim: text.isEmpty ? placeholder : text)
                .font(theme.font(.lg))
                .foregroundColor(text.isEmpty ? theme.colors.textTertiary : theme.colors.text)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
        } else {
            ZStack(alignment: .leading) {
                if text.isEmpty {
                    Text(verbatim: placeholder)
                        .font(theme.font(.lg))
                        .foregroundColor(theme.colors.textTertiary)
                        .lineLimit(1)
                        .allowsHitTesting(false)
                }
                TextField("", text: $text)
                    .textFieldStyle(.plain)
                    .font(theme.font(.lg))
                    .foregroundColor(theme.colors.text)
                    .submitLabel(.go)
                    .onSubmit(onSubmit)
                    #if os(iOS)
                    .keyboardType(.asciiCapable)
                    .textInputAutocapitalization(.characters)
                    #endif
                    .autocorrectionDisabled()
                    .accessibilityLabel(Text(verbatim: RedCodeL10n.string("redeem_code_section")))
                    .accessibilityIdentifier("redeem-code-input")
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

/// 我的订阅页（接控制器）。
struct V4SubscriptionPage: View {
    @StateObject private var controller: MySubscriptionController

    init(controller: @autoclosure @escaping () -> MySubscriptionController) {
        _controller = StateObject(wrappedValue: controller())
    }

    /// 输入框原文（输入中不改写，见 `V4RedeemCodeField`）。
    @State private var text = ""

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("my_subscription_title")) {
            V4SubscriptionContent(
                plans: controller.plans,
                input: $text,
                preview: controller.input.isEmpty || controller.input == text ? nil : controller.input,
                phase: controller.phase,
                canSubmit: controller.canSubmit,
                onSubmit: submit
            )
        }
        .onChange(of: text) { value in controller.updateInput(value) }
        .onChange(of: controller.input) { value in
            // 兑换成功后控制器清空输入。
            if value.isEmpty, !text.isEmpty { text = "" }
        }
        .task { await controller.refresh() }
        .accessibilityIdentifier("subscription-screen")
    }

    /// 提交时收起键盘，让结果提示露出来。
    private func submit() {
        guard controller.canSubmit else { return }
        #if canImport(UIKit)
        UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
        #endif
        Task { await controller.redeem() }
    }
}
