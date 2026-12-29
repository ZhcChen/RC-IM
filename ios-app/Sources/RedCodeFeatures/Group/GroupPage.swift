import SwiftUI
import RedCodeNetworking

extension AuthController {
    /// 群页面取值：当前登录用户 ID / 访问令牌（未登录为空）。
    var groupUserID: String { session?.user.id ?? "" }
    var groupToken: String? { session?.token }
}

extension GroupManagementController {
    /// 头像加载器；未注入媒体依赖时返回 nil，页面显示首字母占位。
    var avatarResolver: GroupAvatarResolver? {
        guard let mediaAPI, let avatarCache else { return nil }
        return GroupAvatarResolver(loader: AvatarImageLoader(mediaAPI: mediaAPI, cache: avatarCache))
    }

    /// 创建加群页控制器；扩展接口不可用时返回 nil。
    public func makeJoinController(initialGroupID: String = "") -> GroupJoinController? {
        guard let extras else { return nil }
        return GroupJoinController(rooms: api, extras: extras, initialGroupID: initialGroupID)
    }
}

/// 刷新当前群全部分区（资料 / 成员 / 设置 / 管理列表 / 公告）。
@MainActor
func groupReload(controller: GroupManagementController, authController: AuthController, roomID: String) async {
    guard let session = authController.session else { return }
    do {
        try await controller.loadGroupBundle(roomID: roomID, token: session.token, currentUserID: session.user.id)
    } catch {
        // 控制器已记录错误。
    }
    try? await controller.refreshManagementLists(roomID: roomID, token: session.token)
    await controller.loadAnnouncement(roomID: roomID, token: session.token)
    await controller.refreshDirectory(token: session.token)
}
