import Foundation
import RedCodeNetworking
import RedCodeStorage

/// 待发送图片的“压缩 / 原图”两个版本。选图时默认压缩，同时保留原图；
/// 用户在预览条里切换“原图发送”时只做版本替换，不重新解码。
struct ImageSendVariants: Equatable {
    struct Pair: Equatable {
        let compressed: PreparedUploadFile
        let original: PreparedUploadFile
    }

    private(set) var pairs: [Pair] = []

    /// 登记一对版本；两者相同（未压缩）时不登记。
    mutating func register(original: PreparedUploadFile, compressed: PreparedUploadFile) {
        guard original.localURL != compressed.localURL else { return }
        pairs.append(Pair(compressed: compressed, original: original))
    }

    /// 文件列表里是否有可切换原图的图片。
    func hasSwitchableImage(in files: [PreparedUploadFile]) -> Bool {
        files.contains { pair(for: $0) != nil }
    }

    /// 列表中可切换图片对应的原图总字节数（用于显示“原图 X MB”）。
    func originalBytes(in files: [PreparedUploadFile]) -> Int64 {
        files.compactMap { pair(for: $0)?.original.size }.reduce(0, +)
    }

    /// 列表中超过 `maxBytes` 的原图（原图通道仍受 image 上限约束）。
    func oversizedOriginals(in files: [PreparedUploadFile], maxBytes: Int64) -> [PreparedUploadFile] {
        files.compactMap { pair(for: $0)?.original }.filter { $0.size > maxBytes }
    }

    /// 把列表中的图片统一切到原图或压缩版本；其余文件原样保留。
    func resolve(_ files: [PreparedUploadFile], sendOriginal: Bool) -> [PreparedUploadFile] {
        files.map { file in
            guard let pair = pair(for: file) else { return file }
            return sendOriginal ? pair.original : pair.compressed
        }
    }

    /// 只保留仍在列表里的图片对，避免已移除的附件继续占用登记。
    func pruned(keeping files: [PreparedUploadFile]) -> ImageSendVariants {
        var copy = self
        copy.pairs = pairs.filter { pair in
            files.contains { $0.localURL == pair.compressed.localURL || $0.localURL == pair.original.localURL }
        }
        return copy
    }

    private func pair(for file: PreparedUploadFile) -> Pair? {
        pairs.first { $0.compressed.localURL == file.localURL || $0.original.localURL == file.localURL }
    }
}
