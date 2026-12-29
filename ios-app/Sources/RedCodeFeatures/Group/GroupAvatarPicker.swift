import SwiftUI
import CoreGraphics

/// 群头像缩放尺寸计算（平台无关，便于单测）。
enum GroupAvatarSizing {
    static func scaledSize(_ size: CGSize, maxDimension: CGFloat) -> CGSize {
        let longest = max(size.width, size.height)
        guard longest > maxDimension, longest > 0 else { return size }
        let ratio = maxDimension / longest
        return CGSize(width: (size.width * ratio).rounded(), height: (size.height * ratio).rounded())
    }
}

#if canImport(UIKit)
import UIKit
import PhotosUI

/// 群头像选图（PHPicker，仅图片，单选）。结果压成最长边 1024 的 JPEG；取消或失败回调 nil。
/// 系统选择器无法在无设备环境下验证，压缩逻辑拆在 `GroupAvatarImageEncoder` 里单测。
struct GroupAvatarPicker: UIViewControllerRepresentable {
    let onPicked: (Data?) -> Void

    func makeUIViewController(context: Context) -> PHPickerViewController {
        var configuration = PHPickerConfiguration()
        configuration.selectionLimit = 1
        configuration.filter = .images
        let controller = PHPickerViewController(configuration: configuration)
        controller.delegate = context.coordinator
        return controller
    }

    func updateUIViewController(_ uiViewController: PHPickerViewController, context: Context) {
        context.coordinator.onPicked = onPicked
    }

    func makeCoordinator() -> Coordinator { Coordinator(onPicked: onPicked) }

    final class Coordinator: NSObject, PHPickerViewControllerDelegate {
        var onPicked: (Data?) -> Void

        init(onPicked: @escaping (Data?) -> Void) {
            self.onPicked = onPicked
        }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            guard let provider = results.first?.itemProvider, provider.canLoadObject(ofClass: UIImage.self) else {
                DispatchQueue.main.async { self.onPicked(nil) }
                return
            }
            provider.loadObject(ofClass: UIImage.self) { object, _ in
                let data = (object as? UIImage).flatMap { GroupAvatarImageEncoder.jpegData(from: $0) }
                DispatchQueue.main.async { self.onPicked(data) }
            }
        }
    }
}

enum GroupAvatarImageEncoder {
    static let maxDimension: CGFloat = 1024

    /// 等比缩小到最长边不超过 `maxDimension`，再以 0.85 质量编码 JPEG。
    static func jpegData(from image: UIImage, maxDimension: CGFloat = GroupAvatarImageEncoder.maxDimension) -> Data? {
        let target = GroupAvatarSizing.scaledSize(image.size, maxDimension: maxDimension)
        guard target.width > 0, target.height > 0 else { return nil }
        if target == image.size { return image.jpegData(compressionQuality: 0.85) }
        let format = UIGraphicsImageRendererFormat.default()
        format.scale = 1
        let renderer = UIGraphicsImageRenderer(size: target, format: format)
        return renderer.jpegData(withCompressionQuality: 0.85) { _ in
            image.draw(in: CGRect(origin: .zero, size: target))
        }
    }

}
#endif
