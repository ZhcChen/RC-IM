import SwiftUI

#if canImport(UIKit)
import UIKit

/// 收起当前键盘（发给第一响应者 `resignFirstResponder`）。
@MainActor
func hideKeyboard() {
    UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil)
}

extension View {
    /// 拖动滚动时交互式收起键盘（iOS 16+；iOS 15 没有对应修饰符，靠点击空白处收起）。
    @ViewBuilder
    func v4DismissesKeyboardOnScroll() -> some View {
        if #available(iOS 16.0, *) {
            scrollDismissesKeyboard(.interactively)
        } else {
            self
        }
    }
}
#else
@MainActor
func hideKeyboard() {}

extension View {
    func v4DismissesKeyboardOnScroll() -> some View { self }
}
#endif
