import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

@MainActor
final class QrLoginConfirmControllerTests: XCTestCase {
    private func make(_ api: MockQRAPI, token: String? = "tok") -> QrLoginConfirmController {
        QrLoginConfirmController(api: api, qrID: "qr1", tokenProvider: { token })
    }

    func testRefreshMapsStatusesToPhases() async {
        let cases: [(QRSessionStatus, QrConfirmPhase)] = [
            (.pending, .pending), (.confirmed, .confirmed), (.cancelled, .rejected),
            (.expired, .expired), (.unknown, .error),
        ]
        for (status, phase) in cases {
            let controller = make(MockQRAPI(session: .success(QRSessionStatusInfo(status: status))))
            await controller.refresh()
            XCTAssertEqual(controller.phase, phase)
            XCTAssertEqual(controller.errorMessage != nil, status == .unknown)
        }
    }

    func testRefreshFailureShowsErrorAndRetrySucceeds() async {
        let api = MockQRAPI(session: .failure(NetworkFailure(kind: .offline, message: "x")))
        let controller = make(api)
        await controller.refresh()
        XCTAssertEqual(controller.phase, .error)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("scan_error_network"))

        api.session = .success(QRSessionStatusInfo(status: .pending))
        await controller.refresh()
        XCTAssertEqual(controller.phase, .pending)
        XCTAssertNil(controller.errorMessage)
    }

    func testConfirmSendsDeviceInfoAndFinishes() async {
        let api = MockQRAPI()
        let controller = make(api)
        await controller.refresh()
        await controller.confirm(deviceName: "iPhone", platform: "ios")
        XCTAssertEqual(controller.phase, .confirmed)
        XCTAssertFalse(controller.isSubmitting)
        XCTAssertEqual(api.calls, ["session:qr1", "confirm:qr1:iPhone:ios:tok"])
    }

    func testConfirmFailureReturnsToPendingWithRetryableError() async {
        let api = MockQRAPI()
        api.confirmResult = .failure(NetworkFailure.http(statusCode: 500, message: "boom"))
        let controller = make(api)
        await controller.refresh()
        await controller.confirm(deviceName: nil)
        XCTAssertEqual(controller.phase, .pending)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("discover_qr_confirm_failed"))
        XCTAssertFalse(controller.isSubmitting)

        api.confirmResult = .success(())
        await controller.confirm(deviceName: nil)
        XCTAssertEqual(controller.phase, .confirmed)
        XCTAssertNil(controller.errorMessage)
    }

    func testConfirmWithoutTokenDoesNotCallNetwork() async {
        let api = MockQRAPI()
        let controller = make(api, token: nil)
        await controller.refresh()
        await controller.confirm(deviceName: "x")
        XCTAssertEqual(controller.phase, .pending)
        XCTAssertEqual(api.calls, ["session:qr1"])
        XCTAssertNotNil(controller.errorMessage)
    }

    func testRejectCancelsAndFailureKeepsPending() async {
        let api = MockQRAPI()
        let controller = make(api)
        await controller.refresh()
        api.cancelResult = .failure(NetworkFailure.http(statusCode: 500, message: "x"))
        await controller.reject()
        XCTAssertEqual(controller.phase, .pending)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("discover_qr_reject_failed"))

        api.cancelResult = .success(())
        await controller.reject()
        XCTAssertEqual(controller.phase, .rejected)
    }

    func testActionsIgnoredOutsidePending() async {
        let api = MockQRAPI(session: .success(QRSessionStatusInfo(status: .expired)))
        let controller = make(api)
        await controller.refresh()
        await controller.confirm(deviceName: "x")
        await controller.reject()
        XCTAssertEqual(controller.phase, .expired)
        XCTAssertEqual(api.calls, ["session:qr1"])
    }
}
