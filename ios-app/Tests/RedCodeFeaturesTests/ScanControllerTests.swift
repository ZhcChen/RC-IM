import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

@MainActor
final class ScanControllerTests: XCTestCase {
    private let userID = "123e4567-e89b-12d3-a456-426614174000"
    private let qrID = "223e4567-e89b-12d3-a456-426614174000"

    private func makeController(_ api: MockQRAPI, token: String? = "tok") -> ScanController {
        ScanController(api: api, currentUserID: "me", tokenProvider: { token })
    }

    func testInvalidQrReportsInvalidKindWithoutNetwork() async {
        let api = MockQRAPI()
        let controller = makeController(api)
        await controller.recognize("https://example.test")
        XCTAssertEqual(controller.phase, .notRecognized(.invalidQr))
        XCTAssertEqual(api.calls, [])
    }

    func testUserCodeFetchesCardAndDerivesRelation() async {
        let api = MockQRAPI(card: .success(QRUserCard(id: userID, nickname: "Bob", username: "bob")))
        let controller = makeController(api)
        await controller.recognize("redcode-im://user/\(userID)")
        guard case .recognized(.user(let user)) = controller.phase else { return XCTFail("\(controller.phase)") }
        XCTAssertEqual(user.relation, .none)
        XCTAssertEqual(api.calls, ["card:\(userID):tok"])
        XCTAssertFalse(controller.isRecognizing)
    }

    func testRelationDerivation() {
        func rel(_ card: QRUserCard, me: String = "me") -> ScanUserRelation {
            ScannedUser.make(card: card, currentUserID: me).relation
        }
        XCTAssertEqual(rel(QRUserCard(id: "a", nickname: "", username: "a", isSelf: true)), .isSelf)
        XCTAssertEqual(rel(QRUserCard(id: "me", nickname: "", username: "a")), .isSelf)
        XCTAssertEqual(rel(QRUserCard(id: "a", nickname: "", username: "a", isFriend: true)), .friend)
        XCTAssertEqual(rel(QRUserCard(id: "a", nickname: "", username: "a", hasPendingRequest: true, pendingDirection: .incoming)), .incomingPending)
        XCTAssertEqual(rel(QRUserCard(id: "a", nickname: "", username: "a", hasPendingRequest: true, pendingDirection: .outgoing)), .outgoingPending)
    }

    func testUserCardFailuresAreClassified() async {
        let cases: [(Error, ScanFailure)] = [
            (NetworkFailure.http(statusCode: 403, message: "x"), .noPermission),
            (NetworkFailure.http(statusCode: 404, message: "x"), .userNotFound),
            (NetworkFailure(kind: .offline, message: "x"), .network),
            (NetworkFailure(kind: .timeout, message: "x"), .network),
            (NetworkFailure(kind: .unknown, message: "x"), .network),
            (NetworkFailure.http(statusCode: 500, message: "x"), .loadFailed),
            (NetworkFailure.http(statusCode: 401, message: "x"), .loadFailed),
            (NetworkFailure(kind: .decoding, message: "x"), .loadFailed),
            (RedCodeError.validation("x"), .loadFailed),
        ]
        for (error, expected) in cases {
            let controller = makeController(MockQRAPI(card: .failure(error)))
            await controller.recognize("redcode-im://user/\(userID)")
            XCTAssertEqual(controller.phase, .notRecognized(expected), "\(error)")
        }
    }

    func testMissingTokenFailsUserLookupWithoutNetwork() async {
        let api = MockQRAPI()
        let controller = makeController(api, token: nil)
        await controller.recognize("redcode-im://user/\(userID)")
        XCTAssertEqual(controller.phase, .notRecognized(.loadFailed))
        XCTAssertEqual(api.calls, [])
    }

    func testLoginSessionStatusesMapToResultsAndFailures() async {
        let cases: [(QRSessionStatus, ScanPhase)] = [
            (.pending, .recognized(.loginSession(qrID: qrID))),
            (.confirmed, .notRecognized(.loginProcessed)),
            (.cancelled, .notRecognized(.loginCancelled)),
            (.expired, .notRecognized(.loginExpired)),
            (.unknown, .notRecognized(.loginUnknown)),
        ]
        for (status, expected) in cases {
            let controller = makeController(MockQRAPI(session: .success(QRSessionStatusInfo(status: status))))
            await controller.recognize(qrID)
            XCTAssertEqual(controller.phase, expected, "\(status)")
        }
    }

