<template>
  <div class="space-y-6">
    <SectionPanel :title="t('pages.ocrRecognition.title')" :description="t('pages.ocrRecognition.subtitle')">
      <div class="grid gap-5 xl:grid-cols-[minmax(0,1.2fr)_minmax(340px,0.8fr)]">
        <div class="space-y-4">
          <div class="rounded-2xl border border-slate-200 bg-white/80 p-4 shadow-sm">
            <div class="flex flex-wrap items-center justify-between gap-3">
              <div>
                <p class="text-sm font-semibold text-slate-900">{{ t('pages.ocrRecognition.inputImage') }}</p>
                <p class="mt-1 text-xs text-slate-500">{{ selectedFileSummary }}</p>
              </div>
              <label class="primary-button">
                {{ t('pages.ocrRecognition.chooseImages') }}
                <input type="file" accept="image/*" multiple class="sr-only" @change="handleFileChange" />
              </label>
            </div>
          </div>

          <article class="preview-card">
            <div class="preview-header">
              <span>{{ t('pages.ocrRecognition.preview') }}</span>
              <StatusPill :label="inputPreviewUrl ? t('pages.ocrRecognition.localReady') : t('status.idle')" :tone="inputPreviewUrl ? 'success' : 'neutral'" />
            </div>
            <div class="preview-surface">
              <OcrCoordinateImage v-if="inputPreviewUrl" class="max-h-[320px]"
                :src="inputPreviewUrl" :width="recognition.width" :height="recognition.height"
                :blocks="recognition.blocks" :selected-index="selectedBlockIndex" :show-boxes="showBoxes"
                :label="t('pages.ocrRecognition.coordinateMap')" @load="handlePreviewLoad" @select="selectBlock" />
              <p v-else class="px-6 text-center text-sm text-slate-500">{{ t('pages.ocrRecognition.pickImageHint') }}</p>
            </div>
            <div v-if="recognition.blocks.length" class="border-t border-slate-100 p-3">
              <div class="mb-2 flex items-center justify-between gap-2">
                <p class="text-xs text-slate-500">{{ t('pages.ocrRecognition.coordinateHelp') }}</p>
                <button type="button" class="secondary-button" @click="downloadText">{{ t('pages.ocrRecognition.downloadText') }}</button>
              </div>
              <div class="max-h-48 overflow-auto rounded-xl border border-slate-200">
                <table class="w-full text-left text-sm"><thead class="sticky top-0 bg-slate-50 text-xs text-slate-500"><tr>
                  <th class="p-3">#</th><th class="p-3">{{ t('labels.value') }}</th><th class="p-3">{{ t('pages.ocrRecognition.box') }}</th><th class="p-3">{{ t('labels.confidence') }}</th>
                </tr></thead><tbody>
                  <tr v-for="(block, index) in recognition.blocks" :key="index" :data-ocr-block="index"
                    class="border-t border-slate-100" :class="selectedBlockIndex === index ? 'bg-amber-50' : 'hover:bg-cyan-50'">
                    <td class="p-3 font-mono text-xs">{{ index + 1 }}</td>
                    <td class="p-3"><button type="button" class="text-left whitespace-pre-wrap" :aria-pressed="selectedBlockIndex === index" @click="selectBlock(index)">{{ block.text }}</button></td>
                    <td class="p-3 font-mono text-xs">{{ block.rect ? formatBlockRect(block.rect) : t('pages.ocrRecognition.noCoordinates') }}</td>
                    <td class="p-3 font-mono text-xs">{{ block.confidence === null ? '-' : block.confidence.toFixed(2) }}</td>
                  </tr>
                </tbody></table>
              </div>
            </div>
            <p v-else-if="recognition.fullText && ocrSource === 'local'" class="mt-4 whitespace-pre-wrap rounded-xl bg-slate-50 p-4 text-sm">{{ recognition.fullText }}</p>
            <div v-if="inputPreviewUrl" class="flex flex-wrap items-center justify-between gap-3 border-t border-slate-100 p-3 text-xs">
              <label class="flex items-center gap-2"><input v-model="showBoxes" type="checkbox" />{{ t('pages.ocrRecognition.showBoxes') }}</label>
              <button type="button" class="secondary-button" @click="openActiveImageViewer">{{ t('common.imageViewer') }}</button>
            </div>
            <div v-if="selectedImages.length > 1" class="grid gap-2 border-t border-slate-100 p-3 sm:grid-cols-2">
              <button
                v-for="(image, index) in selectedImages"
                :key="image.previewUrl"
                type="button"
                class="thumbnail-button"
                :class="activeImageIndex === index ? 'thumbnail-button-active' : ''"
                @click="activeImageIndex = index"
              >
                <img :src="image.previewUrl" alt="" class="h-12 w-12 rounded-lg bg-slate-100 object-cover" />
                <span class="min-w-0 flex-1 truncate text-left">{{ image.file.name }}</span>
              </button>
            </div>
          </article>
        </div>

        <div class="space-y-4">
          <KeyValueGrid :items="runtimeItems" />
          <fieldset class="rounded-xl border border-slate-200 bg-white p-3">
            <legend class="px-1 text-xs font-semibold text-slate-500">{{ t('pages.ocrRecognition.textSource') }}</legend>
            <div class="grid grid-cols-2 gap-2">
              <button v-for="source in ['local', 'online']" :key="source" type="button"
                class="justify-center" :data-testid="`ocr-source-${source}`" :class="ocrSource === source ? 'primary-button' : 'secondary-button'"
                :aria-pressed="ocrSource === source" @click="ocrSource = source as 'local' | 'online'">{{ t(`pages.ocrRecognition.${source}Source`) }}</button>
            </div>
            <p class="mt-2 text-xs leading-5 text-slate-500">{{ t('pages.ocrRecognition.sourceNotice') }}</p>
          </fieldset>
          <div v-if="ocrSource === 'online'" class="space-y-3 rounded-xl border border-cyan-100 bg-cyan-50/50 p-3">
            <label class="field-label">{{ t('pages.ocrRecognition.onlineCapability') }}
              <select v-model="onlineCapability" class="field-input" data-testid="online-capability">
                <option v-for="capability in ONLINE_OCR_CAPABILITIES" :key="capability" :value="capability" :disabled="!onlineCapabilityByCode.has(capability)">
                  {{ t(`pages.ocrRecognition.capabilities.${capability}`) }}{{ onlineCapabilityByCode.has(capability) ? '' : ` — ${t('status.blocked')}` }}
                </option>
              </select>
            </label>
            <button type="button" class="secondary-button w-full justify-center" :disabled="capabilitiesLoading || !authSessionState.sessionToken" @click="refreshOnlineCapabilities">{{ t('pages.ocrRecognition.refreshOnlineCapabilities') }}</button>
            <p v-if="capabilityError" class="text-xs text-rose-600" role="alert">{{ capabilityError }}</p>
            <p v-if="selectedOnlineCapability" class="text-xs text-cyan-900">{{ t('pages.ocrRecognition.onlinePrice', { cost: selectedOnlineCapability.pointCost, size: formatBytes(selectedOnlineCapability.maxInputBytes) }) }}</p>
            <label class="field-label">{{ t('pages.ocrRecognition.onlineParameters') }}
              <textarea v-model="onlineOptionsText" class="field-input min-h-28 font-mono text-xs" spellcheck="false" />
              <span class="mt-1 block text-xs font-normal normal-case tracking-normal">{{ t('pages.ocrRecognition.onlineParametersHint') }}</span>
            </label>
            <div v-if="onlineTask" class="space-y-2">
              <KeyValueGrid :items="onlineTaskItems" />
              <div class="grid grid-cols-2 gap-2">
                <button type="button" class="secondary-button justify-center" data-testid="online-query" :disabled="Boolean(runningAction)" @click="queryOnlineTask">{{ t('pages.ocrRecognition.queryTask') }}</button>
                <button type="button" class="secondary-button justify-center" data-testid="online-cancel" :disabled="onlineTaskTerminal || Boolean(runningAction)" @click="cancelOnlineTask">{{ t('pages.ocrRecognition.cancelLocalWait') }}</button>
              </div>
            </div>
            <p class="text-xs leading-5 text-amber-800">{{ t('pages.ocrRecognition.onlineChargeNotice') }}</p>
            <p v-if="onlineCancellationNotice" class="text-xs text-amber-800" role="status">{{ t('pages.ocrRecognition.localCancellationNotice') }}</p>
          </div>
          <label class="field-label">
            {{ t('pages.ocrRecognition.language') }}
            <select v-model="ocrLanguage" class="field-input">
              <option v-for="option in ocrLanguageOptions" :key="option.value" :value="option.value">{{ option.label }}</option>
            </select>
            <span class="text-xs font-normal text-slate-500">{{ t('pages.ocrRecognition.languageDescription') }}</span>
          </label>
          <button type="button" class="secondary-button w-full justify-center" :disabled="selectedImages.length === 0 || uploadRunning" @click="handleUploadClick">
            {{ uploadRunning ? t('pages.ocrRecognition.uploading') : t('pages.ocrRecognition.uploadAll') }}
          </button>
          <div class="grid grid-cols-2 gap-2">
            <button type="button" class="primary-button justify-center" data-testid="ocr-extract" :disabled="!canRunActive || (ocrSource === 'online' && !selectedOnlineCapability)" @click="runExtractText">
              {{ runningAction === 'extract' || runningAction === 'online' ? t('pages.ocrRecognition.running') : t(ocrSource === 'online' ? (onlineTaskTerminal && onlineTask ? 'pages.ocrRecognition.rerunOnline' : 'pages.ocrRecognition.runOnline') : 'pages.ocrRecognition.extractText') }}
            </button>
            <button type="button" class="primary-button justify-center" :disabled="!canRun" @click="runOcrRecognize">
              {{ runningAction === 'recognize' ? t('pages.ocrRecognition.running') : t('pages.ocrRecognition.submitRecognize') }}
            </button>
          </div>
          <div class="grid grid-cols-2 gap-2">
            <button type="button" class="secondary-button" :disabled="!activeImage || uploadRunning || Boolean(runningAction)" @click="runBarcodeDetect">
              {{ runningAction === 'barcode' ? t('pages.ocrRecognition.running') : t('pages.ocrRecognition.detectBarcode') }}
            </button>
            <button type="button" class="secondary-button" :disabled="!lastTaskId || Boolean(runningAction)" @click="queryOcrTask">
              {{ t('pages.ocrRecognition.queryTask') }}
            </button>
          </div>
          <button type="button" class="secondary-button w-full justify-center" :disabled="!lastTaskId || Boolean(runningAction)" @click="cancelOcrTask">
            {{ t('pages.ocrRecognition.cancelTask') }}
          </button>
          <p class="rounded-xl border border-cyan-100 bg-cyan-50 px-3 py-2 text-xs font-medium text-cyan-800">
            {{ t('pages.ocrRecognition.activeOnlyNotice') }}
          </p>
          <div v-if="lastResponse || lastError" class="result-summary">
            <div class="flex items-center justify-between gap-3">
              <p class="text-sm font-semibold text-slate-900">{{ t('pages.ocrRecognition.recentResult') }}</p>
              <StatusPill :label="lastError ? t('status.error') : t('status.success')" :tone="lastError ? 'danger' : 'success'" />
            </div>
            <KeyValueGrid class="mt-3" :items="summaryItems" />
            <p class="mt-3 text-xs font-medium text-slate-500">{{ t('pages.ocrRecognition.fullResultBelow') }}</p>
          </div>
          <p v-if="lastError" class="rounded-xl border border-rose-200 bg-rose-50 px-3 py-2 text-sm text-rose-600">{{ lastError }}</p>
        </div>
      </div>
    </SectionPanel>

    <div class="grid gap-6 xl:grid-cols-[0.9fr_1.1fr]">
      <SectionPanel :title="t('pages.ocrRecognition.ocrOptions')" :description="t('pages.ocrRecognition.ocrOptionsDescription')">
        <div class="space-y-4">
          <label class="field-label">
            {{ t('pages.ocrRecognition.outputFormat') }}
            <select v-model="ocrFormat" class="field-input">
              <option v-for="format in ocrFormats" :key="format" :value="format">{{ format }}</option>
            </select>
          </label>
          <label class="field-label">
            {{ t('pages.ocrRecognition.exportType') }}
            <select v-model="exportType" class="field-input">
              <option value="multi-page">{{ t('pages.ocrRecognition.multiPage') }}</option>
              <option value="single-page">{{ t('pages.ocrRecognition.singlePage') }}</option>
            </select>
          </label>
          <label class="field-label">
            {{ exportType === 'single-page' ? t('pages.ocrRecognition.outputDir') : t('pages.ocrRecognition.outputPath') }}
            <input v-if="exportType === 'single-page'" v-model="outputDir" class="field-input" />
            <input v-else v-model="outputPath" class="field-input" />
          </label>
          <div class="grid grid-cols-2 gap-2">
            <label class="field-label">
              {{ t('pages.ocrRecognition.encoding') }}
              <input v-model="ocrParams.encoding" class="field-input" />
            </label>
            <label class="field-label">
              {{ t('pages.ocrRecognition.quality') }}
              <input v-model.number="ocrParams.quality" type="number" min="1" max="100" class="field-input" />
            </label>
          </div>
          <p class="rounded-xl border border-slate-200 bg-slate-50 px-3 py-2 text-xs font-medium text-slate-600">
            {{ t('pages.ocrRecognition.recognizeNotice') }}
          </p>
        </div>
      </SectionPanel>

      <div class="space-y-6">
        <SectionPanel :title="t('common.results')" :description="t('pages.ocrRecognition.resultsDescription')">
          <KeyValueGrid :items="resultItems" />
          <OnlineOcrResult v-if="onlinePayload" class="mt-4" data-testid="online-result" :payload="onlinePayload" :assets="onlineAssets" @download="downloadOnlineAsset" />
          <DataTableCard v-if="barcodeRows.length > 0" class="mt-4" :columns="barcodeColumns" :rows="barcodeRows" />
        </SectionPanel>

        <JsonPanel :title="t('pages.ocrRecognition.requestJson')" :caption="t('common.request')" :payload="requestPreview" />
        <JsonPanel :title="t('pages.ocrRecognition.responseJson')" :caption="t('common.response')" :payload="responsePreview" />
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, defineAsyncComponent, nextTick, onBeforeUnmount, reactive, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import DataTableCard from '../components/blocks/DataTableCard.vue';
import JsonPanel from '../components/blocks/JsonPanel.vue';
import KeyValueGrid from '../components/blocks/KeyValueGrid.vue';
import OcrCoordinateImage from '../components/blocks/OcrCoordinateImage.vue';
import type { OcrAssetPreview } from '../components/blocks/OnlineOcrResult.vue';
const OnlineOcrResult = defineAsyncComponent(() => import('../components/blocks/OnlineOcrResult.vue'));
import SectionPanel from '../components/blocks/SectionPanel.vue';
import StatusPill from '../components/cards/StatusPill.vue';
import { authSessionState, sendBoundCommand } from '../services/auth-session';
import { closeImageViewer, imageViewerState, openImageViewer } from '../services/image-viewer';
import { buildAssetApiUrl, createRequestId, isOkResponse } from '../services/protocol';
import { SDK_OCR_LANGUAGES, buildOcrExtractTextParams, buildOcrRecognizeParams, getOcrLanguageLabel } from '../utils/ocr-language.js';
import { buildOcrDefaultOutputDir, buildOcrDefaultOutputPath } from '../utils/ocr-output-paths.js';
import { ONLINE_OCR_CAPABILITIES, buildOnlineOcrParams, canSubmitOnlineRun, createOcrRequestGuard, defaultOnlineOcrOptions, isOnlineTaskTerminal, normalizeOcrResult, onlineOcrOptionsIdentity, resolveOcrAssetUrl } from '../utils/ocr-online.js';

