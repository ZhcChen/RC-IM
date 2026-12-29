#!/usr/bin/env bash
#
# 构建 E2EE 共享核心的原生端链接产物：
#   - host（aarch64-apple-darwin）cdylib：Android JVM 单测经 JNA 加载
#   - Android arm64-v8a / armeabi-v7a / x86_64 .so：拷贝到 android-app jniLibs
#     （armeabi-v7a 供 32 位系统的低端机，如 Android Go 版的 Moto E15）
#   - iOS aarch64-apple-ios / simulator staticlib：供 App Xcode 工程链接
#   - macOS arm64 + x86_64 通用 staticlib（target/macos-universal-static/release，只含 .a）：
#     供 ios-app/Package.swift 宿主 `swift test` 与 desktop-macos 链接
#
# 用法：
#   ANDROID_NDK_HOME=... ./e2ee-core/build-mobile.sh   # 默认全量
#   ./e2ee-core/build-mobile.sh host                    # 只构建 host
#   ./e2ee-core/build-mobile.sh android                 # 只构建 Android
#   ./e2ee-core/build-mobile.sh ios                     # 只构建 iOS
#   ./e2ee-core/build-mobile.sh macos                   # 只构建 macOS 通用静态库
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE="$ROOT/e2ee-core"
RELEASE_DIR="$CORE/target/aarch64-apple-darwin/release"
NDK_HOME="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/28.2.13676358}"

target="${1:-all}"

# 把构建机路径（cargo 依赖源码、rustup 工具链、仓库根）映射为中性前缀，避免产物（panic 位置、调试信息）
# 带出 /Users/<用户名>/...（018 T016）。用 CARGO_ENCODED_RUSTFLAGS（\x1f 分隔）以容纳含空格的路径，
# 并保留调用方已有的 RUSTFLAGS / CARGO_ENCODED_RUSTFLAGS。多条映射同时命中时 rustc 取最后一条。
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

build_host() {
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target aarch64-apple-darwin
  echo "host 产物: $RELEASE_DIR/libredcode_e2ee_core.{a,dylib}"
}

build_android() {
  local toolchain="$NDK_HOME/toolchains/llvm/prebuilt/darwin-x86_64/bin"
  if [[ ! -x "$toolchain/aarch64-linux-android24-clang" ]]; then
    echo "NDK 工具链缺失: $toolchain（可用 ANDROID_NDK_HOME 指定）" >&2
    exit 1
  fi
  export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$toolchain/aarch64-linux-android24-clang"
  export CARGO_TARGET_X86_64_LINUX_ANDROID_LINKER="$toolchain/x86_64-linux-android24-clang"
  export CARGO_TARGET_ARMV7_LINUX_ANDROIDEABI_LINKER="$toolchain/armv7a-linux-androideabi24-clang"
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target aarch64-linux-android
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target armv7-linux-androideabi
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target x86_64-linux-android

  local jni="$ROOT/android-app/app/src/main/jniLibs"
  mkdir -p "$jni/arm64-v8a" "$jni/armeabi-v7a" "$jni/x86_64"
  cp "$CORE/target/aarch64-linux-android/release/libredcode_e2ee_core.so" "$jni/arm64-v8a/"
  cp "$CORE/target/armv7-linux-androideabi/release/libredcode_e2ee_core.so" "$jni/armeabi-v7a/"
  cp "$CORE/target/x86_64-linux-android/release/libredcode_e2ee_core.so" "$jni/x86_64/"
  echo "Android 产物已拷贝到 $jni"
}

build_ios() {
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target aarch64-apple-ios
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target aarch64-apple-ios-sim
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target x86_64-apple-ios
  local simulator="$CORE/target/ios-simulator-universal/release"
  mkdir -p "$simulator"
  lipo -create \
    "$CORE/target/aarch64-apple-ios-sim/release/libredcode_e2ee_core.a" \
    "$CORE/target/x86_64-apple-ios/release/libredcode_e2ee_core.a" \
    -output "$simulator/libredcode_e2ee_core.a"
  echo "iOS 产物:"
  # 真机：单独准备一个只含静态库的目录。cargo 的产物目录里同时有 .a 与 .dylib（crate-type 含 cdylib），
  # 链接器（-lredcode_e2ee_core）会优先选 .dylib，把构建机上的绝对路径写进可执行文件，真机启动即崩溃
  # （dyld: Library not loaded: /Users/.../libredcode_e2ee_core.dylib）。所以 Xcode 工程只能指向这个目录。
  local device="$CORE/target/ios-device-static/release"
  rm -rf "$device"
  mkdir -p "$device"
  cp "$CORE/target/aarch64-apple-ios/release/libredcode_e2ee_core.a" "$device/libredcode_e2ee_core.a"

  ls -lh "$CORE"/target/{aarch64-apple-ios,aarch64-apple-ios-sim,x86_64-apple-ios}/release/libredcode_e2ee_core.a
  lipo -info "$simulator/libredcode_e2ee_core.a"
}

build_macos() {
  # 与 ios-app/Package.swift 的 .macOS(.v13) 对齐，避免链接时出现“built for newer macOS”告警。
  export MACOSX_DEPLOYMENT_TARGET=13.0
  local installed
  installed="$(rustup target list --installed)"
  for triple in aarch64-apple-darwin x86_64-apple-darwin; do
    grep -qx "$triple" <<<"$installed" || rustup target add "$triple"
  done
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target aarch64-apple-darwin
  cargo build --manifest-path "$CORE/Cargo.toml" --release --target x86_64-apple-darwin
  # 与 iOS 真机同理：cargo 产物目录同时有 .a 与 .dylib，-lredcode_e2ee_core 会优先 .dylib 并写入构建机绝对路径，
  # 所以 macOS 只链接这个只含通用静态库的目录。
  local universal="$CORE/target/macos-universal-static/release"
  rm -rf "$universal"
  mkdir -p "$universal"
  lipo -create \
    "$CORE/target/aarch64-apple-darwin/release/libredcode_e2ee_core.a" \
    "$CORE/target/x86_64-apple-darwin/release/libredcode_e2ee_core.a" \
    -output "$universal/libredcode_e2ee_core.a"
  echo "macOS 产物: $universal/libredcode_e2ee_core.a"
  lipo -info "$universal/libredcode_e2ee_core.a"
}

case "$target" in
  host) build_host ;;
  android) build_android ;;
  ios) build_ios ;;
  macos) build_macos ;;
  all)
    build_host
    build_android
    build_ios
    build_macos
    ;;
  *)
    echo "未知目标: $target（host|android|ios|macos|all）" >&2
    exit 1
    ;;
esac
