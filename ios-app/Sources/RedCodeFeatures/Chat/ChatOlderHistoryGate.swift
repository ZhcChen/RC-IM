import Foundation

/// 上拉加载更早历史的触发闸门（017）：纯函数，便于单测。
///
/// 时间线顶部哨兵行出现即“滚到了已加载消息的顶部”（消息列表倒排，哨兵在列表末尾，首屏不会先出现）。
/// 首屏定位完成、没有跳转在进行时才允许触发：定位 / 跳转途中扫过顶部不算。
public enum ChatOlderHistoryGate {
    public struct Input: Equatable, Sendable {
        public var isLoadingOlder = false
        public var isViewingContext = false
        public var olderState: ChatOlderHistoryState = .exhausted
        public var controllerIsLoading = false
        /// 首屏定位（未读锚点）已完成。
        public var anchorResolved = true
        public var jumpInProgress = false
        public var highlightInProgress = false
        public var hasToken = true
        public var hasAnchorMessage = true

        public init() {}
    }

    public static func mayLoad(_ input: Input) -> Bool {
        guard !input.isLoadingOlder, !input.isViewingContext, !input.controllerIsLoading else { return false }
        guard input.olderState == .more || input.olderState == .failed else { return false }
        guard input.anchorResolved else { return false }
        guard !input.jumpInProgress, !input.highlightInProgress else { return false }
        return input.hasToken && input.hasAnchorMessage
    }
}
