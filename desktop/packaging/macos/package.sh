#!/usr/bin/env bash
# Chatly CUI 桌面端 macOS 打包（022 T061）：zig 分别构建 arm64 / x86_64 Release → lipo 合成通用二进制 →
# 组装 Chatly.app（Info.plist、图标、随包素材）→ ad-hoc 签名 → hdiutil 出 DMG（带 /Applications 链接）→ SHA-256。
# 出包后自检（不开窗口）：lipo 双架构与 minos、plutil -lint、codesign --verify、hdiutil verify、
# 只读挂载 DMG（-nobrowse，不出访达窗口）核对结构，并在挂载的 .app 里跑 `chatly --version` 确认版本、编译版本与素材目录。
#
# 用法：package.sh --edition normal|es|zh [--arch universal|arm64|x86_64] [--out <目录>] [--skip-verify]
#   --arch 默认 universal（arm64 + x86_64 通用二进制）；arm64 / x86_64 只构建并打包单个架构，文件名为 Chatly-macos-<arch>[尾缀].dmg
# 环境变量：
#   CHATLY_APP_VERSION   应用版本（默认 4.0.0）       CHATLY_BUILD_NUMBER  构建号（默认 403）
#   CHATLY_BUNDLE_ID     Bundle ID（默认 com.redcode.redcodeImDesktop，FR-060 沿用 Flutter 版）
#   CHATLY_MACOS_SDK     macOS SDK 路径（默认 xcrun 取，zig 包装脚本使用）
# 只做 ad-hoc 签名（codesign -s -），不使用钥匙串里的任何身份；Developer ID 签名与公证见 sign-notarize.sh（预留，默认只打印计划）。
# 所有中间文件都在输出目录内（默认 desktop/build-macos-pkg），不写 /tmp。
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
DESKTOP="$(cd "$HERE/../.." && pwd)"
REPO="$(cd "$DESKTOP/.." && pwd)"

EDITION=""
ARCH="universal"
OUT="$DESKTOP/build-macos-pkg"
VERIFY=1
while [ $# -gt 0 ]; do
    case "$1" in
        --edition) EDITION="${2:-}"; shift 2 ;;
        --arch) ARCH="${2:-}"; shift 2 ;;
        --out) OUT="${2:-}"; shift 2 ;;
        --skip-verify) VERIFY=0; shift ;;
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) echo "[package] 未知参数：$1" >&2; exit 2 ;;
    esac
done
case "$EDITION" in
    normal) SUFFIX=""; DISPLAY_NAME="Chatly" ;;   # 显示名与 src/edition.c 同一张表（T060）
    zh) SUFFIX="-中文特供版"; DISPLAY_NAME="Chatly 中文特供版" ;;
    es) SUFFIX="-西语固定版"; DISPLAY_NAME="Chatly ES" ;;
    *) echo "[package] 必须显式指定 --edition normal（正常版）| es（西语固定版）| zh（中文特供版）" >&2; exit 2 ;;
esac
case "$ARCH" in
    universal) BUILD_ARCHS="aarch64 x86_64"; PKG_ARCHS="arm64 x86_64"; WORK_TAG="" ;;
    arm64) BUILD_ARCHS="aarch64"; PKG_ARCHS="arm64"; WORK_TAG="-arm64" ;;
    x86_64) BUILD_ARCHS="x86_64"; PKG_ARCHS="x86_64"; WORK_TAG="-x86_64" ;;
    *) echo "[package] --arch 必须是 universal | arm64 | x86_64：$ARCH" >&2; exit 2 ;;
esac
VERSION="${CHATLY_APP_VERSION:-4.0.0}"
BUILD="${CHATLY_BUILD_NUMBER:-403}"
BUNDLE_ID="${CHATLY_BUNDLE_ID:-com.redcode.redcodeImDesktop}"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "[package] CHATLY_APP_VERSION 须为 x.y.z：$VERSION" >&2; exit 2; }
[[ "$BUILD" =~ ^[0-9]+$ ]] || { echo "[package] CHATLY_BUILD_NUMBER 须为整数：$BUILD" >&2; exit 2; }

