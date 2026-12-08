<template>
  <div class="space-y-6">
    <div class="grid gap-6 xl:grid-cols-[1.2fr_0.8fr]">
      <SectionPanel :title="t('sections.authPanel')" :description="t('common.parameters')">
        <div class="grid gap-4 xl:grid-cols-3">
          <InfoCard
            v-for="action in authActions"
            :key="action.id"
            :eyebrow="action.eyebrow"
            :title="action.title"
            :description="action.description"
            :meta="action.meta"
            :badge-label="action.state ? t(executionStateLabelKey(action.state)) : undefined"
            :badge-tone="action.state ? executionStateTone(action.state) : 'neutral'"
          >
            <template #footer>
              <StatusPill
                :label="t(action.id === 'validate' ? 'actions.healthCheck' : action.id === 'refresh' ? 'actions.refresh' : 'actions.getContext')"
                :tone="action.tone ?? 'neutral'"
              />
            </template>
          </InfoCard>
        </div>

        <div class="mt-4">
          <KeyValueGrid :items="authFormItems" />
        </div>
      </SectionPanel>

      <SectionPanel :title="t('sections.authContext')" :description="t('common.results')">
        <KeyValueGrid :items="authContextItems" />
      </SectionPanel>
    </div>

    <SectionPanel :title="t('sections.authFailures')" :description="t('common.recentErrors')">
      <div class="grid gap-4 xl:grid-cols-3">
        <InfoCard
          v-for="error in authFailureItems"
          :key="error.id"
          :eyebrow="error.method"
          :title="error.name"
          :description="error.message"
          :meta="`${error.occurredAt} · ${error.traceId}`"
          :badge-label="error.code"
          badge-tone="danger"
        />
      </div>
    </SectionPanel>
  </div>
</template>

<script setup lang="ts">
import { computed } from 'vue';
import { useI18n } from 'vue-i18n';

import KeyValueGrid from '../components/blocks/KeyValueGrid.vue';
import SectionPanel from '../components/blocks/SectionPanel.vue';
import InfoCard from '../components/cards/InfoCard.vue';
import StatusPill from '../components/cards/StatusPill.vue';
import { authSessionState } from '../services/auth-session';
import { deviceVideoState } from '../services/device-video';
import { runtimeRecordState } from '../services/runtime-records';
import type { ExecutionState } from '../types/demo';
import { executionStateLabelKey, executionStateTone } from '../utils/presentation';

const { t } = useI18n();

const authActions = computed(() => [
  {
    id: 'validate',
    eyebrow: 'system.ping',
    title: t('pages.connectionAuth.commandConnectTitle'),
    description: commandLaneDescription.value,
    meta: commandLaneMeta.value,
    tone: 'primary',
    state: authSessionState.commandState,
  },
  {
    id: 'refresh',
    eyebrow: 'auth.refresh_session',
    title: t('pages.connectionAuth.sessionTokenIssueTitle'),
    description: authSessionState.sessionToken
      ? t('pages.connectionAuth.sessionTokenCached', { ttl: authSessionState.sessionExpiresIn })
      : t('pages.connectionAuth.sessionTokenIssueDescription'),
    meta: authSessionState.sessionToken ? maskSecret(authSessionState.sessionToken) : t('pages.connectionAuth.sessionTokenUnavailable'),
    tone: 'info',
    state: authSessionState.refreshState,
  },
  {
    id: 'context',
    eyebrow: t('pages.connectionAuth.contextEyebrow'),
    title: t('pages.connectionAuth.contextSnapshotTitle'),
    description: authSessionState.authContext
      ? t('pages.connectionAuth.contextResolvedDescription')
      : t('pages.connectionAuth.contextPendingDescription'),
    meta: authSessionState.authContext?.auth_scene || t('pages.connectionAuth.contextAwaitingMeta'),
    tone: 'success',
    state: authSessionState.contextState,
  },
]);

const authFormItems = computed(() => [
  {
    label: t('pages.connectionAuth.commandEndpoint'),
    value: authSessionState.connectionEndpoint,
    hint: commandLaneHint.value,
    monospace: true,
  },
  {
    label: t('pages.connectionAuth.videoEndpoint'),
    value: authSessionState.videoEndpoint,
    hint: videoLaneHint.value,
    monospace: true,
  },
  {
    label: t('labels.apiKey'),
    value: authSessionState.token ? maskSecret(authSessionState.token) : t('common.notSet'),
    monospace: true,
  },
  {
    label: 'AUTHZ_BASE_URL',
    value: runtimeDiagnosticValue('authzBaseUrlConfigured'),
    hint: t('pages.connectionAuth.authzBaseUrlHint'),
  },
  {
    label: 'IMAGE_ENHANCE_BASE_URL',
    value: runtimeDiagnosticValue('imageEnhanceBaseUrlConfigured'),
    hint: t('pages.connectionAuth.imageEnhanceBaseUrlHint'),
  },
  { label: t('labels.sessionKey'), value: authSessionState.sessionToken ? maskSecret(authSessionState.sessionToken) : t('common.notSet'), monospace: true },
  { label: t('pages.connectionAuth.commandStatus'), value: t(executionStateLabelKey(authSessionState.commandState)) },
  { label: t('pages.connectionAuth.videoStatus'), value: t(executionStateLabelKey(videoLaneState.value)) },
]);

