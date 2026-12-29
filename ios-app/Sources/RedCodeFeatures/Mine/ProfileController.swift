import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
import ImageIO
import CoreGraphics

// 个人资料：昵称保存 + 头像 选择 -> 裁剪 -> direct-upload -> PUT -> commit -> 刷新用户。
// 对照 Android `ProfileViewModel` / `ProfileScreen`（裁剪规则：EXIF 方向校正、居中正方形、长边 <= 1024、JPEG 90）。

public enum AvatarProcessingError: Error, Equatable, Sendable {
    case empty
    case tooLarge
    case unreadable
}

/// 把选中的原图数据变成可上传的头像 JPEG；抽象出来便于测试。
public protocol AvatarImageProcessing: Sendable {
    func prepareAvatar(from data: Data) throws -> Data
}

public struct DefaultAvatarImageProcessor: AvatarImageProcessing {
    public static let maxSourceBytes = 5 * 1024 * 1024
    public static let maxSourcePixels = 2048
    public static let outputEdge = 1024
    public static let jpegQuality = 0.9

    public init() {}

    public func prepareAvatar(from data: Data) throws -> Data {
        guard !data.isEmpty else { throw AvatarProcessingError.empty }
        guard data.count <= Self.maxSourceBytes else { throw AvatarProcessingError.tooLarge }
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else {
            throw AvatarProcessingError.unreadable
        }
        // 缩略图 API 同时应用 EXIF 方向并限制解码尺寸。
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: Self.maxSourcePixels,
        ]
        guard let decoded = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary) else {
            throw AvatarProcessingError.unreadable
        }
        let edge = min(decoded.width, decoded.height)
        guard edge > 0 else { throw AvatarProcessingError.unreadable }
        let cropRect = CGRect(
            x: (decoded.width - edge) / 2,
            y: (decoded.height - edge) / 2,
            width: edge,
            height: edge
        )
        guard let cropped = decoded.cropping(to: cropRect) else { throw AvatarProcessingError.unreadable }
        let target = min(edge, Self.outputEdge)
        let finalImage = try Self.scaled(cropped, to: target)
        return try Self.encodeJPEG(finalImage)
    }

    private static func scaled(_ image: CGImage, to edge: Int) throws -> CGImage {
        if image.width == edge, image.height == edge { return image }
        guard let context = CGContext(
            data: nil,
            width: edge,
            height: edge,
            bitsPerComponent: 8,
            bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue
        ) else {
            throw AvatarProcessingError.unreadable
        }
        context.interpolationQuality = .high
        context.draw(image, in: CGRect(x: 0, y: 0, width: edge, height: edge))
        guard let output = context.makeImage() else { throw AvatarProcessingError.unreadable }
        return output
    }

    private static func encodeJPEG(_ image: CGImage) throws -> Data {
        let output = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(output, "public.jpeg" as CFString, 1, nil) else {
            throw AvatarProcessingError.unreadable
        }
        CGImageDestinationAddImage(
            destination,
            image,
            [kCGImageDestinationLossyCompressionQuality: jpegQuality] as CFDictionary
        )
        guard CGImageDestinationFinalize(destination) else { throw AvatarProcessingError.unreadable }
        return output as Data
    }
}

@MainActor
public final class ProfileController: ObservableObject {
    @Published public var nickname: String
    @Published public private(set) var pendingAvatar: Data?
    @Published public private(set) var isReadingAvatar = false
    @Published public private(set) var isSaving = false
    @Published public private(set) var isUploadingAvatar = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var savedMessage: String?

    public static let maxNicknameLength = 50

    private let authController: AuthController
    private let mediaAPI: any MediaAPIService
    private let processor: any AvatarImageProcessing
    private var originalNickname: String

    public init(
        authController: AuthController,
        mediaAPI: any MediaAPIService,
        processor: any AvatarImageProcessing = DefaultAvatarImageProcessor()
    ) {
        self.authController = authController
        self.mediaAPI = mediaAPI
        self.processor = processor
        let current = authController.session?.user.displayName ?? ""
        self.nickname = current
        self.originalNickname = current
    }

