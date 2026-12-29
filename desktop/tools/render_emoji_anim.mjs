// 大表情动画帧图集（022 T096，D31 定案：构建期预渲染 + 降帧率）。
//
// 动画来源与移动端 Lottie 相同：ui-v4/emoji.html 的 SVG 部件 + emoji.css 的 ea-* 关键帧（Lottie JSON 就是从它们转换的，
// 见 ui-v4/scripts/emoji-to-lottie.mjs）。这里直接在无头 Chromium 里按 Lottie 的循环长度与相位逐帧取样，立体光照滤镜
// #eg-3d 原样烘焙（Lottie 是近似），首帧与 desktop/assets/emoji 静态图同一渲染路径。循环长度、调速规则沿用
// emoji-to-lottie.mjs 的 chooseLoop，并与 ui-v4/export/emoji/lottie/*.json 的 op/fr 核对，不一致即报错。
//
// 产物（desktop/assets/emoji_anim/，随包）：
//   <码点>.png   256 色索引 PNG（png_indexed.mjs，全部帧共用调色板），网格图集，每格 CELL×CELL（帧 SIZE×SIZE 居中，四周 PAD 透明像素防双线性采样串帧），COLS 列，按行优先
//   index.txt    每行：<码点> <帧数> <列数> <格边长> <帧边长> <帧率>；第一行为 "# chatly-emoji-anim 1"
// 码点命名与 desktop/assets/emoji 一致（十六进制，- 连接，去掉 FE0F）。
//
// 用法（依赖与 export-emoji.mjs 相同：playwright 临时 ln -s 到 ui-v4/node_modules，用完删除）：
//   node desktop/tools/render_emoji_anim.mjs [--fps 24] [--scale 1.5] [--only 😂,👍] [--out <目录>]
//   node desktop/tools/render_emoji_anim.mjs --check   重新渲染并与仓库产物比较（清单逐字节、图集按像素容差），不一致时退出码 1
import fs from 'node:fs';
import path from 'node:path';
import { REPO_ROOT, emojiList, baseName, loadPlaywright, openEmojiPage, decodePng } from '../../ui-v4/scripts/export-emoji.mjs';
import { quantize, encodeIndexedPng, quantError, diffIndexed } from './png_indexed.mjs';
import { chooseLoop, LOTTIE_DIR } from '../../ui-v4/scripts/emoji-to-lottie.mjs';

const arg = (name, def) => {
  const i = process.argv.indexOf(name);
  return i > 0 ? process.argv[i + 1] : def;
};
const FPS = Number(arg('--fps', 24));
// 设备像素比：64 pt × 1.5 = 96 px。2 倍（128 px）全部约 13.5 MiB，超出 10 MiB 预算；气泡最大 120 pt 时按双线性放大
const SCALE = Number(arg('--scale', 1.5));
const SIZE_PT = 64;
const SIZE = SIZE_PT * SCALE;
const PAD = 2 * SCALE; // 格间留白（设备像素），按 pt 取整，避免小数 CSS 像素
const CELL = SIZE + 2 * PAD;
const COLS = 16;
const CHECK = process.argv.includes('--check');
const ONLY = arg('--only', null)?.split(',').filter(Boolean) ?? null;
const OUT = path.resolve(REPO_ROOT, arg('--out', 'desktop/assets/emoji_anim'));

/** 与 desktop/src/ui/assets.c emoji_key_of 相同 */
const keyOf = (ch) => [...ch].map((c) => c.codePointAt(0).toString(16)).filter((h) => h !== 'fe0f').join('-');

