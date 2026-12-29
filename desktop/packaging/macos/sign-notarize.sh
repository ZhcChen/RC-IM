#!/usr/bin/env bash
# Chatly CUI 桌面端 macOS Developer ID 签名与公证——预留入口（022 T061）。
# 默认只打印将要执行的命令，不签名、不上传；签名与公证属于对外动作，需用户另行明确授权后才可加 --execute 实际执行。
#
# 用法：sign-notarize.sh --dmg <Chatly-macos-universal[-尾缀].dmg> [--execute]
# 环境变量（--execute 时全部必填）：
#   CHATLY_MACOS_SIGN_IDENTITY   Developer ID Application 身份（如 "Developer ID Application: XXX (TEAMID)"）
#   CHATLY_MACOS_NOTARY_PROFILE  notarytool 的凭据配置名（xcrun notarytool store-credentials 预先保存）
#   CHATLY_SIGN_ALLOWED=1        确认本次已获用户授权（防止误触发）
# 流程：挂载 DMG 取出 Chatly.app → codesign --options runtime --entitlements entitlements.plist → 重新出 DMG 并签名
#       → notarytool submit --wait → stapler staple → 重写 .sha256。ad-hoc 打包（package.sh）不依赖本脚本。
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
DMG=""
EXECUTE=0
while [ $# -gt 0 ]; do
    case "$1" in
        --dmg) DMG="${2:-}"; shift 2 ;;
        --execute) EXECUTE=1; shift ;;
        -h|--help) sed -n '2,11p' "$0"; exit 0 ;;
        *) echo "[sign] 未知参数：$1" >&2; exit 2 ;;
    esac
done
[ -f "$DMG" ] || { echo "[sign] 需要 --dmg <已存在的 DMG>" >&2; exit 2; }
ID="${CHATLY_MACOS_SIGN_IDENTITY:-<CHATLY_MACOS_SIGN_IDENTITY>}"
PROFILE="${CHATLY_MACOS_NOTARY_PROFILE:-<CHATLY_MACOS_NOTARY_PROFILE>}"
DIR="$(cd "$(dirname "$DMG")" && pwd)"
BASE="$(basename "$DMG")"
WORK="$DIR/sign-work"
plan=(
    "hdiutil attach -readonly -nobrowse -noautoopen -mountpoint '$WORK/mnt' '$DMG'"
    "ditto '$WORK/mnt/Chatly.app' '$WORK/root/Chatly.app'"
    "ln -s /Applications '$WORK/root/Applications'"
    "hdiutil detach '$WORK/mnt'"
    "codesign --force --timestamp --options runtime --entitlements '$HERE/entitlements.plist' --sign '$ID' '$WORK/root/Chatly.app'"
    "codesign --verify --strict --deep '$WORK/root/Chatly.app'"
    "hdiutil create -volname Chatly -srcfolder '$WORK/root' -fs HFS+ -format UDZO -imagekey zlib-level=9 -ov '$DMG'"
    "codesign --force --timestamp --sign '$ID' '$DMG'"
    "xcrun notarytool submit '$DMG' --keychain-profile '$PROFILE' --wait"
    "xcrun stapler staple '$DMG'"
    "spctl --assess --type open --context context:primary-signature -v '$DMG'"
    "(cd '$DIR' && shasum -a 256 '$BASE' > '$BASE.sha256')"
)
if [ "$EXECUTE" != 1 ]; then
    echo "[sign] 预留入口，只打印计划（未执行；需用户授权后加 --execute 并设置环境变量）："
    printf '  %s\n' "${plan[@]}"
    exit 0
fi
[ "${CHATLY_SIGN_ALLOWED:-}" = 1 ] || { echo "[sign] 未设置 CHATLY_SIGN_ALLOWED=1（需用户明确授权签名与公证）" >&2; exit 3; }
[ -n "${CHATLY_MACOS_SIGN_IDENTITY:-}" ] && [ -n "${CHATLY_MACOS_NOTARY_PROFILE:-}" ] \
    || { echo "[sign] 缺少 CHATLY_MACOS_SIGN_IDENTITY / CHATLY_MACOS_NOTARY_PROFILE" >&2; exit 3; }
rm -rf "$WORK"
mkdir -p "$WORK/mnt" "$WORK/root"
for c in "${plan[@]}"; do
    echo "+ $c"
    eval "$c"
done
