// 多语言字符串表生成（022 T089；T060 起文案源为桌面端自己的 desktop/i18n/app_*.arb，9 种语言，不再读 desktop-flutter）
// → desktop/src/i18n/ 下的 C 表。新增 / 修改文案改 desktop/i18n/ 下 9 个 arb（模板 app_zh.arb 带 @键 元数据），再重新生成。
//
//   i18n_keys.h   键的枚举 I18N_<arb 键名>（按键名 ASCII 升序，序号即二分查找下标）与 I18N_KEY_COUNT
//   i18n_data.c   键名表、占位参数说明、每种语言一张 const char* 表（完整性检查保证不缺键；运行时回退链只作防御）
//
// 用法（仓库根目录）：
//   node desktop/tools/gen_i18n.mjs           重新生成
//   node desktop/tools/gen_i18n.mjs --check   只比较，生成内容与磁盘不一致时退出码 1
//
// 消息语法与 Flutter gen-l10n（use-escaping 关闭，即本仓库 l10n.yaml 的设置）一致的子集：
//   {name}                                   参数
//   {name, plural, =0{…} one{…} other{…}}    复数（同 gen-l10n：只认 =0/=1/=2 与 CLDR 类别名，=0/=1/=2 并入
//                                            zero/one/two、同类后写的生效；# 为数字）
//   {name, select, a{…} other{…}}            选择（select 的 =N 分支是本实现的扩展，gen-l10n 不认；arb 里勿用）
// 单引号是普通字符。运行时解析同一语法（src/i18n/i18n.c），这里先做全量校验（完整性检查，T060）：任一语言缺键或多键、
// 值不是非空字符串、语法错误、未声明的参数、
// 各语言实际用到的参数名集合与模板（app_zh.arb）不相等（少用或多用）、plural 参数不是 int、select 参数不是 String、
// 同一参数在不同语言里既作 plural 又作 select 都直接报错
// （同 gen-l10n 只比参数名，zh 写 {count}、ru 写 {count, plural, …} 允许）；plural 的 =N 只能是 =0/=1/=2、
// select 的 =N 最多 18 位、嵌套最多 8 层。只用 Node 内置模块；输出不含时间戳，同输入逐字节相同。
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { REPO_ROOT, cstr, finish } from './cgen.mjs';

const ARB_DIR = 'desktop/i18n';
const TEMPLATE = 'zh';
const OUT_DIR = 'desktop/src/i18n';
/** 与 src/i18n/i18n.h 的 ui_lang 枚举顺序一致（即设置页语言列表顺序，见 desktop-flutter MeLanguagePreference）。 */
export const LANGS = ['en', 'es', 'de', 'fr', 'ja', 'ru', 'hi', 'zh', 'zh_Hant'];

const banner = (what) =>
  `/* 由 desktop/tools/gen_i18n.mjs 从 ${ARB_DIR}/app_*.arb 生成，勿手改。\n * ${what}\n * 重新生成：node desktop/tools/gen_i18n.mjs（校验：加 --check）。 */\n`;

/** 顶层重复键：JSON.parse 会静默取后一份，这里扫一遍把重复当错误（返回重复的键名列表）。 */
export function duplicateTopKeys(text) {
  const seen = new Set();
  const dup = [];
  let depth = 0;
  for (let i = 0; i < text.length; i++) {
    const c = text[i];
    if (c === '"') {
      let j = i + 1;
      while (j < text.length && text[j] !== '"') j += text[j] === '\\' ? 2 : 1;
      if (depth === 1) {
        let k = j + 1;
        while (k < text.length && /\s/.test(text[k])) k++;
        if (text[k] === ':') {   // 是键不是值
          const key = JSON.parse(text.slice(i, j + 1));
          if (seen.has(key)) dup.push(key);
          seen.add(key);
        }
      }
      i = j;
    } else if (c === '{' || c === '[') depth++;
    else if (c === '}' || c === ']') depth--;
  }
  return dup;
}

function loadArb(lang) {
  const file = path.join(REPO_ROOT, ARB_DIR, `app_${lang}.arb`);
  const raw = fs.readFileSync(file, 'utf8');
  const dups = duplicateTopKeys(raw);
  if (dups.length) throw new Error(`${file} 有重复的顶层键：${dups.join('、')}`);
  const j = JSON.parse(raw);
  if (j['@@locale'] !== lang) throw new Error(`${file} 的 @@locale 是 ${j['@@locale']}，期望 ${lang}`);
  return j;
}

// ---------- ICU 子集解析（与运行时 i18n.c 同一语法） ----------

