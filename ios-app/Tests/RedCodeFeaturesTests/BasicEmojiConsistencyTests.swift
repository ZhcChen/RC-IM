import Foundation
import XCTest
@testable import RedCodeFeatures

/// 基础表情与三端统一清单 `config/client/basic-emoji.json` 完全一致（含顺序）。
final class BasicEmojiConsistencyTests: XCTestCase {
    func testBuiltInEmojiMatchesSharedList() throws {
        var directory = URL(fileURLWithPath: "\(#filePath)").deletingLastPathComponent()
        let relative = "config/client/basic-emoji.json"
        while directory.path != "/" {
            let candidate = directory.appendingPathComponent(relative)
            if FileManager.default.fileExists(atPath: candidate.path) {
                let data = try Data(contentsOf: candidate)
                let root = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
                let shared = try XCTUnwrap(root["emoji"] as? [String])
                XCTAssertEqual(redCodeBuiltInEmoji, shared)
                XCTAssertEqual(Set(redCodeBuiltInEmoji).count, redCodeBuiltInEmoji.count)
                return
            }
            directory.deleteLastPathComponent()
        }
        XCTFail("未找到 \(relative)")
    }
}
