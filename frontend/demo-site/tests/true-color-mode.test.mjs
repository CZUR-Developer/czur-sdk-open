import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import test from 'node:test';
import { transformWithEsbuild } from 'vite';

const serviceUrl = new URL('../src/services/device-video.ts', import.meta.url);
let nextHarnessId = 0;
const ok = (data = {}) => ({ code: 0, message: 'ok', data });
const dataModule = (source) => `data:text/javascript;base64,${Buffer.from(source).toString('base64')}`;

// Execute the actual TS service, with only its transport and recording boundaries
// replaced. Vite's existing transpiler keeps these tests runnable on Node 20.
async function createHarness(context, features = { true_color_mode: true }) {
  const key = `__trueColorTest${++nextHarnessId}`;
  const harness = {
    features,
    commands: [],
    alerts: [],
    events: [],
    onSwitch: (params) => ok({ ...params, applied: true }),
    onClose: () => ok({ closed: true }),
    onOpen: () => ok({ opened: true, features: harness.features, resolutions: [] }),
  };
  harness.send = async (method, options = {}) => {
    const params = options.params ?? {};
    harness.commands.push({ method, params });
    if (method === 'device.switchTrueColorMode') return harness.onSwitch(params);
    if (method === 'device.close') return harness.onClose(params);
    if (method === 'device.get') return ok({ features: harness.features, resolutions: [] });
    if (method === 'device.open') return harness.onOpen(params);
    throw new Error(`unexpected command: ${method}`);
  };
  globalThis[key] = harness;
  context.after(() => { delete globalThis[key]; });
  const modules = {
    vue: import.meta.resolve('vue'),
    './auth-session': dataModule(`export const sendBoundCommand = (...args) => globalThis.${key}.send(...args);`),
    './protocol': dataModule('export const isOkResponse = response => response.code === 0; export const buildVideoWsUrl = () => "";'),
    './runtime-records': dataModule(`
      export const nowTimeLabel = () => 'test-time';
      export const recordAlert = entry => globalThis.${key}.alerts.push(entry);
      export const recordRuntimeEvent = entry => globalThis.${key}.events.push(entry);
      export const recordInternalRuntimeEvent = entry => globalThis.${key}.events.push(entry);
    `),
  };
  const source = await fs.readFile(serviceUrl, 'utf8');
  const transformed = await transformWithEsbuild(source, serviceUrl.pathname, { loader: 'ts', format: 'esm' });
  const executable = transformed.code.replace(/from\s+(['"])([^'"]+)\1/g, (_, quote, name) => {
    assert.ok(modules[name], `unmocked service import: ${name}`);
    return `from ${JSON.stringify(modules[name])}`;
  });
  harness.service = await import(dataModule(`${executable}\n// ${key}`));
  harness.state = harness.service.deviceVideoState;
  harness.open = async (deviceId = 'device-a') => {
    await harness.service.selectDevice(deviceId);
    await harness.service.openSelectedDevice();
  };
  return harness;
}

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((yes, no) => { resolve = yes; reject = no; });
  return { promise, resolve, reject };
}

test('true color capability defaults false and is not a current-mode value', async (context) => {
  for (const features of [undefined, {}, { true_color_mode: false }, { true_color_mode: 'true' }]) {
    const harness = await createHarness(context, features);
    harness.features = features;
    await harness.open();
    assert.equal(harness.state.features.true_color_mode, false);
    assert.equal(harness.state.trueColorMode, null);
    await harness.service.switchTrueColorMode(true);
    assert.equal(harness.state.trueColorState, 'blocked');
    assert.equal(harness.commands.filter(({ method }) => method === 'device.switchTrueColorMode').length, 0);
  }
  const harness = await createHarness(context, { image_transfer_protocol: true, true_color_mode: true });
  await harness.open();
  assert.equal(harness.state.features.image_transfer_protocol, true);
  assert.equal(harness.state.features.true_color_mode, true);
  assert.equal(harness.state.trueColorMode, null);
});

test('explicit enable and disable require an opened device and preserve the capability', async (context) => {
  const harness = await createHarness(context);
  await harness.service.switchTrueColorMode(true);
  assert.equal(harness.commands.length, 0);
  await harness.service.selectDevice('device-a');
  await harness.service.switchTrueColorMode(true);
  assert.equal(harness.commands.filter(({ method }) => method === 'device.switchTrueColorMode').length, 0);
  await harness.service.openSelectedDevice();
  for (const enabled of [true, false]) {
    await harness.service.switchTrueColorMode(enabled);
    assert.deepEqual(harness.commands.at(-1), {
      method: 'device.switchTrueColorMode', params: { device_id: 'device-a', enabled },
    });
    assert.equal(harness.state.trueColorMode, enabled);
    assert.equal(harness.state.trueColorState, 'success');
    assert.equal(harness.state.features.true_color_mode, true);
  }
});

