import assert from 'node:assert/strict';
import test from 'node:test';
import fs from 'node:fs/promises';
import { transformWithEsbuild } from 'vite';
import { findFullSizeCaptureAsset } from '../src/utils/capture-preview.js';

const asset = (kind, extra = {}) => ({
  assetId: kind, kind, contentType: 'image/jpeg', url: `/assets/${kind}`, downloadUrl: '', path: `${kind}.jpg`, ...extra,
});

test('each thumbnail selects its full-size processing stage', () => {
  for (const stage of ['original', 'page_processed', 'color_processed', 'final']) {
    const thumbnail = asset(`${stage}_thumbnail`);
    const full = asset(stage);
    assert.equal(findFullSizeCaptureAsset([thumbnail, full], thumbnail.kind), full);
    assert.equal(findFullSizeCaptureAsset([thumbnail, full], full.kind), full);
  }
});

test('multi-output thumbnails preserve page identity instead of selecting the first page', () => {
  const left = asset('final_left');
  const right = asset('final_right');
  const assets = [asset('final_thumbnail_left'), asset('final_thumbnail_right'), left, right];
  assert.equal(findFullSizeCaptureAsset(assets, 'final_thumbnail_right'), right);
  assert.equal(findFullSizeCaptureAsset(assets, 'final_thumbnail_left'), left);
});

test('duplicate full-size output kinds select the clicked asset identity', () => {
  const left = asset('final', { assetId: 'enhanced-left', url: '/left.jpg' });
  const right = asset('final', { assetId: 'enhanced-right', url: '/right.jpg' });
  assert.equal(findFullSizeCaptureAsset([left, right], 'final', right.assetId), right);
  assert.equal(findFullSizeCaptureAsset([left, right], 'final', 'missing'), undefined);
});

test('missing full-size outputs never fall back to a thumbnail or a different page', () => {
  assert.equal(findFullSizeCaptureAsset([asset('final_thumbnail_right'), asset('final_left'), asset('original')], 'final_thumbnail_right'), undefined);
  assert.equal(findFullSizeCaptureAsset([asset('original_thumbnail')], 'original_thumbnail'), undefined);
  assert.equal(findFullSizeCaptureAsset([asset('final')], 'unknown_thumbnail'), undefined);
});

test('TIFF final uses only the same page browser-renderable color or page output', () => {
  const full = asset('final_right', { contentType: 'image/tiff', path: 'final_right.tiff' });
  const color = asset('color_processed_right');
  const page = asset('page_processed_right');
  assert.equal(findFullSizeCaptureAsset([full, asset('color_processed_left'), page, color], 'final_thumbnail_right'), color);
  assert.equal(findFullSizeCaptureAsset([full, asset('color_processed_left'), page], 'final_thumbnail_right'), page);
  assert.equal(findFullSizeCaptureAsset([full, asset('color_processed_left')], 'final_thumbnail_right'), undefined);
});

test('missing access URL is skipped while download URLs remain usable', () => {
  const inaccessible = asset('final', { url: '', downloadUrl: '' });
  const download = asset('final', { url: '', downloadUrl: '/download/full.jpg' });
  assert.equal(findFullSizeCaptureAsset([inaccessible, download], 'final_thumbnail'), download);
});

test('image MIME parameters and legacy missing MIME reject known unsupported files', () => {
  const png = asset('final', { contentType: 'image/png; charset=binary' });
  assert.equal(findFullSizeCaptureAsset([png], 'final_thumbnail'), png);
  const legacy = asset('original', { contentType: '' });
  assert.equal(findFullSizeCaptureAsset([legacy], 'original_thumbnail'), legacy);
  for (const path of ['capture.tif', 'capture.tiff', 'capture.pdf', 'capture.ofd']) {
    assert.equal(findFullSizeCaptureAsset([asset('original', { contentType: '', path })], 'original_thumbnail'), undefined);
  }
});

