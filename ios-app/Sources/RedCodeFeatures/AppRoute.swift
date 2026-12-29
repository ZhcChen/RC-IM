public enum AppRoute: Hashable, Sendable {
    case login
    case resetPassword
    case chat(roomID: String)
    case contact(userID: String)
    case groupSettings(roomID: String)
    case settings
    case mine

    /// 路由所在的底部 Tab；登录前的路由不属于任何 Tab。
    /// v3 的 `discover` 路由随“发现”Tab 一起取消（入口归属见 `V4ShellEntryMigration`）。
    public var tab: AppTab? {
        switch self {
        case .login, .resetPassword:
            nil
        case .chat, .groupSettings:
            .chats
        case .contact:
            .contacts
        case .settings:
            .settings
        case .mine:
            .mine
        }
    }
}
