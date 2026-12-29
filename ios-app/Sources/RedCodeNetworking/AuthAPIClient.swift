import Foundation
import RedCodeCore

public protocol AuthAPIService: Sendable {
    func register(username: String, password: String, nickname: String?) async throws -> AuthUser
    func login(username: String, password: String) async throws -> AuthSession
    func currentUser(token: String) async throws -> AuthUser
    func refresh(refreshToken: String) async throws -> AuthSession
    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser
    func changePassword(token: String, oldPassword: String, newPassword: String) async throws
    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse
}

public struct AuthAPIClient: AuthAPIService {
    private let apiClient: APIClient
    private let deviceName: String?
    private let platform: String?

    /// 系统自 iOS 16 起不再向 App 暴露用户自定义设备名，这里按运行平台固定上报 “iOS” / “Mac”，平台由 `platform` 区分。
    public static let defaultDeviceName: String? = ClientPlatform.current.defaultDeviceName

    /// 登录/注册随请求上报的设备名与平台，让“登录设备”页能区分本机（`platform` 取服务端 `Platform` 枚举值 ios/macos/android 等）。
    public init(apiClient: APIClient, deviceName: String? = AuthAPIClient.defaultDeviceName, platform: String? = ClientPlatform.current.identifier) {
        self.apiClient = apiClient
        self.deviceName = deviceName
        self.platform = platform
    }

    public init(environment: RedCodeEnvironment, deviceName: String? = AuthAPIClient.defaultDeviceName, platform: String? = ClientPlatform.current.identifier) {
        self.apiClient = APIClient(environment: environment)
        self.deviceName = deviceName
        self.platform = platform
    }

    public func register(
        username: String,
        password: String,
        nickname: String? = nil
    ) async throws -> AuthUser {
        let request = try AccountRegistrationRequest(
            username: username,
            password: password,
            nickname: nickname,
            deviceName: deviceName,
            platform: platform
        )
        return try await apiClient.post(AuthAPIEndpoint.register, body: request, as: AuthUser.self)
    }

    public func login(username: String, password: String) async throws -> AuthSession {
        let request = try AccountLoginRequest(
            username: username,
            password: password,
            deviceName: deviceName,
            platform: platform
        )
        return try await apiClient.post(AuthAPIEndpoint.login, body: request, as: AuthSession.self)
    }

    public func currentUser(token: String) async throws -> AuthUser {
        try await apiClient.get(AuthAPIEndpoint.me, bearerToken: token, as: AuthUser.self)
    }

    public func refresh(refreshToken: String) async throws -> AuthSession {
        let request = RefreshTokenRequest(refreshToken: refreshToken)
        return try await apiClient.post(AuthAPIEndpoint.refresh, body: request, as: AuthSession.self)
    }

    public func updateProfile(
        token: String,
        nickname: String? = nil,
        avatarURL: String? = nil,
        avatarObjectKey: String? = nil
    ) async throws -> AuthUser {
        let request = UpdateProfileRequest(
            nickname: nickname,
            avatarURL: avatarURL,
            avatarObjectKey: avatarObjectKey
        )
        return try await apiClient.patch(
            AuthAPIEndpoint.updateMe,
            body: request,
            bearerToken: token,
            as: AuthUser.self
        )
    }

    public func changePassword(
        token: String,
        oldPassword: String,
        newPassword: String
    ) async throws {
        let request = ChangePasswordRequest(oldPassword: oldPassword, newPassword: newPassword)
        try await apiClient.postNoResponse(
            AuthAPIEndpoint.changePassword,
            body: request,
            bearerToken: token
        )
    }

    public func resetPasswordWithSMS(
        token: String,
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> ResetPasswordWithSMSResponse {
        let request = try ResetPasswordWithSMSRequest(
            phone: phone,
            code: code,
            newPassword: newPassword
        )
        return try await apiClient.post(
            AuthAPIEndpoint.resetPassword,
            body: request,
            bearerToken: token,
            as: ResetPasswordWithSMSResponse.self
        )
    }
}
