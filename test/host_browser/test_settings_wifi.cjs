/* SPDX-License-Identifier: GPL-3.0-only */
// Browser regression test: Settings → Wi-Fi & system (serial menu 1, 2, v, 3, 4, c, 8 in the page). Shows the saved
// networks without passwords (GET /wificfg), sends only what changed (POST /wificfg), asks before network 1
// changes, and the system actions (POST /sysaction) ask first. Run with: sh test/host_browser/run.sh
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const html = require('../page.cjs');

const cfg = { nets: [{ ssid: 'home', prio: 5, pass: true }, { ssid: 'car', prio: 7, pass: false },
  { ssid: '', prio: 5, pass: false }, { ssid: '', prio: 5, pass: false }, { ssid: '', prio: 5, pass: false }],
  ap_pass: true, ota_user: 'ota', ota_pass: true };

(async () => {
  const browser = await chromium.launch({ headless: true });
  const errors = [];
  const page = await browser.newPage({ viewport: { width: 1300, height: 900 } });
  page.on('pageerror', e => errors.push(e.message));
  // Each dialog takes the next answer: false = Cancel, true = OK, a string = typed and OK
  const answers = [];
  page.on('dialog', (d) => {
    const a = answers.shift();
    return a === false || a === undefined ? d.dismiss() : d.accept(a === true ? undefined : a);
  });
  const posts = [], actions = [];
  await page.route('**/*', route => {
    const req = route.request();
    const url = new URL(req.url());
    if (url.pathname === '/') return route.fulfill({ status: 200, contentType: 'text/html; charset=utf-8', body: html });
    if (url.pathname === '/wificfg' && req.method() === 'POST') {
      posts.push(JSON.parse(req.postData()));
      return route.fulfill({ status: 200, contentType: 'application/json', body: '{"ok":true,"restart":true}' });
    }
    if (url.pathname === '/wificfg') return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(cfg) });
    if (url.pathname === '/sysaction') {
      actions.push(JSON.parse(req.postData()));
      return route.fulfill({ status: 200, contentType: 'application/json', body: '{"ok":true,"restart":true}' });
    }
    if (url.pathname.startsWith('/stream') || url.pathname === '/ft8.wasm' || url.pathname === '/scope.bin') {
      return route.fulfill({ status: 404, body: '' });
    }
    return route.fulfill({ status: 200, contentType: 'application/json', body: '{}' });
  });
  await page.goto('http://localhost/');
  await page.click('#btnSettings');
  await page.click('.settings-tabs [data-tab="wifi"]');
  await page.waitForFunction(() => wifiForm.elements.ssid1.value === 'home' && !wifiForm.elements.ssid1.disabled);
  const v = (n) => page.evaluate((k) => { const el = wifiForm.elements[k]; return el.type === 'checkbox' ? el.checked : el.value; }, n);
  assert.equal(await v('pass1'), '');                       // never a password in the page
  assert.equal(await page.getAttribute('input[name="pass1"]', 'placeholder'), 'saved (unchanged)');
  assert.equal(await v('open2'), true);
  assert.equal(await v('prio2'), '7');
  assert.equal(await v('ota_user'), 'ota');
  assert.equal(await v('ap_off'), false);
  // Nothing changed: nothing sent
  await page.click('#wifiSave');
  assert.match(await page.textContent('#wifiInfo'), /Nothing changed/);
  // A new network 3 needs its password (or Open); then only the changes are sent
  await page.fill('input[name="ssid3"]', 'field "day"');
  await page.click('#wifiSave');
  assert.match(await page.textContent('#wifiInfo'), /Network 3: enter its password/);
  await page.fill('input[name="pass3"]', 'a\\b"cdefg');
  await page.selectOption('select[name="prio3"]', '9');
  await page.fill('input[name="ota_pass"]', '0123456789ab');
  await page.click('#wifiSave');
  await page.waitForFunction(() => /Restart the board/.test(document.getElementById('wifiInfo').textContent));
  assert.deepEqual(posts[0], { ssid3: 'field "day"', pass3: 'a\\b"cdefg', prio3: 9, ota_pass: '0123456789ab' });
  assert.equal(await page.isVisible('#wifiRestart'), true);
  // Network 1 changes: asked first; Cancel sends nothing
  await page.fill('input[name="pass1"]', 'newhomepass');
  answers.push(false);
  await page.click('#wifiSave');
  await page.waitForTimeout(200);
  assert.equal(posts.length, 1);
  answers.push(true);
  await page.click('#wifiSave');
  await page.waitForFunction(() => /Restart the board/.test(document.getElementById('wifiInfo').textContent));
  assert.deepEqual(posts[1], { pass1: 'newhomepass' });
  // Access point off, OTA off
  await page.check('input[name="ap_off"]');
  await page.check('input[name="ota_off"]');
  await page.click('#wifiSave');
  await page.waitForFunction(() => document.getElementById('wifiInfo').textContent.startsWith('Saved'));
  assert.deepEqual(posts[2], { ap_pass: '', ota_pass: '' });
  // System actions: asked first
  answers.push(true);
  await page.click('#sysCert');
  await page.waitForFunction(() => /new certificate/.test(document.getElementById('sysInfo').textContent));
  answers.push('erase');            // not typed exactly: nothing happens
  await page.click('#sysErase');
  await page.waitForTimeout(200);
  assert.deepEqual(actions, [{ action: 'cert' }]);
  answers.push('ERASE', true);
  await page.click('#sysErase');
  await page.waitForFunction(() => /Erased/.test(document.getElementById('sysInfo').textContent));
  assert.deepEqual(actions, [{ action: 'cert' }, { action: 'erase' }]);
  assert.deepEqual(errors, []);
  await browser.close();
  console.log('Settings Wi-Fi tab browser test passed');
})().catch(e => { console.error(e); process.exit(1); });
