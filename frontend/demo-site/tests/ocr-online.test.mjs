import assert from 'node:assert/strict';
import test from 'node:test';
import {
  ONLINE_OCR_CAPABILITIES,
  buildOnlineOcrParams,
  canSubmitOnlineRun,
  createOcrRequestGuard,
  isOnlineTaskTerminal,
  normalizeOcrResult,
  onlineOcrOptionsIdentity,
  resolveOcrAssetUrl,
} from '../src/utils/ocr-online.js';

test('online OCR has exactly the 11 Demo capabilities, with explicit input and idempotency', () => {
  assert.equal(ONLINE_OCR_CAPABILITIES.length, 11);
  assert.ok(!ONLINE_OCR_CAPABILITIES.includes('generate_id_photo'));
  assert.deepEqual(buildOnlineOcrParams('upload-1', 'text_extract', '{}', 'request-1'), {
    input_upload_id: 'upload-1', capability: 'text_extract', options: {}, client_request_id: 'request-1',
  });
  assert.throws(() => buildOnlineOcrParams('upload-1', 'generate_id_photo', '{}', 'request-1'));
  assert.throws(() => buildOnlineOcrParams('upload-1', 'picture_translation', '{}', 'request-1'), /Invalid online OCR capability/);
  for (const options of ['[]', 'null', '{', '{"provider":"vendor"}']) {
    assert.throws(() => buildOnlineOcrParams('upload-1', 'text_extract', options, 'request-1'));
  }
});

test('local rectangles and standardized cloud polygons share real image coordinates', () => {
  const local = normalizeOcrResult({ width: 600, height: 400, blocks: [
    { text: 'local', x: 12, y: 30, width: 100, height: 20, confidence: 0.9 },
  ] });
  assert.deepEqual(local.blocks[0].rect, { x: 12, y: 30, width: 100, height: 20 });
  assert.equal(local.width, 600);
  const cloud = normalizeOcrResult({ payload: { fullText: 'cloud', blocks: [
    { text: 'cloud', polygon: [[10, 12], [80, 8], [84, 30], [14, 34]] },
  ] } }, { width: 600, height: 400 });
  assert.deepEqual(cloud.blocks[0].points[0], { x: 10, y: 12 });
  assert.deepEqual(cloud.blocks[0].rect, { x: 10, y: 8, width: 74, height: 26 });
  assert.equal(cloud.fullText, 'cloud');
});

test('missing and invalid coordinates stay text-only instead of inventing origin boxes', () => {
  const result = normalizeOcrResult({ blocks: [
    { text: 'text only' }, { text: 'invalid', region: { left: 1, top: 2, width: 0, height: 4 } },
    { text: 'not finite', x: Number.NaN, y: 0, width: 10, height: 10 },
  ] }, { width: 400, height: 300 });
  assert.ok(result.blocks.every((block) => block.rect === null));
  assert.equal(result.fullText, 'text only\ninvalid\nnot finite');
  assert.equal(normalizeOcrResult({ fullText: 'no blocks' }).blocks.length, 0);
});

test('request generations reject late replies on image, mode, capability, auth and cancellation changes', () => {
  const guard = createOcrRequestGuard();
  const local = guard.begin('image-1|local|session-1');
  assert.equal(guard.isCurrent(local, 'image-1|local|session-1'), true);
  assert.equal(guard.isCurrent(local, 'image-2|local|session-1'), false);
  const online = guard.begin('image-1|online|formula|session-1');
  assert.equal(guard.isCurrent(local, 'image-1|local|session-1'), false);
  guard.invalidate();
  assert.equal(guard.isCurrent(online, 'image-1|online|formula|session-1'), false);
});

test('business completion is terminal even while point settlement is reserved', () => {
  assert.equal(isOnlineTaskTerminal({ status: 'completed', cloud_status: 'SUCCESS', point_status: 'RESERVED' }), true);
  assert.equal(isOnlineTaskTerminal({ status: 'running' }), false);
});

test('a submitted nonterminal task cannot be submitted again, including after changing away and back', () => {
  const runs = new Map();
  const identity = 'image-1|online|text_extract|session-1';
  assert.equal(canSubmitOnlineRun(runs.get(identity)), true);
  runs.set(identity, { submitting: true, task: null });
  assert.equal(canSubmitOnlineRun(runs.get(identity)), false);
  runs.set(identity, { submitting: false, task: { task_id: 'existing', status: 'running' } });
  assert.equal(canSubmitOnlineRun(runs.get('another-image')), true);
  assert.equal(canSubmitOnlineRun(runs.get(identity)), false);
  runs.get(identity).task.status = 'completed';
  assert.equal(canSubmitOnlineRun(runs.get(identity)), true);
});

test('equivalent option formatting and key order cannot bypass the running-task guard', () => {
  assert.equal(onlineOcrOptionsIdentity('{ "returnLineBoxes": true, "mergeTables": false }'), onlineOcrOptionsIdentity('{"mergeTables":false,"returnLineBoxes":true}'));
  assert.notEqual(onlineOcrOptionsIdentity('{"items":[1,2]}'), onlineOcrOptionsIdentity('{"items":[2,1]}'));
});

test('only local SDK asset URLs receive the SDK bearer credential', () => {
  const base = 'http://127.0.0.1:17082';
  assert.equal(resolveOcrAssetUrl('/api/assets/task/image', base), `${base}/api/assets/task/image`);
  assert.equal(resolveOcrAssetUrl(`${base}/api/assets/a?download=1`, base), `${base}/api/assets/a?download=1`);
  for (const url of ['https://foreign.example/image', '//foreign.example/image', 'javascript:alert(1)', 'data:image/png;base64,AA', 'http://user:pass@127.0.0.1:17082/image']) {
    assert.equal(resolveOcrAssetUrl(url, base), '');
  }
});