type RunningAction = '' | 'extract' | 'online' | 'recognize' | 'barcode' | 'get' | 'cancel';
interface SelectedImage { file: File; previewUrl: string; uploadId: string; width: number; height: number; }
interface OnlineCapability { capability: string; pointCost: number; maxInputBytes: number; }
type Task = Record<string, unknown>;
interface OnlineRun { requestId: string; accepted: boolean; submitting: boolean; task: Task | null; }
const onlineRuns = reactive(new Map<string, OnlineRun>());
const { locale, t } = useI18n();
const ocrFormats = ['txt', 'pdf', 'docx', 'xlsx', 'ofd', 'json'];
const selectedImages = ref<SelectedImage[]>([]);
const activeImageIndex = ref(0);
const pendingUploads = ref(0);
const uploadRunning = computed(() => pendingUploads.value > 0);
const runningAction = ref<RunningAction>('');
const lastResponse = ref<Record<string, unknown> | null>(null);
const lastRequest = ref<Record<string, unknown> | null>(null);
const lastError = ref('');
const lastTaskId = ref('');
const ocrLanguage = ref('auto');
const ocrFormat = ref('txt');
const exportType = ref<'multi-page' | 'single-page'>('multi-page');
const outputPath = ref(buildOcrDefaultOutputPath('txt'));
const outputDir = ref(buildOcrDefaultOutputDir());
const ocrParams = reactive({ encoding: 'utf-8', quality: 90 });
const ocrSource = ref<'local' | 'online'>('local');
const onlineCapability = ref('text_extract');
const onlineOptionsText = ref('{}');
const onlineCapabilities = ref<OnlineCapability[]>([]);
const capabilitiesLoading = ref(false);
const capabilityError = ref('');
const onlineTask = ref<Task | null>(null);
const onlineAssets = ref<OcrAssetPreview[]>([]);
const onlineCancellationNotice = ref(false);
const recognitionData = ref<Record<string, unknown> | null>(null);
const selectedBlockIndex = ref(-1);
const showBoxes = ref(true);
const requestGuard = createOcrRequestGuard();
let actionSequence = 0;
let selectionGeneration = 0;
let capabilityGeneration = 0;
let pollTimer: ReturnType<typeof setTimeout> | undefined;
let assetController: AbortController | undefined;
let loadedAssetTask = '';

