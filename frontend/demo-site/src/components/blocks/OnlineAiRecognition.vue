<template>
  <div class="space-y-4">
    <template v-if="kind === 'general'">
      <figure v-if="sourceUrl" class="min-w-0 overflow-hidden rounded-xl border border-slate-200 bg-white">
        <div class="flex flex-wrap items-center justify-between gap-2 px-3 py-2">
          <figcaption class="text-sm font-semibold text-slate-700">{{ t('pages.ocrRecognition.coordinateMap') }}</figcaption>
          <div class="flex flex-wrap items-center gap-3 text-xs">
            <label v-if="hasRegions" class="flex items-center gap-1.5">
              <input v-model="showBoxes" type="checkbox" />
              {{ t('pages.ocrRecognition.showBoxes') }}
            </label>
            <button
              type="button" class="rounded-lg border border-slate-200 bg-white px-2.5 py-1.5 font-semibold text-slate-700 hover:bg-slate-50"
              @click="openSourceViewer"
            >{{ t('pages.ocrRecognition.preview') }}</button>
          </div>
        </div>
        <div class="relative flex max-h-[28rem] justify-center overflow-hidden bg-slate-950">
          <OcrCoordinateImage
            :src="sourceUrl" :width="coordinateResult.width" :height="coordinateResult.height"
            :blocks="coordinateResult.blocks" :show-boxes="showBoxes" :selected-index="selectedIndex"
            :label="t('pages.ocrRecognition.inputImage')" @select="selectRegion" @load="measureSource"
          />
          <div v-if="showBoxes && selectedBlock?.rect" aria-hidden="true"
            class="pointer-events-none absolute inset-x-0 bottom-0 line-clamp-2 bg-slate-950/85 px-3 py-1.5 text-center text-xs text-white">
            {{ selectedBlock.text }}
          </div>
        </div>
      </figure>
      <div v-if="coordinateResult.blocks.length" class="rounded-xl border border-slate-200 bg-white">
        <p v-if="hasRegions" class="px-3 pt-2 text-xs text-slate-600">{{ t('pages.ocrRecognition.coordinateHelp') }}</p>
        <ol ref="regionList" class="max-h-60 divide-y divide-slate-100 overflow-y-auto">
          <li v-for="(block, index) in coordinateResult.blocks" :key="index">
            <button
              type="button" class="grid w-full grid-cols-[auto_minmax(0,1fr)] gap-x-2 px-3 py-2 text-left text-sm hover:bg-slate-50"
              :class="{ 'bg-amber-50 font-medium': selectedIndex === index }" :aria-pressed="selectedIndex === index"
              :data-region-index="index" @click="selectRow(index)"
            >
              <span class="font-mono text-xs text-slate-500">{{ index + 1 }}.</span>
              <span class="min-w-0 space-y-1">
                <span class="block whitespace-pre-wrap break-words">{{ block.text }}</span>
                <span v-if="block.translatedText" class="block whitespace-pre-wrap break-words text-slate-700">{{ block.translatedText }}</span>
                <span class="block font-mono text-xs text-slate-500">{{ block.rect ? formatRegion(block.rect) : t('pages.ocrRecognition.noCoordinates') }}</span>
              </span>
            </button>
          </li>
        </ol>
      </div>
      <p v-else-if="coordinateResult.fullText" class="whitespace-pre-wrap break-words rounded-xl bg-slate-50 p-4 text-sm text-slate-700">
        {{ coordinateResult.fullText }}
      </p>
    </template>
    <template v-else-if="documentFields.length">
      <div class="overflow-auto rounded-xl border border-slate-200">
        <table class="w-full text-left text-sm">
          <thead class="bg-slate-50 text-slate-600">
            <tr>
              <th scope="col" class="p-3">{{ t('pages.ocrRecognition.field') }}</th>
              <th scope="col" class="p-3">{{ t('labels.value') }}</th>
            </tr>
          </thead>
          <tbody class="divide-y divide-slate-100">
            <tr v-for="(field, index) in documentFields" :key="index">
              <th scope="row" class="p-3 text-left align-top font-medium">{{ field.label || index + 1 }}</th>
              <td class="whitespace-pre-wrap break-all p-3 align-top">{{ field.value }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </template>
    <OnlineOcrResult
      v-if="hasMoreDetail || assets.length" :payload="detailPayload" :assets="assets" @download="emit('download', $event)"
    />
    <p v-else-if="!hasPrimaryResult" class="text-sm text-slate-500">{{ t('pages.ocrRecognition.noReadableResult') }}</p>
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import OcrCoordinateImage from './OcrCoordinateImage.vue';
import OnlineOcrResult, { type OcrAssetPreview } from './OnlineOcrResult.vue';
import { closeImageViewer, imageViewerState, openImageViewer, type OcrDisplayBlock } from '../../services/image-viewer';
import { onlineAiCoordinateResult, onlineAiDocumentFields } from '../../utils/online-ai-results.js';

const props = defineProps<{
  kind: 'general' | 'documents';
  payload: Record<string, unknown>;
  sourceUrl: string;
  width: number;
  height: number;
  assets: OcrAssetPreview[];
}>();
const emit = defineEmits<{ download: [asset: OcrAssetPreview] }>();
const { t } = useI18n();
const showBoxes = ref(true);
const selectedIndex = ref(-1);
const regionList = ref<HTMLOListElement | null>(null);
const measuredSize = ref({ width: 0, height: 0 });
const coordinateResult = computed(() => onlineAiCoordinateResult(props.payload, {
  width: props.width || measuredSize.value.width, height: props.height || measuredSize.value.height,
}));
const documentFields = computed(() => props.kind === 'documents' ? onlineAiDocumentFields(props.payload) : []);
const selectedBlock = computed(() => coordinateResult.value.blocks[selectedIndex.value]);
const hasRegions = computed(() => coordinateResult.value.width > 0 && coordinateResult.value.height > 0
  && coordinateResult.value.blocks.some((block: OcrDisplayBlock) => block.rect));
const detailPayload = computed<Record<string, unknown>>(() => {
  if (props.kind !== 'general') return {};
  const { formulas, tables, questions } = coordinateResult.value.payload;
  return { formulas, tables, questions };
});
const hasMoreDetail = computed(() => Object.values(detailPayload.value).some((value) => Array.isArray(value) && value.length > 0));
const hasPrimaryResult = computed(() => props.kind === 'documents'
  ? documentFields.value.length > 0
  : coordinateResult.value.blocks.length > 0 || Boolean(coordinateResult.value.fullText));

function formatRegion(rect: NonNullable<OcrDisplayBlock['rect']>) {
  return `${Math.round(rect.x)}, ${Math.round(rect.y)} · ${Math.round(rect.width)} × ${Math.round(rect.height)}`;
}

function measureSource(event: Event) {
  const image = event.target;
  if (image instanceof HTMLImageElement && image.src === props.sourceUrl) {
    measuredSize.value = { width: image.naturalWidth, height: image.naturalHeight };
  }
}

function selectRow(index: number) {
  selectedIndex.value = index;
  if (imageViewerState.src === props.sourceUrl && imageViewerState.ocr) imageViewerState.ocr.selectedIndex = index;
}

function selectRegion(index: number) {
  selectRow(index);
  void nextTick(() => {
    const list = regionList.value;
    const row = list?.querySelector<HTMLElement>(`[data-region-index="${index}"]`);
    if (!list || !row) return;
    const frame = list.getBoundingClientRect();
    const region = row.getBoundingClientRect();
    if (region.top < frame.top) list.scrollTop += region.top - frame.top;
    else if (region.bottom > frame.bottom) list.scrollTop += region.bottom - frame.bottom;
  });
}

function openSourceViewer() {
  openImageViewer({
    src: props.sourceUrl,
    title: t('pages.ocrRecognition.inputImage'),
    ocr: hasRegions.value ? {
      width: coordinateResult.value.width, height: coordinateResult.value.height,
      blocks: coordinateResult.value.blocks, selectedIndex: selectedIndex.value, onSelect: selectRegion,
    } : undefined,
  });
}

function closeSourceViewer(source: string) {
  if (imageViewerState.open && source && imageViewerState.src === source) closeImageViewer();
}

watch([() => props.sourceUrl, () => props.payload, () => props.kind], (current, previous) => {
  closeSourceViewer(previous?.[0] || '');
  if (current[0] !== previous?.[0]) measuredSize.value = { width: 0, height: 0 };
  selectedIndex.value = coordinateResult.value.blocks.findIndex((block: OcrDisplayBlock) => block.rect);
}, { immediate: true });
onBeforeUnmount(() => closeSourceViewer(props.sourceUrl));
</script>
