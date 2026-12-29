import SwiftUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import AVFoundation
import UIKit
#endif

// 011 T048：聊天附件“拍照或录像”（原型 `attachSheet` 的 `att-cam`）。系统相机拍完后与相册选图走同一条
// prepare → 压缩 → 待发送区流程；相机权限沿用 Info.plist 现有 `NSCameraUsageDescription`（录像另用麦克风说明）。

/// 点“拍照或录像”时该做什么（纯逻辑，便于单测）。
enum ChatCameraEntry: Equatable {
    /// 直接打开系统相机。
    case present
    /// 尚未授权：先请求相机权限，允许后再打开。
    case requestAccess
    /// 已拒绝 / 受限：弹 v4 权限引导（去系统设置）。
    case showSettingsGuide
    /// 设备没有可用相机（如模拟器）：提示不可用。
    case unavailable

    static func decide(cameraAvailable: Bool, authorization: V4PermissionState) -> ChatCameraEntry {
        guard cameraAvailable else { return .unavailable }
        switch authorization {
        case .authorized: return .present
        case .notDetermined: return .requestAccess
        case .denied: return .showSettingsGuide
        }
    }
}

/// 相机拍摄的临时目录清理（审查 L9）：拍到的原图 / 视频进待发送区时已复制进附件缓存，
/// 临时目录里的那份不再被引用就立即删除，私密照片不留在 tmp 等系统回收。
enum CameraCaptureCleanup {
    /// `captureURL` 所在目录没有被任何待发送附件引用时删除，返回是否删除。
    @discardableResult
    static func removeIfUnreferenced(captureURL: URL, referencedURLs: [URL], fileManager: FileManager = .default) -> Bool {
        let directory = captureURL.deletingLastPathComponent().standardizedFileURL
        let prefix = directory.path.hasSuffix("/") ? directory.path : directory.path + "/"
        guard !referencedURLs.contains(where: { $0.standardizedFileURL.path.hasPrefix(prefix) }) else { return false }
        do {
            try fileManager.removeItem(at: directory)
            return true
        } catch {
            return false
        }
    }
}

#if canImport(UIKit)
extension ChatDetailView {
    /// 附件面板“拍照或录像”。
    func openCamera() {
        closeAttachSheet()
        let available = UIImagePickerController.isSourceTypeAvailable(.camera)
        let state = V4PermissionState(systemAuthorizationRawValue: AVCaptureDevice.authorizationStatus(for: .video).rawValue)
        let entry = ChatCameraEntry.decide(cameraAvailable: available, authorization: state)
        AppLog.info("chat", "camera entry \(entry) available=\(available)")
        switch entry {
        case .present:
            isCameraPresented = true
        case .requestAccess:
            AVCaptureDevice.requestAccess(for: .video) { granted in
                Task { @MainActor in
                    if granted { isCameraPresented = true } else { isCameraGuidePresented = true }
                }
            }
        case .showSettingsGuide:
            isCameraGuidePresented = true
        case .unavailable:
            toastMessage = RedCodeL10n.string("v4_attach_camera_unavailable")
        }
    }

    /// 拍摄结果进入待发送区：照片按“原图”开关压缩，视频直接作为视频附件。
    func handleCameraCapture(_ capture: ChatCameraCapture) async {
        isPreparingMedia = true
        defer {
            isPreparingMedia = false
            // 已复制进附件缓存（或失败）后删掉相机临时目录；缓存复制失败而仍引用临时文件时保留。
            CameraCaptureCleanup.removeIfUnreferenced(captureURL: capture.url, referencedURLs: pendingFiles.map(\.localURL))
        }
        do {
            let ext = capture.url.pathExtension.isEmpty ? (capture.isMovie ? "mov" : "jpg") : capture.url.pathExtension
            let prepared = try MediaUploadPreparer.prepareFile(
                at: capture.url,
                kind: capture.isMovie ? .video : .image,
                fileName: "\(capture.isMovie ? "video" : "photo")-\(UUID().uuidString).\(ext)",
                contentType: MimeTypeGuesser.mimeType(forExtension: ext)
            )
            if prepared.kind == .image {
                await addPickedImage(prepared)
            } else {
                pendingFiles.append((try? PickedAttachmentCache().adopt(prepared)) ?? prepared)
            }
        } catch {
            controller.setErrorMessage(RedCodeUserText.message(for: error))
        }
    }
}