const activeImage = computed(() => selectedImages.value[activeImageIndex.value] ?? null);
const inputPreviewUrl = computed(() => activeImage.value?.previewUrl ?? '');
const identity = computed(() => JSON.stringify([inputPreviewUrl.value, ocrSource.value, onlineCapability.value, onlineOcrOptionsIdentity(onlineOptionsText.value), authSessionState.sessionToken]));
const recognition = computed(() => normalizeOcrResult(recognitionData.value, { width: activeImage.value?.width, height: activeImage.value?.height }));
const onlinePayload = computed(() => ocrSource.value === 'online' && recognitionData.value ? recognition.value.payload : null);
const onlineCapabilityByCode = computed(() => new Map(onlineCapabilities.value.map((item) => [item.capability, item])));
const selectedOnlineCapability = computed(() => onlineCapabilityByCode.value.get(onlineCapability.value));
const onlineTaskTerminal = computed(() => !onlineTask.value || isOnlineTaskTerminal(onlineTask.value));
const ocrLanguageOptions = computed(() => SDK_OCR_LANGUAGES.map((language) => ({ value: language, label: getOcrLanguageLabel(language, locale.value, t('pages.ocrRecognition.autoLanguage')) })));
const selectedFileSummary = computed(() => selectedImages.value.length === 0 ? t('pages.ocrRecognition.noImageSelected') : selectedImages.value.length === 1 ? selectedImages.value[0].file.name : t('pages.ocrRecognition.selectedImageCount', { count: selectedImages.value.length }));
const uploadedCount = computed(() => selectedImages.value.filter((image) => image.uploadId).length);
const uploadIds = computed(() => selectedImages.value.map((image) => image.uploadId).filter(Boolean));
const canRun = computed(() => Boolean(selectedImages.value.length && !uploadRunning.value && !runningAction.value));
const canRunActive = computed(() => Boolean(activeImage.value && !uploadRunning.value && !runningAction.value && (ocrSource.value !== 'online' || canSubmitOnlineRun(onlineRuns.get(identity.value)))));
const runtimeItems = computed(() => [
  { label: t('pages.imageProcessing.commandState'), value: t(`status.${authSessionState.commandState}`) },
  { label: t('pages.imageProcessing.session'), value: authSessionState.sessionToken ? t('pages.imageProcessing.bound') : t('pages.imageProcessing.notBound') },
  { label: t('pages.ocrRecognition.images'), value: String(selectedImages.value.length) },
  { label: t('pages.imageProcessing.uploadId'), value: selectedImages.value.length > 1 ? `${uploadedCount.value}/${selectedImages.value.length}` : activeImage.value?.uploadId || t('common.notSet'), monospace: true },
  { label: t('pages.imageProcessing.taskId'), value: lastTaskId.value || t('common.notSet'), monospace: true },
]);
const resultItems = computed(() => {
  const data = asRecord(lastResponse.value?.data);
  const task = asRecord(data.task);
  return [
    { label: t('labels.status'), value: lastError.value || asString(task.status) || asString(lastResponse.value?.message) || t('status.idle') },
    { label: t('labels.code'), value: String(lastResponse.value?.code ?? '-') },
    { label: t('pages.ocrRecognition.taskStatus'), value: asString(task.status) || '-' },
    { label: t('pages.ocrRecognition.progress'), value: String(task.progress ?? '-') },
    { label: t('labels.outputPath'), value: asString(task.output_path) || asString(data.output_path) || '-', monospace: true },
  ];
});
const summaryItems = computed(() => resultItems.value.slice(0, 4));
const onlineTaskItems = computed(() => [
  { label: t('pages.ocrRecognition.taskStatus'), value: asString(onlineTask.value?.status) || '-' },
  { label: t('pages.ocrRecognition.progress'), value: `${String(onlineTask.value?.progress ?? 0)}%` },
  { label: t('pages.ocrRecognition.pointCost'), value: String(onlineTask.value?.point_cost ?? '-') },
  { label: t('pages.ocrRecognition.pointStatus'), value: asString(onlineTask.value?.point_status) || '-' },
]);
const barcodeRows = computed(() => {
  const barcodes = asRecord(lastResponse.value?.data).barcodes;
  return records(barcodes).map((barcode, index) => ({ id: String(index), cells: {
    index: String(index + 1), format: asString(barcode.format_name), text: asString(barcode.text), points: String(Array.isArray(barcode.points) ? barcode.points.length : 0),
  } }));
});
const barcodeColumns = computed(() => [
  { key: 'index', label: '#', monospace: true }, { key: 'format', label: t('labels.type') },
  { key: 'text', label: t('labels.value') }, { key: 'points', label: t('pages.ocrRecognition.points'), monospace: true },
]);
const requestPreview = computed(() => JSON.stringify(lastRequest.value ?? buildRecognizeRequestPreview(), null, 2));
const responsePreview = computed(() => JSON.stringify(lastResponse.value ?? { error: lastError.value || t('pages.imageProcessing.noResponse') }, null, 2));

