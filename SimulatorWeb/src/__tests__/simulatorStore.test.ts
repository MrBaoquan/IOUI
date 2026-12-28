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

// ── 可控的 WebSocket / EventSource 桩, 用于验证断线回退与自动升级 ──
class FakeWebSocket {
  static instances: FakeWebSocket[] = [];
  static CONNECTING = 0;
  static OPEN = 1;
  static CLOSING = 2;
  static CLOSED = 3;
  static reset(): void {
    FakeWebSocket.instances = [];
  }

  readonly url: string;
  readyState = 0;
  onopen: (() => void) | null = null;
  onclose: (() => void) | null = null;
  onerror: (() => void) | null = null;
  onmessage: ((event: { data: string }) => void) | null = null;

  constructor(url: string) {
    this.url = url;
    FakeWebSocket.instances.push(this);
  }

  close(): void {
    this.readyState = FakeWebSocket.CLOSED;
  }

  send(): void {}

  open(): void {
    this.readyState = FakeWebSocket.OPEN;
    this.onopen?.();
  }

  /** 连接失败 (宿主未就绪) */
  fail(): void {
    this.onerror?.();
    this.onclose?.();
  }

  /** 已连接后断开 */
  drop(): void {
    this.onclose?.();
  }
}

class FakeEventSource {
  static instances: FakeEventSource[] = [];
  static reset(): void {
    FakeEventSource.instances = [];
  }

  readonly url: string;
  onopen: (() => void) | null = null;
  onerror: (() => void) | null = null;
  private readonly listeners = new Map<string, ((event: unknown) => void)[]>();

  constructor(url: string) {
    this.url = url;
    FakeEventSource.instances.push(this);
  }

  addEventListener(type: string, callback: (event: unknown) => void): void {
    const list = this.listeners.get(type) ?? [];
    list.push(callback);
    this.listeners.set(type, list);
  }

  close(): void {}

  fail(): void {
    this.onerror?.();
  }
}

function makeIo(
  doOverrides: Record<number, number> = {},
  doFOverrides: Record<number, number> | null = null,
): SimulatorIoSnapshot {
  const doValues = new Array(256).fill(0);
  for (const [channel, value] of Object.entries(doOverrides)) {
    doValues[Number(channel)] = value;
  }
  const io: SimulatorIoSnapshot = {
    counts: { do: 256, di: 256, ad: 256 },
    do: doValues,
    di: new Array(256).fill(0),
    ad: new Array(256).fill(0),
  };
  // do_f 仅在显式给出时存在 —— 默认缺席, 使既有用例天然覆盖"老插件回落 do"的路径。
  if (doFOverrides) {
    const doFValues = new Array(256).fill(0);
    for (const [channel, value] of Object.entries(doFOverrides)) {
      doFValues[Number(channel)] = value;
    }
    io.do_f = doFValues;
  }
  return io;
}

function makeSnapshot(
  doOverrides: Record<number, number> = {},
  doFOverrides: Record<number, number> | null = null,
): SimulatorSnapshot {
  return {
    plugin_name: 'Simulator',
    preset: 'motion',
    io: makeIo(doOverrides, doFOverrides),
    door: { position_percent: 0, angle: 0, opened: false, closed: true, opening: false, closing: false },
    effects: {},
    ui: {},
  };
}

