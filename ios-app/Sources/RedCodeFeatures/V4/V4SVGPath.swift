import CoreGraphics
import Foundation
import SwiftUI

/// 极简 SVG path `d` 解析：支持 M/L/H/V/C/S/Q/T/A/Z（大小写，即绝对/相对），足够覆盖 v4 图标导出产物。
/// 椭圆弧按 SVG 规范（附录 F.6）转成三次贝塞尔。解析失败返回 nil。
enum V4SVGPath {
    static func parse(_ d: String) -> CGPath? {
        var scanner = Tokens(d)
        let path = CGMutablePath()
        var current = CGPoint.zero
        var start = CGPoint.zero
        var lastControl: CGPoint?
        var lastCommand: Character = " "
        var command: Character?

        while let next = scanner.nextCommandOrNumber() {
            switch next {
            case let .command(c):
                command = c
            case .number:
                // 隐式重复上一个命令（M 之后的隐式命令为 L）。
                guard let c = command else { return nil }
                scanner.pushBack()
                if c == "M" { command = "L" } else if c == "m" { command = "l" }
            }
            guard let c = command else { return nil }
            let relative = c.isLowercase
            let base = relative ? current : .zero
            func point() -> CGPoint? {
                guard let x = scanner.number(), let y = scanner.number() else { return nil }
                return CGPoint(x: base.x + x, y: base.y + y)
            }

            switch c.uppercased().first! {
            case "M":
                guard let p = point() else { return nil }
                path.move(to: p)
                current = p
                start = p
                lastControl = nil
            case "L":
                guard let p = point() else { return nil }
                path.addLine(to: p)
                current = p
                lastControl = nil
            case "H":
                guard let x = scanner.number() else { return nil }
                current = CGPoint(x: (relative ? current.x : 0) + x, y: current.y)
                path.addLine(to: current)
                lastControl = nil
            case "V":
                guard let y = scanner.number() else { return nil }
                current = CGPoint(x: current.x, y: (relative ? current.y : 0) + y)
                path.addLine(to: current)
                lastControl = nil
            case "C":
                guard let c1 = point(), let c2 = point(), let p = point() else { return nil }
                path.addCurve(to: p, control1: c1, control2: c2)
                current = p
                lastControl = c2
            case "S":
                guard let c2 = point(), let p = point() else { return nil }
                let c1 = "CcSs".contains(lastCommand) ? reflect(lastControl, about: current) : current
                path.addCurve(to: p, control1: c1, control2: c2)
                current = p
                lastControl = c2
            case "Q":
                guard let c1 = point(), let p = point() else { return nil }
                path.addQuadCurve(to: p, control: c1)
                current = p
                lastControl = c1
            case "T":
                guard let p = point() else { return nil }
                let c1 = "QqTt".contains(lastCommand) ? reflect(lastControl, about: current) : current
                path.addQuadCurve(to: p, control: c1)
                current = p
                lastControl = c1
            case "A":
                guard let rx = scanner.number(), let ry = scanner.number(), let rotation = scanner.number(),
                      let large = scanner.flag(), let sweep = scanner.flag(), let p = point() else { return nil }
                addArc(to: path, from: current, to: p, rx: rx, ry: ry, rotation: rotation, largeArc: large, sweep: sweep)
                current = p
                lastControl = nil
            case "Z":
                path.closeSubpath()
                current = start
                lastControl = nil
            default:
                return nil
            }
            lastCommand = c
            if c == "Z" || c == "z" { command = nil }
        }
        return path
    }

    private static func reflect(_ control: CGPoint?, about point: CGPoint) -> CGPoint {
        guard let control else { return point }
        return CGPoint(x: 2 * point.x - control.x, y: 2 * point.y - control.y)
    }

