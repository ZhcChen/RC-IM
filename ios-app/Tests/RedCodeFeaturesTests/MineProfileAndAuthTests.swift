import XCTest
import CoreGraphics
import ImageIO
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class MineProfileAndAuthTests: XCTestCase {
    // MARK: 头像处理

    private func makePNG(width: Int, height: Int) throws -> Data {
        let context = try XCTUnwrap(CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ))
        context.setFillColor(CGColor(red: 0, green: 0.76, blue: 0.7, alpha: 1))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        let image = try XCTUnwrap(context.makeImage())
        let output = NSMutableData()
        let destination = try XCTUnwrap(CGImageDestinationCreateWithData(output, "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(destination, image, nil)
        XCTAssertTrue(CGImageDestinationFinalize(destination))
        return output as Data
    }

    private func dimensions(of data: Data) throws -> (Int, Int, String) {
        let source = try XCTUnwrap(CGImageSourceCreateWithData(data as CFData, nil))
        let type = CGImageSourceGetType(source) as String? ?? ""
        let image = try XCTUnwrap(CGImageSourceCreateImageAtIndex(source, 0, nil))
        return (image.width, image.height, type)
    }

    func testAvatarProcessorCropsCenterSquareToJPEG() throws {
        let output = try DefaultAvatarImageProcessor().prepareAvatar(from: makePNG(width: 300, height: 200))
        let (width, height, type) = try dimensions(of: output)
        XCTAssertEqual(width, 200)
        XCTAssertEqual(height, 200)
        XCTAssertEqual(type, "public.jpeg")
    }

    func testAvatarProcessorDownscalesLargeImagesToOutputEdge() throws {
        let output = try DefaultAvatarImageProcessor().prepareAvatar(from: makePNG(width: 1600, height: 1400))
        let (width, height, _) = try dimensions(of: output)
        XCTAssertEqual(width, 1024)
        XCTAssertEqual(height, 1024)
    }

    func testAvatarProcessorRejectsEmptyOversizedAndGarbage() {
        let processor = DefaultAvatarImageProcessor()
        XCTAssertThrowsError(try processor.prepareAvatar(from: Data())) {
            XCTAssertEqual($0 as? AvatarProcessingError, .empty)
        }
        XCTAssertThrowsError(try processor.prepareAvatar(from: Data(count: DefaultAvatarImageProcessor.maxSourceBytes + 1))) {
            XCTAssertEqual($0 as? AvatarProcessingError, .tooLarge)
        }
        XCTAssertThrowsError(try processor.prepareAvatar(from: Data("not an image".utf8))) {
            XCTAssertEqual($0 as? AvatarProcessingError, .unreadable)
        }
    }

    // MARK: ProfileController

    private func makeAuth(api: ProfileAuthAPI = ProfileAuthAPI()) async throws -> AuthController {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        try await store.save(AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear", nickname: "Bear")))
        let controller = AuthController(api: api, sessionStore: store)
        await controller.restoreSession()
        return controller
    }

    func testSaveNicknameUpdatesProfileAndClearsDirtyState() async throws {
        let api = ProfileAuthAPI(updatedNickname: "New Bear")
        let auth = try await makeAuth(api: api)
        let controller = ProfileController(authController: auth, mediaAPI: ProfileMediaAPI())
        XCTAssertFalse(controller.canSave)

        controller.setNickname(" New Bear ")
        XCTAssertTrue(controller.canSave)
        await controller.save()

        XCTAssertEqual(controller.nickname, "New Bear")
        XCTAssertFalse(controller.canSave)
        XCTAssertEqual(controller.savedMessage, RedCodeL10n.string("mine_profile_saved"))
        XCTAssertEqual(auth.session?.user.nickname, "New Bear")
        let calls = await api.profileNicknames
        XCTAssertEqual(calls, ["New Bear"])
    }

    func testSaveRejectsBlankNicknameAndLimitsLength() async throws {
        let auth = try await makeAuth()
        let controller = ProfileController(authController: auth, mediaAPI: ProfileMediaAPI())
        controller.setNickname("   ")
        await controller.save()
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("mine_profile_nickname_empty"))

        controller.setNickname(String(repeating: "x", count: 51))
        XCTAssertEqual(controller.nickname, "   ")
    }

    func testSaveFailureShowsError() async throws {
        let api = ProfileAuthAPI(updateError: NetworkFailure(kind: .server, message: "昵称违规"))
        let auth = try await makeAuth(api: api)
        let controller = ProfileController(authController: auth, mediaAPI: ProfileMediaAPI())
        controller.setNickname("Another")

        await controller.save()

        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("error_server"))
        XCTAssertNil(controller.savedMessage)
        XCTAssertFalse(controller.isSaving)
    }

    func testAvatarUploadFlowRequestsSignatureUploadsCommitsAndRefreshesUser() async throws {
        let api = ProfileAuthAPI(refreshedAvatarKey: "avatars/new.jpg")
        let auth = try await makeAuth(api: api)
        let media = ProfileMediaAPI()
        let controller = ProfileController(
            authController: auth,
            mediaAPI: media,
            processor: StubAvatarProcessor(result: .success(Data("jpeg-bytes".utf8)))
        )

        controller.prepareAvatar(from: Data("raw".utf8))
        XCTAssertEqual(controller.pendingAvatar, Data("jpeg-bytes".utf8))
        await controller.confirmAvatar()

        XCTAssertNil(controller.pendingAvatar)
        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.savedMessage, RedCodeL10n.string("mine_profile_avatar_updated"))
        XCTAssertEqual(auth.session?.user.avatarObjectKey, "avatars/new.jpg")
        let events = await media.events
        XCTAssertEqual(events, ["request:avatar.jpg:image/jpeg:10", "upload:10:image/jpeg", "commit:avatars/up.jpg"])
    }

    func testAvatarUploadFailureKeepsPreviewAndShowsError() async throws {
        let auth = try await makeAuth()
        let media = ProfileMediaAPI(uploadError: NetworkFailure(kind: .offline, message: "上传失败"))
        let controller = ProfileController(
            authController: auth,
            mediaAPI: media,
            processor: StubAvatarProcessor(result: .success(Data("jpeg".utf8)))
        )
        controller.prepareAvatar(from: Data("raw".utf8))

        await controller.confirmAvatar()

        XCTAssertNotNil(controller.pendingAvatar)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("network_unstable"))
        XCTAssertFalse(controller.isUploadingAvatar)
        let events = await media.events
        XCTAssertFalse(events.contains { $0.hasPrefix("commit") })
    }

    func testAvatarCommitRejectedIsReportedWithoutRefreshing() async throws {
        let auth = try await makeAuth()
        let media = ProfileMediaAPI(commitSuccess: false)
        let controller = ProfileController(
            authController: auth,
            mediaAPI: media,
            processor: StubAvatarProcessor(result: .success(Data("jpeg".utf8)))
        )
        controller.prepareAvatar(from: Data("raw".utf8))

        await controller.confirmAvatar()

        XCTAssertEqual(controller.errorMessage, "commit rejected")
        XCTAssertNil(controller.savedMessage)
    }

    func testPrepareAvatarMapsProcessorErrorsToMessages() async throws {
        let auth = try await makeAuth()
        let big = ProfileController(
            authController: auth, mediaAPI: ProfileMediaAPI(),
            processor: StubAvatarProcessor(result: .failure(AvatarProcessingError.tooLarge))
        )
        big.prepareAvatar(from: Data("x".utf8))
        XCTAssertEqual(big.errorMessage, RedCodeL10n.string("mine_profile_avatar_too_large"))
        XCTAssertNil(big.pendingAvatar)

        let bad = ProfileController(
            authController: auth, mediaAPI: ProfileMediaAPI(),
            processor: StubAvatarProcessor(result: .failure(AvatarProcessingError.unreadable))
        )
        bad.prepareAvatar(from: Data("x".utf8))
        XCTAssertEqual(bad.errorMessage, RedCodeL10n.string("avatar_read_failed"))
    }

    func testCancelAvatarDropsPendingImage() async throws {
        let auth = try await makeAuth()
        let controller = ProfileController(
            authController: auth, mediaAPI: ProfileMediaAPI(),
            processor: StubAvatarProcessor(result: .success(Data("jpeg".utf8)))
        )
        controller.prepareAvatar(from: Data("raw".utf8))
        controller.cancelAvatar()
        XCTAssertNil(controller.pendingAvatar)
    }

    // MARK: 登录表单

    private func makeEntryModel(
        api: ProfileAuthAPI = ProfileAuthAPI(),
        accepted: Bool = true
    ) -> (AuthEntryModel, AuthController, MemoryTermsStore) {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let auth = AuthController(api: api, sessionStore: store)
        let terms = MemoryTermsStore(accepted: accepted)
        return (AuthEntryModel(authController: auth, termsStore: terms), auth, terms)
    }

    func testSubmitWithoutAcceptedTermsShowsPromptAndDoesNotCallApi() async {
        let api = ProfileAuthAPI()
        let (model, auth, _) = makeEntryModel(api: api, accepted: false)
        model.accountName = "bear"
        model.password = "secret1"

        await model.submit()

        XCTAssertTrue(model.showTermsPrompt)
        XCTAssertNil(model.errorMessage)
        XCTAssertFalse(auth.state.isAuthenticated)
        let logins = await api.loginCount
        XCTAssertEqual(logins, 0)

        // 提示不会替用户勾选。
        XCTAssertFalse(model.hasAcceptedTerms)
        model.setAcceptedTerms(true)
        XCTAssertFalse(model.showTermsPrompt)
        XCTAssertTrue(model.hasAcceptedTerms)
    }

    func testAcceptedTermsArePersistedThroughStore() {
        let (model, _, terms) = makeEntryModel(accepted: false)
        model.setAcceptedTerms(true)
        XCTAssertTrue(terms.hasAcceptedTerms)
    }

    func testLoginSuccessAuthenticates() async {
        let (model, auth, _) = makeEntryModel()
        model.accountName = "Bear"
        model.password = "secret1"

        await model.submit()

        XCTAssertTrue(auth.state.isAuthenticated)
        XCTAssertNil(model.errorMessage)
        XCTAssertFalse(model.isSubmitting)
    }

    func testLoginFailureShowsControllerErrorMessage() async {
        let (model, auth, _) = makeEntryModel(api: ProfileAuthAPI(loginError: RedCodeError.authentication("账号或密码错误")))
        model.accountName = "bear"
        model.password = "wrong-password"

        await model.submit()

        XCTAssertFalse(auth.state.isAuthenticated)
        XCTAssertEqual(model.errorMessage, RedCodeUserText.message(for: RedCodeError.authentication("账号或密码错误")))
        XCTAssertFalse(RedCodeUserText.containsCJK(model.errorMessage ?? ""))
    }

    func testInvalidAccountNameIsReportedByExistingMapping() async {
        let (model, _, _) = makeEntryModel()
        model.accountName = "x"
        model.password = "secret1"

        await model.submit()

        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("auth_account_invalid"))
    }

    func testRegisterValidatesNicknamePasswordLengthAndConfirmation() async {
        let api = ProfileAuthAPI()
        let (model, _, _) = makeEntryModel(api: api)
        model.toggleMode()
        XCTAssertTrue(model.isRegistering)
        model.accountName = "bear"

        model.nickname = String(repeating: "n", count: 51)
        model.password = "secret1"
        model.passwordConfirmation = "secret1"
        await model.submit()
        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("mine_auth_nickname_too_long"))

        model.nickname = "Bear"
        model.password = "12345"
        model.passwordConfirmation = "12345"
        await model.submit()
        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("mine_auth_password_too_short"))

        model.password = "secret1"
        model.passwordConfirmation = "secret2"
        await model.submit()
        XCTAssertEqual(model.errorMessage, RedCodeL10n.string("mine_auth_password_mismatch"))

        let registers = await api.registerCount
        XCTAssertEqual(registers, 0)
    }

    func testRegisterSuccessCallsRegisterThenLogin() async {
        let api = ProfileAuthAPI()
        let (model, auth, _) = makeEntryModel(api: api)
        model.toggleMode()
        model.accountName = "bear"
        model.nickname = " Bear "
        model.password = "secret1"
        model.passwordConfirmation = "secret1"

        await model.submit()

        XCTAssertTrue(auth.state.isAuthenticated)
        let registers = await api.registerCount
        let logins = await api.loginCount
        XCTAssertEqual(registers, 1)
        XCTAssertEqual(logins, 1)
    }

    func testToggleModeClearsSecretsAndErrors() {
        let (model, _, _) = makeEntryModel()
        model.password = "secret"
        model.nickname = "n"
        model.passwordConfirmation = "secret"
        model.showTermsPrompt = true
        model.toggleMode()
        XCTAssertEqual(model.password, "")
        XCTAssertEqual(model.nickname, "")
        XCTAssertEqual(model.passwordConfirmation, "")
        XCTAssertFalse(model.showTermsPrompt)
        XCTAssertNil(model.errorMessage)
    }

    // MARK: 退出登录

    func testLogoutWithFailingStoreStillReturnsToCleanLoginState() async throws {
        let store = FailingClearSessionStore(
            session: AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear"))
        )
        let auth = AuthController(api: ProfileAuthAPI(), sessionStore: store)
        await auth.restoreSession()
        XCTAssertTrue(auth.state.isAuthenticated)

        try await auth.logout()

        XCTAssertFalse(auth.state.isAuthenticated)
        XCTAssertNil(auth.session)
        XCTAssertNil(auth.errorMessage)
    }

    func testEntryModelResetAfterLogoutLeavesNoErrorOrInput() async {
        let (model, _, _) = makeEntryModel(api: ProfileAuthAPI(loginError: RedCodeError.authentication("bad")))
        model.accountName = "bear"
        model.password = "secret1"
        await model.submit()
        XCTAssertNotNil(model.errorMessage)
        model.toggleMode()
        model.isResetting = true

        model.reset()

        XCTAssertEqual(model.mode, .login)
        XCTAssertEqual(model.accountName, "")
        XCTAssertEqual(model.password, "")
        XCTAssertNil(model.errorMessage)
        XCTAssertFalse(model.showTermsPrompt)
        XCTAssertFalse(model.isResetting)
    }
}