const authContextItems = computed(() => {
  const authContext = authSessionState.authContext;
  if (!authContext) {
    return [
      { label: 'is_valid', value: t('common.false') },
      { label: t('labels.accountType'), value: t('common.notSet') },
      { label: t('labels.licenseMode'), value: t('common.notSet') },
      { label: t('labels.deviceScope'), value: t('common.notSet') },
      { label: t('labels.apiKeyRegion'), value: t('common.notSet') },
      { label: t('labels.expiresAt'), value: t('common.notSet') },
      { label: t('labels.capabilities'), value: t('common.notSet'), fullWidth: true },
    ];
  }

  const deviceScope = Array.isArray(authContext.device_scope)
    ? authContext.device_scope.map((item) => `${item.vid}:${item.pid}`).join(', ')
    : t('common.notSet');
  const capabilities = Array.isArray(authContext.capabilities)
    ? authContext.capabilities
      .filter((capability) => capability !== 'picture_translation' && capability !== 'remove_moire')
      .join(', ')
    : t('common.notSet');

  return [
    { label: 'is_valid', value: authContext.is_valid ? t('common.true') : t('common.false') },
    { label: t('labels.accountType'), value: authContext.account_type ?? t('common.notSet') },
    { label: t('labels.licenseMode'), value: authContext.license_mode ?? t('common.notSet') },
    { label: t('labels.deviceScope'), value: deviceScope || t('common.notSet') },
    { label: t('labels.apiKeyRegion'), value: authContext.region || t('common.notSet'), monospace: true },
    {
      label: t('labels.expiresAt'),
      value: typeof authContext.expires_at === 'number' && authContext.expires_at > 0 ? String(authContext.expires_at) : '0',
      monospace: true,
    },
    { label: t('labels.capabilities'), value: capabilities || t('common.notSet'), fullWidth: true },
  ];
});

const authFailureItems = computed(() =>
  runtimeRecordState.errors
    .filter((error) => error.method.startsWith('auth.') || error.method.startsWith('command.') || error.method.startsWith('system.'))
    .slice(0, 3),
);

const commandLaneDescription = computed(() => {
  if (authSessionState.commandState === 'success') {
    return t('pages.connectionAuth.commandLaneReachable');
  }
  if (authSessionState.commandState === 'running') {
    return t('pages.connectionAuth.commandLaneChecking');
  }
  if (authSessionState.commandState === 'error') {
    return authSessionState.commandErrorMessage || t('pages.connectionAuth.commandLaneFailed');
  }
  return t('pages.connectionAuth.commandLaneIdle');
});

const commandLaneMeta = computed(() => {
  if (authSessionState.commandCheckedAt) {
    return t('pages.connectionAuth.checkedAtMeta', {
      time: authSessionState.commandCheckedAt,
      latency: authSessionState.commandLatencyMs,
    });
  }
  if (authSessionState.lastConnectedAt) {
    return t('pages.connectionAuth.connectedAtMeta', { time: authSessionState.lastConnectedAt });
  }
  return t('pages.connectionAuth.waitingCommandCheck');
});

const commandLaneHint = computed(() => {
  if (authSessionState.commandState === 'error') {
    return authSessionState.commandErrorMessage || t('pages.connectionAuth.systemPingFailed');
  }
  if (authSessionState.commandCheckedAt) {
    return t('pages.connectionAuth.systemPingHint', {
      latency: authSessionState.commandLatencyMs,
      time: authSessionState.commandCheckedAt,
    });
  }
  return t('pages.connectionAuth.commandEndpointHint');
});

const videoLaneState = computed<ExecutionState>(() => {
  if (!authSessionState.sessionToken) {
    return 'blocked';
  }
  if (!deviceVideoState.streamId) {
    return 'idle';
  }
  return deviceVideoState.videoState;
});

const videoLaneHint = computed(() => {
  if (!authSessionState.sessionToken) {
    return t('pages.connectionAuth.videoSessionRequired');
  }
  if (!deviceVideoState.streamId) {
    return t('pages.connectionAuth.videoWaitingStream');
  }
  if (deviceVideoState.videoState === 'success') {
    return t('pages.connectionAuth.videoSubscribedStream', { streamId: deviceVideoState.streamId });
  }
  return t('pages.connectionAuth.videoStreamId', { streamId: deviceVideoState.streamId });
});

function maskSecret(value: string): string {
  if (!value) {
    return '';
  }
  if (value.length <= 16) {
    return value;
  }
  return `${value.slice(0, 8)}...${value.slice(-8)}`;
}

function runtimeDiagnosticValue(key: 'authzBaseUrlConfigured' | 'imageEnhanceBaseUrlConfigured'): string {
  const value = authSessionState.authDiagnostics?.[key];
  if (typeof value !== 'boolean') {
    return t('common.notSet');
  }
  return value ? t('common.true') : t('common.false');
}
</script>
