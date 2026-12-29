import Foundation
import RedCodeNetworking

/// 上传错误本地化映射：统一输出用户可读文案，不把 `timeout` / `NSURLErrorDomain` 等原文展示出来。
public enum UploadErrorMapper {
    /// 用户主动取消或任务被取消（不应弹错误）。
    public static func isCancellation(_ error: Error) -> Bool {
        if error is CancellationError { return true }
        if let failure = error as? NetworkFailure { return failure.kind == .cancelled }
        if let urlError = error as? URLError { return urlError.code == .cancelled }
        return false
    }

    /// 面向用户的失败文案。
    public static func message(for error: Error) -> String {
        if isCancellation(error) { return RedCodeL10n.string("media_upload_cancelled") }
        if let preflight = error as? UploadPolicyViolationError { return RedCodeUserText.message(for: preflight.violation) }
        // 服务端 400/42201 的大小、类型校验文案（含数字/MIME 模板）优先本地化，带上限数字。
        if let failure = error as? NetworkFailure,
           let localized = RedCodeUserText.localizedUploadValidation(failure.message) { return localized }
        if let failure = error as? NetworkFailure { return message(for: failure) }
        if let urlError = error as? URLError {
            switch urlError.code {
            case .timedOut:
                return RedCodeL10n.string("media_upload_timeout")
            case .notConnectedToInternet, .networkConnectionLost, .cannotFindHost, .cannotConnectToHost, .dnsLookupFailed:
                return RedCodeL10n.string("network_unstable")
            default:
                return RedCodeL10n.string("media_upload_failed")
            }
        }
        let text = RedCodeUserText.message(for: error)
        return looksRaw(text) ? RedCodeL10n.string("media_upload_failed") : RedCodeUserText.sanitize(text, fallbackKey: "media_upload_failed")
    }

    private static func message(for failure: NetworkFailure) -> String {
        switch failure.kind {
        case .timeout:
            return RedCodeL10n.string("media_upload_timeout")
        case .offline:
            return RedCodeL10n.string("network_unstable")
        case .cancelled:
            return RedCodeL10n.string("media_upload_cancelled")
        case .unauthorized:
            return RedCodeL10n.string("media_upload_unauthorized")
        case .forbidden:
            return RedCodeL10n.string("media_upload_forbidden")
        case .server:
            return RedCodeL10n.string("media_upload_server")
        case .notFound, .decoding, .invalidResponse, .upgradeRequired, .unknown:
            if failure.statusCode == 413 { return RedCodeL10n.string("media_upload_too_large") }
            return looksRaw(failure.message) ? RedCodeL10n.string("media_upload_failed") : RedCodeUserText.sanitize(failure.message, fallbackKey: "media_upload_failed")
        }
    }

    /// 系统/传输层原文（英文、含 domain/code）不直接展示。
    static func looksRaw(_ text: String) -> Bool {
        let lowered = text.lowercased()
        if lowered.isEmpty { return true }
        return ["timeout", "timed out", "nsurlerror", "error domain", "urlsession", "stalled", "cancelled"]
            .contains { lowered.contains($0) }
    }
}

/// 多文件上传的整体进度快照（当前第几个、总数、该文件进度）。
public struct UploadProgressSnapshot: Equatable, Sendable {
    public let fileIndex: Int
    public let fileCount: Int
    public let current: UploadProgress

    public init(fileIndex: Int, fileCount: Int, current: UploadProgress) {
        self.fileIndex = max(0, fileIndex)
        self.fileCount = max(1, fileCount)
        self.current = current
    }

    /// 0...1：已完成文件数 + 当前文件进度，再除以总数。
    public var overallFraction: Double {
        min(1, (Double(min(fileIndex, fileCount - 1)) + current.fraction) / Double(fileCount))
    }

    public var percent: Int { Int((overallFraction * 100).rounded(.down)) }
}

/// 一次上传尝试的展示状态（气泡/输入区用）。
public enum UploadAttemptState: Equatable, Sendable {
    case idle
    case uploading(UploadProgressSnapshot)
    case failed(message: String)
    case cancelled

    public var isUploading: Bool {
        if case .uploading = self { return true }
        return false
    }

    /// 失败或已取消均可重试。
    public var canRetry: Bool {
        switch self {
        case .failed, .cancelled: true
        case .idle, .uploading: false
        }
    }

    public static func from(error: Error) -> UploadAttemptState {
        UploadErrorMapper.isCancellation(error) ? .cancelled : .failed(message: UploadErrorMapper.message(for: error))
    }
}
