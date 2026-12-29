// 设计资源生成（022 T088）：ui-v4 设计源 → desktop/src/theme/ 下的 C 表（纯 C99，不依赖 CUI 头文件）。
//
//   ui-v4/shared/tokens.css + shared/accents.js → v4_tokens.h / v4_tokens.c（浅/深两套主题 × 9 种主色）
//   ui-v4/export/icons/manifest.json + *.svg    → v4_icons.h  / v4_icons.c （桌面端用到的 98 个图标，展平为折线）
//   ui-v4/export/emoji/manifest.json            → v4_emoji.h  / v4_emoji.c （73 个自绘表情清单）
//
// 用法（仓库根目录）：
//   node desktop/tools/gen_design.mjs           重新生成
//   node desktop/tools/gen_design.mjs --check   只比较，生成内容与磁盘不一致时退出码 1
//
// 令牌解析复用 ui-v4/scripts/gen-tokens.mjs 的 buildModel（与 Android/iOS/Flutter 同一份求值逻辑），
// 路径解析复用 ui-v4/scripts/gen-icons.mjs 的 parsePath。只用 Node 内置模块；输出不含时间戳，同输入逐字节相同。
//
// 表情预渲染图不在这里生成：desktop/assets/emoji/*.png（240px，T001 入库）由 tools/render_assets.cjs 用
// Playwright 渲染；其它尺寸按需从 ui-v4/emoji.html 渲染，不入库（取舍见 docs/reviews/2026-12-06-desktop-cui-t088-t089.md）。
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildModel } from '../../ui-v4/scripts/gen-tokens.mjs';
import { parsePath } from '../../ui-v4/scripts/gen-icons.mjs';
import { REPO_ROOT, cstr, cfloat, finish } from './cgen.mjs';

const SRC = {
  tokens: 'ui-v4/shared/tokens.css',
  accents: 'ui-v4/shared/accents.js',
  icons: 'ui-v4/export/icons',
  emoji: 'ui-v4/export/emoji/manifest.json',
};
const OUT_DIR = 'desktop/src/theme';
const read = (rel) => fs.readFileSync(path.join(REPO_ROOT, rel), 'utf8');
const banner = (what, src) =>
  `/* 由 desktop/tools/gen_design.mjs 从 ${src} 生成，勿手改。\n * ${what}\n * 重新生成：node desktop/tools/gen_design.mjs（校验：加 --check）。 */\n`;

const snake = (s) => s.replace(/([a-z0-9])([A-Z])/g, '$1_$2').replace(/-/g, '_').toLowerCase();
const upper = (s) => snake(s).toUpperCase();
const hex2 = (n) => Math.round(n).toString(16).padStart(2, '0');
/** 颜色 → 0xRRGGBBAA（与 CUI_RGBA() 的参数一致）。 */
const rgba = (c) => `0x${hex2(c.r)}${hex2(c.g)}${hex2(c.b)}${hex2(c.a * 255)}u`;

// ======================================================================
// 设计令牌
// ======================================================================

