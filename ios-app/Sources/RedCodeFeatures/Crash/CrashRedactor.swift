import Foundation
#if canImport(CryptoKit)
import CryptoKit
#endif

/// 崩溃文本脱敏：剥除凭证、邮箱、手机号、用户目录与沙盒路径中的标识。
/// 堆栈符号（含 Swift 重整名）保持不变，便于符号化。
public enum CrashRedactor {
    private static let rules: [(NSRegularExpression, String)] = {
        let specs: [(String, String)] = [
            (#"(?i)\bbearer\s+\S+"#, "Bearer [redacted]"),
            (#"(?i)\bbasic\s+[A-Za-z0-9+/=]{6,}"#, "Basic [redacted]"),
            (
                #"(?im)((?:^|[?&;"'\s,{(])(?:token|access_token|refresh_token|id_token|session_token|api_key|apikey|signature|secret|password|passwd|x-amz-[a-z-]+)["']?\s*[=:]\s*)[^&\s"',;]+"#,
                "$1[redacted]"
            ),
            (#"\beyJ[A-Za-z0-9_-]{8,}\.[A-Za-z0-9_-]{8,}(?:\.[A-Za-z0-9_-]*)?"#, "[jwt]"),
            (#"[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}"#, "[email]"),
            (#"(?<![A-Za-z0-9_])\+?\d[\d\s-]{9,}\d(?![A-Za-z0-9_])"#, "[number]"),
            (#"\b[0-9a-fA-F]{32,}\b"#, "[hex]"),
            (#"/Users/[^/\s]+"#, "/Users/[user]"),
            (#"/var/mobile/Containers/(Data|Shared)/(Application|AppGroup)/[0-9A-Fa-f-]{36}"#, "/var/mobile/Containers/$1/$2/[uuid]"),
            (#"/private/var/mobile/Containers/(Data|Shared)/(Application|AppGroup)/[0-9A-Fa-f-]{36}"#, "/private/var/mobile/Containers/$1/$2/[uuid]"),
        ]
        return specs.compactMap { pattern, template in
            (try? NSRegularExpression(pattern: pattern)).map { ($0, template) }
        }
    }()

    public static func redact(_ text: String) -> String {
        var result = text
        for (regex, template) in rules {
            let range = NSRange(result.startIndex..., in: result)
            result = regex.stringByReplacingMatches(in: result, range: range, withTemplate: template)
        }
        return result
    }

    public static func redact(_ text: String?) -> String? {
        text.map(redact)
    }

    /// 对整条记录的自由文本字段统一脱敏（落盘前与上报前各做一次）。
    static func redact(_ record: CrashRecord) -> CrashRecord {
        var copy = record
        copy.exceptionMessage = redact(record.exceptionMessage)
        copy.stack = redact(record.stack)
        copy.logLines = redact(record.logLines)
        copy.currentPage = redact(record.currentPage)
        copy.threadName = redact(record.threadName)
        return copy
    }
}

/// 去重指纹：异常类别 + 前若干帧的符号/偏移（去掉帧序号与绝对地址，跨启动稳定）。
public enum CrashFingerprint {
    public static let framesConsidered = 8

    public static func make(exceptionClass: String, stack: String) -> String {
        let frames = stack
            .split(separator: "\n", omittingEmptySubsequences: true)
            .map { normalize(String($0)) }
            .filter { !$0.isEmpty }
            .prefix(framesConsidered)
        return sha256Hex(([exceptionClass] + frames).joined(separator: "|"))
    }

    /// 去掉行首序号和 `0x...` 绝对地址（保留 `image+0xoffset` 形式的偏移）。
    static func normalize(_ line: String) -> String {
        var text = line.trimmingCharacters(in: .whitespaces)
        if let range = text.range(of: #"^\d+\s+"#, options: .regularExpression) {
            text.removeSubrange(range)
        }
        if let range = text.range(of: #"(?<![+\w])0x[0-9a-fA-F]+"#, options: .regularExpression) {
            text.replaceSubrange(range, with: "")
        }
        return text.trimmingCharacters(in: .whitespaces)
    }

    static func sha256Hex(_ text: String) -> String {
        #if canImport(CryptoKit)
        return SHA256.hash(data: Data(text.utf8)).map { String(format: "%02x", $0) }.joined()
        #else
        return String(text.hashValue, radix: 16)
        #endif
    }
}
