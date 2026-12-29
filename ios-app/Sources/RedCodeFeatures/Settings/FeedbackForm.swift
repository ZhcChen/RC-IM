import Foundation

/// 体验反馈的表单规则，对照 Android `FeedbackScreen`：分类 / 内容（<= 1000）/ 联系方式（<= 120，选填）。
/// 分类按 Android 做法合并进内容前缀 `【分类】`（后端 `/feedbacks` 没有独立分类字段）。页面见 `V4FeedbackPage`
/// （011 T031 收尾：v3 `FeedbackSettingsView` 页面已删除，只保留规则常量）。
enum FeedbackForm {
    /// 与 Android `FeedbackCategories` 同值：作为提交到后端的稳定前缀，展示文案另走本地化。
    static let categories: [(value: String, labelKey: String)] = [
        ("体验问题", "mine_feedback_cat_experience"),
        ("功能建议", "mine_feedback_cat_suggestion"),
        ("性能问题", "mine_feedback_cat_performance"),
        ("其他", "mine_feedback_cat_other"),
    ]
    static let maxContentLength = 1_000
    static let maxContactLength = 120
}