function genTokens() {
  const m = buildModel(read(SRC.tokens), read(SRC.accents));
  const themeColors = m.themes.light.entries.filter((e) => e.value.type === 'color');
  const themeShadows = m.themes.light.entries.filter((e) => e.value.type === 'shadow');
  for (const t of ['light', 'dark']) {
    const keys = m.themes[t].entries.map((e) => e.key).join();
    if (keys !== m.themes.light.entries.map((e) => e.key).join()) throw new Error(`${t} 主题令牌顺序与 light 不一致`);
  }
  const nameCount = m.themes.light.nameColors.length;
  for (const g of m.avatarGradients) {
    if (g.stops.length !== 2 || g.stops[0].pos !== 0 || g.stops[1].pos !== 1) throw new Error('头像渐变只支持两个色标（0 与 1）');
  }
  const wp = m.structural.wallpaper;
  if (wp.stopColors.length !== 3) throw new Error('壁纸渐变只支持三个色标');

  let h = banner('UI v4 设计令牌：颜色为 0xRRGGBBAA（直接传给 CUI_RGBA），尺寸为 CSS px（逻辑像素）。', `${SRC.tokens}、${SRC.accents}`);
  h += '#pragma once\n#include <stdint.h>\n\n';
  h += '/* 字号 --fs-* */\n';
  for (const f of m.fontSizes) h += `#define V4_FS_${upper(f.key)} ${f.v}\n`;
  h += '/* 圆角 --r-* */\n';
  for (const r of m.radii) h += `#define V4_R_${upper(r.key)} ${r.v}\n`;
  h += `/* 动效 --dur / --ease（cubic-bezier x1 y1 x2 y2） */\n#define V4_DUR_MS ${m.motion.durationMs}\n`;
  h += `#define V4_EASE_X1 ${cfloat(m.motion.easing[0])}\n#define V4_EASE_Y1 ${cfloat(m.motion.easing[1])}\n`;
  h += `#define V4_EASE_X2 ${cfloat(m.motion.easing[2])}\n#define V4_EASE_Y2 ${cfloat(m.motion.easing[3])}\n`;
  const ic = m.structural.icon;
  h += `/* 图标：尺寸只有 4 档（xs/sm/md 与特例），线宽固定为屏幕 ${ic.stroke}px，不随图标缩放 */\n`;
  h += `#define V4_ICON_XS ${ic.xs}\n#define V4_ICON_SM ${ic.sm}\n#define V4_ICON_MD ${ic.md}\n#define V4_ICON_STROKE ${cfloat(ic.stroke)}\n`;
  h += `/* 未读角标 .badge */\n#define V4_BADGE_SIZE ${m.structural.badge.size}\n#define V4_BADGE_PAD_H ${m.structural.badge.paddingH}\n\n`;

  h += 'typedef struct { float x, y, blur, spread; uint32_t color; } v4_shadow;\n';
  h += '/* 线性渐变（两色，angle 为 CSS 角度：180 = 上 → 下） */\n';
  h += 'typedef struct { float angle; uint32_t from, to; } v4_gradient2;\n\n';
  h += 'typedef enum { V4_THEME_LIGHT, V4_THEME_DARK, V4_THEME_COUNT } v4_theme_id;\n\n';
  h += '/* 随浅/深主题变化、与主色无关的令牌 */\ntypedef struct {\n';
  for (const e of themeColors) h += `    uint32_t ${snake(e.key)};${' '.repeat(Math.max(1, 22 - snake(e.key).length))}/* ${e.css} */\n`;
  for (const e of themeShadows) h += `    v4_shadow ${snake(e.key)};${' '.repeat(Math.max(1, 21 - snake(e.key).length))}/* ${e.css} */\n`;
  h += `    uint32_t name_colors[${nameCount}];          /* --name-1 … --name-${nameCount}：群聊发送者名字色 */\n} v4_theme_tokens;\n\n`;
  h += '/* 主色派生令牌（每个主色各有浅/深两套） */\ntypedef struct {\n';
  for (const k of m.accentKeys) h += `    uint32_t ${snake(k.key)};${' '.repeat(Math.max(1, 22 - snake(k.key).length))}/* ${k.css} */\n`;
  h += '} v4_accent_tokens;\n\n';
  h += 'typedef enum {\n';
  for (const a of m.accents) h += `    V4_ACCENT_${upper(a.id)},\n`;
  h += '    V4_ACCENT_COUNT\n} v4_accent_id;\n\n';
  h += 'typedef struct {\n    const char *id;    /* accents.js 的 id，偏好里存这个 */\n    const char *name;  /* 设计稿里的中文名（界面显示走 i18n） */\n';
  h += '    v4_accent_tokens theme[V4_THEME_COUNT];\n} v4_accent_def;\n\n';
  h += `#define V4_AVATAR_GRADIENT_COUNT ${m.avatarGradients.length}\n#define V4_NAME_COLOR_COUNT ${nameCount}\n\n`;
  h += '/* 聊天壁纸：三色线性渐变（颜色取 v4_theme_tokens.wallpaper_a/b/c）+ 平铺圆点纹样（wallpaper_pattern） */\n';
  h += 'typedef struct { float x, y, radius, fade; } v4_pattern_dot;\n';
  h += 'typedef struct { float angle; float stops[3]; float tile; int dot_count; v4_pattern_dot dots[8]; } v4_wallpaper_def;\n\n';
  h += 'extern const v4_theme_tokens v4_themes[V4_THEME_COUNT];\n';
  h += 'extern const v4_accent_def v4_accents[V4_ACCENT_COUNT];\n';
  h += 'extern const v4_gradient2 v4_avatar_gradients[V4_AVATAR_GRADIENT_COUNT];  /* --av-1 … */\n';
  h += 'extern const v4_wallpaper_def v4_wallpaper;\n\n';
  h += '/* 按 id 查主色（如 "telegram"），找不到返回 -1。 */\nint v4_accent_find(const char *id);\n';

  const shadow = (s) => `{ ${cfloat(s.x)}, ${cfloat(s.y)}, ${cfloat(s.blur)}, ${cfloat(s.spread)}, ${rgba(s.color)} }`;
  let c = banner('数据定义，结构见 v4_tokens.h。', `${SRC.tokens}、${SRC.accents}`);
  c += '#include "v4_tokens.h"\n\n#include <string.h>\n\nconst v4_theme_tokens v4_themes[V4_THEME_COUNT] = {\n';
  for (const t of ['light', 'dark']) {
    const by = new Map(m.themes[t].entries.map((e) => [e.key, e.value]));
    c += `    [V4_THEME_${t.toUpperCase()}] = {\n`;
    for (const e of themeColors) c += `        .${snake(e.key)} = ${rgba(by.get(e.key).v)},\n`;
    for (const e of themeShadows) c += `        .${snake(e.key)} = ${shadow(by.get(e.key).v)},\n`;
    c += `        .name_colors = { ${m.themes[t].nameColors.map(rgba).join(', ')} },\n    },\n`;
  }
  c += '};\n\nconst v4_accent_def v4_accents[V4_ACCENT_COUNT] = {\n';
  for (const a of m.accents) {
    c += `    [V4_ACCENT_${upper(a.id)}] = { ${cstr(a.id)}, ${cstr(a.name)}, {\n`;
    for (const t of ['light', 'dark']) {
      // 按字段名初始化，避免令牌顺序变化时串位
      c += `        [V4_THEME_${t.toUpperCase()}] = { ${a[t].map((e) => `.${snake(e.key)} = ${rgba(e.value.v)}`).join(', ')} },\n`;
    }
    c += '    } },\n';
  }
  c += '};\n\nconst v4_gradient2 v4_avatar_gradients[V4_AVATAR_GRADIENT_COUNT] = {\n';
  for (const g of m.avatarGradients) c += `    { ${cfloat(g.angle)}, ${rgba(g.stops[0].color)}, ${rgba(g.stops[1].color)} },\n`;
  c += '};\n\n';
  if (wp.dots.length > 8) throw new Error('壁纸纹样圆点超过 8 个');
  c += `const v4_wallpaper_def v4_wallpaper = { ${cfloat(wp.angle)}, { ${wp.stops.map(cfloat).join(', ')} }, ${cfloat(wp.tile)}, ${wp.dots.length}, {\n`;
  for (const d of wp.dots) c += `    { ${cfloat(d.x)}, ${cfloat(d.y)}, ${cfloat(d.radius)}, ${cfloat(d.fade)} },\n`;
  c += '} };\n\n';
  c += 'int v4_accent_find(const char *id) {\n    for (int i = 0; i < V4_ACCENT_COUNT; i++)\n        if (id && strcmp(v4_accents[i].id, id) == 0) return i;\n    return -1;\n}\n';
  return { [`${OUT_DIR}/v4_tokens.h`]: h, [`${OUT_DIR}/v4_tokens.c`]: c };
}

