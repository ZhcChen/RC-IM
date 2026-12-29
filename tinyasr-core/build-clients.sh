#!/usr/bin/env bash
#
# 构建 TinyASR 跨平台原生产物（GPL-3.0-or-later + Section 7 App Store permission）：
#   - android: 编译 Rust staticlib (arm64-v8a / armeabi-v7a / x86_64) + C JNI 桥接
#              -> android-app/app/src/main/jniLibs/<abi>/libtinyasr_jni.so
#   - macos:   编译 arm64 + x86_64 通用静态库
#              -> tinyasr-core/target/macos-universal-static/release/libtinyasr.a
#   - windows: 编译 x86_64-pc-windows-gnu 静态库（供 zig cc MinGW ABI 链接）
#              -> tinyasr-core/target/x86_64-pc-windows-gnu/release/libtinyasr.a
#
# 用法：
#   ./tinyasr-core/build-clients.sh [android|macos|windows|all]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE="$ROOT/tinyasr-core"
NDK_HOME="${ANDROID_NDK_HOME:-${ANDROID_HOME:-$HOME/Library/Android/sdk}/ndk/28.2.13676358}"
target="${1:-all}"

# 映射本机路径为中性前缀，避免二进制带出 /Users/<user>/... 绝对路径
configure_remap_path_prefix() {
  local cargo_home="${CARGO_HOME:-$HOME/.cargo}"
  local rustup_home="${RUSTUP_HOME:-$HOME/.rustup}"
  local sep=$'\x1f'
  local flags=""
  if [[ -n "${CARGO_ENCODED_RUSTFLAGS:-}" ]]; then
    flags="$CARGO_ENCODED_RUSTFLAGS"
  elif [[ -n "${RUSTFLAGS:-}" ]]; then
    local word
    for word in $RUSTFLAGS; do
      flags="${flags:+$flags$sep}$word"
    done
  fi
  local mapping
  for mapping in "$cargo_home=/cargo" "$rustup_home=/rustup" "$ROOT=/redcode-im"; do
    flags="${flags:+$flags$sep}--remap-path-prefix=$mapping"
  done
  unset RUSTFLAGS
  export CARGO_ENCODED_RUSTFLAGS="$flags"
}
configure_remap_path_prefix

ensure_target() {
  local triple="$1"
  if ! rustup target list --installed | grep -qx "$triple"; then
    rustup target add "$triple"
  fi
}

check_no_home_leak() {
  local file="$1"
  if grep -a -q '/Users/' "$file"; then
    echo "错误：产物 $file 中检测到本机路径 /Users/，请检查 --remap-path-prefix 与编译参数" >&2
    exit 1
  fi
}

build_android_abi() {
  local rust_triple="$1"
  local abi="$2"
  local clang_bin="$3"
  local strip_bin="$4"

  ensure_target "$rust_triple"
  if [[ "$rust_triple" == "armv7-linux-androideabi" ]]; then
    local sep=$'\x1f'
    CARGO_ENCODED_RUSTFLAGS="${CARGO_ENCODED_RUSTFLAGS}${sep}-C${sep}target-feature=+neon" \
      cargo build --manifest-path "$CORE/Cargo.toml" --release --features c-api --target "$rust_triple"
  else
    cargo build --manifest-path "$CORE/Cargo.toml" --release --features c-api --target "$rust_triple"
  fi

  local static_lib="$CORE/target/$rust_triple/release/libtinyasr.a"
  local out_dir="$ROOT/android-app/app/src/main/jniLibs/$abi"
  local out_so="$out_dir/libtinyasr_jni.so"
  mkdir -p "$out_dir"

  # 使用 -ffile-prefix-map 消除 C 文件绝对路径，-Wl,--gc-sections 裁掉未用符号
  "$clang_bin" \
    -shared -O2 -fPIC -fvisibility=hidden \
    -ffile-prefix-map="$ROOT=/redcode-im" \
    -I"$CORE/include" \
    "$CORE/jni/tinyasr_jni.c" \
    "$static_lib" \
    -Wl,--gc-sections \
    -Wl,-soname,libtinyasr_jni.so \
    -lm -ldl -llog \
    -o "$out_so"

  "$strip_bin" --strip-unneeded "$out_so"
  check_no_home_leak "$out_so"
  ls -lh "$out_so"
}

build_android() {
  local toolchain="$NDK_HOME/toolchains/llvm/prebuilt/darwin-x86_64/bin"
  if [[ ! -x "$toolchain/aarch64-linux-android24-clang" ]]; then
    echo "NDK 工具链缺失: $toolchain（可用 ANDROID_NDK_HOME 指定）" >&2
    exit 1
  fi
  local strip_bin="$toolchain/llvm-strip"

  build_android_abi aarch64-linux-android arm64-v8a "$toolchain/aarch64-linux-android24-clang" "$strip_bin"
  build_android_abi armv7-linux-androideabi armeabi-v7a "$toolchain/armv7a-linux-androideabi24-clang" "$strip_bin"
  build_android_abi x86_64-linux-android x86_64 "$toolchain/x86_64-linux-android24-clang" "$strip_bin"
  echo "Android libtinyasr_jni.so 已输出到 android-app/app/src/main/jniLibs/{arm64-v8a,armeabi-v7a,x86_64}/"
}

build_macos() {
  export MACOSX_DEPLOYMENT_TARGET=13.0
  ensure_target aarch64-apple-darwin
  ensure_target x86_64-apple-darwin
  cargo build --manifest-path "$CORE/Cargo.toml" --release --features c-api --target aarch64-apple-darwin
  cargo build --manifest-path "$CORE/Cargo.toml" --release --features c-api --target x86_64-apple-darwin

  local universal="$CORE/target/macos-universal-static/release"
  rm -rf "$universal"
  mkdir -p "$universal"
  lipo -create \
    "$CORE/target/aarch64-apple-darwin/release/libtinyasr.a" \
    "$CORE/target/x86_64-apple-darwin/release/libtinyasr.a" \
    -output "$universal/libtinyasr.a"
  ls -lh "$universal/libtinyasr.a"
  lipo -info "$universal/libtinyasr.a"
}

build_windows() {
  ensure_target x86_64-pc-windows-gnu
  cargo build --manifest-path "$CORE/Cargo.toml" --release --features c-api --target x86_64-pc-windows-gnu
  local win_lib="$CORE/target/x86_64-pc-windows-gnu/release/libtinyasr.a"
  ls -lh "$win_lib"
}

case "$target" in
  android) build_android ;;
  macos) build_macos ;;
  windows) build_windows ;;
  all)
    build_android
    build_macos
    build_windows
    ;;
  *)
    echo "未知目标: $target（android|macos|windows|all）" >&2
    exit 1
    ;;
esac