    /// SVG 端点参数化弧 → 中心参数化 → 每段不超过 90° 的三次贝塞尔。
    static func addArc(
        to path: CGMutablePath, from p0: CGPoint, to p1: CGPoint,
        rx rxIn: CGFloat, ry ryIn: CGFloat, rotation: CGFloat, largeArc: Bool, sweep: Bool
    ) {
        if p0 == p1 { return }
        var rx = abs(rxIn), ry = abs(ryIn)
        guard rx > 0, ry > 0 else { path.addLine(to: p1); return }
        let phi = rotation * .pi / 180
        let cosPhi = cos(phi), sinPhi = sin(phi)
        let dx = (p0.x - p1.x) / 2, dy = (p0.y - p1.y) / 2
        let x1p = cosPhi * dx + sinPhi * dy
        let y1p = -sinPhi * dx + cosPhi * dy
        let lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
        if lambda > 1 {
            let s = sqrt(lambda)
            rx *= s
            ry *= s
        }
        let num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
        let den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
        var coef = den == 0 ? 0 : sqrt(max(0, num / den))
        if largeArc == sweep { coef = -coef }
        let cxp = coef * rx * y1p / ry
        let cyp = -coef * ry * x1p / rx
        let cx = cosPhi * cxp - sinPhi * cyp + (p0.x + p1.x) / 2
        let cy = sinPhi * cxp + cosPhi * cyp + (p0.y + p1.y) / 2

        func angle(_ ux: CGFloat, _ uy: CGFloat, _ vx: CGFloat, _ vy: CGFloat) -> CGFloat {
            let dot = ux * vx + uy * vy
            let len = sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy))
            var a = acos(max(-1, min(1, dot / len)))
            if ux * vy - uy * vx < 0 { a = -a }
            return a
        }
        let theta1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
        var delta = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
        if !sweep, delta > 0 { delta -= 2 * .pi }
        if sweep, delta < 0 { delta += 2 * .pi }

        let segments = max(1, Int(ceil(abs(delta) / (.pi / 2) - 1e-9)))
        let step = delta / CGFloat(segments)
        let k = 4.0 / 3.0 * tan(step / 4)
        func ellipse(_ t: CGFloat) -> (CGPoint, CGPoint) {
            // 点与导数方向（未乘 k）。
            let ct = cos(t), st = sin(t)
            let point = CGPoint(x: cx + rx * ct * cosPhi - ry * st * sinPhi, y: cy + rx * ct * sinPhi + ry * st * cosPhi)
            let deriv = CGPoint(x: -rx * st * cosPhi - ry * ct * sinPhi, y: -rx * st * sinPhi + ry * ct * cosPhi)
            return (point, deriv)
        }
        var t = theta1
        for index in 0 ..< segments {
            let (a, da) = ellipse(t)
            let (b, db) = ellipse(t + step)
            let end = index == segments - 1 ? p1 : b
            path.addCurve(
                to: end,
                control1: CGPoint(x: a.x + k * da.x, y: a.y + k * da.y),
                control2: CGPoint(x: b.x - k * db.x, y: b.y - k * db.y)
            )
            t += step
        }
    }

    /// 词法：命令字母、数字（含 1e-3、.5、-.5、连写的 0.5.5）、弧线标志位（0/1 可无分隔）。
    struct Tokens {
        enum Token { case command(Character), number }

        private let chars: [Character]
        private var index = 0
        private var lastTokenStart = 0

        init(_ text: String) { chars = Array(text) }

        private mutating func skipSeparators() {
            while index < chars.count, chars[index] == " " || chars[index] == "," || chars[index].isNewline || chars[index] == "\t" {
                index += 1
            }
        }

        mutating func nextCommandOrNumber() -> Token? {
            skipSeparators()
            guard index < chars.count else { return nil }
            lastTokenStart = index
            let c = chars[index]
            if c.isLetter, c != "e", c != "E" {
                index += 1
                return .command(c)
            }
            return .number
        }

        mutating func pushBack() { index = lastTokenStart }

        mutating func number() -> CGFloat? {
            skipSeparators()
            let begin = index
            if index < chars.count, chars[index] == "+" || chars[index] == "-" { index += 1 }
            var seenDot = false, seenDigit = false
            while index < chars.count {
                let c = chars[index]
                if c.isNumber { seenDigit = true; index += 1 } else if c == ".", !seenDot { seenDot = true; index += 1 } else { break }
            }
            if seenDigit, index < chars.count, chars[index] == "e" || chars[index] == "E" {
                var probe = index + 1
                if probe < chars.count, chars[probe] == "+" || chars[probe] == "-" { probe += 1 }
                if probe < chars.count, chars[probe].isNumber {
                    index = probe
                    while index < chars.count, chars[index].isNumber { index += 1 }
                }
            }
            guard seenDigit, let value = Double(String(chars[begin ..< index])) else {
                index = begin
                return nil
            }
            return CGFloat(value)
        }

        mutating func flag() -> Bool? {
            skipSeparators()
            guard index < chars.count, chars[index] == "0" || chars[index] == "1" else { return nil }
            defer { index += 1 }
            return chars[index] == "1"
        }
    }
}
