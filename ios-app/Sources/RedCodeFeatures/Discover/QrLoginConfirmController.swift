import Foundation
import RedCodeCore
import RedCodeNetworking

public enum QrConfirmPhase: Equatable, Sendable {
    case loading
    case pending
    case confirmed
    case rejected
    case expired
    case error
}

/// 扫码登录确认页状态机，对照 Android `QrLoginConfirmViewModel`：进入时查询一次状态，
/// 确认/拒绝为一次性请求（不轮询）；失败时回到待确认并给出可重试的错误文案。
@MainActor
public final class QrLoginConfirmController: ObservableObject {
    @Published public private(set) var phase: QrConfirmPhase = .loading
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var isSubmitting = false

    private let api: any QRAPIService
    private let qrID: String
    private let tokenProvider: @MainActor () -> String?

    public init(api: any QRAPIService, qrID: String, tokenProvider: @escaping @MainActor () -> String?) {
        self.api = api
        self.qrID = qrID
        self.tokenProvider = tokenProvider
    }

    public func refresh() async {
        phase = .loading
        errorMessage = nil
        isSubmitting = false
        do {
            let info = try await api.fetchSession(qrID: qrID)
            switch info.status {
            case .pending: phase = .pending
            case .confirmed: phase = .confirmed
            case .cancelled: phase = .rejected
            case .expired: phase = .expired
            case .unknown:
                phase = .error
                errorMessage = RedCodeL10n.string("discover_qr_confirm_unknown_state")
            }
        } catch {
            phase = .error
            errorMessage = Self.message(for: error, fallbackKey: "login_request_load_failed")
        }
    }

    public func confirm(deviceName: String?, platform: String? = ClientPlatform.current.identifier) async {
        guard phase == .pending, !isSubmitting else { return }
        guard let token = tokenProvider(), !token.isEmpty else {
            errorMessage = RedCodeL10n.string("discover_qr_confirm_failed")
            return
        }
        isSubmitting = true
        errorMessage = nil
        do {
            try await api.confirm(qrID: qrID, deviceName: deviceName, platform: platform, token: token)
            phase = .confirmed
        } catch {
            errorMessage = Self.message(for: error, fallbackKey: "discover_qr_confirm_failed")
        }
        isSubmitting = false
    }

    public func reject() async {
        guard phase == .pending, !isSubmitting else { return }
        isSubmitting = true
        errorMessage = nil
        do {
            try await api.cancel(qrID: qrID)
            phase = .rejected
        } catch {
            errorMessage = Self.message(for: error, fallbackKey: "discover_qr_reject_failed")
        }
        isSubmitting = false
    }

    private static func message(for error: Error, fallbackKey: String) -> String {
        if let failure = error as? NetworkFailure {
            switch failure.kind {
            case .offline, .timeout: return RedCodeL10n.string("scan_error_network")
            case .notFound where fallbackKey == "login_request_load_failed":
                return RedCodeL10n.string("discover_scan_error_login_not_found")
            default: break
            }
        }
        return RedCodeL10n.string(fallbackKey)
    }
}
