import SwiftUI
import RedCodeNetworking
import RedCodeStorage

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 头像加载所需的上下文；任一缺失时只显示首字母占位。
struct ChatAvatarContext {
    var token: String?
    var mediaAPI: (any MediaAPIService)?
    var avatarCache: AvatarFileCache?

    static let empty = ChatAvatarContext()

    var loader: AvatarImageLoader? {
        guard let mediaAPI, let avatarCache else { return nil }
        return AvatarImageLoader(mediaAPI: mediaAPI, cache: avatarCache)
    }
}

/// 头像主体（用户 / 群）。v3 的 `AvatarCircle` / `ChatAvatarView` 视图已删除，v4 头像见 `V4ChatAvatarView`（011 T031 收尾）。
enum ChatAvatarView {
    enum Subject: Equatable {
        case user(id: String?)
        case room(id: String)
    }
}
