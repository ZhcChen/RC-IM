// desktop/tools 下生成器共用的小工具：C 字面量转义、写文件或 --check 比较。只用 Node 内置模块。
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');

/**
 * UTF-8 原样写进 C 字符串字面量（构建统一用 UTF-8 源码：zig/clang 默认，MSVC 由 /utf-8 保证）。
 * 转义 \ " 与控制字符；? 一律写成 \?，避免 C99 三字符组（??) 等）被预处理器替换。
 */
export function cstr(s) {
  let out = '"';
  for (const ch of s) {
    const c = ch.codePointAt(0);
    if (ch === '\\') out += '\\\\';
    else if (ch === '"') out += '\\"';
    else if (ch === '?') out += '\\?';
    else if (ch === '\n') out += '\\n';
    else if (ch === '\t') out += '\\t';
    else if (c < 0x20 || c === 0x7f) out += `\\${c.toString(8).padStart(3, '0')}`;
    else out += ch;
  }
  return out + '"';
}

/** 浮点常量：最多 4 位小数，整数不带小数点以外的尾巴（1 → 1.0f）。 */
export function cfloat(v) {
  const r = Math.round(v * 10000) / 10000;
  const s = Object.is(r, -0) ? '0' : String(r);
  return (s.includes('.') || s.includes('e') ? s : `${s}.0`) + 'f';
}

/**
 * 生成结果 { 相对仓库根的路径: 字符串 }。check=true 时只比较，返回不一致的路径列表；否则写盘并返回空列表。
 */
export function emit(files, check) {
  const stale = [];
  for (const [rel, content] of Object.entries(files)) {
    const abs = path.join(REPO_ROOT, rel);
    const old = fs.existsSync(abs) ? fs.readFileSync(abs, 'utf8') : null;
    if (old === content) continue;
    if (check) stale.push(rel);
    else {
      fs.mkdirSync(path.dirname(abs), { recursive: true });
      fs.writeFileSync(abs, content);
    }
  }
  return stale;
}

export function finish(name, files, check) {
  const stale = emit(files, check);
  if (check && stale.length) {
    console.error(`[${name}] 生成内容与磁盘不一致：\n  ${stale.join('\n  ')}\n重新生成：node desktop/tools/${name}.mjs`);
    process.exit(1);
  }
  const bytes = Object.values(files).reduce((n, s) => n + Buffer.byteLength(s), 0);
  console.log(`[${name}] ${check ? '校验通过' : '已生成'}：${Object.keys(files).length} 个文件，${bytes} 字节`);
}
