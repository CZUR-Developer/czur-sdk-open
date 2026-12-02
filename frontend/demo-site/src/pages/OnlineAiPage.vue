<template>
  <SectionPanel :title="t('pages.onlineAi.title')" :description="t('pages.onlineAi.subtitle')">
    <template #actions>
      <button type="button" class="secondary-button" :disabled="loadingCatalog || !authSessionState.sessionToken" @click="refreshCatalog">
        {{ t('actions.refresh') }}
      </button>
    </template>

    <div role="tablist" :aria-label="t('pages.onlineAi.categories')" class="grid grid-cols-3 gap-1 rounded-2xl bg-slate-100 p-1 sm:gap-2">
      <button
        v-for="(tab, index) in tabs" :id="`online-ai-tab-${tab}`" :key="tab" type="button" role="tab"
        aria-controls="online-ai-panel" :aria-selected="group === tab" :tabindex="group === tab ? 0 : -1"
        class="min-w-0 break-words rounded-xl px-1 py-3 text-xs font-semibold sm:px-4 sm:text-sm"
        :class="group === tab ? 'bg-white text-cyan-900 shadow-sm' : 'text-slate-600 hover:text-slate-900'"
        @click="group = tab" @keydown.left.prevent="focusTab(index - 1)" @keydown.right.prevent="focusTab(index + 1)"
        @keydown.home.prevent="focusTab(0)" @keydown.end.prevent="focusTab(tabs.length - 1)"
      >{{ t(`pages.onlineAi.tabs.${tab}`) }}</button>
    </div>

    <div id="online-ai-panel" role="tabpanel" :aria-labelledby="`online-ai-tab-${group}`" class="mt-5 space-y-5">
      <div class="grid gap-3 rounded-2xl border border-slate-200 bg-white p-4 sm:grid-cols-2 xl:grid-cols-[1fr_1fr_auto] xl:items-end">
        <label class="field-label">
          {{ t('pages.onlineAi.capability') }}
          <select v-model="selected[group]" class="field-input" data-testid="online-ai-capability">
            <option v-for="code in ONLINE_AI_GROUPS[group]" :key="code" :value="code">
              {{ capabilityLabel(code) }}{{ catalogReady && !catalog.get(code)?.available ? ` · ${t('pages.onlineAi.unavailable')}` : '' }}
            </option>
          </select>
        </label>
        <div class="min-w-0">
          <span class="field-label">{{ t('pages.onlineAi.input') }}</span>
          <label class="secondary-button file-button max-w-full">
            <span class="truncate">{{ file?.name || t('pages.onlineAi.chooseImage') }}</span>
            <input type="file" accept="image/*" class="sr-only" :disabled="locked" @change="chooseImage" />
          </label>
        </div>
        <button type="button" class="primary-button min-w-32 justify-center" data-testid="online-ai-run" :disabled="!canStart" @click="startRun">
          {{ t(current?.unknown && group !== 'images' ? 'pages.onlineAi.retry' : current?.task || current?.unknown ? 'pages.onlineAi.runAgain' : 'pages.onlineAi.run') }}
        </button>
        <label v-if="capability === 'picture_translation'" class="field-label">
          {{ t('pages.onlineAi.targetLanguage') }}
          <select v-model="targetLanguage" class="field-input">
            <option v-for="language in ['zh', 'cht', 'en', 'fra', 'spa', 'ara', 'ru', 'pt', 'de', 'jp', 'kor']" :key="language" :value="language">
              {{ t(`pages.onlineAi.languages.${language}`) }}
            </option>
          </select>
        </label>
        <div class="space-y-1 text-xs text-slate-600 sm:col-span-2 xl:col-span-3">
          <p>{{ t('pages.onlineAi.uploadNotice') }}</p>
          <p v-if="!authSessionState.sessionToken">
            <RouterLink class="font-semibold text-cyan-800 underline" to="/connection-auth">{{ t('pages.onlineAi.bindKey') }}</RouterLink>
          </p>
          <p v-else-if="loadingCatalog">{{ t('common.loading') }}</p>
          <p v-else-if="catalogReady && !availability?.available" class="text-amber-800">{{ availability?.reason || t('pages.onlineAi.unavailableHint') }}</p>
          <p v-else-if="availability?.pointCost !== undefined">{{ t('pages.onlineAi.pointCost', { cost: availability.pointCost }) }}</p>
          <p v-if="catalogError" role="alert" class="text-rose-700">{{ catalogError }}</p>
        </div>
      </div>

      <div v-if="active || current" class="flex flex-wrap items-center gap-x-4 gap-y-2 rounded-xl border border-slate-200 bg-slate-50 p-3 text-sm" aria-live="polite">
        <strong>{{ capabilityLabel((active || current)!.capability) }}</strong>
        <span>{{ stateLabel(active || current) }}</span>
        <span v-if="typeof (active || current)?.task?.progress === 'number'" class="tabular-nums">{{ (active || current)!.task!.progress }}%</span>
        <template v-if="active?.taskId && !isOnlineTaskTerminal(active.task)">
          <button type="button" class="secondary-button" :disabled="busy" @click="queryTask">{{ t('pages.ocrRecognition.queryTask') }}</button>
          <button type="button" class="secondary-button" :disabled="busy" @click="cancelTask">{{ t('pages.ocrRecognition.cancelLocalWait') }}</button>
        </template>
        <template v-if="active?.unknown && ONLINE_AI_GROUPS.images.includes(active.capability)">
          <button type="button" class="secondary-button" @click="activeKey = ''">{{ t('pages.onlineAi.clearUncertain') }}</button>
        </template>
        <p v-if="(active || current)?.unknown && ONLINE_AI_GROUPS.images.includes((active || current)!.capability)" class="basis-full text-amber-800">{{ t('pages.onlineAi.uncertainImage') }}</p>
        <p v-if="(active || current)?.error" role="alert" class="basis-full text-rose-700">{{ (active || current)?.error }}</p>
        <p v-if="(active || current)?.task?.status === 'cancelled'" class="basis-full text-amber-800">{{ t('pages.onlineAi.cancelNotice') }}</p>
      </div>

      <OnlineAiRecognition
        v-if="group !== 'images' && completed" :key="completed" :kind="group" :payload="payload"
        :source-url="sourceUrl" :width="size.width" :height="size.height" :assets="assets" @download="downloadAsset"
      />
      <div v-else class="grid gap-4 lg:grid-cols-2">
        <article class="min-w-0 rounded-2xl border border-slate-200 bg-white p-4">
          <h3 class="mb-3 text-sm font-semibold text-slate-800">{{ t('pages.onlineAi.original') }}</h3>
          <div class="online-ai-preview">
            <img v-if="sourceUrl" :src="sourceUrl" :alt="t('pages.onlineAi.original')" @load="measure" />
            <p v-else class="p-4 text-center text-sm text-slate-500">{{ t('pages.onlineAi.chooseImage') }}</p>
          </div>
        </article>
        <article class="min-w-0 rounded-2xl border border-slate-200 bg-white p-4">
          <h3 class="mb-3 text-sm font-semibold text-slate-800">{{ t('pages.onlineAi.result') }}</h3>
          <div class="online-ai-preview">
            <button v-if="resultImage?.objectUrl" type="button" class="block w-full" @click="openImageViewer({ src: resultImage.objectUrl, title: capabilityLabel(capability) })">
              <img :src="resultImage.objectUrl" :alt="t('pages.onlineAi.result')" data-testid="online-ai-result-image" />
            </button>
            <p v-else class="p-4 text-center text-sm text-slate-500">{{ t(assetLoading ? 'common.loading' : completed ? 'pages.onlineAi.noPreview' : 'pages.onlineAi.waiting') }}</p>
          </div>
          <button v-if="resultImage" type="button" class="secondary-button mt-3" @click="downloadAsset(resultImage)">{{ t('pages.ocrRecognition.downloadArtifact') }}</button>
        </article>
      </div>

      <p v-if="assetError" role="alert" class="text-sm text-rose-700">{{ assetError }}</p>
      <details v-if="current?.response" :open="group === 'images' && Boolean(completed)">
        <summary class="cursor-pointer rounded-xl bg-slate-100 p-3 text-sm font-semibold text-slate-700">{{ t('common.rawJson') }}</summary>
        <JsonPanel class="mt-3" :title="t('common.response')" :payload="JSON.stringify(current.response, null, 2)" />
      </details>
    </div>
  </SectionPanel>
