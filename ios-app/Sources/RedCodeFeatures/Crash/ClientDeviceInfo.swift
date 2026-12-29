import Foundation
import RedCodeCore

/// 崩溃上报与网络诊断共用的、不含个人信息的应用/设备描述。
public struct ClientDeviceInfo: Equatable, Sendable {
    public let platform: String
    public let appVersion: String
    public let buildNumber: String
    public let osVersion: String
    /// 硬件型号标识（如 `iPhone15,2`），不含设备名/序列号。
    public let hardwareModel: String

    public init(platform: String, appVersion: String, buildNumber: String, osVersion: String, hardwareModel: String) {
        self.platform = platform
        self.appVersion = appVersion
        self.buildNumber = buildNumber
        self.osVersion = osVersion
        self.hardwareModel = hardwareModel
    }

    /// 与服务端 `app_version` 约定一致："版本名 (构建号)"。
    public var appVersionLabel: String { "\(appVersion) (\(buildNumber))" }

    /// 服务端无 platform / os 字段，写入 device_model："iPhone15,2 (ios 17.4.1)"。
    public var deviceModelLabel: String { "\(hardwareModel) (\(platform) \(osVersion))" }

    public static func current(bundle: Bundle = .main) -> ClientDeviceInfo {
        let version = ProcessInfo.processInfo.operatingSystemVersion
        return ClientDeviceInfo(
            platform: ClientPlatform.current.identifier,
            appVersion: bundle.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.0.0",
            buildNumber: bundle.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "0",
            osVersion: "\(version.majorVersion).\(version.minorVersion).\(version.patchVersion)",
            hardwareModel: machineIdentifier()
        )
    }

    static func machineIdentifier() -> String {
        // 模拟器里 uname 返回宿主架构，真实机型在环境变量中。
        if let simulated = ProcessInfo.processInfo.environment["SIMULATOR_MODEL_IDENTIFIER"], !simulated.isEmpty {
            return simulated
        }
        var info = utsname()
        uname(&info)
        return withUnsafePointer(to: &info.machine) {
            $0.withMemoryRebound(to: CChar.self, capacity: Int(_SYS_NAMELEN)) { String(cString: $0) }
        }
    }
}
