/**
 * Optional browser regression suite; never connects to a real SDK/cloud.
 * Start the Demo Vite server, then run:
 * PLAYWRIGHT_MODULE=/absolute/path/to/playwright/index.mjs \
 * DEMO_URL=http://127.0.0.1:17081 OCR_SCREENSHOTS=/tmp/sdk-ocr-ui \
 * node tests/browser/ocr-online.browser.mjs
 * Reuses the host's Playwright installation; no new browser dependency.
 */
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
const { chromium } = await import(process.env.PLAYWRIGHT_MODULE || 'playwright');
const baseUrl = process.env.DEMO_URL || 'http://127.0.0.1:17081';
const origin = new URL(baseUrl).origin;
const screenshotDir = process.env.OCR_SCREENSHOTS;
if (screenshotDir) await fs.mkdir(screenshotDir, { recursive: true });
const browser = await chromium.launch({ headless: true, ...(process.env.CHROME_EXECUTABLE ? { executablePath: process.env.CHROME_EXECUTABLE } : {}) });
const page = await browser.newPage({ viewport: { width: 1440, height: 1050 } });
const pageErrors = [];
page.on('pageerror', (error) => pageErrors.push(error.message));
let submitCount = 0;
let uploadCount = 0;
let getMode = 'running';
let currentTask;
const submittedIds = [];
const submittedCapabilities = [];
// The older Runtime advertises picture translation alongside supported OCR.
const capabilities = ['text_extract', 'handwriting_recognition', 'picture_translation', 'formula_recognition', 'question_recognition', 'document_parse', 'id_card_recognition', 'social_security_card_recognition', 'hk_macau_travel_permit_recognition', 'degree_certificate_recognition', 'vehicle_license_recognition', 'driver_license_recognition'];
const blocks = [{ text: 'First sample line', x: 30, y: 70, width: 240, height: 35, confidence: 0.97 }, { text: 'Second sample line', x: 30, y: 150, width: 260, height: 35, confidence: 0.94 }];
const task = (capability, status = 'running') => ({ task_id: `fixture-task-${submitCount}`, capability, status, progress: status === 'completed' ? 100 : 40,
  cloud_status: status === 'completed' ? 'SUCCESS' : 'RUNNING', point_cost: 1, point_status: status === 'completed' ? 'RESERVED' : 'RESERVED', result_schema_version: '1.0',
  result: { width: 600, height: 400, fullText: 'First sample line\nSecond sample line', blocks,
    ...(capability === 'formula_recognition' ? { formulas: [{ latex: '\\frac{1}{2}' }] } : {}),
    ...(capability === 'question_recognition' ? { questions: [{ stem: 'Find the fraction', options: { A: '$1/2$', B: '$1/3$' }, answer: 'A', analysis: 'Sample explanation' }] } : {}),
    ...(capability.endsWith('_recognition') && !['formula_recognition', 'question_recognition', 'handwriting_recognition'].includes(capability) ? { fields: [{ name: 'name', value: 'Sample person' }] } : {}),
  }, assets: [],
});
await page.addInitScript(() => { localStorage.setItem('sdk-demo-site-locale', 'en'); localStorage.setItem('sdk-demo-site-token', 'fixture-no-real-key'); });
await page.route('**/*', (route) => new URL(route.request().url()).origin === origin ? route.continue() : route.abort());
await page.routeWebSocket(/^wss?:\/\//, (socket) => {
  socket.onMessage((message) => {
    const request = JSON.parse(String(message));
    let data = {}; let code = 0; let messageText = 'ok';
    if (request.method === 'system.ping') data = { pong: true };
    if (request.method.startsWith('auth.')) data = { session_token: 'fixture-session', expires_in: 3600, auth_context: { is_valid: true, license_mode: 'online_api_key', account_type: 'vip', capabilities: ['ocr.extract_text', 'ocr.recognize', ...capabilities] } };
    if (request.method === 'ocr.extract_text') data = { recognized: true, width: 600, height: 400, blocks };
    if (request.method === 'ocr.online_capabilities') data = { result_schema_versions: ['legacy', '1.0'], capabilities: capabilities.map((capability) => ({ capability, resultKind: 'STRUCTURED', pointCost: 1, maxInputBytes: 8388608 })) };
    if (request.method === 'ocr.online_recognize') {
      submitCount += 1; submittedIds.push(request.params.client_request_id);
      submittedCapabilities.push(request.params.capability);
      currentTask = task(request.params.capability, getMode === 'complete' ? 'completed' : 'running');
      data = { accepted: true, task_id: currentTask.task_id, task: currentTask };
    }
    if (request.method === 'ocr.online_get') {
      if (getMode === 'fail') { currentTask = { ...currentTask, status: 'failed', cloud_status: 'FAILED', point_status: 'RELEASED', error: 'fixture terminal failure' }; code = 1900; messageText = 'fixture terminal failure'; }
      if (getMode === 'complete') currentTask = { ...currentTask, status: 'completed', cloud_status: 'SUCCESS', progress: 100 };
      data = { task_id: currentTask.task_id, task: currentTask };
    }
    if (request.method === 'ocr.online_cancel') { currentTask = { ...currentTask, status: 'cancelled', cancel_requested: true }; data = { task_id: currentTask.task_id, task: currentTask, cancelled: true, cancellation_scope: 'local' }; }
    socket.send(JSON.stringify({ request_id: request.request_id, code, message: messageText, data, ts: Date.now() }));
  });
});
await page.route('**/api/uploads/images', (route) => route.fulfill({ status: 200, contentType: 'application/json', headers: { 'Access-Control-Allow-Origin': '*' }, body: JSON.stringify({ upload_id: `upload-${++uploadCount}` }) }));
try {
  await page.goto(`${baseUrl}/ocr-recognition`);
  // Bootstrap the existing production auth service using only the mocked wire.
  await page.evaluate(async () => { const auth = await import('/src/services/auth-session.ts'); await auth.initializeAuthSession(); });
  const png = await page.evaluate(() => {
    const canvas = document.createElement('canvas'); canvas.width = 600; canvas.height = 400;
    const context = canvas.getContext('2d'); context.fillStyle = 'white'; context.fillRect(0, 0, 600, 400);
    context.fillStyle = '#1e293b'; context.font = '24px sans-serif'; context.fillText('First sample line', 30, 95); context.fillText('Second sample line', 30, 175);
    return canvas.toDataURL('image/png').split(',')[1];
  });
  await page.locator('input[type=file]').setInputFiles([{ name: 'first.png', mimeType: 'image/png', buffer: Buffer.from(png, 'base64') }, { name: 'second.png', mimeType: 'image/png', buffer: Buffer.from(png, 'base64') }]);
  assert.equal(await page.getByTestId('ocr-source-local').getAttribute('aria-pressed'), 'true');
  await page.getByTestId('ocr-extract').click();
  await page.waitForSelector('[data-ocr-block="1"]');
  assert.equal(await page.locator('.ocr-region').count(), 2);
  await page.locator('.ocr-region').nth(1).click();
  assert.match(await page.locator('[data-ocr-block="1"]').getAttribute('class'), /amber/);
  await page.locator('[data-ocr-block="0"] button').click();
  assert.match(await page.locator('.ocr-region').nth(0).getAttribute('class'), /selected/);
  if (screenshotDir) await page.screenshot({ path: `${screenshotDir}/ocr-local-coordinate-map.png`, fullPage: true });
  await page.getByRole('button', { name: 'Image viewer', exact: true }).click();
  await page.getByRole('button', { name: 'Rotate right', exact: true }).click();
  await page.getByRole('button', { name: 'Zoom in', exact: true }).click();
  // Both the image and regions share one SVG coordinate/transform tree.
  const aligned = await page.locator('.ocr-region').last().evaluate((region) => {
    const svg = region.ownerSVGElement; const image = svg.querySelector('image');
    return region.getScreenCTM().toString() === image.getScreenCTM().toString();
  });
  assert.equal(aligned, true);
  if (screenshotDir) await page.screenshot({ path: `${screenshotDir}/ocr-fullscreen-rotated.png` });
  await page.keyboard.press('Escape');
  await page.getByTestId('ocr-source-online').click();
  await page.waitForFunction(() => !document.querySelector('[data-testid="ocr-extract"]').disabled);
  const onlineCapability = page.getByTestId('online-capability');
  assert.equal(await onlineCapability.locator('option:enabled').count(), 11);
  assert.equal(await onlineCapability.locator('option').count(), 11);
  assert.equal(await onlineCapability.locator('option[value="picture_translation"]').count(), 0);
  await page.getByTestId('ocr-extract').click();
  await page.waitForFunction(() => document.querySelector('[data-testid="online-query"]'));
  assert.equal(await page.getByTestId('ocr-extract').isDisabled(), true);
  await page.getByTestId('ocr-extract').dispatchEvent('click');
  assert.equal(submitCount, 1, 'running task must not create a second chargeable submit');
  await page.getByTestId('ocr-source-local').click();
  await page.getByTestId('ocr-source-online').click();
  assert.equal(await page.getByTestId('ocr-extract').isDisabled(), true, 'same task survives mode switching');
  await page.getByRole('button', { name: 'second.png', exact: true }).click();
  await page.getByRole('button', { name: 'first.png', exact: true }).click();
  assert.equal(await page.getByTestId('ocr-extract').isDisabled(), true, 'same task survives image switching');
  assert.equal(submitCount, 1);
  getMode = 'fail';
  await page.getByTestId('online-query').click();
  await page.waitForFunction(() => !document.querySelector('[data-testid="ocr-extract"]').disabled);
  assert.match(await page.getByTestId('ocr-extract').textContent(), /charged again/);
  getMode = 'complete';
  await page.getByTestId('ocr-extract').click();
  await page.waitForSelector('[data-testid="online-result"]');
  assert.equal(submitCount, 2);
  assert.notEqual(submittedIds[0], submittedIds[1], 'only explicit rerun creates a new idempotency key');
  await page.waitForTimeout(1200);
  assert.equal(submitCount, 2, 'SUCCESS + RESERVED must not resubmit');
  await page.getByTestId('online-capability').selectOption('formula_recognition');
  await page.getByTestId('ocr-extract').click();
  await page.waitForSelector('[data-testid="online-result"] .katex');
  if (screenshotDir) await page.screenshot({ path: `${screenshotDir}/ocr-online-formula.png`, fullPage: true });
  await page.getByTestId('online-capability').selectOption('question_recognition');
  await page.getByTestId('ocr-extract').click();
  await page.getByTestId('online-result').getByText('Find the fraction', { exact: true }).waitFor();
  await page.getByTestId('online-result').getByText('Sample explanation', { exact: true }).waitFor();
  getMode = 'running';
  await page.getByTestId('online-capability').selectOption('handwriting_recognition');
  await page.getByTestId('ocr-extract').click();
  await page.getByTestId('online-cancel').click();
  await page.getByText('Local waiting has stopped.', { exact: false }).waitFor();
  assert.deepEqual(submittedCapabilities, ['text_extract', 'text_extract', 'formula_recognition', 'question_recognition', 'handwriting_recognition']);
  await page.getByRole('link', { name: 'Connection & Auth', exact: true }).click();
  await page.getByText('ocr.extract_text, ocr.recognize, text_extract', { exact: false }).waitFor();
  assert.doesNotMatch(await page.locator('main').innerText(), /picture_translation/);
  assert.equal(pageErrors.length, 0, pageErrors.join('\n'));
  console.log(JSON.stringify({ checks: ['local-default', 'coordinates-bidirectional', 'fullscreen-transform', '11-capabilities', 'legacy-catalog-filter', 'auth-capability-filter', 'inflight-dedup', 'mode-image-resume', 'error-terminal-retry', 'reserved-success', 'formula-render', 'question-readonly', 'local-cancel-notice'], submitCount, pageErrors, screenshotDir }, null, 2));
} finally { await browser.close(); }