</template>

<script setup lang="ts">
import { computed, defineAsyncComponent, onBeforeUnmount, reactive, ref, watch } from 'vue';
import { useI18n } from 'vue-i18n';
import JsonPanel from '../components/blocks/JsonPanel.vue';
import SectionPanel from '../components/blocks/SectionPanel.vue';
import type { OcrAssetPreview } from '../components/blocks/OnlineOcrResult.vue';
import { authSessionState, sendBoundCommand } from '../services/auth-session';
import { closeImageViewer, openImageViewer } from '../services/image-viewer';
import { buildAssetApiUrl, createRequestId, isOkResponse } from '../services/protocol';
import { isOnlineTaskTerminal, resolveOcrAssetUrl } from '../utils/ocr-online.js';
import { ONLINE_AI_GROUPS, buildOnlineAiCommand, onlineAiAvailability, onlineAiTaskMethods } from '../utils/online-ai-demo.js';

const OnlineAiRecognition = defineAsyncComponent(() => import('../components/blocks/OnlineAiRecognition.vue'));
const { t } = useI18n();
type Group = keyof typeof ONLINE_AI_GROUPS;
type Task = Record<string, unknown>;
type Run = { capability: string; requestId: string; taskId: string; task?: Task; response?: unknown; error?: string; unknown?: boolean };
type Availability = { available: boolean; reason?: string; pointCost?: number; maxInputBytes?: number };
const tabs = Object.keys(ONLINE_AI_GROUPS) as Group[];
const group = ref<Group>('general');
const selected = reactive<Record<Group, string>>({ general: ONLINE_AI_GROUPS.general[0], documents: ONLINE_AI_GROUPS.documents[0], images: ONLINE_AI_GROUPS.images[0] });
const targetLanguage = ref('zh');
const file = ref<File>();
const sourceUrl = ref('');
const size = reactive({ width: 0, height: 0 });
const catalog = ref(new Map<string, Availability>());
const loadingCatalog = ref(false);
const catalogReady = ref(false);
const catalogError = ref('');
const runs = reactive<Record<string, Run>>({});
const activeKey = ref('');
const busy = ref(false);
const assets = ref<OcrAssetPreview[]>([]);
const assetLoading = ref(false);
const assetError = ref('');
let uploadId = '';
let scope = 0;
let catalogRevision = 0;
let timer: ReturnType<typeof setTimeout> | undefined;
let assetController: AbortController | undefined;
let uploadController: AbortController | undefined;

