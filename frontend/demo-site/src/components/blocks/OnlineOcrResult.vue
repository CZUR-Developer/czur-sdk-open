<template>
  <div class="space-y-4">
    <div v-if="fields.length" class="overflow-auto rounded-xl border border-slate-200">
      <table class="w-full text-left text-sm">
        <thead class="bg-slate-50 text-slate-500"><tr><th class="p-3">{{ t('pages.ocrRecognition.field') }}</th><th class="p-3">{{ t('labels.value') }}</th></tr></thead>
        <tbody><tr v-for="(field, index) in fields" :key="index" class="border-t border-slate-100">
          <th class="p-3 font-medium">{{ field.label || field.name || field.key || index + 1 }}</th><td class="whitespace-pre-wrap p-3">{{ displayValue(field.value) }}</td>
        </tr></tbody>
      </table>
    </div>
    <div v-for="(formula, index) in formulas" :key="`formula-${index}`" class="overflow-auto rounded-xl border border-slate-200 bg-white p-4">
      <div class="recognition-content" v-html="renderOcrFormula(formula.latex || formula.text || '')" />
      <pre class="mt-2 whitespace-pre-wrap break-all text-xs text-slate-500">{{ formula.latex || formula.text }}</pre>
    </div>
    <div v-for="(table, index) in tables" :key="`table-${index}`" class="overflow-auto rounded-xl border border-slate-200">
      <table class="w-full border-collapse text-sm"><tbody>
        <tr v-for="(row, rowIndex) in table.matrix" :key="rowIndex">
          <td v-for="(cell, cellIndex) in row" :key="cellIndex" class="border border-slate-200 p-2 whitespace-pre-wrap">{{ displayValue(cell) }}</td>
        </tr>
      </tbody></table>
    </div>
    <div v-for="(question, index) in questions" :key="`question-${index}`" class="rounded-xl border border-slate-200 bg-white p-4">
      <p class="mb-2 text-xs font-semibold text-slate-500">{{ t('pages.ocrRecognition.questionNumber', { index: index + 1 }) }}</p>
      <div class="recognition-content" v-html="renderOcrMarkdown(question.stem || question.text || question.content || '')" />
      <ul v-if="questionOptions(question.options).length" class="mt-2 space-y-1 text-sm text-slate-700">
        <li v-for="(option, optionIndex) in questionOptions(question.options)" :key="optionIndex" class="recognition-content" v-html="renderOcrMarkdown(option)" />
      </ul>
      <p v-if="question.answer" class="mt-2 whitespace-pre-wrap text-sm"><strong>{{ t('pages.ocrRecognition.answer') }}: </strong>{{ displayValue(question.answer) }}</p>
      <div v-if="question.analysis" class="mt-2 text-sm"><strong>{{ t('pages.ocrRecognition.analysis') }}: </strong><div class="recognition-content" v-html="renderOcrMarkdown(displayValue(question.analysis))" /></div>
      <div v-for="(formula, formulaIndex) in records(question.formulas)" :key="formulaIndex" class="recognition-content overflow-auto" v-html="renderOcrFormula(formula.latex || formula.text || '')" />
    </div>
    <div v-if="paragraphs.length" class="space-y-3">
      <article v-for="(paragraph, index) in paragraphs" :key="index" class="rounded-xl border border-slate-200 p-3">
        <p class="whitespace-pre-wrap text-sm text-slate-500">{{ paragraph.sourceText }}</p>
        <p class="mt-2 whitespace-pre-wrap text-sm font-medium text-slate-800">{{ paragraph.translatedText }}</p>
      </article>
    </div>
    <div v-if="documentText" class="recognition-content max-h-[600px] overflow-auto rounded-xl border border-slate-200 bg-white p-4" v-html="renderOcrMarkdown(documentText)" />
    <p v-else-if="payload.fullText && !paragraphs.length && !questions.length" class="whitespace-pre-wrap break-words rounded-xl bg-slate-50 p-4 text-sm text-slate-700">{{ payload.fullText }}</p>
    <p v-if="!hasReadableContent" class="text-sm text-slate-500">{{ t('pages.ocrRecognition.noReadableResult') }}</p>
    <div v-if="assets.length" class="grid gap-3 sm:grid-cols-2">
      <article v-for="asset in assets" :key="asset.id" class="min-w-0 rounded-xl border border-slate-200 bg-white p-3">
        <p class="truncate text-xs font-semibold text-slate-600">{{ asset.kind || asset.name || asset.id }}</p>
        <button v-if="asset.objectUrl" type="button" class="mt-2 block w-full" @click="openImageViewer({ src: asset.objectUrl, title: asset.kind || asset.name || asset.id })">
          <img :src="asset.objectUrl" :alt="asset.kind || asset.name || asset.id" class="max-h-64 w-full object-contain" />
        </button>
        <button type="button" class="secondary-button mt-3 w-full justify-center" :disabled="!asset.url" @click="emit('download', asset)">{{ t('pages.ocrRecognition.downloadArtifact') }}</button>
      </article>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue';
