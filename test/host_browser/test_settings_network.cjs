/* SPDX-License-Identifier: GPL-3.0-only */
// Browser regression test: Settings → Network. Shows the board's network settings (GET /netcfg), editable by an
// admin (no TX password since 2026-12-10, remote TX may be off), saved (POST /netcfg, the board checks the role), a
// 503 retried, the board's refusal shown, then "Restart the board now". Run with: sh test/host_browser/run.sh
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const html = require('../page.cjs');

const cfg = { rigctl_on: true, rigctl_port: 4532, rigctl_trace: false, rigctl_ro: true, rigctl_allow: '192.168.1.0/24,10.8.0.5', yaesu_on: false,
  yaesu_port: 4533, yaesu_trace: false, yaesu_ro: false, yaesu_allow: '', tci_on: true, tci_port: 40001, tci_ro: false,
  tci_allow: '10.8.0.0/16', cat_console: false, log_udp_ip: '', log_udp_port: 2241, acc_web_on: true,
  acc_web_port: 8081, hostname: 'ftdx10-remote', tx_enabled: true, tx_max_seconds: 120, swr_max_x10: 30,
  yaesu_full: false, tci_tx: false, board_log: false, com_cat: false, com_cat_baud: 38400 };

(async () => {
  const browser = await chromium.launch({ headless: true });
  const errors = [];
  const page = await browser.newPage({ viewport: { width: 1300, height: 900 } });
  page.on('pageerror', e => errors.push(e.message));
  const posts = [];
  let busy = 1, refuse = false;
  await page.route('**/*', route => {
    const req = route.request();
    const url = new URL(req.url());
    if (url.pathname === '/') return route.fulfill({ status: 200, contentType: 'text/html; charset=utf-8', body: html });
    if (url.pathname === '/netcfg' && req.method() === 'POST') {
      posts.push({ body: JSON.parse(req.postData()), headers: req.headers() });
      if (busy > 0) { --busy; return route.fulfill({ status: 503, body: 'Transmitting' }); }
      if (refuse) return route.fulfill({ status: 403, body: 'Forbidden: admin only' });
      return route.fulfill({ status: 200, contentType: 'application/json', body: '{"ok":true,"restart":true}' });
    }
    if (url.pathname === '/netcfg') return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(cfg) });
    if (url.pathname.startsWith('/stream') || url.pathname === '/ft8.wasm' || url.pathname === '/scope.bin') {
      return route.fulfill({ status: 404, body: '' });
    }
    return route.fulfill({ status: 200, contentType: 'application/json', body: '{}' });
  });
  await page.goto('http://localhost/');
  await page.click('#btnSettings');
  await page.click('.settings-tabs [data-tab="network"]');
  await page.waitForFunction(() => netForm.elements.rigctl_port.value === '4532');
  const f = (name) => page.evaluate((n) => { const el = netForm.elements[n]; return el.type === 'checkbox' ? el.checked : el.value; }, name);
  assert.equal(await f('rigctl_on'), true);
  assert.equal(await f('rigctl_allow'), '192.168.1.0/24,10.8.0.5');
  assert.equal(await f('rigctl_ro'), true);
  assert.equal(await f('acc_web_port'), '8081');
  assert.equal(await f('hostname'), 'ftdx10-remote');
  assert.equal(await f('tx_enabled'), true);
  assert.equal(await f('swr_max'), '3.0');
  assert.equal(await f('com_cat_baud'), '38400');
  // Editable without Connect TX, also with remote TX off; no password field; a 503 is retried
  assert.equal(await page.evaluate(() => netForm.elements.pass), undefined, 'no TX password field');
  cfg.tx_enabled = false;
  await page.click('.settings-tabs [data-tab="audio"]').catch(() => {});
  await page.click('.settings-tabs [data-tab="network"]');
  await page.waitForFunction(() => !netForm.elements.rigctl_port.disabled);
  assert.equal(await page.evaluate(() => txAuthenticated), false);
  assert.equal(await page.evaluate(() => netForm.elements.tci_on.disabled || document.getElementById('netSave').disabled), false);
  assert.match(await page.textContent('#netInfo'), /Change, then Save/);
  await page.check('input[name="yaesu_on"]');
  await page.fill('input[name="log_udp_ip"]', '192.168.1.10');
  await page.fill('input[name="swr_max"]', '2.5');
  await page.fill('input[name="tx_max_seconds"]', '90');
  await page.check('input[name="board_log"]');
  await page.selectOption('select[name="com_cat_baud"]', '115200');
  // Turning on a switch that can key the radio asks first; Cancel sends nothing
  await page.check('input[name="yaesu_full"]');
  let dialogs = [];
  page.once('dialog', (d) => { dialogs.push(d.message()); d.dismiss(); });
  await page.click('#netSave');
  await page.waitForTimeout(200);
  assert.equal(posts.length, 0);
  assert.match(dialogs[0], /Yaesu CAT FULL access/);
  await page.uncheck('input[name="yaesu_full"]');
  await page.click('#netSave');
  await page.waitForFunction(() => /Restart the board/.test(document.getElementById('netInfo').textContent), null, { timeout: 8000 });
  assert.equal(posts.length, 2);
  assert.deepEqual(posts[1].body, { rigctl_on: true, rigctl_trace: false, rigctl_ro: true, yaesu_on: true,
    yaesu_trace: false, yaesu_ro: false, tci_on: true, tci_ro: false, cat_console: false, acc_web_on: true, rigctl_port: 4532,
    yaesu_port: 4533, tci_port: 40001, log_udp_port: 2241, acc_web_port: 8081, rigctl_allow: '192.168.1.0/24,10.8.0.5',
    yaesu_allow: '', tci_allow: '10.8.0.0/16', log_udp_ip: '192.168.1.10', tx_enabled: false, tci_tx: false,
    yaesu_full: false, board_log: true, com_cat: false, tx_max_seconds: 90, com_cat_baud: 115200, hostname: 'ftdx10-remote',
    swr_max_x10: 25, tx_heartbeat_x10: 15 });
  assert.equal(posts[1].headers['x-requested-with'], 'ftx1');
  assert.equal(await page.isVisible('#netRestart'), true);
  // An invalid address is refused by the browser; the board's refusal is shown
  await page.fill('input[name="rigctl_allow"]', 'abc');
  await page.click('#netSave');
  assert.equal(posts.length, 2);
  await page.fill('input[name="rigctl_allow"]', '');
  refuse = true;
  await page.click('#netSave');
  await page.waitForFunction(() => /admin only/.test(document.getElementById('netInfo').textContent));
  assert.deepEqual(errors, []);
  await browser.close();
  console.log('Settings Network tab browser test passed');
})().catch(e => { console.error(e); process.exit(1); });
