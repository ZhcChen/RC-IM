#!/usr/bin/env python3
"""校验 iOS 各语言 .strings：key 集合、占位符、plutil 语法、空值均需与 en 基线一致。

用法：python3 ios-app/scripts/check-l10n.py   （失败时退出码为 1）
"""
import os
import re
import subprocess
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../Sources/RedCodeFeatures/Resources")
TABLES = ["Localizable", "L10nMine", "L10nChat", "L10nMedia", "L10nContacts", "L10nGroup", "L10nDiscover", "L10nV4"]
LANGS = ["es", "ja", "de", "fr", "ru", "hi", "zh-Hans", "zh-Hant"]
ENTRY = re.compile(r'^"((?:[^"\\]|\\.)*)"\s*=\s*"((?:[^"\\]|\\.)*)";\s*$')
PLACEHOLDER = re.compile(r"%(?:\d+\$)?(?:l{0,2}[dfuxX@]|\.\d+f|%)")


def parse(path):
    entries = {}
    for line in open(path, encoding="utf-8"):
        match = ENTRY.match(line.rstrip("\n"))
        if match:
            entries[match.group(1)] = match.group(2)
    return entries


def placeholders(text):
    return sorted(PLACEHOLDER.findall(text))


def main():
    failures = []
    checks = 0
    for table in TABLES:
        en_path = os.path.join(ROOT, "en.lproj", f"{table}.strings")
        en = parse(en_path)
        for lang in LANGS:
            path = os.path.join(ROOT, f"{lang}.lproj", f"{table}.strings")
            label = f"{lang}/{table}"
            if not os.path.exists(path):
                failures.append(f"{label}: 文件缺失")
                continue
            checks += 1
            lint = subprocess.run(["plutil", "-lint", path], capture_output=True, text=True)
            if lint.returncode != 0:
                failures.append(f"{label}: plutil -lint 失败 {lint.stdout.strip()}{lint.stderr.strip()}")
            entries = parse(path)
            missing = sorted(set(en) - set(entries))
            extra = sorted(set(entries) - set(en))
            if missing:
                failures.append(f"{label}: 缺少 {len(missing)} 个 key，如 {missing[:3]}")
            if extra:
                failures.append(f"{label}: 多出 {len(extra)} 个 key，如 {extra[:3]}")
            for key, value in entries.items():
                if not value.strip() and en.get(key, "x").strip():  # en 本身为空（如前缀/后缀拼接位）则允许
                    failures.append(f"{label}: 空值 {key}")
                elif key in en and placeholders(value) != placeholders(en[key]):
                    failures.append(f"{label}: 占位符不一致 {key}: {placeholders(value)} != {placeholders(en[key])}")
            print(f"ok  {label}: {len(entries)} keys" if not any(f.startswith(label + ":") for f in failures) else f"FAIL {label}")
    print(f"checked {checks} files, {len(failures)} failures")
    for failure in failures:
        print("  -", failure)
    return 1 if failures else 0


sys.exit(main())