describe('useSimulatorStore', () => {
  beforeEach(() => {
    setActivePinia(createPinia());
    vi.useFakeTimers();
    vi.stubGlobal('WebSocket', FakeWebSocket);
    vi.stubGlobal('EventSource', FakeEventSource);
    FakeWebSocket.reset();
    FakeEventSource.reset();
    api.instances.mockReset();
    api.snapshot.mockReset();
    api.capabilities.mockReset().mockResolvedValue({});
    api.command.mockReset().mockResolvedValue({ accepted: true });
    api.setIo.mockReset().mockResolvedValue({ accepted: true });
  });

  afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
  });

  it('refreshInstances 同步选中实例快照', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: 20 }) }] });
    const store = useSimulatorStore();
    await store.refreshInstances();
    expect(store.snapshot?.io.do[1]).toBe(20);
  });

  it('does not rewind newer live motion when inventory HTTP replies with an older snapshot',async()=>{
    api.instances.mockResolvedValue({instances:[{device_index:1,snapshot:makeSnapshot({6:10})}]});
    api.capabilities.mockResolvedValue({});
    const store=useSimulatorStore();await store.start();
    const ws=FakeWebSocket.instances[0];ws.open();
    ws.onmessage?.({data:JSON.stringify({type:'snapshot',payload:makeSnapshot({6:80})})});
    await store.refreshInstances();
    expect(store.snapshot?.io.do[6]).toBe(80);
    expect(store.instances[0].snapshot?.io.do[6]).toBe(10);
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

  it('乐观写入同步落到 do_f，避免三维预览读到过期的浮点值', async () => {
    api.instances.mockResolvedValue({
      instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: -12 }, { 1: -11.6 }) }],
    });
    const store = useSimulatorStore();
    await store.refreshInstances();
    expect(store.snapshot?.io.do_f?.[1]).toBe(-11.6);

    store.setIo('do', 1, 7);
    // 整型与浮点必须同时更新: 只更 do 会让预览继续用旧的 -11.6, 忽略用户刚写入的命令
    expect(store.snapshot?.io.do[1]).toBe(7);
    expect(store.snapshot?.io.do_f?.[1]).toBe(7);
  });

  it('快照不带 do_f 时, 乐观写入不影响 (老插件)', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 0, snapshot: makeSnapshot({ 1: 0 }) }] });
    const store = useSimulatorStore();
    await store.refreshInstances();
    expect(store.snapshot?.io.do_f).toBeUndefined();

    store.setIo('do', 1, 7);
    expect(store.snapshot?.io.do[1]).toBe(7);
    expect(store.snapshot?.io.do_f).toBeUndefined();
  });

  it('宿主重启后 WebSocket -> 事件流 -> 轮询, 并自动升级回 WebSocket', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 1, snapshot: makeSnapshot({ 1: 3 }) }] });
    api.snapshot.mockResolvedValue(makeSnapshot({ 1: 3 }));

    const store = useSimulatorStore();
    await store.start();

    expect(FakeWebSocket.instances).toHaveLength(1);
    const ws1 = FakeWebSocket.instances[0];
    expect(ws1.url).toContain('/api/instances/1/ws');
    ws1.open();
    expect(store.transport).toBe('websocket');

    // 宿主重启: WebSocket 断开, 且此刻宿主尚未就绪 -> 事件流也失败 -> 回退轮询
    ws1.drop();
    expect(store.transport).toBe('sse');
    expect(FakeEventSource.instances).toHaveLength(1);
    FakeEventSource.instances[0].fail();
    expect(store.transport).toBe('polling');

    // 宿主恢复: 兜底轮询之余仍周期性重试 WebSocket, 连上后自动切回
    await vi.advanceTimersByTimeAsync(1500);
    expect(FakeWebSocket.instances).toHaveLength(2);
    FakeWebSocket.instances[1].open();
    expect(store.transport).toBe('websocket');
  });

  it('轮询期间持续重试, 直到宿主恢复自动升级', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 1, snapshot: makeSnapshot() }] });
    api.snapshot.mockResolvedValue(makeSnapshot());

    const store = useSimulatorStore();
    await store.start();
    FakeWebSocket.instances[0].fail();
    FakeEventSource.instances[0].fail();
    expect(store.transport).toBe('polling');

    // 第一次重试: 宿主仍未就绪 -> 继续停留在轮询
    await vi.advanceTimersByTimeAsync(1500);
    expect(FakeWebSocket.instances).toHaveLength(2);
    FakeWebSocket.instances[1].fail();
    FakeEventSource.instances[1].fail();
    expect(store.transport).toBe('polling');

    // 第二次重试: 宿主恢复 -> 升级回 WebSocket
    await vi.advanceTimersByTimeAsync(1500);
    expect(FakeWebSocket.instances).toHaveLength(3);
    FakeWebSocket.instances[2].open();
    expect(store.transport).toBe('websocket');
  });

  it('事件流恢复后不再重复重连 (避免通道抖动)', async () => {
    api.instances.mockResolvedValue({ instances: [{ device_index: 1, snapshot: makeSnapshot() }] });
    api.snapshot.mockResolvedValue(makeSnapshot());

    const store = useSimulatorStore();
    await store.start();
    FakeWebSocket.instances[0].drop();
    expect(store.transport).toBe('sse');

    FakeEventSource.instances[0].onopen?.();
    await vi.advanceTimersByTimeAsync(5000);
    expect(FakeWebSocket.instances).toHaveLength(1);
    expect(store.transport).toBe('sse');
  });
});