    public var user: AuthUser? { authController.session?.user }
    /// 当前访问令牌（019 个人简介读写）。
    public var accessToken: String? { authController.session?.token }

    public var canSave: Bool {
        let trimmed = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
        return !trimmed.isEmpty && trimmed != originalNickname && !isSaving
    }

    public var isBusy: Bool { isReadingAvatar || isUploadingAvatar }

    public func setNickname(_ value: String) {
        guard value.count <= Self.maxNicknameLength else { return }
        nickname = value
        errorMessage = nil
        savedMessage = nil
    }

    public func save() async {
        let trimmed = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !isSaving else { return }
        guard !trimmed.isEmpty else {
            errorMessage = RedCodeL10n.string("mine_profile_nickname_empty")
            savedMessage = nil
            return
        }
        isSaving = true
        errorMessage = nil
        savedMessage = nil
        defer { isSaving = false }
        do {
            let updated = try await authController.updateProfile(nickname: trimmed)
            nickname = updated.displayName
            originalNickname = updated.displayName
            savedMessage = RedCodeL10n.string("mine_profile_saved")
        } catch {
            errorMessage = Self.message(for: error, fallbackKey: "mine_profile_save_failed")
        }
    }

    /// 选择器返回的原始图片数据 -> 裁剪预览。失败给出可读错误，不进入预览。
    public func prepareAvatar(from data: Data) {
        guard !isBusy else { return }
        isReadingAvatar = true
        pendingAvatar = nil
        errorMessage = nil
        savedMessage = nil
        defer { isReadingAvatar = false }
        do {
            pendingAvatar = try processor.prepareAvatar(from: data)
        } catch let error as AvatarProcessingError {
            switch error {
            case .empty: errorMessage = RedCodeL10n.string("mine_profile_avatar_empty")
            case .tooLarge: errorMessage = RedCodeL10n.string("mine_profile_avatar_too_large")
            case .unreadable: errorMessage = RedCodeL10n.string("avatar_read_failed")
            }
        } catch {
            errorMessage = RedCodeL10n.string("avatar_read_failed")
        }
    }

    public func showAvatarError(_ message: String) {
        errorMessage = message
        savedMessage = nil
    }

    public func cancelAvatar() {
        guard !isUploadingAvatar else { return }
        pendingAvatar = nil
        errorMessage = nil
    }

    public func confirmAvatar() async {
        guard let data = pendingAvatar, !isBusy else { return }
        guard let token = authController.session?.token else {
            errorMessage = RedCodeL10n.string("mine_not_signed_in")
            return
        }
        isUploadingAvatar = true
        errorMessage = nil
        savedMessage = nil
        defer { isUploadingAvatar = false }
        do {
            let metadata = MediaUploadMetadata(
                fileName: "avatar.jpg",
                contentType: "image/jpeg",
                fileSize: Int64(data.count),
                hashValue: MediaUploadPreparer.sha256Hex(data: data),
                hashAlgorithm: MediaUploadPreparer.sha256HashAlgorithm
            )
            let descriptor = try await mediaAPI.requestUserAvatarUpload(metadata: metadata, token: token)
            if let signature = descriptor.signature {
                try await mediaAPI.upload(data: data, using: signature, defaultContentType: "image/jpeg")
            }
            let committed = try await mediaAPI.commitUserAvatarUpload(key: descriptor.key, token: token)
            guard committed.success else {
                throw NetworkFailure(kind: .server, message: committed.message)
            }
            // 提交后重新拉取用户，拿到新的 avatar_object_key（头像缓存以 key 为版本）。
            _ = try await authController.refreshCurrentUser()
            pendingAvatar = nil
            savedMessage = RedCodeL10n.string("mine_profile_avatar_updated")
        } catch {
            errorMessage = Self.message(for: error, fallbackKey: "mine_profile_avatar_failed")
        }
    }

    private static func message(for error: Error, fallbackKey: String) -> String {
        RedCodeUserText.message(for: error, fallbackKey: fallbackKey)
    }
}
