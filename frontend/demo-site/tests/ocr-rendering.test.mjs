import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import test from 'node:test';
import { renderOcrFormula, renderOcrMarkdown } from '../src/utils/ocr-markdown.js';

test('recognized Markdown cannot inject HTML, unsafe links or remote images', () => {
  const html = renderOcrMarkdown('<script>alert(1)</script>\n\n[bad](javascript:alert%281%29) ![remote](https://foreign.example/pixel.png)');
  assert.ok(!html.includes('<script>'));
  assert.ok(!html.includes('href="javascript:'));
  assert.ok(!html.includes('<img'));
  const link = renderOcrMarkdown('[docs](https://open.czur.com/docs/)');
  assert.match(link, /rel="noopener noreferrer"/);
  assert.match(link, /target="_blank"/);
});

test('formulas render with the existing KaTeX renderer without trusting HTML commands', () => {
  assert.match(renderOcrFormula('\\frac{1}{2}'), /class="katex"/);
  assert.ok(!renderOcrFormula('\\href{javascript:alert(1)}{x}').includes('href="javascript:'));
});

test('new OCR labels have matching English/Chinese keys and placeholders', async () => {
  const source = await fs.readFile(new URL('../src/i18n/messages.ts', import.meta.url), 'utf8');
  const importable = source.replace("'./online-ai.js'", JSON.stringify(new URL('../src/i18n/online-ai.js', import.meta.url).href));
  const { messages } = await import(`data:text/javascript;base64,${Buffer.from(importable).toString('base64')}`);
  const flatten = (value, prefix = '') => Object.entries(value).flatMap(([key, item]) => typeof item === 'string'
    ? [[`${prefix}${key}`, item]] : flatten(item, `${prefix}${key}.`));
  const english = new Map(flatten({ ocr: messages.en.pages.ocrRecognition, onlineAi: messages.en.pages.onlineAi }));
  const chinese = new Map(flatten({ ocr: messages['zh-CN'].pages.ocrRecognition, onlineAi: messages['zh-CN'].pages.onlineAi }));
  assert.deepEqual([...english.keys()].sort(), [...chinese.keys()].sort());
  for (const [key, value] of english) {
    const placeholders = (text) => [...text.matchAll(/\{(\w+)\}/g)].map((match) => match[1]).sort();
    assert.deepEqual(placeholders(value), placeholders(chinese.get(key)), key);
  }
});