// 同 Flutter gen-l10n pluralCases：=0/=1/=2 并入 zero/one/two，其它 =N 报错（与运行时 plural_case 一致）
const PLURAL_SEL = /^(=[012]|zero|one|two|few|many|other)$/;
const MAX_DEPTH = 8; // 参数块最多嵌套层数，与运行时 FMT_MAX_DEPTH 一致
const WS = /[ \t\r\n]/; // 空白定义与运行时 is_ws 一致

/** 解析消息，返回用到的参数 { name: 'arg'|'plural'|'select' }；语法不对抛错。 */
export function parseMessage(msg, where) {
  const used = {};
  let i = 0;
  const fail = (why) => { throw new Error(`${where}：${why} @${i}：${JSON.stringify(msg)}`); };
  const ws = () => { while (i < msg.length && WS.test(msg[i])) i++; };
  const ident = () => {
    ws();
    const m = msg.slice(i).match(/^[A-Za-z_][A-Za-z0-9_]*/);
    if (!m) fail('需要参数名');
    i += m[0].length;
    ws();
    return m[0];
  };
  // 解析到 stop（'}' 或字符串末尾）为止的消息体
  const body = (inPlural, depth) => {
    while (i < msg.length) {
      const c = msg[i];
      if (c === '}') return;
      if (c !== '{') { i++; continue; }
      if (depth + 1 > MAX_DEPTH) fail(`参数块嵌套超过 ${MAX_DEPTH} 层`);
      i++;
      const name = ident();
      if (msg[i] === '}') { i++; used[name] ??= 'arg'; continue; }
      if (msg[i] !== ',') fail('参数名后需要 } 或 ,');
      i++;
      const type = ident();
      if (type !== 'plural' && type !== 'select') fail(`不支持的参数类型 ${type}`);
      if (msg[i] !== ',') fail('类型后需要 ,');
      i++;
      used[name] = type;
      let hasOther = false, n = 0;
      for (;;) {
        ws();
        if (msg[i] === '}') { i++; break; }
        const m = msg.slice(i).match(/^(=\d+|[A-Za-z0-9_]+)/);
        if (!m) fail('需要选项名');
        if (type === 'plural' && !PLURAL_SEL.test(m[1])) fail(`复数选项 ${m[1]} 不合法（只能是 =0/=1/=2/zero/one/two/few/many/other）`);
        if (/^=\d{19,}$/.test(m[1])) fail(`=N 超过 18 位：${m[1]}`); // select 的 =N，与运行时 FMT_MAX_SEL_DIGITS 一致
        if (m[1] === 'other') hasOther = true;
        i += m[1].length;
        ws();
        if (msg[i] !== '{') fail('选项后需要 {');
        i++;
        body(type === 'plural' || inPlural, depth + 1);
        if (msg[i] !== '}') fail('选项未闭合');
        i++;
        n++;
      }
      if (!n || !hasOther) fail(`${type} 必须有 other 选项`);
    }
  };
  body(false, 0);
  if (i < msg.length) fail('多余的 }');
  return used;
}

/** 占位参数元数据 → 运行时说明串：name:t 以空格分隔；t = n（整数，按语言分组）| i（整数）| s（字符串）| d（日期时间，调用方传格式化好的字符串）。 */
function paramSpec(key, meta) {
  const ph = meta?.placeholders;
  if (!ph || !Object.keys(ph).length) return null;
  const out = [];
  for (const [name, p] of Object.entries(ph)) {
    let t;
    if (p.type === 'int' || p.type === 'num' || p.type === 'double') {
      if (p.type !== 'int') throw new Error(`${key}.${name}：暂只支持 int 数字参数`);
      if (!p.format) t = 'i';
      else if (p.format === 'decimalPattern') t = 'n';
      else throw new Error(`${key}.${name}：不支持的数字格式 ${p.format}`);
    } else if (p.type === 'String' || p.type === undefined) t = 's';
    else if (p.type === 'DateTime') t = 'd';
    else throw new Error(`${key}.${name}：不支持的参数类型 ${p.type}`);
    out.push(`${name}:${t}`);
  }
  return out.join(' ');
}

/**
 * 某语言消息用到的参数（parseMessage 的结果）与模板比较，同 Flutter gen-l10n：只比参数名集合（各语言可以
 * 一个写 {count}、一个写 {count, plural, …}）；用到的名字必须在 spec 里声明；plural 参数必须是 int（spec 类型 n/i），
 * 否则运行时只收整数的 plural 永远选不到分支。spec 为 paramSpec 格式的说明串（name:t 空格分隔，可为 null）。不合格抛错。
 */