// ======================================================================
// 图标：export SVG（只含 <path d [fill]>）→ 折线
// ======================================================================

const SEG = 10; // 每段贝塞尔曲线的折线段数

export function arcPts(x1, y1, rx, ry, phi, fa, fs_, x2, y2) {
  // W3C SVG 附录 F.6.2：端点重合时省略该弧；rx 或 ry 为 0 时按直线到终点处理（否则下面会除以 0 得到 NaN）
  if (x1 === x2 && y1 === y2) return [];
  if (!rx || !ry) return [[x2, y2]];
  // SVG 端点参数 → 中心参数（W3C SVG 附录 F.6）
  phi = (phi * Math.PI) / 180;
  const c = Math.cos(phi), s = Math.sin(phi);
  const dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
  const x1p = c * dx + s * dy, y1p = -s * dx + c * dy;
  rx = Math.abs(rx); ry = Math.abs(ry);
  const lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
  if (lam > 1) { rx *= Math.sqrt(lam); ry *= Math.sqrt(lam); }
  const num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
  let co = Math.sqrt(Math.max(0, num / (rx * rx * y1p * y1p + ry * ry * x1p * x1p)));
  if (fa === fs_) co = -co;
  const cxp = (co * rx * y1p) / ry, cyp = (-co * ry * x1p) / rx;
  const cx = c * cxp - s * cyp + (x1 + x2) / 2, cy = s * cxp + c * cyp + (y1 + y2) / 2;
  const ang = (ux, uy, vx, vy) => Math.atan2(ux * vy - uy * vx, ux * vx + uy * vy);
  const t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
  let dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
  if (!fs_ && dt > 0) dt -= 2 * Math.PI;
  else if (fs_ && dt < 0) dt += 2 * Math.PI;
  const n = Math.max(4, Math.ceil((Math.abs(dt) / (Math.PI / 2)) * 6));
  const pts = [];
  for (let i = 1; i <= n; i++) {
    const t = t1 + (dt * i) / n;
    pts.push([c * rx * Math.cos(t) - s * ry * Math.sin(t) + cx, s * rx * Math.cos(t) + c * ry * Math.sin(t) + cy]);
  }
  return pts;
}