for c in zig cmake lipo otool codesign hdiutil plutil shasum ditto xattr; do
    command -v "$c" >/dev/null 2>&1 || { echo "[package] 缺少命令：$c" >&2; exit 1; }
done

mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
COMMIT="$(git -C "$REPO" rev-parse --short=9 HEAD 2>/dev/null || echo unknown)"
DIRTY=0
if [ -n "$(git -C "$REPO" status --porcelain 2>/dev/null)" ]; then DIRTY=1; COMMIT="$COMMIT-dirty"; fi
NAME="Chatly-macos-${ARCH}${SUFFIX}"
WORK="$OUT/work/$EDITION$WORK_TAG"
DIST="$OUT/dist"
mkdir -p "$WORK" "$DIST"

log() { echo "[package:$EDITION] $*"; }

# ---- 1. 两个架构分别 Release 构建（只构建窗口程序 chatly）----
CUI_CACHE="$OUT/cui-src-archive.tar"   # CUI 源码包本地缓存（CMake 仍按 SHA-256 校验）
for arch in $BUILD_ARCHS; do
    bdir="$OUT/build/$EDITION-$arch"
    cui_arg=()
    [ -f "$CUI_CACHE" ] && cui_arg=("-DCHATLY_CUI_URL=file://$CUI_CACHE")
    log "配置 $arch → $bdir"
    cmake -S "$DESKTOP" -B "$bdir" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DESKTOP/cmake/zig-macos.cmake" -DCHATLY_ZIG_ARCH="$arch" \
        -DRC_EDITION="$EDITION" -DCHATLY_APP_VERSION="$VERSION" -DCHATLY_BUILD_NUMBER="$BUILD" \
        "${cui_arg[@]+"${cui_arg[@]}"}" >"$WORK/configure-$arch.log" 2>&1 \
        || { cat "$WORK/configure-$arch.log" >&2; exit 1; }
    archive="$bdir/_deps/cui-subbuild/cui-populate-prefix/src/archive.tar"
    [ -f "$CUI_CACHE" ] || { [ -f "$archive" ] && cp "$archive" "$CUI_CACHE"; }
    log "构建 $arch"
    cmake --build "$bdir" --parallel --target chatly >"$WORK/build-$arch.log" 2>&1 \
        || { tail -50 "$WORK/build-$arch.log" >&2; exit 1; }
done

# ---- 2. 通用二进制 ----
BIN="$WORK/chatly"
if [ "$ARCH" = universal ]; then
    lipo -create -output "$BIN" "$OUT/build/$EDITION-aarch64/chatly" "$OUT/build/$EDITION-x86_64/chatly"
else
    case "$ARCH" in arm64) src_arch=aarch64 ;; *) src_arch=x86_64 ;; esac
    cp "$OUT/build/$EDITION-$src_arch/chatly" "$BIN"
fi
archs="$(lipo -archs "$BIN")"
if [ "$ARCH" = universal ]; then
    [ "$archs" = "x86_64 arm64" ] || [ "$archs" = "arm64 x86_64" ] || { echo "[package] 通用二进制架构不对：$archs" >&2; exit 1; }
else
    [ "$archs" = "$ARCH" ] || { echo "[package] 单架构二进制架构不对：$archs，应为 $ARCH" >&2; exit 1; }
fi
for a in $PKG_ARCHS; do
    minos="$(otool -arch "$a" -l "$BIN" | awk '/LC_BUILD_VERSION/{f=1} f&&/minos/{print $2; exit}')"
    [ "$minos" = "13.0" ] || { echo "[package] $a 切片 minos=$minos，应为 13.0" >&2; exit 1; }
done
log "二进制（$ARCH）：$archs，minos 13.0"

