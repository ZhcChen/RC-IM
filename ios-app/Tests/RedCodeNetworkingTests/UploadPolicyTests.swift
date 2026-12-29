import XCTest
@testable import RedCodeNetworking

final class UploadPolicyTests: XCTestCase {
    private let mb: Int64 = 1_048_576

    func testFallbackMatchesNewServerDefaults() {
        let policy = UploadPolicy.fallback
        XCTAssertEqual(policy.maxSizeMB(for: .image), 100)
        XCTAssertEqual(policy.maxSizeMB(for: .video), 100)
        XCTAssertEqual(policy.maxSizeMB(for: .audio), 100)
        XCTAssertEqual(policy.maxSizeMB(for: .file), 100)
        XCTAssertEqual(policy.maxTotalSizeMB, 1_024)
    }

    func testDecodesServerResponseAndFillsMissingPartTypesFromFallback() throws {
        let json = """
        {"version":"v1","max_total_size_mb":500,"max_attachments_per_message":9,
         "max_size_mb_by_part_type":{"image":8,"video":200},
         "mime_by_part_type":{"image":["image/jpeg"]},"mime_whitelist":["image/jpeg"],
         "audio_only":{"enabled":true,"force_single_attachment":true,"allow_text":false}}
        """
        let policy = try JSONDecoder().decode(UploadPolicy.self, from: Data(json.utf8))
        XCTAssertEqual(policy.maxTotalSizeMB, 500)
        XCTAssertEqual(policy.maxAttachmentsPerMessage, 9)
        XCTAssertEqual(policy.maxSizeMB(for: .image), 8)
        XCTAssertEqual(policy.maxSizeMB(for: .video), 200)
        XCTAssertEqual(policy.maxSizeMB(for: .audio), 100)
        XCTAssertEqual(policy.maxBytes(for: .image), 8 * mb)
        XCTAssertEqual(policy.mimeByPartType["image"], ["image/jpeg"])
    }

    func testViolationDetectsOversizedFileTotalAndCount() {
        let policy = UploadPolicy(
            maxTotalSizeMB: 40, maxAttachmentsPerMessage: 3,
            maxSizeMBByPartType: ["image": 30, "video": 100, "audio": 20, "file": 50]
        )
        XCTAssertNil(policy.violation(for: [(.image, 30 * mb), (.file, 10 * mb)]))
        XCTAssertEqual(
            policy.violation(for: [(.image, 30 * mb + 1)]),
            .fileTooLarge(partType: .image, maxMB: 30)
        )
        XCTAssertEqual(policy.violation(for: [(.video, 30 * mb), (.file, 20 * mb)]), .totalTooLarge(maxMB: 40))
        XCTAssertEqual(
            policy.violation(for: [(.image, 1), (.image, 1), (.image, 1), (.image, 1)]),
            .tooManyAttachments(maxCount: 3)
        )
    }

    func testNegativeAttachmentLimitMeansUnlimited() {
        XCTAssertNil(UploadPolicy.fallback.violation(for: Array(repeating: (MediaPartType.image, Int64(1)), count: 50)))
    }

    func testUploadPolicyEndpointPath() {
        XCTAssertEqual(MediaAPIEndpoint.uploadPolicy.path, "/system/upload-policy")
    }
}