export function checkParams(where, used, tplUsed, spec) {
  const types = Object.fromEntries((spec ? spec.split(' ') : []).map((x) => x.split(':')));
  for (const name of Object.keys(used)) if (!(name in types)) throw new Error(`${where} 用了未声明的参数 ${name}`);
  const names = (u) => Object.keys(u).sort().join(',');
  if (names(used) !== names(tplUsed)) throw new Error(`${where} 的参数 [${names(used)}] 与模板 [${names(tplUsed)}] 不一致`);
  for (const [name, kind] of Object.entries(used)) {
    if (kind === 'plural' && types[name] !== 'n' && types[name] !== 'i')
      throw new Error(`${where} 的 plural 参数 ${name} 必须是 int，声明为 ${types[name]}`);
    if (kind === 'select' && types[name] !== 's')
      throw new Error(`${where} 的 select 参数 ${name} 必须是 String，声明为 ${types[name]}`);
  }
}

/**
 * 同一个键在各语言里对同一参数的用法不能既有 plural 又有 select（gen-l10n 同样报错）；只写 {name} 的不算冲突。
 * usedList 为各语言 parseMessage 结果（缺译为 null）。
 */
export function checkKinds(where, usedList) {
  const seen = {};
  for (const used of usedList) {
    if (!used) continue;
    for (const [name, kind] of Object.entries(used)) {
      if (kind !== 'plural' && kind !== 'select') continue;
      if (seen[name] && seen[name] !== kind) throw new Error(`${where} 的参数 ${name} 在不同语言里既作 plural 又作 select`);
      seen[name] = kind;
    }
  }
}

/** 本脚本是否被直接运行：两边都取 realpath（符号链接、Windows 盘符大小写不同也成立），不能比较时按否。 */
export function isMainModule(metaUrl, argv1) {
  if (!argv1) return false;
  try {
    const real = (p) => fs.realpathSync.native(p);
    const a = real(fileURLToPath(metaUrl)), b = real(path.resolve(argv1));
    return same(a, b);
  } catch {
    // realpathSync.native 在少数文件系统上会报错：退回 JS 版 realpath，再退回字面路径，不直接按“没被运行”放行
    try {
      return same(fs.realpathSync(fileURLToPath(metaUrl)), fs.realpathSync(path.resolve(argv1)));
    } catch {
      return same(path.resolve(fileURLToPath(metaUrl)), path.resolve(argv1));
    }
  }
}

function same(a, b) {
  return process.platform === 'win32' ? a.toLowerCase() === b.toLowerCase() : a === b;
}

export function loadArbs() {
  return Object.fromEntries(LANGS.map((l) => [l, loadArb(l)]));
}

/**
 * 完整性检查 + 生成。arbs 为 { 语言: arb 对象 }（LANGS 全部 9 种）。不合格抛错（缺键、多键、空串、占位符不一致等）。
 * 返回 { files, stats }。测试直接传构造的 arbs。
 */