# ---- 3. 组装 .app ----
APP="$WORK/Chatly.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/chatly"
chmod 755 "$APP/Contents/MacOS/chatly"
sed -e "s|@BUNDLE_ID@|$BUNDLE_ID|g" -e "s|@VERSION@|$VERSION|g" -e "s|@BUILD@|$BUILD|g" \
    -e "s|@EDITION@|$EDITION|g" -e "s|@COMMIT@|$COMMIT|g" -e "s|@DISPLAY_NAME@|$DISPLAY_NAME|g" "$HERE/Info.plist.in" >"$APP/Contents/Info.plist"
printf 'APPL????' >"$APP/Contents/PkgInfo"
cp "$HERE/Chatly.icns" "$APP/Contents/Resources/Chatly.icns"
ditto "$DESKTOP/assets" "$APP/Contents/Resources/assets"                    # 表情 PNG、插图（界面层 ui/assets.c）
ditto "$DESKTOP/tests/fixtures/ui" "$APP/Contents/Resources/fixtures"       # --demo 演示夹具（离线演示）
# 字体用系统自带（FR-052），不随包；多语言文案、设计令牌与图标已编译进二进制（i18n_data.c、v4_*.c）。
find "$APP" -name .DS_Store -delete
xattr -cr "$APP"   # 扩展属性（来源标记等）会让 codesign 报 “detritus not allowed”
plutil -lint "$APP/Contents/Info.plist" >/dev/null

# ---- 4. ad-hoc 签名（不用钥匙串）----
codesign --force --sign - --timestamp=none "$APP"
codesign --verify --strict --verbose=2 "$APP" 2>"$WORK/codesign-verify.log" \
    || { cat "$WORK/codesign-verify.log" >&2; exit 1; }
log "ad-hoc 签名通过 codesign --verify --strict"

# ---- 5. 无窗口自检：.app 内二进制，两个架构切片各跑一次（x86_64 需要 Rosetta 2，没有时记为跳过）----
SELFTEST_ARCHS="arm64"
if [ "$(uname -m)" != "arm64" ]; then SELFTEST_ARCHS="x86_64"
elif arch -x86_64 /usr/bin/true 2>/dev/null; then SELFTEST_ARCHS="arm64 x86_64"; fi
# 只自检本包含有的架构切片（单架构包不能在另一个架构上跑；本机跑不了就记为跳过，构建记录里 selftest_archs 为空）
SELFTEST_FILTERED=""
for a in $SELFTEST_ARCHS; do case " $PKG_ARCHS " in *" $a "*) SELFTEST_FILTERED="$SELFTEST_FILTERED $a" ;; esac; done
SELFTEST_ARCHS="${SELFTEST_FILTERED# }"
selftest() { # $1 = .app 路径；每个可运行的架构切片都跑 --version
    local out a
    for a in $SELFTEST_ARCHS; do
        out="$(arch "-$a" "$1/Contents/MacOS/chatly" --version)" || { echo "[package] $a --version 失败：$out" >&2; return 1; }
        echo "[$a]"
        selfcheck "$1" "$out" || return 1
    done
}
selfcheck() { # $1 = .app 路径，$2 = --version 输出
    local out="$2"
    echo "$out" | grep -qx "Chatly $VERSION ($BUILD)" || { echo "[package] 版本不符：$out" >&2; return 1; }
    echo "$out" | grep -qx "edition=$EDITION" || { echo "[package] 编译版本不符：$out" >&2; return 1; }
    echo "$out" | grep -qx "suffix=$SUFFIX" || { echo "[package] 尾缀不符：$out" >&2; return 1; }
    echo "$out" | grep -qx "display_name=$DISPLAY_NAME" || { echo "[package] 显示名不符：$out" >&2; return 1; }
    echo "$out" | grep -qx "assets=$1/Contents/Resources/assets" \
        || echo "$out" | grep -qx "assets=$(cd "$1" && pwd -P)/Contents/Resources/assets" \
        || { echo "[package] 素材目录不在 Contents/Resources：$out" >&2; return 1; }
    echo "$out" | grep -qx "assets_ok=1" || { echo "[package] 素材不可读：$out" >&2; return 1; }
    echo "$out"
}
selftest "$APP" >"$WORK/selftest-app.txt"
log "--version 自检通过（切片：$SELFTEST_ARCHS）"

