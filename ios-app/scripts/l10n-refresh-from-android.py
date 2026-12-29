#!/usr/bin/env python3
"""用 Android 已翻译的同名/去前缀 key 刷新 iOS 里“仍与英文相同”的条目，并列出仍需人工翻译的 key。

用法：python3 -I scripts/l10n-refresh-from-android.py [--apply]
只在 iOS 值与 iOS en 相同、且含 3 个以上拉丁字母时才替换；仅当 Android 该语言译文 ≠ Android 英文，
且 Android 英文 == iOS 英文（占位符统一后）时才视为同一句话。
"""
import glob, os, re, sys, html
import xml.etree.ElementTree as ET
HERE = os.path.dirname(__file__)
RES = os.path.join(HERE, "../../android-app/app/src/main/res")
IOS = os.path.join(HERE, "../Sources/RedCodeFeatures/Resources")
LANGS = {"es": "values-es", "de": "values-de", "fr": "values-fr", "ja": "values-ja", "ru": "values-ru", "hi": "values-hi"}

def load_android(d):
    out = {}
    for p in sorted(glob.glob(os.path.join(RES, d, "strings*.xml"))):
        for n in ET.parse(p).getroot().iter("string"):
            out[n.get("name")] = "".join(n.itertext())
    return out

def to_ios(t):
    t = t.replace("\\'", "'").replace('\\"', '"').replace("\\n", "\n")
    t = re.sub(r"%(\d+\$)?s", lambda m: "%" + (m.group(1) or "") + "@", t)
    return t.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")

LINE = re.compile(r'^"((?:[^"\\]|\\.)*)"\s*=\s*"((?:[^"\\]|\\.)*)";\s*$', re.M)
def load_ios(p):
    return {m.group(1): m.group(2) for m in LINE.finditer(open(p, encoding="utf-8").read())}

def main():
    apply = "--apply" in sys.argv
    a_en = load_android("values")
    tables = sorted(os.path.basename(p)[:-8] for p in glob.glob(os.path.join(IOS, "en.lproj/*.strings")))
    remaining = {}
    for lang, adir in LANGS.items():
        a_x = load_android(adir)
        for t in tables:
            en = load_ios(os.path.join(IOS, f"en.lproj/{t}.strings"))
            path = os.path.join(IOS, f"{lang}.lproj/{t}.strings")
            cur = load_ios(path)
            text = open(path, encoding="utf-8").read()
            changed = 0
            for k, v in en.items():
                if cur.get(k) != v or not re.search(r"[A-Za-z]{3,}", v):
                    continue
                cands = [k] + [k[len(p):] for p in ("mine_", "chat_", "media_", "contacts_", "group_", "discover_") if k.startswith(p)]
                new = None
                for c in cands:
                    if c in a_en and c in a_x and to_ios(a_en[c]) == v and a_x[c] != a_en[c]:
                        new = to_ios(a_x[c]); break
                if new is None:
                    remaining.setdefault(lang, []).append((t, k, v)); continue
                old_line = re.search(r'^"' + re.escape(k) + r'"\s*=\s*".*";\s*$', text, re.M)
                if old_line:
                    text = text[:old_line.start()] + f'"{k}" = "{new}";' + text[old_line.end():]
                    changed += 1
            if apply and changed:
                open(path, "w", encoding="utf-8").write(text)
            print(f"{lang}/{t}: refreshed {changed}")
    import json
    json.dump({l: v for l, v in remaining.items()}, open("/tmp/ios-l10n-remaining.json", "w"), ensure_ascii=False, indent=1)
    for l, v in remaining.items():
        print(l, "仍需翻译", len(v))

main()
