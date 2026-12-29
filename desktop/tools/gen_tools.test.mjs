// desktop/tools 生成器的自检（Node 内置 node:test）：node --test desktop/tools/gen_tools.test.mjs
// make desktop.test 会运行。
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { REPO_ROOT, cstr, cfloat } from './cgen.mjs';
import { arcPts, polylines, generateAll } from './gen_design.mjs';
import { parseMessage, checkParams, checkKinds, generate as generateI18n, LANGS } from './gen_i18n.mjs';
import { parsePath } from '../../ui-v4/scripts/gen-icons.mjs';

/** 按 C99 规则解码字符串字面量（只覆盖 cstr 会产生的转义），返回 UTF-8 字节。 */
function decodeC(lit) {
  assert.equal(lit[0], '"');
  assert.equal(lit.at(-1), '"');
  const body = Buffer.from(lit.slice(1, -1), 'utf8');
  const out = [];
  for (let i = 0; i < body.length; i++) {
    const c = body[i];
    if (c === 0x22) assert.fail('字面量内出现未转义的 "');
    // 三字符组：??x 在 C99 预处理阶段会被替换，字面量里不能出现连续两个未转义的 ?
    if (c === 0x3f && body[i + 1] === 0x3f) assert.fail('字面量内出现 ??');
    if (c !== 0x5c) { out.push(c); continue; }
    const e = String.fromCharCode(body[++i]);
    if (e === 'n') out.push(10);
    else if (e === 't') out.push(9);
    else if (e === '\\' || e === '"' || e === '?') out.push(e.charCodeAt(0));
    else if (/[0-7]/.test(e)) {
      // 八进制最多 3 位：cstr 总写满 3 位，后面紧跟的数字不能被吞进转义
      let v = 0, k = 0;
      while (k < 3 && /[0-7]/.test(String.fromCharCode(body[i]))) { v = v * 8 + (body[i] - 48); i++; k++; }
      i--;
      out.push(v);
    } else assert.fail(`未知转义 \\${e}`);
  }
  return Buffer.from(out);
}

const roundTrip = (s) => assert.deepEqual(decodeC(cstr(s)), Buffer.from(s, 'utf8'), JSON.stringify(s));

test('cstr：反斜杠、引号与问号', () => {
  assert.equal(cstr('a\\b"c'), '"a\\\\b\\"c"');
  assert.equal(cstr('Ban {name}??)'), '"Ban {name}\\?\\?)"');
  for (const s of ['a\\b', '"q"', '??=', '???', '?', 'x??/y', '\\\\', '']) roundTrip(s);
});

test('cstr：控制字符后紧跟数字', () => {
  assert.equal(cstr('\x01' + '2'), '"\\0012"');
  for (const s of ['\x012', '\x0177', '\x1f0', '\x7f1', '\n1', '\t9', '\r7', '\x00' + '5']) roundTrip(s);
});

test('cstr：非 ASCII 原样保留', () => {
  for (const s of ['输入消息…', 'Непрочитанных', 'हिन्दी', '😀❤️', 'Español ¿?', '  ']) {
    roundTrip(s);
    assert.ok(cstr(s).includes(s.replace(/\?/g, '\\?')));
  }
});

test('cfloat', () => {
  assert.equal(cfloat(1), '1.0f');
  assert.equal(cfloat(-0), '0.0f');
  assert.equal(cfloat(0.123456), '0.1235f');
  assert.equal(cfloat(1.7), '1.7f');
});

test('arcPts：半径为 0 按直线、端点重合省略，不产生 NaN', () => {
  assert.deepEqual(arcPts(0, 0, 0, 5, 0, 0, 1, 10, 0), [[10, 0]]);
  assert.deepEqual(arcPts(0, 0, 5, 0, 0, 0, 1, 10, 0), [[10, 0]]);
  assert.deepEqual(arcPts(3, 3, 5, 5, 0, 0, 1, 3, 3), []);
  const pts = arcPts(0, 0, 5, 5, 0, 0, 1, 10, 0);
  assert.ok(pts.length >= 4 && pts.flat().every(Number.isFinite));
  const polys = polylines(parsePath('M1 1 A0 0 0 0 1 5 5 L6 6'));
  assert.deepEqual(polys[0].pts, [[1, 1], [5, 5], [6, 6]]);
});

