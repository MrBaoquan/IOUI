import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { createPinia, setActivePinia } from 'pinia';
import type { SimulatorIoSnapshot, SimulatorSnapshot } from '../types';

const api = vi.hoisted(() => ({
  instances: vi.fn(),
  snapshot: vi.fn(),
  capabilities: vi.fn(),
  command: vi.fn(),
  setIo: vi.fn(),
}));

vi.mock('../api/simulatorApi', () => ({ simulatorApi: api }));

import { useSimulatorStore } from '../stores/simulatorStore';

function makeIo(doOverrides: Record<number, number> = {}): SimulatorIoSnapshot {
  const doValues = new Array(256).fill(0);
  for (const [channel, value] of Object.entries(doOverrides)) {
    doValues[Number(channel)] = value;
  }
  return {
    counts: { do: 256, di: 256, ad: 256 },
    do: doValues,
    di: new Array(256).fill(0),
    ad: new Array(256).fill(0),
  };
}

function makeSnapshot(doOverrides: Record<number, number> = {}): SimulatorSnapshot {
  return {
    plugin_name: 'Simulator',
    preset: 'motion',
    io: makeIo(doOverrides),
    door: { position_percent: 0, angle: 0, opened: false, closed: true, opening: false, closing: false },
    effects: {},
    ui: {},
  };
}

describe('useSimulatorStore', () => {
  beforeEach(() => {
    setActivePinia(createPinia());
    vi.useFakeTimers();
    api.instances.mockReset();
    api.snapshot.mockReset();
    api.capabilities.mockReset().mockResolvedValue({});
    api.command.mockReset().mockResolvedValue({ accepted: true });
    api.setIo.mockReset().mockResolvedValue({ accepted: true });
  });

  afterEach(() => {
    vi.useRealTimers();
  });

  it('refreshInstances 同步选中实例快照', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: 20 }) }] });
    const store = useSimulatorStore();
    await store.refreshInstances();
    expect(store.snapshot?.io.do[1]).toBe(20);
  });

  it('写入后乐观值在服务端旧快照回写时保持不被覆盖', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: 0 }) }] });
    const store = useSimulatorStore();
    await store.refreshInstances();

    store.setIo('do', 1, 7);
    expect(store.snapshot?.io.do[1]).toBe(7);

    // 服务端仍回报旧值 0，但在乐观窗口内本地值应保持
    await store.refreshInstances();
    expect(store.snapshot?.io.do[1]).toBe(7);
  });

  it('乐观窗口过期后接受服务端快照', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: 0 }) }] });
    const store = useSimulatorStore();
    await store.refreshInstances();

    store.setIo('do', 1, 7);
    vi.advanceTimersByTime(1000);
    await store.refreshInstances();
    expect(store.snapshot?.io.do[1]).toBe(0);
  });
});
