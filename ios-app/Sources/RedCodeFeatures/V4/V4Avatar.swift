import SwiftUI

public extension V4Tokens.Gradient {
    /// CSS linear-gradient → SwiftUI：角度同 CSS（180 = 自上而下），渐变线长度按正方形取 |sin|+|cos|，
    /// 使 135° 等斜角与 CSS 一样从角到角。
    var linearGradient: LinearGradient {
        let radians = angleDegrees * .pi / 180
        let dx = sin(radians)
        let dy = -cos(radians)
        let half = (abs(dx) + abs(dy)) / 2
        return LinearGradient(
            stops: zip(colors, stops).map { SwiftUI.Gradient.Stop(color: $0, location: $1) },
            startPoint: UnitPoint(x: 0.5 - dx * half, y: 0.5 - dy * half),
            endPoint: UnitPoint(x: 0.5 + dx * half, y: 0.5 + dy * half)
        )
    }
}

/// 头像（原型 `.avatar` + `ChatlyMock.avatar`）：七色渐变 + 首字母、图片、收藏夹（主色底星标），可带在线点。
public struct V4Avatar: View {
    public enum Content {
        /// 名字首字母 + 第 colorIndex（1...7）号渐变。
        case initials(String, colorIndex: Int)
        case image(Image)
        /// 收藏夹：主色底 + 星标。
        case saved
        /// 图标头像（如归档）：自定义底色。
        case icon(String, background: Color)
    }

    let content: Content
    let size: CGFloat
    let online: Bool

    @Environment(\.v4Theme) private var theme

    public init(_ content: Content, size: CGFloat = 54, online: Bool = false) {
        self.content = content
        self.size = size
        self.online = online
    }

    /// 名字头像；未指定色号时按名字稳定取色。
    public init(name: String, colorIndex: Int? = nil, size: CGFloat = 54, online: Bool = false) {
        self.init(.initials(Self.initials(name), colorIndex: colorIndex ?? Self.colorIndex(for: name)), size: size, online: online)
    }

    public var body: some View {
        ZStack {
            switch content {
            case let .initials(text, index):
                Circle().fill(Self.gradient(index).linearGradient)
                Text(verbatim: text)
                    .font(.system(size: (size * 0.38).rounded(), weight: .semibold))
                    .tracking(0.3)
                    .foregroundColor(.white)
                    .lineLimit(1)
                    .minimumScaleFactor(0.5)
            case let .image(image):
                image
                    .resizable()
                    .scaledToFill()
                    .frame(width: size, height: size)
                    .clipShape(Circle())
            case .saved:
                Circle().fill(theme.accent.accent)
                V4Icon("star", size: .md).foregroundColor(.white)
            case let .icon(name, background):
                Circle().fill(background)
                V4Icon(name, size: .md).foregroundColor(.white)
            }
        }
        .frame(width: size, height: size)
        .overlay(alignment: .bottomTrailing) {
            if online {
                // 原型 ::after 不受 `* { box-sizing: border-box }` 影响：绿点 22%（至少 10），2pt 描边在外。
                let dot = max(size * 0.22, 10)
                Circle()
                    .fill(theme.colors.online)
                    .frame(width: dot, height: dot)
                    .padding(2)
                    .background(Circle().fill(theme.colors.bg))
                    .padding(1)
            }
        }
        .accessibilityHidden(true)
    }

    /// 首字母：多个词取前两个词首字母，否则取第一个字符，转大写（同原型 `initials`）。
    /// 词首的标点先去掉（如备注“Miguel (cliente frecuente)”取“MC”），全是标点时才回落到原词。
    public static func initials(_ name: String) -> String {
        let words = name.split(whereSeparator: \.isWhitespace)
        let lettered = words
            .map { $0.drop { !($0.isLetter || $0.isNumber) } }
            .filter { !$0.isEmpty }
        let parts = lettered.isEmpty ? words : lettered
        guard let first = parts.first else { return "" }
        if parts.count > 1, let a = first.first, let b = parts[1].first {
            return String([a, b]).uppercased()
        }
        return first.first.map { String($0).uppercased() } ?? ""
    }

    /// 稳定色号 1...7（按 Unicode 标量求和取模，跨启动一致）。
    public static func colorIndex(for key: String) -> Int {
        let sum = key.unicodeScalars.reduce(0) { $0 &+ Int($1.value) }
        return sum % V4Tokens.avatarGradients.count + 1
    }

    static func gradient(_ index: Int) -> V4Tokens.Gradient {
        let all = V4Tokens.avatarGradients
        return all[(max(index, 1) - 1) % all.count]
    }
}
