<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, reactive, ref, watch, nextTick } from 'vue';
import type { BlueprintEngine, BlueprintLogEntry } from './blueprint';
import { storeToRefs } from 'pinia';
import { useSimulatorStore } from './stores/simulatorStore';
import type { IoKind } from './types';
import MotionPlatformView from './components/MotionPlatformView.vue';
import ArrayOutputView from './components/ArrayOutputView.vue';
import {
  MOTION_ANALOG_INPUTS,
  MOTION_CONTROL_OUTPUTS,
  MOTION_EFFECT_OUTPUTS,
  MOTION_MECH_STATUS_INPUTS,
  MOTION_POSE_OUTPUTS,
  MOTION_STATUS_INPUTS,
  type MotionChannelSpec,
} from './motionChannels';
import { ruleConditionMatches, ruleTargetValue } from './rules';

// Lazy-loaded blueprint runtime. The litegraph.js dependency is ~500 KB; by
// importing on demand it stays out of the first paint bundle. The first
// reference is when the user switches to the Blueprint tab or builds the
// default seed graph.
type BlueprintModule = typeof import('./blueprint');
let blueprintModulePromise: Promise<BlueprintModule> | null = null;
function loadBlueprintModule(): Promise<BlueprintModule> {
  if (!blueprintModulePromise) {
    blueprintModulePromise = import('./blueprint');
  }
  return blueprintModulePromise;
}

// Sentinel marker used in persisted scenes to indicate "build the default
// motion platform graph the next time the blueprint module is loaded". Avoids
// pulling litegraph at scene-bootstrap time.
const MOTION_PLATFORM_SEED: any = { __iosim_seed__: 'motionPlatform' };

type LayoutMode = 'standard' | 'custom' | 'motion' | 'array';
type ControlKind = 'switch' | 'momentary' | 'slider' | 'number' | 'stepper' | 'indicator' | 'gauge' | 'encoder' | 'trace';
type DialogMode = 'builder' | 'import' | 'templates' | 'rules' | 'blueprint' | null;
type RuleOp = '>=' | '<=' | '==' | '!=';

interface LinkageRule {
  id: string;
  enabled: boolean;
  sourceKind: IoKind;
  sourceChannel: number;
  op: RuleOp;
  threshold: number;
  targetKind: IoKind;
  targetChannel: number;
  whenTrue: number;
  whenFalse: number | null;
}

interface RecordedEvent {
  t: number;
  kind: IoKind;
  channel: number;
  value: number;
}

interface TemplateSignal {
  name: string;
  group: string;
  kind: IoKind;
  channel: number;
  control: ControlKind;
  min: number;
  max: number;
  step: number;
  onValue: number;
  offValue: number;
  hotkey?: string;
  col: number;
  row: number;
}

interface SignalTemplate {
  id: string;
  name: string;
  desc: string;
  signals: TemplateSignal[];
}

interface CustomSignal {
  id: string;
  name: string;
  group: string;
  kind: IoKind;
  channel: number;
  control: ControlKind;
  min: number;
  max: number;
  step: number;
  onValue: number;
  offValue: number;
  hotkey?: string;
}

interface SignalDraft {
  name: string;
  group: string;
  kind: IoKind;
  channel: number;
  control: ControlKind;
  min: number;
  max: number;
  step: number;
  onValue: number;
  offValue: number;
  hotkey: string;
}

interface SignalPosition {
  col: number;
  row: number;
}

interface SignalCardPlacement {
  signal: CustomSignal;
  col: number;
  row: number;
  colSpan: number;
  rowSpan: number;
}

interface DragState {
  signalId: string;
  startClientX: number;
  startClientY: number;
  startCol: number;
  startRow: number;
  group: Array<{ id: string; startCol: number; startRow: number }>;
}

interface MarqueeState {
  pointerId: number;
  startX: number;
  startY: number;
  curX: number;
  curY: number;
  additive: boolean;
}

interface PanState {
  pointerId: number;
  startClientX: number;
  startClientY: number;
  startScrollLeft: number;
  startScrollTop: number;
}

interface EncoderDragState {
  signalId: string;
  pointerId: number;
  centerX: number;
  centerY: number;
  lastAngle: number;
  accumulated: number;
  startValue: number;
}

type SceneScopeKind = 'shared' | 'preset' | 'instance';

interface SceneScope {
  kind: SceneScopeKind;
  /** kind=preset 时为 preset 名；kind=instance 时为 device_index。 */
  value?: string | number;
}

interface SimulatorScene {
  id: string;
  name: string;
  signals: CustomSignal[];
  positions: Record<string, SignalPosition>;
  zoom: number;
  scroll: { left: number; top: number };
  rules?: LinkageRule[];
  graph?: any;
  /** 场景可见范围。缺省视为 shared（所有实例可见），兼容旧数据。 */
  scope?: SceneScope;
  updatedAt: number;
}

/** 撤销/重做的工作区快照（不含蓝图图结构，蓝图由 LiteGraph 自行维护）。 */
interface WorkspaceSnapshot {
  signals: CustomSignal[];
  positions: Record<string, SignalPosition>;
  rules: LinkageRule[];
}

interface TraceSample {
  t: number;
  v: number;
}

interface SignalActivity {
  previousValue: number;
  value: number;
  changedAt: number;
}

const CUSTOM_SIGNALS_KEY = 'simulator.customSignals.v1';
const CUSTOM_LAYOUT_KEY = 'simulator.customSignalLayout.v1';
// v4: 2026-04 — blueprint default scene re-seeded with wider grid (270×150)
// and 90px title headroom to remove visible group-title/node overlap. Also
// modernized node color palette. Bumping the key forces a fresh seed for
// users still on v3.
const SCENES_KEY = 'simulator.scenes.v4';
const ACTIVE_SCENE_KEY = 'simulator.scenes.activeId';
// 网格几何: 紧凑模式按"全部折叠"语义使用单行卡片 (130×40, gap=4)；标准模式
// 150×112, gap=12 保留原有完整卡片体验。文字仍按 1:1 渲染不缩放。
const NORMAL_GRID = { w: 150, h: 112, gap: 12 } as const;
const COMPACT_GRID = { w: 130, h: 40, gap: 4 } as const;
const CANVAS_COLUMNS = 48;
const CANVAS_MIN_ROWS = 24;
const IO_COUNT_OPTIONS = [8, 16, 32, 64, 128, 256];
const store = useSimulatorStore();
const { instances, selectedIndex, snapshot, capabilities, transport, status, diOnCount, adChangedCount } = storeToRefs(store);
const layoutMode = ref<LayoutMode>('custom');
const customTab = ref<'signals' | 'blueprint'>('signals');
const activeDialog = ref<DialogMode>(null);
const xmlImportText = ref('');
const importMessage = ref('');
const customWorkspace = ref<HTMLElement | null>(null);
const workspaceColumns = ref(CANVAS_COLUMNS);
const sceneBootstrap = bootstrapScenes();
const scenes = ref<SimulatorScene[]>(sceneBootstrap.list);
const activeSceneId = ref<string>(sceneBootstrap.active);
const sceneRenameId = ref<string | null>(null);
const sceneRenameValue = ref('');
const initialScene = sceneBootstrap.list.find(scene => scene.id === sceneBootstrap.active) ?? sceneBootstrap.list[0];
const customSignals = ref<CustomSignal[]>(initialScene ? initialScene.signals : []);
const customCardPositions = ref<Record<string, SignalPosition>>(initialScene ? { ...initialScene.positions } : {});
const customZoom = ref(initialScene ? initialScene.zoom : 1);
const customScroll = ref<{ left: number; top: number }>(initialScene ? { ...initialScene.scroll } : { left: 0, top: 0 });
let suppressSceneSave = true;
let sceneSaveTimer: ReturnType<typeof setTimeout> | null = null;
const dragState = ref<DragState | null>(null);
const panState = ref<PanState | null>(null);
const encoderDrag = ref<EncoderDragState | null>(null);
const selectedSignalIds = ref<Set<string>>(new Set());
const marqueeState = ref<MarqueeState | null>(null);
const spacePressed = ref(false);
const zoomInputDraft = ref<string>('100');
const minimapEnabled = ref(true);
// 卡片密度: 'normal' (编排设计/拖拽友好) | 'compact' (调试态紧凑视图，
// 字号减小、留白收紧、图标弱化，可看到更多内容)。持久化到 localStorage 以保持
// 上次选择的状态。
const customDensity = ref<'normal' | 'compact'>(
  (window.localStorage.getItem('simulator.cardDensity') as any) === 'compact' ? 'compact' : 'normal'
);
function toggleCustomDensity(): void {
  const next = customDensity.value === 'compact' ? 'normal' : 'compact';
  customDensity.value = next;
  window.localStorage.setItem('simulator.cardDensity', next);
  // 全部展开 / 全部折叠: 清除所有单卡片覆盖，让密度默认值接管。
  expandedInCompact.value = new Set();
  collapsedInNormal.value = new Set();
}
// Reactive grid dimensions — switch between standard / compact cells without
// any CSS zoom; using physically smaller cells keeps text crisp at 1:1 DPI
// while making the canvas itself shorter (eliminating the right whitespace
// the user observed under the old CSS-zoom approach).
const GRID_CELL_WIDTH = computed(() => (customDensity.value === 'compact' ? COMPACT_GRID.w : NORMAL_GRID.w));
const GRID_CELL_HEIGHT = computed(() => (customDensity.value === 'compact' ? COMPACT_GRID.h : NORMAL_GRID.h));
const CARD_GAP = computed(() => (customDensity.value === 'compact' ? COMPACT_GRID.gap : NORMAL_GRID.gap));

// === 卡片折叠/展开 ===
// 设计语义: 紧凑模式 ⇔ "全部折叠"，但允许临时展开个别卡片做精细调节；
// 标准模式 ⇔ "全部展开"，允许临时折叠不关注的卡片。两个集合分别存储两种
// 模式下的"反向"状态，切换密度时不会丢失对方的局部覆盖。
const expandedInCompact = ref<Set<string>>(new Set());
const collapsedInNormal = ref<Set<string>>(new Set());
function cardCollapsed(id: string): boolean {
  return customDensity.value === 'compact'
    ? !expandedInCompact.value.has(id)
    : collapsedInNormal.value.has(id);
}
function toggleCardCollapsed(id: string): void {
  if (customDensity.value === 'compact') {
    const s = new Set(expandedInCompact.value);
    if (s.has(id)) s.delete(id); else s.add(id);
    expandedInCompact.value = s;
  } else {
    const s = new Set(collapsedInNormal.value);
    if (s.has(id)) s.delete(id); else s.add(id);
    collapsedInNormal.value = s;
  }
}
// 折叠态显示的简短状态文字: switch→开/关, 其它→当前数值。便于在不展开卡片
// 的情况下一眼读到运行时数据。
function formatAxisValue(value: number): string {
  if (!Number.isFinite(value)) return '0';
  return value.toFixed(3).replace(/\.0+$|(?<=\.\d*[1-9])0+$/g, '');
}

function signalValueText(signal: CustomSignal): string {
  const value = currentIoValue(signal.kind, signal.channel);
  if (signal.control === 'switch' || signal.control === 'momentary' || signal.control === 'indicator') {
    return value !== signal.offValue ? '开' : '关';
  }
  if (signal.kind === 'ad' || signal.control === 'slider' || signal.control === 'number' || signal.control === 'stepper' || signal.control === 'encoder' || signal.control === 'gauge') {
    return formatAxisValue(value);
  }
  return String(value);
}

function signalStateText(signal: CustomSignal): string {
  return signalValueText(signal);
}

// === 卡片右键菜单 ===
// 通过右键菜单聚合编辑/折叠/删除等操作。点击外部、按 Esc 关闭。
const cardMenu = ref<{ x: number; y: number; signal: CustomSignal } | null>(null);
function openCardMenu(signal: CustomSignal, event: MouseEvent): void {
  event.preventDefault();
  event.stopPropagation();
  // 略偏移避免按钮被光标遮住
  cardMenu.value = { x: event.clientX + 2, y: event.clientY + 2, signal };
}
function closeCardMenu(): void { cardMenu.value = null; }
function onCardMenuEdit(): void {
  if (cardMenu.value) openSignalEditor(cardMenu.value.signal);
  closeCardMenu();
}
function onCardMenuToggle(): void {
  if (cardMenu.value) toggleCardCollapsed(cardMenu.value.signal.id);
  closeCardMenu();
}
function onCardMenuDelete(): void {
  if (cardMenu.value) removeSignal(cardMenu.value.signal.id);
  closeCardMenu();
}
function handleCardMenuOutside(event: PointerEvent): void {
  if (!cardMenu.value) return;
  const tgt = event.target as HTMLElement | null;
  if (tgt && tgt.closest('.card-context-menu')) return;
  closeCardMenu();
}
function handleCardMenuEsc(event: KeyboardEvent): void {
  if (event.key === 'Escape' && cardMenu.value) closeCardMenu();
}
const recording = ref(false);
const recordStartTime = ref(0);
const recordedEvents = ref<RecordedEvent[]>([]);
const replaying = ref(false);
let replayHandle: number | null = null;
let replayCancelled = false;
const sceneRules = ref<LinkageRule[]>(initialScene?.rules ? [...initialScene.rules] : []);
const tracePaused = ref(false);
// Trace ring buffers keyed by `${kind}:${channel}`; cap to ~3600 samples (60s @ 60Hz worst case)
const TRACE_WINDOW_MS = 60_000;
const TRACE_MAX_SAMPLES = 3600;
const traceHistory = ref<Record<string, TraceSample[]>>({});
const traceTick = ref(0); // forces redraw
let traceFrameHandle: number | null = null;
const ruleDraft = reactive<LinkageRule>({
  id: '',
  enabled: true,
  sourceKind: 'di',
  sourceChannel: 0,
  op: '>=',
  threshold: 1,
  targetKind: 'do',
  targetChannel: 0,
  whenTrue: 1,
  whenFalse: 0,
});
let lastRuleResult: Record<string, boolean> = {};
const blueprintCanvasRef = ref<HTMLCanvasElement | null>(null);
let blueprintEngine: BlueprintEngine | null = null;
let pendingGraphLoad: any = null;

// IO write source tracking (C12) — records who last wrote to each channel so
// the signal cards can surface a small badge (manual / rule / blueprint).
type IoWriteSource = 'manual' | 'rule' | 'blueprint' | 'replay';
const ioSourceMap = ref<Record<string, { source: IoWriteSource; at: number }>>({});
interface IoTransition {
  prevValue: number;
  nextValue: number;
}
// Non-reactive timer + hold-set store.
// _heldChannels: keys currently "held" (e.g. momentary button pressed) — these
// stay spinning until endIoAction() is called; no auto-clear timer.
const _sourceTimers: Partial<Record<string, ReturnType<typeof setTimeout>>> = {};
const _heldChannels = new Set<string>();
function markIoSource(kind: IoKind, channel: number, source: IoWriteSource, transition?: IoTransition): void {
  const key = `${kind}:${channel}`;
  if (_heldChannels.has(key)) {
    // Channel is actively held (momentary); just update the entry, no timer.
    ioSourceMap.value[key] = { source, at: performance.now() };
    return;
  }
  const prev = _sourceTimers[key];
  if (prev !== undefined) clearTimeout(prev);
  ioSourceMap.value[key] = { source, at: performance.now() };
  let duration = 400;
  if (source !== 'blueprint' && blueprintEngine && transition && transition.prevValue !== transition.nextValue) {
    const chainMs = blueprintEngine.getMaxChainDurationMs(kind, channel, transition.prevValue, transition.nextValue);
    if (chainMs > 0) duration = chainMs + 300; // +300 ms visual tail
  }
  _sourceTimers[key] = setTimeout(() => {
    delete ioSourceMap.value[key];
    delete _sourceTimers[key];
  }, duration);
}
/** Called when a hold-style interaction begins (momentary pointerdown). */
function beginIoAction(kind: IoKind, channel: number): void {
  const key = `${kind}:${channel}`;
  _heldChannels.add(key);
  const prev = _sourceTimers[key];
  if (prev !== undefined) { clearTimeout(prev); delete _sourceTimers[key]; }
  ioSourceMap.value[key] = { source: 'manual', at: performance.now() };
}
/** Called when the hold ends (momentary pointerup / pointerleave). Spinner
 * remains for a short 300ms tail so the user sees the release write. */
function endIoAction(kind: IoKind, channel: number): void {
  const key = `${kind}:${channel}`;
  _heldChannels.delete(key);
  const prev = _sourceTimers[key];
  if (prev !== undefined) clearTimeout(prev);
  _sourceTimers[key] = setTimeout(() => {
    delete ioSourceMap.value[key];
    delete _sourceTimers[key];
  }, 300);
}

function writeIoWithSource(kind: IoKind, channel: number, value: number, source: IoWriteSource): void {
  const prevValue = currentIoValue(kind, channel);
  store.setIo(kind, channel, value);
  markIoSource(kind, channel, source, { prevValue, nextValue: value });
}

/** 所有面板的手动写入统一走这里，保证来源标记/变化高亮行为一致。 */
function manualSetIo(kind: IoKind, channel: number, value: number): void {
  writeIoWithSource(kind, channel, value, 'manual');
}

function signalSource(kind: IoKind, channel: number): boolean {
  return `${kind}:${channel}` in ioSourceMap.value;
}

const SIGNAL_ACTIVITY_MS = 1800;
const signalActivityTick = ref(Date.now());
const signalActivity = ref<Record<string, SignalActivity>>({});
let signalActivityClock: number | null = null;

function ioKey(kind: IoKind, channel: number): string {
  return `${kind}:${channel}`;
}

function signalActivityEntry(signal: CustomSignal): SignalActivity | null {
  const entry = signalActivity.value[ioKey(signal.kind, signal.channel)];
  if (!entry) return null;
  return signalActivityTick.value - entry.changedAt <= SIGNAL_ACTIVITY_MS ? entry : null;
}

function signalRecentlyChanged(signal: CustomSignal): boolean {
  return signalActivityEntry(signal) !== null;
}

function signalDeltaText(signal: CustomSignal): string {
  const entry = signalActivityEntry(signal);
  if (!entry) return '';
  const prefix = entry.value > entry.previousValue ? '+' : '';
  return `${formatAxisValue(entry.previousValue)} -> ${prefix}${formatAxisValue(entry.value)}`;
}

function signalActivityTitle(signal: CustomSignal): string {
  const entry = signalActivityEntry(signal);
  if (!entry) return `${protocolLabel(signal.kind, signal.channel)} / ${channelLabel(signal.kind, signal.channel)}`;
  return `${protocolLabel(signal.kind, signal.channel)} / ${channelLabel(signal.kind, signal.channel)} changed ${formatAxisValue(entry.previousValue)} -> ${formatAxisValue(entry.value)}`;
}

function recordIoArrayChanges(kind: IoKind, nextValues: number[], previousValues: number[] | undefined): void {
  if (!previousValues) return;
  const maxLength = Math.max(nextValues.length, previousValues.length);
  const nextActivity = { ...signalActivity.value };
  const now = Date.now();
  let changed = false;
  for (let channel = 0; channel < maxLength; channel += 1) {
    const nextValue = Number(nextValues[channel] ?? 0);
    const previousValue = Number(previousValues[channel] ?? 0);
    if (nextValue === previousValue) continue;
    nextActivity[ioKey(kind, channel)] = { previousValue, value: nextValue, changedAt: now };
    changed = true;
  }
  if (changed) {
    signalActivity.value = nextActivity;
    signalActivityTick.value = now;
  }
}

