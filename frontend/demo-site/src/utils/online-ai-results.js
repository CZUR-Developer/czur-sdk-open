import { normalizeOcrResult } from './ocr-online.js';

const record = (value) => value !== null && typeof value === 'object' && !Array.isArray(value);
const records = (value) => Array.isArray(value) ? value.filter(record) : [];
const text = (...values) => values.find((value) => typeof value === 'string' && value.trim() !== '') || '';

export function onlineAiPayload(value) {
  if (!record(value)) return {};
  return record(value.payload) ? value.payload : value;
}

function contentBlock(item) {
  return {
    ...item,
    text: text(item.stem, item.latex, item.text, item.content),
  };
}

// Only use geometry actually returned by the service. In particular, a
// formula's tableCell reference is not a region. Existing OCR normalization
// handles both service rectangles and true polygon coordinates.
export function onlineAiCoordinateResult(value, sourceSize) {
  const payload = onlineAiPayload(value);
  const textBlocks = records(payload.blocks).map(contentBlock);
  const formulas = records(payload.formulas).map(contentBlock);
  const questions = records(payload.questions).map(contentBlock);
  const paragraphs = records(payload.paragraphs);
  const sections = records(payload.sections);
  const translations = paragraphs.flatMap((paragraph) => {
    const original = text(paragraph.sourceText);
    const translated = text(paragraph.translatedText);
    const entry = { ...paragraph, text: original || translated, translatedText: original && translated !== original ? translated : '' };
    // Prefer the paragraph rectangle over overlapping word rectangles. If the
    // provider returned only word regions, keep the full translation as a
    // text-only row and allow selecting those actual word regions separately.
    if (normalizeOcrResult({ blocks: [entry] }).blocks[0]?.rect) return [entry];
    return [entry, ...records(paragraph.words).map(contentBlock).filter((word) =>
      normalizeOcrResult({ blocks: [word] }).blocks[0]?.rect)];
  });
  const primary = textBlocks.length ? textBlocks : translations.length ? translations : formulas.length ? formulas : questions;
  const hasPrimaryRegion = normalizeOcrResult({ blocks: primary }).blocks.some((block) => block.rect);
  const sectionBlocks = !hasPrimaryRegion ? sections.flatMap((section) => {
    const items = records(section.blocks).map(contentBlock);
    return items.length ? items : [contentBlock(section)];
  }) : [];
  const items = [...primary, ...sectionBlocks].filter((item) => item.text);
  const normalized = normalizeOcrResult({ ...payload, blocks: items }, sourceSize);
  return {
    ...normalized,
    payload,
    blocks: normalized.blocks.map((block, index) => ({
      ...block,
      translatedText: text(items[index].translatedText),
    })),
  };
}

function displayValue(value) {
  if (value === null || value === undefined) return '';
  return typeof value === 'object' ? JSON.stringify(value) : String(value);
}

export function onlineAiDocumentFields(value) {
  const payload = onlineAiPayload(value);
  const fields = [
    // ID-card DTO names its semantic fields at the top level instead of
    // using fields[]. Artifacts, document metadata and OCR polygons do not
    // contain a value field, so they are not mistaken for extracted fields.
    ...Object.entries(payload).filter(([, field]) => record(field) && Object.hasOwn(field, 'value'))
      .map(([key, field]) => ({ label: text(field.label, field.name, field.key, key), value: displayValue(field.value) })),
    ...[...records(payload.fields), ...records(payload.unmappedFields)]
      .filter((field) => Object.hasOwn(field, 'value'))
      .map((field) => ({ label: text(field.label, field.name, field.key), value: displayValue(field.value) })),
  ];
  if (fields.length) return fields;

  // Medical-report recognition currently returns a flat text-recognition
  // payload, rather than clinical key/value data. Number the literal rows
  // instead of deriving diagnosis or inventing provider field names.
  const blocks = records(payload.blocks).map((block) => text(block.text)).filter(Boolean);
  const fullText = text(payload.fullText, payload.sourceFullText);
  return (blocks.length ? blocks : fullText ? [fullText] : []).map((line) => ({ label: '', value: line }));
}
