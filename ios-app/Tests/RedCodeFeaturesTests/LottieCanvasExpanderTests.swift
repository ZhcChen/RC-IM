import XCTest
@testable import RedCodeFeatures

final class LottieCanvasExpanderTests: XCTestCase {
    func testExpandsCanvasPrecompsAndShiftsContent() throws {
        let json: [String: Any] = [
            "w": 64.0, "h": 64.0,
            "layers": [
                ["ty": 0, "w": 64.0, "h": 64.0, "refId": "sil", "ks": ["p": ["k": [0.0, 1.3, 0.0]]]],
                ["ty": 4, "ks": ["p": ["k": [[ "t": 0, "s": [32.0, 32.0, 0.0], "e": [32.0, 30.0, 0.0] ]]]]],
            ],
            "assets": [["id": "sil", "layers": [["ty": 4, "ks": ["p": ["k": [0.0, 0.0, 0.0]]]]]]],
        ]
        let data = try JSONSerialization.data(withJSONObject: json)
        let out = try XCTUnwrap(LottieCanvasExpander.expand(data, margin: 12))
        let root = try XCTUnwrap(JSONSerialization.jsonObject(with: out) as? [String: Any])
        XCTAssertEqual(root["w"] as? Double, 88)
        let layers = try XCTUnwrap(root["layers"] as? [[String: Any]])
        // 预合成：范围外扩，自身位置不动。
        XCTAssertEqual(layers[0]["w"] as? Double, 88)
        XCTAssertEqual(((layers[0]["ks"] as? [String: Any])?["p"] as? [String: Any])?["k"] as? [Double], [0, 1.3, 0])
        // 根层形状图层：关键帧起止都平移。
        let frame = try XCTUnwrap((((layers[1]["ks"] as? [String: Any])?["p"] as? [String: Any])?["k"] as? [[String: Any]])?.first)
        XCTAssertEqual(frame["s"] as? [Double], [44, 44, 0])
        XCTAssertEqual(frame["e"] as? [Double], [44, 42, 0])
        // 预合成资产内的图层平移，最终画面与原来相对位置一致。
        let asset = try XCTUnwrap((root["assets"] as? [[String: Any]])?.first?["layers"] as? [[String: Any]])
        XCTAssertEqual(((asset[0]["ks"] as? [String: Any])?["p"] as? [String: Any])?["k"] as? [Double], [12, 12, 0])
        XCTAssertEqual(LottieCanvasExpander.scale, 88.0 / 64.0, accuracy: 0.0001)
    }
}
