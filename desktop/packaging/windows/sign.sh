#!/usr/bin/env bash
# Windows 代码签名预留入口（022 T062）：证书另行决定，当前只打印计划，不执行任何签名。
# 计划：用 Authenticode（signtool 或 osslsigncode）对 Chatly.exe 先签、再由 ISCC 的 SignTool 指令签安装包与卸载程序，
# 加 RFC 3161 时间戳；签名后 Get-AuthenticodeSignature 核对为 Valid，再重算 .sha256。证书与密码只经脚本读取，不入库。
set -euo pipefail
echo "[sign-win] 未签名：签名证书尚未决定。待定后按本文件注释的计划实现，执行前需用户明确授权。"
echo "[sign-win] 待签产物：${1:-desktop/build-win-pkg/dist/Chatly-windows-x64-setup*.exe 与便携 zip 内的 Chatly.exe}"
