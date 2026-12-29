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

/// 输入区上方的待发送附件条：缩略图/图标 + 名称 + 大小 + 移除（v3 浅灰胶囊）。
struct PendingAttachmentStrip: View {
    @Environment(\.v4Theme) private var theme
    let files: [PreparedUploadFile]
    let onRemove: (PreparedUploadFile) -> Void

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                ForEach(files, id: \.localURL) { file in
                    HStack(spacing: 6) {
                        thumbnail(for: file)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(verbatim: file.fileName)
                                .font(theme.font(.xs, weight: .semibold))
                                .foregroundColor(theme.colors.text)
                                .lineLimit(1)
                            Text(verbatim: file.size.formattedByteCount)
                                .font(theme.font(.sm))
                                .foregroundColor(theme.colors.textSecondary)
                        }
                        Button {
                            onRemove(file)
                        } label: {
                            Image(systemName: "xmark.circle.fill")
                                .foregroundColor(theme.colors.textSecondary)
                                .frame(width: 32, height: 32)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel(Text(verbatim: RedCodeL10n.string("media_remove_attachment")))
                    }
                    .padding(.leading, 8)
                    .padding(.vertical, 6)
                    .background(theme.surfaces.field, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
                }
            }
        }
    }

    @ViewBuilder private func thumbnail(for file: PreparedUploadFile) -> some View {
        if file.kind == .image, let image = platformImage(from: file.localURL) {
            image.resizable().scaledToFill().frame(width: 36, height: 36)
                .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
        } else {
            Image(systemName: file.kind.systemImageName)
                .foregroundColor(theme.accent.accent)
                .frame(width: 36, height: 36)
        }
    }
}
