import Foundation

/// 请求头 `X-App-Lang` 的取值：告诉服务端错误文案（`message` / `details`）用哪种语言返回（T051）。
///
/// 服务端只认 `es` / `zh`（`api/src/i18n/mod.rs` `resolve_lang`）：`es` 时按对照表把中文底稿翻译成西语，
/// `zh` 时原样返回中文；其它值会退回 `Accept-Language` / `User-Agent` 推断，结果不确定，所以客户端自己回落：
/// 中文界面（简体、繁體）发 `zh`，其余界面一律发 `es`。该头只影响 HTTP 错误响应的文案，
/// 不影响落库的系统消息、推送或成功响应（服务端只有 `i18n::layer::localize_error_response` 读取它）。
///
/// 界面语言由 `AppLanguageStore` 在语言变化时写入；未写入（单测、扩展进程）时为 `es`，与此前固定值一致。
public enum ServerMessageLanguage {
    public static let spanish = "es"
    public static let chinese = "zh"

    private static let storage = Storage()

    /// 当前请求应携带的取值。
    public static var current: String { storage.value }

    /// 按界面语言标签（如 `zh-CN`、`zh-Hant`、`en`）更新取值，返回写入的值。
    @discardableResult
    public static func update(uiLanguageTag: String) -> String {
        let value = headerValue(forUILanguageTag: uiLanguageTag)
        storage.value = value
        return value
    }

    /// 界面语言标签 -> 服务端支持的取值：中文（任意脚本 / 地区）为 `zh`，其余回落 `es`。
    public static func headerValue(forUILanguageTag tag: String) -> String {
        let primary = tag.lowercased()
            .split(whereSeparator: { $0 == "-" || $0 == "_" })
            .first
            .map(String.init) ?? ""
        return primary == chinese ? chinese : spanish
    }

    private final class Storage: @unchecked Sendable {
        private let lock = NSLock()
        private var stored = ServerMessageLanguage.spanish
        var value: String {
            get { lock.lock(); defer { lock.unlock() }; return stored }
            set { lock.lock(); defer { lock.unlock() }; stored = newValue }
        }
    }
}
