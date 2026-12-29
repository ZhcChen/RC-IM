import CoreGraphics
import CoreImage
import Foundation

/// 二维码图像编解码（CoreImage），对照 Android `QrCodeBitmapGenerator` / `QrCodeDecoder.decode(bitmap)`。
public enum QrImageCodec {
    /// 生成黑白二维码，四周留 `marginModules` 个模块的白边，最近邻放大到不小于 `sizePx` 的整数倍。
    public static func makeQRCode(payload: String, sizePx: Int, marginModules: Int = 2) -> CGImage? {
        guard !payload.isEmpty, sizePx > 0,
              let data = payload.data(using: .utf8),
              let filter = CIFilter(name: "CIQRCodeGenerator")
        else { return nil }
        filter.setValue(data, forKey: "inputMessage")
        filter.setValue("M", forKey: "inputCorrectionLevel")
        guard let output = filter.outputImage else { return nil }

        let context = CIContext(options: [.useSoftwareRenderer: true])
        let extent = output.extent.integral
        guard extent.width > 0, let module = context.createCGImage(output, from: extent) else { return nil }

        let moduleCount = Int(extent.width)
        let totalModules = moduleCount + marginModules * 2
        let scale = max(1, Int((Double(sizePx) / Double(totalModules)).rounded(.up)))
        let side = totalModules * scale
        guard let bitmap = CGContext(
            data: nil,
            width: side,
            height: side,
            bitsPerComponent: 8,
            bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue
        ) else { return nil }
        bitmap.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1))
        bitmap.fill(CGRect(x: 0, y: 0, width: side, height: side))
        bitmap.interpolationQuality = .none
        bitmap.draw(
            module,
            in: CGRect(x: marginModules * scale, y: marginModules * scale, width: moduleCount * scale, height: moduleCount * scale)
        )
        return bitmap.makeImage()
    }

    /// 从图片识别二维码文本；识别不到返回 nil。
    public static func decode(_ image: CGImage) -> String? {
        guard image.width > 0, image.height > 0 else { return nil }
        let detector = CIDetector(
            ofType: CIDetectorTypeQRCode,
            context: nil,
            options: [CIDetectorAccuracy: CIDetectorAccuracyHigh]
        )
        let features = detector?.features(in: CIImage(cgImage: image)) ?? []
        for case let feature as CIQRCodeFeature in features {
            if let message = feature.messageString, !message.isEmpty { return message }
        }
        return nil
    }
}