// MARK: - Fakes

private final class MemoryTermsStore: TermsAcceptanceStore, @unchecked Sendable {
    var hasAcceptedTerms: Bool
    init(accepted: Bool) { hasAcceptedTerms = accepted }
}

private struct StubAvatarProcessor: AvatarImageProcessing {
    let result: Result<Data, Error>
    func prepareAvatar(from data: Data) throws -> Data { try result.get() }
}

private actor FailingClearSessionStore: AuthSessionStore {
    struct ClearFailure: Error {}
    private var session: AuthSession?
    init(session: AuthSession) { self.session = session }
    func save(_ session: AuthSession) async throws { self.session = session }
    func read() async throws -> AuthSession? { session }
    func updateUser(_ user: AuthUser) async throws {}
    func clear() async throws { throw ClearFailure() }
}

private actor ProfileAuthAPI: AuthAPIService {
    let loginError: Error?
    let updateError: Error?
    let updatedNickname: String
    let refreshedAvatarKey: String?
    private(set) var profileNicknames: [String?] = []
    private(set) var loginCount = 0
    private(set) var registerCount = 0

    init(
        loginError: Error? = nil,
        updateError: Error? = nil,
        updatedNickname: String = "Bear",
        refreshedAvatarKey: String? = nil
    ) {
        self.loginError = loginError
        self.updateError = updateError
        self.updatedNickname = updatedNickname
        self.refreshedAvatarKey = refreshedAvatarKey
    }

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        registerCount += 1
        return AuthUser(id: "u1", username: username, nickname: nickname)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        loginCount += 1
        // 与真实 AuthAPIClient 一致：账号格式在请求构造阶段校验。
        _ = try AccountName.normalize(username)
        if let loginError { throw loginError }
        return AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear", nickname: "Bear"))
    }

    func currentUser(token: String) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear", nickname: "Bear", avatarObjectKey: refreshedAvatarKey)
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear"))
    }

    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser {
        profileNicknames.append(nickname)
        if let updateError { throw updateError }
        return AuthUser(id: "u1", username: "bear", nickname: updatedNickname)
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "")
    }
}

