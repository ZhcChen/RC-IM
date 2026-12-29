#!/usr/bin/env python3
"""从 App/Assets.xcassets/V4Icons/*.imageset/*.svg（ui-v4/scripts/gen-icons.mjs 的 iOS 产物）生成
Sources/RedCodeFeatures/V4/V4IconPaths.swift，供 `V4Icon` 以屏幕固定 1.7pt 线宽绘制（与原型
`vector-effect: non-scaling-stroke` 一致）。资产 SVG 只含 <path d> 与可选 fill（currentColor 已转成 #000000）。

用法：python3 ios-app/scripts/gen-v4-icon-paths.py          生成
      python3 ios-app/scripts/gen-v4-icon-paths.py --check  与磁盘不一致时退出码 1
改图标流程：先按 ui-v4/README.md 重新生成三端资产，再运行本脚本。
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ICONS = os.path.join(HERE, "../App/Assets.xcassets/V4Icons")
OUT = os.path.join(HERE, "../Sources/RedCodeFeatures/V4/V4IconPaths.swift")
PATH = re.compile(r"<path\s+([^>]*?)/?>")
ATTR = re.compile(r'([A-Za-z-]+)="([^"]*)"')


def load():
    icons = {}
    for entry in sorted(os.listdir(ICONS)):
        if not entry.endswith(".imageset"):
            continue
        name = entry[: -len(".imageset")]
        svg = open(os.path.join(ICONS, entry, f"{name}.svg"), encoding="utf-8").read()
        root = re.search(r"<svg\s+([^>]*)>", svg).group(1)
        attrs = dict(ATTR.findall(root))
        if attrs.get("viewBox") != "0 0 24 24" or attrs.get("stroke-width") != "1.7":
            raise SystemExit(f"{name}: 非预期的 viewBox/stroke-width：{attrs}")
        paths = []
        for match in PATH.finditer(svg):
            p = dict(ATTR.findall(match.group(1)))
            unknown = set(p) - {"d", "fill"}
            if unknown:
                raise SystemExit(f"{name}: 不支持的属性 {unknown}")
            paths.append((p["d"], p.get("fill", "none") not in ("none", "")))
        if not paths:
            raise SystemExit(f"{name}: 没有 path")
        icons[name] = paths
    return icons


def render(icons):
    lines = [
        "// 由 ios-app/scripts/gen-v4-icon-paths.py 生成，勿手改。",
        "// 来源：ios-app/App/Assets.xcassets/V4Icons（ui-v4/scripts/gen-icons.mjs 产物）。",
        "// 重新生成：python3 ios-app/scripts/gen-v4-icon-paths.py（校验：加 --check）。",
        "",
        "/// v4 图标路径（viewBox 24）。`filled` 为原型 `fill=\"currentColor\"` 的部件：同时填充与描边。",
        "enum V4IconPaths {",
        "    struct Element: Sendable, Equatable {",
        "        let d: String",
        "        let filled: Bool",
        "    }",
        "",
        "    static let all: [String: [Element]] = [",
    ]
    for name, paths in icons.items():
        lines.append(f'        "{name}": [')
        for d, filled in paths:
            lines.append(f'            Element(d: "{d}", filled: {"true" if filled else "false"}),')
        lines.append("        ],")
    lines += ["    ]", "}", ""]
    return "\n".join(lines)


def main():
    text = render(load())
    if "--check" in sys.argv:
        current = open(OUT, encoding="utf-8").read() if os.path.exists(OUT) else ""
        if current != text:
            print("V4IconPaths.swift 与资产不一致，请重新生成", file=sys.stderr)
            sys.exit(1)
        print("V4IconPaths.swift 一致")
        return
    with open(OUT, "w", encoding="utf-8") as f:
        f.write(text)
    print(f"已生成 {os.path.relpath(OUT)}")


if __name__ == "__main__":
    main()
