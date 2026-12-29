import Foundation
import RedCodeNetworking
import XCTest
@testable import RedCodeFeatures

private actor MockDiagLogAPI: DiagnosticLogRequestAPIService {
    var pending: [DiagnosticLogRequestItem]
    var completed: [(String, String, FeedbackClientInfo?)] = []
    var declined: [String] = []
    var fetchCount = 0

    init(pending: [DiagnosticLogRequestItem] = []) {
        self.pending = pending
    }

    func fetchPending(platform: String, token: String) async throws -> [DiagnosticLogRequestItem] {
        fetchCount += 1
        return pending
    }

    func complete(requestID: String, key: String, clientInfo: FeedbackClientInfo?, token: String) async throws {
        completed.append((requestID, key, clientInfo))
    }

    func decline(requestID: String, token: String) async throws {
        declined.append(requestID)
    }
}

private actor MockDiagFeedbackAPI: FeedbackAPIService {
    var uploaded: [FeedbackAttachmentPayload] = []

    func uploadFeedbackAttachment(_ payload: FeedbackAttachmentPayload, token: String) async throws -> String {
        uploaded.append(payload)
        return "feedbacks/u1/20261225/log_test.txt"
    }

    func submitFeedback(_ submission: FeedbackSubmission, token: String) async throws -> FeedbackSubmitResult {
        FeedbackSubmitResult(success: true, message: "ok", feedbackID: "f1")
    }
}

final class DiagnosticLogRequestCoordinatorTests: XCTestCase {
    @MainActor
    func testSilentRequestUploadsWithoutPrompt() async throws {
        let api = MockDiagLogAPI(pending: [
            DiagnosticLogRequestItem(id: "r-silent", platform: "ios", days: 2, silent: true),
        ])
        let feedbackAPI = MockDiagFeedbackAPI()
        let coordinator = DiagnosticLogRequestCoordinator(
            api: api,
            feedbackAPI: feedbackAPI,
            platform: "ios",
            tokenProvider: { "tok" },
            logBuilder: { days in Data("logs-\(days)".utf8) },
            clientInfoProvider: { FeedbackClientInfo(appVersion: "4.0.14", build: "425", platform: "ios") }
        )

        await coordinator.checkPending(force: true)
        try await Task.sleep(nanoseconds: 100_000_000)

        XCTAssertNil(coordinator.activePrompt)
        let completed = await api.completed
        XCTAssertEqual(completed.count, 1)
        XCTAssertEqual(completed[0].0, "r-silent")
        XCTAssertEqual(completed[0].1, "feedbacks/u1/20261225/log_test.txt")
        let uploaded = await feedbackAPI.uploaded
        XCTAssertEqual(uploaded.count, 1)
        XCTAssertEqual(uploaded[0].purpose, .diagnosticLog)
    }

    @MainActor
    func testNonSilentRequestPromptsAndRespectsDeclineAndApprove() async throws {
        let api = MockDiagLogAPI(pending: [
            DiagnosticLogRequestItem(id: "r-1", platform: "ios", days: 3, silent: false, reason: "排查闪退"),
            DiagnosticLogRequestItem(id: "r-2", platform: "all", days: 1, silent: false),
        ])
        let feedbackAPI = MockDiagFeedbackAPI()
        let coordinator = DiagnosticLogRequestCoordinator(
            api: api,
            feedbackAPI: feedbackAPI,
            platform: "ios",
            tokenProvider: { "tok" },
            logBuilder: { _ in Data("ok".utf8) }
        )

        await coordinator.checkPending(force: true)
        XCTAssertEqual(coordinator.activePrompt?.id, "r-1")

        coordinator.declineActivePrompt()
        try await Task.sleep(nanoseconds: 50_000_000)
        XCTAssertEqual(coordinator.activePrompt?.id, "r-2")
        let declined = await api.declined
        XCTAssertEqual(declined, ["r-1"])

        coordinator.approveActivePrompt()
        try await Task.sleep(nanoseconds: 100_000_000)
        XCTAssertNil(coordinator.activePrompt)
        let completed = await api.completed
        XCTAssertEqual(completed.count, 1)
        XCTAssertEqual(completed[0].0, "r-2")
    }
}
