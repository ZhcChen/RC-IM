const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
const fs = require('fs');
(async () => {
  const [,, url, outDir] = process.argv;
  fs.mkdirSync(outDir + '/emoji', { recursive: true });
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 800, height: 800 }, deviceScaleFactor: 1 });
  await p.goto(url); await p.waitForTimeout(600);
  await p.evaluate(() => {
    document.querySelector('.stage').remove();
    document.body.insertAdjacentHTML('beforeend', '<div id="x" style="position:fixed;left:0;top:0;background:transparent"></div>');
    document.documentElement.style.background = 'transparent'; document.body.style.background = 'transparent';
    // svg 滤镜定义被清掉了，重新注入
    const host = document.getElementById('chatly-emoji-defs');
  });
  const order = await p.evaluate(() => window.ChatlyEmoji.ORDER);
  const list = [];
  for (const ch of order) {
    await p.evaluate((ch) => {
      document.getElementById('x').innerHTML = window.ChatlyEmoji.svg(ch, { size: 240 });
    }, ch);
    const cps = [...ch].map(c => c.codePointAt(0).toString(16)).filter(h => h !== 'fe0f').join('-');
    await (await p.$('#x svg')).screenshot({ path: `${outDir}/emoji/${cps}.png`, omitBackground: true });
    list.push(cps);
  }
  for (const name of ['parcel', 'receipt']) {
    await p.evaluate((name) => {
      const R = window.ChatlyRender;
      const html = R.illustration(name);
      document.getElementById('x').innerHTML = `<div style="width:600px;height:375px">${html || ''}</div>`;
    }, name);
    await (await p.$('#x > div')).screenshot({ path: `${outDir}/photo_${name}.png` });
  }
  console.log(list.length, 'emoji');
  await b.close();
})();
