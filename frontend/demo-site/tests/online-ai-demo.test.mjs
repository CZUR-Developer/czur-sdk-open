import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { ONLINE_AI_GROUPS, buildOnlineAiCommand, onlineAiAvailability, onlineAiTaskMethods } from '../src/utils/online-ai-demo.js';

test('three categories match the requested capabilities and SDK catalog', () => {
  assert.deepEqual(Object.keys(ONLINE_AI_GROUPS), ['general', 'documents', 'images']);
  assert.deepEqual(Object.values(ONLINE_AI_GROUPS).map(items => items.length), [4, 10, 5]);
  const all = Object.values(ONLINE_AI_GROUPS).flat();
  assert.equal(new Set(all).size, 19);
  for (const retired of ['remove_watermark', 'hd_enhance', 'remove_moire']) assert.ok(!all.includes(retired));
  assert.ok(!all.includes('document_parse') && !all.includes('generate_id_photo'));
  const header = readFileSync(new URL('../../../interfaces/sdk_online_ai_types.h', import.meta.url), 'utf8');
  for (const capability of all) assert.ok(header.includes('{"' + capability + '"'), capability);
});

test('image capabilities run a single online step without creating or loading a workflow', () => {
  const request = buildOnlineAiCommand('exam_enhance', 'upload-1', 'test-1');
  assert.equal(request.method, 'image.enhance');
  assert.deepEqual(request.params.source.input_upload_ids, ['upload-1']);
  assert.deepEqual(request.params.pipeline.steps, [{ type: 'exam_enhance', enabled: true, on_error: 'fail', params: {} }]);
  assert.equal(request.params.pipeline.target.type, 'images');
  assert.equal(onlineAiTaskMethods('exam_enhance').get, 'image.enhance_get');
});

test('both structured tabs use explicit online OCR and preserve business options', () => {
  const request = buildOnlineAiCommand('driver_license_recognition', 'upload-1', 'test-1');
  assert.deepEqual(request, { method: 'ocr.online_recognize', params: {
    capability: 'driver_license_recognition', input_upload_id: 'upload-1', options: { unified: true },
    client_request_id: 'test-1',
  } });
  assert.equal(buildOnlineAiCommand('formula_recognition', 'upload-2', 'test-2').method, 'ocr.online_recognize');
  assert.equal(buildOnlineAiCommand('vat_invoice_recognition', 'upload-2', 'test-2').method, 'ocr.online_recognize');
  assert.equal(onlineAiTaskMethods('vat_invoice_recognition').cancel, 'ocr.online_cancel');
  assert.throws(() => buildOnlineAiCommand('generate_id_photo', 'upload-3', 'test-3'));
});

test('catalog only enables authorized cloud entries and never treats a same-name local step as online', () => {
  const catalog = onlineAiAvailability({ capabilities: [
    { capability: 'picture_translation', resultKind: 'STRUCTURED', pointCost: 1 },
    { capability: 'text_extract', resultKind: 'STRUCTURED', pointCost: 2, maxInputBytes: 42 },
  ] }, {
    providers: [{ capabilities: [{ type: 'exam_enhance', runtime: 'local', available: true },
      { type: 'document_denoise', runtime: 'online', available: false, unavailable_reason: 'disabled' },
      { type: 'doc_repair', runtime: 'online', available: true },
      { type: 'remove_moire', runtime: 'online', available: true }] }],
  });
  assert.equal(catalog.has('picture_translation'), false);
  assert.equal(catalog.has('remove_moire'), false);
  assert.throws(() => buildOnlineAiCommand('remove_moire', 'upload-1', 'test-1'), /Invalid online AI capability/);
  assert.throws(() => buildOnlineAiCommand('picture_translation', 'upload-1', 'test-1'), /Invalid online AI capability/);
  assert.deepEqual(catalog.get('text_extract'), { available: true, pointCost: 2, maxInputBytes: 42 });
  assert.equal(catalog.has('exam_enhance'), false);
  assert.deepEqual(catalog.get('document_denoise'), { available: false, reason: 'disabled' });
  assert.equal(catalog.get('doc_repair').available, true);
});