    func testLoginSessionErrorsAreClassified() async {
        let notFound = makeController(MockQRAPI(session: .failure(NetworkFailure.http(statusCode: 404, message: "x"))))
        await notFound.recognize(qrID)
        XCTAssertEqual(notFound.phase, .notRecognized(.loginNotFound))

        let offline = makeController(MockQRAPI(session: .failure(NetworkFailure(kind: .offline, message: "x"))))
        await offline.recognize(qrID)
        XCTAssertEqual(offline.phase, .notRecognized(.network))

        let server = makeController(MockQRAPI(session: .failure(NetworkFailure.http(statusCode: 500, message: "x"))))
        await server.recognize(qrID)
        XCTAssertEqual(server.phase, .notRecognized(.loadFailed))
    }

    func testGroupCodeIsRecognizedWithoutNetwork() async {
        let api = MockQRAPI()
        let controller = makeController(api)
        await controller.recognize("redcode-im://group/\(userID)")
        XCTAssertEqual(controller.phase, .recognized(.group(code: userID)))
        XCTAssertEqual(api.calls, [])
    }

    func testIgnoresNewInputUntilResetAndRestartsScanning() async {
        let api = MockQRAPI(session: .success(QRSessionStatusInfo(status: .pending)))
        let controller = makeController(api)
        await controller.recognize(qrID)
        await controller.recognize("redcode-im://group/\(userID)")
        XCTAssertEqual(controller.phase, .recognized(.loginSession(qrID: qrID)))

        controller.reset()
        XCTAssertEqual(controller.phase, .scanning)
        await controller.recognize("redcode-im://group/\(userID)")
        XCTAssertEqual(controller.phase, .recognized(.group(code: userID)))
    }

    func testExternalFailuresAndTorchState() {
        let controller = makeController(MockQRAPI())
        controller.setTorchOn(true)
        controller.onFailure(.imageReadFailed)
        XCTAssertEqual(controller.phase, .notRecognized(.imageReadFailed))
        XCTAssertTrue(controller.torchOn)
        controller.reset()
        XCTAssertEqual(controller.phase, .scanning)
        XCTAssertTrue(controller.torchOn)
    }

    func testEveryFailureHasLocalizedMessageAndTitle() {
        let all: [ScanFailure] = [
            .invalidQr, .noPermission, .userNotFound, .network, .loadFailed, .loginProcessed, .loginCancelled,
            .loginExpired, .loginUnknown, .loginNotFound, .imageReadFailed, .cameraUnavailable,
            .cameraPermissionRequired, .torchUnavailable,
        ]
        for failure in all {
            for language in [AppLanguage.english, .simplifiedChinese] {
                XCTAssertNotEqual(RedCodeL10n.string(failure.messageKey, language: language), failure.messageKey, "\(failure) \(language)")
                XCTAssertNotEqual(RedCodeL10n.string(failure.titleKey, language: language), failure.titleKey, "\(failure) \(language)")
            }
        }
        XCTAssertEqual(Set(all.map(\.messageKey)).count, all.count)
    }
}

final class MockQRAPI: QRAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private var recorded: [String] = []
    var session: Result<QRSessionStatusInfo, Error>
    var card: Result<QRUserCard, Error>
    var confirmResult: Result<Void, Error> = .success(())
    var cancelResult: Result<Void, Error> = .success(())

    init(
        session: Result<QRSessionStatusInfo, Error> = .success(QRSessionStatusInfo(status: .pending)),
        card: Result<QRUserCard, Error> = .success(QRUserCard(id: "u", nickname: "U", username: "u"))
    ) {
        self.session = session
        self.card = card
    }

    var calls: [String] { lock.lock(); defer { lock.unlock() }; return recorded }
    private func record(_ call: String) { lock.lock(); recorded.append(call); lock.unlock() }

    func fetchSession(qrID: String) async throws -> QRSessionStatusInfo {
        record("session:\(qrID)")
        return try session.get()
    }

    func confirm(qrID: String, deviceName: String?, platform: String?, token: String) async throws {
        record("confirm:\(qrID):\(deviceName ?? "-"):\(platform ?? "-"):\(token)")
        try confirmResult.get()
    }

    func cancel(qrID: String) async throws {
        record("cancel:\(qrID)")
        try cancelResult.get()
    }

    func fetchUserCard(userID: String, token: String) async throws -> QRUserCard {
        record("card:\(userID):\(token)")
        return try card.get()
    }
}
