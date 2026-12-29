// 大表情帧图集的 256 色调色板 PNG 编码（022 T096）。纯 Node，无第三方依赖；输出 stb_image / ImageIO / WIC 都能解的
// 8 位索引 PNG（PLTE + tRNS）。同一个图集的所有帧共用一套调色板，静止区域每帧映射到同一索引，播放时不闪。
// 量化：预乘 alpha 空间（透明度低的像素颜色差异按 alpha 缩小）的中位切分 + 若干轮 k-means；完全透明的像素固定为索引 0。
// 不做抖动（逐帧抖动图案不同会闪）。结果确定：同输入同字节。
import zlib from 'node:zlib';

const CRC_TABLE = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});
function crc32(buf) {
  let c = 0xffffffff;
  for (const b of buf) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

/** RGBA（直通 alpha）→ { palette: Uint8Array(256*4)，straight RGBA, index: Uint8Array(w*h), colors } */
export function quantize(data, maxColors = 256) {
  const n = data.length / 4;
  // 直方图：每通道取高 6 位聚合，记录计数与预乘分量之和
  const hist = new Map();
  for (let i = 0; i < n; i++) {
    const a = data[i * 4 + 3];
    if (a === 0) continue;
    const key = ((data[i * 4] >> 2) << 18) | ((data[i * 4 + 1] >> 2) << 12) | ((data[i * 4 + 2] >> 2) << 6) | (a >> 2);
    let e = hist.get(key);
    if (!e) hist.set(key, (e = [0, 0, 0, 0, 0]));
    const f = a / 255;
    e[0] += data[i * 4] * f; e[1] += data[i * 4 + 1] * f; e[2] += data[i * 4 + 2] * f; e[3] += a; e[4]++;
  }
  const keys = [...hist.keys()].sort((x, y) => x - y); // 确定顺序
  const pts = keys.map((k) => { const e = hist.get(k); return [e[0] / e[4], e[1] / e[4], e[2] / e[4], e[3] / e[4], e[4]]; });
  const K = Math.min(maxColors - 1, pts.length);
  // 中位切分
  let boxes = [pts];
  const spread = (b) => {
    let best = -1, axis = 0;
    for (let c = 0; c < 4; c++) {
      let lo = Infinity, hi = -Infinity;
      for (const p of b) { if (p[c] < lo) lo = p[c]; if (p[c] > hi) hi = p[c]; }
      if (hi - lo > best) { best = hi - lo; axis = c; }
    }
    let w = 0;
    for (const p of b) w += p[4];
    return { score: best * Math.sqrt(w), axis };
  };
  while (boxes.length < K) {
    let bi = -1, bs = 0, ba = 0;
    boxes.forEach((b, i) => {
      if (b.length < 2) return;
      const { score, axis } = spread(b);
      if (score > bs) { bs = score; bi = i; ba = axis; }
    });
    if (bi < 0) break;
    const b = boxes[bi].slice().sort((x, y) => x[ba] - y[ba]);
    let half = 0, acc = 0;
    for (const p of b) half += p[4];
    let cut = 1;
    for (let i = 0; i < b.length - 1; i++) { acc += b[i][4]; if (acc >= half / 2) { cut = i + 1; break; } }
    boxes.splice(bi, 1, b.slice(0, cut), b.slice(cut));
  }
  const mean = (b) => {
    const s = [0, 0, 0, 0]; let w = 0;
    for (const p of b) { for (let c = 0; c < 4; c++) s[c] += p[c] * p[4]; w += p[4]; }
    return s.map((v) => v / w);
  };
  let cent = boxes.map(mean);
  // k-means（在直方图点上，按计数加权）
  const nearest = (p) => {
    let bi = 0, bd = Infinity;
    for (let j = 0; j < cent.length; j++) {
      const c = cent[j];
      const d = (p[0] - c[0]) ** 2 + (p[1] - c[1]) ** 2 + (p[2] - c[2]) ** 2 + (p[3] - c[3]) ** 2;
      if (d < bd) { bd = d; bi = j; }
    }
    return bi;
  };
  for (let it = 0; it < 6; it++) {
    const s = cent.map(() => [0, 0, 0, 0, 0]);
    for (const p of pts) { const j = nearest(p); for (let c = 0; c < 4; c++) s[j][c] += p[c] * p[4]; s[j][4] += p[4]; }
    cent = cent.map((c, j) => (s[j][4] ? s[j].slice(0, 4).map((v) => v / s[j][4]) : c));
  }
  // 调色板（直通 alpha），索引 0 = 全透明
  const palette = new Uint8Array(256 * 4);
  cent.forEach((c, j) => {
    const a = Math.max(1, Math.min(255, Math.round(c[3])));
    const f = 255 / a;
    palette.set([c[0] * f, c[1] * f, c[2] * f].map((v) => Math.max(0, Math.min(255, Math.round(v)))).concat(a), (j + 1) * 4);
  });
  const index = new Uint8Array(n);
  const memo = new Map();
  for (let i = 0; i < n; i++) {
    const a = data[i * 4 + 3];
    if (a === 0) continue;
    const key = (data[i * 4] << 24 | data[i * 4 + 1] << 16 | data[i * 4 + 2] << 8 | a) >>> 0;
    let j = memo.get(key);
    if (j === undefined) {
      const f = a / 255;
      j = nearest([data[i * 4] * f, data[i * 4 + 1] * f, data[i * 4 + 2] * f, a]) + 1;
      memo.set(key, j);
    }
    index[i] = j;
  }
  return { palette, index, colors: cent.length + 1 };
}

/** 索引 PNG：调色板取前 colors 项；逐行在 None/Sub/Up/Paeth 中按最小绝对和选滤波器。 */
export function encodeIndexedPng(width, height, { palette, index, colors }) {
  const out = Buffer.alloc((width + 1) * height);
  for (let y = 0; y < height; y++) {
    const row = index.subarray(y * width, (y + 1) * width);
    const prev = y ? index.subarray((y - 1) * width, y * width) : null;
    let bestF = 0, best = row, bestSum = Infinity;
    for (const f of [0, 1, 2]) {
      if (f === 2 && !prev) continue;
      const r = new Uint8Array(width);
      let sum = 0;
      for (let x = 0; x < width; x++) {
        const pred = f === 1 ? (x ? row[x - 1] : 0) : f === 2 ? prev[x] : 0;
        r[x] = (row[x] - pred) & 0xff;
        sum += r[x] ? 1 : 0;
      }
      if (sum < bestSum) [bestSum, bestF, best] = [sum, f, r];
    }
    out[y * (width + 1)] = bestF;
    out.set(best, y * (width + 1) + 1);
  }
  const chunk = (kind, body) => {
    const head = Buffer.alloc(8);
    head.writeUInt32BE(body.length, 0);
    head.write(kind, 4, 'latin1');
    const crc = Buffer.alloc(4);
    crc.writeUInt32BE(crc32(Buffer.concat([head.subarray(4), body])), 0);
    return Buffer.concat([head, body, crc]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr.set([8, 3, 0, 0, 0], 8);
  const plte = Buffer.alloc(colors * 3), trns = Buffer.alloc(colors);
  for (let j = 0; j < colors; j++) {
    plte.set(palette.subarray(j * 4, j * 4 + 3), j * 3);
    trns[j] = palette[j * 4 + 3];
  }
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk('IHDR', ihdr),
    chunk('PLTE', plte),
    chunk('tRNS', trns),
    chunk('IDAT', zlib.deflateSync(out, { level: 9, memLevel: 9 })),
    chunk('IEND', Buffer.alloc(0)),
  ]);
}

/** 量化误差：平均每像素（预乘 RGBA）的绝对差，0–255 */
export function quantError(data, { palette, index }) {
  let s = 0, worst = 0;
  const n = data.length / 4;
  for (let i = 0; i < n; i++) {
    const a = data[i * 4 + 3] / 255, j = index[i], b = palette[j * 4 + 3] / 255;
    let d = Math.abs(data[i * 4 + 3] - palette[j * 4 + 3]);
    for (let c = 0; c < 3; c++) d += Math.abs(data[i * 4 + c] * a - palette[j * 4 + c] * b);
    s += d / 4;
    if (d / 4 > worst) worst = d / 4;
  }
  return { mean: s / n, worst };
}

/** 解本文件写出的索引 PNG（滤波 None/Sub/Up）为预乘 RGBA（Float64Array），用于 --check 容差比较 */
export function decodeIndexedPremul(buf) {
  let off = 8, w, h, plte, trns;
  const idat = [];
  while (off < buf.length) {
    const len = buf.readUInt32BE(off), kind = buf.toString('latin1', off + 4, off + 8), body = buf.subarray(off + 8, off + 8 + len);
    if (kind === 'IHDR') { w = body.readUInt32BE(0); h = body.readUInt32BE(4); if (body[8] !== 8 || body[9] !== 3) throw new Error('不是 8 位索引 PNG'); }
    if (kind === 'PLTE') plte = body;
    if (kind === 'tRNS') trns = body;
    if (kind === 'IDAT') idat.push(body);
    off += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const idx = new Uint8Array(w * h);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (w + 1)];
    if (f > 2) throw new Error(`不支持的滤波 ${f}`);
    for (let x = 0; x < w; x++) {
      const v = raw[y * (w + 1) + 1 + x];
      const pred = f === 1 ? (x ? idx[y * w + x - 1] : 0) : f === 2 ? (y ? idx[(y - 1) * w + x] : 0) : 0;
      idx[y * w + x] = (v + pred) & 0xff;
    }
  }
  const px = new Float64Array(w * h * 4);
  for (let i = 0; i < w * h; i++) {
    const j = idx[i], a = (trns[j] ?? 255) / 255;
    px[i * 4] = plte[j * 3] * a; px[i * 4 + 1] = plte[j * 3 + 1] * a; px[i * 4 + 2] = plte[j * 3 + 2] * a; px[i * 4 + 3] = trns[j] ?? 255;
  }
  return { width: w, height: h, px };
}

/** 两张图的差异：{ mean：每通道平均绝对差，bigPct：差值 > 16 的通道占比（%） }；尺寸不同返回 null */
export function diffIndexed(a, b) {
  const A = decodeIndexedPremul(a), B = decodeIndexedPremul(b);
  if (A.width !== B.width || A.height !== B.height) return null;
  let s = 0, big = 0;
  for (let i = 0; i < A.px.length; i++) {
    const d = Math.abs(A.px[i] - B.px[i]);
    s += d;
    if (d > 16) big++;
  }
  return { mean: s / A.px.length, bigPct: (big * 100) / A.px.length };
}
