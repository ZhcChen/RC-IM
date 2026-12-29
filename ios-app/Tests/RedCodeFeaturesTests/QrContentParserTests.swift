import XCTest
@testable import RedCodeFeatures

final class QrContentParserTests: XCTestCase {
    private let uuid = "123e4567-e89b-12d3-a456-426614174000"

    func testParsesUserPayloadCaseInsensitively() {
        XCTAssertEqual(QrContentParser.parse("redcode-im://user/\(uuid)"), .user(userID: uuid))
        XCTAssertEqual(
            QrContentParser.parse("  REDCODE-IM://USER/\(uuid.uppercased())\n"),
            .user(userID: uuid)
        )
    }

    func testRejectsUserPayloadWithInvalidId() {
        XCTAssertEqual(QrContentParser.parse("redcode-im://user/not-a-uuid"), .unknown)
        XCTAssertEqual(QrContentParser.parse("redcode-im://user/\(uuid)extra"), .unknown)
        XCTAssertEqual(QrContentParser.parse("redcode-im://user/"), .unknown)
    }

    func testParsesGroupPayload() {
        XCTAssertEqual(QrContentParser.parse("redcode-im://group/\(uuid)"), .group(code: uuid))
        XCTAssertEqual(QrContentParser.parse("redcode-im://group/abc"), .unknown)
    }

    func testLoginSessionExtractsFirstUUIDFromAnyText() {
        XCTAssertEqual(QrContentParser.parse(uuid.uppercased()), .loginSession(qrID: uuid))
        XCTAssertEqual(
            QrContentParser.parse("https://example.test/login?qr=\(uuid)&x=1"),
            .loginSession(qrID: uuid)
        )
    }

    func testUnknownForEmptyAndForeignContent() {
        XCTAssertEqual(QrContentParser.parse(nil), .unknown)
        XCTAssertEqual(QrContentParser.parse("   "), .unknown)
        XCTAssertEqual(QrContentParser.parse("https://example.test/hello"), .unknown)
        XCTAssertEqual(QrContentParser.parse("WIFI:T:WPA;S:x;P:y;;"), .unknown)
    }

    func testPayloadGeneratorRoundTripsAndRejectsInvalidIds() {
        let payload = QrContentParser.userPayload(userID: uuid.uppercased())
        XCTAssertEqual(payload, "redcode-im://user/\(uuid)")
        XCTAssertEqual(QrContentParser.parse(payload), .user(userID: uuid))
        XCTAssertNil(QrContentParser.userPayload(userID: "user-1"))
        XCTAssertEqual(
            QrContentParser.parse(QrContentParser.groupPayload(groupID: uuid)),
            .group(code: uuid)
        )
        XCTAssertNil(QrContentParser.groupPayload(groupID: ""))
    }

    func testImageCodecGeneratesDecodableQRCode() throws {
        let payload = try XCTUnwrap(QrContentParser.userPayload(userID: uuid))
        let image = try XCTUnwrap(QrImageCodec.makeQRCode(payload: payload, sizePx: 480))
        XCTAssertGreaterThanOrEqual(image.width, 480)
        XCTAssertEqual(image.width, image.height)
        XCTAssertEqual(QrImageCodec.decode(image), payload)
    }

    func testImageCodecRejectsEmptyPayloadOrSize() {
        XCTAssertNil(QrImageCodec.makeQRCode(payload: "", sizePx: 100))
        XCTAssertNil(QrImageCodec.makeQRCode(payload: "x", sizePx: 0))
    }
}
