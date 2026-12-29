import Foundation

#if canImport(UIKit) && !os(watchOS)
import UIKit
#endif

/// App 切后台/锁屏时为上传申请额外执行时间（`beginBackgroundTask`，约 30 秒，系统可能给更久）。
///
/// 评估结论：URLSession background configuration 只支持“文件上传 + 系统接管”，需要 App 重启回调、
/// 分片间的签名/commit 又依赖 App 代码，改造成本高；这里采用 beginBackgroundTask 延时保活，
/// 超时由 `onExpire` 主动中断并保留续传会话，回前台后用户点“重试”即可从断点继续。
@MainActor
public protocol BackgroundExecutionProviding: AnyObject {
    /// 返回令牌；`onExpire` 在系统即将回收时调用（随后本类自动 end）。
    func begin(name: String, onExpire: @escaping @MainActor () -> Void) -> Int
    func end(_ token: Int)
}

@MainActor
public final class NoopBackgroundExecution: BackgroundExecutionProviding {
    public init() {}
    public func begin(name: String, onExpire: @escaping @MainActor () -> Void) -> Int { 0 }
    public func end(_ token: Int) {}
}

#if canImport(UIKit) && !os(watchOS)
@MainActor
public final class SystemBackgroundExecution: BackgroundExecutionProviding {
    private var identifiers: [Int: UIBackgroundTaskIdentifier] = [:]
    private var nextToken = 1

    public init() {}

    public func begin(name: String, onExpire: @escaping @MainActor () -> Void) -> Int {
        let token = nextToken
        nextToken += 1
        let identifier = UIApplication.shared.beginBackgroundTask(withName: name) { [weak self] in
            // 系统在主线程回调；先通知上层中断，再结束任务（必须调用 end，否则 App 会被杀）。
            onExpire()
            self?.end(token)
        }
        if identifier != .invalid { identifiers[token] = identifier }
        return token
    }

    public func end(_ token: Int) {
        guard let identifier = identifiers.removeValue(forKey: token) else { return }
        UIApplication.shared.endBackgroundTask(identifier)
    }
}
#endif

public enum BackgroundExecutionDefaults {
    @MainActor
    public static func make() -> any BackgroundExecutionProviding {
        #if canImport(UIKit) && !os(watchOS)
        SystemBackgroundExecution()
        #else
        NoopBackgroundExecution()
        #endif
    }
}
