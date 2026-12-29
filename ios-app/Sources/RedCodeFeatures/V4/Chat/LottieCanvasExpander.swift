import Foundation

/// 自绘表情 Lottie 的画布外扩（2026-11-26：👍 等底部被切平）。
///
/// 表情动画是 64×64 画布，投影 / 高光 / 内阴影是 64×64 的预合成图层：按 Lottie 规范预合成把内容裁在自身范围内，
/// 投影下移 1.3～3.1 后底边被切平，弹跳放大时主体越出画布也会被切。这里在内存里把根画布与所有预合成
/// 四周各扩 `margin`，根层形状图层与各预合成资产内的图层平移 `margin`，最终画面整体居中不变、只是不再被裁。
/// 视图按 `scale` 放大绘制区域，表情显示大小不变（iOS `V4BigEmojiGlyphs`、macOS `BigEmojiGlyphsView`）。资源文件本身不改。
public enum LottieCanvasExpander {
    public static let margin: Double = 12
    /// 绘制区域相对表情尺寸的放大倍数：(64 + 2m) / 64。
    public static let scale: Double = (64 + 2 * margin) / 64

    public static func expand(_ data: Data, margin: Double) -> Data? {
        guard var root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let w = root["w"] as? Double, let h = root["h"] as? Double,
              var layers = root["layers"] as? [[String: Any]]
        else { return data }
        root["w"] = w + 2 * margin
        root["h"] = h + 2 * margin
        layers = layers.map { layer in
            var layer = layer
            if (layer["ty"] as? Int) == 0 {
                // 预合成：范围外扩（内容在资产内平移，见下），自身位置不动。
                if let lw = layer["w"] as? Double { layer["w"] = lw + 2 * margin }
                if let lh = layer["h"] as? Double { layer["h"] = lh + 2 * margin }
            } else {
                layer = shifted(layer, by: margin)
            }
            return layer
        }
        root["layers"] = layers
        if let assets = root["assets"] as? [[String: Any]] {
            root["assets"] = assets.map { asset in
                guard let inner = asset["layers"] as? [[String: Any]] else { return asset }
                var asset = asset
                asset["layers"] = inner.map { shifted($0, by: margin) }
                return asset
            }
        }
        return try? JSONSerialization.data(withJSONObject: root)
    }

    /// 图层位置（`ks.p`，静态或关键帧）整体平移。
    public static func shifted(_ layer: [String: Any], by d: Double) -> [String: Any] {
        guard var ks = layer["ks"] as? [String: Any], var p = ks["p"] as? [String: Any] else { return layer }
        func add(_ v: Any?) -> Any? {
            guard let arr = v as? [Double], arr.count >= 2 else { return v }
            var out = arr
            out[0] += d
            out[1] += d
            return out
        }
        if let k = p["k"] as? [Double] {
            p["k"] = add(k)
        } else if let frames = p["k"] as? [[String: Any]] {
            p["k"] = frames.map { frame in
                var frame = frame
                if let s = frame["s"] { frame["s"] = add(s) }
                if let e = frame["e"] { frame["e"] = add(e) }
                return frame
            }
        }
        ks["p"] = p
        var layer = layer
        layer["ks"] = ks
        return layer
    }
}