// Blueprint log panel buffer (B9) — fed by the blueprint module via subscriber.
const blueprintLog = ref<BlueprintLogEntry[]>([]);
const blueprintLogVisible = ref(false);
// Compact toolbar dropdown menus (示例 / 更多).
const blueprintExamplesMenuOpen = ref(false);
const sceneMoreMenuOpen = ref(false);
function toggleBlueprintExamplesMenu(): void { blueprintExamplesMenuOpen.value = !blueprintExamplesMenuOpen.value; sceneMoreMenuOpen.value = false; }
function toggleSceneMoreMenu(): void { sceneMoreMenuOpen.value = !sceneMoreMenuOpen.value; blueprintExamplesMenuOpen.value = false; }
function closeAllToolbarMenus(): void { blueprintExamplesMenuOpen.value = false; sceneMoreMenuOpen.value = false; }
function handleToolbarOutsideClick(ev: PointerEvent): void {
  if (!blueprintExamplesMenuOpen.value && !sceneMoreMenuOpen.value) return;
  const target = ev.target as HTMLElement | null;
  if (target && target.closest('.toolbar-menu')) return;
  closeAllToolbarMenus();
}

// Per-frame coalesced IO writes (A4). Multiple Ramp / SetIO actions firing in
// the same animation frame collapse into one store mutation per channel.
const pendingIoWrites = new Map<string, { kind: IoKind; channel: number; value: number; source: IoWriteSource }>();
let pendingIoFlushHandle: number | null = null;
function queueIoWrite(kind: IoKind, channel: number, value: number, source: IoWriteSource): void {
  pendingIoWrites.set(`${kind}:${channel}`, { kind, channel, value, source });
  if (pendingIoFlushHandle === null) {
    pendingIoFlushHandle = window.requestAnimationFrame(() => {
      pendingIoFlushHandle = null;
      for (const entry of pendingIoWrites.values()) {
        writeIoWithSource(entry.kind, entry.channel, entry.value, entry.source);
      }
      pendingIoWrites.clear();
    });
  }
}
const standardExpanded = reactive<Record<IoKind, boolean>>({ di: true, ad: true, do: true });
const standardCounts = reactive<Record<IoKind, number>>({ di: 16, ad: 8, do: 16 });
const standardOffsets = reactive<Record<IoKind, number>>({ di: 0, ad: 0, do: 0 });
const signalDraft = reactive<SignalDraft>(createDefaultDraft());
const editingSignalId = ref<string | null>(null);

watch(() => signalDraft.control, (next, prev) => {
  if (editingSignalId.value) return;
  if (next === 'encoder' && prev !== 'encoder') {
    signalDraft.min = 0;
    signalDraft.max = 360;
    signalDraft.step = 1;
  }
});

const ioDo = computed(() => snapshot.value?.io?.do ?? []);
const ioDi = computed(() => snapshot.value?.io?.di ?? []);
const ioAd = computed(() => snapshot.value?.io?.ad ?? []);
const selectedPreset = computed(() => snapshot.value?.preset ?? 'core');
const doCount = computed(() => ioDo.value.length);
const activeEffects = computed(() => Object.entries(snapshot.value?.effects ?? {}).filter(([, value]) => Number(value) !== 0));
const dataJson = computed(() => JSON.stringify(snapshot.value ?? {}, null, 2));
const capabilitiesJson = computed(() => JSON.stringify(capabilities.value ?? {}, null, 2));

watch(ioDo, (next, previous) => recordIoArrayChanges('do', next.map(Number), previous?.map(Number)));
watch(ioDi, (next, previous) => recordIoArrayChanges('di', next.map(Number), previous?.map(Number)));
watch(ioAd, (next, previous) => recordIoArrayChanges('ad', next.map(Number), previous?.map(Number)));

const effectsText = computed(() => {
  const active = activeEffects.value.map(([name]) => name);
  return active.length ? active.join(', ') : '全部关闭';
});

// 通道语义与三维视图约定统一来自 motionChannels.ts，此处只叠加运行时值。
function withValue(spec: MotionChannelSpec, values: readonly number[]) {
  return { ...spec, value: Number(values[spec.channel] ?? 0) };
}

const motionAxes = computed(() => MOTION_POSE_OUTPUTS.map(spec => withValue(spec, ioDo.value)));
const motionControls = computed(() => MOTION_CONTROL_OUTPUTS.map(spec => withValue(spec, ioDo.value)));
const motionEffects = computed(() => MOTION_EFFECT_OUTPUTS.map(spec => withValue(spec, ioDo.value)));
const motionFeedback = computed(() => MOTION_STATUS_INPUTS.map(spec => withValue(spec, ioDi.value)));
const motionMechanismFeedback = computed(() => MOTION_MECH_STATUS_INPUTS.map(spec => withValue(spec, ioDi.value)));
const motionAnalogFeedback = computed(() => MOTION_ANALOG_INPUTS.map(spec => withValue(spec, ioAd.value)));

const motionSliderControls = computed(() => motionControls.value.filter(control => (control.max ?? 0) > 1));
const motionToggleControls = computed(() => motionControls.value.filter(control => (control.max ?? 0) <= 1));
const motionOutputSwitches = computed(() => [...motionToggleControls.value, ...motionEffects.value]);
const mechanismCommandButtons = [
  { label: '压杆下压', command: 'lapbar_down', note: '约 3s 锁紧到位' },
  { label: '压杆抬起', command: 'lapbar_up', note: '约 3s 抬升到位' },
  { label: '小车前进', command: 'carrier_presentation', note: '前进到演示位置' },
  { label: '小车回退', command: 'carrier_parked', note: '回退到初始位置' },
  { label: '小车保持', command: 'carrier_hold', note: '保持当前位置' },
  { label: '舱门打开', command: 'open', note: '门机构打开' },
  { label: '舱门关闭', command: 'close', note: '门机构关闭' },
  { label: '整机复位', command: 'reset', note: '恢复初始状态' },
] as const;

// 安全状态注入：告警/故障由插件维护为 DI[4]/DI[5]，用于验证宿主的降级与联锁分支。
const safetyCommandButtons = [
  { label: '注入告警', command: 'alarm_raise', note: 'DI[4] = 1' },
  { label: '清除告警', command: 'alarm_clear', note: 'DI[4] = 0' },
  { label: '注入故障', command: 'fault_raise', note: 'DI[5] = 1' },
  { label: '清除故障', command: 'fault_clear', note: 'DI[5] = 0' },
] as const;

const motionStateBadges = computed(() => {
  const motion = snapshot.value?.motion;
  if (!motion) return [] as Array<{ label: string; tone: string }>;
  const badges: Array<{ label: string; tone: string }> = [];
  badges.push(motion.enabled ? { label: '运动已使能', tone: 'ok' } : { label: '运动未使能', tone: 'warn' });
  if (motion.emergency) badges.push({ label: '急停激活', tone: 'danger' });
  if (motion.fault) badges.push({ label: '存在故障', tone: 'danger' });
  else if (motion.alarm) badges.push({ label: '存在告警', tone: 'warn' });
  return badges;
});

// ---- 动感平台视图侧重：三维视图与数据面板之间的可调分栏 ----
// 用户的关注重心会变：有时只盯机构动作（三维优先），有时只看状态/通道数据
// （数据优先），有时两者并重。三个预设只是把分隔条放到常用位置，之后可自由
// 拖动；比例持久化，下次打开保持。语义上「预设」是从比例反推出来的，所以拖动
// 到某个区间时高亮会自动跟着走，不会出现「显示并重但实际偏了」的矛盾状态。
const MOTION_SPLIT_KEY = 'simulator.motionSplit';
const MOTION_SPLIT_MIN = 18;
const MOTION_SPLIT_MAX = 82;
const MOTION_SPLIT_DEFAULT = 52;

function clampMotionSplit(value: number): number {
  if (!Number.isFinite(value)) return MOTION_SPLIT_DEFAULT;
  return Math.max(MOTION_SPLIT_MIN, Math.min(MOTION_SPLIT_MAX, Math.round(value)));
}
function readStoredMotionSplit(): number {
  const raw = window.localStorage.getItem(MOTION_SPLIT_KEY);
  return raw === null ? MOTION_SPLIT_DEFAULT : clampMotionSplit(Number(raw));
}

const motionSplit = ref<number>(readStoredMotionSplit());
const motionSplitDragging = ref(false);
const motionSplitEl = ref<HTMLElement | null>(null);
let motionSplitPointerId: number | null = null;

const motionFocus = computed<'view' | 'balanced' | 'data'>(() =>
  motionSplit.value >= 62 ? 'view' : motionSplit.value <= 40 ? 'data' : 'balanced'
);

function setMotionSplit(next: number): void {
  const clamped = clampMotionSplit(next);
  if (clamped === motionSplit.value) return;
  motionSplit.value = clamped;
  window.localStorage.setItem(MOTION_SPLIT_KEY, String(clamped));
}
function setMotionFocus(mode: 'view' | 'balanced' | 'data'): void {
  setMotionSplit(mode === 'view' ? 70 : mode === 'data' ? 30 : MOTION_SPLIT_DEFAULT);
}
function startMotionSplitDrag(event: PointerEvent): void {
  if (!motionSplitEl.value) return;
  motionSplitPointerId = event.pointerId;
  motionSplitDragging.value = true;
  try { (event.currentTarget as HTMLElement).setPointerCapture(event.pointerId); } catch { /* ignore */ }
  event.preventDefault();
}
function moveMotionSplitDrag(event: PointerEvent): void {
  if (motionSplitPointerId === null || event.pointerId !== motionSplitPointerId) return;
  const el = motionSplitEl.value;
  if (!el) return;
  const rect = el.getBoundingClientRect();
  if (rect.width <= 0) return;
  setMotionSplit(((event.clientX - rect.left) / rect.width) * 100);
}
function endMotionSplitDrag(event: PointerEvent): void {
  if (motionSplitPointerId !== null && event.pointerId === motionSplitPointerId) {
    try { (event.currentTarget as HTMLElement).releasePointerCapture(event.pointerId); } catch { /* ignore */ }
    motionSplitPointerId = null;
  }
  motionSplitDragging.value = false;
}
function onMotionSplitKeydown(event: KeyboardEvent): void {
  const step = event.shiftKey ? 8 : 3;
  if (event.key === 'ArrowLeft') setMotionSplit(motionSplit.value - step);
  else if (event.key === 'ArrowRight') setMotionSplit(motionSplit.value + step);
  else if (event.key === 'Home') setMotionSplit(MOTION_SPLIT_MIN);
  else if (event.key === 'End') setMotionSplit(MOTION_SPLIT_MAX);
  else return;
  event.preventDefault();
}

const standardMetrics = computed(() => [
  { label: 'DO 输出', value: doCount.value },
  { label: 'DI 激活', value: diOnCount.value },
  { label: 'AD 变化', value: adChangedCount.value },
]);

const customCards = computed<SignalCardPlacement[]>(() => {
  const used = new Set<string>();
  return customSignals.value.map(signal => {
    const span = cardSpan(signal);
    const saved = customCardPositions.value[signal.id];
    const position = saved && isFreeCell(saved.col, saved.row, used, span.colSpan, span.rowSpan) ? saved : findFreeCell(used, span.colSpan, span.rowSpan);
    occupyCells(position, span.colSpan, span.rowSpan, used);
    return { signal, col: position.col, row: position.row, colSpan: span.colSpan, rowSpan: span.rowSpan };
  });
});

function cardVisualHeight(card: SignalCardPlacement): number {
  return cardCollapsed(card.signal.id)
    ? COMPACT_GRID.h
    : card.rowSpan * NORMAL_GRID.h + (card.rowSpan - 1) * NORMAL_GRID.gap;
}

const rowMetrics = computed(() => {
  const cards = customCards.value;
  const maxUsedRow = cards.reduce((max, card) => Math.max(max, card.row + card.rowSpan - 1), -1);
  const totalRows = Math.max(CANVAS_MIN_ROWS, maxUsedRow + 5);
  const heights: number[] = Array.from({ length: totalRows }, () => Number(GRID_CELL_HEIGHT.value));
  for (const card of cards) {
    const collapsed = cardCollapsed(card.signal.id);
    if (collapsed || card.rowSpan <= 1) {
      heights[card.row] = Math.max(heights[card.row], cardVisualHeight(card));
      continue;
    }
    for (let row = card.row; row < card.row + card.rowSpan; row += 1) {
      heights[row] = Math.max(heights[row], NORMAL_GRID.h);
    }
  }
  const offsets: number[] = [];
  let cursor = 0;
  for (let row = 0; row < heights.length; row += 1) {
    offsets[row] = cursor;
    cursor += heights[row] + CARD_GAP.value;
  }
  return {
    heights,
    offsets,
    contentHeight: Math.max(0, cursor - CARD_GAP.value),
  };
});

const customCanvasStyle = computed(() => {
  const columns = Math.max(CANVAS_COLUMNS, customCards.value.reduce((max, card) => Math.max(max, card.col + card.colSpan), 0) + 6);
  // 网格随卡片步进对齐（并随 zoom 一起缩放），不再是无关的装饰底纹。
  const stepX = GRID_CELL_WIDTH.value + CARD_GAP.value;
  const stepY = GRID_CELL_HEIGHT.value + CARD_GAP.value;
  return {
    width: `${columns * GRID_CELL_WIDTH.value + Math.max(0, columns - 1) * CARD_GAP.value}px`,
    height: `${rowMetrics.value.contentHeight}px`,
    zoom: String(customZoom.value),
    backgroundImage:
      'linear-gradient(to right, rgba(31, 41, 51, 0.055) 1px, transparent 1px), linear-gradient(to bottom, rgba(31, 41, 51, 0.055) 1px, transparent 1px)',
    backgroundSize: `${stepX}px ${stepY}px`,
    // 负偏移：网格线要落在卡片步距的「间隙中央」。若用 +gap/2，线会落在
    // 卡片内部 6px 处（被不透明卡片盖住），空白区看上去整体偏移 6px。
    backgroundPosition: `${-CARD_GAP.value / 2}px ${-CARD_GAP.value / 2}px`,
  };
});

// Group → background color for the on-canvas zone band that visually separates
// signal groups (analogous to LGraphGroup boxes in the blueprint canvas).
const ZONE_PALETTE: Record<string, string> = {
  '操作面板':   '#3a86ff',
  '姿态指令':   '#1f9d55',
  '姿态反馈':   '#0a8a8a',
  '系统状态':   '#7f8c9b',
  '环境特效':   '#5c6bc0',
  '特效反馈':   '#3949ab',
  '压杆机构':   '#9c6644',
  '压杆反馈':   '#b08968',
  '门控':       '#e07a14',
  '门控反馈':   '#c2410c',
  '载具转运':   '#7c3aed',
  '载具反馈':   '#5b21b6',
};
function zoneColorFor(name: string): string {
  if (ZONE_PALETTE[name]) return ZONE_PALETTE[name];
  // Stable hash → hue so user-defined groups stay consistent between renders.
  let h = 0;
  for (let i = 0; i < name.length; i += 1) h = (h * 31 + name.charCodeAt(i)) >>> 0;
  return `hsl(${h % 360}, 55%, 45%)`;
}

interface SignalZone {
  group: string;
  color: string;
  col: number; row: number;
  colSpan: number; rowSpan: number;
  count: number;
}
const signalZones = computed<SignalZone[]>(() => {
  const cards = customCards.value;
  const map = new Map<string, { color: string; minCol: number; maxCol: number; minRow: number; maxRow: number; count: number }>();
  for (const card of cards) {
    const grp = card.signal.group;
    if (!grp) continue;
    const acc = map.get(grp);
    const right = card.col + card.colSpan - 1;
    const bottom = card.row + card.rowSpan - 1;
    if (!acc) {
      map.set(grp, { color: zoneColorFor(grp), minCol: card.col, maxCol: right, minRow: card.row, maxRow: bottom, count: 1 });
    } else {
      acc.minCol = Math.min(acc.minCol, card.col);
      acc.maxCol = Math.max(acc.maxCol, right);
      acc.minRow = Math.min(acc.minRow, card.row);
      acc.maxRow = Math.max(acc.maxRow, bottom);
      acc.count += 1;
    }
  }
  const zones: SignalZone[] = [];
  for (const [group, v] of map.entries()) {
    zones.push({
      group, color: v.color,
      col: v.minCol, row: v.minRow,
      colSpan: v.maxCol - v.minCol + 1,
      rowSpan: v.maxRow - v.minRow + 1,
      count: v.count,
    });
  }
  return zones;
});

function zoneStyle(zone: SignalZone): Record<string, string> {
  const padX = 10, padY = 10, headPad = 18;
  const x = zone.col * (GRID_CELL_WIDTH.value + CARD_GAP.value) - padX;
  const y = (rowMetrics.value.offsets[zone.row] ?? 0) - padY - headPad;
  const w = zone.colSpan * GRID_CELL_WIDTH.value + (zone.colSpan - 1) * CARD_GAP.value + padX * 2;
  let contentHeight = 0;
  for (let row = zone.row; row < zone.row + zone.rowSpan; row += 1) {
    contentHeight += rowMetrics.value.heights[row] ?? GRID_CELL_HEIGHT.value;
    if (row < zone.row + zone.rowSpan - 1) contentHeight += CARD_GAP.value;
  }
  const h = contentHeight + padY * 2 + headPad;
  return {
    transform: `translate(${x}px, ${y}px)`,
    width: `${w}px`,
    height: `${h}px`,
    '--zone-color': zone.color,
  };
}

const ioDoOnCount = computed(() => ioDo.value.filter(value => Number(value) !== 0).length);
const visibleDi = computed(() => visibleIoValues(ioDi.value, 'di'));
const visibleDo = computed(() => visibleIoValues(ioDo.value, 'do'));
const visibleAd = computed(() => visibleIoValues(ioAd.value, 'ad'));

watch(customSignals, value => {
  const signalIds = new Set(value.map(signal => signal.id));
  const nextPositions: Record<string, SignalPosition> = {};
  for (const [id, position] of Object.entries(customCardPositions.value)) {
    if (signalIds.has(id)) nextPositions[id] = position;
  }
  customCardPositions.value = nextPositions;
}, { deep: true });

watch(layoutMode, () => {
  window.requestAnimationFrame(updateWorkspaceColumns);
});

watch([customSignals, customCardPositions, customZoom, customScroll, sceneRules], () => {
  if (suppressSceneSave) return;
  if (sceneSaveTimer) clearTimeout(sceneSaveTimer);
  sceneSaveTimer = setTimeout(persistActiveScene, 400);
}, { deep: true });

function createDefaultDraft(): SignalDraft {
  return {
    name: '新信号',
    group: '日常调试',
    kind: 'do',
    channel: 0,
    control: 'switch',
    min: 0,
    max: 1000,
    step: 1,
    onValue: 1,
    offValue: 0,
    hotkey: '',
  };
}

watch(customZoom, value => {
  zoomInputDraft.value = String(Math.round(value * 100));
}, { immediate: true });

const minimapData = computed(() => {
  const cards = customCards.value;
  if (cards.length === 0) {
    return { contentW: 1, contentH: 1, cards: [] as Array<{ id: string; x: number; y: number; w: number; h: number; selected: boolean }> };
  }
  const cell = GRID_CELL_WIDTH.value + CARD_GAP.value;
  const maxCol = Math.max(CANVAS_COLUMNS, ...cards.map(c => c.col + c.colSpan + 2));
  return {
    contentW: maxCol * cell,
    contentH: rowMetrics.value.contentHeight,
    cards: cards.map(c => ({
      id: c.signal.id,
      x: c.col * cell,
      y: rowMetrics.value.offsets[c.row] ?? 0,
      w: c.colSpan * GRID_CELL_WIDTH.value + (c.colSpan - 1) * CARD_GAP.value,
      h: cardVisualHeight(c),
      selected: selectedSignalIds.value.has(c.signal.id),
    })),
  };
});