const capability = computed(() => selected[group.value]);
const viewKey = computed(() => capability.value === 'picture_translation' ? `picture_translation:${targetLanguage.value}` : capability.value);
const availability = computed(() => catalog.value.get(capability.value));
const active = computed(() => runs[activeKey.value]);
const current = computed(() => runs[viewKey.value]);
const locked = computed(() => busy.value || Boolean(active.value && !isOnlineTaskTerminal(active.value.task)));
const canStart = computed(() => Boolean(file.value && authSessionState.sessionToken && availability.value?.available &&
  !loadingCatalog.value && !busy.value && (!locked.value || (active.value?.unknown && activeKey.value === viewKey.value && group.value !== 'images'))));
const completed = computed(() => current.value?.task?.status === 'completed' ? current.value.taskId : '');
const payload = computed(() => record(current.value?.task?.result));
const resultImage = computed(() => assets.value.find(asset => asset.contentType.startsWith('image/')));

function record(value: unknown): Task {
  return value && typeof value === 'object' && !Array.isArray(value) ? value as Task : {};
}
function string(value: unknown): string { return typeof value === 'string' ? value : ''; }
function errorText(error: unknown): string { return error instanceof Error ? error.message : t('common.loadFailed'); }
function capabilityLabel(code: string): string { return t(`pages.onlineAi.names.${code}`); }
function stateLabel(run?: Run): string {
  if (!run) return '';
  const status = string(run.task?.status);
  const key = ({ queued: 'pending', running: 'pending', completed: 'success', failed: 'failed', cancelled: 'cancelled' } as Record<string, string>)[status];
  return t(`pages.onlineAi.${key || (run.unknown ? 'uncertain' : 'submitting')}`);
}
function focusTab(index: number): void {
  group.value = tabs[(index + tabs.length) % tabs.length];
  document.getElementById(`online-ai-tab-${group.value}`)?.focus();
}
function measure(event: Event): void {
  const image = event.target as HTMLImageElement;
  if (image.src === sourceUrl.value) { size.width = image.naturalWidth; size.height = image.naturalHeight; }
}

