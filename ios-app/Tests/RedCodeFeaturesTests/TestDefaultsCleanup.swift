import Foundation

extension UserDefaults {
    /// 测试用临时 suite 名：系统临时目录（`$TMPDIR`）下的绝对路径。
    ///
    /// `UserDefaults(suiteName:)` 用普通名字时 plist 写在 `~/Library/Preferences/<suite>.plist`；
    /// 即使调用 `removePersistentDomain(forName:)`，cfprefsd 也会留下（或稍后重新写回）一个空 plist，
    /// 每跑一次测试就多一批（2026-11-30 实测）。用绝对路径作为 suite 名时 plist 写在该路径，
    /// 不进 `~/Library/Preferences`，结束时可直接删除，残留也只在系统临时目录。
    static func testSuiteName(_ prefix: String) -> String {
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("redcode-test-defaults", isDirectory: true)
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        return directory.appendingPathComponent("\(prefix)\(UUID().uuidString)").path
    }

    /// 删除测试用的临时 suite（清空域，并删掉对应 plist 文件）。
    static func removeTestSuite(_ name: String) {
        UserDefaults(suiteName: name)?.removePersistentDomain(forName: name)
        CFPreferencesAppSynchronize(name as CFString)
        let path = name.hasPrefix("/") ? name + ".plist" : NSHomeDirectory() + "/Library/Preferences/\(name).plist"
        try? FileManager.default.removeItem(atPath: path)
    }
}
