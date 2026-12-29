import Foundation

/// 普通接口（REST）默认使用的 `URLSession`。
///
/// 共享包各 API 客户端经 `APIClient(environment:)` → `URLSessionHTTPTransport()` 发请求；
/// 未注入时恒为 `URLSession.shared`（iOS 不注入，行为不变）。
/// macOS 桌面端在组合根注入按“网络代理”设置构造的会话（自动 / 直连 / 手动 HTTP），
/// 提供方在每次请求时求值，代理设置改动后下一次请求即生效。
public enum HTTPSessionDefaults {
    public typealias Provider = @Sendable () -> URLSession

    private final class Storage: @unchecked Sendable {
        let lock = NSLock()
        var provider: Provider?
    }

    private static let storage = Storage()

    /// 注入默认会话提供方；传 nil 恢复 `URLSession.shared`。
    public static func setProvider(_ provider: Provider?) {
        storage.lock.lock()
        storage.provider = provider
        storage.lock.unlock()
    }

    /// 当前默认会话（未注入时为 `URLSession.shared`）。
    public static func current() -> URLSession {
        storage.lock.lock()
        let provider = storage.provider
        storage.lock.unlock()
        return provider?() ?? .shared
    }
}