private actor ProfileMediaAPI: MediaAPIService {
    let uploadError: Error?
    let commitSuccess: Bool
    private(set) var events: [String] = []

    init(uploadError: Error? = nil, commitSuccess: Bool = true) {
        self.uploadError = uploadError
        self.commitSuccess = commitSuccess
    }

    func requestUserAvatarUpload(metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        events.append("request:\(metadata.fileName):\(metadata.contentType):\(metadata.fileSize)")
        let signature = DirectUploadSignature(url: URL(string: "https://cos.example.test/up")!, method: .put, headers: [:], key: "avatars/up.jpg")
        return DirectUploadDescriptor(key: "avatars/up.jpg", signature: signature)
    }

    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws {
        if let uploadError { throw uploadError }
        events.append("upload:\(data.count):\(defaultContentType ?? "-")")
    }

    func commitUserAvatarUpload(key: String, token: String) async throws -> MediaCommitResult {
        events.append("commit:\(key)")
        return MediaCommitResult(success: commitSuccess, message: commitSuccess ? "ok" : "commit rejected")
    }

    func userAvatarDownloadURL(userID: String?, token: String, expiresInSeconds: Int) async throws -> URL? { nil }
    func requestRoomAvatarUpload(roomID: String, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func commitRoomAvatarUpload(roomID: String, key: String, token: String) async throws -> MediaCommitResult {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func roomAvatarDownloadURL(roomID: String, token: String, expiresInSeconds: Int) async throws -> URL? { nil }
    func requestMessageAttachmentUpload(roomID: String, partType: MediaPartType, metadata: MediaUploadMetadata, token: String) async throws -> DirectUploadDescriptor {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func commitMessageAttachmentUpload(roomID: String, key: String, metadata: MediaUploadMetadata, token: String) async throws {}
    func messageAttachmentDownloadURL(roomID: String, key: String, token: String, expiresInSeconds: Int) async throws -> URL? { nil }
    func download(from url: URL) async throws -> Data { Data() }
}