# ---- 6. DMG ----
STAGE="$WORK/dmg-root"
rm -rf "$STAGE"
mkdir -p "$STAGE"
ditto "$APP" "$STAGE/Chatly.app"
ln -s /Applications "$STAGE/Applications"
DMG="$DIST/$NAME.dmg"
rm -f "$DMG" "$DMG.sha256"
hdiutil create -quiet -volname "Chatly $VERSION" -srcfolder "$STAGE" -fs HFS+ -format UDZO \
    -imagekey zlib-level=9 -ov "$DMG"
(cd "$DIST" && shasum -a 256 "$NAME.dmg" >"$NAME.dmg.sha256")
SHA="$(awk '{print $1}' "$DIST/$NAME.dmg.sha256")"
SIZE="$(stat -f %z "$DMG")"
APP_SIZE="$(du -sk "$APP" | awk '{print $1}')"
BIN_SIZE="$(stat -f %z "$BIN")"
log "DMG：$DMG（$SIZE 字节）"

# ---- 7. 出包后核对（只读挂载，不出访达窗口）----
if [ "$VERIFY" = 1 ]; then
    hdiutil verify -quiet "$DMG"
    (cd "$DIST" && shasum -a 256 -c "$NAME.dmg.sha256" >/dev/null)
    MNT="$WORK/mnt"
    mkdir -p "$MNT"
    hdiutil attach -readonly -nobrowse -noautoopen -mountpoint "$MNT" -quiet "$DMG"
    trap 'hdiutil detach -quiet "$MNT" 2>/dev/null || true' EXIT
    [ -d "$MNT/Chatly.app" ] || { echo "[package] DMG 内没有 Chatly.app" >&2; exit 1; }
    [ "$(readlink "$MNT/Applications")" = "/Applications" ] || { echo "[package] DMG 内 Applications 链接不对" >&2; exit 1; }
    ls -1A "$MNT" >"$WORK/dmg-root.txt"
    for k in CFBundleIdentifier CFBundleShortVersionString CFBundleVersion LSMinimumSystemVersion RCEdition; do
        printf '%s=%s\n' "$k" "$(plutil -extract "$k" raw "$MNT/Chatly.app/Contents/Info.plist")"
    done >"$WORK/dmg-plist.txt"
    codesign --verify --strict "$MNT/Chatly.app"
    selftest "$MNT/Chatly.app" >"$WORK/selftest-dmg.txt"
    lipo -archs "$MNT/Chatly.app/Contents/MacOS/chatly" >"$WORK/dmg-archs.txt"
    hdiutil detach -quiet "$MNT"
    trap - EXIT
    log "DMG 核对通过：hdiutil verify、SHA-256、只读挂载结构、Info.plist、codesign、--version 自检"
fi

# ---- 8. 构建记录 ----
cat >"$DIST/$NAME.build-info.txt" <<EOF
name=$NAME.dmg
edition=$EDITION
suffix=$SUFFIX
version=$VERSION
build=$BUILD
bundle_id=$BUNDLE_ID
commit=$COMMIT
dirty=$DIRTY
archs=$archs
minos=13.0
selftest_archs=$SELFTEST_ARCHS
dmg_bytes=$SIZE
dmg_sha256=$SHA
app_kbytes=$APP_SIZE
binary_bytes=$BIN_SIZE
signature=ad-hoc（未用 Developer ID 签名，未公证）
EOF
log "完成：$DMG"
log "SHA-256：$SHA"
