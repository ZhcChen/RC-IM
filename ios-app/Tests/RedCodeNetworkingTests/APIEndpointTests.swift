import XCTest
@testable import RedCodeCore
@testable import RedCodeNetworking

final class APIEndpointTests: XCTestCase {
    func testBuildsEndpointURLFromEnvironment() throws {
        let environment = RedCodeEnvironment.simulatorDevelopment()
        let endpoint = APIEndpoint(
            path: "/chats",
            queryItems: [URLQueryItem(name: "limit", value: "20")]
        )

        let url = try endpoint.url(in: environment)

        XCTAssertEqual(url.absoluteString, "http://127.0.0.1:8010/chats?limit=20")
    }

    func testRejectsEmptyEndpointPath() {
        let environment = RedCodeEnvironment.simulatorDevelopment()
        let endpoint = APIEndpoint(path: "")

        XCTAssertThrowsError(try endpoint.url(in: environment)) { error in
            XCTAssertEqual(
                error as? RedCodeError,
                .configuration("API endpoint path cannot be empty")
            )
        }
    }

    func testWebSocketConfigurationUsesEnvironmentURL() {
        let environment = RedCodeEnvironment.simulatorDevelopment()
        let configuration = WebSocketConfiguration(
            environment: environment,
            accessToken: "token"
        )

        XCTAssertEqual(configuration.url.absoluteString, "ws://127.0.0.1:8010/ws")
        XCTAssertEqual(configuration.format, "proto2")
        XCTAssertEqual(configuration.format, WebSocketConfiguration.protobuf2Format)
        XCTAssertEqual(configuration.handshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=proto2")
        XCTAssertEqual(configuration.protobuf2HandshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=proto2")
        XCTAssertEqual(configuration.protobufHandshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=proto")
        XCTAssertEqual(configuration.jsonHandshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=json")
        XCTAssertEqual(configuration.accessToken, "token")
        XCTAssertTrue(configuration.reconnectsAutomatically)
    }

    func testWebSocketConfigurationHonorsExplicitJSONFormat() {
        let configuration = WebSocketConfiguration(
            environment: .simulatorDevelopment(),
            accessToken: "token",
            format: WebSocketConfiguration.jsonFormat
        )

        XCTAssertEqual(configuration.handshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=json")
        XCTAssertEqual(
            configuration.handshakeURL(format: "proto").absoluteString,
            "ws://127.0.0.1:8010/ws?format=proto"
        )
    }

    func testWebSocketConfigurationHonorsExplicitProtoFormat() {
        let configuration = WebSocketConfiguration(
            environment: .simulatorDevelopment(),
            accessToken: "token",
            format: WebSocketConfiguration.protobufFormat
        )

        XCTAssertEqual(configuration.handshakeURL.absoluteString, "ws://127.0.0.1:8010/ws?format=proto")
    }
}
