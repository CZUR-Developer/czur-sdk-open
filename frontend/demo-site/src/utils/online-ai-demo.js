import { defaultOnlineOcrOptions } from './ocr-online.js';

export const ONLINE_AI_GROUPS = Object.freeze({
  general: Object.freeze(['text_extract', 'handwriting_recognition', 'question_recognition', 'formula_recognition', 'picture_translation']),
  documents: Object.freeze(['id_card_recognition', 'social_security_card_recognition', 'hk_macau_travel_permit_recognition',
    'degree_certificate_recognition', 'vehicle_license_recognition', 'driver_license_recognition', 'medical_report_recognition',
    'pharmaceutical_inspection_report_recognition', 'overseas_receipt_recognition', 'vat_invoice_recognition']),
  images: Object.freeze(['doc_crop_enhance', 'remove_handwriting', 'doc_repair', 'remove_moire', 'remove_watermark',
    'hd_enhance', 'document_denoise', 'exam_enhance']),
});

export function onlineAiAvailability(ocrData, imageData) {
  const catalog = new Map();
  for (const capability of ocrData?.capabilities ?? []) {
    if (capability?.resultKind !== 'STRUCTURED' || ![...ONLINE_AI_GROUPS.general, ...ONLINE_AI_GROUPS.documents].includes(capability.capability)) continue;
    catalog.set(capability.capability, { available: true, pointCost: capability.pointCost, maxInputBytes: capability.maxInputBytes });
  }
  for (const provider of imageData?.providers ?? []) {
    for (const capability of provider.capabilities ?? []) {
      if (capability?.runtime !== 'online' || !ONLINE_AI_GROUPS.images.includes(capability.type)) continue;
      const prior = catalog.get(capability.type);
      if (prior?.available && capability.available !== true) continue;
      catalog.set(capability.type, capability.available === true ? { available: true } : {
        available: false, reason: capability.unavailable_reason,
      });
    }
  }
  return catalog;
}

export function onlineAiTaskMethods(capability) {
  return ONLINE_AI_GROUPS.images.includes(capability)
    ? { get: 'image.enhance_get', cancel: 'image.enhance_cancel' }
    : { get: 'ocr.online_get', cancel: 'ocr.online_cancel' };
}

export function buildOnlineAiCommand(capability, uploadId, requestId, targetLanguage = 'zh') {
  if (!uploadId || !Object.values(ONLINE_AI_GROUPS).some(items => items.includes(capability))) {
    throw new Error('Invalid online AI capability or input image');
  }
  if (ONLINE_AI_GROUPS.images.includes(capability)) {
    return {
      method: 'image.enhance',
      params: {
        source: { type: 'image', input_upload_ids: [uploadId] },
        pipeline: {
          version: 'image.enhance.pipeline.v1',
          steps: [{ type: capability, enabled: true, on_error: 'fail', params: {} }],
          target: { type: 'images', format: 'png' },
        },
      },
    };
  }
  if (!requestId) throw new Error('An online OCR request ID is required');
  const options = defaultOnlineOcrOptions(capability);
  if (capability === 'picture_translation') options.targetLanguage = targetLanguage;
  return { method: 'ocr.online_recognize', params: {
    input_upload_id: uploadId, capability, options, client_request_id: requestId,
  } };
}