async function refreshCatalog(): Promise<void> {
  const revision = ++catalogRevision;
  loadingCatalog.value = true;
  catalogReady.value = false;
  catalog.value = new Map();
  catalogError.value = '';
  try {
    const responses = await Promise.allSettled([
      sendBoundCommand('ocr.online_capabilities'),
      sendBoundCommand('image.enhance_capabilities'),
    ]);
    if (revision !== catalogRevision) return;
    const errors: string[] = [];
    const data = responses.map(response => {
      if (response.status === 'rejected') { errors.push(errorText(response.reason)); return {}; }
      if (!isOkResponse(response.value)) { errors.push(response.value.message); return {}; }
      return record(response.value.data);
    });
    catalog.value = onlineAiAvailability(data[0], data[1]);
    catalogError.value = [...new Set(errors)].join(' · ');
    catalogReady.value = true;
  } finally {
    if (revision === catalogRevision) loadingCatalog.value = false;
  }
}
function stopPoll(): void { clearTimeout(timer); timer = undefined; }
function resetRuns(): void {
  ++scope;
  stopPoll();
  uploadController?.abort();
  uploadId = '';
  activeKey.value = '';
  busy.value = false;
  Object.keys(runs).forEach(key => delete runs[key]);
}
function chooseImage(event: Event): void {
  const input = event.target as HTMLInputElement;
  const image = input.files?.[0];
  input.value = '';
  if (!image || locked.value) return;
  resetRuns();
  if (sourceUrl.value) URL.revokeObjectURL(sourceUrl.value);
  file.value = image;
  size.width = size.height = 0;
  sourceUrl.value = URL.createObjectURL(image);
}
async function upload(image: File, session: string): Promise<string> {
  const body = new FormData();
  body.append('file', image);
  uploadController = new AbortController();
  const response = await fetch(buildAssetApiUrl('/api/uploads/images'), {
    method: 'POST', headers: { Authorization: `Bearer ${session}` }, body, signal: uploadController.signal, redirect: 'error',
  });
  const data = record(await response.json());
  if (!response.ok || !string(data.upload_id)) throw new Error(string(data.message) || t('pages.imageProcessing.uploadIdMissing'));
  return string(data.upload_id);
}
function applyTask(run: Run, value: unknown): boolean {
  const task = record(value);
  if (!string(task.task_id) && !string(task.status)) return false;
  run.taskId ||= string(task.task_id);
  if (task.status === 'completed' && !ONLINE_AI_GROUPS.images.includes(run.capability) && task.result_schema_version !== '1.0') {
    run.task = { ...task, status: 'failed' };
    run.error = t('pages.ocrRecognition.unsupportedSchema');
  } else {
    run.task = task;
  }
  run.unknown = false;
  const steps = Array.isArray(task.steps) ? task.steps.map(record) : [];
  if (task.status === 'failed') run.error = string(task.error) || string(steps.find(step => step.status === 'failed')?.message) ||
    string(task.message) || t('pages.onlineAi.failed');
  return true;
}
function schedulePoll(): void {
  stopPoll();
  if (active.value?.taskId && !isOnlineTaskTerminal(active.value.task)) timer = setTimeout(queryTask, 900);
}
async function startRun(): Promise<void> {
  const image = file.value;
  if (!image || !canStart.value) return;
  const key = viewKey.value;
  const code = capability.value;
  const selectedLanguage = targetLanguage.value;
  const epoch = scope;
  const session = authSessionState.sessionToken;
  const previous = runs[key];
  runs[key] = previous?.unknown && !ONLINE_AI_GROUPS.images.includes(code) ? previous : {
    capability: code, taskId: '', requestId: globalThis.crypto?.randomUUID?.() ?? createRequestId('online-ai'),
  };
  const run = runs[key];
  activeKey.value = key;
  busy.value = true;
  run.error = '';
  let sent = false;
  try {
    const limit = availability.value?.maxInputBytes;
    if (limit && image.size > limit) throw new Error(t('pages.onlineAi.tooLarge', { mib: (limit / 1048576).toFixed(1) }));
    const uploaded = uploadId || await upload(image, session);
    if (epoch !== scope) return;
    uploadId = uploaded;
    const request = buildOnlineAiCommand(code, uploaded, run.requestId, selectedLanguage);
    sent = true;
    const response = await sendBoundCommand(request.method, { params: request.params });
    if (epoch !== scope) return;
    run.response = response;
    const data = record(response.data);
    run.taskId = string(data.task_id);
    applyTask(run, data.task);
    if (!isOkResponse(response)) {
      run.unknown = false;
      run.error ||= response.message;
    } else if (!run.taskId && !isOnlineTaskTerminal(run.task)) {
      throw new Error(t('pages.onlineAi.uncertain'));
    }
    if (!run.taskId || isOnlineTaskTerminal(run.task)) activeKey.value = '';
  } catch (error) {
    if (epoch !== scope) return;
    run.error = errorText(error);
    run.unknown = sent;
    if (!sent) activeKey.value = '';
  } finally {
    if (epoch === scope) { busy.value = false; schedulePoll(); }
  }
}
async function updateTask(cancel: boolean): Promise<void> {
  const run = active.value;
  if (!run?.taskId || busy.value || isOnlineTaskTerminal(run.task)) return;
  stopPoll();
  const epoch = scope;
  busy.value = true;
  let retry = false;
  try {
    const methods = onlineAiTaskMethods(run.capability);
    const response = await sendBoundCommand(cancel ? methods.cancel : methods.get, { params: { task_id: run.taskId } });
    if (epoch !== scope) return;
    run.response = response;
    run.error = '';
    applyTask(run, record(response.data).task);
    if (!isOkResponse(response)) run.error ||= response.message;
    if (isOnlineTaskTerminal(run.task)) activeKey.value = '';
    else retry = isOkResponse(response);
  } catch (error) {
    if (epoch === scope) run.error = errorText(error);
  } finally {
    if (epoch === scope) { busy.value = false; if (retry) schedulePoll(); }
  }
}
function queryTask(): void { void updateTask(false); }
function cancelTask(): void { void updateTask(true); }

