import Combine
import Foundation

#if canImport(Photos)
import Photos
#endif

public enum PhotoSaveError: LocalizedError, Equatable, Sendable {
    case permissionDenied
    case failed(String)

    public var errorDescription: String? {
        switch self {
        case .permissionDenied: RedCodeL10n.string("media_save_permission_denied")
        case .failed: RedCodeL10n.string("media_save_failed")
        }
    }
}

/// 保存到系统相册的抽象，便于单测权限拒绝与失败映射。
public protocol PhotoLibrarySaving: Sendable {
    func save(fileURL: URL, kind: MediaPreviewItem.Kind) async throws
}

/// 仅需“添加到相册”权限（NSPhotoLibraryAddUsageDescription，已在 Info.plist）。
public struct PhotoLibrarySaver: PhotoLibrarySaving {
    public init() {}

    public func save(fileURL: URL, kind: MediaPreviewItem.Kind) async throws {
        #if canImport(Photos)
        let status = await withCheckedContinuation { (continuation: CheckedContinuation<PHAuthorizationStatus, Never>) in
            PHPhotoLibrary.requestAuthorization(for: .addOnly) { continuation.resume(returning: $0) }
        }
        guard status == .authorized || status == .limited else { throw PhotoSaveError.permissionDenied }
        do {
            try await PHPhotoLibrary.shared().performChanges {
                switch kind {
                case .image:
                    PHAssetChangeRequest.creationRequestForAssetFromImage(atFileURL: fileURL)
                case .video:
                    PHAssetChangeRequest.creationRequestForAssetFromVideo(atFileURL: fileURL)
                }
            }
        } catch {
            throw PhotoSaveError.failed(RedCodeUserText.message(for: error))
        }
        #else
        throw PhotoSaveError.failed("Photos is unavailable")
        #endif
    }
}

/// 保存动作的状态机（按钮防重复点击、结果文案）。
@MainActor
public final class MediaSaveAction: ObservableObject {
    @Published public private(set) var isSaving = false
    /// 相册权限被拒：显示 v4 权限引导页（011 T031），不再只给轻提示。
    @Published public var permissionGuideVisible = false

    private let saver: any PhotoLibrarySaving

    public init(saver: any PhotoLibrarySaving = PhotoLibrarySaver()) {
        self.saver = saver
    }

    /// 返回提示文案（成功或失败）；保存中重复调用返回 nil；权限被拒时返回 nil 并打开权限引导。
    public func save(fileURL: URL, kind: MediaPreviewItem.Kind) async -> String? {
        guard !isSaving else { return nil }
        isSaving = true
        defer { isSaving = false }
        do {
            try await saver.save(fileURL: fileURL, kind: kind)
            return RedCodeL10n.string("media_saved_to_photos")
        } catch PhotoSaveError.permissionDenied {
            permissionGuideVisible = true
            return nil
        } catch {
            return RedCodeUserText.message(for: error)
        }
    }
}