import { useI18n } from 'vue-i18n';
import 'katex/dist/katex.min.css';
import { openImageViewer } from '../../services/image-viewer';
import { renderOcrFormula, renderOcrMarkdown } from '../../utils/ocr-markdown.js';

export interface OcrAssetPreview {
  id: string; name: string; kind: string; contentType: string; url: string; objectUrl: string; text: string;
}
const props = defineProps<{ payload: Record<string, unknown>; assets: OcrAssetPreview[] }>();
const emit = defineEmits<{ download: [asset: OcrAssetPreview] }>();
const { t } = useI18n();
const records = (value: unknown): Record<string, any>[] => Array.isArray(value) ? value.filter((item) => item !== null && typeof item === 'object') : [];
const fields = computed(() => [...records(props.payload.fields), ...records(props.payload.unmappedFields)]);
const formulas = computed(() => records(props.payload.formulas));
const tables = computed(() => records(props.payload.tables).filter((table) => Array.isArray(table.matrix)));
const questions = computed(() => records(props.payload.questions));
const paragraphs = computed(() => records(props.payload.paragraphs));
const documentText = computed(() => {
  if (typeof props.payload.markdown === 'string') return props.payload.markdown;
  return props.assets.find((asset) => asset.contentType.includes('markdown') || /markdown|\.md$/i.test(asset.kind || asset.name))?.text || '';
});
const hasReadableContent = computed(() => Boolean(fields.value.length || formulas.value.length || tables.value.length || questions.value.length || paragraphs.value.length || documentText.value || props.payload.fullText || props.assets.length));
function questionOptions(value: unknown): string[] {
  if (Array.isArray(value)) return value.map(displayValue).filter(Boolean);
  if (value !== null && typeof value === 'object') return Object.entries(value).map(([key, option]) => `${key}. ${displayValue(option)}`);
  return [];
}
function displayValue(value: unknown): string {
  if (value === null || value === undefined) return '';
  return typeof value === 'object' ? JSON.stringify(value) : String(value);
}
</script>

<style scoped>
.recognition-content { color: #334155; font-size: 0.875rem; line-height: 1.75; overflow-wrap: anywhere; }
.recognition-content :deep(h1), .recognition-content :deep(h2), .recognition-content :deep(h3) { margin: 1rem 0 0.5rem; font-weight: 700; }
.recognition-content :deep(p) { margin: 0.5rem 0; }
.recognition-content :deep(a) { color: #0e7490; text-decoration: underline; }
.recognition-content :deep(table) { border-collapse: collapse; }
.recognition-content :deep(td), .recognition-content :deep(th) { border: 1px solid #cbd5e1; padding: 0.4rem; }
.recognition-content :deep(ul), .recognition-content :deep(ol) { padding-left: 1.5rem; list-style: revert; }
.recognition-content :deep(pre) { overflow: auto; background: #f8fafc; padding: 0.75rem; }
</style>
