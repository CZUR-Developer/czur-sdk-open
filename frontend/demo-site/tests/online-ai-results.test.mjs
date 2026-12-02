import assert from 'node:assert/strict';
import test from 'node:test';
import { onlineAiCoordinateResult, onlineAiDocumentFields } from '../src/utils/online-ai-results.js';

const region = { left: 24, top: 18, width: 220, height: 50 };
const rect = { x: 24, y: 18, width: 220, height: 50 };

test('online text and handwriting respect service polygons in the source-image pixel space', () => {
  const polygon = [{ x: 5, y: 7 }, { x: 21, y: 8 }, { x: 22, y: 14 }, { x: 5, y: 13 }];
  const result = onlineAiCoordinateResult({ payload: { blocks: [
    { text: '机器印刷', region, polygon, confidence: 0.98 },
    { text: '手写补充', region },
  ] } }, { width: 1000, height: 800 });
  assert.equal(result.width, 1000);
  assert.equal(result.height, 800);
  assert.deepEqual(result.blocks[0].points, polygon);
  assert.deepEqual(result.blocks[0].rect, { x: 5, y: 7, width: 17, height: 7 });
  assert.deepEqual(result.blocks[1].rect, rect);
});

test('question stems and returned section content map to real regions', () => {
  const result = onlineAiCoordinateResult({
    questions: [{ stem: '求函数最小值', region, options: [{ label: 'A', text: '0' }] }],
    sections: [{ blocks: [{ text: 'overlapping duplicate', region }] }],
  });
  assert.deepEqual(result.blocks.map((block) => [block.text, block.rect]), [['求函数最小值', rect]]);
  const fallback = onlineAiCoordinateResult({
    questions: [{ stem: '题干无坐标' }],
    sections: [{ blocks: [{ latex: 'x^2', region }] }],
  });
  assert.deepEqual(fallback.blocks.map((block) => [block.text, block.rect]), [
    ['题干无坐标', null], ['x^2', rect],
  ]);
});

test('formula table references and malformed geometry do not invent coordinates', () => {
  const result = onlineAiCoordinateResult({ formulas: [
    { latex: '\\frac{1}{2}', region },
    { latex: 'x=1', tableCell: { tableIndex: 0, rowIndex: 1, columnIndex: 2 } },
    { text: 'x', region: { top: 5, width: 10, height: 12 } },
  ] });
  assert.deepEqual(result.blocks.map((block) => [block.text, block.rect]), [
    ['\\frac{1}{2}', rect], ['x=1', null], ['x', null],
  ]);
});

test('image translation keeps source and translation together and shows real word regions only as fallback', () => {
  const result = onlineAiCoordinateResult({ paragraphs: [
    { sourceText: 'Sample', translatedText: '样本', region, words: [{ text: 'Sample', region }] },
    { sourceText: 'Fine print', translatedText: '细则', words: [{ text: 'Fine', region }, { text: 'print' }] },
  ] });
  assert.deepEqual(result.blocks.map((block) => [block.text, block.translatedText, block.rect]), [
    ['Sample', '样本', rect], ['Fine print', '细则', null], ['Fine', '', rect],
  ]);
});

test('document results handle both ID card named fields and receipt field arrays as literal values', () => {
  assert.deepEqual(onlineAiDocumentFields({
    documentType: 'ID_CARD', side: 'FRONT',
    name: { name: '姓名', value: '<张三>', region },
    idNumber: { value: '00000123' },
    recognizedImage: { objectId: '123', url: 'https://example.test/' },
    unmappedFields: [{ name: '备注', value: 0 }],
  }), [
    { label: '姓名', value: '<张三>' }, { label: 'idNumber', value: '00000123' }, { label: '备注', value: '0' },
  ]);
  assert.deepEqual(onlineAiDocumentFields({ payload: {
    documentType: 'VAT_INVOICE',
    fields: [{ name: '明细', value: [{ description: '<img src=x>', ok: false }] }, { key: 'tax', value: false }],
  } }), [{ label: '明细', value: '[{"description":"<img src=x>","ok":false}]' }, { label: 'tax', value: 'false' }]);
});

test('medical report text fallback uses original text, not invented field names', () => {
  assert.deepEqual(onlineAiDocumentFields({ blocks: [{ text: '样本编号 A01' }, { text: '血红蛋白 13.2' }] }), [
    { label: '', value: '样本编号 A01' }, { label: '', value: '血红蛋白 13.2' },
  ]);
  assert.deepEqual(onlineAiDocumentFields({ fullText: '文本报告' }), [{ label: '', value: '文本报告' }]);
  assert.deepEqual(onlineAiDocumentFields({ documentType: 'REPORT', fields: [null] }), []);
});
