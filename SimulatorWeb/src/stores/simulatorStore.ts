import { defineStore } from 'pinia';
import { computed, ref } from 'vue';
import { simulatorApi } from '../api/simulatorApi';
import type { InstancesResponse, IoKind, SimulatorInstance, SimulatorSnapshot, SocketMessage } from '../types';

type Transport = 'websocket' | 'sse' | 'polling' | 'offline';

export const useSimulatorStore = defineStore('simulator', () => {
  const instances = ref<SimulatorInstance[]>([]);
  const selectedIndex = ref<number>(0);
  const snapshot = ref<SimulatorSnapshot | null>(null);
  const capabilities = ref<unknown>({});
  const transport = ref<Transport>('offline');
  const status = ref('Idle');
  const activeIoTab = ref<IoKind>('do');
  const socket = ref<WebSocket | null>(null);
  const eventSource = ref<EventSource | null>(null);
  let pollingHandle = 0;
  let instancePollingHandle = 0;
  let ioFlushHandle = 0;
  const pendingIoWrites = new Map<string, { kind: IoKind; channel: number; value: number }>();
  const optimisticIoValues = new Map<string, { kind: IoKind; channel: number; value: number; expiresAt: number }>();

  const selectedInstance = computed(() => instances.value.find(item => item.device_index === selectedIndex.value));
  const ioValues = computed(() => snapshot.value?.io?.[activeIoTab.value] ?? []);
  const diOnCount = computed(() => (snapshot.value?.io?.di ?? []).filter(value => Number(value) !== 0).length);
  const adChangedCount = computed(() => (snapshot.value?.io?.ad ?? []).filter(value => Number(value) !== 0).length);

  function setStatus(message: string): void {
    status.value = message;
  }

  function applyInstances(response: InstancesResponse): void {
    instances.value = response.instances ?? [];
    if (!instances.value.some(item => item.device_index === selectedIndex.value) && instances.value.length > 0) {
      selectedIndex.value = instances.value[0].device_index;
    }
    const selected = selectedInstance.value;
    if (selected?.snapshot) {
      snapshot.value = mergeOptimisticIo(selected.snapshot);
    }
  }

  async function refreshInstances(): Promise<void> {
    const response = await simulatorApi.instances();
    applyInstances(response);
  }

  async function refreshCapabilities(): Promise<void> {
    if (selectedIndex.value <= 0) {
      return;
    }
    capabilities.value = await simulatorApi.capabilities(selectedIndex.value);
  }

  function stopRealtime(): void {
    socket.value?.close();
    socket.value = null;
    eventSource.value?.close();
    eventSource.value = null;
    if (pollingHandle) {
      window.clearInterval(pollingHandle);
      pollingHandle = 0;
    }
  }

  function applyLocalIo(kind: IoKind, channel: number, value: number): void {
    const current = snapshot.value;
    const values = current?.io?.[kind];
    if (!current?.io || !Array.isArray(values)) return;
    const nextValues = [...values];
    nextValues[channel] = value;
    // do_f 必须与 do 同步: 只改 do 会让三维预览继续用旧的浮点值, 从而忽略用户刚写入的命令 (ABI v2)。
    // 快照不带 do_f 时 (老插件) 保持缺席, 不做无中生有。
    const nextDoF = kind === 'do' && Array.isArray(current.io.do_f) ? [...current.io.do_f] : null;
    if (nextDoF) nextDoF[channel] = value;
    snapshot.value = {
      ...current,
      io: {
        ...current.io,
        [kind]: nextValues,
        ...(nextDoF ? { do_f: nextDoF } : {}),
      },
    };
  }

  function rememberOptimisticIo(kind: IoKind, channel: number, value: number): void {
    optimisticIoValues.set(`${kind}:${channel}`, { kind, channel, value, expiresAt: Date.now() + 900 });
  }

  function mergeOptimisticIo(nextSnapshot: SimulatorSnapshot): SimulatorSnapshot {
    const now = Date.now();
    const activeWrites = Array.from(optimisticIoValues.values()).filter(write => write.expiresAt > now);
    for (const [key, write] of optimisticIoValues.entries()) {
      if (write.expiresAt <= now) optimisticIoValues.delete(key);
    }
    if (!activeWrites.length || !nextSnapshot.io) return nextSnapshot;
    const nextIo = {
      ...nextSnapshot.io,
      do: [...(nextSnapshot.io.do ?? [])],
      di: [...(nextSnapshot.io.di ?? [])],
      ad: [...(nextSnapshot.io.ad ?? [])],
      // do_f 必须与 do 同步: 乐观写入也要落到浮点数组, 否则三维预览会读到过期的浮点值,
      // 从而忽略用户刚刚写入的命令 (预览与实际命令不一致)。
      ...(nextSnapshot.io.do_f ? { do_f: [...nextSnapshot.io.do_f] } : {}),
    };
    for (const write of activeWrites) {
      nextIo[write.kind][write.channel] = write.value;
      if (write.kind === 'do' && nextIo.do_f) {
        nextIo.do_f[write.channel] = write.value;
      }
    }
    return { ...nextSnapshot, io: nextIo };
  }

  async function sendIoNow(kind: IoKind, channel: number, value: number): Promise<void> {
    const payload = { type: 'io.set', kind, channel, value };
    if (socket.value?.readyState === WebSocket.OPEN) {
      socket.value.send(JSON.stringify(payload));
      return;
    }
    await simulatorApi.setIo(selectedIndex.value, kind, channel, value);
  }

  function flushPendingIo(): void {
    ioFlushHandle = 0;
    const writes = Array.from(pendingIoWrites.values());
    pendingIoWrites.clear();
    for (const write of writes) {
      sendIoNow(write.kind, write.channel, write.value).catch(error => {
        setStatus(error instanceof Error ? error.message : String(error));
      });
    }
  }

  function scheduleIoFlush(): void {
    if (ioFlushHandle) return;
    ioFlushHandle = window.setTimeout(flushPendingIo, 24);
  }

  function startPolling(): void {
    stopRealtime();
    transport.value = 'polling';
    pollingHandle = window.setInterval(async () => {
      try {
        snapshot.value = mergeOptimisticIo(await simulatorApi.snapshot(selectedIndex.value));
        setStatus(`Polling ${new Date().toLocaleTimeString()}`);
      } catch (error) {
        setStatus(error instanceof Error ? error.message : String(error));
      }
    }, 500);
  }

  function connectSse(): void {
    eventSource.value?.close();
    const source = new EventSource(`/api/instances/${selectedIndex.value}/events`);
    eventSource.value = source;
    transport.value = 'sse';
    source.addEventListener('snapshot', event => {
      snapshot.value = mergeOptimisticIo(JSON.parse((event as MessageEvent).data) as SimulatorSnapshot);
      setStatus(`SSE ${new Date().toLocaleTimeString()}`);
    });
    source.addEventListener('capabilities', event => {
      capabilities.value = JSON.parse((event as MessageEvent).data) as unknown;
    });
    source.onerror = () => {
      setStatus('SSE reconnecting');
      startPolling();
    };
  }

  function connectWebSocket(): void {
    stopRealtime();
    const protocol = window.location.protocol === 'https:' ? 'wss' : 'ws';
    const ws = new WebSocket(`${protocol}://${window.location.host}/api/instances/${selectedIndex.value}/ws`);
    socket.value = ws;
    ws.onopen = () => {
      transport.value = 'websocket';
      setStatus(`WebSocket ${new Date().toLocaleTimeString()}`);
    };
    ws.onmessage = event => {
      const message = JSON.parse(event.data) as SocketMessage;
      if (message.type === 'snapshot') {
        snapshot.value = mergeOptimisticIo(message.payload as SimulatorSnapshot);
        setStatus(`Live ${new Date().toLocaleTimeString()}`);
      } else if (message.type === 'capabilities') {
        capabilities.value = message.payload;
      }
    };
    ws.onerror = () => {
      setStatus('WebSocket unavailable, using SSE');
      connectSse();
    };
    ws.onclose = () => {
      if (transport.value === 'websocket') {
        connectSse();
      }
    };
  }

  async function selectInstance(deviceIndex: number): Promise<void> {
    if (ioFlushHandle) {
      window.clearTimeout(ioFlushHandle);
      flushPendingIo();
    }
    selectedIndex.value = deviceIndex;
    await refreshCapabilities();
    connectWebSocket();
  }

  async function sendCommand(name: string): Promise<void> {
    if (socket.value?.readyState === WebSocket.OPEN) {
      socket.value.send(JSON.stringify({ type: 'command', name }));
      return;
    }
    await simulatorApi.command(selectedIndex.value, name);
  }

  async function setIo(kind: IoKind, channel: number, value: number): Promise<void> {
    rememberOptimisticIo(kind, channel, value);
    applyLocalIo(kind, channel, value);
    pendingIoWrites.set(`${kind}:${channel}`, { kind, channel, value });
    scheduleIoFlush();
  }

  async function start(): Promise<void> {
    await refreshInstances();
    await refreshCapabilities();
    connectWebSocket();
    if (!instancePollingHandle) {
      instancePollingHandle = window.setInterval(refreshInstances, 3000);
    }
  }

  return {
    instances,
    selectedIndex,
    selectedInstance,
    snapshot,
    capabilities,
    transport,
    status,
    activeIoTab,
    ioValues,
    diOnCount,
    adChangedCount,
    start,
    refreshInstances,
    refreshCapabilities,
    selectInstance,
    sendCommand,
    setIo,
  };
});