function clearAssets(): void {
  assetController?.abort();
  assetController = undefined;
  if (assets.value.some(asset => asset.objectUrl)) closeImageViewer();
  assets.value.forEach(asset => { if (asset.objectUrl) URL.revokeObjectURL(asset.objectUrl); });
  assets.value = [];
  assetLoading.value = false;
  assetError.value = '';
}
async function loadAssets(): Promise<void> {
  clearAssets();
  const task = current.value?.task;
  if (!completed.value || !Array.isArray(task?.assets)) return;
  const session = authSessionState.sessionToken;
  const controller = new AbortController();
  assetController = controller;
  assets.value = task.assets.map(record).flatMap(asset => {
    const url = resolveOcrAssetUrl(string(asset.download_url) || string(asset.url), buildAssetApiUrl('/'));
    if (!url) return [];
    return [{
      id: string(asset.asset_id) || url, name: string(asset.path).split(/[\\/]/).pop() || 'result',
      kind: string(asset.kind), contentType: string(asset.content_type), url, objectUrl: '', text: '',
    }];
  });
  assetLoading.value = true;
  await Promise.all(assets.value.filter(asset => /^image\/(png|jpeg|jpg|webp|bmp|gif)(;|$)/i.test(asset.contentType)).map(async asset => {
    try {
      const response = await fetch(asset.url, { headers: { Authorization: `Bearer ${session}` }, signal: controller.signal, redirect: 'error' });
      if (!response.ok) throw new Error(String(response.status));
      const blob = await response.blob();
      if (!controller.signal.aborted) asset.objectUrl = URL.createObjectURL(blob);
    } catch (error) { if (!controller.signal.aborted) assetError.value = errorText(error); }
  }));
  if (!controller.signal.aborted) assetLoading.value = false;
}
async function downloadAsset(asset: OcrAssetPreview): Promise<void> {
  const session = authSessionState.sessionToken;
  const epoch = scope;
  if (!session || !asset.url) return;
  try {
    const response = await fetch(asset.url, { headers: { Authorization: `Bearer ${session}` }, redirect: 'error' });
    if (!response.ok) throw new Error(String(response.status));
    const blob = await response.blob();
    if (epoch !== scope) return;
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a'); link.href = url; link.download = asset.name; link.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  } catch (error) { if (epoch === scope) assetError.value = errorText(error); }
}

watch(completed, loadAssets);
watch(() => authSessionState.sessionToken, session => {
  resetRuns();
  clearAssets();
  ++catalogRevision;
  catalog.value = new Map();
  catalogReady.value = false;
  loadingCatalog.value = false;
  catalogError.value = '';
  if (session) void refreshCatalog();
}, { immediate: true });
onBeforeUnmount(() => {
  ++catalogRevision;
  resetRuns();
  clearAssets();
  closeImageViewer();
  if (sourceUrl.value) URL.revokeObjectURL(sourceUrl.value);
});
</script>

<style scoped>
.field-label {
  display: block;
  min-width: 0;
  color: #475569;
  font-size: 0.75rem;
  font-weight: 700;
}

.field-input {
  display: block;
  width: 100%;
  min-width: 0;
  max-width: 100%;
  min-height: 2.5rem;
  margin-top: 0.25rem;
  border: 1px solid #cbd5e1;
  border-radius: 0.75rem;
  background: #fff;
  padding: 0.5rem 0.75rem;
  color: #1e293b;
  font-size: 0.875rem;
}

.primary-button,
.secondary-button,
:deep(.secondary-button) {
  display: inline-flex;
  min-height: 2.5rem;
  align-items: center;
  justify-content: center;
  border: 1px solid #cbd5e1;
  border-radius: 0.75rem;
  background: #fff;
  padding: 0.5rem 0.75rem;
  color: #334155;
  font-size: 0.875rem;
  font-weight: 700;
  cursor: pointer;
}

.primary-button {
  border-color: #0e7490;
  background: #0e7490;
  color: #fff;
}

.primary-button:hover:not(:disabled) { background: #155e75; }
.secondary-button:hover:not(:disabled), :deep(.secondary-button:hover:not(:disabled)) { border-color: #0e7490; }
.primary-button:disabled, .secondary-button:disabled, .file-button:has(input:disabled) { cursor: not-allowed; opacity: 0.55; }
.file-button { min-width: 0; margin-top: 0.25rem; }
.file-button:has(input:focus-visible) { outline: 2px solid #0e7490; outline-offset: 2px; }

.online-ai-preview { display: grid; min-height: 220px; place-items: center; overflow: hidden; border-radius: 0.75rem; background: #f1f5f9; }
.online-ai-preview img { display: block; width: 100%; max-height: 26rem; object-fit: contain; }
</style>
