import SwiftUI
import AVKit
import PhotosUI
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

#if canImport(UIKit)
func platformImage(from url: URL) -> Image? {
    guard let image = UIImage(contentsOfFile: url.path) else {
        return nil
    }
    return Image(uiImage: image)
}
#elseif canImport(AppKit)
func platformImage(from url: URL) -> Image? {
    guard let image = NSImage(contentsOf: url) else {
        return nil
    }
    return Image(nsImage: image)
}
#else
func platformImage(from url: URL) -> Image? {
    nil
}
#endif

extension PreparedUploadKind {
    var systemImageName: String {
        switch self {
        case .image:
            "photo"
        case .video:
            "video"
        case .audio:
            "waveform"
        case .file:
            "doc"
        }
    }
}

extension ChatMessageType {
    var attachmentSystemImageName: String {
        switch self {
        case .image:
            "photo"
        case .video:
            "play.rectangle"
        case .audio:
            "waveform.circle"
        case .file:
            "doc"
        case .mixed:
            "paperclip"
        case .system:
            "info.circle"
        case .text:
            "text.bubble"
        case .unknown:
            "questionmark.square.dashed"
        }
    }

    var attachmentFallbackName: String {
        switch self {
        case .image:
            RedCodeL10n.string("chat_type_image")
        case .video:
            RedCodeL10n.string("chat_type_video")
        case .audio:
            RedCodeL10n.string("chat_type_audio")
        case .file:
            RedCodeL10n.string("chat_type_file")
        case .mixed:
            RedCodeL10n.string("chat_type_attachment")
        case .system:
            RedCodeL10n.string("chat_type_system")
        case .text:
            RedCodeL10n.string("chat_type_text")
        case .unknown:
            UnsupportedMessageText.placeholder
        }
    }
}

extension EmojiItem {
    var preparedUploadFileName: String {
        let fallbackName = name?.nilIfEmpty ?? id
        let sanitizedBase = String(fallbackName
            .map { character in
                character.isLetter || character.isNumber || character == "-" || character == "_" ? character : "-"
            })
        let ext = preferredImageExtension
        return sanitizedBase.hasSuffix(".\(ext)") ? sanitizedBase : "\(sanitizedBase).\(ext)"
    }

    var preferredImageContentType: String {
        UTType(filenameExtension: preferredImageExtension)?.preferredMIMEType ?? "image/png"
    }

    private var preferredImageExtension: String {
        let objectKeyExtension = imageObjectKey
            .flatMap { URL(fileURLWithPath: $0).pathExtension.nilIfEmpty }
        let imageURLExtension = URL(string: imageURL)?.pathExtension.nilIfEmpty
            ?? URL(fileURLWithPath: imageURL).pathExtension.nilIfEmpty
        return objectKeyExtension ?? imageURLExtension ?? "png"
    }
}

extension Int64 {
    var formattedByteCount: String {
        // 不用 ByteCountFormatter：它跟随系统语言（“字节”），与 App 内语言不一致；B/KB/MB/GB 各语言通用。
        let value = Double(Swift.max(self, 0))
        if value < 1_000 { return "\(Swift.max(self, 0)) B" }
        let units = ["KB", "MB", "GB", "TB"]
        var scaled = value / 1_000
        var index = 0
        while scaled >= 1_000, index < units.count - 1 { scaled /= 1_000; index += 1 }
        let text = scaled >= 100 ? String(format: "%.0f", scaled) : String(format: "%.1f", scaled)
        return "\(text) \(units[index])"
    }
}

private extension String {
    var nilIfEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}
