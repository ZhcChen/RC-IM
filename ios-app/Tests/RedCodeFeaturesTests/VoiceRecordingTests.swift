import XCTest
import RedCodeStorage
@testable import RedCodeFeatures

final class VoiceRecordingStateMachineTests: XCTestCase {
    func testPressStartsRecorderAndOnStartedEntersRecording() {
        var machine = VoiceRecordingStateMachine()
        XCTAssertEqual(machine.press(), .startRecorder)
        XCTAssertEqual(machine.phase, .starting)
        XCTAssertEqual(machine.onStarted(), .none)
        XCTAssertEqual(machine.phase, .recording)
    }

    func testSecondPressWhileActiveIsIgnored() {
        var machine = VoiceRecordingStateMachine()
        _ = machine.press()
        XCTAssertEqual(machine.press(), .none)
    }

    func testReleaseBeforeRecorderStartedCancelsOnStartedWithoutResidue() {
        var machine = VoiceRecordingStateMachine()
        _ = machine.press()
        XCTAssertEqual(machine.release(.send), .none)
        XCTAssertEqual(machine.onStarted(), .cancelRecorder)
        XCTAssertEqual(machine.phase, .idle)
    }

    func testCancelWhileStartingIsAlsoDeferredToOnStarted() {
        var machine = VoiceRecordingStateMachine()
        _ = machine.press()
        XCTAssertEqual(machine.cancel(), .none)
        XCTAssertEqual(machine.onStarted(), .cancelRecorder)
    }

    func testStartFailureResetsToIdle() {
        var machine = VoiceRecordingStateMachine()
        _ = machine.press()
        machine.onStartFailed()
        XCTAssertEqual(machine.phase, .idle)
        XCTAssertEqual(machine.press(), .startRecorder)
    }

    func testReleaseWhileRecordingSendsOrCancels() {
        var send = VoiceRecordingStateMachine()
        _ = send.press(); _ = send.onStarted()
        XCTAssertEqual(send.release(.send), .finishAndSend)
        XCTAssertEqual(send.phase, .idle)

        var cancel = VoiceRecordingStateMachine()
        _ = cancel.press(); _ = cancel.onStarted()
        XCTAssertEqual(cancel.release(.cancel), .cancelRecorder)
    }

    func testReleaseWhenIdleDoesNothing() {
        var machine = VoiceRecordingStateMachine()
        XCTAssertEqual(machine.release(.send), .none)
        XCTAssertEqual(machine.cancel(), .none)
    }

    func testOnStartedWhenNotStartingCancelsStrayRecorder() {
        var machine = VoiceRecordingStateMachine()
        XCTAssertEqual(machine.onStarted(), .cancelRecorder)
    }

    func testMaxDurationAutoSendsOnceAndLaterReleaseDoesNotRepeat() {
        var machine = VoiceRecordingStateMachine(maxDurationMs: 60_000)
        _ = machine.press(); _ = machine.onStarted()
        XCTAssertEqual(machine.onTick(elapsedMs: 59_999), .none)
        XCTAssertEqual(machine.onTick(elapsedMs: 60_000), .finishAndSend)
        XCTAssertEqual(machine.release(.send), .none)
        XCTAssertEqual(machine.onTick(elapsedMs: 61_000), .none)
    }

    func testPolicyRejectsTooShortAndMissingDuration() {
        XCTAssertEqual(VoiceRecordingPolicy.evaluate(durationMs: 999), .tooShort)
        XCTAssertEqual(VoiceRecordingPolicy.evaluate(durationMs: nil), .tooShort)
        XCTAssertEqual(VoiceRecordingPolicy.evaluate(durationMs: 1_000), .accept)
    }

    func testDragResolverRequiresUpwardThreshold() {
        XCTAssertNil(VoiceDragResolver.target(translationY: -79))
        XCTAssertNil(VoiceDragResolver.target(translationY: 30))
        XCTAssertEqual(VoiceDragResolver.target(translationY: -80), .cancel)
    }