const minimapViewport = computed(() => {
  const data = minimapData.value;
  if (!data || data.contentW <= 0 || data.contentH <= 0) return null;
  const ws = customWorkspace.value;
  const visW = (ws?.clientWidth ?? 800) / Math.max(0.1, customZoom.value);
  const visH = (ws?.clientHeight ?? 600) / Math.max(0.1, customZoom.value);
  const sx = customScroll.value.left / Math.max(0.1, customZoom.value);
  const sy = customScroll.value.top / Math.max(0.1, customZoom.value);
  return { x: sx, y: sy, w: visW, h: visH };
});

function scrollMinimapTo(event: PointerEvent | MouseEvent, smooth: boolean): void {
  const data = minimapData.value;
  const ws = customWorkspace.value;
  if (!data || !ws) return;
  const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
  const fx = Math.max(0, Math.min(1, (event.clientX - rect.left) / rect.width));
  const fy = Math.max(0, Math.min(1, (event.clientY - rect.top) / rect.height));
  const targetX = fx * data.contentW * customZoom.value - ws.clientWidth / 2;
  const targetY = fy * data.contentH * customZoom.value - ws.clientHeight / 2;
  ws.scrollTo({ left: Math.max(0, targetX), top: Math.max(0, targetY), behavior: smooth ? 'smooth' : 'auto' });
}
function handleMinimapClick(event: MouseEvent): void {
  scrollMinimapTo(event, true);
}
let minimapDragActive = false;
function startMinimapDrag(event: PointerEvent): void {
  minimapDragActive = true;
  (event.currentTarget as HTMLElement).setPointerCapture?.(event.pointerId);
  scrollMinimapTo(event, false);
  event.preventDefault();
}
function dragMinimap(event: PointerEvent): void {
  if (!minimapDragActive) return;
  scrollMinimapTo(event, false);
}
function endMinimapDrag(event: PointerEvent): void {
  minimapDragActive = false;
  (event.currentTarget as HTMLElement).releasePointerCapture?.(event.pointerId);
}

function loadCustomCardPositions(): Record<string, SignalPosition> {
  const stored = window.localStorage.getItem(CUSTOM_LAYOUT_KEY);
  if (stored) {
    try {
      const parsed = JSON.parse(stored) as Record<string, SignalPosition>;
      if (parsed && typeof parsed === 'object') return parsed;
    } catch {
      window.localStorage.removeItem(CUSTOM_LAYOUT_KEY);
    }
  }
  return {};
}

function loadCustomSignals(): CustomSignal[] {
  const stored = window.localStorage.getItem(CUSTOM_SIGNALS_KEY);
  if (stored) {
    try {
      const parsed = JSON.parse(stored) as CustomSignal[];
      if (Array.isArray(parsed)) return parsed;
    } catch {
      window.localStorage.removeItem(CUSTOM_SIGNALS_KEY);
    }
  }
  return defaultSeedSignals();
}

function defaultSeedSignals(): CustomSignal[] {
  return defaultSeedScene().signals;
}

// Build the protocol-aligned default scene with explicit grid positions per
// signal so groups get clean rows instead of one giant horizontal strip.
// Layout (col, row) — keep groups visually banded; bands match `.signal-zone`
// overlays rendered in the workspace.
function defaultSeedScene(): { signals: CustomSignal[]; positions: Record<string, SignalPosition> } {
  const signals: CustomSignal[] = [];
  const positions: Record<string, SignalPosition> = {};
  const mk = (
    name: string, group: string, kind: IoKind, channel: number,
    control: ControlKind, col: number, row: number, opts: Partial<CustomSignal> = {},
  ): void => {
    const sig: CustomSignal = {
      id: createId(), name, group, kind, channel, control,
      min: 0, max: 1, step: 1, onValue: 1, offValue: 0,
      ...opts,
    };
    signals.push(sig);
    positions[sig.id] = { col, row };
  };

  // === 操作面板 (row 0) ===
  mk('运动使能', '操作面板', 'do', 11, 'switch',    0, 0);
  mk('急停',     '操作面板', 'do', 10, 'switch',    1, 0);
  mk('复位',     '操作面板', 'do',  9, 'momentary', 2, 0);
  mk('速度等级', '操作面板', 'do',  8, 'slider',    3, 0, { min: 1, max: 5, step: 1, onValue: 3 });
  // === 姿态指令 (row 2) — sliders span 2 cols ===
  mk('俯仰指令 (°)',  '姿态指令', 'do', 1, 'slider', 0, 2, { min: -30, max: 30, step: 1, onValue: 15 });
  mk('偏航指令 (°)',  '姿态指令', 'do', 2, 'slider', 2, 2, { min: -30, max: 30, step: 1, onValue: 10 });
  mk('横滚指令 (°)',  '姿态指令', 'do', 3, 'slider', 4, 2, { min: -30, max: 30, step: 1, onValue: 10 });
  mk('升沉指令 (mm)', '姿态指令', 'do', 6, 'slider', 6, 2, { min: -100, max: 100, step: 1, onValue: 50 });
  // === 姿态反馈 (row 4) — trace spans 3×2 ===
  mk('实际俯仰',   '姿态反馈', 'ad', 0, 'gauge', 0, 4, { min: -30, max: 30, step: 1, onValue: 30 });
  mk('实际偏航',   '姿态反馈', 'ad', 1, 'gauge', 1, 4, { min: -30, max: 30, step: 1, onValue: 30 });
  mk('实际横滚',   '姿态反馈', 'ad', 2, 'gauge', 2, 4, { min: -30, max: 30, step: 1, onValue: 30 });
  mk('实际升沉',   '姿态反馈', 'ad', 5, 'trace', 3, 4, { min: -100, max: 100, step: 1, onValue: 100 });
  mk('运动进度 %', '姿态反馈', 'ad', 8, 'gauge', 6, 4, { min: 0, max: 100, step: 1, onValue: 100 });
  // === 系统状态 (row 7) ===
  mk('系统就绪',   '系统状态', 'di', 0, 'indicator', 0, 7);
  mk('运动已使能', '系统状态', 'di', 1, 'indicator', 1, 7);
  mk('急停激活',   '系统状态', 'di', 3, 'indicator', 2, 7);
  mk('故障',       '系统状态', 'di', 5, 'indicator', 3, 7);
  mk('忙碌',       '系统状态', 'di', 7, 'indicator', 4, 7);
  // === 环境特效 (row 9) ===
  ['喷水', '飘雪', '风效', '雾效', '热风', '闪电', '震动'].forEach((nm, i) => {
    mk(nm, '环境特效', 'do', 16 + i, 'switch', i, 9);
  });
  // === 特效反馈 (row 11) ===
  ['喷水状态', '飘雪状态', '风效状态', '雾效状态', '热风状态', '闪电状态', '震动状态'].forEach((nm, i) => {
    mk(nm, '特效反馈', 'di', 16 + i, 'indicator', i, 11);
  });
  // === 压杆机构 (row 13) ===
  mk('压杆下压', '压杆机构', 'do', 33, 'momentary', 0, 13);
  mk('压杆抬升', '压杆机构', 'do', 34, 'momentary', 1, 13);
  // === 压杆反馈 (row 15) ===
  mk('安全带锁止', '压杆反馈', 'di', 32, 'indicator', 0, 15);
  mk('压杆已下压', '压杆反馈', 'di', 33, 'indicator', 1, 15);
  mk('压杆已抬起', '压杆反馈', 'di', 34, 'indicator', 2, 15);
  mk('压杆位置 %', '压杆反馈', 'ad', 18, 'gauge',     3, 15, { min: 0, max: 100, step: 1, onValue: 100 });
  // === 门控 (row 17) ===
  mk('开门', '门控', 'do', 35, 'momentary', 0, 17);
  mk('关门', '门控', 'do', 36, 'momentary', 1, 17);
  // === 门控反馈 (row 19) ===
  mk('门已开',   '门控反馈', 'di', 35, 'indicator', 0, 19);
  mk('门已关',   '门控反馈', 'di', 36, 'indicator', 1, 19);
  mk('开门中',   '门控反馈', 'di', 37, 'indicator', 2, 19);
  mk('关门中',   '门控反馈', 'di', 38, 'indicator', 3, 19);
  mk('门位置 %', '门控反馈', 'ad', 16, 'gauge',     4, 19, { min: 0, max: 100, step: 1, onValue: 100 });
  // === 载具转运 (row 21) ===
  mk('小车前进', '载具转运', 'do', 44, 'momentary', 0, 21);
  mk('小车回退', '载具转运', 'do', 45, 'momentary', 1, 21);
  mk('小车保持', '载具转运', 'do', 46, 'momentary', 2, 21);
  // === 载具反馈 (row 23) ===
  mk('演示位到达', '载具反馈', 'di', 48, 'indicator', 0, 23);
  mk('初始位到达', '载具反馈', 'di', 49, 'indicator', 1, 23);
  mk('前进中',     '载具反馈', 'di', 50, 'indicator', 2, 23);
  mk('回退中',     '载具反馈', 'di', 51, 'indicator', 3, 23);
  mk('保持中',     '载具反馈', 'di', 52, 'indicator', 4, 23);
  mk('小车位置 %', '载具反馈', 'ad', 22, 'gauge',     5, 23, { min: 0, max: 100, step: 1, onValue: 100 });

  return { signals, positions };
}

function isMotionPlatformSeedScene(scene: SimulatorScene): boolean {
  return scene.name.includes('动感平台仿真')
    || !!(scene.graph && scene.graph.__iosim_seed__ === 'motionPlatform')
    || !!(scene as any).seededExample;
}

function graphNeedsMotionPlatformUpgrade(graph: any): boolean {
  if (!graph || !Array.isArray(graph.nodes) || graph.nodes.length === 0) return false;
  const requiredChannels = new Set([33, 34, 44, 45, 46, 48, 49, 50, 51, 52, 18, 22]);
  for (const node of graph.nodes) {
    const channel = Number(node?.properties?.channel);
    if (Number.isFinite(channel)) requiredChannels.delete(channel);
    const srcChannel = Number(node?.properties?.srcChannel);
    if (Number.isFinite(srcChannel)) requiredChannels.delete(srcChannel);
    const dstChannel = Number(node?.properties?.dstChannel);
    if (Number.isFinite(dstChannel)) requiredChannels.delete(dstChannel);
    if (requiredChannels.size === 0) return false;
  }
  return requiredChannels.size > 0;
}

function upgradeMotionPlatformScene(scene: SimulatorScene): boolean {
  if (!isMotionPlatformSeedScene(scene)) return false;
  const seed = defaultSeedScene();
  const existingKeys = new Set(scene.signals.map(signal => `${signal.kind}:${signal.channel}`));
  let changed = false;
  for (const signal of seed.signals) {
    const key = `${signal.kind}:${signal.channel}`;
    if (existingKeys.has(key)) continue;
    const nextSignal = { ...signal, id: createId() };
    scene.signals.push(nextSignal);
    scene.positions[nextSignal.id] = seed.positions[signal.id];
    changed = true;
  }
  if (graphNeedsMotionPlatformUpgrade(scene.graph)) {
    scene.graph = MOTION_PLATFORM_SEED;
    delete (scene as any).seededExample;
    changed = true;
  }
  return changed;
}

function createId(): string {
  return `sig-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
}

function newSceneId(): string {
  return `scene-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 6)}`;
}

function bootstrapScenes(): { list: SimulatorScene[]; active: string } {
  const raw = window.localStorage.getItem(SCENES_KEY);
  if (raw) {
    try {
      const parsed = JSON.parse(raw);
      // v2 envelope { version, scenes } or legacy v1 array.
      const list: SimulatorScene[] | null = Array.isArray(parsed)
        ? parsed as SimulatorScene[]
        : (parsed && Array.isArray(parsed.scenes)) ? parsed.scenes as SimulatorScene[] : null;
      if (list && list.length > 0) {
        let changed = false;
        for (const scene of list) {
          changed = upgradeMotionPlatformScene(scene) || changed;
        }
        if (changed) {
          const payload = Array.isArray(parsed) ? list : { ...(parsed ?? {}), version: 2, scenes: list };
          window.localStorage.setItem(SCENES_KEY, JSON.stringify(payload));
        }
        const stored = window.localStorage.getItem(ACTIVE_SCENE_KEY) ?? '';
        const active = list.some(scene => scene.id === stored) ? stored : list[0].id;
        return { list, active };
      }
    } catch {
      window.localStorage.removeItem(SCENES_KEY);
    }
  }
  // Prefer legacy v1 storage if present (preserves user data); otherwise seed
  // a fresh protocol-aligned scene with explicit grid positions per group.
  const hasLegacy = !!window.localStorage.getItem(CUSTOM_SIGNALS_KEY);
  const seed = hasLegacy ? null : defaultSeedScene();
  const legacySignals = hasLegacy ? loadCustomSignals() : seed!.signals;
  const legacyPositions = hasLegacy ? loadCustomCardPositions() : seed!.positions;
  const scene: SimulatorScene = {
    id: newSceneId(),
    name: '动感平台仿真',
    signals: legacySignals,
    positions: legacyPositions,
    zoom: 1,
    scroll: { left: 0, top: 0 },
    graph: MOTION_PLATFORM_SEED,
    updatedAt: Date.now(),
  };
  window.localStorage.removeItem(CUSTOM_SIGNALS_KEY);
  window.localStorage.removeItem(CUSTOM_LAYOUT_KEY);
  window.localStorage.setItem(SCENES_KEY, JSON.stringify([scene]));
  window.localStorage.setItem(ACTIVE_SCENE_KEY, scene.id);
  return { list: [scene], active: scene.id };
}

// ---------------------------------------------------------------------------
// 场景作用域：让一个用户为不同预设/实例维护独立的画布集合。
// 缺省 shared（所有实例可见），兼容旧数据。
// ---------------------------------------------------------------------------
const currentPreset = computed(() => snapshot.value?.preset ?? 'motion');

function sceneScopeOf(scene: SimulatorScene): SceneScope {
  return scene.scope ?? { kind: 'shared' };
}

function sceneMatchesScope(scene: SimulatorScene): boolean {
  const scope = sceneScopeOf(scene);
  if (scope.kind === 'preset') return scope.value === currentPreset.value;
  if (scope.kind === 'instance') return Number(scope.value) === selectedIndex.value;
  return true;
}

const visibleScenes = computed(() => {
  const matched = scenes.value.filter(scene => scene.id === activeSceneId.value || sceneMatchesScope(scene));
  return matched.length > 0 ? matched : scenes.value;
});

function sceneScopeLabel(scene: SimulatorScene): string {
  const scope = sceneScopeOf(scene);
  if (scope.kind === 'preset') return `预设 ${scope.value}`;
  if (scope.kind === 'instance') return `实例 #${scope.value}`;
  return '共享';
}

function selectSceneScopeFromEvent(event: Event): void {
  const kind = (event.target as HTMLSelectElement).value as SceneScopeKind;
  const target = scenes.value.find(scene => scene.id === activeSceneId.value);
  if (!target) return;
  target.scope = kind === 'shared'
    ? { kind: 'shared' }
    : { kind, value: kind === 'preset' ? currentPreset.value : selectedIndex.value };
  schedulePersistScene();
}

const activeSceneScopeKind = computed<SceneScopeKind>(() => {
  const scene = scenes.value.find(item => item.id === activeSceneId.value);
  return scene ? sceneScopeOf(scene).kind : 'shared';
});

// 非本机访问提示：Android 真机调试页监听 0.0.0.0 且无鉴权，局域网内任何人可写 IO。
const isRemoteAccess = computed(() => {
  if (typeof window === 'undefined') return false;
  const host = window.location.hostname;
  return host !== '' && host !== '127.0.0.1' && host !== 'localhost' && host !== '::1';
});

// ---------------------------------------------------------------------------
// 撤销/重做：覆盖自定义工作区（信号 + 布局 + 联动规则），不含蓝图图结构。
// ---------------------------------------------------------------------------
const HISTORY_LIMIT = 50;
const undoStack = ref<WorkspaceSnapshot[]>([]);
const redoStack = ref<WorkspaceSnapshot[]>([]);
let suppressHistory = false;

function snapshotWorkspace(): WorkspaceSnapshot {
  return {
    signals: customSignals.value.map(item => ({ ...item })),
    positions: { ...customCardPositions.value },
    rules: sceneRules.value.map(rule => ({ ...rule })),
  };
}

/** 在离散编辑动作前调用，记录一步历史。 */
function pushHistory(): void {
  if (suppressHistory) return;
  undoStack.value = [...undoStack.value, snapshotWorkspace()].slice(-HISTORY_LIMIT);
  redoStack.value = [];
}

function restoreWorkspace(state: WorkspaceSnapshot): void {
  suppressHistory = true;
  customSignals.value = state.signals.map(item => ({ ...item }));
  customCardPositions.value = { ...state.positions };
  sceneRules.value = state.rules.map(rule => ({ ...rule }));
  lastRuleResult = {};
  selectedSignalIds.value = new Set();
  window.requestAnimationFrame(() => {
    suppressHistory = false;
  });
  schedulePersistScene();
}

function undo(): void {
  if (undoStack.value.length === 0) return;
  const previous = undoStack.value[undoStack.value.length - 1];
  undoStack.value = undoStack.value.slice(0, -1);
  redoStack.value = [...redoStack.value, snapshotWorkspace()].slice(-HISTORY_LIMIT);
  restoreWorkspace(previous);
}

function redo(): void {
  if (redoStack.value.length === 0) return;
  const next = redoStack.value[redoStack.value.length - 1];
  redoStack.value = redoStack.value.slice(0, -1);
  undoStack.value = [...undoStack.value, snapshotWorkspace()].slice(-HISTORY_LIMIT);
  restoreWorkspace(next);
}

const canUndo = computed(() => undoStack.value.length > 0);
const canRedo = computed(() => redoStack.value.length > 0);

function persistActiveScene(): void {
  const target = scenes.value.find(scene => scene.id === activeSceneId.value);
  if (!target) return;
  target.signals = customSignals.value.map(item => ({ ...item }));
  target.positions = { ...customCardPositions.value };
  target.zoom = customZoom.value;
  target.scroll = { ...customScroll.value };
  target.rules = sceneRules.value.map(r => ({ ...r }));
  if (blueprintEngine) {
    try { target.graph = blueprintEngine.serialize(); } catch { /* ignore */ }
  }
  target.updatedAt = Date.now();
  // Tag persisted payload with a schema version so future migrations can do
  // structural upgrades safely.
  const payload = { version: 2, scenes: scenes.value };
  window.localStorage.setItem(SCENES_KEY, JSON.stringify(payload));
  window.localStorage.setItem(ACTIVE_SCENE_KEY, activeSceneId.value);
}

function applyScene(sceneId: string): void {
  const target = scenes.value.find(scene => scene.id === sceneId);
  if (!target) return;
  suppressSceneSave = true;
  undoStack.value = [];
  redoStack.value = [];
  customSignals.value = target.signals.map(item => ({ ...item }));
  customCardPositions.value = { ...target.positions };
  customZoom.value = target.zoom;
  customScroll.value = { ...target.scroll };
  sceneRules.value = (target.rules ?? []).map(r => ({ ...r }));
  lastRuleResult = {};
  pendingGraphLoad = target.graph ?? null;
  if (blueprintEngine && pendingGraphLoad) {
    try { blueprintEngine.load(pendingGraphLoad); pendingGraphLoad = null; } catch { /* ignore */ }
  }
  activeSceneId.value = sceneId;
  window.localStorage.setItem(ACTIVE_SCENE_KEY, sceneId);
  window.requestAnimationFrame(() => {
    const target = customWorkspace.value;
    if (target) {
      target.scrollLeft = customScroll.value.left;
      target.scrollTop = customScroll.value.top;
    }
    suppressSceneSave = false;
  });
}

