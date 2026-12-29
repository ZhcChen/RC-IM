#!/usr/bin/env python3
"""汇总 UI 测试“中文扫描”结果（RedCodeIMAcceptanceUITests 的 testD* 用例）。

输入（默认路径，可用环境变量覆盖）：
  /tmp/ios-i18n-pages.txt  页面遍历日志：状态 / 页面 / 元素数 / 文本数 / 汉字命中数
  /tmp/ios-i18n-scan.txt   命中明细：页面 / 元素类型 / 字段 / identifier / 文本

判定：
  - 文本（或其中的汉字片段）能在 ios-app/Sources 的 Swift 字符串字面量或 .strings 值里找到
    => 界面文案（应当本地化，视为缺陷）。
  - 否则 => 数据 / 服务端文本（昵称、群名、消息内容、服务端错误提示），需人工复核；
    出现在错误类页面或 auth.error / *error* identifier 上的，标为“服务端提示”。

用法：python3 ios-app/scripts/i18n-scan-report.py [输出文件]   默认只打印到标准输出。
"""
import collections
import os
import re
import sys

HAN = re.compile(r"[㐀-䶿一-鿿豈-﫿]")
HAN_RUN = re.compile(r"[㐀-䶿一-鿿豈-﫿][㐀-䶿一-鿿豈-﫿，。！？、：；（）《》“”‘’\s0-9A-Za-z%@$.-]*")
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "Sources")
PAGES = os.environ.get("REDCODE_I18N_PAGES_OUT", "/tmp/ios-i18n-pages.txt")
SCAN = os.environ.get("REDCODE_I18N_SCAN_OUT", "/tmp/ios-i18n-scan.txt")
# 数据类元素：会话行 / 消息气泡 / 联系人行等，内容来自用户或服务端。
DATA_ID_HINTS = ("chat.row.", "chat.message.", "message-bubble-", "contacts.row.", "search-result-", "favorite-",
                 "reads-member-", "profile-nickname", "forward-target-", "group-avatar-", "auth-device-", "login-history-record-")


def literal_corpus():
    """收集源码里所有含汉字的字符串字面量 / .strings 值（排除注释行）。"""
    corpus = []
    for base, _, files in os.walk(ROOT):
        for name in files:
            path = os.path.join(base, name)
            if name.endswith(".strings"):
                for line in open(path, encoding="utf-8"):
                    m = re.match(r'^"(?:[^"\\]|\\.)*"\s*=\s*"((?:[^"\\]|\\.)*)";', line)
                    if m and HAN.search(m.group(1)):
                        corpus.append(m.group(1))
            elif name.endswith((".swift", ".c", ".h")):
                for line in open(path, encoding="utf-8"):
                    stripped = line.strip()
                    if stripped.startswith(("//", "///", "*", "/*")):
                        continue
                    for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', line):
                        if HAN.search(lit):
                            corpus.append(lit)
    return corpus


def in_source(text, corpus):
    runs = [r.strip() for r in HAN_RUN.findall(text)]
    runs = [re.sub(r"\s+", " ", r) for r in runs if len(r) >= 2]
    if not runs:
        runs = [text]
    # 占位符格式（%@、%d、\(x)）在界面上已被替换，取最长汉字片段做包含匹配即可
    runs.sort(key=len, reverse=True)
    probe = runs[0][:12]
    return any(probe in c for c in corpus)


def classify(page, etype, ident, text, corpus):
    if any(h in ident for h in DATA_ID_HINTS):
        return "数据(用户/服务端内容)"
    if in_source(text, corpus):
        return "界面文案"
    if "error" in ident.lower() or "错误" in page or "离线" in page:
        return "服务端提示(待确认)"
    return "数据/服务端(待人工判断)"


def main():
    out = []
    pages = [l.rstrip("\n").split("\t") for l in open(PAGES, encoding="utf-8")] if os.path.exists(PAGES) else []
    ok = collections.OrderedDict()
    miss = collections.OrderedDict()
    # 同名页面重跑时以最后一次为准（日志按时间顺序追加）。
    status = collections.OrderedDict()
    for p in pages:
        status[p[1]] = p
    for name, p in status.items():
        if p[0] == "OK":
            ok[name] = [int(p[2]), int(p[3]), int(p[4])]
        else:
            miss[name] = p[5] if len(p) > 5 else ""
    out.append(f"# 已扫描页面/状态：{len(ok)}；未到达：{len(miss)}")
    for name, (el, tx, hit) in ok.items():
        out.append(f"  OK  {name}  元素={el} 文本={tx} 汉字命中={hit}")
    for name, why in miss.items():
        out.append(f"  --  {name}  未到达 {why}")

    corpus = literal_corpus()
    groups = collections.OrderedDict()
    hits = [l.rstrip("\n").split("\t") for l in open(SCAN, encoding="utf-8")] if os.path.exists(SCAN) else []
    for h in hits:
        if len(h) < 5:
            continue
        page, etype, field, ident, text = h[:5]
        kind = classify(page, etype, ident, text, corpus)
        g = groups.setdefault((kind, text), {"pages": [], "types": set(), "ids": set()})
        if page not in g["pages"]:
            g["pages"].append(page)
        g["types"].add(f"{etype}.{field}")
        if ident:
            g["ids"].add(ident)
    by_kind = collections.OrderedDict()
    for (kind, text), g in groups.items():
        by_kind.setdefault(kind, []).append((text, g))
    out.append("")
    out.append(f"# 含汉字的不同文本共 {len(groups)} 条")
    for kind in ["界面文案", "服务端提示(待确认)", "数据/服务端(待人工判断)", "数据(用户/服务端内容)"]:
        items = by_kind.get(kind, [])
        out.append(f"\n## {kind}：{len(items)} 条")
        for text, g in items:
            pg = "; ".join(g["pages"][:4]) + (f" 等{len(g['pages'])}页" if len(g["pages"]) > 4 else "")
            out.append(f"  [{','.join(sorted(g['types']))}] {text}  @ {pg}  id={','.join(sorted(g['ids']))[:80]}")
    text = "\n".join(out)
    print(text)
    if len(sys.argv) > 1:
        open(sys.argv[1], "w", encoding="utf-8").write(text + "\n")


if __name__ == "__main__":
    main()
