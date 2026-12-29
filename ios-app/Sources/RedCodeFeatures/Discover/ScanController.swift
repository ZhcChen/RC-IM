import Foundation
import RedCodeNetworking

/// 扫码失败分类，对照 Android `ScanErrorKind` 并补充登录会话、相机、相册场景；
/// 界面按分类显示各自文案，不再统一提示“未识别到二维码”。
public enum ScanFailure: Equatable, Sendable {
    /// 不是本应用的二维码
    case invalidQr
    /// 服务端 403：无权限查看该用户
    case noPermission
    /// 服务端 404：用户不存在、已注销或被封禁
    case userNotFound
    /// 019：二维码已失效（已重置或旧码停用，404 / 40411）
    case qrExpired
    /// 网络不可用 / 超时
    case network
    /// 其它服务端失败（5xx、登录过期、解析失败等）
    case loadFailed
    /// 登录请求已被确认
    case loginProcessed
    /// 登录请求已被取消
    case loginCancelled
    /// 登录二维码已过期
    case loginExpired
    /// 登录请求状态未知
    case loginUnknown
    /// 登录会话不存在（404）
    case loginNotFound
    /// 无法读取所选图片
    case imageReadFailed
    /// 相机不可用
    case cameraUnavailable
    /// 相机权限被拒绝
    case cameraPermissionRequired
    /// 设备没有手电筒
    case torchUnavailable

    /// 对应 `L10nDiscover.strings` 的 key。
    public var messageKey: String {
        switch self {
        case .invalidQr: "scan_error_invalid_qr"
        case .noPermission: "scan_error_no_permission"
        case .userNotFound: "scan_error_user_not_found"
        case .qrExpired: "scan_error_qr_expired"
        case .network: "scan_error_network"
        case .loadFailed: "scan_error_load_failed"
        case .loginProcessed: "discover_scan_error_login_processed"
        case .loginCancelled: "discover_scan_error_login_cancelled"
        case .loginExpired: "discover_scan_error_login_expired"
        case .loginUnknown: "discover_scan_error_login_unknown"
        case .loginNotFound: "discover_scan_error_login_not_found"
        case .imageReadFailed: "scan_image_read_failed"
        case .cameraUnavailable: "scan_no_camera"
        case .cameraPermissionRequired: "discover_scan_error_camera_permission"
        case .torchUnavailable: "scan_torch_unavailable"
        }
    }

    /// 标题 key：二维码不是本应用的用“未识别到二维码”，其余用“无法识别/无法打开该用户”。
    public var titleKey: String {
        switch self {
        case .invalidQr: "qr_not_recognized"
        case .noPermission, .userNotFound, .qrExpired, .network, .loadFailed: "scan_user_failed_title"
        default: "discover_scan_failed_title"
        }
    }

    /// 与用户名片接口（`GET /users/{id}/card`）相关的错误分类，对照 Android `classifyUserCardError`。
    public static func classifyUserCard(_ error: Error) -> ScanFailure {
        guard let failure = error as? NetworkFailure else { return .loadFailed }
        if failure.isQRCodeInvalid { return .qrExpired }
        switch failure.kind {
        case .forbidden: return .noPermission
        case .notFound: return .userNotFound
        case .offline, .timeout: return .network
        case .unknown where failure.statusCode == nil: return .network
        default: return .loadFailed
        }
    }

    /// 登录会话查询错误分类。
    public static func classifyLoginSession(_ error: Error) -> ScanFailure {
        guard let failure = error as? NetworkFailure else { return .loadFailed }
        switch failure.kind {
        case .notFound: return .loginNotFound
        case .offline, .timeout: return .network
        case .unknown where failure.statusCode == nil: return .network
        default: return .loadFailed
        }
    }
}

public enum ScanUserRelation: Equatable, Sendable {
    case none
    case friend
    case incomingPending
    case outgoingPending
    case isSelf
}

public struct ScannedUser: Equatable, Sendable {
    public let card: QRUserCard
    public var relation: ScanUserRelation

    public init(card: QRUserCard, relation: ScanUserRelation) {
        self.card = card
        self.relation = relation
    }

    /// 由名片响应与当前登录用户推导关系，对照 Android `ScanViewModel.recognizeUser`。
    public static func make(card: QRUserCard, currentUserID: String) -> ScannedUser {
        let relation: ScanUserRelation
        if card.isSelf || (!currentUserID.isEmpty && card.id == currentUserID) {
            relation = .isSelf
        } else if card.isFriend {
            relation = .friend
        } else if card.pendingDirection == .incoming {
            relation = .incomingPending
        } else if card.pendingDirection == .outgoing {
            relation = .outgoingPending
        } else {
            relation = .none
        }
        return ScannedUser(card: card, relation: relation)
    }
}

