import SwiftUI
import PhotosUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#endif

extension ChatDetailView {
    /// 预览条下方的“原图发送（不压缩）”开关，显示原图总大小。
    var originalImageToggle: some View {
        Toggle(isOn: Binding(
            get: { sendOriginalImages },
            set: { setSendOriginalImages($0) }
        )) {
            Text(verbatim: RedCodeL10n.format("media_original_toggle", imageVariants.originalBytes(in: pendingFiles).formattedByteCount))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
        }
        .toggleStyle(SwitchToggleStyle(tint: theme.accent.accent))
        .accessibilityIdentifier("composer-send-original-toggle")
    }

    /// 切换原图 / 压缩版本。原图超过服务端 image 上限时拒绝切换并提示换更小的图片。
    func setSendOriginalImages(_ enabled: Bool) {
        guard enabled else {
            sendOriginalImages = false
            pendingFiles = imageVariants.resolve(pendingFiles, sendOriginal: false)
            return
        }
        guard let token = authController.session?.token else { return }
        Task {
            let policy = await controller.uploadPolicy(token: token)
            let maxBytes = policy.maxBytes(for: .image)
            let oversized = imageVariants.oversizedOriginals(in: pendingFiles, maxBytes: maxBytes)
            if let first = oversized.first {
                controller.setErrorMessage(RedCodeL10n.format(
                    "media_original_too_large", first.size.formattedByteCount, policy.maxSizeMB(for: .image)
                ))
                sendOriginalImages = false
                return
            }
            sendOriginalImages = true
            pendingFiles = imageVariants.resolve(pendingFiles, sendOriginal: true)
        }
    }

    /// 图片入口的统一出口（相册 / 剪贴板 / 文件）：默认后台压缩，保留原图供“原图发送”切换，失败回退原图。
    func addPickedImage(_ original: PreparedUploadFile) async {
        // 批量处理（多选 / 拖入多张）时外层已置位：由外层统一复位，避免处理到一半发送键就可用。
        let ownsPreparing = !isPreparingMedia
        isPreparingMedia = true
        defer { if ownsPreparing { isPreparingMedia = false } }
        let compressed = await ImageCompressor.compressInBackground(original)
        let cache = PickedAttachmentCache()
        let storedOriginal = (try? cache.adopt(original)) ?? original
        var storedCompressed = storedOriginal
        if compressed.localURL != original.localURL {
            storedCompressed = (try? cache.adopt(compressed)) ?? compressed
            imageVariants.register(original: storedOriginal, compressed: storedCompressed)
        }
        var chosen = storedCompressed
        if sendOriginalImages, storedCompressed.localURL != storedOriginal.localURL {
            chosen = storedOriginal
            if let token = authController.session?.token {
                let policy = await controller.uploadPolicy(token: token)
                if storedOriginal.size > policy.maxBytes(for: .image) {
                    chosen = storedCompressed
                    controller.setErrorMessage(RedCodeL10n.format(
                        "media_original_too_large", storedOriginal.size.formattedByteCount, policy.maxSizeMB(for: .image)
                    ))
                }
            }
        }
        pendingFiles.append(chosen)
    }

    #if canImport(UIKit)
    func handlePhotoPickerResults(_ results: [PHPickerResult]) async {
        await handleItemProviders(results.map(\.itemProvider), allowFiles: false)
    }

    /// 021 FR-030：拖入聊天区的内容（图片、视频走相册同一条路，其它文件进待发送文件）。
    func handleDroppedProviders(_ providers: [NSItemProvider]) async {
        await handleItemProviders(providers, allowFiles: true)
    }

