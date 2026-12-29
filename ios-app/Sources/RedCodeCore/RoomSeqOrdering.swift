import Foundation

/// 房间消息的显示顺序（017 D6）：有序号的消息之间按 `room_seq`（提交顺序）排，
/// 没有序号的消息（旧缓存、本地待发、旧服务端）按 `(时间, id)` 排。
///
/// 做法：先全体按 `(时间, id)` 排好，再把“有序号的那些位置”按序号重新分配——无序号的消息位置不变，
/// 有序号的消息彼此一定是序号序。全序、可传递，不会因时间与序号在毫秒级窗口里互相矛盾而产生环。
public enum RoomSeqOrdering {
    public static func sorted<T>(
        _ items: [T],
        timestamp: (T) -> Date,
        id: (T) -> String,
        seq: (T) -> Int64?
    ) -> [T] {
        var result = items.sorted {
            let (lt, rt) = (timestamp($0), timestamp($1))
            return lt != rt ? lt < rt : id($0) < id($1)
        }
        let slots = result.indices.filter { seq(result[$0]) != nil }
        guard slots.count > 1 else { return result }
        let reordered = slots.map { result[$0] }.sorted {
            let (ls, rs) = (seq($0) ?? 0, seq($1) ?? 0)
            return ls != rs ? ls < rs : id($0) < id($1)
        }
        for (slot, item) in zip(slots, reordered) { result[slot] = item }
        return result
    }
}