test('parseMessage：与运行时同一语法', () => {
  assert.deepEqual(parseMessage('{a} {n, plural, =0{x} one{# y} other{# z}}', 't'), { a: 'arg', n: 'plural' });
  assert.deepEqual(parseMessage('{\tn\r\n, select, a{x} other{y}}', 't'), { n: 'select' });
  assert.deepEqual(parseMessage("It's #1", 't'), {});
  const bad = [
    '{n, plural, =1234567890123456789{x} other{y}}', // =N 超过 18 位
    '{n, plural, =3{x} other{y}}',                   // 同 gen-l10n：plural 只认 =0/=1/=2
    '{n, plural, =01{x} other{y}}',
    '{n, plural, =123456789012345678{x} other{y}}',
    '{g, select, =1234567890123456789{x} other{y}}', // select 的 =N 仍限 18 位
    '{n, plural, few{x}}',                           // 缺 other
    '{n, plural, lots{x} other{y}}',                 // 复数选项名不合法
    '{n, date, x{y} other{z}}',                      // 不支持的类型
    '{n',                                            // 不配对
    'a }',                                           // 多余的 }
    '{n }',                                     // NBSP 不算空白（与运行时一致）
  ];
  for (const m of bad) assert.throws(() => parseMessage(m, 't'), undefined, m);
  for (const m of ['{n, plural, =0{a} =1{b} =2{c} zero{d} one{e} two{f} few{g} many{h} other{i}}',
    '{n, plural, one{a} one{b} other{c}}', '{g, select, =123456789012345678{x} other{y}}'])
    assert.doesNotThrow(() => parseMessage(m, 't'), m);
  // 嵌套：8 层可以，9 层报错
  const nest = (d) => (d === 0 ? 'x' : `{n${d}, select, a{${nest(d - 1)}} other{y}}`);
  assert.doesNotThrow(() => parseMessage(nest(8), 't'));
  assert.throws(() => parseMessage(nest(9), 't'));
});

test('checkParams：同 gen-l10n 只比参数名，plural 参数须为 int', () => {
  const p = (m) => parseMessage(m, 't');
  const tpl = p('{count} 条');
  // zh 写 {count}、ru 写 {count, plural, …}：Flutter 允许
  assert.doesNotThrow(() => checkParams('ru', p('{count, plural, one{# a} other{# b}}'), tpl, 'count:n'));
  assert.doesNotThrow(() => checkParams('ru', p('{count, plural, other{#}}'), tpl, 'count:i'));
  assert.doesNotThrow(() => checkParams('zh', tpl, tpl, 'count:n'));
  // 参数名集合不同：少用、多用都报错
  assert.throws(() => checkParams('ru', p('无参数'), tpl, 'count:n'), /不一致/);
  assert.throws(() => checkParams('ru', p('{count}{name}'), tpl, 'count:n name:s'), /不一致/);
  // 未声明
  assert.throws(() => checkParams('ru', p('{other}'), tpl, 'count:n'), /未声明/);
  assert.throws(() => checkParams('ru', p('{count}'), tpl, null), /未声明/);
  // plural 参数声明成字符串或日期：运行时只收整数，选不到分支
  assert.throws(() => checkParams('ru', p('{count, plural, other{#}}'), tpl, 'count:s'), /必须是 int/);
  assert.throws(() => checkParams('ru', p('{count, plural, other{#}}'), tpl, 'count:d'), /必须是 int/);
  // select 参数须为 String
  const sel = p('{g, select, a{A} other{B}}');
  assert.doesNotThrow(() => checkParams('zh', sel, sel, 'g:s'));
  assert.throws(() => checkParams('zh', sel, sel, 'g:i'), /必须是 String/);
  assert.throws(() => checkParams('zh', sel, sel, 'g:d'), /必须是 String/);
});

test('checkKinds：同一参数在不同语言里不能既作 plural 又作 select', () => {
  const p = (m) => parseMessage(m, 't');
  assert.throws(() => checkKinds('k', [p('{g, select, a{A} other{B}}'), p('{g, plural, other{#}}')]), /既作 plural 又作 select/);
  assert.doesNotThrow(() => checkKinds('k', [p('{g}'), p('{g, plural, other{#}}'), null, p('{g, plural, one{x} other{#}}')]));
  assert.doesNotThrow(() => checkKinds('k', [p('{g}'), p('{g, select, a{A} other{B}}')]));
});

test('主色令牌：每个主色的浅/深两套都按字段名完整初始化（不依赖字段顺序）', () => {
  const files = generateAll();
  const h = files['desktop/src/theme/v4_tokens.h'], c = files['desktop/src/theme/v4_tokens.c'];
  const struct = h.match(/typedef struct \{([^}]*)\} v4_accent_tokens;/);
  assert.ok(struct, 'v4_accent_tokens 结构');
  const fields = [...struct[1].matchAll(/uint32_t (\w+);/g)].map((m) => m[1]).sort();
  assert.ok(fields.includes('accent') && fields.length >= 8);
  const block = c.slice(c.indexOf('const v4_accent_def v4_accents['));
  const lines = block.split('\n').filter((l) => /^\s*\[V4_THEME_/.test(l));
  assert.equal(lines.length, 9 * 2);
  for (const l of lines) {
    const items = l.match(/= \{ (.*) \},$/)[1].split(', ');
    // 每一项都是 .字段 = 值（位置初始化在这里失败），字段集合与结构体一致且不重复
    for (const it of items) assert.match(it, /^\.\w+ = 0x[0-9a-f]{8}u$/, l);
    assert.deepEqual(items.map((it) => it.slice(1, it.indexOf(' '))).sort(), fields, l);
  }
});