watch(ocrFormat, (format) => { outputPath.value = buildOcrDefaultOutputPath(format); });
watch(onlineCapability, (capability) => { onlineOptionsText.value = JSON.stringify(defaultOnlineOcrOptions(capability), null, 2); });
watch(identity, () => {
  clearRecognitionView();
  const run = onlineRuns.get(identity.value);
  if (ocrSource.value !== 'online' || !run) return;
  if (run.submitting) runningAction.value = 'online';
  if (run.task) {
    const ticket = requestGuard.begin(identity.value);
    void acceptOnlineTask(run.task, ticket).catch((error) => { if (isCurrent(ticket)) lastError.value = errorMessage(error); });
  }
}, { flush: 'sync' });
watch(() => authSessionState.sessionToken, () => {
  selectionGeneration += 1;
  actionSequence += 1;
  onlineRuns.clear();
  runningAction.value = '';
  selectedImages.value.forEach((image) => { image.uploadId = ''; });
  lastTaskId.value = '';
  onlineCapabilities.value = [];
  if (ocrSource.value === 'online' && authSessionState.sessionToken) void refreshOnlineCapabilities();
});
watch(ocrSource, (source) => {
  if (source === 'online' && authSessionState.sessionToken) void refreshOnlineCapabilities();
});

function handleFileChange(event: Event): void {
  const input = event.target as HTMLInputElement;
  const files = Array.from(input.files ?? []);
  onlineRuns.clear();
  selectionGeneration += 1;
  actionSequence += 1;
  clearRecognitionView();
  selectedImages.value.forEach((image) => URL.revokeObjectURL(image.previewUrl));
  selectedImages.value = files.map((file) => ({ file, previewUrl: URL.createObjectURL(file), uploadId: '', width: 0, height: 0 }));
  activeImageIndex.value = 0;
  lastTaskId.value = '';
  runningAction.value = '';
  input.value = '';
}
function handlePreviewLoad(event: Event): void {
  if (!activeImage.value) return;
  const image = event.target as HTMLImageElement;
  if (image.src !== activeImage.value.previewUrl) return;
  activeImage.value.width = image.naturalWidth;
  activeImage.value.height = image.naturalHeight;
}
function selectBlock(index: number): void {
  selectedBlockIndex.value = index;
  if (imageViewerState.ocr) imageViewerState.ocr.selectedIndex = index;
  void nextTick(() => document.querySelector(`[data-ocr-block="${index}"]`)?.scrollIntoView({ block: 'nearest', behavior: 'smooth' }));
}
function openActiveImageViewer(): void {
  const image = activeImage.value;
  if (!image) return;
  openImageViewer({ src: image.previewUrl, title: image.file.name, subtitle: image.uploadId || t('pages.ocrRecognition.preview'),
    ocr: recognition.value.width && recognition.value.height ? {
      width: recognition.value.width, height: recognition.value.height, blocks: recognition.value.blocks,
      selectedIndex: selectedBlockIndex.value, onSelect: selectBlock,
    } : undefined,
  });
}
async function ensureUpload(image: SelectedImage, sessionToken: string): Promise<string> {
  if (!sessionToken) throw new Error(t('pages.imageProcessing.sessionMissing'));
  if (image.uploadId) return image.uploadId;
  pendingUploads.value += 1;
  try {
    const body = new FormData(); body.append('file', image.file);
    const response = await fetch(buildAssetApiUrl('/api/uploads/images'), { method: 'POST', headers: { Authorization: `Bearer ${sessionToken}` }, body });
    const payload = await response.json() as Record<string, unknown>;
    if (!response.ok) throw new Error(asString(payload.message) || String(response.status));
    const uploadId = asString(payload.upload_id);
    if (!uploadId) throw new Error(t('pages.imageProcessing.uploadIdMissing'));
    if (sessionToken !== authSessionState.sessionToken || !selectedImages.value.includes(image)) throw new Error(t('pages.ocrRecognition.selectionChanged'));
    image.uploadId = uploadId;
    return uploadId;
  } finally { pendingUploads.value -= 1; }
}
async function handleUploadClick(): Promise<void> {
  const sessionToken = authSessionState.sessionToken;
  try {
    for (const image of [...selectedImages.value]) await ensureUpload(image, sessionToken);
  } catch (error) { lastError.value = errorMessage(error); }
}
async function runExtractText(): Promise<void> {
  if (ocrSource.value === 'online') { await runOnlineRecognition(); return; }
  await runActiveCommandWithUpload('extract', 'ocr.extract_text', (input) => buildOcrExtractTextParams(input, ocrLanguage.value));
}
async function runOcrRecognize(): Promise<void> {
  const generation = selectionGeneration;
  const session = authSessionState.sessionToken;
  const images = [...selectedImages.value];
  runningAction.value = 'recognize';
  try {
    const ids = [];
    for (const image of images) ids.push(await ensureUpload(image, session));
    if (generation !== selectionGeneration || session !== authSessionState.sessionToken) return;
    await runCommand('recognize', 'ocr.recognize', buildOcrRecognizeParams({ inputUploadIds: ids, exportType: exportType.value,
      outputPath: outputPath.value, outputDir: outputDir.value, format: ocrFormat.value,
      encoding: ocrParams.encoding, quality: ocrParams.quality, language: ocrLanguage.value }));
  } catch (error) { if (generation === selectionGeneration) lastError.value = errorMessage(error); }
  finally { if (generation === selectionGeneration && runningAction.value === 'recognize') runningAction.value = ''; }
}
async function runBarcodeDetect(): Promise<void> {
  await runActiveCommandWithUpload('barcode', 'recognition.barcode_detect', (input) => ({ input_upload_id: input }));
}
async function queryOcrTask(): Promise<void> { if (lastTaskId.value) await runCommand('get', 'ocr.get', { task_id: lastTaskId.value }); }
async function cancelOcrTask(): Promise<void> { if (lastTaskId.value) await runCommand('cancel', 'ocr.cancel', { task_id: lastTaskId.value }); }
async function runCommand(action: RunningAction, method: string, params: Record<string, unknown>, ticket?: ReturnType<typeof requestGuard.begin>): Promise<void> {
  const sequence = ++actionSequence;
  const session = authSessionState.sessionToken;
  runningAction.value = action; lastError.value = ''; lastRequest.value = { method, params };
  try {
    const response = await sendBoundCommand(method, { params });
    if (sequence !== actionSequence || session !== authSessionState.sessionToken || (ticket && !isCurrent(ticket))) return;
    lastResponse.value = response;
    if (!isOkResponse(response)) throw new Error(response.message);
    const data = asRecord(response.data);
    if (action === 'extract') recognitionData.value = data;
    const taskId = asString(data.task_id) || asString(asRecord(data.task).task_id);
    if (taskId) lastTaskId.value = taskId;
  } catch (error) {
    if (sequence === actionSequence && session === authSessionState.sessionToken && (!ticket || isCurrent(ticket))) lastError.value = errorMessage(error);
  } finally { if (sequence === actionSequence) runningAction.value = ''; }
}
async function runActiveCommandWithUpload(action: RunningAction, method: string, buildParams: (input: string) => Record<string, unknown>): Promise<void> {
  const image = activeImage.value;
  if (!image) return;
  const ticket = requestGuard.begin(identity.value);
  runningAction.value = action;
  try {
    const uploadId = await ensureUpload(image, authSessionState.sessionToken);
    if (!isCurrent(ticket)) return;
    await runCommand(action, method, buildParams(uploadId), ticket);
  } catch (error) { if (isCurrent(ticket)) { lastError.value = errorMessage(error); runningAction.value = ''; } }
}
async function refreshOnlineCapabilities(): Promise<void> {
  const session = authSessionState.sessionToken;
  const generation = ++capabilityGeneration;
  capabilitiesLoading.value = true; capabilityError.value = '';
  try {
    const response = await sendBoundCommand('ocr.online_capabilities');
    if (generation !== capabilityGeneration || session !== authSessionState.sessionToken) return;
    if (!isOkResponse(response)) throw new Error(response.message);
    onlineCapabilities.value = records(response.data.capabilities)
      .filter((item) => ONLINE_OCR_CAPABILITIES.includes(item.capability as string))
      .map((item) => ({ capability: asString(item.capability), pointCost: Number(item.pointCost), maxInputBytes: Number(item.maxInputBytes) }));
    if (!onlineCapabilities.value.length) capabilityError.value = t('pages.ocrRecognition.noOnlineCapabilities');
  } catch (error) {
    if (generation === capabilityGeneration && session === authSessionState.sessionToken) { onlineCapabilities.value = []; capabilityError.value = errorMessage(error); }
  } finally { if (generation === capabilityGeneration) capabilitiesLoading.value = false; }
}
async function runOnlineRecognition(): Promise<void> {
  const image = activeImage.value;
  const capability = selectedOnlineCapability.value;
  const key = identity.value;
  const session = authSessionState.sessionToken;
  if (!image || !capability || !canSubmitOnlineRun(onlineRuns.get(key))) return;
  const prior = onlineRuns.get(key);
  const run: OnlineRun = prior && !prior.accepted ? prior : reactive({ requestId: createRequestId('ocr-online'), accepted: false, submitting: false, task: null });
  run.submitting = true;
  onlineRuns.set(key, run);
  const ticket = requestGuard.begin(identity.value);
  runningAction.value = 'online'; lastError.value = ''; onlineCancellationNotice.value = false;
  try {
    // Validate before even uploading to the local SDK; no implicit cloud request.
    try { buildOnlineOcrParams('validate', onlineCapability.value, onlineOptionsText.value, 'validate'); }
    catch { throw new Error(t('pages.ocrRecognition.invalidOptions')); }
    if (Number.isFinite(capability.maxInputBytes) && capability.maxInputBytes > 0 && image.file.size > capability.maxInputBytes) throw new Error(t('pages.ocrRecognition.inputTooLarge', { size: formatBytes(capability.maxInputBytes) }));
    const uploadId = await ensureUpload(image, authSessionState.sessionToken);
    if (!isCurrent(ticket)) return;
    const params = buildOnlineOcrParams(uploadId, onlineCapability.value, onlineOptionsText.value, run.requestId);
    lastRequest.value = { method: 'ocr.online_recognize', params };
    const response = await sendBoundCommand('ocr.online_recognize', { params });
    if (session !== authSessionState.sessionToken) return;
    const returnedTask = asRecord(response.data.task);
    if (asString(returnedTask.task_id)) { run.accepted = true; run.task = returnedTask; }
    if (!isOkResponse(response) && !run.task) throw new Error(response.message);
    if (!run.task) throw new Error(t('pages.ocrRecognition.taskMissing'));
    // Keep the task registry even if the user switched image or mode while
    // submission was in flight. Returning to the same input resumes that task.
    if (key === identity.value) {
      lastResponse.value = response;
      await acceptOnlineTask(run.task, isCurrent(ticket) ? ticket : requestGuard.begin(identity.value));
    }
  } catch (error) { if (key === identity.value && session === authSessionState.sessionToken) lastError.value = errorMessage(error); }
  finally {
    run.submitting = false;
    if (key === identity.value && runningAction.value === 'online') runningAction.value = '';
  }
}
async function acceptOnlineTask(task: Task, ticket: ReturnType<typeof requestGuard.begin>): Promise<void> {
  if (!isCurrent(ticket)) return;
  if (!asString(task.task_id)) throw new Error(t('pages.ocrRecognition.taskMissing'));
  onlineTask.value = task;
  const run = onlineRuns.get(identity.value);
  if (run) run.task = task;
  if (task.status === 'completed') {
    if (task.result_schema_version !== '1.0') throw new Error(t('pages.ocrRecognition.unsupportedSchema'));
    recognitionData.value = asRecord(task.result);
    await loadOnlineAssets(task, ticket);
  } else if (task.status === 'failed') {
    throw new Error(asString(task.error) || asString(task.message) || t('pages.ocrRecognition.onlineFailed'));
  } else if (!isOnlineTaskTerminal(task)) {
    stopPoll();
    pollTimer = setTimeout(() => { void pollOnlineTask(ticket); }, 1000);
  }
}
async function pollOnlineTask(ticket: ReturnType<typeof requestGuard.begin>): Promise<void> {
  const taskId = asString(onlineTask.value?.task_id);
  if (!taskId || !isCurrent(ticket)) return;
  try {
    const response = await sendBoundCommand('ocr.online_get', { params: { task_id: taskId } });
    if (!isCurrent(ticket)) return;
    lastResponse.value = response;
    const returnedTask = asRecord(response.data.task);
    // Error responses may still carry an authoritative terminal snapshot.
    // Record that snapshot before surfacing the error, otherwise the view
    // would remain stuck in 'running' and could never be retried explicitly.
    if (asString(returnedTask.task_id) && isOnlineTaskTerminal(returnedTask)) await acceptOnlineTask(returnedTask, ticket);
    else {
      if (!isOkResponse(response)) throw new Error(response.message);
      await acceptOnlineTask(returnedTask, ticket);
    }
  } catch (error) { if (isCurrent(ticket)) lastError.value = errorMessage(error); }
}
async function queryOnlineTask(): Promise<void> {
  stopPoll(); lastError.value = '';
  await pollOnlineTask(requestGuard.begin(identity.value));
}
async function cancelOnlineTask(): Promise<void> {
  const taskId = asString(onlineTask.value?.task_id);
  if (!taskId) return;
  stopPoll();
  const ticket = requestGuard.begin(identity.value);
  runningAction.value = 'cancel'; lastError.value = '';
  try {
    const response = await sendBoundCommand('ocr.online_cancel', { params: { task_id: taskId } });
    if (!isCurrent(ticket)) return;
    lastResponse.value = response;
    if (!isOkResponse(response)) throw new Error(response.message);
    onlineTask.value = asRecord(response.data.task);
    const run = onlineRuns.get(identity.value);
    if (run) run.task = onlineTask.value;
    onlineCancellationNotice.value = true;
  } catch (error) { if (isCurrent(ticket)) lastError.value = errorMessage(error); }
  finally { if (isCurrent(ticket)) runningAction.value = ''; }
}
async function loadOnlineAssets(task: Task, ticket: ReturnType<typeof requestGuard.begin>): Promise<void> {
  const assetTask = asString(task.task_id);
  if (loadedAssetTask === assetTask) return;
  clearOnlineAssets();
  loadedAssetTask = assetTask;
  const controller = new AbortController(); assetController = controller;
  const session = authSessionState.sessionToken;
  const previews = records(task.assets).map((asset, index) => ({ id: asString(asset.asset_id) || String(index), name: asString(asset.path).split(/[\\/]/).pop() || '', kind: asString(asset.kind),
    contentType: asString(asset.content_type), url: resolveOcrAssetUrl(asString(asset.download_url) || asString(asset.url), buildAssetApiUrl('/')),
    objectUrl: '', text: '',
  }));
  onlineAssets.value = previews;
  await Promise.all(onlineAssets.value.map(async (asset) => {
    const isImage = /^image\/(png|jpeg|jpg|webp|bmp|gif)(;|$)/i.test(asset.contentType);
    const isMarkdown = /markdown/i.test(asset.contentType) || /markdown|\.md$/i.test(asset.kind || asset.name);
    if (!asset.url || (!isImage && !isMarkdown)) return;
    try {
      const response = await fetch(asset.url, { headers: { Authorization: `Bearer ${session}` }, signal: controller.signal });
      if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
      if (isImage) {
        const blob = await response.blob();
        if (!isCurrent(ticket) || controller.signal.aborted) return;
        asset.objectUrl = URL.createObjectURL(blob);
      } else {
        const text = await response.text();
        if (isCurrent(ticket) && !controller.signal.aborted) asset.text = text;
      }
    } catch (error) { if (isCurrent(ticket) && !controller.signal.aborted) lastError.value = errorMessage(error); }
  }));
}
async function downloadOnlineAsset(asset: OcrAssetPreview): Promise<void> {
  if (!asset.url) return;
  const session = authSessionState.sessionToken;
  const ticket = { identity: identity.value };
  try {
    const response = await fetch(asset.url, { headers: { Authorization: `Bearer ${session}` } });
    if (!response.ok) throw new Error(String(response.status));
    const blob = await response.blob();
    if (ticket.identity !== identity.value || session !== authSessionState.sessionToken) return;
    saveBlob(blob, asset.name || `${asset.kind || 'ocr-result'}.bin`);
  } catch (error) { if (ticket.identity === identity.value) lastError.value = errorMessage(error); }
}
function downloadText(): void { saveBlob(new Blob([recognition.value.fullText], { type: 'text/plain;charset=utf-8' }), 'ocr-text.txt'); }
function saveBlob(blob: Blob, name: string): void {
  const url = URL.createObjectURL(blob); const link = document.createElement('a');
  link.href = url; link.download = name; link.click(); setTimeout(() => URL.revokeObjectURL(url), 1000);
}
function clearOnlineAssets(): void {
  assetController?.abort(); assetController = undefined; loadedAssetTask = '';
  onlineAssets.value.forEach((asset) => { if (asset.objectUrl) URL.revokeObjectURL(asset.objectUrl); }); onlineAssets.value = [];
}
function clearRecognitionView(): void {
  requestGuard.invalidate(); stopPoll(); clearOnlineAssets();
  if (imageViewerState.ocr) closeImageViewer();
  recognitionData.value = null; onlineTask.value = null; selectedBlockIndex.value = -1;
  onlineCancellationNotice.value = false; lastResponse.value = null; lastError.value = '';
  if (runningAction.value === 'extract' || runningAction.value === 'online' || runningAction.value === 'barcode' || runningAction.value === 'cancel') { actionSequence += 1; runningAction.value = ''; }
}
function stopPoll(): void { if (pollTimer !== undefined) clearTimeout(pollTimer); pollTimer = undefined; }
function isCurrent(ticket: ReturnType<typeof requestGuard.begin>): boolean { return requestGuard.isCurrent(ticket, identity.value); }
function formatBytes(value: number): string { return Number.isFinite(value) && value > 0 ? `${Math.round(value / 1024 / 1024 * 10) / 10} MiB` : '-'; }
function formatBlockRect(rect: { x: number; y: number; width: number; height: number }): string { return `${Math.round(rect.x)}, ${Math.round(rect.y)}, ${Math.round(rect.width)} × ${Math.round(rect.height)}`; }
function asString(value: unknown): string { return typeof value === 'string' ? value : ''; }
function asRecord(value: unknown): Record<string, unknown> { return value !== null && typeof value === 'object' && !Array.isArray(value) ? value as Record<string, unknown> : {}; }
function records(value: unknown): Record<string, unknown>[] { return Array.isArray(value) ? value.filter((item) => item !== null && typeof item === 'object' && !Array.isArray(item)) : []; }
function errorMessage(error: unknown): string { return error instanceof Error ? error.message : t('pages.imageProcessing.unknownError'); }
function buildRecognizeRequestPreview(): Record<string, unknown> {
  return { method: 'ocr.recognize', params: buildOcrRecognizeParams({ inputUploadIds: uploadIds.value.length ? uploadIds.value : ['<upload_id>'], exportType: exportType.value,
    outputPath: outputPath.value, outputDir: outputDir.value, format: ocrFormat.value, encoding: ocrParams.encoding, quality: ocrParams.quality, language: ocrLanguage.value }) };
}
onBeforeUnmount(() => {
  actionSequence += 1; selectionGeneration += 1; capabilityGeneration += 1; clearRecognitionView();
  selectedImages.value.forEach((image) => URL.revokeObjectURL(image.previewUrl));
});
</script>

