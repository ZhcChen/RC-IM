#!/usr/bin/env python3
"""把 Android strings*.xml 中指定 key 转成 iOS Localizable.strings 行。

用法：
  python3 -I scripts/l10n-android-to-ios.py <lang> <key> [<key> ...]
  <lang> 取 Android 目录后缀：values / values-zh-rCN / values-ja / values-de ...
输出写到 stdout，人工追加到对应 <lproj>/Localizable.strings。
转换：%1$s -> %1$@，%s -> %@，\\' -> '，& 实体由 XML 解析还原。
"""
import glob
import os
import re
import sys
import xml.etree.ElementTree as ET

RES = os.path.join(os.path.dirname(__file__), "../../android-app/app/src/main/res")


def load(values_dir):
    out = {}
    for path in sorted(glob.glob(os.path.join(RES, values_dir, "strings*.xml"))):
        for node in ET.parse(path).getroot().iter("string"):
            out[node.get("name")] = "".join(node.itertext())
    return out


def convert(text):
    text = text.replace("\\'", "'").replace('\\"', '"').replace("\\n", "\n")
    text = re.sub(r"%(\d+\$)?s", lambda m: "%" + (m.group(1) or "") + "@", text)
    return text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    table = load(sys.argv[1])
    for key in sys.argv[2:]:
        if key not in table:
            print(f"/* MISSING in {sys.argv[1]}: {key} */")
        else:
            print(f'"{key}" = "{convert(table[key])}";')


main()