function circlePts(cx, cy, r) {
  const n = Math.max(16, Math.round(r * 6));
  const p = [];
  for (let k = 0; k < n; k++) {
    const a = (k / n) * 2 * Math.PI;
    p.push([cx + r * Math.cos(a), cy + r * Math.sin(a)]);
  }
  return p;
}

/** export 把 <circle> 统一写成 “M cx-r cy A r r 0 1 0 cx+r cy A r r 0 1 0 cx-r cy Z”；识别回圆，按原来的圆处理。 */
function asCircle(cmds) {
  if (cmds.length !== 4) return null;
  const [m, a1, a2, z] = cmds;
  if (m.cmd !== 'M' || a1.cmd !== 'A' || a2.cmd !== 'A' || z.cmd !== 'Z') return null;
  const r = a1.args[0];
  const ok = (a) => a.args[0] === r && a.args[1] === r && a.args[2] === 0 && a.args[3] === 1 && a.args[4] === 0;
  if (!ok(a1) || !ok(a2)) return null;
  const [x, y] = m.args;
  const near = (p, q) => Math.abs(p - q) < 1e-6;
  if (!near(a1.args[5], x + 2 * r) || !near(a1.args[6], y) || !near(a2.args[5], x) || !near(a2.args[6], y)) return null;
  return { cx: x + r, cy: y, r };
}

