const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');
(async () => {
  const [,, url, out, js] = process.argv;
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1400, height: 900 }, deviceScaleFactor: 2 });
  await p.goto(url); await p.waitForTimeout(600);
  if (js) { await p.evaluate(js); await p.waitForTimeout(700); }
  await (await p.$('.window')).screenshot({ path: out });
  await b.close();
})();