<style scoped>
.preview-card {
  overflow: hidden;
  border: 1px solid rgb(226 232 240);
  border-radius: 1rem;
  background: rgb(255 255 255 / 0.9);
  box-shadow: 0 1px 2px rgb(15 23 42 / 0.06);
}

.preview-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 0.75rem;
  border-bottom: 1px solid rgb(241 245 249);
  padding: 0.75rem 1rem;
  color: rgb(15 23 42);
  font-size: 0.875rem;
  font-weight: 700;
}

.preview-surface {
  display: flex;
  min-height: 320px;
  align-items: center;
  justify-content: center;
  background: rgb(15 23 42);
  padding: 1rem;
}

.field-label {
  display: block;
  color: rgb(100 116 139);
  font-size: 0.75rem;
  font-weight: 700;
  letter-spacing: 0.04em;
  text-transform: uppercase;
}

.field-input {
  margin-top: 0.25rem;
  width: 100%;
  border: 1px solid rgb(226 232 240);
  border-radius: 0.75rem;
  background: rgb(255 255 255);
  padding: 0.5rem 0.75rem;
  font-size: 0.875rem;
  color: rgb(30 41 59);
  font-weight: 600;
  outline: none;
}

.field-input:focus {
  border-color: rgb(34 211 238);
  box-shadow: 0 0 0 2px rgb(207 250 254);
}

