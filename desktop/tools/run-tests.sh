#!/usr/bin/env bash
# CUI 桌面端测试并行执行器（make desktop.test 调用）。
# core_tests 按 CHATLY_TEST_SHARD 分片、每片用独立的夹具副本（测试数据目录都由夹具目录派生，分片互不干扰）；
# ui_tests 单进程；cui_shot 按 CHATLY_SHOT_SHARD 分片写入同一截图目录（文件名按场景区分）。三者同时运行。
# 输出与串行版相同的三行汇总，另把每个核心用例耗时写到 <build>/test-shards/core-times.txt（最慢的排前）。
# 用法：run-tests.sh <构建目录> ；分片数由 CORE_SHARDS / SHOT_SHARDS 环境变量覆盖（默认 8 / 6；核心用例多在等待，分片可多于核数）。
set -u
B="${1:?用法：run-tests.sh <构建目录>}"
CORE_SHARDS="${CORE_SHARDS:-8}"
SHOT_SHARDS="${SHOT_SHARDS:-6}"
MIN_SHOTS="${MIN_SHOTS:-21}"
W="$B/test-shards"
SHOTS="$B/test-shots"

rm -rf "$W" "$SHOTS"
mkdir -p "$W" "$SHOTS"
t0=$(date +%s)
pids=()
names=()

for ((k = 0; k < CORE_SHARDS; k++)); do
    d="$W/core-$k"
    mkdir -p "$d"
    cp -R "$B/core/test-fixtures" "$d/test-fixtures"
    (cd "$d" && CHATLY_TEST_FIXTURES="$d/test-fixtures" CHATLY_TEST_SHARD="$k/$CORE_SHARDS" CHATLY_TEST_TIMES=1 \
        "$B/core/core_tests" >"$d/out.log" 2>&1) &
    pids+=($!)
    names+=("core_tests 分片 $k/$CORE_SHARDS（$d/out.log）")
done

("$B/ui_tests" >"$W/ui.log" 2>&1) &
pids+=($!)
names+=("ui_tests（$W/ui.log）")

for ((k = 0; k < SHOT_SHARDS; k++)); do
    (CHATLY_SHOT_SHARD="$k/$SHOT_SHARDS" "$B/cui_shot" "$SHOTS" >"$W/shot-$k.log" 2>&1) &
    pids+=($!)
    names+=("cui_shot 分片 $k/$SHOT_SHARDS（$W/shot-$k.log）")
done

fail=0
for i in "${!pids[@]}"; do
    if ! wait "${pids[$i]}"; then
        echo "[desktop] 失败：${names[$i]}" >&2
        fail=1
    fi
done

# 核心汇总：各分片最后一行“core_tests：N 个测试，M 个断言，F 个测试失败（X 个断言失败）”求和
sum=$(cat "$W"/core-*/out.log | sed -n 's/^core_tests：\([0-9]*\) 个测试，\([0-9]*\) 个断言，\([0-9]*\) 个测试失败（\([0-9]*\) 个断言失败）$/\1 \2 \3 \4/p' |
    awk '{a+=$1; b+=$2; c+=$3; d+=$4; n++} END {print n, a, b, c, d}')
read -r nsum ran checks ftests fchecks <<<"$sum"
if [ "${nsum:-0}" -ne "$CORE_SHARDS" ]; then
    echo "[desktop] core_tests 有分片没有输出汇总（崩溃或被杀），见 $W/core-*/out.log" >&2
    fail=1
fi
echo "core_tests：${ran:-0} 个测试，${checks:-0} 个断言，${ftests:-0} 个测试失败（${fchecks:-0} 个断言失败）"
grep -h '^\[time\]' "$W"/core-*/out.log | sort -k2,2nr | awk '{print $2 " ms  " $3}' >"$W/core-times.txt"
grep -h '^ui_tests：' "$W/ui.log" || { echo "[desktop] ui_tests 没有输出汇总，见 $W/ui.log" >&2; fail=1; }

n=$(ls "$SHOTS"/*.png 2>/dev/null | wc -l | tr -d ' ')
if [ "$n" -lt "$MIN_SHOTS" ]; then
    echo "[desktop] 截图数量 $n < $MIN_SHOTS" >&2
    fail=1
fi
if [ "$fail" -ne 0 ]; then
    for f in "$W"/core-*/out.log "$W/ui.log" "$W"/shot-*.log; do
        if grep -qE "失败|FAIL|Assertion|ERROR|AddressSanitizer|ThreadSanitizer" "$f" 2>/dev/null; then
            echo "---- $f（末尾 30 行）" >&2
            tail -30 "$f" >&2
        fi
    done
    exit 1
fi
echo "[desktop] 无头场景冒烟通过：$n 张截图"
echo "[desktop] 并行测试耗时 $(($(date +%s) - t0)) s；最慢的核心用例见 $W/core-times.txt："
head -5 "$W/core-times.txt" | sed 's/^/  /'