/// 系统相机拍到的文件（已写入临时目录）。
struct ChatCameraCapture: Equatable {
    let url: URL
    let isMovie: Bool
}

/// 系统相机（拍照 + 录像）：照片存为 JPEG，视频复制出系统临时文件后交给调用方。
/// JPEG 编码（约 12MP）在后台队列进行，不卡主线程；保存失败走 `onFailure`（页面给出提示），不再当作取消（审查 L9）。
struct CameraCaptureView: UIViewControllerRepresentable {
    let onCapture: (ChatCameraCapture) -> Void
    let onCancel: () -> Void
    var onFailure: () -> Void = {}

    func makeUIViewController(context: Context) -> UIImagePickerController {
        let picker = UIImagePickerController()
        picker.sourceType = .camera
        picker.mediaTypes = [UTType.image.identifier, UTType.movie.identifier]
        picker.videoQuality = .typeHigh
        picker.delegate = context.coordinator
        return picker
    }

    func updateUIViewController(_ uiViewController: UIImagePickerController, context: Context) {
        context.coordinator.parent = self
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    final class Coordinator: NSObject, UIImagePickerControllerDelegate, UINavigationControllerDelegate {
        var parent: CameraCaptureView

        init(_ parent: CameraCaptureView) { self.parent = parent }

        func imagePickerController(_ picker: UIImagePickerController, didFinishPickingMediaWithInfo info: [UIImagePickerController.InfoKey: Any]) {
            let movie = info[.mediaURL] as? URL
            let image = UncheckedSendable(value: info[.originalImage] as? UIImage)
            let callbacks = UncheckedSendable(value: parent)
            // 视频临时文件在代理返回后随时可能被系统回收，须先同步拷贝出目标目录再交回主线程。
            let copiedMovie = movie.flatMap { Self.copyMovie($0) }
            if movie != nil, copiedMovie == nil {
                callbacks.value.onFailure()
                return
            }
            if let copiedMovie {
                callbacks.value.onCapture(copiedMovie)
                return
            }
            DispatchQueue.global(qos: .userInitiated).async {
                let capture = Self.capture(movie: nil, image: image.value)
                DispatchQueue.main.async {
                    if let capture {
                        callbacks.value.onCapture(capture)
                    } else {
                        callbacks.value.onFailure()
                    }
                }
            }
        }

        func imagePickerControllerDidCancel(_ picker: UIImagePickerController) {
            parent.onCancel()
        }

        nonisolated private static func copyMovie(_ movie: URL) -> ChatCameraCapture? {
            let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
            do {
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                let target = directory.appendingPathComponent("video.\(movie.pathExtension.isEmpty ? "mov" : movie.pathExtension)")
                try FileManager.default.copyItem(at: movie, to: target)
                return ChatCameraCapture(url: target, isMovie: true)
            } catch {
                try? FileManager.default.removeItem(at: directory)
                return nil
            }
        }

        nonisolated private static func capture(movie: URL?, image: UIImage?) -> ChatCameraCapture? {
            let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
            do {
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                if let movie {
                    let target = directory.appendingPathComponent("video.\(movie.pathExtension.isEmpty ? "mov" : movie.pathExtension)")
                    try FileManager.default.copyItem(at: movie, to: target)
                    return ChatCameraCapture(url: target, isMovie: true)
                }
                if let image, let data = image.jpegData(compressionQuality: 0.92) {
                    let target = directory.appendingPathComponent("photo.jpg")
                    try data.write(to: target, options: .atomic)
                    return ChatCameraCapture(url: target, isMovie: false)
                }
            } catch {
                AppLog.error("chat", "camera capture save failed: \(error.localizedDescription)")
            }
            try? FileManager.default.removeItem(at: directory)
            return nil
        }
    }
}

/// 相机回调里的 UIImage 只读传到后台编码（UIImage 不可变，跨线程只读安全）；回调只在主线程调用。
private struct UncheckedSendable<Value>: @unchecked Sendable {
    let value: Value
}
#endif