export function generate(arbs = loadArbs()) {
  for (const l of LANGS) if (!arbs[l]) throw new Error(`缺少语言 ${l} 的文案文件 app_${l}.arb`);
  const tpl = arbs[TEMPLATE];
  const keys = Object.keys(tpl).filter((k) => !k.startsWith('@')).sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
  for (const k of keys) if (!/^[A-Za-z][A-Za-z0-9_]*$/.test(k)) throw new Error(`键名不能作 C 标识符：${k}`);
  const stats = { plural: 0, select: 0, params: 0, missing: {} };
  // 模板里用到却未在 @key.placeholders 声明的参数，gen-l10n 会推断类型；这里在任一语言里作 plural 用的补成整数，
  // 其余补成字符串参数。
  const inferred = [];
  const parseIn = (lang, k) => {
    const v = arbs[lang][k];
    if (v === undefined) return null; // 缺译（下面按缺键报错）
    if (typeof v !== 'string') throw new Error(`app_${lang}.arb ${k} 不是字符串`);
    if (!v.trim()) throw new Error(`app_${lang}.arb ${k} 是空串`);
    return parseMessage(v, `app_${lang}.arb ${k}`);
  };
  const parsed = Object.fromEntries(LANGS.map((lang) => [lang, keys.map((k) => parseIn(lang, k))]));
  const specs = keys.map((k, idx) => {
    let spec = paramSpec(k, tpl[`@${k}`]);
    const declared = spec ? spec.split(' ').map((x) => x.split(':')[0]) : [];
    for (const name of Object.keys(parsed[TEMPLATE][idx]))
      if (!declared.includes(name)) {
        const plural = LANGS.some((l) => parsed[l][idx]?.[name] === 'plural');
        spec = `${spec ? `${spec} ` : ''}${name}:${plural ? 'i' : 's'}`;
        inferred.push(`${k}.${name}`);
      }
    return spec;
  });
  for (const lang of LANGS) {
    const arb = arbs[lang];
    stats.missing[lang] = 0;
    for (const k of Object.keys(arb)) if (!k.startsWith('@') && !(k in tpl)) throw new Error(`app_${lang}.arb 有模板中不存在的键 ${k}`);
    keys.forEach((k, idx) => {
      if (lang === TEMPLATE) checkKinds(k, LANGS.map((l) => parsed[l][idx]));
      const used = parsed[lang][idx];
      if (!used) { stats.missing[lang]++; return; }
      checkParams(`app_${lang}.arb ${k}`, used, parsed[TEMPLATE][idx], specs[idx]);
      if (lang === TEMPLATE) {
        if (Object.values(used).includes('plural')) stats.plural++;
        if (Object.values(used).includes('select')) stats.select++;
        if (specs[idx]) stats.params++;
      }
    });
  }

  const missing = Object.entries(stats.missing).filter(([, n]) => n > 0);
  if (missing.length) {
    const sample = (lang) => keys.filter((k) => arbs[lang][k] === undefined).slice(0, 5).join(', ');
    throw new Error(`缺键（每种语言都必须有模板 app_${TEMPLATE}.arb 的全部键）：${missing.map(([l, n]) => `app_${l}.arb 缺 ${n} 个（${sample(l)}${n > 5 ? '…' : ''}）`).join('；')}`);
  }

  let h = banner(`共 ${keys.length} 个键；用法见 i18n.h（TR(键名) / TRF(缓冲区, 键名, 参数…)）。`);
  h += '#pragma once\n\ntypedef enum {\n';
  for (const k of keys) h += `    I18N_${k},\n`;
  h += '    I18N_KEY_COUNT\n} ui_msg_id;\n';

  let c = banner('数据表；查找、回退与格式化在 i18n.c。');
  c += '#include "i18n_data.h"\n\n#include <stddef.h>\n\n';
  c += '/* 键名，ASCII 升序（ui_i18n_find 二分查找） */\nconst char *const ui_i18n_key_names[I18N_KEY_COUNT] = {\n';
  for (const k of keys) c += `    ${cstr(k)},\n`;
  c += '};\n\n/* 占位参数说明（无参数为 NULL）：name:t，t = n 整数按语言分组 / i 整数 / s 字符串 / d 日期时间（调用方传字符串） */\n';
  c += 'const char *const ui_i18n_param_specs[I18N_KEY_COUNT] = {\n';
  keys.forEach((k, idx) => { if (specs[idx]) c += `    [I18N_${k}] = ${cstr(specs[idx])},\n`; });
  c += '};\n';
  for (const lang of LANGS) {
    // 按键序逐行一条（第 N 行对应 ui_i18n_key_names[N]），缺译写 NULL；不写指示符以控制文件体积
    c += `\n/* ${lang}（app_${lang}.arb），顺序同 ui_i18n_key_names */\nstatic const char *const tr_${lang}[I18N_KEY_COUNT] = {\n`;
    for (const k of keys) c += `    ${arbs[lang][k] !== undefined ? cstr(arbs[lang][k]) : 'NULL'},\n`;
    c += '};\n';
  }
  c += `\nconst char *const *const ui_i18n_tables[UI_LANG_COUNT] = { ${LANGS.map((l) => `tr_${l}`).join(', ')} };\n`;

  let dh = banner('i18n.c 与生成数据之间的内部接口，界面代码不直接包含。');
  dh += '#pragma once\n#include "i18n.h"\n\n';
  dh += 'extern const char *const ui_i18n_key_names[I18N_KEY_COUNT];\n';
  dh += 'extern const char *const ui_i18n_param_specs[I18N_KEY_COUNT];\n';
  dh += 'extern const char *const *const ui_i18n_tables[UI_LANG_COUNT];\n';

  stats.inferred = inferred;
  return {
    files: { [`${OUT_DIR}/i18n_keys.h`]: h, [`${OUT_DIR}/i18n_data.h`]: dh, [`${OUT_DIR}/i18n_data.c`]: c },
    stats: { keys: keys.length, ...stats },
  };
}

if (isMainModule(import.meta.url, process.argv[1])) {
const { files, stats } = generate();
console.log(`[gen_i18n] ${stats.keys} 个键 × ${LANGS.length} 种语言；带参数 ${stats.params}，plural ${stats.plural}，select ${stats.select}；缺译 ${JSON.stringify(stats.missing)}；未声明按用法推断 ${stats.inferred.join(', ') || '无'}`);
finish('gen_i18n', files, process.argv.includes('--check'));
}
