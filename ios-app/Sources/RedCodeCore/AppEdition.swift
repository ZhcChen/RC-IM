import Foundation

/// 移动端编译版本（011 FR-030）：由 Build Setting `RC_EDITION` 写入 Info.plist 键 `RCEdition`，运行时读取。
///
/// - `normal` 正常版（默认；未设置、未展开或未知值都按正常版）；
/// - `es` 西语固定版：不显示语言切换入口，界面恒为西语，不受系统语言与已保存偏好影响。
///
/// 中文特供版（`zh`）只存在于桌面端，移动端不提供。
public enum AppEdition: String, CaseIterable, Equatable, Sendable {
    case normal
    case spanishFixed = "es"

    /// Info.plist 中保存版本的键。
    public static let infoPlistKey = "RCEdition"

    /// 解析 `RCEdition`：空值、未展开的 `$(RC_EDITION)` 与未知值一律回到正常版。
    public static func parse(_ value: String?) -> AppEdition {
        switch value?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() {
        case "es": .spanishFixed
        default: .normal
        }
    }

    public init(infoDictionary: [String: Any]?) {
        self = Self.parse(infoDictionary?[Self.infoPlistKey] as? String)
    }

    private static let compiled = AppEdition(infoDictionary: Bundle.main.infoDictionary)
    private static let overrideBox = EditionBox()

    /// 当前版本：测试覆盖优先，否则取 Info.plist。
    public static var current: AppEdition {
        overrideBox.value ?? compiled
    }

    /// 仅测试使用：覆盖当前版本，传 nil 恢复 Info.plist 中的值。
    public static func debugOverride(_ edition: AppEdition?) {
        overrideBox.value = edition
    }

    /// 是否固定西语（隐藏语言入口、忽略系统语言与已保存偏好）。
    public var forcesSpanish: Bool { self == .spanishFixed }
}

private final class EditionBox: @unchecked Sendable {
    private let lock = NSLock()
    private var stored: AppEdition?
    var value: AppEdition? {
        get { lock.lock(); defer { lock.unlock() }; return stored }
        set { lock.lock(); defer { lock.unlock() }; stored = newValue }
    }
}
