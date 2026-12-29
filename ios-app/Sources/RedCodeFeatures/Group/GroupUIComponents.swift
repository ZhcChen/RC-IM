import SwiftUI
import RedCodeNetworking
import RedCodeStorage

// 群组页面共用的小部件：头像加载（签名地址 + 缓存，v4 圆形 / 渐变首字母占位）与时间文本。
// v3 的提示条、行、输入框等视觉原语已随 v3 群子页删除（011 T031 收尾）。

// MARK: - 头像

/// 群 / 用户头像加载器（经签名 URL 取图，与会话列表同一套缓存）。未注入时只显示首字母占位。
struct GroupAvatarResolver: Sendable {
    let loader: AvatarImageLoader
}

private struct GroupAvatarResolverKey: EnvironmentKey {
    static let defaultValue: GroupAvatarResolver? = nil
}

extension EnvironmentValues {
    var groupAvatarResolver: GroupAvatarResolver? {
        get { self[GroupAvatarResolverKey.self] }
        set { self[GroupAvatarResolverKey.self] = newValue }
    }
}

struct GroupAvatarView: View {
    enum Kind { case user, room }

    let kind: Kind
    let id: String
    let name: String
    var objectKey: String?
    var avatarURL: String?
    var size: CGFloat = 48
    var token: String?

    @Environment(\.groupAvatarResolver) private var resolver
    @State private var fileURL: URL?

    var body: some View {
        // v4：头像统一为圆形；没有图片时用 v4 七色渐变首字母（按 id 稳定取色）。
        Group {
            if let fileURL, let image = platformImage(from: fileURL) {
                V4Avatar(.image(image), size: size)
            } else {
                V4Avatar(name: name, colorIndex: V4Avatar.colorIndex(for: id.isEmpty ? name : id), size: size)
            }
        }
        .accessibilityHidden(true)
        .task(id: "\(id)|\(objectKey ?? "")|\(avatarURL ?? "")|\(token ?? "")") {
            await load()
        }
    }

    private func load() async {
        guard let resolver, let token,
              let target = AvatarImageLoader.target(
                isGroup: kind == .room, roomID: id, userID: id, objectKey: objectKey, avatarURL: avatarURL
              ),
              let version = AvatarImageLoader.versionKey(objectKey: objectKey, avatarURL: avatarURL)
        else {
            fileURL = nil
            return
        }
        fileURL = await resolver.loader.resolve(target: target, versionKey: version, token: token)
    }
}

// MARK: - 本地化文案取值

func groupL10n(_ key: String) -> String { RedCodeL10n.string(key) }

func groupTimeText(_ date: Date?) -> String {
    guard let date else { return "" }
    let formatter = DateFormatter()
    formatter.locale = RedCodeL10n.effectiveLanguage.locale
    formatter.dateStyle = .short
    formatter.timeStyle = .short
    return formatter.string(from: date)
}