    /// 相册选取与拖放共用：图片进图片待发区（可选原图）、视频与文件进待发送文件。
    private func handleItemProviders(_ providers: [NSItemProvider], allowFiles: Bool) async {
        guard !providers.isEmpty else {
            return
        }
        isPreparingMedia = true
        defer {
            isPreparingMedia = false
        }

        var unsupported = 0
        var failed = false
        for provider in providers {
            let suggestedName = provider.suggestedName?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
            guard let plan = V4DropPlan.plan(
                registeredTypes: provider.registeredTypeIdentifiers,
                allowFiles: allowFiles,
                hasFileName: !suggestedName.isEmpty
            ) else {
                unsupported += 1
                continue
            }
            do {
                // 文件表示直接落盘，不把大视频/原图整体读进内存。
                let url = try await Self.loadPickedFile(provider: provider, typeIdentifier: plan.typeIdentifier)
                let prepared: PreparedUploadFile
                switch plan.kind {
                case .image, .video:
                    let ext = url.pathExtension.isEmpty
                        ? (UTType(plan.typeIdentifier)?.preferredFilenameExtension ?? "bin")
                        : url.pathExtension
                    let isMovie = UTType(filenameExtension: ext)?.conforms(to: .movie) ?? (plan.kind == .video)
                    prepared = try MediaUploadPreparer.prepareFile(
                        at: url,
                        kind: isMovie ? .video : .image,
                        // 拖入的图片 / 视频文件保留原名（与“文件”导入一致）；相册选取沿用随机名。
                        fileName: allowFiles && !suggestedName.isEmpty
                            ? V4DropPlan.fileName(suggestedName, ext: ext)
                            : "photo-\(UUID().uuidString).\(ext)",
                        contentType: MimeTypeGuesser.mimeType(forExtension: ext)
                    )
                case .file:
                    // 拖入的普通文件保留原文件名，类型按扩展名识别（与“文件”导入一致）。
                    prepared = try MediaUploadPreparer.prepareFile(at: url)
                }
                if prepared.kind == .image {
                    await addPickedImage(prepared)
                } else {
                    pendingFiles.append((try? PickedAttachmentCache().adopt(prepared)) ?? prepared)
                }
            } catch {
                failed = true
                controller.setErrorMessage(RedCodeUserText.message(for: error))
            }
        }
        // 已有具体错误（读取失败、超限等）时不再用统一提示覆盖。
        // FR-030：拖入的条目里有不支持的类型（选中的文字、链接、文件夹等）时提示。
        if V4DropPlan.shouldWarnUnsupported(allowFiles: allowFiles, unsupportedCount: unsupported, hadSpecificError: failed) {
            controller.setErrorMessage(RedCodeL10n.string("v4_drop_unsupported"))
        }
    }

    private static func loadPickedFile(provider: NSItemProvider, typeIdentifier: String) async throws -> URL {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<URL, Error>) in
            provider.loadFileRepresentation(forTypeIdentifier: typeIdentifier) { url, error in
                guard let url else {
                    continuation.resume(throwing: error ?? RedCodeError.storage("Selected media is unavailable"))
                    return
                }
                // 系统给的临时文件在回调返回后失效，先复制到自己的临时目录。
                do {
                    let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
                    try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                    let copy = directory.appendingPathComponent(url.lastPathComponent)
                    try FileManager.default.copyItem(at: url, to: copy)
                    continuation.resume(returning: copy)
                } catch {
                    continuation.resume(throwing: error)
                }
            }
        }
    }
    #endif

    func handleFileImport(_ result: Result<[URL], Error>) {
        do {
            let urls = try result.get()
            var images: [PreparedUploadFile] = []
            for sourceURL in urls {
                let didStartAccessing = sourceURL.startAccessingSecurityScopedResource()
                defer {
                    if didStartAccessing {
                        sourceURL.stopAccessingSecurityScopedResource()
                    }
                }
                // 复制文件而不是 Data(contentsOf:)：大文件不会整体进入内存。
                let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                let tempURL = directory.appendingPathComponent(sourceURL.lastPathComponent)
                try FileManager.default.copyItem(at: sourceURL, to: tempURL)
                let prepared = try MediaUploadPreparer.prepareFile(at: tempURL)
                if prepared.kind == .image {
                    images.append(prepared)
                } else {
                    pendingFiles.append((try? PickedAttachmentCache().adopt(prepared)) ?? prepared)
                }
            }
            if !images.isEmpty {
                Task {
                    for image in images { await addPickedImage(image) }
                }
            }
        } catch {
            controller.setErrorMessage(RedCodeUserText.message(for: error))
        }
    }
}

#if DEBUG
extension ChatDetailView {
    /// 仅 Debug：模拟器自动化验收时，通过环境变量 `REDCODE_UITEST_ATTACH`（逗号分隔的本机文件路径）
    /// 直接把文件放进待发送区，走与“文件/相册”相同的 prepare → 压缩 → 缓存流程；Release 构建不含此入口。
    func applyUITestAttachments() async {
        guard let list = ProcessInfo.processInfo.environment["REDCODE_UITEST_ATTACH"], pendingFiles.isEmpty else { return }
        for path in list.split(separator: ",").map(String.init) {
            do {
                let source = URL(fileURLWithPath: path)
                let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
                let copy = directory.appendingPathComponent(source.lastPathComponent)
                try FileManager.default.copyItem(at: source, to: copy)
                let prepared = try MediaUploadPreparer.prepareFile(at: copy)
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
}
#endif