function selectSceneFromEvent(event: Event): void {
  const value = (event.target as HTMLSelectElement).value;
  if (!value || value === activeSceneId.value) return;
  if (sceneSaveTimer) {
    clearTimeout(sceneSaveTimer);
    sceneSaveTimer = null;
    persistActiveScene();
  }
  applyScene(value);
}

function createScene(): void {
  if (sceneSaveTimer) { clearTimeout(sceneSaveTimer); persistActiveScene(); sceneSaveTimer = null; }
  const baseName = '新场景';
  let counter = 1;
  let name = baseName;
  const taken = new Set(scenes.value.map(scene => scene.name));
  while (taken.has(name)) { counter += 1; name = `${baseName} ${counter}`; }
  const scene: SimulatorScene = {
    id: newSceneId(),
    name,
    signals: [],
    positions: {},
    zoom: 1,
    scroll: { left: 0, top: 0 },
    updatedAt: Date.now(),
  };
  scenes.value = [...scenes.value, scene];
  applyScene(scene.id);
  persistActiveScene();
}

function duplicateScene(): void {
  const current = scenes.value.find(scene => scene.id === activeSceneId.value);
  if (!current) return;
  if (sceneSaveTimer) { clearTimeout(sceneSaveTimer); persistActiveScene(); sceneSaveTimer = null; }
  const scene: SimulatorScene = {
    id: newSceneId(),
    name: `${current.name} 副本`,
    signals: current.signals.map(item => ({ ...item, id: createId() })),
    positions: {},
    zoom: current.zoom,
    scroll: { ...current.scroll },
    updatedAt: Date.now(),
  };
  // 复制时主动重新分配 id，所以位置无法直接迁移；保留当前画布顺序即可。
  scenes.value = [...scenes.value, scene];
  applyScene(scene.id);
  persistActiveScene();
}

function deleteCurrentScene(): void {
  if (scenes.value.length <= 1) return;
  const remaining = scenes.value.filter(scene => scene.id !== activeSceneId.value);
  scenes.value = remaining;
  applyScene(remaining[0].id);
  persistActiveScene();
}

function startRenameScene(): void {
  const current = scenes.value.find(scene => scene.id === activeSceneId.value);
  if (!current) return;
  sceneRenameId.value = current.id;
  sceneRenameValue.value = current.name;
}

function commitSceneRename(): void {
  const id = sceneRenameId.value;
  if (!id) return;
  const name = sceneRenameValue.value.trim();
  if (name) {
    const target = scenes.value.find(scene => scene.id === id);
    if (target) {
      target.name = name;
      target.updatedAt = Date.now();
      persistActiveScene();
    }
  }
  sceneRenameId.value = null;
  sceneRenameValue.value = '';
}

