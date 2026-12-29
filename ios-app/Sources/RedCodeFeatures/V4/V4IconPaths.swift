// 由 ios-app/scripts/gen-v4-icon-paths.py 生成，勿手改。
// 来源：ios-app/App/Assets.xcassets/V4Icons（ui-v4/scripts/gen-icons.mjs 产物）。
// 重新生成：python3 ios-app/scripts/gen-v4-icon-paths.py（校验：加 --check）。

/// v4 图标路径（viewBox 24）。`filled` 为原型 `fill="currentColor"` 的部件：同时填充与描边。
enum V4IconPaths {
    struct Element: Sendable, Equatable {
        let d: String
        let filled: Bool
    }

    static let all: [String: [Element]] = [
        "alert": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M12 7.5 v5.5 M12 16.4 v0.2", filled: false),
        ],
        "archive": [
            Element(d: "M5 4.5 H19 A1.5 1.5 0 0 1 20.5 6 V7.5 A1.5 1.5 0 0 1 19 9 H5 A1.5 1.5 0 0 1 3.5 7.5 V6 A1.5 1.5 0 0 1 5 4.5 Z", filled: false),
            Element(d: "M5 9 v9.5 a1.5 1.5 0 0 0 1.5 1.5 h11 a1.5 1.5 0 0 0 1.5 -1.5 V9 M10 13 h4", filled: false),
        ],
        "arrow_up": [
            Element(d: "m6 15 l6 -6 l6 6", filled: false),
        ],
        "at": [
            Element(d: "M8.4 12 A3.6 3.6 0 1 0 15.6 12 A3.6 3.6 0 1 0 8.4 12 Z", filled: false),
            Element(d: "M15.6 8.5 v5 a2.6 2.6 0 0 0 5.2 0 V12 a8.8 8.8 0 1 0 -3.4 6.9", filled: false),
        ],
        "back": [
            Element(d: "M15 5 L8 12 l7 7", filled: false),
        ],
        "backspace": [
            Element(d: "M8.5 5.5 H19 a2 2 0 0 1 2 2 v9 a2 2 0 0 1 -2 2 H8.5 L3 12 Z", filled: false),
            Element(d: "m11 9.5 l5 5 M16 9.5 l-5 5", filled: false),
        ],
        "bell": [
            Element(d: "M6 14.6 V9.6 a6 6 0 0 1 12 0 v5 l1.5 2 h-15 Z M10 19.1 a2.2 2.2 0 0 0 4 0", filled: false),
        ],
        "bookmark": [
            Element(d: "M6.5 4.5 h11 v15 L12 15.5 l-5.5 4 Z", filled: false),
        ],
        "camera": [
            Element(d: "M4 8 h3 l1.5 -2.5 h7 L17 8 h3 v11 H4 Z", filled: false),
            Element(d: "M8.5 13 A3.5 3.5 0 1 0 15.5 13 A3.5 3.5 0 1 0 8.5 13 Z", filled: false),
        ],
        "card": [
            Element(d: "M5.5 5.5 H18.5 A2.5 2.5 0 0 1 21 8 V16 A2.5 2.5 0 0 1 18.5 18.5 H5.5 A2.5 2.5 0 0 1 3 16 V8 A2.5 2.5 0 0 1 5.5 5.5 Z", filled: false),
            Element(d: "M3 10 h18 M7 15 h4", filled: false),
        ],
        "chats": [
            Element(d: "M4 19.25 V7.75 a3 3 0 0 1 3 -3 h10 a3 3 0 0 1 3 3 v7 a3 3 0 0 1 -3 3 H8.5 Z", filled: false),
        ],
        "check": [
            Element(d: "m5 12.5 l4 4 L19 7", filled: false),
        ],
        "check_circle": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m8.3 12.2 l2.6 2.6 l4.9 -5.4", filled: false),
        ],
        "checks": [
            Element(d: "m2.5 12.5 l4 4 L16 7", filled: false),
            Element(d: "m11 16.5 l1 0 L21.5 7", filled: false),
        ],
        "clip": [
            Element(d: "m20 11.5 l-8.5 8.5 a5 5 0 0 1 -7 -7 L13 4.5 a3.4 3.4 0 0 1 4.8 4.8 l-8.4 8.4 a1.7 1.7 0 0 1 -2.4 -2.4 L14.5 7.8", filled: false),
        ],
        "clock": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M12 7.5 V12 l3 2", filled: false),
        ],
        "close": [
            Element(d: "M6 6 l12 12 M18 6 L6 18", filled: false),
        ],
        "copy": [
            Element(d: "M10.5 8 H17.5 A2.5 2.5 0 0 1 20 10.5 V17.5 A2.5 2.5 0 0 1 17.5 20 H10.5 A2.5 2.5 0 0 1 8 17.5 V10.5 A2.5 2.5 0 0 1 10.5 8 Z", filled: false),
            Element(d: "M16 8 V6 a2 2 0 0 0 -2 -2 H6 a2 2 0 0 0 -2 2 v8 a2 2 0 0 0 2 2 h2", filled: false),
        ],
        "crown": [
            Element(d: "m4 8 l4 3.5 L12 5 l4 6.5 L20 8 l-1.5 10.5 h-13 Z", filled: false),
        ],
        "ct_block": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m6 6 l12 12", filled: false),
        ],
        "ct_flag": [
            Element(d: "M5.5 20.5 v-16 M5.5 4.5 h11 l-2.2 4 l2.2 4 h-11", filled: false),
        ],
        "ct_laptop": [
            Element(d: "M6.5 5.5 H17.5 A1.5 1.5 0 0 1 19 7 V13.5 A1.5 1.5 0 0 1 17.5 15 H6.5 A1.5 1.5 0 0 1 5 13.5 V7 A1.5 1.5 0 0 1 6.5 5.5 Z", filled: false),
            Element(d: "M3 18.5 h18", filled: false),
        ],
        "ct_phone": [
            Element(d: "M9.5 3 H14.5 A2.5 2.5 0 0 1 17 5.5 V18.5 A2.5 2.5 0 0 1 14.5 21 H9.5 A2.5 2.5 0 0 1 7 18.5 V5.5 A2.5 2.5 0 0 1 9.5 3 Z", filled: false),
            Element(d: "M10.5 17.8 h3", filled: false),
        ],
        "ct_pin": [
            Element(d: "M12 20.5 s-6.5 -5.4 -6.5 -10.8 a6.5 6.5 0 0 1 13 0 c0 5.4 -6.5 10.8 -6.5 10.8 Z", filled: false),
            Element(d: "M9.7 9.8 A2.3 2.3 0 1 0 14.3 9.8 A2.3 2.3 0 1 0 9.7 9.8 Z", filled: false),
        ],
        "ct_refresh": [
            Element(d: "M19.5 12 a7.5 7.5 0 1 1 -2.2 -5.3", filled: false),
            Element(d: "M19.6 4.2 v4.3 h-4.3", filled: false),
        ],
        "ct_scan": [
            Element(d: "M4 8.5 V6.5 A2.5 2.5 0 0 1 6.5 4 h2 M15.5 4 h2 A2.5 2.5 0 0 1 20 6.5 v2 M20 15.5 v2 a2.5 2.5 0 0 1 -2.5 2.5 h-2 M8.5 20 h-2 A2.5 2.5 0 0 1 4 17.5 v-2 M7 12 h10", filled: false),
        ],
        "ct_share": [
            Element(d: "M12 14.5 V4 M8 7.8 L12 4 l4 3.8", filled: false),
            Element(d: "M5 12 v6.5 A1.5 1.5 0 0 0 6.5 20 h11 a1.5 1.5 0 0 0 1.5 -1.5 V12", filled: false),
        ],
        "ct_torch": [
            Element(d: "M7.5 3.5 h9 v3.2 L14 10.5 v10 h-4 v-10 L7.5 6.7 Z", filled: false),
            Element(d: "M7.5 6.7 h9 M12 13.5 v2", filled: false),
        ],
        "ct_user_check": [
            Element(d: "M6 8 A4 4 0 1 0 14 8 A4 4 0 1 0 6 8 Z", filled: false),
            Element(d: "M3 20 c1 -3.6 3.8 -5.6 7 -5.6 c1.4 0 2.7 0.4 3.8 1 M15 17.3 l2 2 l4 -4.2", filled: false),
        ],
        "data": [
            Element(d: "M12 4 v11 M7.5 10.5 L12 15 l4.5 -4.5 M5 19.5 h14", filled: false),
        ],
        "devices": [
            Element(d: "M4.5 5 H14.5 A1.5 1.5 0 0 1 16 6.5 V13.5 A1.5 1.5 0 0 1 14.5 15 H4.5 A1.5 1.5 0 0 1 3 13.5 V6.5 A1.5 1.5 0 0 1 4.5 5 Z", filled: false),
            Element(d: "M6.5 19 h6 M9.5 15 v4", filled: false),
            Element(d: "M18 9 H20.5 A1 1 0 0 1 21.5 10 V18 A1 1 0 0 1 20.5 19 H18 A1 1 0 0 1 17 18 V10 A1 1 0 0 1 18 9 Z", filled: false),
        ],
        "down": [
            Element(d: "m6 9 l6 6 l6 -6", filled: false),
        ],
        "download": [
            Element(d: "M12 4 v11 M7.5 10.5 L12 15 l4.5 -4.5", filled: false),
            Element(d: "M5 19.5 h14", filled: false),
        ],
        "dp_ban": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m6 6 l12 12", filled: false),
        ],
        "dp_book": [
            Element(d: "M6 3.5 h11.5 a1 1 0 0 1 1 1 v15 a1 1 0 0 1 -1 1 H6 a1.5 1.5 0 0 1 -1.5 -1.5 v-14 A1.5 1.5 0 0 1 6 3.5 Z", filled: false),
            Element(d: "M9 10 A2.5 2.5 0 1 0 14 10 A2.5 2.5 0 1 0 9 10 Z", filled: false),
            Element(d: "M8 16 c0.6 -1.6 2 -2.5 3.5 -2.5 s2.9 0.9 3.5 2.5", filled: false),
        ],
        "dp_check_circle": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m8.3 12.3 l2.6 2.6 l4.9 -5.1", filled: false),
        ],
        "dp_download": [
            Element(d: "M12 4 v11.5 M7.5 11 L12 15.5 l4.5 -4.5", filled: false),
            Element(d: "M4.5 15 v3.5 a2 2 0 0 0 2 2 h11 a2 2 0 0 0 2 -2 V15", filled: false),
        ],
        "dp_flag": [
            Element(d: "M5.5 21 V4.5", filled: false),
            Element(d: "M5.5 5 c4 -2.2 6.5 1.8 13 0 v8.5 c-6.5 1.8 -9 -2.2 -13 0", filled: false),
        ],
        "dp_grip": [
            Element(d: "M7.8 7 A1.2 1.2 0 1 0 10.2 7 A1.2 1.2 0 1 0 7.8 7 Z", filled: true),
            Element(d: "M13.8 7 A1.2 1.2 0 1 0 16.2 7 A1.2 1.2 0 1 0 13.8 7 Z", filled: true),
            Element(d: "M7.8 12 A1.2 1.2 0 1 0 10.2 12 A1.2 1.2 0 1 0 7.8 12 Z", filled: true),
            Element(d: "M13.8 12 A1.2 1.2 0 1 0 16.2 12 A1.2 1.2 0 1 0 13.8 12 Z", filled: true),
            Element(d: "M7.8 17 A1.2 1.2 0 1 0 10.2 17 A1.2 1.2 0 1 0 7.8 17 Z", filled: true),
            Element(d: "M13.8 17 A1.2 1.2 0 1 0 16.2 17 A1.2 1.2 0 1 0 13.8 17 Z", filled: true),
        ],
        "dp_key": [
            Element(d: "M3.5 15 A4.5 4.5 0 1 0 12.5 15 A4.5 4.5 0 1 0 3.5 15 Z", filled: false),
            Element(d: "m11.2 11.8 l8.3 -8.3 M16.5 6.5 l2.5 2.5 M14 9 l2 2", filled: false),
        ],
        "dp_list": [
            Element(d: "M9 6.5 h11 M9 12 h11 M9 17.5 h11", filled: false),
            Element(d: "M3.8 6.5 A1 1 0 1 0 5.8 6.5 A1 1 0 1 0 3.8 6.5 Z", filled: true),
            Element(d: "M3.8 12 A1 1 0 1 0 5.8 12 A1 1 0 1 0 3.8 12 Z", filled: true),
            Element(d: "M3.8 17.5 A1 1 0 1 0 5.8 17.5 A1 1 0 1 0 3.8 17.5 Z", filled: true),
        ],
        "dp_mega": [
            Element(d: "M4 10 v4 h3 l7 4.5 v-13 L7 10 Z", filled: false),
            Element(d: "M17.5 9 a4 4 0 0 1 0 6", filled: false),
        ],
        "dp_minus": [
            Element(d: "M6 12 h12", filled: false),
        ],
        "dp_monitor": [
            Element(d: "M5 4.5 H19 A2 2 0 0 1 21 6.5 V14.5 A2 2 0 0 1 19 16.5 H5 A2 2 0 0 1 3 14.5 V6.5 A2 2 0 0 1 5 4.5 Z", filled: false),
            Element(d: "M9 20.5 h6 M12 16.5 v4", filled: false),
        ],
        "dp_net": [
            Element(d: "M2.5 9 a14 14 0 0 1 19 0", filled: false),
            Element(d: "M5.5 12.5 a9.5 9.5 0 0 1 13 0", filled: false),
            Element(d: "M8.8 16 a5 5 0 0 1 6.4 0", filled: false),
            Element(d: "M11 19.2 A1 1 0 1 0 13 19.2 A1 1 0 1 0 11 19.2 Z", filled: true),
        ],
        "dp_phone": [
            Element(d: "M9 3 H15 A2.5 2.5 0 0 1 17.5 5.5 V18.5 A2.5 2.5 0 0 1 15 21 H9 A2.5 2.5 0 0 1 6.5 18.5 V5.5 A2.5 2.5 0 0 1 9 3 Z", filled: false),
            Element(d: "M11 17.5 h2", filled: false),
        ],
        "dp_refresh": [
            Element(d: "M19.5 12 a7.5 7.5 0 1 1 -2.2 -5.3", filled: false),
            Element(d: "M19.5 4.5 v4 h-4", filled: false),
        ],
        "dp_rules": [
            Element(d: "M6 3.5 h12 v17 H6 Z", filled: false),
            Element(d: "M9 8 h6 M9 12 h6 M9 16 h3.5", filled: false),
        ],
        "dp_share": [
            Element(d: "M4 12 A2.5 2.5 0 1 0 9 12 A2.5 2.5 0 1 0 4 12 Z", filled: false),
            Element(d: "M15 6 A2.5 2.5 0 1 0 20 6 A2.5 2.5 0 1 0 15 6 Z", filled: false),
            Element(d: "M15 18 A2.5 2.5 0 1 0 20 18 A2.5 2.5 0 1 0 15 18 Z", filled: false),
            Element(d: "m8.7 10.8 l6.6 -3.6 M8.7 13.2 l6.6 3.6", filled: false),
        ],
        "dp_text": [
            Element(d: "M4 18.5 L8.5 6 l4.5 12.5 M5.6 14 h5.8", filled: false),
            Element(d: "M14.5 18.5 L17.5 10 l3 8.5 M15.5 15.5 h4", filled: false),
        ],
        "dp_up": [
            Element(d: "m6.5 14.5 l5.5 -5.5 l5.5 5.5", filled: false),
        ],
        "dp_upload": [
            Element(d: "M12 15.5 V4 M7.5 8.5 L12 4 l4.5 4.5", filled: false),
            Element(d: "M4.5 15 v3.5 a2 2 0 0 0 2 2 h11 a2 2 0 0 0 2 -2 V15", filled: false),
        ],
        "dp_user_minus": [
            Element(d: "M6 8 A4 4 0 1 0 14 8 A4 4 0 1 0 6 8 Z", filled: false),
            Element(d: "M3 20 c1 -3.6 3.8 -5.6 7 -5.6 c1.4 0 2.7 0.4 3.8 1 M15 17 h6", filled: false),
        ],
        "dp_volume": [
            Element(d: "M4 9.5 v5 h3.5 l5 4 v-13 l-5 4 Z", filled: false),
            Element(d: "M16 9 a4 4 0 0 1 0 6 M18.5 6.5 a7.5 7.5 0 0 1 0 11", filled: false),
        ],
        "edit": [
            Element(d: "M4 20 h4 L19 9 a2.1 2.1 0 0 0 -3 -3 L5 17 v3 Z", filled: false),
        ],
        "eraser_desktop": [
            Element(d: "m9 19.5 l-4.6 -4.6 a1.6 1.6 0 0 1 0 -2.3 l8.2 -8.2 a1.6 1.6 0 0 1 2.3 0 l4.6 4.6 a1.6 1.6 0 0 1 0 2.3 L13 19.5 Z", filled: false),
            Element(d: "M9 19.5 h10.5 M8.5 9.5 l6 6", filled: false),
        ],
        "eraser_mobile": [
            Element(d: "m14.5 4.5 l5 5 l-9 9 H6.5 l-3 -3 a1.4 1.4 0 0 1 0 -2 Z", filled: false),
            Element(d: "m9.5 9.5 l5 5 M11 18.5 h9", filled: false),
        ],
        "expand": [
            Element(d: "M14 4 h6 v6 M10 20 H4 v-6 M20 4 l-7 7 M4 20 l7 -7", filled: false),
        ],
        "eye": [
            Element(d: "M2.5 12 S6 5.5 12 5.5 S21.5 12 21.5 12 S18 18.5 12 18.5 S2.5 12 2.5 12 Z", filled: false),
            Element(d: "M9 12 A3 3 0 1 0 15 12 A3 3 0 1 0 9 12 Z", filled: false),
        ],
        "eye_off": [
            Element(d: "M3.5 3.5 L20.5 20.5", filled: false),
            Element(d: "M10.4 5.7 c0.5 -0.1 1 -0.2 1.6 -0.2 c6 0 9.5 6.5 9.5 6.5 a16 16 0 0 1 -3 3.7", filled: false),
            Element(d: "M6.8 6.9 C4.1 8.6 2.5 12 2.5 12 S6 18.5 12 18.5 c1.6 0 3 -0.4 4.2 -1.1", filled: false),
            Element(d: "M9.9 9.9 a3 3 0 0 0 4.2 4.2", filled: false),
        ],
        "file": [
            Element(d: "M6.5 3.5 h6.5 L17.5 8 v12.5 H6.5 Z", filled: false),
            Element(d: "M13 3.5 V8 H17.5", filled: false),
        ],
        "flag_desktop": [
            Element(d: "M6 21 V4.5 M6 5 h11 l-2.5 4 l2.5 4 H6", filled: false),
        ],
        "flag_mobile": [
            Element(d: "M6 20.5 V4.5 M6 4.5 h11 l-2 4 l2 4 H6", filled: false),
        ],
        "folder": [
            Element(d: "M3.5 7 a2 2 0 0 1 2 -2 h4 l2 2.5 h7 a2 2 0 0 1 2 2 V17 a2 2 0 0 1 -2 2 h-13 a2 2 0 0 1 -2 -2 Z", filled: false),
        ],
        "forward": [
            Element(d: "M14 5.5 l6 6 l-6 6", filled: false),
            Element(d: "M19.5 11.5 H10 a6 6 0 0 0 -6 6 v1", filled: false),
        ],
        "globe": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M3.5 12 h17 M12 3.5 c2.5 2.6 3.5 5.4 3.5 8.5 s-1 5.9 -3.5 8.5 c-2.5 -2.6 -3.5 -5.4 -3.5 -8.5 s1 -5.9 3.5 -8.5 Z", filled: false),
        ],
        "grip": [
            Element(d: "M6 9.5 h12 M6 14.5 h12", filled: false),
        ],
        "help": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M9.6 9.5 a2.5 2.5 0 0 1 4.8 0.9 c0 1.7 -2.4 2.2 -2.4 3.6 M12 16.8 v0.2", filled: false),
        ],
        "history": [
            Element(d: "M4.5 12 a7.5 7.5 0 1 0 2.2 -5.3 L4.5 9", filled: false),
            Element(d: "M4.5 4.5 V9 H9 M12 8 v4 l2.8 2", filled: false),
        ],
        "image": [
            Element(d: "M6.5 4.5 H17.5 A3 3 0 0 1 20.5 7.5 V16.5 A3 3 0 0 1 17.5 19.5 H6.5 A3 3 0 0 1 3.5 16.5 V7.5 A3 3 0 0 1 6.5 4.5 Z", filled: false),
            Element(d: "M7.3 9.5 A1.7 1.7 0 1 0 10.7 9.5 A1.7 1.7 0 1 0 7.3 9.5 Z", filled: false),
            Element(d: "m4 17 l5 -4.5 l4 3.5 l3 -2.5 l4.5 3.5", filled: false),
        ],
        "image_plus": [
            Element(d: "M6.5 4.5 H17.5 A3 3 0 0 1 20.5 7.5 V16.5 A3 3 0 0 1 17.5 19.5 H6.5 A3 3 0 0 1 3.5 16.5 V7.5 A3 3 0 0 1 6.5 4.5 Z", filled: false),
            Element(d: "M12 8.5 v7 M8.5 12 h7", filled: false),
        ],
        "inbox": [
            Element(d: "M4 13.5 L6.5 5 h11 l2.5 8.5 V19 H4 Z", filled: false),
            Element(d: "M4 13.5 h4.5 l1 2 h5 l1 -2 H20", filled: false),
        ],
        "info": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M12 11 v5.5 M12 7.6 v0.2", filled: false),
        ],
        "key": [
            Element(d: "M4 15.5 A4 4 0 1 0 12 15.5 A4 4 0 1 0 4 15.5 Z", filled: false),
            Element(d: "m10.9 12.6 l8.6 -8.6 M16.5 7 l2.5 2.5 M14 9.5 l2 2", filled: false),
        ],
        "keyboard": [
            Element(d: "M5.5 6 H18.5 A2.5 2.5 0 0 1 21 8.5 V15.5 A2.5 2.5 0 0 1 18.5 18 H5.5 A2.5 2.5 0 0 1 3 15.5 V8.5 A2.5 2.5 0 0 1 5.5 6 Z", filled: false),
            Element(d: "M7 10 h0.01 M10.5 10 h0.01 M14 10 h0.01 M17 10 h0.01 M7 13.5 h0.01 M17 13.5 h0.01 M9.5 14 h5", filled: false),
        ],
        "laptop": [
            Element(d: "M6 5 H18 A1.5 1.5 0 0 1 19.5 6.5 V14 A1.5 1.5 0 0 1 18 15.5 H6 A1.5 1.5 0 0 1 4.5 14 V6.5 A1.5 1.5 0 0 1 6 5 Z", filled: false),
            Element(d: "M2.5 19 h19", filled: false),
        ],
        "link": [
            Element(d: "M10 14 a4 4 0 0 0 5.7 0 l3 -3 a4 4 0 0 0 -5.7 -5.7 l-1 1", filled: false),
            Element(d: "M14 10 a4 4 0 0 0 -5.7 0 l-3 3 a4 4 0 0 0 5.7 5.7 l1 -1", filled: false),
        ],
        "list_pin": [
            Element(d: "M9 6.5 h11 M9 12 h11 M9 17.5 h11", filled: false),
            Element(d: "M3.4 6.5 A1.2 1.2 0 1 0 5.8 6.5 A1.2 1.2 0 1 0 3.4 6.5 Z", filled: true),
            Element(d: "M3.4 12 A1.2 1.2 0 1 0 5.8 12 A1.2 1.2 0 1 0 3.4 12 Z", filled: true),
            Element(d: "M3.4 17.5 A1.2 1.2 0 1 0 5.8 17.5 A1.2 1.2 0 1 0 3.4 17.5 Z", filled: true),
        ],
        "lock": [
            Element(d: "M7.5 10.5 H16.5 A2.5 2.5 0 0 1 19 13 V18 A2.5 2.5 0 0 1 16.5 20.5 H7.5 A2.5 2.5 0 0 1 5 18 V13 A2.5 2.5 0 0 1 7.5 10.5 Z", filled: false),
            Element(d: "M8 10.5 V8 a4 4 0 0 1 8 0 v2.5", filled: false),
        ],
        "logout": [
            Element(d: "M14 4.5 h4 a1.5 1.5 0 0 1 1.5 1.5 v12 a1.5 1.5 0 0 1 -1.5 1.5 h-4 M10 16 l4 -4 l-4 -4 M14 12 H4", filled: false),
        ],
        "mail_desktop": [
            Element(d: "M6 5.5 H18 A2.5 2.5 0 0 1 20.5 8 V16 A2.5 2.5 0 0 1 18 18.5 H6 A2.5 2.5 0 0 1 3.5 16 V8 A2.5 2.5 0 0 1 6 5.5 Z", filled: false),
            Element(d: "m4.5 7 l7.5 6 l7.5 -6", filled: false),
        ],
        "mail_mobile": [
            Element(d: "M5.5 5.5 H18.5 A2.5 2.5 0 0 1 21 8 V16 A2.5 2.5 0 0 1 18.5 18.5 H5.5 A2.5 2.5 0 0 1 3 16 V8 A2.5 2.5 0 0 1 5.5 5.5 Z", filled: false),
            Element(d: "m3.5 7.5 l8.5 6 l8.5 -6", filled: false),
        ],
        "mark_unread_desktop": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M9.4 12 A2.6 2.6 0 1 0 14.6 12 A2.6 2.6 0 1 0 9.4 12 Z", filled: true),
        ],
        "mark_unread_mobile": [
            Element(d: "M4 18.5 V7 a3 3 0 0 1 3 -3 h7 M20 11 v3 a3 3 0 0 1 -3 3 H8.5 Z", filled: false),
            Element(d: "M16 5.5 A2.5 2.5 0 1 0 21 5.5 A2.5 2.5 0 1 0 16 5.5 Z", filled: true),
        ],
        "megaphone": [
            Element(d: "M4.5 10 v4 a1 1 0 0 0 1 1 h2 l8 4.5 v-15 L7.5 9 h-2 a1 1 0 0 0 -1 1 Z", filled: false),
            Element(d: "M18.5 9.5 a3.5 3.5 0 0 1 0 5 M8.5 15 l1.2 4.5", filled: false),
        ],
        "menu": [
            Element(d: "M4 6 h16 M4 12 h16 M4 18 h16", filled: false),
        ],
        "mic": [
            Element(d: "M12 3 H12 A3 3 0 0 1 15 6 V11 A3 3 0 0 1 12 14 H12 A3 3 0 0 1 9 11 V6 A3 3 0 0 1 12 3 Z", filled: false),
            Element(d: "M5.5 11 a6.5 6.5 0 0 0 13 0 M12 17.5 V21", filled: false),
        ],
        "mic_off": [
            Element(d: "M15 10.5 V6 a3 3 0 0 0 -5.6 -1.5 M9 9 v2 a3 3 0 0 0 4.6 2.5", filled: false),
            Element(d: "M5.5 11 a6.5 6.5 0 0 0 10.7 5 M18.5 11 c0 0.8 -0.1 1.5 -0.4 2.2 M12 17.5 V21 M4 4 l16 16", filled: false),
        ],
        "minus_circle": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M8.5 12 h7", filled: false),
        ],
        "monitor": [
            Element(d: "M5 4 H19 A2 2 0 0 1 21 6 V14 A2 2 0 0 1 19 16 H5 A2 2 0 0 1 3 14 V6 A2 2 0 0 1 5 4 Z", filled: false),
            Element(d: "M9 20 h6 M12 16 v4", filled: false),
        ],
        "moon": [
            Element(d: "M20 14.5 A8 8 0 1 1 9.5 4 a6.5 6.5 0 0 0 10.5 10.5 Z", filled: false),
        ],
        "more": [
            Element(d: "M10.6 5 A1.4 1.4 0 1 0 13.4 5 A1.4 1.4 0 1 0 10.6 5 Z", filled: true),
            Element(d: "M10.6 12 A1.4 1.4 0 1 0 13.4 12 A1.4 1.4 0 1 0 10.6 12 Z", filled: true),
            Element(d: "M10.6 19 A1.4 1.4 0 1 0 13.4 19 A1.4 1.4 0 1 0 10.6 19 Z", filled: true),
        ],
        "more_h": [
            Element(d: "M3.6 12 A1.4 1.4 0 1 0 6.4 12 A1.4 1.4 0 1 0 3.6 12 Z", filled: true),
            Element(d: "M10.6 12 A1.4 1.4 0 1 0 13.4 12 A1.4 1.4 0 1 0 10.6 12 Z", filled: true),
            Element(d: "M17.6 12 A1.4 1.4 0 1 0 20.4 12 A1.4 1.4 0 1 0 17.6 12 Z", filled: true),
        ],
        "mute": [
            Element(d: "M9 5.5 A5.5 5.5 0 0 1 17.5 10 v3 l1.5 3 H8 M6.5 9.8 V13 L5 16 h3 M10 19 a2.2 2.2 0 0 0 4 0 M4 4 l16 16", filled: false),
        ],
        "next": [
            Element(d: "m9.5 5 l7 7 l-7 7", filled: false),
        ],
        "palette": [
            Element(d: "M12 3.5 a8.5 8.5 0 1 0 0 17 c1.4 0 2 -1 1.5 -2.2 c-0.6 -1.4 0.3 -2.8 1.8 -2.8 h1.7 a3.5 3.5 0 0 0 3.5 -3.5 A8.5 8.5 0 0 0 12 3.5 Z", filled: false),
            Element(d: "M6.3 11 A1.2 1.2 0 1 0 8.7 11 A1.2 1.2 0 1 0 6.3 11 Z", filled: true),
            Element(d: "M9.3 7.5 A1.2 1.2 0 1 0 11.7 7.5 A1.2 1.2 0 1 0 9.3 7.5 Z", filled: true),
            Element(d: "M13.8 8 A1.2 1.2 0 1 0 16.2 8 A1.2 1.2 0 1 0 13.8 8 Z", filled: true),
        ],
        "pause": [
            Element(d: "M9 6.5 v11 M15 6.5 v11", filled: false),
        ],
        "pencil": [
            Element(d: "M4 19.3 h4 L19 8.3 a2.1 2.1 0 0 0 -3 -3 L5 16.3 v3 Z", filled: false),
            Element(d: "M14 6.3 l3 3", filled: false),
        ],
        "phone": [
            Element(d: "M5.5 3.5 h3 l2 5 l-2.5 1.5 a11 11 0 0 0 6 6 L15.5 13.5 l5 2 v3 a2 2 0 0 1 -2 2 A16 16 0 0 1 3.5 5.5 a2 2 0 0 1 2 -2", filled: false),
        ],
        "pin": [
            Element(d: "m15 4 l5 5 l-3 1 l-4 4 l0.5 4 l-1.5 1.5 l-4 -4 L4 20 M9.5 10.5 L13 7", filled: false),
            Element(d: "m8 11 l5 5", filled: false),
        ],
        "pin_off": [
            Element(d: "m15 4 l5 5 l-3 1 l-4 4 l0.5 4 l-1.5 1.5 l-4 -4 L4 20 M9.5 10.5 L13 7", filled: false),
            Element(d: "M3.5 3.5 l17 17", filled: false),
        ],
        "play": [
            Element(d: "M8 5.5 v13 l10.5 -6.5 Z", filled: true),
        ],
        "plus": [
            Element(d: "M12 5 v14 M5 12 h14", filled: false),
        ],
        "poll": [
            Element(d: "M6 19.5 V10.5 M12 19.5 V4.5 M18 19.5 v-6", filled: false),
        ],
        "qr": [
            Element(d: "M5 4 H9 A1 1 0 0 1 10 5 V9 A1 1 0 0 1 9 10 H5 A1 1 0 0 1 4 9 V5 A1 1 0 0 1 5 4 Z", filled: false),
            Element(d: "M15 4 H19 A1 1 0 0 1 20 5 V9 A1 1 0 0 1 19 10 H15 A1 1 0 0 1 14 9 V5 A1 1 0 0 1 15 4 Z", filled: false),
            Element(d: "M5 14 H9 A1 1 0 0 1 10 15 V19 A1 1 0 0 1 9 20 H5 A1 1 0 0 1 4 19 V15 A1 1 0 0 1 5 14 Z", filled: false),
            Element(d: "M14 14 h2 v2 h-2 z M18 14 h2 M14 18 h2 M18 18 v2 h2", filled: false),
        ],
        "recall": [
            Element(d: "M9 4.75 L4.5 9.25 L9 13.75", filled: false),
            Element(d: "M5 9.25 h9.5 a5 5 0 0 1 0 10 h-2", filled: false),
        ],
        "refresh": [
            Element(d: "M19.5 12 a7.5 7.5 0 1 1 -2.3 -5.4", filled: false),
            Element(d: "M19.5 4.5 v4 h-4", filled: false),
        ],
        "reload": [
            Element(d: "M19 12 a7 7 0 1 1 -2.05 -4.95", filled: false),
            Element(d: "M19 4.5 V8 h-3.5", filled: false),
        ],
        "reply": [
            Element(d: "M10 5.5 L4 11.5 l6 6", filled: false),
            Element(d: "M4.5 11.5 H14 a6 6 0 0 1 6 6 v1", filled: false),
        ],
        "rules": [
            Element(d: "M7.5 3.5 H16.5 A2.5 2.5 0 0 1 19 6 V18 A2.5 2.5 0 0 1 16.5 20.5 H7.5 A2.5 2.5 0 0 1 5 18 V6 A2.5 2.5 0 0 1 7.5 3.5 Z", filled: false),
            Element(d: "M9 8.5 h6 M9 12 h6 M9 15.5 h3.5", filled: false),
        ],
        "scan": [
            Element(d: "M4 8.5 V6 a2 2 0 0 1 2 -2 h2.5 M15.5 4 H18 a2 2 0 0 1 2 2 v2.5 M20 15.5 V18 a2 2 0 0 1 -2 2 h-2.5 M8.5 20 H6 a2 2 0 0 1 -2 -2 v-2.5 M4 12 h16", filled: false),
        ],
        "search": [
            Element(d: "M4.5 11 A6.5 6.5 0 1 0 17.5 11 A6.5 6.5 0 1 0 4.5 11 Z", filled: false),
            Element(d: "m20 20 l-4.2 -4.2", filled: false),
        ],
        "select": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m8.5 12.2 l2.4 2.4 l4.6 -4.8", filled: false),
        ],
        "send": [
            Element(d: "M4 12 L20 4 l-4 16 l-4 -6.5 L4 12 Z", filled: false),
            Element(d: "m12 13.5 l8 -9.5", filled: false),
        ],
        "server": [
            Element(d: "M6 4 H18 A2 2 0 0 1 20 6 V9 A2 2 0 0 1 18 11 H6 A2 2 0 0 1 4 9 V6 A2 2 0 0 1 6 4 Z", filled: false),
            Element(d: "M6 13 H18 A2 2 0 0 1 20 15 V18 A2 2 0 0 1 18 20 H6 A2 2 0 0 1 4 18 V15 A2 2 0 0 1 6 13 Z", filled: false),
            Element(d: "M7 7.5 A1 1 0 1 0 9 7.5 A1 1 0 1 0 7 7.5 Z", filled: true),
            Element(d: "M7 16.5 A1 1 0 1 0 9 16.5 A1 1 0 1 0 7 16.5 Z", filled: true),
        ],
        "settings": [
            Element(d: "M9 12 A3 3 0 1 0 15 12 A3 3 0 1 0 9 12 Z", filled: false),
            Element(d: "M19.4 15 a1.6 1.6 0 0 0 0.3 1.8 l0.1 0.1 a2 2 0 1 1 -2.8 2.8 l-0.1 -0.1 a1.6 1.6 0 0 0 -2.7 1.1 v0.3 a2 2 0 0 1 -4 0 V21 a1.6 1.6 0 0 0 -2.7 -1.2 l-0.1 0.1 a2 2 0 1 1 -2.8 -2.8 l0.1 -0.1 A1.6 1.6 0 0 0 3.6 14 H3.3 a2 2 0 0 1 0 -4 h0.1 A1.6 1.6 0 0 0 4.6 7.4 l-0.1 -0.1 a2 2 0 1 1 2.8 -2.8 l0.1 0.1 A1.6 1.6 0 0 0 10 3.4 V3.3 a2 2 0 0 1 4 0 v0.1 a1.6 1.6 0 0 0 2.7 1.2 l0.1 -0.1 a2 2 0 1 1 2.8 2.8 l-0.1 0.1 a1.6 1.6 0 0 0 1.2 2.6 h0.3 a2 2 0 0 1 0 4 h-0.1 a1.6 1.6 0 0 0 -1.5 1 Z", filled: false),
        ],
        "share": [
            Element(d: "M12 14.5 V4 M8 7.5 l4 -4 l4 4", filled: false),
            Element(d: "M8.5 10.5 h-2 A1.5 1.5 0 0 0 5 12 v6.5 A1.5 1.5 0 0 0 6.5 20 h11 a1.5 1.5 0 0 0 1.5 -1.5 V12 a1.5 1.5 0 0 0 -1.5 -1.5 h-2", filled: false),
        ],
        "shield": [
            Element(d: "M12 3.5 L19 6 v5.5 c0 4.2 -3 7.6 -7 9 c-4 -1.4 -7 -4.8 -7 -9 V6 Z", filled: false),
        ],
        "sidebar": [
            Element(d: "M6 4.5 H18 A2.5 2.5 0 0 1 20.5 7 V17 A2.5 2.5 0 0 1 18 19.5 H6 A2.5 2.5 0 0 1 3.5 17 V7 A2.5 2.5 0 0 1 6 4.5 Z", filled: false),
            Element(d: "M15 4.5 v15", filled: false),
        ],
        "smartphone": [
            Element(d: "M9 2.5 H15 A2.5 2.5 0 0 1 17.5 5 V19 A2.5 2.5 0 0 1 15 21.5 H9 A2.5 2.5 0 0 1 6.5 19 V5 A2.5 2.5 0 0 1 9 2.5 Z", filled: false),
            Element(d: "M10.5 18.5 h3", filled: false),
        ],
        "smile": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "M8.5 14 a4.2 4.2 0 0 0 7 0", filled: false),
            Element(d: "M8.3 10 A0.9 0.9 0 1 0 10.1 10 A0.9 0.9 0 1 0 8.3 10 Z", filled: true),
            Element(d: "M13.9 10 A0.9 0.9 0 1 0 15.7 10 A0.9 0.9 0 1 0 13.9 10 Z", filled: true),
        ],
        "sparkle": [
            Element(d: "M12 3.5 c0.6 4.3 2.2 5.9 6.5 6.5 c-4.3 0.6 -5.9 2.2 -6.5 6.5 c-0.6 -4.3 -2.2 -5.9 -6.5 -6.5 c4.3 -0.6 5.9 -2.2 6.5 -6.5 Z", filled: false),
            Element(d: "M18.5 15.5 c0.3 1.7 0.8 2.2 2.5 2.5 c-1.7 0.3 -2.2 0.8 -2.5 2.5 c-0.3 -1.7 -0.8 -2.2 -2.5 -2.5 c1.7 -0.3 2.2 -0.8 2.5 -2.5 Z", filled: false),
        ],
        "star": [
            Element(d: "M12 4.65 l2.4 5 l5.4 0.6 l-4 3.7 l1.1 5.4 L12 16.65 l-4.9 2.7 L8.2 13.95 l-4 -3.7 l5.4 -0.6 Z", filled: false),
        ],
        "sticker": [
            Element(d: "M20 12.5 V7 a3 3 0 0 0 -3 -3 H7 a3 3 0 0 0 -3 3 v10 a3 3 0 0 0 3 3 h5.5 Z", filled: false),
            Element(d: "M20 12.5 L12.5 20 v-4.5 a3 3 0 0 1 3 -3 Z", filled: false),
        ],
        "sun": [
            Element(d: "M8 12 A4 4 0 1 0 16 12 A4 4 0 1 0 8 12 Z", filled: false),
            Element(d: "M12 2.5 v2 M12 19.5 v2 M2.5 12 h2 M19.5 12 h2 M5.3 5.3 l1.4 1.4 M17.3 17.3 l1.4 1.4 M5.3 18.7 l1.4 -1.4 M17.3 6.7 l1.4 -1.4", filled: false),
        ],
        "text_size": [
            Element(d: "M3.5 18 L8.5 6 l5 12 M5.3 14 h6.4", filled: false),
            Element(d: "m14.5 18 l3 -7 l3 7 M15.4 16 h4.2", filled: false),
        ],
        "translate": [
            Element(d: "M4 6 h9 M8.5 4 v2 M6 6 c0.8 3 2.8 5.5 5.5 7 M11 6 c-0.8 3.4 -3.2 6.2 -6.5 7.8", filled: false),
            Element(d: "m12.5 20 l4 -9.5 l4 9.5 M14 16.5 h5", filled: false),
        ],
        "trash": [
            Element(d: "M4.5 7 h15 M9.5 7 V4.5 h5 V7 M6.5 7 l1 13 h9 l1 -13 M10 11 v6 M14 11 v6", filled: false),
        ],
        "unarchive": [
            Element(d: "M5 4.5 H19 A1.5 1.5 0 0 1 20.5 6 V7.5 A1.5 1.5 0 0 1 19 9 H5 A1.5 1.5 0 0 1 3.5 7.5 V6 A1.5 1.5 0 0 1 5 4.5 Z", filled: false),
            Element(d: "M5 9 v9.5 a1.5 1.5 0 0 0 1.5 1.5 h11 a1.5 1.5 0 0 0 1.5 -1.5 V9 M12 17.5 v-6 M9.5 14 L12 11.5 l2.5 2.5", filled: false),
        ],
        "unpin": [
            Element(d: "m15 4 l5 5 l-3 1 l-4 4 l0.5 4 l-1.5 1.5 l-4 -4 L4 20 M9.5 10.5 L13 7", filled: false),
            Element(d: "m8 11 l5 5 M3.5 3.5 l17 17", filled: false),
        ],
        "upload": [
            Element(d: "M12 15 V4 M7.5 8.5 L12 4 l4.5 4.5 M5 14 v4.5 a1.5 1.5 0 0 0 1.5 1.5 h11 a1.5 1.5 0 0 0 1.5 -1.5 V14", filled: false),
        ],
        "user": [
            Element(d: "M8 8 A4 4 0 1 0 16 8 A4 4 0 1 0 8 8 Z", filled: false),
            Element(d: "M4.5 20 c1 -3.6 4 -5.6 7.5 -5.6 s6.5 2 7.5 5.6", filled: false),
        ],
        "user_check": [
            Element(d: "M6 8 A4 4 0 1 0 14 8 A4 4 0 1 0 6 8 Z", filled: false),
            Element(d: "M3 20 c1 -3.6 3.8 -5.6 7 -5.6 c1.4 0 2.7 0.4 3.8 1 M15 17.5 l2 2 l4 -4.5", filled: false),
        ],
        "user_minus": [
            Element(d: "M6 8 A4 4 0 1 0 14 8 A4 4 0 1 0 6 8 Z", filled: false),
            Element(d: "M3 20 c1 -3.6 3.8 -5.6 7 -5.6 c1.4 0 2.7 0.4 3.8 1 M15 17 h6", filled: false),
        ],
        "user_plus": [
            Element(d: "M6 8 A4 4 0 1 0 14 8 A4 4 0 1 0 6 8 Z", filled: false),
            Element(d: "M3 20 c1 -3.6 3.8 -5.6 7 -5.6 c1.4 0 2.7 0.4 3.8 1 M18 14 v6 M15 17 h6", filled: false),
        ],
        "users": [
            Element(d: "M5.5 8.5 A3.5 3.5 0 1 0 12.5 8.5 A3.5 3.5 0 1 0 5.5 8.5 Z", filled: false),
            Element(d: "M3 19.5 c0.8 -3.2 3.2 -5 6 -5 s5.2 1.8 6 5", filled: false),
            Element(d: "M15.5 5.5 a3.2 3.2 0 0 1 0 6.2 M17 14.6 c2 0.6 3.4 2.2 4 4.9", filled: false),
        ],
        "vibrate": [
            Element(d: "M10 4 H14 A2 2 0 0 1 16 6 V18 A2 2 0 0 1 14 20 H10 A2 2 0 0 1 8 18 V6 A2 2 0 0 1 10 4 Z", filled: false),
            Element(d: "M4.5 9 v6 M19.5 9 v6", filled: false),
        ],
        "video": [
            Element(d: "M6 6 H13 A3 3 0 0 1 16 9 V15 A3 3 0 0 1 13 18 H6 A3 3 0 0 1 3 15 V9 A3 3 0 0 1 6 6 Z", filled: false),
            Element(d: "m16 10 l5 -3 v10 l-5 -3", filled: false),
        ],
        "volume": [
            Element(d: "M4 9.5 h3.5 L12 5.5 v13 l-4.5 -4 H4 Z", filled: false),
            Element(d: "M15.5 9 a4 4 0 0 1 0 6 M18 6.5 a7.5 7.5 0 0 1 0 11", filled: false),
        ],
        "wifi": [
            Element(d: "M2.8 9.2 a13.5 13.5 0 0 1 18.4 0 M5.9 12.6 a9 9 0 0 1 12.2 0 M9 15.9 a4.6 4.6 0 0 1 6 0", filled: false),
            Element(d: "M10.9 19 A1.1 1.1 0 1 0 13.1 19 A1.1 1.1 0 1 0 10.9 19 Z", filled: true),
        ],
        "wifi_off": [
            Element(d: "m3.5 3.5 l17 17 M8.6 16.2 a5 5 0 0 1 6.8 0 M5 12.6 a10 10 0 0 1 4.3 -2.4 M14.7 10.2 a10 10 0 0 1 4.3 2.4 M2 9 a14.5 14.5 0 0 1 4.1 -2.6 M10.4 5.6 A14.5 14.5 0 0 1 22 9", filled: false),
            Element(d: "M11.1 19.5 A0.9 0.9 0 1 0 12.9 19.5 A0.9 0.9 0 1 0 11.1 19.5 Z", filled: true),
        ],
        "x_circle": [
            Element(d: "M3.5 12 A8.5 8.5 0 1 0 20.5 12 A8.5 8.5 0 1 0 3.5 12 Z", filled: false),
            Element(d: "m9.2 9.2 l5.6 5.6 M14.8 9.2 l-5.6 5.6", filled: false),
        ],
        "zoom_in": [
            Element(d: "M4.5 11 A6.5 6.5 0 1 0 17.5 11 A6.5 6.5 0 1 0 4.5 11 Z", filled: false),
            Element(d: "m20 20 l-4.2 -4.2 M8.5 11 h5 M11 8.5 v5", filled: false),
        ],
        "zoom_out": [
            Element(d: "M4.5 11 A6.5 6.5 0 1 0 17.5 11 A6.5 6.5 0 1 0 4.5 11 Z", filled: false),
            Element(d: "m20 20 l-4.2 -4.2 M8.5 11 h5", filled: false),
        ],
    ]
}
