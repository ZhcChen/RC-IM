import Foundation
import RedCodeNetworking
import SwiftUI

/// 本地化入口：按「当前语言 -> en -> zh-Hans -> key 本身」回退，key 命名见 docs/reference/guides/ios-localization.md。
public enum RedCodeL10n {
    private static let state = LockedBox<AppLanguage?>(nil)
    private static let missing = "__redcode_missing__"

    /// 运行时界面语言，由 `AppLanguageStore` 写入（用户选择的语言，或「跟随系统」解析出的语言）；
    /// nil 表示尚未由 store 设置（如单测、扩展进程），此时生效为默认语言西语。
    public static var override: AppLanguage? {
        get { state.value }
        set { state.value = newValue }
    }

    /// 实际生效语言。语言切换入口隐藏（`AppFeatureFlags.languageSwitcherVisible == false`，含西语固定版）时固定为
    /// 默认语言（西班牙语），不读取旧的选择；入口可见（正常版）时取 `override`，未设置时为默认语言。
    public static var effectiveLanguage: AppLanguage {
        guard AppFeatureFlags.languageSwitcherVisible else { return .default }
        return AppLanguage.selectableOrDefault(override)
    }

    /// 把进程级语言偏好（`AppleLanguages`，app 域）对齐到应用实际语言。
    ///
    /// 系统控件（滚动条/工具栏的无障碍文案、相册选择器、权限弹窗按钮等）不走 `RedCodeL10n`，而是跟随进程语言；
    /// 不对齐时会出现与界面不一致的系统文案。应用恒写入实际生效语言（「跟随系统」时写入解析结果；真实系统语言
    /// 另由 `AppLanguage.systemPreferredLanguages()` 从全局域读取，不受这里的覆盖影响）；
    /// `followsSystem` 仅保留给显式移除覆盖的调用方。进程语言在下次启动时生效。
    public static func syncSystemLanguagePreference(
        language: AppLanguage? = nil,
        followsSystem: Bool = false,
        defaults: UserDefaults = .standard
    ) {
        let key = "AppleLanguages"
        if followsSystem {
            if defaults.object(forKey: key) != nil { defaults.removeObject(forKey: key) }
            return
        }
        let tag = (language ?? effectiveLanguage).lprojName
        if defaults.stringArray(forKey: key) != [tag] { defaults.set([tag], forKey: key) }
    }

    /// 对应语言的资源 bundle；该语言暂无 `.lproj` 时返回 nil。
    public static func bundle(for language: AppLanguage, in base: Bundle? = nil) -> Bundle? {
        guard let path = (base ?? .module).path(forResource: language.lprojName, ofType: "lproj") else { return nil }
        return Bundle(path: path)
    }

    /// 字符串表：通用 `Localizable` 之外，各功能批次使用自己的表文件（`<表名>.strings`，
    /// zh-Hans/en 各一份），避免并行开发时同一文件冲突。key 在所有表之间必须唯一。
    public static let tableNames = [
        "Localizable", "L10nMine", "L10nChat", "L10nMedia", "L10nContacts", "L10nGroup", "L10nDiscover", "L10nV4",
        // 019 消息与隐私补齐（删除 / 撤回 / 权益保留、资料页、二维码、设置补齐）。
        "L10nGaps",
        // 011 T052 iOS 低优先级缺漏补齐（撤回提示、空会话、媒体预览、草稿等）。
        "L10nPolish",
        // 023 兑换码：我的订阅与兑换。
        "L10nRedeem",
    ]

    public static func string(_ key: String, language: AppLanguage? = nil, bundle base: Bundle? = nil) -> String {
        let selected = language ?? effectiveLanguage
        for candidate in [selected, .english, .simplifiedChinese] {
            guard let bundle = bundle(for: candidate, in: base) else { continue }
            for table in tableNames {
                let value = bundle.localizedString(forKey: key, value: missing, table: table)
                if value != missing { return value }
            }
        }
        return key
    }

    public static func format(_ key: String, _ arguments: CVarArg..., language: AppLanguage? = nil) -> String {
        String(
            format: string(key, language: language),
            locale: (language ?? effectiveLanguage).locale,
            arguments: arguments
        )
    }

    /// SwiftUI 文本；语言切换后由 `redCodeLanguage` 的 `.id` 触发整树刷新。
    public static func text(_ key: String) -> Text {
        Text(verbatim: string(key))
    }
}

private final class LockedBox<Value>: @unchecked Sendable {
    private let lock = NSLock()
    private var stored: Value
    init(_ value: Value) { stored = value }
    var value: Value {
        get { lock.lock(); defer { lock.unlock() }; return stored }
        set { lock.lock(); defer { lock.unlock() }; stored = newValue }
    }
}