function exportActiveScene(): void {
  const target = scenes.value.find(scene => scene.id === activeSceneId.value);
  if (!target) return;
  const blob = new Blob([JSON.stringify(target, null, 2)], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = `${target.name || 'scene'}.simulator.json`;
  document.body.appendChild(link);
  link.click();
  document.body.removeChild(link);
  URL.revokeObjectURL(url);
}

async function importSceneFromFile(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  try {
    const text = await file.text();
    const parsed = JSON.parse(text) as Partial<SimulatorScene>;
    if (!parsed || !Array.isArray(parsed.signals)) throw new Error('invalid');
    const scene: SimulatorScene = {
      id: newSceneId(),
      name: typeof parsed.name === 'string' && parsed.name ? parsed.name : '导入场景',
      signals: parsed.signals.map(item => ({ ...item, id: createId() })),
      positions: {},
      zoom: typeof parsed.zoom === 'number' ? parsed.zoom : 1,
      scroll: { left: 0, top: 0 },
      updatedAt: Date.now(),
    };
    scenes.value = [...scenes.value, scene];
    applyScene(scene.id);
    persistActiveScene();
  } catch {
    importMessage.value = '场景 JSON 解析失败，请检查文件。';
  }
}

function handleWorkspaceScroll(event: Event): void {
  const target = event.currentTarget as HTMLElement;
  customScroll.value = { left: target.scrollLeft, top: target.scrollTop };
}

function instanceTitle(deviceIndex: number): string {
  return deviceIndex > 0 ? `Simulator-${deviceIndex}` : 'Simulator';
}

function instancePreset(deviceIndex: number): string {
  return instances.value.find(item => item.device_index === deviceIndex)?.snapshot?.preset ?? 'core';
}

function transportLabel(value: string): string {
  return value === 'websocket' ? 'Live socket' : value === 'sse' ? 'Stream fallback' : value === 'polling' ? 'Polling fallback' : 'Offline';
}

function numericStep(kind: IoKind): number {
  return kind === 'ad' ? 10 : 1;
}

function channelLabel(kind: IoKind, channel: number): string {
  const prefix = kind === 'di' ? 'Button' : kind === 'ad' ? 'Axis' : 'OAxis';
  return `${prefix}_${String(channel).padStart(2, '0')}`;
}

function protocolLabel(kind: IoKind, channel: number): string {
  return `${kind.toUpperCase()}[${channel}]`;
}

function signalTitle(signal: CustomSignal): string {
  const name = signal.name.trim();
  return /^D[IO]\[\d+\]$/i.test(name) || /^AD\[\d+\]$/i.test(name) ? channelLabel(signal.kind, signal.channel) : name || channelLabel(signal.kind, signal.channel);
}

function signalMeta(signal: CustomSignal): string {
  const label = channelLabel(signal.kind, signal.channel);
  return signalTitle(signal) === label ? '' : label;
}

function signalOn(signal: CustomSignal): boolean {
  return currentIoValue(signal.kind, signal.channel) !== signal.offValue;
}

function binaryLabel(value: number): string {
  return value !== 0 ? '开' : '关';
}

function parseValue(rawValue: string): number {
  const value = Number.parseFloat(rawValue);
  return Number.isFinite(value) ? value : 0;
}

function currentIoValue(kind: IoKind, channel: number): number {
  const values = kind === 'do' ? ioDo.value : kind === 'di' ? ioDi.value : ioAd.value;
  return Number(values[channel] ?? 0);
}

function cellKey(col: number, row: number): string {
  return `${col}:${row}`;
}

function cardSpan(signal: CustomSignal): { colSpan: number; rowSpan: number } {
  if (cardCollapsed(signal.id)) return { colSpan: 1, rowSpan: 1 };
  if (signal.control === 'trace') return { colSpan: 3, rowSpan: 2 };
  if (signal.control === 'slider' || signal.control === 'stepper' || signal.control === 'encoder') return { colSpan: 2, rowSpan: 1 };
  if (signal.control === 'number') return { colSpan: 1, rowSpan: 1 };
  return { colSpan: 1, rowSpan: 1 };
}

function occupyCells(position: SignalPosition, colSpan: number, rowSpan: number, used: Set<string>): void {
  for (let row = position.row; row < position.row + rowSpan; row += 1) {
    for (let col = position.col; col < position.col + colSpan; col += 1) {
      used.add(cellKey(col, row));
    }
  }
}

function isFreeCell(col: number, row: number, used: Set<string>, colSpan = 1, rowSpan = 1): boolean {
  if (col < 0 || row < 0) return false;
  for (let checkRow = row; checkRow < row + rowSpan; checkRow += 1) {
    for (let checkCol = col; checkCol < col + colSpan; checkCol += 1) {
      if (used.has(cellKey(checkCol, checkRow))) return false;
    }
  }
  return true;
}

function findFreeCell(used: Set<string>, colSpan = 1, rowSpan = 1): SignalPosition {
  const columns = Math.max(1, workspaceColumns.value);
  for (let row = 0; row < 200; row += 1) {
    for (let col = 0; col < columns; col += 1) {
      if (isFreeCell(col, row, used, colSpan, rowSpan)) return { col, row };
    }
  }
  return { col: 0, row: 0 };
}

function viewportGridBounds(): { col: number; row: number; cols: number; rows: number } {
  const ws = customWorkspace.value;
  const zoom = Math.max(0.1, customZoom.value);
  const cellW = (GRID_CELL_WIDTH.value + CARD_GAP.value) * zoom;
  const cellH = (GRID_CELL_HEIGHT.value + CARD_GAP.value) * zoom;
  const sx = customScroll.value.left;
  const sy = customScroll.value.top;
  const visW = ws?.clientWidth ?? 800;
  const visH = ws?.clientHeight ?? 600;
  return {
    col: Math.max(0, Math.floor(sx / cellW)),
    row: Math.max(0, Math.floor(sy / cellH)),
    cols: Math.max(1, Math.floor(visW / cellW)),
    rows: Math.max(1, Math.floor(visH / cellH)),
  };
}

function findFreeCellInViewport(used: Set<string>, colSpan = 1, rowSpan = 1): SignalPosition | null {
  const v = viewportGridBounds();
  const colMax = Math.min(workspaceColumns.value, v.col + v.cols) - colSpan;
  const rowMax = v.row + v.rows - rowSpan;
  for (let row = v.row; row <= rowMax; row += 1) {
    for (let col = v.col; col <= colMax; col += 1) {
      if (isFreeCell(col, row, used, colSpan, rowSpan)) return { col, row };
    }
  }
  return null;
}

function buildUsedCellSet(excludeId?: string): Set<string> {
  const used = new Set<string>();
  for (const card of customCards.value) {
    if (excludeId && card.signal.id === excludeId) continue;
    for (let dx = 0; dx < card.colSpan; dx += 1) {
      for (let dy = 0; dy < card.rowSpan; dy += 1) {
        used.add(cellKey(card.col + dx, card.row + dy));
      }
    }
  }
  return used;
}

function scrollSignalIntoView(signalId: string): void {
  const ws = customWorkspace.value;
  if (!ws) return;
  const placement = customCards.value.find(c => c.signal.id === signalId);
  if (!placement) return;
  const zoom = Math.max(0.1, customZoom.value);
  const x = placement.col * (GRID_CELL_WIDTH.value + CARD_GAP.value) * zoom;
  const y = (rowMetrics.value.offsets[placement.row] ?? 0) * zoom;
  const w = placement.colSpan * GRID_CELL_WIDTH.value * zoom;
  const h = cardVisualHeight(placement) * zoom;
  const sx = ws.scrollLeft;
  const sy = ws.scrollTop;
  const margin = 32;
  let nextX = sx;
  let nextY = sy;
  if (x < sx + margin) nextX = Math.max(0, x - margin);
  else if (x + w > sx + ws.clientWidth - margin) nextX = x + w - ws.clientWidth + margin;
  if (y < sy + margin) nextY = Math.max(0, y - margin);
  else if (y + h > sy + ws.clientHeight - margin) nextY = y + h - ws.clientHeight + margin;
  if (nextX !== sx || nextY !== sy) ws.scrollTo({ left: nextX, top: nextY, behavior: 'smooth' });
}

// Computed map from signal-id → inline style object.  Using a computed instead
// of a plain function guarantees Vue tracks the collapse-state refs
// (collapsedInNormal / expandedInCompact) as reactive dependencies so every
// card style updates when any card is collapsed / expanded.
const cardStyleMap = computed<Map<string, Record<string, string>>>(() => {
  // Access collapse-state refs so Vue registers them as dependencies.
  const _cn = collapsedInNormal.value;
  const _ec = expandedInCompact.value;
  const result = new Map<string, Record<string, string>>();
  for (const card of customCards.value) {
    const collapsed =
      customDensity.value === 'compact'
        ? !_ec.has(card.signal.id)
        : _cn.has(card.signal.id);
    const width = card.colSpan * GRID_CELL_WIDTH.value + (card.colSpan - 1) * CARD_GAP.value;
    const height = cardVisualHeight(card);
    result.set(card.signal.id, {
      width: `${width}px`,
      height: `${height}px`,
      transform: `translate(${card.col * (GRID_CELL_WIDTH.value + CARD_GAP.value)}px, ${rowMetrics.value.offsets[card.row] ?? 0}px)`,
    });
  }
  return result;
});

function cardPlacement(signalId: string): SignalCardPlacement | undefined {
  return customCards.value.find(card => card.signal.id === signalId);
}

function startCardDrag(signalId: string, event: PointerEvent): void {
  pushHistory();
  const card = cardPlacement(signalId);
  if (!card) return;
  if (!selectedSignalIds.value.has(signalId)) {
    if (event.shiftKey || event.ctrlKey) {
      const next = new Set(selectedSignalIds.value);
      next.add(signalId);
      selectedSignalIds.value = next;
    } else {
      selectedSignalIds.value = new Set([signalId]);
    }
  }
  const groupIds = selectedSignalIds.value.size > 1 ? Array.from(selectedSignalIds.value) : [signalId];
  const group = groupIds
    .map(id => {
      const placement = cardPlacement(id);
      return placement ? { id, startCol: placement.col, startRow: placement.row } : null;
    })
    .filter((entry): entry is { id: string; startCol: number; startRow: number } => entry !== null);
  dragState.value = {
    signalId,
    startClientX: event.clientX,
    startClientY: event.clientY,
    startCol: card.col,
    startRow: card.row,
    group,
  };
  (event.currentTarget as HTMLElement).setPointerCapture(event.pointerId);
}

function dragCard(event: PointerEvent): void {
  const drag = dragState.value;
  if (!drag) return;
  const scale = Math.max(0.1, customZoom.value);
  const deltaCol = Math.round((event.clientX - drag.startClientX) / scale / (GRID_CELL_WIDTH.value + CARD_GAP.value));
  const deltaRow = Math.round((event.clientY - drag.startClientY) / scale / (GRID_CELL_HEIGHT.value + CARD_GAP.value));
  if (drag.group.length > 1) {
    const groupIds = new Set(drag.group.map(item => item.id));
    const next = { ...customCardPositions.value };
    for (const member of drag.group) {
      next[member.id] = {
        col: Math.max(0, member.startCol + deltaCol),
        row: Math.max(0, member.startRow + deltaRow),
      };
    }
    // collision-resolve only against non-group cards
    const occupied = new Set<string>();
    for (const card of customCards.value) {
      if (groupIds.has(card.signal.id)) continue;
      occupyCells({ col: card.col, row: card.row }, card.colSpan, card.rowSpan, occupied);
    }
    for (const member of drag.group) {
      const span = cardSpan(customSignals.value.find(s => s.id === member.id) ?? customSignals.value[0]);
      const want = next[member.id];
      if (!isFreeCell(want.col, want.row, occupied, span.colSpan, span.rowSpan)) {
        // fall back to original delta but allow overlap during drag; user can resolve on drop
      }
    }
    customCardPositions.value = next;
    return;
  }
  const target = nearestFreeCell(drag.signalId, drag.startCol + deltaCol, drag.startRow + deltaRow);
  customCardPositions.value = {
    ...customCardPositions.value,
    [drag.signalId]: target,
  };
}

function stopCardDrag(event: PointerEvent): void {
  if (dragState.value) {
    (event.currentTarget as HTMLElement).releasePointerCapture(event.pointerId);
  }
  dragState.value = null;
}

function nearestFreeCell(signalId: string, rawCol: number, rawRow: number): SignalPosition {
  const columns = Math.max(CANVAS_COLUMNS, rawCol + 12, customCards.value.reduce((max, card) => Math.max(max, card.col + card.colSpan + 6), 0));
  const targetCol = Math.max(0, rawCol);
  const targetRow = Math.max(0, rawRow);
  const current = customCards.value.find(card => card.signal.id === signalId);
  const colSpan = current?.colSpan ?? 1;
  const rowSpan = current?.rowSpan ?? 1;
  const occupied = new Set<string>();
  for (const card of customCards.value.filter(item => item.signal.id !== signalId)) {
    occupyCells({ col: card.col, row: card.row }, card.colSpan, card.rowSpan, occupied);
  }
  const drag = dragState.value;
  const originKey = drag?.signalId === signalId ? cellKey(drag.startCol, drag.startRow) : '';
  const targetMoved = drag ? targetCol !== drag.startCol || targetRow !== drag.startRow : false;
  if (isFreeCell(targetCol, targetRow, occupied, colSpan, rowSpan)) return { col: targetCol, row: targetRow };
  for (let radius = 1; radius < 20; radius += 1) {
    for (let row = Math.max(0, targetRow - radius); row <= targetRow + radius; row += 1) {
      for (let col = Math.max(0, targetCol - radius); col <= Math.min(columns - 1, targetCol + radius); col += 1) {
        const key = cellKey(col, row);
        if (targetMoved && key === originKey) continue;
        if (isFreeCell(col, row, occupied, colSpan, rowSpan)) return { col, row };
      }
    }
  }
  return { col: targetCol, row: targetRow };
}

function updateWorkspaceColumns(): void {
  workspaceColumns.value = CANVAS_COLUMNS;
}

function setCustomZoom(value: number): void {
  customZoom.value = Math.max(0.6, Math.min(1.5, value));
}

function handleWorkspaceWheel(event: WheelEvent): void {
  if (!event.ctrlKey) return;
  event.preventDefault();
  const direction = event.deltaY > 0 ? -1 : 1;
  setCustomZoom(customZoom.value + direction * 0.08);
}

function startWorkspacePan(event: PointerEvent): void {
  const target = customWorkspace.value;
  if (!target) return;
  const isPanGesture = event.button === 1 || (event.button === 0 && spacePressed.value);
  if (isPanGesture) {
    event.preventDefault();
    panState.value = {
      pointerId: event.pointerId,
      startClientX: event.clientX,
      startClientY: event.clientY,
      startScrollLeft: target.scrollLeft,
      startScrollTop: target.scrollTop,
    };
    target.setPointerCapture(event.pointerId);
    target.classList.add('panning');
    return;
  }
  if (event.button === 0) {
    // marquee select: only when click lands on workspace background, not on a card
    const targetEl = event.target as HTMLElement;
    if (targetEl && targetEl.closest('.signal-card')) return;
    event.preventDefault();
    const rect = target.getBoundingClientRect();
    marqueeState.value = {
      pointerId: event.pointerId,
      startX: event.clientX - rect.left + target.scrollLeft,
      startY: event.clientY - rect.top + target.scrollTop,
      curX: event.clientX - rect.left + target.scrollLeft,
      curY: event.clientY - rect.top + target.scrollTop,
      additive: event.shiftKey || event.ctrlKey,
    };
    target.setPointerCapture(event.pointerId);
    if (!marqueeState.value.additive) selectedSignalIds.value = new Set();
  }
}

function moveWorkspacePan(event: PointerEvent): void {
  const pan = panState.value;
  const target = customWorkspace.value;
  if (pan && target && event.pointerId === pan.pointerId) {
    target.scrollLeft = pan.startScrollLeft - (event.clientX - pan.startClientX);
    target.scrollTop = pan.startScrollTop - (event.clientY - pan.startClientY);
    return;
  }
  const marquee = marqueeState.value;
  if (marquee && target && event.pointerId === marquee.pointerId) {
    const rect = target.getBoundingClientRect();
    marqueeState.value = {
      ...marquee,
      curX: event.clientX - rect.left + target.scrollLeft,
      curY: event.clientY - rect.top + target.scrollTop,
    };
  }
}

function endWorkspacePan(event: PointerEvent): void {
  const pan = panState.value;
  const target = customWorkspace.value;
  if (pan && target && event.pointerId === pan.pointerId) {
    try { target.releasePointerCapture(event.pointerId); } catch { /* ignore */ }
    target.classList.remove('panning');
    panState.value = null;
    return;
  }
  const marquee = marqueeState.value;
  if (marquee && target && event.pointerId === marquee.pointerId) {
    try { target.releasePointerCapture(event.pointerId); } catch { /* ignore */ }
    finalizeMarqueeSelection();
    marqueeState.value = null;
  }
}

function blockWorkspaceAuxClick(event: MouseEvent): void {
  if (event.button === 1) event.preventDefault();
}

function resetCustomView(): void {
  customZoom.value = 1;
  customWorkspace.value?.scrollTo({ left: 0, top: 0, behavior: 'smooth' });
}

function commitZoomFromInput(): void {
  const parsed = Number.parseFloat(zoomInputDraft.value);
  if (!Number.isFinite(parsed)) {
    zoomInputDraft.value = String(Math.round(customZoom.value * 100));
    return;
  }
  setCustomZoom(parsed / 100);
}

function selectCardClick(signalId: string, event: MouseEvent): void {
  // 仅响应卡片头部空白点击；按钮自身有 stopPropagation 由 .icon-action / .drag-handle 处理。
  if (event.shiftKey || event.ctrlKey) {
    const next = new Set(selectedSignalIds.value);
    if (next.has(signalId)) next.delete(signalId); else next.add(signalId);
    selectedSignalIds.value = next;
  } else {
    selectedSignalIds.value = new Set([signalId]);
  }
}

function clearSelection(): void {
  if (selectedSignalIds.value.size === 0) return;
  selectedSignalIds.value = new Set();
}

function isSignalSelected(id: string): boolean {
  return selectedSignalIds.value.has(id);
}

function finalizeMarqueeSelection(): void {
  const m = marqueeState.value;
  if (!m) return;
  const minX = Math.min(m.startX, m.curX);
  const maxX = Math.max(m.startX, m.curX);
  const minY = Math.min(m.startY, m.curY);
  const maxY = Math.max(m.startY, m.curY);
  // ignore tiny accidental clicks
  if (maxX - minX < 4 && maxY - minY < 4) return;
  const next = new Set(m.additive ? selectedSignalIds.value : []);
  for (const card of customCards.value) {
    const x = card.col * (GRID_CELL_WIDTH.value + CARD_GAP.value);
    const y = rowMetrics.value.offsets[card.row] ?? 0;
    const w = card.colSpan * GRID_CELL_WIDTH.value + (card.colSpan - 1) * CARD_GAP.value;
    const h = cardVisualHeight(card);
    const intersects = x < maxX && x + w > minX && y < maxY && y + h > minY;
    if (intersects) next.add(card.signal.id);
  }
  selectedSignalIds.value = next;
}

const marqueeRect = computed(() => {
  const m = marqueeState.value;
  if (!m) return null;
  return {
    left: Math.min(m.startX, m.curX),
    top: Math.min(m.startY, m.curY),
    width: Math.abs(m.curX - m.startX),
    height: Math.abs(m.curY - m.startY),
  };
});

function moveSelectionBy(deltaCol: number, deltaRow: number): void {
  pushHistory();
  if (selectedSignalIds.value.size === 0) return;
  const next = { ...customCardPositions.value };
  for (const id of selectedSignalIds.value) {
    const placement = cardPlacement(id);
    if (!placement) continue;
    next[id] = {
      col: Math.max(0, placement.col + deltaCol),
      row: Math.max(0, placement.row + deltaRow),
    };
  }
  customCardPositions.value = next;
}

function deleteSelection(): void {
  pushHistory();
  if (selectedSignalIds.value.size === 0) return;
  const ids = selectedSignalIds.value;
  customSignals.value = customSignals.value.filter(s => !ids.has(s.id));
  selectedSignalIds.value = new Set();
}

function alignSelection(mode: 'left' | 'top' | 'distH' | 'distV'): void {
  pushHistory();
  const ids = Array.from(selectedSignalIds.value);
  if (ids.length < 2) return;
  const placements = ids
    .map(id => cardPlacement(id))
    .filter((p): p is SignalCardPlacement => p !== undefined);
  if (placements.length < 2) return;
  const next = { ...customCardPositions.value };
  if (mode === 'left') {
    const col = Math.min(...placements.map(p => p.col));
    for (const p of placements) next[p.signal.id] = { col, row: p.row };
  } else if (mode === 'top') {
    const row = Math.min(...placements.map(p => p.row));
    for (const p of placements) next[p.signal.id] = { col: p.col, row };
  } else if (mode === 'distH') {
    const sorted = [...placements].sort((a, b) => a.col - b.col);
    const first = sorted[0];
    const last = sorted[sorted.length - 1];
    if (sorted.length < 3) return;
    const totalSpan = last.col - first.col;
    const step = totalSpan / (sorted.length - 1);
    sorted.forEach((p, i) => {
      const col = Math.round(first.col + step * i);
      next[p.signal.id] = { col, row: p.row };
    });
  } else if (mode === 'distV') {
    const sorted = [...placements].sort((a, b) => a.row - b.row);
    const first = sorted[0];
    const last = sorted[sorted.length - 1];
    if (sorted.length < 3) return;
    const totalSpan = last.row - first.row;
    const step = totalSpan / (sorted.length - 1);
    sorted.forEach((p, i) => {
      const row = Math.round(first.row + step * i);
      next[p.signal.id] = { col: p.col, row };
    });
  }
  customCardPositions.value = next;
}

function focusSelection(): void {
  const target = customWorkspace.value;
  if (!target) return;
  const ids = Array.from(selectedSignalIds.value);
  const placements = (ids.length > 0 ? ids : customCards.value.map(c => c.signal.id))
    .map(id => cardPlacement(id))
    .filter((p): p is SignalCardPlacement => p !== undefined);
  if (placements.length === 0) return;
  const minCol = Math.min(...placements.map(p => p.col));
  const minRow = Math.min(...placements.map(p => p.row));
  const maxCol = Math.max(...placements.map(p => p.col + p.colSpan));
  const maxRow = Math.max(...placements.map(p => p.row + p.rowSpan));
  const cx = ((minCol + maxCol) / 2) * (GRID_CELL_WIDTH.value + CARD_GAP.value) * customZoom.value;
  const cy = ((minRow + maxRow) / 2) * (GRID_CELL_HEIGHT.value + CARD_GAP.value) * customZoom.value;
  target.scrollTo({
    left: Math.max(0, cx - target.clientWidth / 2),
    top: Math.max(0, cy - target.clientHeight / 2),
    behavior: 'smooth',
  });
}

function normalizeHotkey(raw: string): string {
  const value = (raw ?? '').trim().toUpperCase();
  if (!value) return '';
  if (/^F([1-9]|1[0-2])$/.test(value)) return value;
  if (/^[0-9]$/.test(value)) return value;
  if (/^[A-Z]$/.test(value)) return value;
  return '';
}

function eventHotkey(event: KeyboardEvent): string {
  if (/^F([1-9]|1[0-2])$/.test(event.key)) return event.key;
  if (/^[0-9]$/.test(event.key)) return event.key;
  if (/^[a-zA-Z]$/.test(event.key)) return event.key.toUpperCase();
  return '';
}

function handleGlobalKeyDown(event: KeyboardEvent): void {
  if (layoutMode.value !== 'custom') return;
  const targetEl = event.target as HTMLElement | null;
  const isFormElement = !!targetEl && (
    targetEl.tagName === 'INPUT' ||
    targetEl.tagName === 'TEXTAREA' ||
    targetEl.tagName === 'SELECT' ||
    targetEl.isContentEditable
  );
  if (event.code === 'Space' && !event.repeat && !isFormElement) {
    spacePressed.value = true;
    event.preventDefault();
    return;
  }
  if (isFormElement) return;
  if ((event.ctrlKey || event.metaKey) && !event.altKey) {
    const shortcut = event.key.toLowerCase();
    if (shortcut === 'z') {
      event.preventDefault();
      if (event.shiftKey) redo(); else undo();
      return;
    }
    if (shortcut === 'y') {
      event.preventDefault();
      redo();
      return;
    }
  }
  if (activeDialog.value) return;
  if (event.key === 'ArrowLeft' || event.key === 'ArrowRight' || event.key === 'ArrowUp' || event.key === 'ArrowDown') {
    if (selectedSignalIds.value.size === 0) return;
    event.preventDefault();
    const dx = event.key === 'ArrowLeft' ? -1 : event.key === 'ArrowRight' ? 1 : 0;
    const dy = event.key === 'ArrowUp' ? -1 : event.key === 'ArrowDown' ? 1 : 0;
    moveSelectionBy(dx, dy);
    return;
  }
  if (event.key === 'Delete' || event.key === 'Backspace') {
    if (selectedSignalIds.value.size === 0) return;
    event.preventDefault();
    deleteSelection();
    return;
  }
  if (event.key === 'Home') {
    event.preventDefault();
    customWorkspace.value?.scrollTo({ left: 0, top: 0, behavior: 'smooth' });
    return;
  }
  if (event.key.toLowerCase() === 'f') {
    event.preventDefault();
    focusSelection();
    return;
  }
  if (event.key.toLowerCase() === 'p') {
    event.preventDefault();
    tracePaused.value = !tracePaused.value;
    return;
  }
  if (event.key === 'Escape') {
    clearSelection();
    return;
  }
  // Hotkey routing
  const key = eventHotkey(event);
  if (!key) return;
  const matches = customSignals.value.filter(s => (s.hotkey ?? '') === key);
  if (matches.length === 0) return;
  event.preventDefault();
  for (const signal of matches) {
    if (signal.control === 'switch' || signal.control === 'indicator') {
      const on = signalOn(signal);
      setSignalValue(signal, on ? signal.offValue : signal.onValue);
    } else if (signal.control === 'momentary') {
      setSignalValue(signal, signal.onValue);
    } else if (signal.control === 'stepper' || signal.control === 'encoder' || signal.control === 'slider' || signal.control === 'number') {
      stepSignalValue(signal, 1);
    }
  }
}

function handleGlobalKeyUp(event: KeyboardEvent): void {
  if (event.code === 'Space') {
    spacePressed.value = false;
  }
  const targetEl = event.target as HTMLElement | null;
  const isFormElement = !!targetEl && (
    targetEl.tagName === 'INPUT' ||
    targetEl.tagName === 'TEXTAREA' ||
    targetEl.tagName === 'SELECT' ||
    targetEl.isContentEditable
  );
  if (isFormElement || activeDialog.value) return;
  const key = eventHotkey(event);
  if (!key) return;
  const matches = customSignals.value.filter(s => (s.hotkey ?? '') === key && s.control === 'momentary');
  for (const signal of matches) setSignalValue(signal, signal.offValue);
}

function visibleIoValues(values: number[], kind: IoKind): Array<{ index: number; value: number }> {
  const offset = Math.max(0, Math.min(Math.max(0, values.length - 1), Number(standardOffsets[kind]) || 0));
  const count = Number(standardCounts[kind]) || 8;
  return values.slice(offset, offset + count).map((value, localIndex) => ({ index: offset + localIndex, value: Number(value) }));
}

function selectStandardCount(kind: IoKind, event: Event): void {
  const input = event.target as HTMLSelectElement;
  standardCounts[kind] = parseValue(input.value);
}

function setStandardOffset(kind: IoKind, event: Event): void {
  const input = event.target as HTMLInputElement;
  const values = kind === 'do' ? ioDo.value : kind === 'di' ? ioDi.value : ioAd.value;
  standardOffsets[kind] = Math.max(0, Math.min(Math.max(0, values.length - 1), parseValue(input.value)));
}

function updateIoFromInput(kind: IoKind, index: number, event: Event): void {
  writeIoWithSource(kind, index, parseInputEvent(event), 'manual');
}

function resetVisibleIo(kind: IoKind): void {
  const values = kind === 'di' ? visibleDi.value : kind === 'ad' ? visibleAd.value : visibleDo.value;
  values.forEach(item => { writeIoWithSource(kind, item.index, 0, 'manual'); });
}

function parseInputEvent(event: Event): number {
  const input = event.target as HTMLInputElement;
  return parseValue(input.value);
}

function setAxisFromInput(kind: IoKind, channel: number, event: Event): void {
  writeIoWithSource(kind, channel, parseInputEvent(event), 'manual');
}

function setSignalFromInput(signal: CustomSignal, event: Event): void {
  setSignalValue(signal, parseInputEvent(event));
}

function setSignalValue(signal: CustomSignal, value: number): void {
  writeIoWithSource(signal.kind, signal.channel, value, 'manual');
  if (recording.value && !replaying.value) {
    recordedEvents.value.push({
      t: performance.now() - recordStartTime.value,
      kind: signal.kind,
      channel: signal.channel,
      value,
    });
  }
}

// ---- Recording / Playback ----
function startRecording(): void {
  if (replaying.value) return;
  recordedEvents.value = [];
  recordStartTime.value = performance.now();
  recording.value = true;
}

function stopRecording(): void {
  recording.value = false;
}

function clearRecording(): void {
  if (recording.value || replaying.value) return;
  recordedEvents.value = [];
}

function startReplay(): void {
  if (recording.value || replaying.value) return;
  if (recordedEvents.value.length === 0) return;
  replaying.value = true;
  replayCancelled = false;
  const events = recordedEvents.value.slice();
  const startedAt = performance.now();
  let index = 0;
  const tick = (): void => {
    if (replayCancelled) {
      replaying.value = false;
      replayHandle = null;
      return;
    }
    const elapsed = performance.now() - startedAt;
    while (index < events.length && events[index].t <= elapsed) {
      const ev = events[index++];
      writeIoWithSource(ev.kind, ev.channel, ev.value, 'replay');
    }
    if (index >= events.length) {
      replaying.value = false;
      replayHandle = null;
      return;
    }
    replayHandle = requestAnimationFrame(tick);
  };
  replayHandle = requestAnimationFrame(tick);
}

function stopReplay(): void {
  replayCancelled = true;
  if (replayHandle !== null) {
    cancelAnimationFrame(replayHandle);
    replayHandle = null;
  }
  replaying.value = false;
}

function exportRecordingCsv(): void {
  if (recordedEvents.value.length === 0) return;
  const header = 't_ms,kind,channel,value\n';
  const rows = recordedEvents.value.map(e => `${e.t.toFixed(1)},${e.kind},${e.channel},${e.value}`).join('\n');
  const blob = new Blob([header + rows + '\n'], { type: 'text/csv;charset=utf-8' });
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = `simulator-recording-${Date.now()}.csv`;
  document.body.appendChild(link);
  link.click();
  document.body.removeChild(link);
  URL.revokeObjectURL(url);
}

// ---- Diagnostic snapshot ----
function downloadDiagnostic(): void {
  const now = new Date();
  const snap = snapshot.value ?? {};
  const lines: string[] = [];
  lines.push('# Simulator 诊断快照');
  lines.push('');
  lines.push(`- 生成时间: ${now.toLocaleString()}`);
  lines.push(`- 实例: ${instanceTitle(selectedIndex.value)}`);
  lines.push(`- 传输: ${transportLabel(transport.value)} / 状态: ${status.value}`);
  lines.push(`- 预设: ${selectedPreset.value}`);
  lines.push(`- DI on: ${diOnCount.value} / AD changed: ${adChangedCount.value}`);
  lines.push('');
  const activeScene = scenes.value.find(s => s.id === activeSceneId.value);
  lines.push(`## 当前场景: ${activeScene?.name ?? '-'}`);
  lines.push(`- 信号数: ${customSignals.value.length}`);
  lines.push(`- 缩放: ${(customZoom.value * 100).toFixed(0)}%`);
  lines.push('');
  lines.push('## 自定义信号当前状态');
  lines.push('| 名称 | 通道 | 控件 | 当前值 | 快捷键 |');
  lines.push('| --- | --- | --- | --- | --- |');
  for (const s of customSignals.value) {
    lines.push(`| ${s.name} | ${s.kind.toUpperCase()}_${s.channel} | ${s.control} | ${currentIoValue(s.kind, s.channel)} | ${s.hotkey ?? ''} |`);
  }
  lines.push('');
  lines.push('## 标准 IO 摘要');
  lines.push(`- DO[${ioDo.value.length}]: ${ioDo.value.slice(0, 16).join(', ')}${ioDo.value.length > 16 ? ' …' : ''}`);
  lines.push(`- DI[${ioDi.value.length}]: ${ioDi.value.slice(0, 16).join(', ')}${ioDi.value.length > 16 ? ' …' : ''}`);
  lines.push(`- AD[${ioAd.value.length}]: ${ioAd.value.slice(0, 16).join(', ')}${ioAd.value.length > 16 ? ' …' : ''}`);
  lines.push('');
  if (recordedEvents.value.length > 0) {
    lines.push(`## 录制事件 (${recordedEvents.value.length})`);
    lines.push(`- 总时长: ${(recordedEvents.value[recordedEvents.value.length - 1].t / 1000).toFixed(2)}s`);
    lines.push('');
  }
  lines.push('## 快照原始 JSON');
  lines.push('```json');
  lines.push(JSON.stringify(snap, null, 2));
  lines.push('```');
  const blob = new Blob([lines.join('\n')], { type: 'text/markdown;charset=utf-8' });
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = `simulator-diagnostic-${Date.now()}.md`;
  document.body.appendChild(link);
  link.click();
  document.body.removeChild(link);
  URL.revokeObjectURL(url);
}

// ---- Template Library ----
const SIGNAL_TEMPLATES: SignalTemplate[] = [
  {
    id: 'estop',
    name: '急停按钮',
    desc: '单个常闭急停按钮 (DI)',
    signals: [
      { name: '急停', group: '安全', kind: 'di', channel: 0, control: 'switch', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, hotkey: 'F1', col: 0, row: 0 },
    ],
  },
  {
    id: 'start-stop',
    name: '启停双按钮',
    desc: '启动 + 停止 瞬时按钮',
    signals: [
      { name: '启动', group: '控制', kind: 'di', channel: 0, control: 'momentary', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, hotkey: 'F2', col: 0, row: 0 },
      { name: '停止', group: '控制', kind: 'di', channel: 1, control: 'momentary', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, hotkey: 'F3', col: 1, row: 0 },
    ],
  },
  {
    id: 'lamps-4',
    name: '4 路灯柱',
    desc: '4 个 DO 状态指示灯',
    signals: [
      { name: '灯 1', group: '指示', kind: 'do', channel: 0, control: 'indicator', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, col: 0, row: 0 },
      { name: '灯 2', group: '指示', kind: 'do', channel: 1, control: 'indicator', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, col: 1, row: 0 },
      { name: '灯 3', group: '指示', kind: 'do', channel: 2, control: 'indicator', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, col: 2, row: 0 },
      { name: '灯 4', group: '指示', kind: 'do', channel: 3, control: 'indicator', min: 0, max: 1, step: 1, onValue: 1, offValue: 0, col: 3, row: 0 },
    ],
  },
  {
    id: 'axis-4',
    name: '4 轴模拟量',
    desc: '4 个 AD 通道滑动条',
    signals: [
      { name: '轴 X', group: '运动', kind: 'ad', channel: 0, control: 'slider', min: -1000, max: 1000, step: 10, onValue: 1, offValue: 0, col: 0, row: 0 },
      { name: '轴 Y', group: '运动', kind: 'ad', channel: 1, control: 'slider', min: -1000, max: 1000, step: 10, onValue: 1, offValue: 0, col: 2, row: 0 },
      { name: '轴 Z', group: '运动', kind: 'ad', channel: 2, control: 'slider', min: -1000, max: 1000, step: 10, onValue: 1, offValue: 0, col: 0, row: 1 },
      { name: '轴 W', group: '运动', kind: 'ad', channel: 3, control: 'slider', min: -1000, max: 1000, step: 10, onValue: 1, offValue: 0, col: 2, row: 1 },
    ],
  },
  {
    id: 'encoder-pair',
    name: '双编码器',
    desc: '2 个旋转编码器盘',
    signals: [
      { name: '编码器 A', group: '编码器', kind: 'ad', channel: 0, control: 'encoder', min: 0, max: 360, step: 1, onValue: 1, offValue: 0, col: 0, row: 0 },
      { name: '编码器 B', group: '编码器', kind: 'ad', channel: 1, control: 'encoder', min: 0, max: 360, step: 1, onValue: 1, offValue: 0, col: 1, row: 0 },
    ],
  },
];

function applyTemplate(template: SignalTemplate): void {
  pushHistory();
  const used = buildUsedCellSet();
  const tplWidth = Math.max(...template.signals.map(s => s.col)) + 2;
  const tplHeight = Math.max(...template.signals.map(s => s.row)) + 2;
  const anchor = findFreeCellInViewport(used, tplWidth, tplHeight)
    ?? findFreeCell(used, tplWidth, tplHeight);
  const newSignals: CustomSignal[] = template.signals.map(t => ({
    id: createId(),
    name: t.name,
    group: t.group,
    kind: t.kind,
    channel: t.channel,
    control: t.control,
    min: t.min,
    max: t.max,
    step: t.step,
    onValue: t.onValue,
    offValue: t.offValue,
    hotkey: t.hotkey ?? '',
  }));
  const newPositions: Record<string, SignalPosition> = { ...customCardPositions.value };
  template.signals.forEach((t, i) => {
    newPositions[newSignals[i].id] = { col: anchor.col + t.col, row: anchor.row + t.row };
  });
  customSignals.value = [...customSignals.value, ...newSignals];
  customCardPositions.value = newPositions;
  selectedSignalIds.value = new Set(newSignals.map(s => s.id));
  activeDialog.value = null;
  if (newSignals[0]) requestAnimationFrame(() => scrollSignalIntoView(newSignals[0].id));
}

function stepSignalValue(signal: CustomSignal, direction: number): void {
  setSignalValue(signal, currentIoValue(signal.kind, signal.channel) + direction * signal.step);
}

function encoderRotation(signal: CustomSignal): number {
  const value = currentIoValue(signal.kind, signal.channel);
  const span = Math.max(1, signal.max - signal.min);
  return ((value - signal.min) / span) * 360;
}

function startEncoderDrag(signal: CustomSignal, event: PointerEvent): void {
  if (event.button !== 0) return;
  event.preventDefault();
  event.stopPropagation();
  const dial = event.currentTarget as HTMLElement;
  const rect = dial.getBoundingClientRect();
  const centerX = rect.left + rect.width / 2;
  const centerY = rect.top + rect.height / 2;
  encoderDrag.value = {
    signalId: signal.id,
    pointerId: event.pointerId,
    centerX,
    centerY,
    lastAngle: 0,
    accumulated: 0,
    startValue: 0,
  };
  dial.setPointerCapture(event.pointerId);
  applyEncoderAngle(signal, event.clientX, event.clientY);
}

function moveEncoderDrag(signal: CustomSignal, event: PointerEvent): void {
  const drag = encoderDrag.value;
  if (!drag || drag.signalId !== signal.id || drag.pointerId !== event.pointerId) return;
  applyEncoderAngle(signal, event.clientX, event.clientY);
}

function applyEncoderAngle(signal: CustomSignal, clientX: number, clientY: number): void {
  const drag = encoderDrag.value;
  if (!drag) return;
  // 以表盘十二点钟位置为 0°，顺时针增加，范围 [0, 360)
  const dx = clientX - drag.centerX;
  const dy = clientY - drag.centerY;
  let degrees = Math.atan2(dy, dx) * 180 / Math.PI + 90;
  if (degrees < 0) degrees += 360;
  if (degrees >= 360) degrees -= 360;
  const span = Math.max(1, signal.max - signal.min);
  const stepValue = signal.step || 1;
  const raw = signal.min + (degrees / 360) * span;
  let snapped = Math.round(raw / stepValue) * stepValue;
  if (snapped >= signal.max) snapped = signal.max - stepValue;
  if (snapped < signal.min) snapped = signal.min;
  if (snapped !== currentIoValue(signal.kind, signal.channel)) {
    setSignalValue(signal, snapped);
  }
}

function endEncoderDrag(event: PointerEvent): void {
  const drag = encoderDrag.value;
  if (!drag || drag.pointerId !== event.pointerId) return;
  try { (event.currentTarget as HTMLElement).releasePointerCapture(event.pointerId); } catch { /* ignore */ }
  encoderDrag.value = null;
}

function selectInstanceFromEvent(event: Event): void {
  const input = event.target as HTMLSelectElement;
  store.selectInstance(parseValue(input.value));
}

function signalPercent(signal: CustomSignal): number {
  const value = currentIoValue(signal.kind, signal.channel);
  const span = Math.max(1, signal.max - signal.min);
  return Math.max(0, Math.min(100, ((value - signal.min) / span) * 100));
}

function axisWidth(value: number): string {
  return `${Math.max(0, Math.min(100, Math.abs(value) / 10))}%`;
}

function normalizedAxis(value: number, min: number, max: number): number {
  const span = Math.max(1, max - min);
  return Math.max(0, Math.min(100, ((value - min) / span) * 100));
}

function addSignalFromDraft(): void {
  pushHistory();
  const editingId = editingSignalId.value;
  const payload = {
    name: signalDraft.name.trim() || channelLabel(signalDraft.kind, signalDraft.channel),
    group: signalDraft.group.trim() || '未分组',
    kind: signalDraft.kind,
    channel: Math.max(0, Number(signalDraft.channel) || 0),
    control: signalDraft.control,
    min: Number(signalDraft.min),
    max: Number(signalDraft.max),
    step: Math.max(1, Number(signalDraft.step) || 1),
    onValue: Number(signalDraft.onValue),
    offValue: Number(signalDraft.offValue),
    hotkey: normalizeHotkey(signalDraft.hotkey),
  };
  if (editingId) {
    customSignals.value = customSignals.value.map(item =>
      item.id === editingId ? { ...item, ...payload } : item
    );
  } else {
    const signal: CustomSignal = { id: createId(), ...payload };
    const span = cardSpan(signal);
    const used = buildUsedCellSet();
    const placement = findFreeCellInViewport(used, span.colSpan, span.rowSpan)
      ?? findFreeCell(used, span.colSpan, span.rowSpan);
    customCardPositions.value = { ...customCardPositions.value, [signal.id]: placement };
    customSignals.value = [...customSignals.value, signal];
    selectedSignalIds.value = new Set([signal.id]);
    requestAnimationFrame(() => scrollSignalIntoView(signal.id));
  }
  signalDraft.name = '';
  editingSignalId.value = null;
  activeDialog.value = null;
}

function openSignalEditor(signal: CustomSignal): void {
  editingSignalId.value = signal.id;
  signalDraft.name = signal.name;
  signalDraft.group = signal.group;
  signalDraft.kind = signal.kind;
  signalDraft.channel = signal.channel;
  signalDraft.control = signal.control;
  signalDraft.min = signal.min;
  signalDraft.max = signal.max;
  signalDraft.step = signal.step;
  signalDraft.onValue = signal.onValue;
  signalDraft.offValue = signal.offValue;
  signalDraft.hotkey = signal.hotkey ?? '';
  activeDialog.value = 'builder';
}

function openSignalCreator(): void {
  editingSignalId.value = null;
  Object.assign(signalDraft, createDefaultDraft());
  activeDialog.value = 'builder';
}

function removeSignal(id: string): void {
  pushHistory();
  customSignals.value = customSignals.value.filter(signal => signal.id !== id);
}

function clearCustomSignals(): void {
  pushHistory();
  customSignals.value = [];
  customCardPositions.value = {};
}

function resetCustomSignals(): void {
  pushHistory();
  const seed = defaultSeedScene();
  customSignals.value = seed.signals;
  customCardPositions.value = seed.positions;
}

async function readXmlFile(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  if (!file) return;
  xmlImportText.value = await file.text();
  importIODeviceXml();
  input.value = '';
}

function importIODeviceXml(): void {
  pushHistory();
  const text = xmlImportText.value.trim();
  if (!text) {
    importMessage.value = '请先粘贴或选择 IODevice.xml。';
    return;
  }
  const document = new DOMParser().parseFromString(text, 'application/xml');
  if (document.querySelector('parsererror')) {
    importMessage.value = 'XML 解析失败，请检查文件内容。';
    return;
  }
  const imported: CustomSignal[] = [];
  document.querySelectorAll('Device').forEach(device => {
    const deviceName = device.getAttribute('Name') || device.getAttribute('DllName') || 'IODevice';
    device.querySelectorAll(':scope > Action').forEach(action => {
      const label = action.getAttribute('Label') || action.getAttribute('Name') || 'Action';
      action.querySelectorAll('Key').forEach(key => {
        const channel = parseChannel(key.getAttribute('Name'), 'Button_');
        if (channel >= 0) imported.push(createImportedSignal(`${label}`, `${deviceName} / 输入动作`, 'di', channel, 'switch'));
      });
    });
    device.querySelectorAll(':scope > Axis').forEach(axis => {
      const label = axis.getAttribute('Label') || axis.getAttribute('Name') || 'Axis';
      axis.querySelectorAll('Key').forEach(key => {
        const channel = parseChannel(key.getAttribute('Name'), 'Axis_');
        if (channel >= 0) imported.push(createImportedSignal(`${label}`, `${deviceName} / 模拟量`, 'ad', channel, /encoder|编码器/i.test(label) ? 'encoder' : 'slider'));
      });
    });
    device.querySelectorAll(':scope > OAction').forEach(action => {
      const label = action.getAttribute('Label') || action.getAttribute('Name') || 'OAction';
      action.querySelectorAll('Key').forEach(key => {
        const channel = parseChannel(key.getAttribute('Name'), 'OAxis_');
        if (channel >= 0) imported.push(createImportedSignal(`${label}`, `${deviceName} / 输出动作`, 'do', channel, 'slider'));
      });
    });
  });
  const existingKeys = new Set(customSignals.value.map(signal => `${signal.kind}:${signal.channel}:${signal.name}`));
  const unique = imported.filter(signal => !existingKeys.has(`${signal.kind}:${signal.channel}:${signal.name}`));
  customSignals.value = [...customSignals.value, ...unique];
  importMessage.value = `已导入 ${unique.length} 个信号。`;
  if (unique.length > 0) activeDialog.value = null;
}

function createImportedSignal(name: string, group: string, kind: IoKind, channel: number, control: ControlKind): CustomSignal {
  return {
    id: createId(),
    name: name || channelLabel(kind, channel),
    group,
    kind,
    channel,
    control,
    min: kind === 'di' ? 0 : -1000,
    max: kind === 'di' ? 1 : 1000,
    step: kind === 'ad' ? 10 : 1,
    onValue: kind === 'di' ? 1 : 1000,
    offValue: 0,
  };
}

function parseChannel(name: string | null, prefix: string): number {
  if (!name?.startsWith(prefix)) return -1;
  const value = Number.parseInt(name.slice(prefix.length), 10);
  return Number.isFinite(value) ? value : -1;
}

// ---- Trace sampling & rule evaluation ----
function traceKey(kind: IoKind, channel: number): string {
  return `${kind}:${channel}`;
}

function sampleTraceFrame(): void {
  const now = performance.now();
  if (!tracePaused.value) {
    const tracedSignals = customSignals.value.filter(s => s.control === 'trace');
    if (tracedSignals.length > 0) {
      const buffers = traceHistory.value;
      let mutated = false;
      for (const signal of tracedSignals) {
        const key = traceKey(signal.kind, signal.channel);
        const value = currentIoValue(signal.kind, signal.channel);
        let buf = buffers[key];
        if (!buf) {
          buf = [];
          buffers[key] = buf;
          mutated = true;
        }
        buf.push({ t: now, v: value });
        const cutoff = now - TRACE_WINDOW_MS;
        while (buf.length > 0 && buf[0].t < cutoff) buf.shift();
        if (buf.length > TRACE_MAX_SAMPLES) buf.splice(0, buf.length - TRACE_MAX_SAMPLES);
      }
      if (mutated) traceHistory.value = { ...buffers };
      traceTick.value++;
    }
  }
  evaluateRules();
  if (blueprintEngine && !replaying.value) {
    blueprintEngine.pumpIoEvents({ di: ioDi.value as number[], do: ioDo.value as number[], ad: ioAd.value as number[] });
  }
  traceFrameHandle = window.setTimeout(sampleTraceFrame, 100);
}

function evaluateRules(): void {
  if (replaying.value) return;
  for (const rule of sceneRules.value) {
    if (!rule.enabled) continue;
    const v = currentIoValue(rule.sourceKind, rule.sourceChannel);
    const cond = ruleConditionMatches(rule.op, v, rule.threshold);
    const prev = lastRuleResult[rule.id];
    if (prev === cond) continue;
    lastRuleResult[rule.id] = cond;
    const target = ruleTargetValue(rule, cond);
    if (target !== null) {
      writeIoWithSource(rule.targetKind, rule.targetChannel, target, 'rule');
    }
  }
}

function tracePoints(signal: CustomSignal, width: number, height: number): string {
  const buf = traceHistory.value[traceKey(signal.kind, signal.channel)];
  if (!buf || buf.length === 0) return '';
  const now = performance.now();
  const span = Math.max(1, signal.max - signal.min);
  const points: string[] = [];
  for (const sample of buf) {
    const tx = ((sample.t - (now - TRACE_WINDOW_MS)) / TRACE_WINDOW_MS) * width;
    const ty = height - ((sample.v - signal.min) / span) * height;
    points.push(`${tx.toFixed(1)},${ty.toFixed(1)}`);
  }
  return points.join(' ');
}

function traceLatest(signal: CustomSignal): number {
  const buf = traceHistory.value[traceKey(signal.kind, signal.channel)];
  if (!buf || buf.length === 0) return currentIoValue(signal.kind, signal.channel);
  return buf[buf.length - 1].v;
}

// ---- Rules CRUD ----
function openRulesDialog(): void {
  Object.assign(ruleDraft, defaultRuleDraft());
  activeDialog.value = 'rules';
}

function defaultRuleDraft(): LinkageRule {
  return {
    id: '',
    enabled: true,
    sourceKind: 'di',
    sourceChannel: 0,
    op: '>=',
    threshold: 1,
    targetKind: 'do',
    targetChannel: 0,
    whenTrue: 1,
    whenFalse: 0,
  };
}

function addRuleFromDraft(): void {
  pushHistory();
  if (sceneRules.value.length >= 32) return;
  const rule: LinkageRule = { ...ruleDraft, id: createId() };
  sceneRules.value = [...sceneRules.value, rule];
  Object.assign(ruleDraft, defaultRuleDraft());
}

function removeRule(id: string): void {
  pushHistory();
  sceneRules.value = sceneRules.value.filter(r => r.id !== id);
  delete lastRuleResult[id];
}

function toggleRule(id: string): void {
  pushHistory();
  sceneRules.value = sceneRules.value.map(r => r.id === id ? { ...r, enabled: !r.enabled } : r);
}

function updateRuleFalseValue(event: Event): void {
  const v = (event.target as HTMLInputElement).value;
  ruleDraft.whenFalse = v === '' ? null : Number(v);
}

// ---- Blueprint ----
function openBlueprintDialog(): void {
  // Open the inline blueprint tab (no longer a modal).
  layoutMode.value = 'custom';
  customTab.value = 'blueprint';
}

function mountBlueprintCanvas(): void {
  const canvas = blueprintCanvasRef.value;
  if (!canvas) return;
  loadBlueprintModule().then(mod => {
    if (!blueprintCanvasRef.value) return; // canvas may have unmounted
    if (!blueprintEngine) {
      mod.setIoBridge({
        read: (kind, channel) => currentIoValue(kind, channel),
        write: (kind, channel, value) => { queueIoWrite(kind, channel, value, 'blueprint'); },
      });
      mod.setBlueprintLogSubscriber(entry => {
        blueprintLog.value = [...blueprintLog.value, entry].slice(-200);
      });
      blueprintEngine = mod.createBlueprintEngine(canvas);
    }
    blueprintEngine.resize();
    // Resolve seed sentinel if present, otherwise use saved JSON.
    const target = scenes.value.find(s => s.id === activeSceneId.value);
    let graphJson = pendingGraphLoad ?? target?.graph ?? null;
    // Force-seed the motion-platform example for users who upgraded from an
    // older build and therefore never had the MOTION_PLATFORM_SEED sentinel
    // persisted. We only seed when the scene has never been explicitly
    // populated (no nodes AND no "seeded once" flag), so that users who
    // intentionally cleared the blueprint don't get it resurrected.
    const isSeedSentinel = !!(graphJson && graphJson.__iosim_seed__ === 'motionPlatform');
    const hasNodes = !!(graphJson && Array.isArray(graphJson.nodes) && graphJson.nodes.length > 0);
    const sceneSeededFlag = !!(target && (target as any).seededExample);
    if (isSeedSentinel || (!hasNodes && !sceneSeededFlag)) {
      graphJson = mod.buildMotionPlatformExample();
      if (target) {
        target.graph = graphJson;
        (target as any).seededExample = true;
        schedulePersistScene();
      }
    }
    if (graphJson) {
      blueprintEngine.load(graphJson);
      pendingGraphLoad = null;
    }
    // Force a redraw — when the canvas was previously hidden (display:none) the
    // backing buffer is cleared; resize+setDirty makes LiteGraph repaint.
    try { (blueprintEngine.canvas as any).setDirty?.(true, true); } catch { /* ignore */ }
    // Focus the canvas so keyboard shortcuts (delete/backspace, copy/paste)
    // work without requiring a click first.
    try { canvas.focus({ preventScroll: true }); } catch { /* ignore */ }
  }).catch(err => console.error('blueprint module load failed', err));
}

watch(customTab, async tab => {
  if (tab === 'blueprint' && layoutMode.value === 'custom') {
    await nextTick();
    mountBlueprintCanvas();
  }
});

function loadDoorOpenExample(): void {
  loadBlueprintModule().then(mod => {
    if (!blueprintEngine) { mountBlueprintCanvas(); return; }
    blueprintEngine.load(mod.buildDoorOpenExample());
    closeAllToolbarMenus();
    schedulePersistScene();
  });
}

function loadMotionPlatformExample(): void {
  loadBlueprintModule().then(mod => {
    if (!blueprintEngine) { mountBlueprintCanvas(); return; }
    blueprintEngine.load(mod.buildMotionPlatformExample());
    const target = scenes.value.find(s => s.id === activeSceneId.value);
    if (target) (target as any).seededExample = true;
    closeAllToolbarMenus();
    schedulePersistScene();
  });
}

// 重建当前场景为完整动感平台仿真（信号 + 蓝图，协议 v1）。供菜单"重建场景"使用，
// 用户在任何时候都可以一键回到出厂默认状态。
function rebuildMotionPlatformScene(): void {
  loadBlueprintModule().then(mod => {
    const target = scenes.value.find(s => s.id === activeSceneId.value);
    if (!target) return;
    pushHistory();
    suppressSceneSave = true;
    const seed = defaultSeedScene();
    customSignals.value = seed.signals;
    customCardPositions.value = seed.positions;
    customZoom.value = 1;
    customScroll.value = { left: 0, top: 0 };
    sceneRules.value = [];
    target.name = '动感平台仿真 (协议 v1)';
    (target as any).seededExample = true;
    if (blueprintEngine) {
      blueprintEngine.load(mod.buildMotionPlatformExample());
    } else {
      target.graph = mod.buildMotionPlatformExample();
    }
    suppressSceneSave = false;
    closeAllToolbarMenus();
    schedulePersistScene();
  });
}

function blueprintFitView(): void {
  blueprintEngine?.fitView();
}

function toggleBlueprintLog(): void {
  blueprintLogVisible.value = !blueprintLogVisible.value;
}

function clearBlueprintLog(): void {
  blueprintLog.value = [];
}

function clearBlueprint(): void {
  if (!blueprintEngine) return;
  if (!window.confirm('清空当前蓝图？')) return;
  blueprintEngine.graph.clear();
  schedulePersistScene();
}

function schedulePersistScene(): void {
  if (sceneSaveTimer) clearTimeout(sceneSaveTimer);
  sceneSaveTimer = setTimeout(persistActiveScene, 400);
}

onMounted(() => {
  signalActivityClock = window.setInterval(() => {
    signalActivityTick.value = Date.now();
  }, 250);
  updateWorkspaceColumns();
  window.addEventListener('resize', updateWorkspaceColumns);
  window.addEventListener('keydown', handleGlobalKeyDown);
  window.addEventListener('keyup', handleGlobalKeyUp);
  window.addEventListener('pointerdown', handleToolbarOutsideClick, true);
  window.addEventListener('pointerdown', handleCardMenuOutside, true);
  window.addEventListener('keydown', handleCardMenuEsc);
  window.requestAnimationFrame(() => {
    const target = customWorkspace.value;
    if (target) {
      target.scrollLeft = customScroll.value.left;
      target.scrollTop = customScroll.value.top;
    }
    suppressSceneSave = false;
  });
  store.start().catch(error => {
    console.error(error);
  });
  sampleTraceFrame();
});

onBeforeUnmount(() => {
  if (signalActivityClock !== null) {
    window.clearInterval(signalActivityClock);
    signalActivityClock = null;
  }
  window.removeEventListener('resize', updateWorkspaceColumns);
  window.removeEventListener('keydown', handleGlobalKeyDown);
  window.removeEventListener('keyup', handleGlobalKeyUp);
  window.removeEventListener('pointerdown', handleToolbarOutsideClick, true);
  window.removeEventListener('pointerdown', handleCardMenuOutside, true);
  window.removeEventListener('keydown', handleCardMenuEsc);
  if (traceFrameHandle !== null) {
    clearTimeout(traceFrameHandle);
    traceFrameHandle = null;
  }
  if (blueprintEngine) {
    blueprintEngine.dispose();
    blueprintEngine = null;
  }
  if (sceneSaveTimer) {
    clearTimeout(sceneSaveTimer);
    persistActiveScene();
  }
});
</script>

<template>
  <div class="app-shell">
    <main class="workbench">
      <header class="topbar">
        <div class="layout-switch" aria-label="布局切换">
          <button :class="{ active: layoutMode === 'custom' }" @click="layoutMode = 'custom'">自定义</button>
          <button :class="{ active: layoutMode === 'standard' }" @click="layoutMode = 'standard'">标准 IO</button>
          <button :class="{ active: layoutMode === 'motion' }" @click="layoutMode = 'motion'">动感平台</button>
          <button :class="{ active: layoutMode === 'array' }" @click="layoutMode = 'array'">阵列输出</button>
        </div>
        <div v-if="layoutMode === 'custom'" class="topbar-tabs" role="tablist" aria-label="信号/蓝图切换">
          <button class="topbar-tab" :class="{ active: customTab === 'signals' }" @click="customTab = 'signals'" role="tab" :aria-selected="customTab === 'signals'">信号</button>
          <button class="topbar-tab" :class="{ active: customTab === 'blueprint' }" @click="customTab = 'blueprint'" role="tab" :aria-selected="customTab === 'blueprint'">蓝图</button>
        </div>
        <div class="topbar-fill"></div>
        <div class="topbar-status">
          <label class="instance-picker">
            <span class="instance-picker-label">实例</span>
            <select :value="selectedIndex" @change="selectInstanceFromEvent">
              <option v-for="item in instances" :key="item.device_index" :value="item.device_index">
                {{ instanceTitle(item.device_index) }} · {{ instancePreset(item.device_index) }} · #{{ item.device_index }}
              </option>
            </select>
          </label>
          <span class="badge success" :title="`传输: ${transportLabel(transport)}`">{{ transportLabel(transport) }}</span>
          <span v-if="isRemoteAccess" class="badge warn" title="当前通过局域网访问：调试服务无鉴权，请仅在受控网络中使用">非本机访问 · 无鉴权</span>
          <span class="status-pill" :title="status">{{ status }}</span>
          <button class="secondary-action" @click="store.refreshInstances">刷新</button>
        </div>
      </header>

      <ArrayOutputView v-if="layoutMode === 'array'" :snapshot="snapshot" />
      <section v-else-if="layoutMode === 'custom'" class="custom-layout">
        <section class="io-panel custom-workspace-panel">
          <!-- Unified toolbar: scene controls (left) + contextual actions (right). -->
          <div class="scene-bar" aria-label="场景与操作">
            <label class="scene-label">场景</label>
            <select v-if="sceneRenameId !== activeSceneId" :value="activeSceneId" @change="selectSceneFromEvent" class="scene-select">
              <option v-for="scene in visibleScenes" :key="scene.id" :value="scene.id">{{ scene.name }} · {{ sceneScopeLabel(scene) }}</option>
            </select>
            <input v-else v-model="sceneRenameValue" class="scene-rename" type="text" @keydown.enter="commitSceneRename" @keydown.escape="sceneRenameId = null" @blur="commitSceneRename" />
            <button class="mini-action" title="新建场景" @click="createScene">+</button>
            <button class="mini-action" title="复制当前场景" @click="duplicateScene">复制</button>
            <button class="mini-action" title="重命名当前场景" @click="startRenameScene">改名</button>
            <label class="scene-scope" title="场景可见范围：共享 / 仅当前预设 / 仅当前实例">
              <span>范围</span>
              <select :value="activeSceneScopeKind" @change="selectSceneScopeFromEvent">
                <option value="shared">共享</option>
                <option value="preset">当前预设</option>
                <option value="instance">当前实例</option>
              </select>
            </label>
            <span class="scene-divider">·</span>
            <button class="mini-action" :disabled="!canUndo" title="撤销 (Ctrl+Z)" @click="undo">↶</button>
            <button class="mini-action" :disabled="!canRedo" title="重做 (Ctrl+Y)" @click="redo">↷</button>
            <!-- 高级调试：规则 / 录制回放 / 导入导出 / 诊断收进单一入口，主工具栏只保留高频操作。 -->
            <div class="toolbar-menu">
              <button class="mini-action" :class="{ active: sceneMoreMenuOpen }" title="高级调试：规则 / 录制 / 导入导出 / 诊断" @click="toggleSceneMoreMenu">高级 ▾</button>
              <ul v-if="sceneMoreMenuOpen" class="toolbar-dropdown" role="menu">
                <li role="menuitem"><button :class="{ active: sceneRules.length > 0 }" @click="closeAllToolbarMenus(); openRulesDialog()">联动规则<span v-if="sceneRules.length" class="rule-count">{{ sceneRules.length }}</span></button></li>
                <li role="menuitem"><button :class="{ active: recording }" :disabled="replaying" @click="recording ? stopRecording() : startRecording()">{{ recording ? '停止录制' : '开始录制信号事件' }}</button></li>
                <li role="menuitem"><button :class="{ active: replaying }" :disabled="recording || recordedEvents.length === 0" @click="replaying ? stopReplay() : startReplay()">{{ replaying ? '停止回放' : '回放最近一次录制' }}</button></li>
                <li role="menuitem"><button :disabled="recordedEvents.length === 0 || recording || replaying" @click="closeAllToolbarMenus(); exportRecordingCsv()">导出录制 CSV</button></li>
                <li class="dropdown-sep"></li>
                <li role="menuitem"><button @click="closeAllToolbarMenus(); activeDialog = 'templates'">模板库</button></li>
                <li role="menuitem"><button @click="closeAllToolbarMenus(); exportActiveScene()">导出场景 JSON</button></li>
                <li role="menuitem"><label class="dropdown-file-label">导入场景 JSON<input type="file" accept="application/json,.json" @change="closeAllToolbarMenus(); importSceneFromFile($event)" /></label></li>
                <li class="dropdown-sep"></li>
                <li role="menuitem"><button :disabled="recordedEvents.length === 0 || recording || replaying" @click="closeAllToolbarMenus(); clearRecording()">清空录制</button></li>
                <li role="menuitem"><button @click="closeAllToolbarMenus(); downloadDiagnostic()">导出诊断快照</button></li>
                <li class="dropdown-sep"></li>
                <li role="menuitem"><button :disabled="scenes.length <= 1" @click="closeAllToolbarMenus(); deleteCurrentScene()">删除当前场景</button></li>
              </ul>
            </div>
            <span v-if="selectedSignalIds.size > 0" class="scene-divider">·</span>
            <span class="selection-info" v-if="selectedSignalIds.size > 0">已选 {{ selectedSignalIds.size }}</span>
            <button class="mini-action" v-if="selectedSignalIds.size >= 2" title="左对齐" @click="alignSelection('left')">左</button>
            <button class="mini-action" v-if="selectedSignalIds.size >= 2" title="顶对齐" @click="alignSelection('top')">顶</button>
            <button class="mini-action" v-if="selectedSignalIds.size >= 3" title="水平等距分布" @click="alignSelection('distH')">≡H</button>
            <button class="mini-action" v-if="selectedSignalIds.size >= 3" title="垂直等距分布" @click="alignSelection('distV')">≡V</button>
            <span class="toolbar-spacer"></span>
            <!-- Right-aligned contextual actions -->
            <template v-if="customTab === 'signals'">
              <span class="badge subtle">{{ customSignals.length }} 信号</span>
              <button class="mini-action" :class="{ active: customDensity === 'compact' }" :title="customDensity === 'compact' ? '切换到设计模式 (大卡片)' : '切换到调试模式 (紧凑卡片，看到更多内容)'" @click="toggleCustomDensity">{{ customDensity === 'compact' ? '紧凑 ✓' : '紧凑' }}</button>
              <div class="zoom-strip" aria-label="画布缩放">
                <button @click="setCustomZoom(customZoom - 0.15)">−</button>
                <input class="zoom-input" type="text" inputmode="numeric" v-model="zoomInputDraft" @keydown.enter="commitZoomFromInput" @blur="commitZoomFromInput" />
                <span class="zoom-suffix">%</span>
                <button @click="setCustomZoom(customZoom + 0.15)">+</button>
                <button @click="resetCustomView">1:1</button>
              </div>
              <button class="secondary-action" @click="activeDialog = 'import'">导入编排</button>
              <button class="primary-action" @click="openSignalCreator">添加信号</button>
            </template>
            <template v-else>
              <div class="toolbar-menu">
                <button class="secondary-action" :class="{ active: blueprintExamplesMenuOpen }" @click="toggleBlueprintExamplesMenu" title="载入示例图">示例 ▾</button>
                <ul v-if="blueprintExamplesMenuOpen" class="toolbar-dropdown" role="menu">
                  <li role="menuitem"><button @click="rebuildMotionPlatformScene">重建场景: 动感平台 (信号+蓝图)</button></li>
                  <li class="dropdown-sep"></li>
                  <li role="menuitem"><button @click="loadMotionPlatformExample">仅蓝图: 动感平台 (协议 v1)</button></li>
                  <li role="menuitem"><button @click="loadDoorOpenExample">仅蓝图: 门-打开</button></li>
                </ul>
              </div>
              <button class="secondary-action" @click="blueprintFitView" title="居中显示所有节点">适配视图</button>
              <button class="secondary-action" :class="{ active: blueprintLogVisible }" @click="toggleBlueprintLog" title="切换运行日志面板">日志<span v-if="blueprintLog.length" class="badge-pill">{{ blueprintLog.length }}</span></button>
              <button class="secondary-action danger-action" @click="clearBlueprint" title="清空当前蓝图">清空</button>
              <button class="primary-action" @click="schedulePersistScene" title="保存到当前场景">保存</button>
            </template>
          </div>
          <div ref="customWorkspace" v-show="customTab === 'signals'" class="custom-workspace" :class="[`density-${customDensity}`, { 'space-pan': spacePressed }]" @wheel="handleWorkspaceWheel" @pointerdown="startWorkspacePan" @pointermove="moveWorkspacePan" @pointerup="endWorkspacePan" @pointercancel="endWorkspacePan" @auxclick="blockWorkspaceAuxClick" @scroll.passive="handleWorkspaceScroll">
            <div class="snap-canvas" :style="customCanvasStyle">
              <div v-for="zone in signalZones" :key="`zone-${zone.group}`" class="signal-zone" :style="zoneStyle(zone)" :title="`${zone.group} · ${zone.count} 个信号`">
                <span class="signal-zone-label">{{ zone.group }} · {{ zone.count }}</span>
              </div>
              <article v-for="card in customCards" :key="card.signal.id" class="signal-card" :class="[card.signal.control, `io-${card.signal.kind}`, { dragging: dragState?.signalId === card.signal.id, selected: isSignalSelected(card.signal.id), collapsed: cardCollapsed(card.signal.id), changed: signalRecentlyChanged(card.signal) }]" :style="cardStyleMap.get(card.signal.id)" :title="signalActivityTitle(card.signal)" @click.stop="selectCardClick(card.signal.id, $event)" @contextmenu="openCardMenu(card.signal, $event)">
                <div class="signal-head">
                  <button class="drag-handle" title="拖拽并吸附到网格" @pointerdown.stop="startCardDrag(card.signal.id, $event)" @pointermove="dragCard" @pointerup="stopCardDrag" @pointercancel="stopCardDrag">⋮⋮</button>
                  <span v-if="signalSource(card.signal.kind, card.signal.channel)" class="source-badge" title="最近有写入操作"></span>
                  <span v-if="signalRecentlyChanged(card.signal)" class="change-badge" :title="signalDeltaText(card.signal)">{{ signalDeltaText(card.signal) }}</span>
                  <div class="signal-head-title" title="右键卡片可展开、折叠、编辑或删除">
                    <span v-if="card.signal.group" class="zone-inline" :title="`分区: ${card.signal.group}`">{{ card.signal.group }}</span>
                    <div class="signal-name-row">
                      <strong>{{ signalTitle(card.signal) }}</strong><span v-if="signalMeta(card.signal)" class="signal-meta">{{ signalMeta(card.signal) }}</span>
                    </div>
                    <!-- 折叠态在标题栏右侧直接展示当前状态 -->
                    <button v-if="cardCollapsed(card.signal.id) && (card.signal.control === 'switch' || card.signal.control === 'momentary')" class="state-mini" :class="{ on: signalOn(card.signal) }" :title="`点击切换 (当前: ${signalStateText(card.signal)})`" @click.stop="setSignalValue(card.signal, signalOn(card.signal) ? card.signal.offValue : card.signal.onValue)">{{ signalStateText(card.signal) }}</button>
                    <span v-else-if="cardCollapsed(card.signal.id)" class="state-mini value-mini" :title="`当前值 (右键卡片展开)`">{{ signalStateText(card.signal) }}</span>
                  </div>
                </div>
                <span v-if="card.signal.hotkey && !cardCollapsed(card.signal.id)" class="hotkey-badge">{{ card.signal.hotkey }}</span>

                <template v-if="!cardCollapsed(card.signal.id)">
                <button v-if="card.signal.control === 'switch'" class="control-switch" :class="{ on: signalOn(card.signal) }" @click="setSignalValue(card.signal, signalOn(card.signal) ? card.signal.offValue : card.signal.onValue)">
                  <i></i><span>{{ binaryLabel(currentIoValue(card.signal.kind, card.signal.channel)) }}</span>
                </button>

                <button v-else-if="card.signal.control === 'momentary'" class="momentary-button" @pointerdown="beginIoAction(card.signal.kind, card.signal.channel); setSignalValue(card.signal, card.signal.onValue)" @pointerup="setSignalValue(card.signal, card.signal.offValue); endIoAction(card.signal.kind, card.signal.channel)" @pointerleave="setSignalValue(card.signal, card.signal.offValue); endIoAction(card.signal.kind, card.signal.channel)">
                  按住
                </button>

                <div v-else-if="card.signal.control === 'slider'" class="slider-control">
                  <input type="range" :min="card.signal.min" :max="card.signal.max" :step="card.signal.step" :value="currentIoValue(card.signal.kind, card.signal.channel)" @input="setSignalFromInput(card.signal, $event)" />
                  <output>{{ signalValueText(card.signal) }}</output>
                </div>

                <input v-else-if="card.signal.control === 'number'" class="wide-number" type="number" :min="card.signal.min" :max="card.signal.max" :step="card.signal.step" :value="signalValueText(card.signal)" @change="setSignalFromInput(card.signal, $event)" />

                <div v-else-if="card.signal.control === 'stepper'" class="inline-stepper signal-stepper">
                  <button @click="stepSignalValue(card.signal, -1)">−</button>
                  <input type="number" :value="signalValueText(card.signal)" @change="setSignalFromInput(card.signal, $event)" />
                  <button @click="stepSignalValue(card.signal, 1)">+</button>
                </div>

                <div v-else-if="card.signal.control === 'encoder'" class="encoder-control">
                  <button @click="stepSignalValue(card.signal, -1)">−</button>
                  <div class="encoder-dial" :class="{ dragging: encoderDrag?.signalId === card.signal.id }" :style="{ '--encoder-angle': `${encoderRotation(card.signal)}deg` }" @pointerdown="startEncoderDrag(card.signal, $event)" @pointermove="moveEncoderDrag(card.signal, $event)" @pointerup="endEncoderDrag" @pointercancel="endEncoderDrag"><i></i><strong>{{ signalValueText(card.signal) }}</strong></div>
                  <button @click="stepSignalValue(card.signal, 1)">+</button>
                </div>

                <div v-else-if="card.signal.control === 'gauge'" class="gauge-control" :style="{ '--gauge': `${signalPercent(card.signal)}%` }">
                  <div><strong>{{ signalValueText(card.signal) }}</strong><span>{{ Math.round(signalPercent(card.signal)) }}%</span></div>
                </div>

                <div v-else-if="card.signal.control === 'trace'" class="trace-control" :data-tick="traceTick">
                  <svg viewBox="0 0 300 120" preserveAspectRatio="none">
                    <polyline :points="tracePoints(card.signal, 300, 120)" />
                  </svg>
                  <div class="trace-overlay">
                    <span class="trace-value">{{ traceLatest(card.signal) }}</span>
                    <span class="trace-range">{{ card.signal.min }} ~ {{ card.signal.max }}</span>
                    <span v-if="tracePaused" class="trace-paused">PAUSED</span>
                  </div>
                </div>

                <div v-else class="indicator-control" :class="{ on: currentIoValue(card.signal.kind, card.signal.channel) !== 0 }">
                  <i></i><strong>{{ signalValueText(card.signal) }}</strong>
                </div>
                </template>
              </article>
              <div v-if="marqueeRect" class="marquee-rect" :style="{ left: marqueeRect.left + 'px', top: marqueeRect.top + 'px', width: marqueeRect.width + 'px', height: marqueeRect.height + 'px' }"></div>
            </div>
          </div>
          <div v-show="customTab === 'signals' && minimapEnabled && customCards.length > 0" class="minimap" @pointerdown="startMinimapDrag" @pointermove="dragMinimap" @pointerup="endMinimapDrag" @pointercancel="endMinimapDrag" @click.prevent>
            <svg :viewBox="`0 0 ${minimapData.contentW} ${minimapData.contentH}`" preserveAspectRatio="xMidYMid meet">
              <rect v-for="card in minimapData.cards" :key="card.id" :x="card.x" :y="card.y" :width="card.w" :height="card.h" :class="{ selected: card.selected }" />
              <rect v-if="minimapViewport" class="viewport" :x="minimapViewport.x" :y="minimapViewport.y" :width="minimapViewport.w" :height="minimapViewport.h" />
            </svg>
          </div>
          <div v-show="customTab === 'blueprint'" class="blueprint-inline-wrap">
            <p class="blueprint-hint">右键空白处添加节点（搜索 <code>iosim/</code>）。事件节点（红）由实时 IO 边沿触发，动作节点（绿）通过白色 exec 引脚串联，纯节点（紫）即取即用。键盘快捷键：Del 删除 / Ctrl+C/V 复制粘贴 / Space 拖拽。</p>
            <div class="blueprint-canvas-wrap">
              <canvas ref="blueprintCanvasRef" tabindex="0" aria-label="蓝图编辑画布"></canvas>
              <aside v-show="blueprintLogVisible" class="blueprint-log-panel" aria-label="蓝图运行日志">
                <header><strong>运行日志</strong><div class="log-actions"><button class="mini-action" @click="clearBlueprintLog">清空</button><button class="mini-action" @click="toggleBlueprintLog">×</button></div></header>
                <ol class="log-list">
                  <li v-if="blueprintLog.length === 0" class="log-empty">尚无日志。Print 节点触发后会显示在此处。</li>
                  <li v-for="(entry, idx) in blueprintLog.slice().reverse()" :key="entry.t + ':' + idx" class="log-item">
                    <time>{{ new Date(entry.t).toLocaleTimeString() }}</time>
                    <span class="log-tag">{{ entry.node || 'Print' }}</span>
                    <span class="log-msg">{{ typeof entry.msg === 'object' ? JSON.stringify(entry.msg) : String(entry.msg ?? '') }}</span>
                  </li>
                </ol>
              </aside>
            </div>
          </div>
        </section>
      </section>

      <section v-else-if="layoutMode === 'standard'" class="standard-layout">
        <section class="metric-strip">
          <article v-for="item in standardMetrics" :key="item.label" class="metric-card"><span>{{ item.label }}</span><strong>{{ item.value }}</strong></article>
        </section>
        <section class="io-standard-scroll">
          <article class="io-standard-section" :class="{ collapsed: !standardExpanded.di }">
            <div class="standard-section-header">
              <button class="collapse-title" @click="standardExpanded.di = !standardExpanded.di"><span>{{ standardExpanded.di ? '▾' : '▸' }}</span><h3>DI 输入</h3></button>
              <div class="standard-section-tools"><label>数量<select :value="standardCounts.di" @change="selectStandardCount('di', $event)"><option v-for="count in IO_COUNT_OPTIONS" :key="`di-count-${count}`" :value="count">{{ count }} 通道</option></select></label><label>偏移<input :value="standardOffsets.di" type="number" min="0" @change="setStandardOffset('di', $event)" /></label><b>{{ diOnCount }} 激活</b><button class="mini-action" @click="resetVisibleIo('di')">当前清零</button></div>
            </div>
            <div v-if="standardExpanded.di" class="io-wrap button-wrap"><button v-for="item in visibleDi" :key="`di-${item.index}`" class="io-button" :class="{ active: item.value !== 0 }" @click="manualSetIo('di', item.index, item.value === 0 ? 1 : 0)">{{ channelLabel('di', item.index) }}</button></div>
          </article>
          <article class="io-standard-section" :class="{ collapsed: !standardExpanded.ad }">
            <div class="standard-section-header">
              <button class="collapse-title" @click="standardExpanded.ad = !standardExpanded.ad"><span>{{ standardExpanded.ad ? '▾' : '▸' }}</span><h3>AD 输入</h3></button>
              <div class="standard-section-tools"><label>数量<select :value="standardCounts.ad" @change="selectStandardCount('ad', $event)"><option v-for="count in IO_COUNT_OPTIONS" :key="`ad-count-${count}`" :value="count">{{ count }} 通道</option></select></label><label>偏移<input :value="standardOffsets.ad" type="number" min="0" @change="setStandardOffset('ad', $event)" /></label><b>{{ adChangedCount }} 变化</b><button class="mini-action" @click="resetVisibleIo('ad')">当前清零</button></div>
            </div>
            <div v-if="standardExpanded.ad" class="standard-ad-list"><label v-for="item in visibleAd" :key="`ad-${item.index}`" class="ad-row"><span>{{ channelLabel('ad', item.index) }}</span><input type="range" min="-1000" max="1000" step="10" :value="item.value" @input="updateIoFromInput('ad', item.index, $event)" /><input type="number" :value="item.value" @change="updateIoFromInput('ad', item.index, $event)" /></label></div>
          </article>
          <article class="io-standard-section" :class="{ collapsed: !standardExpanded.do }">
            <div class="standard-section-header">
              <button class="collapse-title" @click="standardExpanded.do = !standardExpanded.do"><span>{{ standardExpanded.do ? '▾' : '▸' }}</span><h3>DO 输出</h3></button>
              <div class="standard-section-tools"><label>数量<select :value="standardCounts.do" @change="selectStandardCount('do', $event)"><option v-for="count in IO_COUNT_OPTIONS" :key="`do-count-${count}`" :value="count">{{ count }} 通道</option></select></label><label>偏移<input :value="standardOffsets.do" type="number" min="0" @change="setStandardOffset('do', $event)" /></label><b>{{ ioDoOnCount }} 开启</b><button class="mini-action" @click="resetVisibleIo('do')">当前全关</button></div>
            </div>
            <div v-if="standardExpanded.do" class="io-wrap button-wrap"><button v-for="item in visibleDo" :key="`do-${item.index}`" class="io-button" :class="{ active: item.value !== 0 }" @click="manualSetIo('do', item.index, item.value === 0 ? 1 : 0)">{{ channelLabel('do', item.index) }}</button></div>
          </article>
        </section>
      </section>

      <section v-else class="motion-layout">
        <section class="motion-state-strip">
          <span v-for="badge in motionStateBadges" :key="badge.label" class="motion-state-badge" :class="badge.tone">{{ badge.label }}</span>
          <!-- 视图侧重：三维与数据的关注重心随时可切，也可直接拖中间的分隔条 -->
          <div class="motion-view-controls">
            <span class="motion-split-readout" :title="`三维视图占 ${motionSplit}%；拖动中间分隔条可自由调整，双击恢复并重`">三维 {{ motionSplit }}%</span>
            <div class="layout-switch" role="group" aria-label="动感平台视图侧重">
              <button type="button" :class="{ active: motionFocus === 'view' }" title="放大三维视图，专注机构动作" @click="setMotionFocus('view')">三维优先</button>
              <button type="button" :class="{ active: motionFocus === 'balanced' }" title="三维视图与数据面板各占一半" @click="setMotionFocus('balanced')">并重</button>
              <button type="button" :class="{ active: motionFocus === 'data' }" title="放大数据面板，专注状态与通道数据" @click="setMotionFocus('data')">数据优先</button>
            </div>
          </div>
        </section>
        <div ref="motionSplitEl" class="motion-split" :class="{ dragging: motionSplitDragging }" :style="{ '--motion-split': motionSplit + '%' }">
          <section class="motion-pane motion-pane-view">
            <article class="io-panel platform-panel"><MotionPlatformView :io="snapshot?.io ?? null" :motion="snapshot?.motion ?? null" :capabilities="capabilities" /></article>
          </section>
          <div
            class="motion-divider"
            role="separator"
            aria-orientation="vertical"
            aria-label="调整三维视图与数据面板的宽度"
            :aria-valuenow="motionSplit"
            :aria-valuemin="18"
            :aria-valuemax="82"
            tabindex="0"
            title="拖动调整宽度 · 双击恢复并重 · ←/→ 微调"
            @pointerdown="startMotionSplitDrag"
            @pointermove="moveMotionSplitDrag"
            @pointerup="endMotionSplitDrag"
            @pointercancel="endMotionSplitDrag"
            @dblclick="setMotionSplit(52)"
            @keydown="onMotionSplitKeydown"
          ></div>
          <section class="motion-pane motion-pane-data">
            <section class="motion-grid">
          <article class="io-panel axis-panel"><div class="panel-title-row"><div><span class="eyebrow">DO[0..7]</span><h3>核心姿态输出约定</h3></div></div><div class="motion-channel-list"><label v-for="axis in motionAxes" :key="axis.name" class="motion-channel"><span>{{ axis.label }} <b>{{ protocolLabel('do', axis.channel) }} / {{ channelLabel('do', axis.channel) }} · {{ axis.name }} · {{ axis.unit }}</b></span><input type="range" :min="axis.min" :max="axis.max" :step="axis.step" :value="axis.value" @input="manualSetIo('do', axis.channel, parseInputEvent($event))" /><strong>{{ axis.value }}</strong></label></div></article>
          <article class="io-panel effects-panel"><div class="panel-title-row"><div><span class="eyebrow">DO[8..22]</span><h3>控制与特效输出约定</h3></div><span class="badge warm">{{ effectsText }}</span></div><div class="motion-channel-list compact"><label v-for="control in motionSliderControls" :key="control.name" class="motion-channel"><span>{{ control.label }} <b>{{ protocolLabel('do', control.channel) }} / {{ channelLabel('do', control.channel) }}</b></span><input type="range" :min="control.min" :max="control.max" :step="control.step" :value="control.value" @input="manualSetIo('do', control.channel, parseInputEvent($event))" /><strong>{{ control.value }}</strong></label><div class="motion-switch-grid"><button v-for="item in motionOutputSwitches" :key="item.name" class="state-switch" :class="{ on: item.value !== 0 }" @click="manualSetIo('do', item.channel, item.value === 0 ? 1 : 0)"><span>{{ item.label }}</span><b>{{ channelLabel('do', item.channel) }}</b><strong>{{ binaryLabel(item.value) }}</strong></button></div></div></article>
          <article class="io-panel data-panel"><div class="panel-title-row"><div><span class="eyebrow">机构动作</span><h3>机构动作命令</h3></div></div><div class="motion-switch-grid"><button v-for="item in mechanismCommandButtons" :key="item.command" class="state-switch" @click="store.sendCommand(item.command)"><span>{{ item.label }}</span><b>{{ item.command }}</b><strong>{{ item.note }}</strong></button></div></article>
          <article class="io-panel data-panel"><div class="panel-title-row"><div><span class="eyebrow">安全注入</span><h3>安全状态注入</h3></div></div><div class="motion-switch-grid"><button v-for="item in safetyCommandButtons" :key="item.command" class="state-switch" @click="store.sendCommand(item.command)"><span>{{ item.label }}</span><b>{{ item.command }}</b><strong>{{ item.note }}</strong></button></div></article>
          <article class="io-panel data-panel"><div class="panel-title-row"><div><span class="eyebrow">DI[0..15]</span><h3>基本 DI 信号约定</h3></div></div><div class="motion-switch-grid feedback-switches"><div v-for="item in motionFeedback" :key="item.name" class="state-switch readonly" :class="{ on: item.value !== 0 }"><span>{{ item.label }}</span><b>{{ channelLabel('di', item.channel) }}</b><strong>{{ binaryLabel(item.value) }}</strong></div></div></article>
          <article class="io-panel data-panel"><div class="panel-title-row"><div><span class="eyebrow">DI[32..46]</span><h3>机构状态 DI 约定</h3></div></div><div class="motion-switch-grid feedback-switches"><div v-for="item in motionMechanismFeedback" :key="item.name" class="state-switch readonly" :class="{ on: item.value !== 0 }"><span>{{ item.label }}</span><b>{{ channelLabel('di', item.channel) }}</b><strong>{{ binaryLabel(item.value) }}</strong></div></div></article>
          <article class="io-panel data-panel"><div class="panel-title-row"><div><span class="eyebrow">AD 反馈</span><h3>过程量反馈约定</h3></div></div><div class="feedback-list"><div v-for="item in motionAnalogFeedback" :key="item.name" class="feedback-row wide"><span>{{ item.label }}</span><b>{{ channelLabel('ad', item.channel) }} · {{ item.name }} · {{ item.unit }}</b><strong>{{ item.value }}</strong></div></div><details><summary>当前快照</summary><pre>{{ dataJson }}</pre></details><details><summary>能力描述</summary><pre>{{ capabilitiesJson }}</pre></details></article>
            </section>
          </section>
        </div>
      </section>
    </main>

    <div v-if="activeDialog" class="modal-backdrop" @click.self="activeDialog = null">
      <article v-if="activeDialog === 'builder'" class="modal-panel builder-panel">
        <div class="panel-title-row"><div><span class="eyebrow">{{ editingSignalId ? '编辑' : '新建' }}</span><h3>{{ editingSignalId ? '编辑信号' : '添加信号' }}</h3></div><button class="icon-action" @click="activeDialog = null">×</button></div>
        <label>名称<input v-model="signalDraft.name" type="text" /></label>
        <label>分组<input v-model="signalDraft.group" type="text" /></label>
        <div class="builder-row">
          <label>类型<select v-model="signalDraft.kind"><option value="do">DO / OAxis</option><option value="di">DI / Button</option><option value="ad">AD / Axis</option></select></label>
          <label>通道<input v-model.number="signalDraft.channel" type="number" min="0" /></label>
        </div>
        <label>控件<select v-model="signalDraft.control"><option value="switch">开关</option><option value="momentary">按住触发</option><option value="slider">滑动条</option><option value="number">输入框</option><option value="stepper">步进器</option><option value="encoder">编码器</option><option value="indicator">指示灯</option><option value="gauge">仪表</option><option value="trace">曲线</option></select></label>
        <div class="builder-row">
          <label>最小<input v-model.number="signalDraft.min" type="number" /></label>
          <label>最大<input v-model.number="signalDraft.max" type="number" /></label>
          <label>步长<input v-model.number="signalDraft.step" type="number" min="1" /></label>
        </div>
        <div class="builder-row">
          <label>开值<input v-model.number="signalDraft.onValue" type="number" /></label>
          <label>关值<input v-model.number="signalDraft.offValue" type="number" /></label>
          <label>快捷键<input v-model="signalDraft.hotkey" type="text" maxlength="3" placeholder="F1 / 0~9 / A~Z" /></label>
        </div>
        <button class="primary-action" @click="addSignalFromDraft">{{ editingSignalId ? '保存修改' : '添加到控制台' }}</button>
      </article>

      <article v-else-if="activeDialog === 'templates'" class="modal-panel template-panel">
        <div class="panel-title-row"><div><span class="eyebrow">模板</span><h3>模板库</h3></div><button class="icon-action" @click="activeDialog = null">×</button></div>
        <p class="import-message">点击模板将信号追加到当前场景；通道与命名可在卡片菜单内进一步调整。</p>
        <div class="template-grid">
          <button v-for="tpl in SIGNAL_TEMPLATES" :key="tpl.id" class="template-card" @click="applyTemplate(tpl)">
            <strong>{{ tpl.name }}</strong>
            <span>{{ tpl.desc }}</span>
            <em>{{ tpl.signals.length }} 信号</em>
          </button>
        </div>
      </article>

      <article v-else-if="activeDialog === 'rules'" class="modal-panel rules-panel">
        <div class="panel-title-row"><div><span class="eyebrow">联动</span><h3>联动规则 ({{ sceneRules.length }} / 32)</h3></div><button class="icon-action" @click="activeDialog = null">×</button></div>
        <p class="import-message">规则在前端实时评估：当源通道值满足条件时，将目标通道置为「真值」，否则置为「假值」。设置假值为 — 表示仅在条件成立时触发。</p>
        <div class="rule-builder">
          <label>源 <select v-model="ruleDraft.sourceKind"><option value="di">DI</option><option value="ad">AD</option><option value="do">DO</option></select></label>
          <label>通道 <input type="number" min="0" v-model.number="ruleDraft.sourceChannel" /></label>
          <label>条件 <select v-model="ruleDraft.op"><option value=">=">≥</option><option value="<=">≤</option><option value="==">=</option><option value="!=">≠</option></select></label>
          <label>阈值 <input type="number" v-model.number="ruleDraft.threshold" /></label>
          <label>目标 <select v-model="ruleDraft.targetKind"><option value="di">DI</option><option value="ad">AD</option><option value="do">DO</option></select></label>
          <label>通道 <input type="number" min="0" v-model.number="ruleDraft.targetChannel" /></label>
          <label>真值 <input type="number" v-model.number="ruleDraft.whenTrue" /></label>
          <label>假值 <input type="number" :value="ruleDraft.whenFalse ?? ''" placeholder="—" @input="updateRuleFalseValue($event)" /></label>
          <button class="primary-action" :disabled="sceneRules.length >= 32" @click="addRuleFromDraft">+ 添加规则</button>
        </div>
        <div class="rules-list">
          <div v-if="sceneRules.length === 0" class="rules-empty">尚无规则。</div>
          <div v-for="rule in sceneRules" :key="rule.id" class="rule-row" :class="{ disabled: !rule.enabled }">
            <input type="checkbox" :checked="rule.enabled" @change="toggleRule(rule.id)" />
            <span class="rule-text">
              {{ rule.sourceKind.toUpperCase() }}_{{ rule.sourceChannel }}
              <em>{{ rule.op }}</em>
              {{ rule.threshold }}
              →
              {{ rule.targetKind.toUpperCase() }}_{{ rule.targetChannel }}
              =
              <strong>{{ rule.whenTrue }}</strong>
              <span v-if="rule.whenFalse !== null" class="rule-else">/ 否则 <strong>{{ rule.whenFalse }}</strong></span>
            </span>
            <button class="icon-action" title="删除规则" @click="removeRule(rule.id)">×</button>
          </div>
        </div>
      </article>

      <article v-else class="modal-panel import-panel">
        <div class="panel-title-row"><div><span class="eyebrow">IODevice.xml</span><h3>从编排导入</h3></div><button class="icon-action" @click="activeDialog = null">×</button></div>
        <input type="file" accept=".xml,text/xml" @change="readXmlFile" />
        <textarea v-model="xmlImportText" placeholder="粘贴 IODevice.xml 内容，自动提取 Action / Axis / OAction 下的 Button_、Axis_、OAxis_ 信号。"></textarea>
        <div class="action-row"><button class="primary-action" @click="importIODeviceXml">导入信号</button><button class="secondary-action" @click="clearCustomSignals">清空</button><button class="secondary-action" @click="resetCustomSignals">重置示例</button></div>
        <p class="import-message">{{ importMessage || '导入结果会保存为本机自定义控制台。' }}</p>
      </article>
    </div>
    <!-- 卡片右键/⋯菜单：聚合编辑/折叠/删除等操作，节省卡片标题栏空间。 -->
    <div v-if="cardMenu" class="card-context-menu" :style="{ left: cardMenu.x + 'px', top: cardMenu.y + 'px' }" role="menu">
      <button role="menuitem" @click="onCardMenuToggle">{{ cardCollapsed(cardMenu.signal.id) ? '展开卡片' : '折叠卡片' }}</button>
      <button role="menuitem" @click="onCardMenuEdit">编辑信号…</button>
      <div class="menu-sep"></div>
      <button role="menuitem" class="danger" @click="onCardMenuDelete">删除信号</button>
    </div>
  </div>
</template>
