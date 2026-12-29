import Foundation
import RedCodeCore
import RedCodeNetworking

/// 手动退出登录时撤销本机在服务端的登录设备（iOS 与 macOS 共用，011 T054；原 macOS `MacSessionRevoker`）。
///
/// 服务端没有 `/auth/logout`；当前设备的会话记录只能经 `GET /auth/devices`（`is_current` 由令牌里的设备号判定）
/// 找到后走 `POST /auth/devices/{id}/revoke`——同时撤销该设备全部刷新令牌并断开实时连接。不撤销的话，
/// “登录设备”里会一直留着这台设备，刷新令牌在服务端也一直有效。规则：
/// - 尽力而为：列表 / 撤销失败、超时、找不到当前设备都只记日志，不阻塞本地退出；
/// - 只撤销 `is_current` 且仍有效的那一条，绝不碰其它设备；
/// - 有总时限（默认 5 秒），网络很慢时不让“退出登录”卡住。
public struct CurrentDeviceSessionRevoker: Sendable {
    public enum Outcome: Equatable, Sendable {
        case revoked(deviceID: String)
        case noCurrentDevice
        case failed
        case timedOut
    }

    private let api: any AccountSecurityAPIService
    private let timeout: TimeInterval

    public init(api: any AccountSecurityAPIService, timeout: TimeInterval = 5) {
        self.api = api
        self.timeout = timeout
    }

    @discardableResult
    public func revokeCurrentDevice(token: String) async -> Outcome {
        let api = api
        let nanos = UInt64(max(timeout, 0) * 1_000_000_000)
        let outcome = await withTaskGroup(of: Outcome?.self) { group -> Outcome in
            group.addTask { await Self.revoke(api: api, token: token) }
            group.addTask {
                try? await Task.sleep(nanoseconds: nanos)
                return Task.isCancelled ? nil : .timedOut
            }
            var result: Outcome = .timedOut
            for await value in group {
                if let value {
                    result = value
                    break
                }
            }
            group.cancelAll()
            return result
        }
        switch outcome {
        case .revoked: AppLog.info("auth", "logout: current device session revoked")
        case .noCurrentDevice: AppLog.warn("auth", "logout: current device not found, skip revoke")
        case .failed: AppLog.warn("auth", "logout: revoke current device failed, continue local sign-out")
        case .timedOut: AppLog.warn("auth", "logout: revoke current device timed out, continue local sign-out")
        }
        return outcome
    }

    private static func revoke(api: any AccountSecurityAPIService, token: String) async -> Outcome {
        do {
            let devices = try await api.listAuthDevices(token: token)
            guard let current = devices.first(where: { $0.isCurrent && $0.isActive }) else {
                return .noCurrentDevice
            }
            try await api.revokeAuthDevice(token: token, deviceID: current.deviceID)
            return .revoked(deviceID: current.deviceID)
        } catch {
            return .failed
        }
    }
}
