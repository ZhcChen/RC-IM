import Foundation
import RedCodeCore

public protocol QRAPIService: Sendable {
    func fetchSession(qrID: String) async throws -> QRSessionStatusInfo
    func confirm(qrID: String, deviceName: String?, platform: String?, token: String) async throws
    func cancel(qrID: String) async throws
    func fetchUserCard(userID: String, token: String) async throws -> QRUserCard
}

public struct QRAPIClient: QRAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func fetchSession(qrID: String) async throws -> QRSessionStatusInfo {
        let id = try Self.requireQRID(qrID)
        return try await apiClient.get(QRAPIEndpoint.session(qrID: id), as: QRSessionStatusInfo.self)
    }

    public func confirm(qrID: String, deviceName: String?, platform: String?, token: String) async throws {
        let id = try Self.requireQRID(qrID)
        let response = try await apiClient.post(
            QRAPIEndpoint.confirm(qrID: id),
            body: QRConfirmPayload(deviceName: deviceName, platform: platform),
            bearerToken: token,
            as: QRActionResponse.self
        )
        guard response.success else {
            throw RedCodeError.validation("确认扫码登录失败")
        }
    }

    /// 取消接口为匿名路由（与 Android 一致，不带 token）。
    public func cancel(qrID: String) async throws {
        let id = try Self.requireQRID(qrID)
        let response = try await apiClient.post(QRAPIEndpoint.cancel(qrID: id), as: QRActionResponse.self)
        guard response.success else {
            throw RedCodeError.validation("取消扫码登录失败")
        }
    }

    public func fetchUserCard(userID: String, token: String) async throws -> QRUserCard {
        let id = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !id.isEmpty else { throw RedCodeError.validation("用户不存在") }
        return try await apiClient.get(QRAPIEndpoint.userCard(userID: id), bearerToken: token, as: QRUserCard.self)
    }

    private static func requireQRID(_ value: String) throws -> String {
        let id = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !id.isEmpty else { throw RedCodeError.validation("二维码会话不存在") }
        return id
    }
}
