#!/bin/sh
# 用 desktop-macos 的 Swift 实现生成记住密码夹具（022 T075）。需要本机 swiftc（macOS）。
# 用法（仓库根目录）：sh desktop/core/tests/fixtures/remember/gen.sh
# 临时文件放 .claude/scratch/remember-gen（不写 /tmp）。夹具只含虚构账号与密码。
set -eu
ROOT=$(cd "$(dirname "$0")/../../../../.." && pwd)
HERE="$ROOT/desktop/core/tests/fixtures/remember"
WORK="$ROOT/.claude/scratch/remember-gen"
mkdir -p "$WORK"
# 原文件只去掉 `import RedCodeCore`（AppLog 由 main.swift 提供空实现），其余逐字使用
sed '/^import RedCodeCore$/d' "$ROOT/desktop-macos/Sources/RedCodeMacFeatures/Auth/RememberedPasswords.swift" \
    > "$WORK/RememberedPasswords.swift"
swiftc -O -o "$WORK/gen" "$WORK/RememberedPasswords.swift" "$HERE/main.swift"
"$WORK/gen" "$HERE/remembered_passwords.json" "$WORK/store"
echo "written $HERE/remembered_passwords.json"
