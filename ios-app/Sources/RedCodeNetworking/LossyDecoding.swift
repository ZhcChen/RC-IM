import Foundation
import os

private let lossyDecodingLogger = Logger(subsystem: "com.redcode.im", category: "LossyDecoding")

/// 逐条容错的数组解码（FR-050）：单个元素解码失败时跳过该元素并记日志，其余元素照常返回。
///
/// 日志只记录元素类型、下标与错误种类/字段路径，不含消息正文等用户内容。
/// 根节点不是数组时仍然抛错（整个响应结构不对，不属于“单条坏数据”）。
public struct LossyDecodableArray<Element: Decodable>: Decodable {
    public let elements: [Element]
    /// 被跳过的元素数量（测试与诊断用）。
    public let skippedCount: Int

    public init(elements: [Element], skippedCount: Int = 0) {
        self.elements = elements
        self.skippedCount = skippedCount
    }

    public init(from decoder: Decoder) throws {
        var container = try decoder.unkeyedContainer()
        var elements: [Element] = []
        var skipped = 0
        if let count = container.count { elements.reserveCapacity(count) }
        while !container.isAtEnd {
            let index = container.currentIndex
            do {
                elements.append(try container.decode(Element.self))
            } catch {
                skipped += 1
                LossyDecodingDiagnostics.logSkipped(element: Element.self, index: index, error: error)
                // 解码失败时游标不前进，必须消费掉这个元素，否则死循环。
                if (try? container.decode(DiscardedElement.self)) == nil {
                    break
                }
            }
        }
        self.elements = elements
        self.skippedCount = skipped
    }
}

extension LossyDecodableArray: Sendable where Element: Sendable {}

/// 任意 JSON 值都能“解码”成功的占位，用来跳过坏元素。
private struct DiscardedElement: Decodable {
    init(from decoder: Decoder) throws {}
}

public extension KeyedDecodingContainer {
    /// 可选数组字段的逐条容错解码：字段缺失、为 null 或整体不是数组时返回 nil；坏元素跳过。
    func decodeLossyArrayIfPresent<Element: Decodable>(_ type: Element.Type, forKey key: Key) -> [Element]? {
        guard contains(key), (try? decodeNil(forKey: key)) == false else { return nil }
        do {
            return try decode(LossyDecodableArray<Element>.self, forKey: key).elements
        } catch {
            LossyDecodingDiagnostics.logSkipped(element: [Element].self, index: nil, error: error)
            return nil
        }
    }
}

enum LossyDecodingDiagnostics {
    static func logSkipped(element: Any.Type, index: Int?, error: Error) {
        let position = index.map(String.init) ?? "-"
        lossyDecodingLogger.warning(
            "跳过无法解析的 \(String(describing: element), privacy: .public) 元素 index=\(position, privacy: .public) reason=\(describe(error), privacy: .public)"
        )
    }

    /// 只描述错误种类与字段路径；不输出 debugDescription，避免带出服务端原始值。
    static func describe(_ error: Error) -> String {
        guard let decodingError = error as? DecodingError else {
            return String(describing: type(of: error))
        }
        func path(_ context: DecodingError.Context) -> String {
            context.codingPath.map { $0.intValue.map(String.init) ?? $0.stringValue }.joined(separator: ".")
        }
        switch decodingError {
        case .keyNotFound(let key, let context):
            return "keyNotFound(\(key.stringValue)) at \(path(context))"
        case .typeMismatch(_, let context):
            return "typeMismatch at \(path(context))"
        case .valueNotFound(_, let context):
            return "valueNotFound at \(path(context))"
        case .dataCorrupted(let context):
            return "dataCorrupted at \(path(context))"
        @unknown default:
            return "unknownDecodingError"
        }
    }
}
