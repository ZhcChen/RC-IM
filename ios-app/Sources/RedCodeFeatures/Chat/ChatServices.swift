import Foundation
import RedCodeCore
import RedCodeNetworking

/// 批次 B 新增的聊天服务依赖包：由 App 层一次性构造并传给 `ChatHomeView`，
/// 避免为每个新接口都给共享入口增加参数。任一依赖缺失时对应入口自动隐藏。
public struct ChatServices {
    public let actions: any ChatActionsAPIService
    public let translation: any TranslationAPIService
    public let rooms: (any RoomAPIService)?
    /// 当前是否处于端到端加密模式（编辑/转发/翻译/云搜索在该模式下不可用）。
    public let isEndToEndEncrypted: @MainActor () -> Bool
    public let translationConsent: any TranslationConsentStore
    /// 批次 P1：恢复归档会话 / 清空聊天记录；缺失时撤销归档与清空入口隐藏。
    public let conversation: (any ChatConversationAPIService)?
    /// 011 v4 链接预览（resolve / 封面签名地址）；缺失时输入框不识别链接、气泡卡片不加载封面。
    public let linkPreview: (any LinkPreviewAPIService)?
    /// 进程级共享链接预览封面缓存（内存 + 磁盘），避免退出会话后清空重拉。
    public let linkPreviewImageStore: V4LinkPreviewImageStore?

    public init(
        actions: any ChatActionsAPIService,
        translation: any TranslationAPIService,
        rooms: (any RoomAPIService)? = nil,
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false },
        translationConsent: any TranslationConsentStore = UserDefaultsTranslationConsentStore(),
        conversation: (any ChatConversationAPIService)? = nil,
        linkPreview: (any LinkPreviewAPIService)? = nil,
        linkPreviewImageStore: V4LinkPreviewImageStore? = nil
    ) {
        self.linkPreview = linkPreview
        self.linkPreviewImageStore = linkPreviewImageStore
        self.actions = actions
        self.translation = translation
        self.rooms = rooms
        self.isEndToEndEncrypted = isEndToEndEncrypted
        self.translationConsent = translationConsent
        self.conversation = conversation
    }

    public static func live(
        environment: RedCodeEnvironment,
        rooms: (any RoomAPIService)? = nil,
        isEndToEndEncrypted: @escaping @MainActor () -> Bool = { false },
        linkPreviewImageStore: V4LinkPreviewImageStore? = nil
    ) -> ChatServices {
        let linkPreview = LinkPreviewAPIClient(environment: environment)
        return ChatServices(
            actions: ChatActionsAPIClient(environment: environment),
            translation: TranslationAPIClient(environment: environment),
            rooms: rooms,
            isEndToEndEncrypted: isEndToEndEncrypted,
            conversation: ChatConversationAPIClient(environment: environment),
            linkPreview: linkPreview,
            linkPreviewImageStore: linkPreviewImageStore
        )
    }
}

/// 未注入 `ChatServices` 时的占位实现：所有请求立即失败，菜单入口因 `chatServices == nil` 已隐藏。
struct UnavailableChatActionsAPI: ChatActionsAPIService {
    private var failure: NetworkFailure {
        NetworkFailure(kind: .invalidResponse, message: RedCodeL10n.string("chat_actions_unavailable"))
    }

    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw failure
    }

    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        throw failure
    }

    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] {
        throw failure
    }

    func fetchMessageReadList(roomID: String, messageID: String, token: String) async throws -> MessageReadList {
        throw failure
    }

    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {
        throw failure
    }

    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] {
        throw failure
    }

    func searchSuggestions(prefix: String, token: String) async throws -> [String] {
        throw failure
    }

    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] {
        throw failure
    }
}
