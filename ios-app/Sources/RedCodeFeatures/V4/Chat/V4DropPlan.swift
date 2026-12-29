import Foundation
import UniformTypeIdentifiers

/// 021 FR-030：拖入 / 选取的条目按哪种类型读取（纯逻辑，便于单测）。
/// 视频优先于图片（Live Photo、GIF 预览等常同时带两种表示时按视频 / 图片原样发送）；
/// 普通文件只在拖放时接受，取第一个“数据”类表示；没有文件名的条目（选中的一段文字、链接、网页归档 / 富文本）不当文件，
/// 有文件名的文本文件（.txt、.csv 等）照常当文件。
public struct V4DropPlan: Equatable, Sendable {
    public enum Kind: Equatable, Sendable { case image, video, file }

    public let typeIdentifier: String
    public let kind: Kind

    public static func plan(registeredTypes: [String], allowFiles: Bool, hasFileName: Bool = false) -> V4DropPlan? {
        let types = registeredTypes.compactMap(UTType.init)
        if let movie = types.first(where: { $0.conforms(to: .movie) }) {
            return V4DropPlan(typeIdentifier: movie.identifier, kind: .video)
        }
        if let image = types.first(where: { $0.conforms(to: .image) }) {
            return V4DropPlan(typeIdentifier: image.identifier, kind: .image)
        }
        guard allowFiles else { return nil }
        // 条目带任何链接表示（Safari 拖出的链接常同时带纯文本、并以网页标题作名字）就不当文件。
        guard !types.contains(where: { $0.conforms(to: .url) && !$0.conforms(to: .fileURL) }) else { return nil }
        let file = types.first { type in
            type.conforms(to: .data) && (hasFileName || !isSnippetType(type))
        }
        return file.map { V4DropPlan(typeIdentifier: $0.identifier, kind: .file) }
    }

    /// 是否给“不支持的类型”提示：只对拖放（allowFiles）、确有不支持条目、且没有更具体的错误（读取失败 / 超限）时提示。
    public static func shouldWarnUnsupported(allowFiles: Bool, unsupportedCount: Int, hadSpecificError: Bool) -> Bool {
        allowFiles && unsupportedCount > 0 && !hadSpecificError
    }

    /// 拖入图片 / 视频的文件名：原名已带同一扩展名时不重复追加；
    /// 原扩展名是另一种图片 / 视频格式（如系统转码 HEIC→JPEG）时替换。
    public static func fileName(_ name: String, ext: String) -> String {
        let original = (name as NSString).pathExtension
        if original.lowercased() == ext.lowercased() { return name }
        // 同一格式的别名扩展（jpg / jpeg、tif / tiff）保留原名。
        if let a = UTType(filenameExtension: original), let b = UTType(filenameExtension: ext), a == b { return name }
        if let type = UTType(filenameExtension: original), type.conforms(to: .image) || type.conforms(to: .movie) {
            return "\((name as NSString).deletingPathExtension).\(ext)"
        }
        return "\(name).\(ext)"
    }

    /// 没有文件名时视为“选中内容”的类型：文字、链接，以及浏览器 / 编辑器拖选文字附带的网页归档、富文本。
    private static func isSnippetType(_ type: UTType) -> Bool {
        [.text, .url, .webArchive, .rtfd, .flatRTFD].contains { type.conforms(to: $0) }
    }
}

#if canImport(SwiftUI)
import SwiftUI
import RedCodeNetworking

/// 拖到聊天区上方时的提示：虚线框 + “松开以添加附件”。
struct V4DropHint: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            theme.colors.bg.opacity(0.85)
            VStack(spacing: 10) {
                V4Icon("clip", points: 36)
                    .foregroundStyle(theme.accent.accent)
                Text(RedCodeL10n.string("v4_drop_to_attach"))
                    .font(theme.font(.md, weight: .medium))
                    .foregroundColor(theme.colors.text)
            }
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .strokeBorder(theme.accent.accent, style: StrokeStyle(lineWidth: 2, dash: [8, 6]))
                .padding(12)
        }
        .allowsHitTesting(false)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("chat-drop-hint")
    }
}
#endif
