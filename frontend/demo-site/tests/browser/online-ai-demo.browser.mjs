/**
 * Browser smoke test against a Vite server, with every SDK call mocked.
 * Reuse a host Playwright installation (no Demo dependencies required):
 * PLAYWRIGHT_MODULE=/absolute/path/to/playwright/index.mjs \
 * DEMO_URL=http://127.0.0.1:27181 ONLINE_AI_SCREENSHOTS=/tmp/sdk-online-ai \
 * node tests/browser/online-ai-demo.browser.mjs
 */
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { ONLINE_AI_GROUPS } from '../../src/utils/online-ai-demo.js';

const { chromium } = await import(process.env.PLAYWRIGHT_MODULE || 'playwright');
const origin = new URL(process.env.DEMO_URL || 'http://127.0.0.1:17081').origin;
const screenshots = process.env.ONLINE_AI_SCREENSHOTS;
if (screenshots) await fs.mkdir(screenshots, { recursive: true });
const browser = await chromium.launch({
  headless: true,
  ...(process.env.CHROME_EXECUTABLE ? { executablePath: process.env.CHROME_EXECUTABLE } : {}),
});
try {
  const page = await browser.newPage({ viewport: { width: 1440, height: 1000 } });
  const pageErrors = [];
  page.on('pageerror', error => pageErrors.push(error.message));
  const requests = [];
  const uploads = [];
  const assetFetches = [];
  let completeFormula = false;
  let imageResult;
  const tasks = new Map();
  const prefixes = ['ocr.online_recognize', 'image.enhance'];
  const submissions = () => requests.filter(({ method }) => prefixes.includes(method));
  const authContext = {
    is_valid: true, license_mode: 'online_api_key', account_type: 'vip',
    capabilities: ['doc_crop_enhance', 'remove_moire'],
  };
  const catalogOcr = ['picture_translation', ...ONLINE_AI_GROUPS.general, ...ONLINE_AI_GROUPS.documents].map(capability => ({
    capability, resultKind: 'STRUCTURED', pointCost: 1, maxInputBytes: 8388608,
  }));
  const catalogImages = ['remove_moire', ...ONLINE_AI_GROUPS.images].map(type => ({
    type, available: type !== 'exam_enhance', runtime: 'online',
    unavailable_reason: type === 'exam_enhance' ? 'Fixture Key does not grant this capability.' : '',
  }));
  catalogImages.push({ type: 'rotate', title: 'Fixture local rotation', runtime: 'local', available: true });
  const region = (left, top, width, height) => ({ left, top, width, height });
  const structured = {
    formula_recognition: { formulas: [
      { latex: '\\frac{a}{b}', region: region(42, 80, 96, 40) },
      { latex: 'x^2 + y^2 = z^2', region: region(42, 183, 202, 39) },
    ] },
    id_card_recognition: {
      documentType: 'ID_CARD', name: { name: 'Name', value: 'Fixture Person' },
      idNumber: { name: 'ID number', value: '0000123456789' },
    },
    vat_invoice_recognition: {
      documentType: 'VAT_INVOICE',
      fields: [{ name: 'Invoice number', value: '00000042' }, { name: 'Amount', value: '188.50' }],
      unmappedFields: [{ name: 'Reference', value: '<img src="/not-a-fixture.png">' }],
    },
  };
  const screenshot = name => screenshots && page.screenshot({ path: path.join(screenshots, name), fullPage: true });
  await page.addInitScript(() => {
    localStorage.setItem('sdk-demo-site-locale', 'en');
    localStorage.setItem('sdk-demo-site-token', 'fixture-no-real-key');
  });

  // Unmatched requests outside this Vite origin cannot reach a local device
  // Runtime or real backend. Explicit SDK asset and upload routes are mocked below.
  await page.route('**/*', route => new URL(route.request().url()).origin === origin ? route.continue() : route.abort());
  const cors = { 'Access-Control-Allow-Origin': '*', 'Access-Control-Allow-Headers': 'authorization,content-type', 'Access-Control-Allow-Methods': 'GET,POST,OPTIONS' };
  await page.route('**/api/uploads/images', async route => {
    if (route.request().method() === 'OPTIONS') return route.fulfill({ status: 204, headers: cors });
    uploads.push(route.request().headers()['authorization']);
    return route.fulfill({ contentType: 'application/json', headers: cors, json: { upload_id: 'fixture-upload' } });
  });
  await page.route('**/api/assets/fixture-enhancement/result.png', async route => {
    if (route.request().method() === 'OPTIONS') return route.fulfill({ status: 204, headers: cors });
    assetFetches.push(route.request().headers()['authorization']);
    return route.fulfill({ contentType: 'image/png', headers: cors, body: imageResult });
  });
  await page.routeWebSocket(/^wss?:\/\//, socket => {
    socket.onMessage(message => {
      const request = JSON.parse(String(message));
      requests.push(request);
      let data = {}, code = 0, messageText = 'ok';
      const { method, params = {} } = request;
      if (method === 'system.ping') data = { pong: true };
      if (method.startsWith('auth.')) data = { session_token: 'fixture-session', expires_in: 3600, auth_context: authContext };
      if (method === 'ocr.online_capabilities') data = { result_schema_versions: ['1.0'], capabilities: catalogOcr };
      if (method === 'image.enhance_capabilities') data = { providers: [{ provider: 'fixture', capabilities: catalogImages }] };
      if (method === 'ocr.online_recognize') {
        const capability = params.capability;
        const task = {
          task_id: `fixture-${capability}`, capability, result_schema_version: '1.0', point_cost: 1,
          status: capability === 'formula_recognition' ? 'running' : 'completed',
          progress: capability === 'formula_recognition' ? 15 : 100,
          result: structured[capability] ?? {}, assets: [],
        };
        tasks.set(task.task_id, task);
        data = { accepted: true, task_id: task.task_id, task };
      }
      if (method === 'ocr.online_get') {
        const task = tasks.get(params.task_id);
        if (task && completeFormula) { task.status = 'completed'; task.progress = 100; }
        data = { task_id: params.task_id, task };
      }
      if (method === 'image.enhance') {
        const type = params.pipeline?.steps?.[0]?.type;
        const task = {
          task_id: type === 'remove_handwriting' ? 'fixture-handwriting-removal' : 'fixture-enhancement',
          status: 'running', progress: 40, steps: [{ type, status: 'running' }],
        };
        tasks.set(task.task_id, task);
        data = { accepted: true, task_id: task.task_id, task };
      }
      if (method === 'image.enhance_get') {
        const task = tasks.get(params.task_id);
        if (task.task_id === 'fixture-handwriting-removal') {
          data = { task_id: task.task_id, task: { ...task, status: 'failed', assets: [],
            steps: [{ ...task.steps[0], status: 'failed', message: '未找到可用存储路由规则' }],
          } };
        } else {
          const resultUrl = new URL(origin);
          resultUrl.port = Number(resultUrl.port || 17081) + 1;
          resultUrl.pathname = '/api/assets/fixture-enhancement/result.png';
          data = { task_id: task.task_id, task: { ...task, status: 'completed', progress: 100,
            steps: task.steps.map(step => ({ ...step, status: 'completed' })),
            assets: [{ asset_id: 'result', kind: 'enhanced', path: 'result.png', content_type: 'image/png', url: resultUrl.href }],
          } };
        }
      }
      if (method === 'image.enhance_workflow_list') data = { workflows: [] };
      else if (method.includes('workflow')) { code = 9999; messageText = 'Workflow mutations are not allowed in this smoke test'; }
      socket.send(JSON.stringify({ request_id: request.request_id, code, message: messageText, data, ts: Date.now() }));
    });
  });

  await page.goto(origin + '/quick-start');
  await page.getByRole('link', { name: 'Cloud Capabilities', exact: true }).click();
  await page.waitForURL('**/online-ai');
  await page.getByRole('heading', { name: 'Cloud Capabilities', level: 1, exact: true }).waitFor();
  await page.getByRole('tablist', { name: 'Cloud capability categories' }).waitFor();
  await page.getByRole('button', { name: '中文', exact: true }).click();
  await page.getByRole('link', { name: '云端能力', exact: true }).waitFor();
  await page.getByRole('heading', { name: '云端能力', level: 1, exact: true }).waitFor();
  await page.getByRole('tablist', { name: '云端能力分类' }).waitFor();
  await page.getByRole('button', { name: 'EN', exact: true }).click();
  await page.evaluate(async () => { (await import('/src/services/auth-session.ts')).initializeAuthSession(); });
  const png = await page.evaluate(() => {
    const canvas = document.createElement('canvas'); canvas.width = 600; canvas.height = 360;
    const ctx = canvas.getContext('2d');
    ctx.fillStyle = '#fdfaf3'; ctx.fillRect(0, 0, 600, 360);
    ctx.fillStyle = '#334155'; ctx.font = 'bold 28px serif'; ctx.fillText('Geometry practice', 42, 53);
    ctx.font = '30px serif'; ctx.fillText('a / b', 42, 110); ctx.fillText('x² + y² = z²', 42, 211);
    const source = canvas.toDataURL('image/png');
    canvas.width = 480; canvas.height = 300;
    ctx.fillStyle = '#ffffff'; ctx.fillRect(0, 0, 480, 300);
    ctx.fillStyle = '#111827'; ctx.font = 'bold 26px serif'; ctx.fillText('Geometry practice', 32, 43);
    ctx.font = '23px serif'; ctx.fillText('a / b', 32, 89); ctx.fillText('x² + y² = z²', 32, 176);
    return [source, canvas.toDataURL('image/png')].map(value => value.split(',')[1]);
  });
  imageResult = Buffer.from(png[1], 'base64');
  await page.locator('input[type=file]').setInputFiles({ name: 'sample-document.png', mimeType: 'image/png', buffer: Buffer.from(png[0], 'base64') });
  const run = page.getByTestId('online-ai-run');
  const capability = page.getByTestId('online-ai-capability');
  const query = page.getByRole('button', { name: 'Query task', exact: true });
  const tab = name => page.getByRole('tab', { name, exact: true });
  const waitForRun = () => page.waitForFunction(() => !document.querySelector('[data-testid="online-ai-run"]')?.disabled);

  assert.equal(await capability.locator('option').count(), 4);
  assert.equal(await capability.locator('option[value="picture_translation"]').count(), 0);
  assert.equal(await page.getByRole('tabpanel').getByRole('combobox').count(), 1);
  await capability.selectOption('formula_recognition');
  await waitForRun();
  await run.click();
  await query.waitFor();
  await tab('IDs & receipts').click();
  assert.equal(await capability.locator('option').count(), 10);
  assert.equal(await run.isDisabled(), true, 'a pending general recognition task must lock submissions across tabs');
  await run.dispatchEvent('click');
  await tab('Image processing').click();
  assert.equal(await capability.locator('option').count(), 5);
  assert.equal(await capability.locator('option[value="remove_watermark"]').count(), 0);
  assert.equal(await capability.locator('option[value="hd_enhance"]').count(), 0);
  assert.equal(await capability.locator('option[value="remove_moire"]').count(), 0);
  assert.equal(await run.isDisabled(), true, 'a pending general recognition task must also lock image tasks');
  await run.dispatchEvent('click');
  assert.equal(submissions().length, 1);
  assert.equal(submissions()[0].params.client_request_id.length > 0, true);

  completeFormula = true;
  await tab('General recognition').click();
  if (await query.isVisible() && await query.isEnabled()) await query.click();
  const boxes = page.locator('.ocr-region');
  await boxes.nth(1).waitFor();
  assert.equal(await boxes.count(), 2);
  assert.equal(await boxes.nth(1).getAttribute('x'), '42');
  assert.equal(await boxes.nth(1).getAttribute('y'), '183');
  assert.equal(await boxes.nth(1).evaluate(box => box.ownerSVGElement.getAttribute('viewBox')), '0 0 600 360');
  await boxes.nth(1).click();
  assert.equal(await page.locator('[data-region-index="1"]').getAttribute('aria-pressed'), 'true');
  await page.locator('[data-region-index="0"]').click();
  assert.equal(await boxes.nth(0).getAttribute('aria-pressed'), 'true');
  await page.locator('.katex').first().waitFor();
  await screenshot('online-ai-general-desktop.png');

  await tab('IDs & receipts').click();
  await capability.selectOption('id_card_recognition');
  await run.click();
  await page.getByRole('cell', { name: '0000123456789', exact: true }).waitFor();
  await capability.selectOption('vat_invoice_recognition');
  await run.click();
  await page.getByRole('cell', { name: '00000042', exact: true }).waitFor();
  await page.getByRole('cell', { name: '<img src="/not-a-fixture.png">', exact: true }).waitFor();
  assert.equal(await page.locator('img[src="/not-a-fixture.png"]').count(), 0, 'an OCR value must remain literal text');
  await screenshot('online-ai-documents-desktop.png');

  await tab('Image processing').click();
  await capability.selectOption('exam_enhance');
  assert.match(await capability.locator('option:checked').textContent(), /Unavailable/);
  assert.equal(await run.isDisabled(), true);
  await run.dispatchEvent('click');
  assert.equal(submissions().length, 3, 'a known unauthorized capability must not submit');
  await capability.selectOption('document_denoise');
  await run.click();
  const result = page.getByTestId('online-ai-result-image');
  await result.waitFor();
  await page.waitForFunction(() => document.querySelector('[data-testid="online-ai-result-image"]')?.naturalWidth === 480);
  assert.match(await result.getAttribute('src'), /^blob:/);
  assert.match(await page.locator('details[open] pre').textContent(), /fixture-enhancement/);
  await screenshot('online-ai-image-desktop.png');
  const imageRequest = submissions().at(-1);
  assert.equal(imageRequest.method, 'image.enhance');
  assert.deepEqual(imageRequest.params.source.input_upload_ids, ['fixture-upload']);
  assert.deepEqual(imageRequest.params.pipeline.steps.map(step => step.type), ['document_denoise']);
  assert.equal(submissions().length, 4);
  assert.deepEqual(submissions().filter(({ method }) => method === 'ocr.online_recognize').map(({ params }) => params.capability),
    ['formula_recognition', 'id_card_recognition', 'vat_invoice_recognition']);
  assert.equal(requests.some(request => request.method.includes('workflow')), false);
  assert.deepEqual(uploads, ['Bearer fixture-session'], 'all tabs reuse the same authenticated local upload');
  assert.deepEqual(assetFetches, ['Bearer fixture-session']);

  await page.setViewportSize({ width: 390, height: 844 });
  await screenshot('online-ai-image-mobile.png');
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true, 'mobile document must not overflow the viewport');
  assert.equal(await capability.evaluate(select => {
    const card = select.closest('label')?.parentElement?.getBoundingClientRect();
    return Boolean(card && select.getBoundingClientRect().right <= card.right + 1);
  }), true, 'mobile capability selector must stay inside its card');

  await capability.selectOption('remove_handwriting');
  await run.click();
  await page.getByRole('alert').filter({ hasText: '未找到可用存储路由规则' }).waitFor();
  assert.equal(await result.count(), 0, 'a failed step must not display another capability’s image');
  assert.equal(uploads.length, 1);
  await page.goto(origin + '/image-enhancement');
  await page.evaluate(async () => { (await import('/src/services/auth-session.ts')).initializeAuthSession(); });
  const library = page.locator('.capability-button');
  await library.filter({ hasText: 'Fixture local rotation' }).waitFor();
  await library.filter({ hasText: 'doc_crop_enhance' }).waitFor();
  assert.equal(await library.filter({ hasText: 'remove_moire' }).count(), 0);
  await page.goto(origin + '/connection-auth');
  await page.evaluate(async () => { (await import('/src/services/auth-session.ts')).initializeAuthSession(); });
  await page.getByText('doc_crop_enhance', { exact: true }).waitFor();
  assert.doesNotMatch(await page.locator('main').innerText(), /remove_moire/);
  assert.deepEqual(pageErrors, []);
  console.log(JSON.stringify({ checks: ['sidebar-route-and-localized-title', '4-10-5-tabs', 'legacy-catalog-filter', 'authorization', 'single-pending-task',
    'formula-coordinates-and-selection', 'id-field-value', 'vat-field-value', 'literal-field-text',
    'real-asset-image-and-json', 'no-workflow-commands', 'shared-image-upload', 'mobile-layout', 'storage-route-error',
    'retired-image-capabilities', 'legacy-image-enhancement-library', 'legacy-auth-catalog'],
  submissions: submissions().length, uploads: uploads.length, pageErrors, screenshots }, null, 2));
} finally {
  await browser.close();
}
