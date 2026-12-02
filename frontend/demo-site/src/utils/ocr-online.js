// This is the SDK's supported set, not a claim that the current Key is allowed
// to use every capability. The online capability response supplies that subset.
export const ONLINE_OCR_CAPABILITIES = Object.freeze([
  'text_extract', 'handwriting_recognition', 'picture_translation',
  'formula_recognition', 'question_recognition', 'document_parse',
  'id_card_recognition', 'social_security_card_recognition',
  'hk_macau_travel_permit_recognition', 'degree_certificate_recognition',
  'vehicle_license_recognition', 'driver_license_recognition',
]);

export function defaultOnlineOcrOptions(capability) {
  if (capability === 'picture_translation') return { sourceLanguage: 'auto', targetLanguage: 'zh' };
  if (capability === 'vehicle_license_recognition' || capability === 'driver_license_recognition') return { unified: true };
  if (capability === 'document_parse') return {
    analyzeCharts: false, mergeTables: false, relevelTitles: false,
    recognizeSeals: false, returnLineBoxes: true,
  };
  return {};
}

export function buildOnlineOcrParams(inputUploadId, capability, optionsText, clientRequestId) {
  if (!ONLINE_OCR_CAPABILITIES.includes(capability) || !inputUploadId || !clientRequestId) {
    throw new Error('Invalid online OCR capability, input or request ID');
  }
  const options = JSON.parse(optionsText);
  if (!isRecord(options) || ['provider', 'providerType', 'providerRaw'].some((key) => key in options)) {
    throw new Error('Online OCR options must be a business-parameter JSON object');
  }
  return { input_upload_id: inputUploadId, capability, options, client_request_id: clientRequestId };
}

export function createOcrRequestGuard() {
  let generation = 0;
  return {
    begin(identity) { return { generation: ++generation, identity }; },
    invalidate() { generation += 1; },
    isCurrent(ticket, identity) { return ticket.generation === generation && ticket.identity === identity; },
  };
}

export function isOnlineTaskTerminal(task) {
  return ['completed', 'failed', 'cancelled'].includes(task?.status);
}

export function canSubmitOnlineRun(run) {
  return !run || (!run.submitting && (!run.task || isOnlineTaskTerminal(run.task)));
}

// Formatting or reordering a parameter object does not make it a different
// chargeable operation. Arrays retain order because their meaning may depend on it.
export function onlineOcrOptionsIdentity(text) {
  try { return JSON.stringify(sortObject(JSON.parse(text))); }
  catch { return `invalid:${text}`; }
}

function sortObject(value) {
  if (Array.isArray(value)) return value.map(sortObject);
  if (!isRecord(value)) return value;
  return Object.fromEntries(Object.keys(value).sort().map((key) => [key, sortObject(value[key])]));
}

export function normalizeOcrResult(value, sourceSize = {}) {
  const outer = isRecord(value) ? value : {};
  const payload = isRecord(outer.payload) ? outer.payload : outer;
  const width = positive(payload.width) || positive(sourceSize.width);
  const height = positive(payload.height) || positive(sourceSize.height);
  const blocks = (Array.isArray(payload.blocks) ? payload.blocks : []).filter(isRecord).map((block) => {
    const points = parsePolygon(block.polygon);
    const region = isRecord(block.region) ? block.region : block;
    const rect = points.length >= 3 ? polygonBounds(points) : readRect(region);
    return {
      text: typeof block.text === 'string' ? block.text : '',
      confidence: finite(block.confidence), rect, points: rect ? points : [],
    };
  });
  return {
    payload, width, height, blocks,
    fullText: typeof payload.fullText === 'string' ? payload.fullText : blocks.map((block) => block.text).filter(Boolean).join('\n'),
  };
}

export function resolveOcrAssetUrl(value, assetBaseUrl) {
  if (typeof value !== 'string' || !value || value.startsWith('//')) return '';
  try {
    const base = new URL(assetBaseUrl);
    const url = new URL(value, base);
    return ['http:', 'https:'].includes(url.protocol) && url.origin === base.origin && !url.username && !url.password
      ? url.href : '';
  } catch { return ''; }
}

function isRecord(value) { return value !== null && typeof value === 'object' && !Array.isArray(value); }
function finite(value) { return typeof value === 'number' && Number.isFinite(value) ? value : null; }
function positive(value) { return finite(value) !== null && value > 0 ? value : 0; }
function readRect(region) {
  const x = finite(region.left ?? region.x);
  const y = finite(region.top ?? region.y);
  const width = positive(region.width);
  const height = positive(region.height);
  return x !== null && y !== null && x >= 0 && y >= 0 && width && height ? { x, y, width, height } : null;
}
function parsePolygon(value) {
  if (!Array.isArray(value)) return [];
  const points = value.map((point) => Array.isArray(point) ? { x: point[0], y: point[1] } : point);
  return points.length >= 3 && points.every((point) => isRecord(point) && finite(point.x) !== null && finite(point.y) !== null && point.x >= 0 && point.y >= 0) ? points : [];
}
function polygonBounds(points) {
  const x = Math.min(...points.map((point) => point.x));
  const y = Math.min(...points.map((point) => point.y));
  const width = Math.max(...points.map((point) => point.x)) - x;
  const height = Math.max(...points.map((point) => point.y)) - y;
  return width > 0 && height > 0 ? { x, y, width, height } : null;
}