/** export 把 <rect rx> 写成 “M x+r y H x+w-r A r r 0 0 1 x+w y+r V … A … H … A … V … A … Z”；识别回圆角矩形。 */
function asRRect(cmds) {
  const pat = 'MHAVAHAVAZ';
  if (cmds.map((c) => c.cmd).join('') !== pat) return null;
  const r = cmds[2].args[0];
  for (const i of [2, 4, 6, 8]) {
    const a = cmds[i].args;
    if (a[0] !== r || a[1] !== r || a[2] !== 0 || a[3] !== 0 || a[4] !== 1) return null;
  }
  const x = cmds[0].args[0] - r, y = cmds[0].args[1];
  const w = cmds[2].args[5] - x, h = cmds[4].args[6] - y;
  const near = (p, q) => Math.abs(p - q) < 1e-6;
  // 逐点核对，确认确实是轴对齐圆角矩形
  const want = [[x + w - r, y], [x + w, y + r], [x + w, y + h - r], [x + w - r, y + h], [x + r, y + h], [x, y + h - r], [x, y + r], [x + r, y]];
  const got = [[cmds[1].args[0], y], cmds[2].args.slice(5), [x + w, cmds[3].args[0]], cmds[4].args.slice(5),
    [cmds[5].args[0], y + h], cmds[6].args.slice(5), [x, cmds[7].args[0]], cmds[8].args.slice(5)];
  for (let i = 0; i < want.length; i++) if (!near(want[i][0], got[i][0]) || !near(want[i][1], got[i][1])) return null;
  return { x, y, w, h, r };
}

/** 与原型生成器一致：每个圆角 7 个点（含两端），从右上角开始顺时针。 */
function rrectPts(x, y, w, h, r) {
  r = Math.min(r, w / 2, h / 2);
  const p = [];
  const corner = (cx, cy, a0) => {
    for (let k = 0; k <= 6; k++) { const a = a0 + (k / 6) * (Math.PI / 2); p.push([cx + r * Math.cos(a), cy + r * Math.sin(a)]); }
  };
  corner(x + w - r, y + r, -Math.PI / 2); corner(x + w - r, y + h - r, 0); corner(x + r, y + h - r, Math.PI / 2); corner(x + r, y + r, Math.PI);
  return p;
}

/** 路径命令 → [{ pts, closed }]（绝对坐标折线）。 */
export function polylines(cmds) {
  const polys = [];
  let cur = null, x = 0, y = 0, sx = 0, sy = 0, lc = null;
  const start = () => { cur = { pts: [[x, y]], closed: false }; polys.push(cur); };
  for (const { cmd, args } of cmds) {
    const rel = cmd === cmd.toLowerCase(), C = cmd.toUpperCase();
    const ox = rel ? x : 0, oy = rel ? y : 0;
    if (C === 'M') { x = ox + args[0]; y = oy + args[1]; sx = x; sy = y; start(); lc = null; continue; }
    if (C === 'Z') { if (cur) cur.closed = true; x = sx; y = sy; lc = null; cur = null; continue; }
    if (!cur) start();
    if (C === 'L') { x = ox + args[0]; y = oy + args[1]; cur.pts.push([x, y]); lc = null; }
    else if (C === 'H') { x = ox + args[0]; cur.pts.push([x, y]); lc = null; }
    else if (C === 'V') { y = oy + args[0]; cur.pts.push([x, y]); lc = null; }
    else if (C === 'C' || C === 'S') {
      let x1, y1, k = 0;
      if (C === 'C') { x1 = ox + args[k++]; y1 = oy + args[k++]; }
      else { x1 = lc ? 2 * x - lc[0] : x; y1 = lc ? 2 * y - lc[1] : y; }
      const x2 = ox + args[k++], y2 = oy + args[k++], x3 = ox + args[k++], y3 = oy + args[k++];
      for (let i = 1; i <= SEG; i++) {
        const t = i / SEG, u = 1 - t;
        cur.pts.push([u * u * u * x + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3,
          u * u * u * y + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3]);
      }
      lc = [x2, y2]; x = x3; y = y3;
    } else if (C === 'Q') {
      const x1 = ox + args[0], y1 = oy + args[1], x2 = ox + args[2], y2 = oy + args[3];
      for (let i = 1; i <= SEG; i++) { const t = i / SEG, u = 1 - t; cur.pts.push([u * u * x + 2 * u * t * x1 + t * t * x2, u * u * y + 2 * u * t * y1 + t * t * y2]); }
      x = x2; y = y2; lc = null;
    } else if (C === 'A') {
      const x2 = ox + args[5], y2 = oy + args[6];
      cur.pts.push(...arcPts(x, y, args[0], args[1], args[2], args[3], args[4], x2, y2));
      x = x2; y = y2; lc = null;
    } else throw new Error(`不支持的路径命令 ${cmd}`);
  }
  return polys;
}

