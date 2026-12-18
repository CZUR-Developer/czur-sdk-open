import assert from 'node:assert/strict';
import test from 'node:test';
import fs from 'node:fs/promises';
import { transformWithEsbuild } from 'vite';

import { selectCaptureViewerAsset } from '../src/utils/capture-preview.js';

function asset(kind, overrides = {}) {
  return {
    assetId: `asset-${kind}`,
    kind,
    contentType: 'image/jpeg',
    url: `/api/assets/task/${kind}`,
    downloadUrl: '',
    ...overrides,
  };
}

for (const stage of ['original', 'page_processed', 'color_processed', 'final']) {
  test(`${stage} thumbnail opens its full-size image`, () => {
    const thumbnail = asset(`${stage}_thumbnail`);
    const full = asset(stage);
    assert.equal(selectCaptureViewerAsset([thumbnail, asset('unrelated'), full], thumbnail.assetId), full);
  });
}

test('split pages keep their page suffix even when assets are in a different order', () => {
  const left = asset('final_left');
  const right = asset('final_right');
  const thumbnails = [asset('final_thumbnail_right'), asset('final_thumbnail_left')];
  const assets = [left, right, ...thumbnails];
  assert.equal(selectCaptureViewerAsset(assets, thumbnails[0].assetId), right);
  assert.equal(selectCaptureViewerAsset(assets, thumbnails[1].assetId), left);
});

test('TIFF uses the full-size color result from the same page', () => {
  const thumbnail = asset('final_thumbnail_page-2');
  const color = asset('color_processed_page-2');
  const assets = [
    thumbnail,
    asset('final_page-2', { contentType: 'image/tiff' }),
    asset('color_processed_page-1'),
    asset('original'),
    color,
  ];
  assert.equal(selectCaptureViewerAsset(assets, thumbnail.assetId), color);
});

test('TIFF can use the same-page page-processed image if no color image is accessible', () => {
  const thumbnail = asset('final_thumbnail_right');
  const page = asset('page_processed_right', { url: '', downloadUrl: '/download/right' });
  assert.equal(selectCaptureViewerAsset([
    thumbnail,
    asset('final_right', { contentType: 'image/tiff' }),
    asset('color_processed_right', { url: '' }),
    page,
  ], thumbnail.assetId), page);
});

test('missing full-size image never falls back to a thumbnail or another page', () => {
  const thumbnail = asset('final_thumbnail_right');
  assert.equal(selectCaptureViewerAsset([
    thumbnail,
    asset('final_left'),
    asset('original'),
    asset('page_processed_left'),
  ], thumbnail.assetId), undefined);
  assert.equal(selectCaptureViewerAsset([], thumbnail.assetId), undefined);
});

test('non-thumbnail assets are selected by ID, including multiple enhanced final images', () => {
  const first = asset('final', { assetId: 'asset-enhanced-final-1' });
  const second = asset('final', { assetId: 'asset-enhanced-final-2', contentType: 'image/png; charset=binary' });
  assert.equal(selectCaptureViewerAsset([first, second], second.assetId), second);
});

test('a page ID containing thumbnail is not treated as a thumbnail stage', () => {
  const full = asset('color_processed_page_thumbnail_1');
  assert.equal(selectCaptureViewerAsset([full], full.assetId), full);
});

test('legacy assets without a MIME type reject known unsupported file types', () => {
  const thumbnail = asset('original_thumbnail');
  const original = asset('original', { contentType: '', path: 'capture.jpg' });
  assert.equal(selectCaptureViewerAsset([thumbnail, original], thumbnail.assetId), original);
  for (const path of ['capture.tif', 'capture.tiff', 'capture.pdf', 'capture.ofd']) {
    assert.equal(selectCaptureViewerAsset([thumbnail, { ...original, path }], thumbnail.assetId), undefined);
  }
});

async function loaderHarness() {
  const source = await fs.readFile(new URL('../src/pages/CaptureAcquisitionPage.vue', import.meta.url), 'utf8');
  const start = source.indexOf('async function openCapturePreviewViewer(');
  const end = source.indexOf('\nfunction selectDisplayAssets(', start);
  assert.ok(start >= 0 && end > start, 'page preview functions must be available');
  const compiled = await transformWithEsbuild(source.slice(start, end), 'capture-loader.ts', { loader: 'ts' });
  const state = { rows: [{ id: 'row', assets: [asset('final_thumbnail_left'), asset('final_thumbnail_right'), asset('final_left'), asset('final_right')] }], token: 'session', revoked: [], opened: [], requests: [] };
  const response = () => ({ ok: true, headers: { get: () => 'image/jpeg' }, blob: async () => new Blob(['full-size'], { type: 'image/jpeg' }) });
  state.fetch = async (url, options) => { state.requests.push({ url, options }); return response(); };
  const factory = new Function('state', 'selectCaptureViewerAsset', `
    const captureResults = { get value() { return state.rows; } };
    const authSessionState = { get sessionToken() { return state.token; } };
    const captureViewer = { loadingCardId: '', errorCardId: '', error: '' };
    let captureViewerRequest = null, captureViewerObjectUrl = '';
    const imageViewerState = { src: '' };
    const closeImageViewer = () => { state.closed = true; };
    const openImageViewer = payload => { imageViewerState.src = payload.src; state.opened.push(payload); };
    let objectId = 0;
    const URL = { createObjectURL: () => 'blob:full-' + (++objectId), revokeObjectURL: url => state.revoked.push(url) };
    const fetch = (...args) => state.fetch(...args);
    const resolveAssetUrl = path => 'http://assets.test' + path;
    const assetAccessPath = item => item.url || item.downloadUrl;
    const t = (key, params) => params ? key + ": " + params.error : key;
    ${compiled.code}
    return { reset: resetCaptureViewer, open: openCapturePreviewViewer, viewer: captureViewer };
  `);
  const loader = factory(state, selectCaptureViewerAsset);
  const card = (suffix = 'left') => ({ id: suffix, resultId: 'row', assetId: `asset-final_thumbnail_${suffix}`, filename: suffix, resolution: '2000x1000', status: 'succeeded' });
  return { state, loader, card, response };
}

function deferred() { let resolve; const promise = new Promise(yes => { resolve = yes; }); return { promise, resolve }; }

test('page loader fetches authenticated full-size data and revokes replaced object URLs', async () => {
  const { state, loader, card } = await loaderHarness();
  await loader.open(card());
  assert.equal(state.requests[0].url, 'http://assets.test/api/assets/task/final_left');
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
  let firstSignal;
  state.fetch = (url, options) => {
    if (url.endsWith('_left')) {
      firstSignal = options.signal;
      return pending.promise;
    }
    return Promise.resolve(response());
  };
  const old = loader.open(card());
  assert.equal(loader.viewer.loadingCardId, 'left');
  await loader.open(card('right'));
  assert.equal(firstSignal.aborted, true);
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
  assert.match(loader.viewer.error, /403 Forbidden/);
  assert.equal(state.opened.length, 0);
  state.rows[0].assets = [asset('final_thumbnail_left')];
  await loader.open(card());
  assert.match(loader.viewer.error, /fullImageUnavailable/);
  assert.equal(state.opened.length, 0);
});