async function loaderHarness() {
  const source = await fs.readFile(new URL('../src/pages/CaptureAcquisitionPage.vue', import.meta.url), 'utf8');
  const start = source.indexOf('function resetFullPreview(): void');
  const end = source.indexOf('\nfunction selectDisplayAssets(', start);
  assert.ok(start >= 0 && end > start, 'page preview functions must be available');
  const compiled = await transformWithEsbuild(source.slice(start, end), 'capture-loader.ts', { loader: 'ts' });
  const state = { rows: [{ id: 'row', assets: [asset('final_left'), asset('final_right')] }], token: 'session', revoked: [], opened: [], requests: [] };
  const response = () => ({ ok: true, headers: { get: () => 'image/jpeg' }, blob: async () => new Blob(['full-size'], { type: 'image/jpeg' }) });
  state.fetch = async (url, options) => { state.requests.push({ url, options }); return response(); };
  const factory = new Function('state', 'findFullSizeCaptureAsset', `
    const captureResults = { get value() { return state.rows; } };
    const authSessionState = { get sessionToken() { return state.token; } };
    const fullPreviewLoading = { value: false }, fullPreviewError = { value: '' };
    let fullPreviewRequest = 0, fullPreviewObjectUrl = '';
    const imageViewerState = { src: '' };
    const closeImageViewer = () => { state.closed = true; };
    const openImageViewer = payload => { imageViewerState.src = payload.src; state.opened.push(payload); };
    let objectId = 0;
    const URL = { createObjectURL: () => 'blob:full-' + (++objectId), revokeObjectURL: url => state.revoked.push(url) };
    const fetch = (...args) => state.fetch(...args);
    const resolveAssetUrl = path => 'http://assets.test' + path;
    const assetAccessPath = item => item.url || item.downloadUrl;
    const t = key => key;
    ${compiled.code}
    return { reset: resetFullPreview, open: openCapturePreviewViewer, loading: fullPreviewLoading, error: fullPreviewError };
  `);
  const loader = factory(state, findFullSizeCaptureAsset);
  const card = (suffix = 'left') => ({ resultId: 'row', thumbnailAssetKind: `final_thumbnail_${suffix}`, filename: suffix, resolution: '2000x1000', status: 'succeeded' });
  return { state, loader, card, response };
}

function deferred() { let resolve; const promise = new Promise(yes => { resolve = yes; }); return { promise, resolve }; }

test('page loader fetches authenticated full-size data and revokes replaced object URLs', async () => {
  const { state, loader, card } = await loaderHarness();
  await loader.open(card());
  assert.equal(state.requests[0].url, 'http://assets.test/assets/final_left');
  assert.equal(state.requests[0].options.headers.Authorization, 'Bearer session');
  assert.equal(state.opened[0].src, 'blob:full-1');
  await loader.open(card('right'));
  assert.deepEqual(state.revoked, ['blob:full-1']);
  assert.equal(state.opened[1].title, 'right');
  loader.reset();
  assert.deepEqual(state.revoked, ['blob:full-1', 'blob:full-2']);
});

test('late first click cannot replace a newer full-size preview', async () => {
  const { state, loader, card, response } = await loaderHarness();
  const pending = deferred();
  state.fetch = url => url.endsWith('_left') ? pending.promise : Promise.resolve(response());
  const old = loader.open(card());
  await loader.open(card('right'));
  pending.resolve(response());
  await old;
  assert.deepEqual(state.opened.map(item => item.title), ['right']);
});

test('clear/auth invalidation and removal prevent late downloads from opening the viewer', async () => {
  for (const invalidate of [h => h.loader.reset(), h => { h.state.token = 'new-session'; }, h => { h.state.rows = []; }]) {
    const harness = await loaderHarness();
    const pending = deferred();
    harness.state.fetch = () => pending.promise;
    const opening = harness.loader.open(harness.card());
    invalidate(harness);
    pending.resolve(harness.response());
    await opening;
    assert.equal(harness.state.opened.length, 0);
  }
});

test('failed or unavailable full-size assets report errors rather than opening the thumbnail', async () => {
  const { state, loader, card } = await loaderHarness();
  state.fetch = async () => ({ ok: false, status: 403, statusText: 'Forbidden' });
  await loader.open(card());
  assert.match(loader.error.value, /403 Forbidden/);
  assert.equal(state.opened.length, 0);
  state.rows[0].assets = [asset('final_thumbnail_left')];
  await loader.open(card());
  assert.match(loader.error.value, /fullPreviewUnavailable/);
  assert.equal(state.opened.length, 0);
});