const p3 = (v) => { const r = +v.toFixed(3); return Object.is(r, -0) ? 0 : r; };

/** 描边折线在尖角（夹角小于 minDeg 度，如新月的两个角）处，CUI 的折线描边没有圆角连接，会拉出尖刺；
 *  把该顶点换成沿两条邻边各退 cut 的两个点（相当于 stroke-linejoin: round 的近似）。其它顶点不动。 */
export function softenCusps(orig, closed, minDeg = 35, cut = 0.8) {
  let pts = orig, changed = false;
  // 闭合路径的终点常与起点重合（… A … Z 回到 M 的点），先去掉重复点，否则起点处出现零长度边、尖角识别不到
  if (closed && pts.length > 2 && Math.hypot(pts[0][0] - pts[pts.length - 1][0], pts[0][1] - pts[pts.length - 1][1]) < 1e-6) pts = pts.slice(0, -1);
  const n = pts.length, out = [];
  const lim = Math.cos((minDeg * Math.PI) / 180);
  for (let i = 0; i < n; i++) {
    const open_end = !closed && (i === 0 || i === n - 1);
    const a = pts[(i + n - 1) % n], b = pts[i], c = pts[(i + 1) % n];
    if (open_end || n < 3) { out.push(b); continue; }
    const v1 = [a[0] - b[0], a[1] - b[1]], v2 = [c[0] - b[0], c[1] - b[1]];
    const l1 = Math.hypot(...v1), l2 = Math.hypot(...v2);
    if (!l1 || !l2 || (v1[0] * v2[0] + v1[1] * v2[1]) / (l1 * l2) <= lim) { out.push(b); continue; }
    const d1 = Math.min(cut, l1 * 0.45), d2 = Math.min(cut, l2 * 0.45);
    out.push([b[0] + (v1[0] / l1) * d1, b[1] + (v1[1] / l1) * d1], [b[0] + (v2[0] / l2) * d2, b[1] + (v2[1] / l2) * d2]);
    changed = true;
  }
  return changed ? out : orig;   // 没有尖角：原样返回，不动其它图标的数据
}