test('an in-flight setting rejects duplicate submissions', async (context) => {
  const harness = await createHarness(context);
  await harness.open();
  const pending = deferred();
  harness.onSwitch = () => pending.promise;
  const switching = harness.service.switchTrueColorMode(true);
  assert.equal(harness.state.trueColorState, 'running');
  assert.equal(harness.state.trueColorMode, null);
  await harness.service.switchTrueColorMode(false);
  assert.equal(harness.commands.filter(({ method }) => method === 'device.switchTrueColorMode').length, 1);
  pending.resolve(ok({ device_id: 'device-a', enabled: true, applied: true }));
  await switching;
  assert.equal(harness.state.trueColorMode, true);
  assert.equal(harness.state.trueColorState, 'success');
});

test('opening in progress blocks setting even when the previous open state was true', async (context) => {
  const harness = await createHarness(context);
  await harness.open();
  const pending = deferred();
  harness.onOpen = () => pending.promise;
  const opening = harness.service.openSelectedDevice();
  await harness.service.switchTrueColorMode(true);
  assert.equal(harness.commands.filter(({ method }) => method === 'device.switchTrueColorMode').length, 0);
  pending.resolve(ok({ opened: true, features: harness.features, resolutions: [] }));
  await opening;
  assert.equal(harness.state.trueColorMode, null);
});

test('failed, rejected, and unconfirmed switches keep the last successful target', async (context) => {
  const harness = await createHarness(context);
  await harness.open();
  await harness.service.switchTrueColorMode(true);
  harness.onSwitch = () => ({ code: 1902, message: 'device instruction failed', data: {} });
  await harness.service.switchTrueColorMode(false);
  assert.equal(harness.state.trueColorMode, true);
  assert.equal(harness.state.trueColorState, 'error');
  assert.equal(harness.state.trueColorErrorMessage, 'device instruction failed');
  assert.equal(harness.alerts.at(-1).code, 1902);
  harness.onSwitch = () => { throw new Error('transport failed'); };
  await harness.service.switchTrueColorMode(false);
  assert.equal(harness.state.trueColorErrorMessage, 'transport failed');
  assert.equal(harness.state.trueColorMode, true);
  for (const data of [
    { device_id: 'device-a', enabled: false, applied: false },
    { device_id: 'device-a', enabled: true, applied: true },
    { device_id: 'device-b', enabled: false, applied: true },
  ]) {
    harness.onSwitch = () => ok(data);
    await harness.service.switchTrueColorMode(false);
    assert.equal(harness.state.trueColorState, 'error');
    assert.equal(harness.state.trueColorMode, true);
    assert.match(harness.state.trueColorErrorMessage, /did not confirm/);
  }
});

test('close, remove, inventory changes, auth reset, and selection changes discard late replies', async (context) => {
  const resets = [
    (service) => service.closeSelectedDevice(),
    (service) => service.handleDeviceRemoved('device-a'),
    (service) => service.clearSelectionIfDeviceMissing([]),
    (service) => service.resetDeviceVideo(),
    (service) => service.selectDevice('device-b'),
  ];
  for (const reset of resets) {
    const harness = await createHarness(context);
    await harness.open();
    await harness.service.switchTrueColorMode(true);
    const pending = deferred();
    harness.onSwitch = () => pending.promise;
    const switching = harness.service.switchTrueColorMode(false);
    await reset(harness.service);
    const alertCount = harness.alerts.length;
    assert.equal(harness.state.trueColorMode, null);
    assert.equal(harness.state.trueColorState, 'idle');
    pending.resolve(ok({ device_id: 'device-a', enabled: false, applied: true }));
    await switching;
    assert.equal(harness.state.trueColorMode, null);
    assert.equal(harness.state.trueColorState, 'idle');
    assert.equal(harness.alerts.length, alertCount);
  }
});

test('reopening the same device does not restore a target or accept the previous generation', async (context) => {
  const harness = await createHarness(context);
  await harness.open();
  const pending = deferred();
  harness.onSwitch = () => pending.promise;
  const switching = harness.service.switchTrueColorMode(true);
  await harness.service.closeSelectedDevice();
  await harness.service.openSelectedDevice();
  pending.reject(new Error('old request failed'));
  await switching;
  assert.equal(harness.state.opened, true);
  assert.equal(harness.state.trueColorMode, null);
  assert.equal(harness.state.trueColorState, 'idle');
  assert.equal(harness.state.trueColorErrorMessage, '');
  assert.equal(harness.alerts.length, 0);
});

test('close in progress disables setting and failed close invalidates an in-flight result', async (context) => {
  const harness = await createHarness(context);
  await harness.open();
  const setting = deferred();
  harness.onSwitch = () => setting.promise;
  const switching = harness.service.switchTrueColorMode(true);
  const closing = deferred();
  harness.onClose = () => closing.promise;
  const close = harness.service.closeSelectedDevice();
  await harness.service.switchTrueColorMode(false);
  assert.equal(harness.commands.filter(({ method }) => method === 'device.switchTrueColorMode').length, 1);
  closing.resolve({ code: 1201, message: 'device busy', data: {} });
  await close;
  setting.resolve(ok({ device_id: 'device-a', enabled: true, applied: true }));
  await switching;
  assert.equal(harness.state.opened, true);
  assert.equal(harness.state.trueColorMode, null);
});