/// 应用内语言偏好（设备级，登录前后共用）。
///
/// - `selection` 为用户手动选择的语言；nil 表示「跟随系统」：从未手动选过（无持久化值），或手动选了「跟随系统」
///   （持久化为 `followSystemValue`）。两者生效相同：按设备真实系统首选语言解析（`AppLanguage.followingSystem`），
///   不在 9 种之内时回落西语。手动选过语言后以用户选择为准，不再跟随系统。
/// - 西语固定版（入口隐藏）恒为西语，不读取任何偏好。
/// - 回落语言与是否固定西语由 `AppLanguagePolicy` 决定：未显式传入时按移动端 `AppEdition.current` 实时求值
///   （正常版回落西语、西语固定版固定西语）；桌面端按编译版本传入（中文特供版回落简体中文）。
/// - 生效语言同步到 `RedCodeL10n.override` 与进程 `AppleLanguages`。
@MainActor
public final class AppLanguageStore: ObservableObject {
    public static let defaultsKey = "redcode.app_language"
    /// 手动选择「跟随系统」时的持久化值。
    public static let followSystemValue = "system"

    @Published public private(set) var selection: AppLanguage?
    private let defaults: UserDefaults
    private let systemLanguages: () -> [String]
    private let policyOverride: AppLanguagePolicy?

    /// - Parameters:
    ///   - systemLanguages: 设备真实系统首选语言（可注入，便于单测）。
    ///   - policy: 语言解析规则；nil 时按移动端 `AppLanguagePolicy.current` 实时求值。
    public init(
        defaults: UserDefaults = .standard,
        systemLanguages: @escaping () -> [String] = AppLanguage.systemPreferredLanguages,
        policy: AppLanguagePolicy? = nil
    ) {
        self.defaults = defaults
        self.systemLanguages = systemLanguages
        self.policyOverride = policy
        selection = AppLanguage.persistedSelection(defaults.string(forKey: Self.defaultsKey))
        apply()
    }

    /// 是否处于「跟随系统」（含从未手动选择）。
    public var followsSystem: Bool { selection == nil }

    /// 当前生效的语言解析规则。
    public var policy: AppLanguagePolicy { policyOverride ?? .current }

    /// 「跟随系统」解析出的语言（不支持的系统语言回落 `policy.fallback`）。
    public var systemLanguage: AppLanguage {
        policy.systemLanguage(preferredLanguages: systemLanguages())
    }

    public var effectiveLanguage: AppLanguage {
        policy.resolve(selection: selection, preferredLanguages: systemLanguages())
    }

    /// 选择语言；nil 表示手动选择「跟随系统」。
    public func select(_ language: AppLanguage?) {
        selection = language
        defaults.set(language?.languageTag ?? Self.followSystemValue, forKey: Self.defaultsKey)
        apply()
    }

    /// 开通中文特供版套餐（`zh_customer`）后切到简体中文，覆盖用户此前手动选过的语言并持久化。
    /// 西语固定版（语言入口隐藏）不切；已是简体中文不重复动作。返回是否发生了切换。
    @discardableResult
    public func activateSimplifiedChineseForZhCustomer() -> Bool {
        guard !policy.forcesSpanish, effectiveLanguage != .simplifiedChinese else { return false }
        select(.simplifiedChinese)
        return true
    }

    private func apply() {
        // 固定西语时 override 也写西语：桌面端按注入规则固定西语时，不依赖移动端全局版本开关。
        RedCodeL10n.override = policy.forcesSpanish ? .spanish : (selection ?? systemLanguage)
        // 进程语言恒对齐实际生效语言（入口隐藏时为西语），系统控件与界面一致。
        RedCodeL10n.syncSystemLanguagePreference(language: effectiveLanguage, defaults: defaults)
        // T051：服务端错误文案语言跟随界面语言（中文界面 zh，其余 es）。
        ServerMessageLanguage.update(uiLanguageTag: effectiveLanguage.languageTag)
    }
}

private struct RedCodeLanguageModifier: ViewModifier {
    @ObservedObject var store: AppLanguageStore

    func body(content: Content) -> some View {
        content
            .environment(\.locale, store.effectiveLanguage.locale)
            .id(store.effectiveLanguage)
    }
}

public extension View {
    /// 在根视图调用一次：注入 locale，并在语言变化时重建视图树（iOS 15 兼容，无需重启）。
    func redCodeLanguage(_ store: AppLanguageStore) -> some View {
        modifier(RedCodeLanguageModifier(store: store))
    }
}