function genIcons() {
  const manifest = JSON.parse(read(`${SRC.icons}/manifest.json`));
  const icons = manifest.icons.filter((i) => i.platforms.includes('desktop'));
  const keys = new Set();
  for (const i of icons) {
    if (keys.has(i.key)) throw new Error(`桌面端图标键重复：${i.key}`);
    keys.add(i.key);
  }
  // 按键名（原型里的 camelCase 名字，界面代码按它查找）排序，供二分查找
  icons.sort((a, b) => (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
  let maxPts = 0;
  const defs = [];
  for (const ic of icons) {
    const svg = read(`${SRC.icons}/${ic.name}.svg`);
    const data = [];
    const re = /<path d="([^"]*)"( fill="currentColor")?\/>/g;
    let m, n = 0;
    while ((m = re.exec(svg))) {
      n++;
      const cmds = parsePath(m[1]);
      const fill = !!m[2];
      const circ = asCircle(cmds);
      const rr = circ ? null : asRRect(cmds);
      const emit = (kind, pts) => {
        maxPts = Math.max(maxPts, pts.length);
        data.push(kind, pts.length);
        for (const [px, py] of pts) data.push(p3(px), p3(py));
      };
      if (circ && fill) data.push(3, 0, p3(circ.cx), p3(circ.cy), p3(circ.r));
      else if (circ) emit(1, circlePts(circ.cx, circ.cy, circ.r));
      else if (rr) emit(fill ? 2 : 1, rrectPts(rr.x, rr.y, rr.w, rr.h, rr.r));
      else for (const p of polylines(cmds)) emit(fill ? 2 : p.closed ? 1 : 0, fill ? p.pts : softenCusps(p.pts, p.closed));
    }
    if (n !== ic.paths) throw new Error(`${ic.name}.svg 解析到 ${n} 条路径，清单记录 ${ic.paths} 条（只支持 <path d [fill]>）`);
    if (data.some((v) => !Number.isFinite(v))) throw new Error(`${ic.name}.svg 展平后出现非有限数值`);
    defs.push({ ...ic, id: `ic_${snake(ic.key)}`, data });
  }

  let h = banner('桌面端图标表：每个图标 24×24 视口，已展平为折线。', `${SRC.icons}/（manifest.json 中 platforms 含 desktop 的图标）`);
  h += '#pragma once\n\n';
  h += '/* 数据编码：连续若干图形，每个图形 [kind, n, ...]：\n';
  h += ' *   kind 0 开放折线描边、1 闭合折线描边、2 填充多边形：后跟 n 个点 (x, y)；\n';
  h += ' *   kind 3 填充圆：n = 0，后跟 cx, cy, r。\n';
  h += ' * 描边线宽固定为屏幕 V4_ICON_STROKE（1.7px，不随图标缩放），圆头圆角。\n';
  h += ' * 设计稿里 fill="currentColor" 的图形同时继承 .icon 的描边；本表只记录填充（与原型渲染一致），需要时由界面补描边。\n';
  h += ' * name 是设计稿 ChatlyIcons 的键（camelCase，界面按它查找）；file 是 ui-v4/export/icons 的文件名\n';
  h += ' * （snake_case；两端几何不同的图标带 _desktop 后缀，如 flag → flag_desktop）。 */\n';
  h += 'typedef struct { const char *name; const char *file; const float *data; int len; } v4_icon_def;\n\n';
  h += `#define V4_ICON_COUNT ${defs.length}\n#define V4_ICON_MAX_POINTS ${maxPts}  /* 单个图形最多的点数 */\n\n`;
  h += '/* 按 name 升序排列 */\nextern const v4_icon_def v4_icons[V4_ICON_COUNT];\n\n';
  h += '/* 按 name 二分查找，找不到返回 NULL。 */\nconst v4_icon_def *v4_icon_find(const char *name);\n';

  let c = banner('数据定义，编码见 v4_icons.h。', `${SRC.icons}/`);
  c += '#include "v4_icons.h"\n\n#include <string.h>\n\n';
  for (const d of defs) c += `static const float ${d.id}[] = {${d.data.join(',')}};\n`;
  c += '\nconst v4_icon_def v4_icons[V4_ICON_COUNT] = {\n';
  for (const d of defs) c += `    {${cstr(d.key)}, ${cstr(d.name)}, ${d.id}, ${d.data.length}},\n`;
  c += '};\n\nconst v4_icon_def *v4_icon_find(const char *name) {\n    int lo = 0, hi = V4_ICON_COUNT - 1;\n';
  c += '    if (!name) return NULL;\n    while (lo <= hi) {\n        int mid = (lo + hi) / 2, r = strcmp(v4_icons[mid].name, name);\n';
  c += '        if (r == 0) return &v4_icons[mid];\n        if (r < 0) lo = mid + 1; else hi = mid - 1;\n    }\n    return NULL;\n}\n';
  return { [`${OUT_DIR}/v4_icons.h`]: h, [`${OUT_DIR}/v4_icons.c`]: c };
}

// ======================================================================
// 表情清单
// ======================================================================