// 经符号链接调用脚本：旧的 import.meta.url === pathToFileURL(argv[1]) 守卫在这里不成立，--check 不执行却退出 0
for (const script of ['gen_i18n', 'gen_design']) {
  test(`${script} --check：经符号链接路径调用仍执行校验`, (t) => {
    const scratch = path.join(REPO_ROOT, '.claude', 'scratch');
    fs.mkdirSync(scratch, { recursive: true });
    const dir = fs.mkdtempSync(path.join(scratch, 'gen-tools-link-'));
    t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
    const link = path.join(dir, `${script}.mjs`);
    try {
      fs.symlinkSync(path.join(REPO_ROOT, 'desktop', 'tools', `${script}.mjs`), link);
    } catch (e) {
      t.skip(`无法创建符号链接：${e.code}`);
      return;
    }
    const out = execFileSync(process.execPath, [link, '--check'], { cwd: dir, encoding: 'utf8' });
    assert.match(out, new RegExp(`\\[${script}\\] 校验通过`));
  });
}

// 完整性检查（022 T060）：桌面端自己的文案源 desktop/i18n/app_*.arb，缺键、多键、空串、占位符不一致都让生成失败
test('gen_i18n 完整性：缺键、多键、空串、占位符不一致都失败', () => {
  const base = () => Object.fromEntries(LANGS.map((l) => [l, {
    '@@locale': l, a: `A-${l}`, b: `{count} 条-${l}`, '@b': { placeholders: { count: { type: 'int' } } },
  }]));
  assert.equal(generateI18n(base()).stats.keys, 2);
  let x = base(); delete x.ja.a;
  assert.throws(() => generateI18n(x), /缺键.*app_ja\.arb 缺 1 个（a）/);
  x = base(); delete x.ru;
  assert.throws(() => generateI18n(x), /缺少语言 ru/);
  x = base(); x.fr.zzz = 'extra';
  assert.throws(() => generateI18n(x), /app_fr\.arb 有模板中不存在的键 zzz/);
  x = base(); x.de.a = '  ';
  assert.throws(() => generateI18n(x), /app_de\.arb a 是空串/);
  x = base(); x.hi.b = '没有占位符';
  assert.throws(() => generateI18n(x), /app_hi\.arb b 的参数 \[\] 与模板 \[count\] 不一致/);
  x = base(); x.es.b = '{n} cosas';
  assert.throws(() => generateI18n(x), /未声明的参数 n/);
});

test('三种编译版本：macOS 打包脚本的显示名与尾缀和 src/edition.c 同一张表（T060）', () => {
  const c = fs.readFileSync(path.join(REPO_ROOT, 'desktop', 'src', 'edition.c'), 'utf8');
  const sh = fs.readFileSync(path.join(REPO_ROOT, 'desktop', 'packaging', 'macos', 'package.sh'), 'utf8');
  const fromC = Object.fromEntries([...c.matchAll(/\{ CC_EDITION_(\w+), "([^"]+)", "([^"]*)", "([^"]*)" \}/g)]
    .map((m) => [m[1].toLowerCase(), { name: m[2], suffix: m[4] }]));
  assert.deepEqual(Object.keys(fromC).sort(), ['es', 'normal', 'zh']);
  for (const [ed, v] of Object.entries(fromC)) {
    const line = sh.match(new RegExp(`^\\s+${ed}\\) SUFFIX="([^"]*)"; DISPLAY_NAME="([^"]+)"`, 'm'));
    assert.ok(line, `package.sh 缺 ${ed}`);
    assert.equal(line[1], v.suffix, `${ed} 尾缀`);
    assert.equal(line[2], v.name, `${ed} 显示名`);
  }
});

test('gen_i18n：文案源是 desktop/i18n，不读 desktop-flutter', () => {
  const src = fs.readFileSync(path.join(REPO_ROOT, 'desktop', 'tools', 'gen_i18n.mjs'), 'utf8');
  assert.match(src, /const ARB_DIR = 'desktop\/i18n';/);
  assert.doesNotMatch(src, /desktop-flutter\/lib\/l10n'/);
  for (const l of LANGS) assert.ok(fs.existsSync(path.join(REPO_ROOT, 'desktop', 'i18n', `app_${l}.arb`)), l);
});