    func testDurationFormatting() {
        XCTAssertEqual(formatVoiceBarDuration(totalSeconds: 0), "0:00")
        XCTAssertEqual(formatVoiceBarDuration(totalSeconds: 65), "1:05")
        XCTAssertEqual(formatVoiceBarDuration(totalSeconds: -3), "0:00")
        XCTAssertEqual(voiceRecordingElapsedSeconds(startedAt: nil, now: 10), 0)
        XCTAssertEqual(voiceRecordingElapsedSeconds(startedAt: 5, now: 12.9), 7)
        XCTAssertEqual(voiceRecordingElapsedSeconds(startedAt: 20, now: 10), 0)
    }
}

@MainActor
private final class FakeVoiceRecorder: VoiceRecording {
    var startError: Error?
    var startDelayNanos: UInt64 = 0
    var durationMs = 3_000
    private(set) var startCount = 0
    private(set) var cancelCount = 0
    private(set) var stopCount = 0
    private(set) var recording = false

    func start() async throws {
        startCount += 1
        if startDelayNanos > 0 { try? await Task.sleep(nanoseconds: startDelayNanos) }
        if let startError { throw startError }
        recording = true
    }

    func stop() throws -> PreparedUploadFile {
        stopCount += 1
        recording = false
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("fake-voice-\(UUID().uuidString).m4a")
        try Data("voice".utf8).write(to: url)
        return PreparedUploadFile(localURL: url, fileName: url.lastPathComponent, contentType: "audio/mp4", size: 5, kind: .audio, durationMilliseconds: durationMs)
    }

    func cancel() {
        cancelCount += 1
        recording = false
    }
}

@MainActor
final class VoiceHoldRecorderTests: XCTestCase {
    private func makeRecorder(
        _ fake: FakeVoiceRecorder,
        clock: MediaTestClock = MediaTestClock(),
        permission: MicrophonePermissionStatus = .granted
    ) -> VoiceHoldRecorder {
        VoiceHoldRecorder(recorder: fake, tickInterval: 3_600, permissionStatus: { permission }, clock: { clock.now })
    }

    private func waitUntil(_ condition: @MainActor () -> Bool, file: StaticString = #filePath, line: UInt = #line) async {
        for _ in 0..<200 {
            if condition() { return }
            try? await Task.sleep(nanoseconds: 5_000_000)
        }
        XCTFail("condition not met", file: file, line: line)
    }

    func testPressReleaseDeliversRecordedFile() async throws {
        let fake = FakeVoiceRecorder()
        let recorder = makeRecorder(fake)
        var delivered: PreparedUploadFile?
        recorder.onRecorded = { delivered = $0 }
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        recorder.release()
        XCTAssertEqual(fake.stopCount, 1)
        XCTAssertEqual(delivered?.kind, .audio)
        XCTAssertEqual(recorder.phase, .idle)
        XCTAssertNil(recorder.notice)
    }

    func testReleaseBeforeRecorderStartsLeavesNoRecordingBehind() async {
        let fake = FakeVoiceRecorder()
        fake.startDelayNanos = 30_000_000
        let recorder = makeRecorder(fake)
        var delivered = false
        recorder.onRecorded = { _ in delivered = true }
        recorder.press()
        recorder.release()
        await waitUntil { fake.cancelCount == 1 }
        XCTAssertFalse(fake.recording)
        XCTAssertFalse(delivered)
        XCTAssertEqual(recorder.phase, .idle)
        XCTAssertEqual(fake.stopCount, 0)
        // 轻点不是毫无反应：提示要按住。
        XCTAssertEqual(recorder.notice, .holdHint)
    }

