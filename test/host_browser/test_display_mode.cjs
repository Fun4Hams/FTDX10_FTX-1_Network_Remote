/* SPDX-License-Identifier: GPL-3.0-only */
// Browser regression test: the 1 VFO / 2 VFO button (FTX-1), a view of this page only (the radio's display cannot be
// read or set over CAT). 1 VFO shows VFO-A alone (one receiver, as for the FTDX10), kept in this browser; split on
// always shows both VFOs; nothing is sent to the board. Hidden on the FTDX10.
// Run with: sh test/host_browser/run.sh (Playwright + Chromium required).
const assert = require('node:assert/strict');
const { chromium } = require('playwright');

const html = require('../page.cjs');
const makeCat = (rig) => ({
  connected: true, rig, rig_id: rig === 'FTX-1' ? '0840' : '0761',
  dual_rx: rig === 'FTX-1', can_control: true, c4fm: rig === 'FTX-1', sq_max: rig === 'FTX-1' ? 255 : 100,
  freq_min: 30000, freq_max: rig === 'FTX-1' ? 470000000 : 75000000, busy: false, tx: false,
  tx_cat: false, tx_radio: false, tx_radio_known: true,
  tune_active: false, tune_result: '', tune_swr: 0,
  antenna_select: -1, tuner_type: [-1, -1], ant2_op: -1, tuner_select: -1, tuner_on: -1, head: 0,
  s_main: 0, s_sub: 0, freq_main: 14074000, freq_sub: 7074000,
  mode_main: 'USB', mode_sub: 'USB', mode_main_raw: '2', mode_sub_raw: '2',
  vol_main: 50, vol_sub: 50, sq_main: 0, sq_sub: 0,
  notch_main: false, notch_sub: false, notch_hz_main: 0, notch_hz_sub: 0,
  age_ms: 0, devices: 1, cp210x: 1, answered: 1, waiting_for_cat: false,
  cat_usb_resets: 0, note: '', cat_console: false, tx_voice_source: 1,
  tx_enabled: false, rx_vfo: null, tx_vfo: 'main',
  write_error_seq: 0, write_error: '', pa_bands: 0, att_max: 0,
  preamp: [-1, -1, -1], att: -1, rfg: [-1, -1], agc: [-1, -1],
  nb_switch: false, dnr_max: 0, nb: [-1, -1], nb_level: [-1, -1],
  dnr: [-1, -1], dnr_level: [-1, -1], dnf: [-1, -1], ifs: [null, null],
  scope_level_x10: null, tx_power: null, tx_power_max: 0,
  key_pitch_hz: 600, width: [-1, -1], roofing: -1,
  rtty_mark_hz: 2125, rtty_mark_code: 0, rtty_rev: 0
});

(async () => {
  const browser = await chromium.launch({ headless: true });
  const errors = [];
  const page = await browser.newPage({ viewport: { width: 1400, height: 900 } });
  page.on('pageerror', e => errors.push(e.message));
  let cat = makeCat('FTX-1');
  const posts = [];
  await page.route('**/*', async route => {
    const req = route.request(), url = new URL(req.url()), method = req.method();
    if (url.pathname === '/') return route.fulfill({ status: 200, contentType: 'text/html; charset=utf-8', body: html });
    if (url.pathname === '/cat' && method === 'GET') {
      return route.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(cat) });
    }
    if (method === 'POST') posts.push(url.pathname + ' ' + (req.postData() || ''));
    if (url.pathname.startsWith('/stream') || url.pathname === '/ft8.wasm' || url.pathname === '/scope.bin') {
      return route.fulfill({ status: 404, body: '' });
    }
    return route.fulfill({ status: 200, contentType: 'application/json', body: '{}' });
  });
  const visible = (sel) => page.locator(sel).evaluate(el => !el.hidden && getComputedStyle(el).display !== 'none');
  const state = () => page.evaluate(() => ({
    text: document.getElementById('btnDisp').textContent.trim(),
    single: document.body.classList.contains('single-rx'),
    oneVfo: document.body.classList.contains('one-vfo'),
  }));

  // FTX-1, first visit: 2 VFO, both receivers and both frequency displays
  await page.goto('http://ftx1.test/');
  await page.waitForFunction(() => !document.getElementById('btnDisp').hidden, null, { timeout: 10000 });
  assert.deepEqual(await state(), { text: '2 VFO', single: false, oneVfo: false });
  assert.equal(await visible('.sub-card'), true);
  assert.equal(await visible('.vfo-box.sub-box'), true);

  // A click: 1 VFO at once, VFO-B and the SUB receiver hidden; nothing sent to the board
  await page.click('#btnDisp');
  assert.deepEqual(await state(), { text: '1 VFO', single: true, oneVfo: true });
  assert.equal(await visible('.sub-card'), false);
  assert.equal(await visible('.vfo-box.sub-box'), false);
  await page.waitForTimeout(600);
  assert.deepEqual(posts.filter(p => p.startsWith('/cat')), []);

  // Kept in this browser
  await page.reload();
  await page.waitForFunction(() => document.body.classList.contains('one-vfo'), null, { timeout: 10000 });
  assert.equal((await page.textContent('#btnDisp')).trim(), '1 VFO');

  // Split on (the radio transmits on SUB): both VFOs shown; split off: back to 1 VFO
  cat.tx_vfo = 'sub';
  await page.waitForFunction(() => !document.body.classList.contains('one-vfo'), null, { timeout: 5000 });
  assert.equal(await visible('.vfo-box.sub-box'), true);
  assert.equal(await page.locator('#btnDisp').evaluate(el => el.classList.contains('disp-forced')), true);
  cat.tx_vfo = 'main';
  await page.waitForFunction(() => document.body.classList.contains('one-vfo'), null, { timeout: 5000 });

  // Back to 2 VFO
  await page.click('#btnDisp');
  assert.deepEqual(await state(), { text: '2 VFO', single: false, oneVfo: false });

  // FTDX10: one receiver anyway, no button, VFO-B shown as before
  cat = makeCat('FTDX10');
  await page.goto('http://ftx1.test/');
  await page.waitForFunction(() => document.body.classList.contains('single-rx'), null, { timeout: 10000 });
  assert.equal(await visible('#btnDisp'), false);
  assert.equal(await visible('.vfo-box.sub-box'), true);

  assert.deepEqual(errors, []);
  await browser.close();
  console.log('1 VFO / 2 VFO view browser test passed');
})().catch(e => { console.error(e); process.exit(1); });