.result-summary {
  border: 1px solid rgb(186 230 253);
  border-radius: 0.875rem;
  background: rgb(240 249 255);
  padding: 0.875rem;
  box-shadow: 0 1px 2px rgb(15 23 42 / 0.05);
}

.thumbnail-button {
  display: flex;
  min-width: 0;
  cursor: pointer;
  align-items: center;
  gap: 0.625rem;
  border: 1px solid rgb(226 232 240);
  border-radius: 0.75rem;
  background: rgb(255 255 255);
  padding: 0.5rem;
  color: rgb(51 65 85);
  font-size: 0.75rem;
  font-weight: 700;
}

.thumbnail-button-active {
  border-color: rgb(34 211 238);
  background: rgb(236 254 255);
  color: rgb(22 78 99);
}

.primary-button,
.secondary-button {
  display: inline-flex;
  cursor: pointer;
  align-items: center;
  justify-content: center;
  border: 1px solid rgb(226 232 240);
  border-radius: 0.75rem;
  background: rgb(255 255 255);
  padding: 0.5rem 0.75rem;
  color: rgb(51 65 85);
  font-size: 0.875rem;
  font-weight: 700;
}

.primary-button {
  border-color: rgb(8 145 178);
  background: rgb(8 145 178);
  color: rgb(255 255 255);
}

.secondary-button:hover {
  border-color: rgb(103 232 249);
  color: rgb(14 116 144);
}

.primary-button:disabled,
.secondary-button:disabled {
  cursor: not-allowed;
  opacity: 0.5;
}
</style>