function genEmoji() {
  const man = JSON.parse(read(SRC.emoji));
  const cats = [...new Set(man.emojis.map((e) => e.category))];
  const assetDir = path.join(REPO_ROOT, 'desktop/assets/emoji');
  const assets = new Set(fs.existsSync(assetDir) ? fs.readdirSync(assetDir) : []);
  let h = banner('自绘表情清单（顺序即表情面板顺序；消息内容仍存 Unicode 字符）。', SRC.emoji);
  h += '#pragma once\n\n';
  h += 'typedef enum {\n';
  for (const c of cats) h += `    V4_EMOJI_CAT_${upper(c)},\n`;
  h += '    V4_EMOJI_CAT_COUNT\n} v4_emoji_category;\n\n';
  h += 'typedef struct {\n';
  h += '    const char *utf8;       /* 表情字符（UTF-8，含 FE0F 等原样字符） */\n';
  h += '    const char *asset;      /* 静态图文件名主干：码点十六进制以 - 连接、去掉 FE0F，对应 assets/emoji/<asset>.png */\n';
  h += '    const char *name;       /* 设计稿里的中文名（检索/无障碍用，界面显示走 i18n） */\n';
  h += '    unsigned char category; /* v4_emoji_category */\n';
  h += '    unsigned char panel;    /* 1 = 出现在表情面板；0 = 只用于快捷回应 */\n';
  h += '    unsigned char has_image;/* 1 = desktop/assets/emoji 里已有预渲染图（240px） */\n';
  h += '} v4_emoji_def;\n\n';
  h += `#define V4_EMOJI_COUNT ${man.emojis.length}\n\nextern const v4_emoji_def v4_emojis[V4_EMOJI_COUNT];\n\n`;
  h += '/* 按字符查找（忽略 FE0F），找不到返回 NULL。 */\nconst v4_emoji_def *v4_emoji_find(const char *utf8, int len);\n';

  let c = banner('数据定义，结构见 v4_emoji.h。', SRC.emoji);
  c += '#include "v4_emoji.h"\n\n#include <string.h>\n\nconst v4_emoji_def v4_emojis[V4_EMOJI_COUNT] = {\n';
  for (const e of man.emojis) {
    const asset = e.codepoint.replace(/_/g, '-');
    if (e.char.includes('‍')) throw new Error(`暂不支持 ZWJ 序列表情：${e.codepoint}`);
    c += `    {${cstr(e.char)}, ${cstr(asset)}, ${cstr(e.name)}, V4_EMOJI_CAT_${upper(e.category)}, ${e.panel ? 1 : 0}, ${assets.has(`${asset}.png`) ? 1 : 0}},\n`;
  }
  c += '};\n\n/* 比较时跳过 U+FE0F（UTF-8 EF B8 8F） */\n';
  c += 'static int skip_fe0f(const char *s, int i, int n) {\n';
  c += '    while (i + 2 < n && (unsigned char)s[i] == 0xEF && (unsigned char)s[i + 1] == 0xB8 && (unsigned char)s[i + 2] == 0x8F) i += 3;\n';
  c += '    return i;\n}\n\n';
  c += 'const v4_emoji_def *v4_emoji_find(const char *utf8, int len) {\n';
  c += '    if (!utf8) return NULL;\n    if (len < 0) len = (int)strlen(utf8);\n';
  c += '    for (int k = 0; k < V4_EMOJI_COUNT; k++) {\n';
  c += '        const char *e = v4_emojis[k].utf8;\n        int en = (int)strlen(e), i = 0, j = 0;\n';
  c += '        for (;;) {\n            i = skip_fe0f(utf8, i, len);\n            j = skip_fe0f(e, j, en);\n';
  c += '            if (i >= len || j >= en) break;\n            if (utf8[i] != e[j]) break;\n            i++;\n            j++;\n        }\n';
  c += '        if (i >= len && j >= en) return &v4_emojis[k];\n    }\n    return NULL;\n}\n';
  return { [`${OUT_DIR}/v4_emoji.h`]: h, [`${OUT_DIR}/v4_emoji.c`]: c };
}

export function generateAll() {
  return { ...genTokens(), ...genIcons(), ...genEmoji() };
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

if (isMainModule(import.meta.url, process.argv[1])) {
  finish('gen_design', generateAll(), process.argv.includes('--check'));
}
