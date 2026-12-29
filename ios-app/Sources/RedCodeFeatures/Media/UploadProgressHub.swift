import Foundation
import RedCodeNetworking

/// 单条消息的上传进度（气泡里的进度子视图只观察它，不会触发整个消息列表重绘）。
@MainActor
public final class MessageUploadProgress: ObservableObject {
    public enum Phase: Equatable, Sendable {
        /// 已入队，等待前面的附件消息上传完成。
        case queued
        case uploading
        case finished
    }

    @Published public private(set) var phase: Phase = .queued
    /// 当前正在上传的附件序号（多附件消息按序上传）。
    @Published public private(set) var fileIndex = 0
    @Published public private(set) var fileCount = 1
    @Published public private(set) var current = UploadProgress(sent: 0, total: 0)

    public nonisolated init() {}

    func begin(fileCount: Int) {
        self.fileCount = max(1, fileCount)
        fileIndex = 0
        current = UploadProgress(sent: 0, total: 0)
        phase = .uploading
    }

    func update(fileIndex: Int, fileCount: Int, progress: UploadProgress) {
        guard phase != .finished else { return }
        if phase != .uploading { phase = .uploading }
        self.fileCount = max(1, fileCount)
        // 同一附件内进度只增不减（重试回到 0 不让条回退）。
        if fileIndex == self.fileIndex, progress.sent < current.sent, progress.total == current.total { return }
        self.fileIndex = fileIndex
        current = progress
    }

    func finish() {
        phase = .finished
    }

    func resetToQueued() {
        phase = .queued
        fileIndex = 0
        current = UploadProgress(sent: 0, total: 0)
    }

    /// 某个附件序号在当前进度下的展示状态。
    public func state(forPart index: Int) -> PartUploadState {
        switch phase {
        case .finished: return .done
        case .queued: return .waiting
        case .uploading:
            if index < fileIndex { return .done }
            if index > fileIndex { return .waiting }
            return .uploading(current)
        }
    }
}

public enum PartUploadState: Equatable, Sendable {
    case waiting
    case uploading(UploadProgress)
    case done
}

/// 每条上传中消息一个进度对象。Hub 本身不是 ObservableObject：只有对应气泡里的进度视图会随进度重绘。
@MainActor
public final class UploadProgressHub {
    private var items: [String: MessageUploadProgress] = [:]

    public init() {}

    public func progress(for messageID: String) -> MessageUploadProgress? {
        items[messageID]
    }

    @discardableResult
    func enqueue(_ messageID: String) -> MessageUploadProgress {
        if let existing = items[messageID] {
            existing.resetToQueued()
            return existing
        }
        let item = MessageUploadProgress()
        items[messageID] = item
        return item
    }

    func remove(_ messageID: String) {
        items[messageID]?.finish()
        items[messageID] = nil
    }
}

/// 上传文案：已传/总大小。
public enum UploadProgressText {
    public static func percent(_ progress: UploadProgress) -> Int {
        Int((progress.fraction * 100).rounded(.down))
    }
}
