// 记住密码夹具生成器（022 T075）：与 desktop-macos 的 RememberedPasswords.swift（原文件，只去掉 import）一起编译，
// 按 Swift 实现生成 remembered_passwords.json。用法见同目录 gen.sh。只用虚构账号与密码。
import Foundation

enum AppLog {
    static func warn(_ tag: String, _ message: @autoclosure () -> String) {}
}

/// 同 desktop-macos `RedCodeEnvironment.localMemoryID`（RememberedAccounts.swift 末尾），只把 apiBaseURL 换成参数。
func localMemoryID(_ apiBaseURL: URL) -> String {
    let host = apiBaseURL.host ?? "unknown"
    return apiBaseURL.port.map { "\(host):\($0)" } ?? host
}

let urls = [
    "https://api.example.com",
    "https://API.Example.COM:8443/v1",
    "http://127.0.0.1:8010",
    "http://[::1]:8010",
    "https://api.example.com:443",
    "http://localhost/",
    "https://user:pw@h.example.com:9/x",
    "https://h%41.example.com",
    "https://h.example.com:",
    "https://h.example.com:08443/",
    "https://h.example.com?x=1",
    "https://h.example.com#frag",
    // 复核补充的边角输入（URL(string:) 为 nil 时 localMemoryID 拿不到 URL，这里同样记为 "unknown"）
    "http://:8010", "http://:8010/x", "http://user@:80", "http://%ff.example.com", "http://%C3%B1.example.com",
    "http://[::1]", "http://[::1]:", "http://h:8010:9", "http://a@b@c.example.com", "http://h.example.com:99999999999",
    "HTTP://h.example.com", "http://h.example.com:+80", "http://[v1.x]:80", "http://h_x.example.com", "http://exa mple.com",
    "http://h.example.com/path:80", "http://[::1]x:80", "http://h.example.com:-1", "http://h.example.com:0080",
    "1http://h.example.com", "http://h.example.com%2F", "http://h%2e.example.com", "http://h.example.com:80#x:9",
    "http://h.example.com?:9", "http:///h", "http:h.example.com", "http://[fe80::1%25en0]:8010", "http://%41%42",
    "http://ñ.example.com", "http://h%00.example.com", "http://h<x>.example.com", "http://h%zz.example.com",
]
var memoryIDs: [[String: String]] = []
for s in urls {
    memoryIDs.append(["url": s, "id": URL(string: s).map(localMemoryID) ?? "unknown"])
}

// 账号去空白：Swift savePassword 用 trimmingCharacters(in: .whitespacesAndNewlines)，不改大小写。
// C 侧去空白规则与之相同，另把 ASCII 字母转小写（与 C 登录一致，有意偏离）。
let accountInputs = [
    "Ana", " ANA.Lopez ", "\u{00A0}ana\u{3000}", "\u{000B}\u{000C}bob\u{2028}\u{2029}", "\u{0085}\u{1680}carol\u{2000}\u{200A}",
    "\u{202F}dave\u{205F}", "\u{200B}eve\u{200B}", "\u{FEFF}frank", "\t\r\ngus\n", "a\u{00A0}b", "Ñandú", " \u{3000} ",
]
var accountCases: [[String: String]] = []
for input in accountInputs {
    accountCases.append(["input": input, "swift_trimmed": input.trimmingCharacters(in: .whitespacesAndNewlines)])
}

let secrets = [
    "pa/ss ñ",
    "secreto1",
    "quote\"back\\slash",
    "tab\tnl\ncr\rff\u{0C}bs\u{08}",
    "\u{01}ctl\u{1F}del\u{7F}",
    "emoji 😀 中文 ü",
    "line\u{2028}para\u{2029}",
    "</script>&<>'",
    "a",
    "1234567890abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()_+-=[]{};:,.?/~`|",
]
let envs = ["env", "api.example.com", "127.0.0.1:8010", "::1:8010"]
let users = ["ana", "user.name-1", "+8613800000000", "bob_2"]
var blobs: [[String: String]] = []
for (i, secret) in secrets.enumerated() {
    let env = envs[i % envs.count]
    let user = users[i % users.count]
    let context = PlaintextPasswordCodec.context(environmentID: env, username: user)
    blobs.append([
        "environment_id": env, "username": user, "secret": secret, "context": context,
        "blob": PlaintextPasswordCodec.protect(secret, context: context)!,
    ])
}

// Swift 版落盘文件：C 侧应能读出（不要求 C 写出的文件与之逐字节相同）。
let dir = URL(fileURLWithPath: CommandLine.arguments[2], isDirectory: true)
try? FileManager.default.removeItem(at: dir)
var storeFiles: [[String: Any]] = []
for env in ["api.example.com", "::1:8010"] {
    let store = FileRememberedPasswordStore(environmentID: env, directory: dir)
    store.setRememberPasswordPreference(true)
    store.savePassword("secreto1", username: "ana")
    store.savePassword("pa/ss ñ", username: "  bob  ")
    store.savePassword("clave-c", username: "\u{00A0}Carol\u{3000}") // 键为 "Carol"：C 规范化成 carol 后 context 不符
    let data = try! Data(contentsOf: store.fileURL)
    storeFiles.append([
        "environment_id": env,
        "file_name": store.fileURL.lastPathComponent,
        "content_base64": data.base64EncodedString(),
        "passwords": ["ana": "secreto1", "bob": "pa/ss ñ"],
        "c_rejects": ["carol"],
        "remember_password": true,
    ])
}

let fixture: [String: Any] = [
    "source": "desktop-macos/Sources/RedCodeMacFeatures/Auth/RememberedPasswords.swift via gen.sh",
    "memory_ids": memoryIDs,
    "blobs": blobs,
    "store_files": storeFiles,
    "account_cases": accountCases,
]
let out = try! JSONSerialization.data(withJSONObject: fixture, options: [.sortedKeys, .prettyPrinted, .withoutEscapingSlashes])
try! out.write(to: URL(fileURLWithPath: CommandLine.arguments[1]))