    func testTooShortRecordingIsDiscardedWithNotice() async {
        let fake = FakeVoiceRecorder()
        fake.durationMs = 300
        let recorder = makeRecorder(fake)
        var delivered = false
        recorder.onRecorded = { _ in delivered = true }
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        recorder.release()
        XCTAssertFalse(delivered)
        XCTAssertEqual(recorder.notice, .tooShort)
    }

    func testDraggingUpCancelsInsteadOfSending() async {
        let fake = FakeVoiceRecorder()
        let recorder = makeRecorder(fake)
        var delivered = false
        recorder.onRecorded = { _ in delivered = true }
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        recorder.dragChanged(translationY: -120)
        XCTAssertEqual(recorder.dragTarget, .cancel)
        recorder.release()
        XCTAssertFalse(delivered)
        XCTAssertEqual(fake.cancelCount, 1)
        XCTAssertEqual(fake.stopCount, 0)
    }

    func testDraggingBackCancelsTheCancelTarget() async {
        let fake = FakeVoiceRecorder()
        let recorder = makeRecorder(fake)
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        recorder.dragChanged(translationY: -120)
        recorder.dragChanged(translationY: -10)
        XCTAssertNil(recorder.dragTarget)
    }

    func testBackgroundCancelStopsRecordingSafely() async {
        let fake = FakeVoiceRecorder()
        let recorder = makeRecorder(fake)
        var delivered = false
        recorder.onRecorded = { _ in delivered = true }
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        recorder.cancel()
        XCTAssertEqual(fake.cancelCount, 1)
        XCTAssertFalse(delivered)
        XCTAssertFalse(recorder.isActive)
    }

    func testMaxDurationAutoSends() async {
        let fake = FakeVoiceRecorder()
        let clock = MediaTestClock()
        let recorder = VoiceHoldRecorder(
            recorder: fake, maxDurationMs: 60_000, tickInterval: 3_600,
            permissionStatus: { .granted }, clock: { clock.now }
        )
        var delivered = false
        recorder.onRecorded = { _ in delivered = true }
        recorder.press()
        await waitUntil { recorder.phase == .recording }
        clock.now += 59
        recorder.tick()
        XCTAssertFalse(delivered)
        XCTAssertEqual(recorder.elapsedSeconds, 59)
        clock.now += 1
        recorder.tick()
        XCTAssertTrue(delivered)
        XCTAssertEqual(fake.stopCount, 1)
        // 自动发送后手指松开不会重复触发
        recorder.release()
        XCTAssertEqual(fake.stopCount, 1)
    }

    func testDeniedPermissionShowsGuideWithoutStartingRecorder() {
        let fake = FakeVoiceRecorder()
        let recorder = makeRecorder(fake, permission: .denied)
        recorder.press()
        XCTAssertEqual(recorder.notice, .permissionDenied)
        XCTAssertEqual(fake.startCount, 0)
        XCTAssertEqual(recorder.phase, .idle)
    }

    func testPermissionRefusedAtStartSurfacesGuideAndResets() async {
        let fake = FakeVoiceRecorder()
        fake.startError = VoiceMediaError.microphonePermissionDenied
        let recorder = makeRecorder(fake, permission: .undetermined)
        recorder.press()
        await waitUntil { recorder.notice != nil }
        XCTAssertEqual(recorder.notice, .permissionDenied)
        XCTAssertFalse(recorder.isActive)
    }

    func testStartFailureShowsLocalizedFailureAndCanRetry() async {
        let fake = FakeVoiceRecorder()
        fake.startError = VoiceMediaError.recordingFailed
        let recorder = makeRecorder(fake)
        recorder.press()
        await waitUntil { recorder.notice != nil }
        if case .failure(let message) = recorder.notice {
            XCTAssertFalse(message.isEmpty)
        } else {
            XCTFail("expected failure notice")
        }
        fake.startError = nil
        recorder.clearNotice()
        recorder.press()
        await waitUntil { recorder.phase == .recording }
    }
}

final class MediaTestClock: @unchecked Sendable {
    var now: TimeInterval = 100
}
