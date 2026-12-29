import Foundation

/// 扫码登录与用户名片接口，对照 Android `data/qr/QRAPIEndpoint.kt` 与 `routes.rs`。
public enum QRAPIEndpoint: Sendable {
    public static func session(qrID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/auth/qr/sessions/\(qrID)")
    }

    public static func cancel(qrID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/auth/qr/sessions/\(qrID)/cancel")
    }

    public static func confirm(qrID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/auth/qr/sessions/\(qrID)/confirm")
    }

    public static func userCard(userID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/users/\(userID)/card")
    }
}