public enum ScanResult: Equatable, Sendable {
    case user(ScannedUser)
    case loginSession(qrID: String)
    case group(code: String)
}

public enum ScanPhase: Equatable, Sendable {
    case scanning
    case recognized(ScanResult)
    case notRecognized(ScanFailure)
}

/// 扫一扫状态机：解析二维码内容、按类型请求服务端并给出结果或分类失败。
@MainActor
public final class ScanController: ObservableObject {
    @Published public private(set) var phase: ScanPhase = .scanning
    @Published public private(set) var isRecognizing = false
    @Published public private(set) var torchOn = false

    private let api: any QRAPIService
    private let tokenProvider: @MainActor () -> String?
    private let currentUserID: String
    private var generation = 0
    private var task: Task<Void, Never>?

    public init(
        api: any QRAPIService,
        currentUserID: String,
        tokenProvider: @escaping @MainActor () -> String?
    ) {
        self.api = api
        self.currentUserID = currentUserID
        self.tokenProvider = tokenProvider
    }

    /// 相机或相册识别到文本；识别中或已有结果时忽略。
    public func onDecodedText(_ text: String?) {
        guard isScanning, !isRecognizing else { return }
        task = Task { await recognize(text) }
    }

    /// 可 await 的识别入口（测试直接调用）。
    public func recognize(_ text: String?) async {
        guard isScanning, !isRecognizing else { return }
        switch QrContentParser.parse(text) {
        case .unknown:
            phase = .notRecognized(.invalidQr)
        case .group(let code):
            phase = .recognized(.group(code: code))
        case .loginSession(let qrID):
            await recognizeLoginSession(qrID)
        case .user(let userID):
            await recognizeUser(.legacyUserID(userID))
        case .userToken(let token):
            await recognizeUser(.token(token))
        }
    }

    public func onFailure(_ failure: ScanFailure) {
        generation += 1
        task?.cancel()
        isRecognizing = false
        phase = .notRecognized(failure)
    }

    public func setTorchOn(_ enabled: Bool) {
        torchOn = enabled
    }

    /// 重新开始扫描（保留手电筒状态）。
    public func reset() {
        generation += 1
        task?.cancel()
        task = nil
        isRecognizing = false
        phase = .scanning
    }

    private var isScanning: Bool { phase == .scanning }

    private func recognizeLoginSession(_ qrID: String) async {
        generation += 1
        let mine = generation
        isRecognizing = true
        defer { if mine == generation { isRecognizing = false } }
        do {
            let info = try await api.fetchSession(qrID: qrID)
            guard mine == generation else { return }
            switch info.status {
            case .pending: phase = .recognized(.loginSession(qrID: qrID))
            case .confirmed: phase = .notRecognized(.loginProcessed)
            case .cancelled: phase = .notRecognized(.loginCancelled)
            case .expired: phase = .notRecognized(.loginExpired)
            case .unknown: phase = .notRecognized(.loginUnknown)
            }
        } catch {
            guard mine == generation, !Task.isCancelled else { return }
            phase = .notRecognized(ScanFailure.classifyLoginSession(error))
        }
    }

    /// 019：令牌码与旧码取名片的接口（`GET /users/qr/{token}/card`、`GET /users/{id}/card?source=qr`）；
    /// 未注入时旧码沿用 `GET /users/{id}/card`，令牌码视为无效。
    public var qrCardAPI: (any MessagingGapsAPIService)?

    private func recognizeUser(_ source: UserQRCardSource) async {
        generation += 1
        let mine = generation
        isRecognizing = true
        defer { if mine == generation { isRecognizing = false } }
        guard let token = tokenProvider(), !token.isEmpty else {
            phase = .notRecognized(.loadFailed)
            return
        }
        do {
            let card: QRUserCard
            switch (source, qrCardAPI) {
            case (_, let gaps?):
                card = try await gaps.fetchQRUserCard(source: source, token: token)
            case (.legacyUserID(let userID), nil):
                card = try await api.fetchUserCard(userID: userID, token: token)
            case (.token, nil):
                phase = .notRecognized(.invalidQr)
                return
            }
            guard mine == generation else { return }
            phase = .recognized(.user(ScannedUser.make(card: card, currentUserID: currentUserID)))
        } catch {
            guard mine == generation, !Task.isCancelled else { return }
            phase = .notRecognized(ScanFailure.classifyUserCard(error))
        }
    }
}
