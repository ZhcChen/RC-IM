import SwiftUI
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 头像加载所需依赖：私有读 COS 桶，只通过 `/users/{id}/avatar/url` 换签名下载，不请求裸地址。
public struct MineMediaContext {
    public let mediaAPI: any MediaAPIService
    public let avatarCache: AvatarFileCache
    public let token: () -> String?

    public init(mediaAPI: any MediaAPIService, avatarCache: AvatarFileCache, token: @escaping () -> String?) {
        self.mediaAPI = mediaAPI
        self.avatarCache = avatarCache
        self.token = token
    }
}

/// 确认弹窗（Android `RedCodeActionDialog`）。系统 `alert` 不能自定义颜色，这里用 `confirmationDialog` 语义的简化替代：
/// 直接使用 `alert`，危险操作按钮用 destructive 角色。
extension View {
    func mineConfirm(
        _ title: String,
        isPresented: Binding<Bool>,
        message: String,
        confirmLabel: String,
        danger: Bool,
        onConfirm: @escaping () -> Void
    ) -> some View {
        alert(title, isPresented: isPresented) {
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
            Button(confirmLabel, role: danger ? .destructive : nil, action: onConfirm)
        } message: {
            Text(message)
        }
    }
}

extension View {
    /// 账号 / 联系方式类输入：不自动大写、不自动纠错（macOS 宿主测试编译时仅保留纠错开关）。
    @ViewBuilder
    func mineNoAutocorrect() -> some View {
        #if os(iOS)
        textInputAutocapitalization(.never).autocorrectionDisabled()
        #else
        autocorrectionDisabled()
        #endif
    }

    /// 密码框自动填充类型：注册 / 改密用 newPassword，登录用 password。
    @ViewBuilder
    func minePasswordContentType(isNew: Bool) -> some View {
        #if os(iOS)
        textContentType(isNew ? .newPassword : .password)
        #else
        self
        #endif
    }

    @ViewBuilder
    func mineUsernameContentType() -> some View {
        #if os(iOS)
        textContentType(.username)
        #else
        self
        #endif
    }
}