async function renderOne(page, ch) {
  // 1. 部件周期 → 循环长度与调速表（与 emoji-to-lottie.mjs buildLottie 同一取整规则）
  const durs = await page.evaluate((ch) => {
    document.getElementById('stage').innerHTML = window.ChatlyEmoji.svg(ch, { size: 64, anim: true });
    return document.getAnimations().map((a) => Math.round(a.effect.getTiming().duration / 10) * 10);
  }, ch);
  const { loopMs, retime } = chooseLoop(durs);
  const lottie = JSON.parse(fs.readFileSync(path.join(REPO_ROOT, LOTTIE_DIR, `${baseName(ch)}.json`), 'utf8'));
  const lottieMs = ((lottie.op - lottie.ip) / lottie.fr) * 1000;
  if (Math.abs(lottieMs - loopMs) > 1) throw new Error(`${ch} 循环 ${loopMs}ms 与 Lottie ${lottieMs}ms 不一致`);
  const frames = Math.max(1, Math.round((loopMs * FPS) / 1000));
  const retimed = Object.fromEntries(durs.map((d) => [d, retime(d)]));
  const rows = Math.ceil(frames / COLS);
  const cols = Math.min(COLS, frames);
  const W = cols * CELL, H = rows * CELL;
  await page.setViewportSize({ width: Math.ceil(W / SCALE), height: Math.ceil(H / SCALE) });
  // 2. 每帧一份 SVG，按相位定格（与 emoji-to-lottie.mjs --compare 的原型取帧公式相同）
  await page.evaluate(([ch, frames, cols, cellPt, padPt, loopMs, retimed]) => {
    const stage = document.getElementById('stage');
    stage.style.width = `${cols * cellPt}px`;
    let html = '';
    for (let k = 0; k < frames; k++) {
      const x = (k % cols) * cellPt + padPt, y = Math.floor(k / cols) * cellPt + padPt;
      html += `<div data-k="${k}" style="position:absolute;left:${x}px;top:${y}px;width:64px;height:64px">${window.ChatlyEmoji.svg(ch, { size: 64, anim: true })}</div>`;
    }
    stage.innerHTML = html;
    for (const el of stage.children) {
      const ms = (Number(el.dataset.k) * loopMs) / frames;
      for (const a of el.getAnimations({ subtree: true })) {
        const { duration: D, delay } = a.effect.getTiming();
        const D2 = retimed[Math.round(D / 10) * 10] || D;
        const ph = ((((ms - (delay * D2) / D) / D2) % 1) + 1) % 1;
        a.pause();
        a.currentTime = delay + D * (1000 + ph);
      }
    }
  }, [ch, frames, cols, CELL / SCALE, PAD / SCALE, loopMs, retimed]);
  const shot = decodePng(await page.screenshot({ clip: { x: 0, y: 0, width: W / SCALE, height: H / SCALE }, omitBackground: true }));
  if (shot.width !== W || shot.height !== H) throw new Error(`${ch} 截图尺寸 ${shot.width}×${shot.height}，应为 ${W}×${H}`);
  // 3. 只保留帧内像素，格间留白强制透明（截图抗锯齿可能溢出 1 像素）
  const data = shot.data;
  for (let y = 0; y < H; y++)
    for (let x = 0; x < W; x++) {
      const cx = x % CELL, cy = y % CELL;
      const k = Math.floor(y / CELL) * cols + Math.floor(x / CELL);
      if (cx < PAD || cy < PAD || cx >= PAD + SIZE || cy >= PAD + SIZE || k >= frames) data.fill(0, (y * W + x) * 4, (y * W + x) * 4 + 4);
    }
  const q = quantize(data);
  return { png: encodeIndexedPng(W, H, q), frames, cols, loopMs, err: quantError(data, q).mean };
}

async function main() {
  if (!(FPS > 0 && FPS <= 60) || !(SCALE >= 1 && SCALE <= 3)) throw new Error('--fps 取 1–60，--scale 取 1–3');
  const list = emojiList().filter((e) => !ONLY || ONLY.includes(e.ch)).filter((e) => fs.existsSync(path.join(REPO_ROOT, LOTTIE_DIR, `${baseName(e.ch)}.json`)));
  const chromium = await loadPlaywright();
  const browser = await chromium.launch();
  const lines = ['# chatly-emoji-anim 1'];
  const files = {};
  let total = 0, totalFrames = 0;
  try {
    for (const e of list) {
      // 每个表情一个新页面：同页连续渲染时上一个表情的状态会让个别图集逐字节不同（--check 实测 💰）
      const page = await openEmojiPage(browser, { scale: SCALE });
      const r = await renderOne(page, e.ch);
      await page.close();
      const key = keyOf(e.ch);
      files[`${key}.png`] = r.png;
      lines.push(`${key} ${r.frames} ${r.cols} ${CELL} ${SIZE} ${FPS}`);
      total += r.png.length;
      totalFrames += r.frames;
      console.log(`${e.ch} ${key}.png  ${r.frames} 帧  ${(r.png.length / 1024).toFixed(1)} KB  循环 ${r.loopMs}ms  量化误差 ${r.err.toFixed(2)}`);
    }
  } finally {
    await browser.close();
  }
  files['index.txt'] = Buffer.from(`${lines.join('\n')}\n`);
  console.log(`合计 ${list.length} 个、${totalFrames} 帧、${(total / 1048576).toFixed(2)} MiB（${FPS} fps，帧 ${SIZE}px）`);
  if (CHECK) {
    // Chromium 光栅化在多次运行间有少量像素不确定（滤波与抗锯齿边缘，实测平均差 < 0.1、个别像素到 54），
    // 所以图集按容差比较：清单逐字节相同；每张图平均差 ≤ 0.5 且差值 > 16 的通道 ≤ 0.5%
    const repo = path.join(REPO_ROOT, 'desktop/assets/emoji_anim');
    const bad = [];
    for (const [f, b] of Object.entries(files)) {
      const p = path.join(repo, f);
      if (!fs.existsSync(p)) { bad.push(`${f}（缺失）`); continue; }
      const old = fs.readFileSync(p);
      if (old.equals(b)) continue;
      if (f.endsWith('.txt')) { bad.push(f); continue; }
      const d = diffIndexed(old, b);
      if (!d || d.mean > 0.5 || d.bigPct > 0.5) bad.push(d ? `${f}（平均差 ${d.mean.toFixed(3)}，大差 ${d.bigPct.toFixed(3)}%）` : `${f}（尺寸不同）`);
    }
    const extra = fs.existsSync(repo) ? fs.readdirSync(repo).filter((f) => !(f in files)) : [];
    if (bad.length || extra.length) {
      console.error(`与仓库产物不一致：${[...bad, ...extra.map((f) => `${f}（多余）`)].join(', ')}`);
      process.exit(1);
    }
    console.log('与仓库产物一致（图集按容差）');
    return;
  }
  fs.rmSync(OUT, { recursive: true, force: true });
  fs.mkdirSync(OUT, { recursive: true });
  for (const [f, b] of Object.entries(files)) fs.writeFileSync(path.join(OUT, f), b);
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
