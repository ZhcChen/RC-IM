import Foundation

/// REST 请求被服务端以 401 拒绝时的上下文（018 T091）：交给令牌恢复处理方判断退出原因。
public struct AccessTokenRejection: Equatable, Sendable {
    /// 被拒请求携带的访问令牌（用来判断别的请求是否已经换过新令牌，避免重复刷新）。
    public let rejectedToken: String
    /// 响应体业务码（`{"code": 40001, ...}`）；中间件裸 401 没有响应体时为 nil。
    public let serverCode: Int?
    /// 响应体文案（服务端按 `X-App-Lang` 返回中文或西语）；只用于识别已知原因，不直接展示。
    public let message: String?

    public init(rejectedToken: String, serverCode: Int? = nil, message: String? = nil) {
        self.rejectedToken = rejectedToken
        self.serverCode = serverCode
        self.message = message
    }
}

/// 共享 `APIClient` 的访问令牌恢复入口（018 T091）：请求带令牌却收到 401 时调用一次，拿到新令牌后重试原请求一次。
///
/// 各业务接口各自持有 `APIClient`，没有统一的请求出口，所以由组合根创建一个实例、经
/// `RedCodeEnvironment.withAccessTokenRecovery(_:)` 挂到环境上，再由认证层（`AuthController`）设置处理方。
/// 处理方负责“并发合并为一次刷新”和“刷新被拒时退出登录并记录原因”；返回 nil 表示无法恢复，`APIClient` 抛出原 401。
/// 未设置处理方时直接返回 nil，行为与引入前一致。线程安全。
public final class AccessTokenRecovery: @unchecked Sendable {
    public typealias Handler = @Sendable (AccessTokenRejection) async -> String?

    private let lock = NSLock()
    private var handler: Handler?

    public init() {}

    /// 设置（或用 nil 清除）处理方。
    public func setHandler(_ handler: Handler?) {
        lock.withLock { self.handler = handler }
    }

    private func currentHandler() -> Handler? {
        lock.withLock { handler }
    }

    /// 请求被 401 拒绝后调用：返回可用于重试的新令牌；无法恢复（未设置处理方、刷新被拒）返回 nil。
    public func recover(_ rejection: AccessTokenRejection) async -> String? {
        guard let current = currentHandler() else { return nil }
        let token = await current(rejection)
        guard let token, !token.isEmpty else { return nil }
        return token
    }
}
