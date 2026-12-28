const assert = require('node:assert/strict');
const { chromium } = require('playwright');
(async () => {
  const browser = await chromium.launch({channel:'chrome'});
  try {
    const page = await browser.newPage({extraHTTPHeaders:{Authorization:'Bearer observation-fixture'}});
    const errors = [];
    page.on('pageerror', e => errors.push(e.message));
    page.setDefaultTimeout(4000);
    for (const view of ['vpn', 'host']) {
      await page.goto('http://127.0.0.1:'+process.argv[2]+'/dashboard/'+view);
      await page.waitForSelector('article');
      await page.locator('summary').first().click();
      await page.getByText(/98.00% coverage/).waitFor();
      await page.getByText(/Recording using elapsed time.*History expiry paused.*4 isolated samples/).waitFor();
      assert.equal(await page.getByRole('heading',{name:'Paid',exact:true}).count(),
        view==='vpn' && !process.argv[3] ? 1 : 0);
      assert.equal(await page.getByRole('heading',{name:'Signed checkpoint age seconds',exact:true}).count(),
        view==='vpn' && !process.argv[3] ? 1 : 0);
      assert.equal(await page.getByRole('heading',{name:'CPU pressure 10s (bp)',exact:true}).count(),1);
      for(const width of [1280,375]){
        await page.setViewportSize({width,height:820});
        assert(await page.evaluate(()=>document.body.scrollWidth<=innerWidth));
      }
      await page.locator('svg').first().press('ArrowLeft');
      assert.match(await page.locator('output').first().innerText(),/\d{2}:\d{2}/);
      await page.selectOption('#step','60');
      await page.getByText('No observations in this period.').waitFor();
    }
    assert.deepEqual(errors,[]);
  } finally { await browser.close(); }
})();
