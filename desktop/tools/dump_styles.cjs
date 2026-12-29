const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
(async () => {
  const [,, url, sel] = process.argv;
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1400, height: 900 } });
  await p.goto(url); await p.waitForTimeout(800);
  const out = await p.evaluate((sel) => {
    const win = document.querySelector('.window').getBoundingClientRect();
    const root = document.querySelector(sel);
    const lines = [];
    const walk = (el, d) => {
      const r = el.getBoundingClientRect();
      if (r.width < 1 || r.height < 1) return;
      if (r.bottom < win.top || r.top > win.bottom) return;
      const s = getComputedStyle(el);
      const parts = [];
      const add = (k, v, def) => { if (v && v !== def) parts.push(k + '=' + v); };
      add('bg', s.backgroundColor, 'rgba(0, 0, 0, 0)');
      if (s.backgroundImage !== 'none') parts.push('bgimg=' + s.backgroundImage.slice(0, 120));
      add('c', s.color);
      parts.push('fs=' + s.fontSize + '/' + s.fontWeight + '/lh' + s.lineHeight);
      add('rad', s.borderRadius, '0px');
      add('pad', s.padding, '0px');
      add('bd', s.borderTopWidth !== '0px' || s.borderBottomWidth!=='0px' || s.borderRightWidth!=='0px' ? `${s.borderTopWidth} ${s.borderRightWidth} ${s.borderBottomWidth} ${s.borderLeftWidth} ${s.borderTopColor} ${s.borderRightColor}` : '', '');
      add('sh', s.boxShadow, 'none');
      add('gap', s.gap, 'normal');
      const own = [...el.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent.trim()).join(' ').slice(0, 40);
      const cls = el.tagName.toLowerCase() + (el.className && typeof el.className === 'string' ? '.' + el.className.trim().split(/\s+/).join('.') : '');
      lines.push(' '.repeat(d) + cls + ` [${Math.round(r.x - win.x)},${Math.round(r.y - win.y)} ${Math.round(r.width)}x${Math.round(r.height)}] ` + parts.join(' ') + (own ? ` "${own}"` : ''));
      if (el.tagName.toLowerCase() === 'svg') return;
      for (const c of el.children) walk(c, d + 1);
    };
    walk(root, 0);
    return lines.join('\n');
  }, sel);
  console.log(out);
  await b.close();
})();
