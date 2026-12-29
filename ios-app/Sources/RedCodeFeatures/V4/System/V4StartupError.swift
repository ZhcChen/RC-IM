import Foundation
import SwiftUI
import RedCodeCore

/// 启动失败的原因（011 T043，对齐 macOS T095 启动错误页）：本机数据库打不开、运行环境配置无效时不再 `fatalError`，
/// 显示本地化错误页并可重试。`description` 只用于日志（固定英文、含技术细节）；界面文案用 `title` / `message`。
public enum AppStartupError: Error, Equatable, Sendable, CustomStringConvertible {
    /// 构建配置错误（后端地址缺失或无效），主要发生在开发与打包阶段；关联值是底层描述。
    case configuration(String)
    /// 本机数据库打开或迁移失败（存储空间不足、文件损坏等）；关联值是底层描述。
    case database(String)

    public var description: String {
        switch self {
        case .configuration(let detail): "configuration error: \(detail)"
        case .database(let detail): "local database open failed: \(detail)"
        }
    }

    /// 错误页标题。
    public var title: String {
        switch self {
        case .configuration: RedCodeL10n.string("startup_config_title")
        case .database: RedCodeL10n.string("startup_database_title")
        }
    }

    /// 错误页说明。
    public var message: String {
        switch self {
        case .configuration: RedCodeL10n.string("startup_config_body")
        case .database: RedCodeL10n.string("startup_database_body")
        }
    }

    /// 供排查的技术细节（等宽小字、可选中复制）；为空时返回 nil。
    public var technicalDetail: String? {
        switch self {
        case .configuration(let detail), .database(let detail):
            let trimmed = detail.trimmingCharacters(in: .whitespacesAndNewlines)
            return trimmed.isEmpty ? nil : trimmed
        }
    }
}

/// 启动状态：保存装配结果，错误页“重试”时重新执行装配（重新读取配置、重新打开数据库）。
@MainActor
public final class AppStartup<Value: AnyObject>: ObservableObject {
    @Published public private(set) var result: Result<Value, AppStartupError>
    /// 已执行的装配次数（含首次）。
    public private(set) var attempts = 1

    private let bootstrap: @MainActor () -> Result<Value, AppStartupError>

    public init(bootstrap: @escaping @MainActor () -> Result<Value, AppStartupError>) {
        self.bootstrap = bootstrap
        let first = bootstrap()
        result = first
        if case .failure(let error) = first {
            AppLog.error("app", "startup failed: \(error.description)")
        }
    }

    /// 装配成功时的值；失败时为 nil。
    public var value: Value? {
        if case .success(let value) = result { value } else { nil }
    }

    /// 重新装配（只在失败时生效）。
    public func retry() {
        guard value == nil else { return }
        attempts += 1
        result = bootstrap()
        switch result {
        case .success:
            AppLog.info("app", "startup retry #\(attempts): ok")
        case .failure(let error):
            AppLog.error("app", "startup retry #\(attempts) failed: \(error.description)")
        }
    }
}

/// 启动错误页：Logo、本地化标题与说明、可复制的技术细节与“重试”按钮。iOS 不提供“退出”（系统不允许应用自行退出）。
public struct V4StartupErrorView: View {
    let error: AppStartupError
    let onRetry: () -> Void
    @Environment(\.v4Theme) private var theme

    public init(error: AppStartupError, onRetry: @escaping () -> Void) {
        self.error = error
        self.onRetry = onRetry
    }

    public var body: some View {
        ZStack {
            theme.colors.bg.ignoresSafeArea()
            ScrollView {
                VStack(spacing: 14) {
                    BrandLogo(size: 84)
                        .padding(.bottom, 6)
                    Text(verbatim: error.title)
                        .font(theme.font(.xl, weight: .semibold))
                        .foregroundColor(theme.colors.text)
                        .multilineTextAlignment(.center)
                        .accessibilityIdentifier("startup.error.title")
                    Text(verbatim: error.message)
                        .font(theme.font(.md))
                        .foregroundColor(theme.colors.textSecondary)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                        .accessibilityIdentifier("startup.error.message")
                    if let detail = error.technicalDetail {
                        Text(verbatim: detail)
                            .font(.system(size: V4Tokens.FontSize.sm, design: .monospaced))
                            .foregroundColor(theme.colors.textSecondary)
                            .multilineTextAlignment(.leading)
                            .textSelection(.enabled)
                            .padding(10)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .background(
                                RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                                    .fill(theme.colors.text.opacity(0.05))
                            )
                            .accessibilityIdentifier("startup.error.detail")
                    }
                    V4Button(RedCodeL10n.string("startup_retry"), kind: .primary, size: .large, action: onRetry)
                        .padding(.top, 10)
                        .accessibilityIdentifier("startup.error.retry")
                }
                .padding(.horizontal, 32)
                .padding(.vertical, 80)
                .frame(maxWidth: 480)
                .frame(maxWidth: .infinity)
            }
        }
    }
}
