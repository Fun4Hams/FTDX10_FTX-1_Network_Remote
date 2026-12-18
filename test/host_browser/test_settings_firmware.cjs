/* SPDX-License-Identifier: GPL-3.0-only */
// Browser regression test: Settings → Wi-Fi & system → Firmware update. The chosen image goes to POST /ota as the
// request body with the CSRF header, after a confirmation; a rejected image (400) says nothing changed.
// Run with: sh test/host_browser/run.sh
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const html = require('../page.cjs');

(async () => {
  const browser = await chromium.launch({ headless: true });
  const errors = [];
  const page = await browser.newPage({ viewport: { width: 1300, height: 900 } });
  page.on('pageerror', e => errors.push(e.message));
  const answers = [];
  page.on('dialog', (d) => (answers.shift() ? d.accept() : d.dismiss()));
  const uploads = [];
  let otaStatus = 400;
  await page.route('**/*', route => {
    const req = route.request();
    const url = new URL(req.url());
    if (url.pathname === '/') return route.fulfill({ status: 200, contentType: 'text/html; charset=utf-8', body: html });
    if (url.pathname === '/ota') {
      uploads.push({ body: req.postDataBuffer(), csrf: req.headers()['x-requested-with'] });
      return route.fulfill({ status: otaStatus, body: otaStatus === 200 ? 'Update OK, rebooting\n' : 'Update failed' });
    }
    if (url.pathname.startsWith('/stream') || url.pathname === '/ft8.wasm' || url.pathname === '/scope.bin') {
      return route.fulfill({ status: 404, body: '' });
    }
    return route.fulfill({ status: 200, contentType: 'application/json', body: '{}' });
  });
  await page.goto('http://localhost/');
  await page.click('#btnSettings');
  await page.click('.settings-tabs [data-tab="wifi"]');
  assert.equal(await page.isDisabled('#fwUpload'), true);   // nothing chosen yet
  const image = Buffer.from([0xe9, 1, 2, 3, 4, 5, 6, 7]);
  await page.setInputFiles('#fwFile', { name: 'network_remote.bin', mimeType: 'application/octet-stream', buffer: image });
  assert.equal(await page.isDisabled('#fwUpload'), false);
  // Cancel: nothing sent
  answers.push(false);
  await page.click('#fwUpload');
  await page.waitForTimeout(200);
  assert.equal(uploads.length, 0);
  // A rejected image
  answers.push(true);
  await page.click('#fwUpload');
  await page.waitForFunction(() => /Not a valid firmware image/.test(document.getElementById('fwInfo').textContent));
  assert.equal(uploads.length, 1);
  assert.deepEqual(uploads[0].body, image);
  assert.equal(uploads[0].csrf, 'ftx1');
  assert.equal(await page.isDisabled('#fwUpload'), false);   // can try again
  // Accepted: the page waits for the board to come back
  otaStatus = 200;
  answers.push(true);
  await page.click('#fwUpload');
  await page.waitForFunction(() => /Update OK/.test(document.getElementById('fwInfo').textContent));
  assert.equal(uploads.length, 2);
  assert.equal(await page.isDisabled('#fwUpload'), true);
  assert.deepEqual(errors, []);
  await browser.close();
  console.log('Settings -> firmware update from the page browser test passed');
})().catch((e) => { console.error(e); process.exit(1); });
