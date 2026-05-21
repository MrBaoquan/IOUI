// LiteGraph-based blueprint engine for the Simulator.
// Registers IO-aware event/action/pure nodes and provides a tick adapter that
// drives events from the live IO snapshot into the graph.

import 'litegraph.js/css/litegraph.css';
import { LiteGraph, LGraph, LGraphCanvas } from 'litegraph.js';

export type IoKind = 'di' | 'do' | 'ad';

export interface IoBridge {
  /** Read the current value of an IO channel. */
  read(kind: IoKind, channel: number): number;
  /** Write a value to an IO channel. */
  write(kind: IoKind, channel: number, value: number): void;
}

let bridge: IoBridge | null = null;

export function setIoBridge(b: IoBridge): void {
  bridge = b;
}

function readIo(kind: IoKind, channel: number): number {
  return bridge ? bridge.read(kind, channel) : 0;
}

function writeIo(kind: IoKind, channel: number, value: number): void {
  if (bridge) bridge.write(kind, channel, value);
}

const KIND_OPTIONS = ['di', 'do', 'ad'];

// ---------------------------------------------------------------------------
// Print log buffer (B9) — Print nodes append here; a subscriber (e.g. the UI)
// can drain and render them in a dedicated log panel instead of just console.
// ---------------------------------------------------------------------------
export interface BlueprintLogEntry {
  t: number; // ms since epoch
  msg: any;
  node?: string;
}
const logBuffer: BlueprintLogEntry[] = [];
let logSubscriber: ((entry: BlueprintLogEntry) => void) | null = null;
export function setBlueprintLogSubscriber(fn: ((entry: BlueprintLogEntry) => void) | null): void {
  logSubscriber = fn;
}
export function getBlueprintLogBuffer(): readonly BlueprintLogEntry[] {
  return logBuffer;
}
export function clearBlueprintLogBuffer(): void {
  logBuffer.length = 0;
}
function emitLog(entry: BlueprintLogEntry): void {
  logBuffer.push(entry);
  // Cap buffer to last 500 entries to avoid unbounded growth.
  if (logBuffer.length > 500) logBuffer.splice(0, logBuffer.length - 500);
  try { logSubscriber?.(entry); } catch { /* ignore subscriber errors */ }
}

// ---------------------------------------------------------------------------
// Trigger flash (C13) — track the last triggered timestamp per node id so the
// UI can paint a brief highlight on event/action nodes.
// ---------------------------------------------------------------------------
const triggerFlashByNode = new Map<number, number>();
export function getNodeFlashTimestamp(nodeId: number): number | undefined {
  return triggerFlashByNode.get(nodeId);
}
function recordFlash(node: any): void {
  if (node && typeof node.id === 'number') {
    triggerFlashByNode.set(node.id, performance.now());
  }
}

// ---------------------------------------------------------------------------
// Widget ↔ property sync — LiteGraph stores widget values in `widgets_values`
// independently from `properties`. When a graph is built programmatically by
// passing custom props (e.g. buildMotionPlatformExample) we must mirror those
// values into the matching widget so the canvas displays real channel/value
// numbers. This same routine also heals legacy graphs whose widget values fell
// out of sync (everything showing channel=0, value=1).
// ---------------------------------------------------------------------------
const WIDGET_NAME_ALIAS: Record<string, string> = {
  srcChannel: 'srcCh', dstChannel: 'dstCh',
  tau: 'tau(ms)', ratePerSec: 'rate/s',
};
export function syncWidgetsFromProperties(n: any): void {
  if (!n || !Array.isArray(n.widgets) || !n.properties) return;
  for (const key of Object.keys(n.properties)) {
    const wname = WIDGET_NAME_ALIAS[key] || key;
    const w = n.widgets.find((wi: any) => wi && wi.name === wname);
    if (w) w.value = n.properties[key];
  }
}

// ---------------------------------------------------------------------------
// Event nodes (red header). They have only EVENT outputs; we trigger them
// externally from the IO snapshot delta.
// ---------------------------------------------------------------------------

function defineEventNode(typeName: string, title: string, defaultEdge: 'rising' | 'falling' | 'any', kind: IoKind): void {
  function NodeCtor(this: any) {
    this.addOutput('exec', LiteGraph.EVENT);
    this.addOutput('value', 'number');
    // kind is locked via the registered type (e.g. iosim/OnDIChanged) so the
    // graph stays unambiguous; only channel/edge/threshold are user-editable.
    this.properties = { kind, channel: 0, edge: defaultEdge, threshold: 1 };
    this.addWidget('number', 'channel', 0, (v: number) => { this.properties.channel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 10 });
    this.addWidget('combo', 'edge', defaultEdge, (v: string) => { this.properties.edge = v; }, { values: ['rising', 'falling', 'any'] });
    if (kind === 'ad') {
      this.addWidget('number', 'threshold', 1, (v: number) => { this.properties.threshold = v; });
    }
    this.color = '#d04a6a';
    this.bgcolor = '#22141c';
  }
  NodeCtor.title = title;
  NodeCtor.desc = `事件: ${title}`;
  LiteGraph.registerNodeType(typeName, NodeCtor as any);
}

defineEventNode('iosim/OnDIChanged', 'On DI Changed', 'rising', 'di');
defineEventNode('iosim/OnDOChanged', 'On DO Changed', 'rising', 'do');
defineEventNode('iosim/OnADCrossing', 'On AD Crossing', 'rising', 'ad');

// OnTick — fires every blueprint step. Output: dtMs (frame delta in ms).
{
  function TickNode(this: any) {
    this.addOutput('exec', LiteGraph.EVENT);
    this.addOutput('dtMs', 'number');
    this._lastTickAt = 0;
    this.color = '#d04a6a';
    this.bgcolor = '#22141c';
  }
  TickNode.title = 'On Tick';
  TickNode.desc = '每帧触发，dtMs 为帧间差值';
  LiteGraph.registerNodeType('iosim/OnTick', TickNode as any);
}

// ---------------------------------------------------------------------------
// Action nodes (set IO).
// ---------------------------------------------------------------------------
{
  function SetIONode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('value', 'number');
    this.addOutput('exec', LiteGraph.EVENT);
    this.properties = { kind: 'do' as IoKind, channel: 0, value: 1 };
    this.addWidget('combo', 'kind', 'do', (v: string) => { this.properties.kind = v; }, { values: KIND_OPTIONS });
    this.addWidget('number', 'channel', 0, (v: number) => { this.properties.channel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 10 });
    this.addWidget('number', 'value', 1, (v: number) => { this.properties.value = v; });
    this.color = '#2bb389';
    this.bgcolor = '#102a23';
    this.onAction = function () {
      const inputValue = this.getInputData(1);
      const v = inputValue === undefined || inputValue === null ? this.properties.value : Number(inputValue);
      writeIo(this.properties.kind, Math.max(0, Math.floor(this.properties.channel)), v);
      this.triggerSlot(0);
    };
  }
  SetIONode.title = 'Set IO';
  SetIONode.desc = '写入 IO 通道';
  LiteGraph.registerNodeType('iosim/SetIO', SetIONode as any);
}

// Specialized Set nodes (kind locked) — keeps the graph more readable than a
// single combo-driven SetIO and avoids accidental kind mistakes.
function defineSpecializedSetNode(typeName: string, title: string, kind: IoKind, defaultValue: number, valueStep: number, color: string, bg: string): void {
  function NodeCtor(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('value', 'number');
    this.addOutput('exec', LiteGraph.EVENT);
    this.properties = { channel: 0, value: defaultValue };
    this.addWidget('number', 'channel', 0, (v: number) => { this.properties.channel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 10 });
    this.addWidget('number', 'value', defaultValue, (v: number) => { this.properties.value = v; }, { step: valueStep });
    this.color = color;
    this.bgcolor = bg;
    this.onAction = function () {
      const inputValue = this.getInputData(1);
      const v = inputValue === undefined || inputValue === null ? this.properties.value : Number(inputValue);
      writeIo(kind, Math.max(0, Math.floor(this.properties.channel)), v);
      this.triggerSlot(0);
    };
  }
  NodeCtor.title = title;
  NodeCtor.desc = `写入 ${kind.toUpperCase()} 通道`;
  LiteGraph.registerNodeType(typeName, NodeCtor as any);
}

{
  defineSpecializedSetNode('iosim/SetDI', 'Set DI', 'di', 1, 1, '#2bb389', '#102a23');
  defineSpecializedSetNode('iosim/SetDO', 'Set DO', 'do', 1, 1, '#2bb389', '#102a23');
  defineSpecializedSetNode('iosim/SetAD', 'Set AD', 'ad', 0, 10, '#2bb389', '#102a23');
}

// GetIO (pure read, polls every step).
{
  function GetIONode(this: any) {
    this.addOutput('value', 'number');
    this.properties = { kind: 'di' as IoKind, channel: 0 };
    this.addWidget('combo', 'kind', 'di', (v: string) => { this.properties.kind = v; }, { values: KIND_OPTIONS });
    this.addWidget('number', 'channel', 0, (v: number) => { this.properties.channel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 10 });
    this.color = '#2bb389';
    this.bgcolor = '#102a23';
    this.onExecute = function () {
      this.setOutputData(0, readIo(this.properties.kind, Math.max(0, Math.floor(this.properties.channel))));
    };
  }
  GetIONode.title = 'Get IO';
  GetIONode.desc = '读取 IO 通道';
  LiteGraph.registerNodeType('iosim/GetIO', GetIONode as any);
}

// ---------------------------------------------------------------------------
// Flow nodes
// ---------------------------------------------------------------------------

// Delay — waits N ms, then triggers.
{
  function DelayNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('ms', 'number');
    this.addOutput('exec', LiteGraph.EVENT);
    this.properties = { ms: 200 };
    this.addWidget('number', 'ms', 200, (v: number) => { this.properties.ms = Math.max(0, v); }, { step: 100, precision: 0 });
    this.color = '#3aa3d4';
    this.bgcolor = '#0f2230';
    this.onAction = function () {
      const ms = Number(this.getInputData(1) ?? this.properties.ms);
      const node = this;
      setTimeout(() => { node.triggerSlot(0); }, Math.max(0, ms));
    };
  }
  DelayNode.title = 'Delay';
  DelayNode.desc = '延时触发';
  LiteGraph.registerNodeType('iosim/Delay', DelayNode as any);
}

// Pulse — triggers immediately, then triggers a second exec output after ms.
{
  function PulseNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addOutput('on', LiteGraph.EVENT);
    this.addOutput('off', LiteGraph.EVENT);
    this.properties = { ms: 500 };
    this.addWidget('number', 'ms', 500, (v: number) => { this.properties.ms = Math.max(0, v); }, { step: 100, precision: 0 });
    this.color = '#3aa3d4';
    this.bgcolor = '#0f2230';
    this.onAction = function () {
      this.triggerSlot(0);
      const node = this;
      setTimeout(() => { node.triggerSlot(1); }, Math.max(0, this.properties.ms));
    };
  }
  PulseNode.title = 'Pulse';
  PulseNode.desc = '脉冲：立即触发 on，ms 后触发 off';
  LiteGraph.registerNodeType('iosim/Pulse', PulseNode as any);
}

// Ramp — linearly drives an IO channel from `from` to `to` over `ms` ms.
// `to` may be supplied via input pin (overrides the property when connected).
{
  function RampNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('to', 'number');
    this.addOutput('completed', LiteGraph.EVENT);
    this.addOutput('value', 'number');
    this.properties = { kind: 'ad' as IoKind, channel: 0, from: 0, to: 100, ms: 1000 };
    this.addWidget('combo', 'kind', 'ad', (v: string) => { this.properties.kind = v; }, { values: KIND_OPTIONS });
    this.addWidget('number', 'channel', 0, (v: number) => { this.properties.channel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 10 });
    this.addWidget('number', 'from', 0, (v: number) => { this.properties.from = v; });
    this.addWidget('number', 'to', 100, (v: number) => { this.properties.to = v; });
    this.addWidget('number', 'ms', 1000, (v: number) => { this.properties.ms = Math.max(1, v); }, { step: 100, precision: 0 });
    this.color = '#3aa3d4';
    this.bgcolor = '#0f2230';
    this._rampHandle = null as null | { startedAt: number; cancel: number };
    this.onAction = function () {
      const node = this;
      if (node._rampHandle) {
        clearInterval(node._rampHandle.cancel);
      }
      const startedAt = performance.now();
      const fromV = Number(node.properties.from);
      const toIn = node.getInputData(1);
      const toV = (toIn === null || toIn === undefined || Number.isNaN(Number(toIn))) ? Number(node.properties.to) : Number(toIn);
      const ms = Math.max(1, Number(node.properties.ms));
      const kind = node.properties.kind;
      const channel = Math.max(0, Math.floor(node.properties.channel));
      const span = toV - fromV;
      writeIo(kind, channel, fromV);
      const cancel = window.setInterval(() => {
        const elapsed = performance.now() - startedAt;
        const t = Math.min(1, elapsed / ms);
        const v = fromV + span * t;
        writeIo(kind, channel, v);
        node.setOutputData(1, v);
        if (t >= 1) {
          clearInterval(cancel);
          node._rampHandle = null;
          recordFlash(node);
          node.triggerSlot(0);
        }
      }, 50) as unknown as number;
      node._rampHandle = { startedAt, cancel };
      recordFlash(node);
    };
  }
  RampNode.title = 'Ramp';
  RampNode.desc = '在 ms 内将 IO 从 from 平滑插值到 to（to 可由输入引脚覆盖）';
  LiteGraph.registerNodeType('iosim/Ramp', RampNode as any);
}

// FollowAxis — pure tick node that drives a feedback channel toward a command
// channel using either first-order lag or rate-limited tracking. Designed to
// model 6-DOF feedback realistically without an explicit Ramp action.
{
  function FollowAxisNode(this: any) {
    this.properties = { srcKind: 'ad' as IoKind, srcChannel: 0, dstKind: 'ad' as IoKind, dstChannel: 10, mode: 'lag', tau: 200, ratePerSec: 30 };
    this.addWidget('combo', 'srcKind', 'ad', (v: string) => { this.properties.srcKind = v; }, { values: KIND_OPTIONS });
    this.addWidget('number', 'srcCh', 0, (v: number) => { this.properties.srcChannel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 1 });
    this.addWidget('combo', 'dstKind', 'ad', (v: string) => { this.properties.dstKind = v; }, { values: KIND_OPTIONS });
    this.addWidget('number', 'dstCh', 10, (v: number) => { this.properties.dstChannel = Math.max(0, Math.floor(v)); }, { precision: 0, step: 1 });
    this.addWidget('combo', 'mode', 'lag', (v: string) => { this.properties.mode = v; }, { values: ['lag', 'rate'] });
    this.addWidget('number', 'tau(ms)', 200, (v: number) => { this.properties.tau = Math.max(1, v); }, { step: 50, precision: 0 });
    this.addWidget('number', 'rate/s', 30, (v: number) => { this.properties.ratePerSec = Math.max(0.0001, v); });
    this._followLastTime = 0;
    this.color = '#3aa3d4';
    this.bgcolor = '#0f2230';
    this.onExecute = function () {
      const now = performance.now();
      const dtMs = this._followLastTime ? Math.min(500, now - this._followLastTime) : 0;
      this._followLastTime = now;
      if (!dtMs) return;
      const target = readIo(this.properties.srcKind, this.properties.srcChannel);
      const current = readIo(this.properties.dstKind, this.properties.dstChannel);
      let next: number;
      if (this.properties.mode === 'rate') {
        const maxStep = Number(this.properties.ratePerSec) * (dtMs / 1000);
        const delta = target - current;
        next = Math.abs(delta) <= maxStep ? target : current + Math.sign(delta) * maxStep;
      } else {
        // First-order lag: y += (1 - exp(-dt/tau)) * (target - y)
        const tau = Math.max(1, Number(this.properties.tau));
        const alpha = 1 - Math.exp(-dtMs / tau);
        next = current + alpha * (target - current);
      }
      writeIo(this.properties.dstKind, this.properties.dstChannel, next);
    };
  }
  FollowAxisNode.title = 'Follow Axis';
  FollowAxisNode.desc = '让反馈通道按一阶滞后/速率限幅跟随指令通道';
  LiteGraph.registerNodeType('iosim/FollowAxis', FollowAxisNode as any);
}

// Branch — splits exec on bool condition.
{
  function BranchNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('cond', 'boolean,number');
    this.addOutput('true', LiteGraph.EVENT);
    this.addOutput('false', LiteGraph.EVENT);
    this.color = '#e09a3a';
    this.bgcolor = '#2a1d10';
    this.onAction = function () {
      const c = this.getInputData(1);
      this.triggerSlot(c ? 0 : 1);
    };
  }
  BranchNode.title = 'Branch';
  LiteGraph.registerNodeType('iosim/Branch', BranchNode as any);
}

// Sequence — fires N exec outputs in order.
{
  function SequenceNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addOutput('1', LiteGraph.EVENT);
    this.addOutput('2', LiteGraph.EVENT);
    this.addOutput('3', LiteGraph.EVENT);
    this.color = '#e09a3a';
    this.bgcolor = '#2a1d10';
    this.onAction = function () {
      this.triggerSlot(0);
      this.triggerSlot(1);
      this.triggerSlot(2);
    };
  }
  SequenceNode.title = 'Sequence';
  LiteGraph.registerNodeType('iosim/Sequence', SequenceNode as any);
}

// Compare — pure compare to bool.
{
  function CompareNode(this: any) {
    this.addInput('a', 'number');
    this.addInput('b', 'number');
    this.addOutput('result', 'boolean');
    this.properties = { op: '>=' };
    this.addWidget('combo', 'op', '>=', (v: string) => { this.properties.op = v; }, { values: ['>=', '<=', '==', '!=', '>', '<'] });
    this.color = '#3f1f5f';
    this.bgcolor = '#1a0c2c';
    this.onExecute = function () {
      const a = Number(this.getInputData(0) ?? 0);
      const b = Number(this.getInputData(1) ?? 0);
      let r = false;
      switch (this.properties.op) {
        case '>=': r = a >= b; break;
        case '<=': r = a <= b; break;
        case '==': r = a === b; break;
        case '!=': r = a !== b; break;
        case '>':  r = a > b; break;
        case '<':  r = a < b; break;
      }
      this.setOutputData(0, r);
    };
  }
  CompareNode.title = 'Compare';
  LiteGraph.registerNodeType('iosim/Compare', CompareNode as any);
}

// Const — pure constant number.
{
  function ConstNode(this: any) {
    this.addOutput('value', 'number');
    this.properties = { value: 0 };
    this.addWidget('number', 'value', 0, (v: number) => { this.properties.value = v; });
    this.color = '#3f1f5f';
    this.bgcolor = '#1a0c2c';
    this.onExecute = function () { this.setOutputData(0, Number(this.properties.value)); };
  }
  ConstNode.title = 'Const';
  LiteGraph.registerNodeType('iosim/Const', ConstNode as any);
}

// Print — emits to the blueprint log buffer (consumed by the UI panel) and
// mirrors to console for hard-core debugging.
{
  function PrintNode(this: any) {
    this.addInput('exec', LiteGraph.ACTION);
    this.addInput('msg', 'any');
    this.properties = { tag: '' };
    this.addWidget('text', 'tag', '', (v: string) => { this.properties.tag = v; });
    this.color = '#444';
    this.bgcolor = '#1a1a1a';
    this.onAction = function () {
      const m = this.getInputData(1);
      const tag = this.properties.tag ? `[${this.properties.tag}] ` : '';
      emitLog({ t: Date.now(), msg: m, node: tag.trim() || 'Print' });
      console.log('[Blueprint]', tag, m);
      recordFlash(this);
    };
  }
  PrintNode.title = 'Print';
  LiteGraph.registerNodeType('iosim/Print', PrintNode as any);
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------

export interface BlueprintEngine {
  graph: any;
  canvas: any;
  /** Trigger event nodes for IO edges; should be called every IO snapshot tick. */
  pumpIoEvents(snapshot: { di: number[]; do: number[]; ad: number[] }): void;
  /** Serialize current graph to JSON for persistence. */
  serialize(): any;
  /** Load a previously serialized graph. */
  load(json: any): void;
  /** Resize canvas, e.g. on window resize or panel show. */
  resize(): void;
  /** Auto-fit graph nodes inside the visible canvas. */
  fitView(): void;
  /** Stop the engine and detach. */
  dispose(): void;
  /**
   * Returns the maximum estimated execution duration (ms) for all blueprint
   * chains that start from an event node which would actually fire for the
   * transition prevValue -> nextValue on (kind, channel).
   * Sums Delay / Ramp / Pulse durations along each path and returns the
   * longest. Returns 0 if no event node would fire for that transition.
   */
  getMaxChainDurationMs(kind: IoKind, channel: number, prevValue: number, nextValue: number): number;
}

// ---------------------------------------------------------------------------
// Graph migration (B8) — upgrade legacy graph payloads to current node types
// before they are loaded into a fresh LGraph. Currently:
//   - Convert generic `iosim/SetIO` (with properties.kind) into specialized
//     `iosim/SetDI/DO/AD` so user-visible titles match.
// ---------------------------------------------------------------------------
export const BLUEPRINT_GRAPH_VERSION = 2;

export function migrateBlueprintGraph(json: any): any {
  if (!json || typeof json !== 'object') return json;
  const fromVersion = Number(json.iosim_version ?? 1);
  if (fromVersion >= BLUEPRINT_GRAPH_VERSION) return json;
  const cloned = JSON.parse(JSON.stringify(json));
  if (Array.isArray(cloned.nodes)) {
    for (const n of cloned.nodes) {
      if (n && n.type === 'iosim/SetIO' && n.properties && typeof n.properties.kind === 'string') {
        const kind = n.properties.kind;
        if (kind === 'di') n.type = 'iosim/SetDI';
        else if (kind === 'do') n.type = 'iosim/SetDO';
        else if (kind === 'ad') n.type = 'iosim/SetAD';
        if (n.type !== 'iosim/SetIO') {
          // Drop the now-redundant kind property so the node properties match
          // the specialized constructor's schema.
          const { kind: _drop, ...rest } = n.properties;
          n.properties = rest;
        }
      }
    }
  }
  cloned.iosim_version = BLUEPRINT_GRAPH_VERSION;
  return cloned;
}

export function createBlueprintEngine(canvasEl: HTMLCanvasElement): BlueprintEngine {
  // Modernize LiteGraph defaults globally before constructing the canvas so
  // legacy graphs (saved with default colors) also render with the new theme.
  // Picked to feel closer to UE5 / Unity Visual Scripting than the late-2010s
  // litegraph default look.
  const LG: any = LiteGraph;
  LG.NODE_TITLE_COLOR = '#f0f4fa';                  // bright title
  LG.NODE_DEFAULT_COLOR = '#384452';                // header (utility nodes)
  LG.NODE_DEFAULT_BGCOLOR = '#1a2230';              // node body
  LG.NODE_DEFAULT_BOXCOLOR = '#7d8896';             // collapse box
  LG.NODE_BOX_OUTLINE_COLOR = '#a4b2c3';
  LG.WIDGET_BGCOLOR = '#0d141d';                    // slider/text input bg
  LG.WIDGET_OUTLINE_COLOR = '#3a4554';
  LG.WIDGET_TEXT_COLOR = '#dde4ee';
  LG.WIDGET_SECONDARY_TEXT_COLOR = '#92a0b3';
  LG.LINK_COLOR = '#5fb3d3';                        // data link (sky blue)
  LG.EVENT_LINK_COLOR = '#e8d97a';                  // event/exec link (gold)
  LG.CONNECTING_LINK_COLOR = '#ffd47a';
  LG.NODE_SELECTED_TITLE_COLOR = '#ffd47a';
  // Size the canvas before constructing LGraphCanvas, otherwise LiteGraph caches
  // a stale 300x150 viewport and never redraws nodes inside the loaded graph.
  const initialRect = canvasEl.getBoundingClientRect();
  canvasEl.width = Math.max(100, Math.floor(initialRect.width || canvasEl.clientWidth || 800));
  canvasEl.height = Math.max(100, Math.floor(initialRect.height || canvasEl.clientHeight || 480));
  const graph = new LGraph();
  const canvas = new LGraphCanvas(canvasEl, graph);
  // Style: modern flat dark theme.
  (canvas as any).background_image = null;
  (canvas as any).clear_background = true;
  (canvas as any).clear_background_color = '#11161e';
  (canvas as any).render_connections_shadows = false;
  (canvas as any).render_connections_border = false;
  (canvas as any).render_curved_connections = true;
  (canvas as any).render_connection_arrows = true;
  (canvas as any).round_radius = 6;
  (canvas as any).default_link_color = '#5fb3d3';
  graph.start(50);

  // Per-event-node previous value, indexed by node.id
  const lastValueByNode = new Map<number, number>();

  function pumpIoEvents(snapshot: { di: number[]; do: number[]; ad: number[] }): void {
    const nodes = (graph as any)._nodes ?? [];
    for (const node of nodes) {
      const t = (node as any).type as string | undefined;
      if (!t || !t.startsWith('iosim/On')) continue;
      if (t === 'iosim/OnTick') {
        const now = performance.now();
        const last = node._lastTickAt || now;
        const dtMs = now - last;
        node._lastTickAt = now;
        node.setOutputData(1, dtMs);
        recordFlash(node);
        node.triggerSlot(0, dtMs);
        continue;
      }
      const kind = node.properties?.kind as IoKind;
      const channel = Math.max(0, Math.floor(Number(node.properties?.channel ?? 0)));
      const arr = kind === 'di' ? snapshot.di : kind === 'do' ? snapshot.do : snapshot.ad;
      if (!arr) continue;
      const v = Number(arr[channel] ?? 0);
      const prev = lastValueByNode.get(node.id);
      lastValueByNode.set(node.id, v);
      if (prev === undefined) continue;
      const edge = node.properties?.edge as 'rising' | 'falling' | 'any';
      let fire = false;
      if (t === 'iosim/OnADCrossing') {
        const th = Number(node.properties?.threshold ?? 1);
        const wasAbove = prev >= th;
        const nowAbove = v >= th;
        if (edge === 'rising' && !wasAbove && nowAbove) fire = true;
        else if (edge === 'falling' && wasAbove && !nowAbove) fire = true;
        else if (edge === 'any' && wasAbove !== nowAbove) fire = true;
      } else {
        // DI / DO: edge based on truthiness change
        const wasOn = prev !== 0;
        const nowOn = v !== 0;
        if (edge === 'rising' && !wasOn && nowOn) fire = true;
        else if (edge === 'falling' && wasOn && !nowOn) fire = true;
        else if (edge === 'any' && wasOn !== nowOn) fire = true;
      }
      if (fire) {
        recordFlash(node);
        node.setOutputData(1, v);
        node.triggerSlot(0, v);
      }
    }
  }

  function resize(): void {
    const rect = canvasEl.getBoundingClientRect();
    canvasEl.width = Math.max(100, Math.floor(rect.width));
    canvasEl.height = Math.max(100, Math.floor(rect.height));
    (canvas as any).resize();
  }

  function fitView(): void {
    const nodes = (graph as any)._nodes as any[] | undefined;
    if (!nodes || nodes.length === 0) {
      (canvas as any).ds.offset = [0, 0];
      (canvas as any).ds.scale = 1;
      (canvas as any).setDirty?.(true, true);
      return;
    }
    let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
    for (const n of nodes) {
      const [x, y] = n.pos || [0, 0];
      const [w, h] = n.size || [200, 60];
      if (x < minX) minX = x;
      if (y < minY) minY = y;
      if (x + w > maxX) maxX = x + w;
      if (y + h > maxY) maxY = y + h;
    }
    const PAD = 60;
    const cw = canvasEl.width || 800;
    const ch = canvasEl.height || 600;
    const gw = (maxX - minX) + PAD * 2;
    const gh = (maxY - minY) + PAD * 2;
    const scale = Math.max(0.1, Math.min(1.5, Math.min(cw / gw, ch / gh)));
    const cx = (minX + maxX) / 2;
    const cy = (minY + maxY) / 2;
    const ds: any = (canvas as any).ds;
    ds.scale = scale;
    ds.offset[0] = cw / 2 / scale - cx;
    ds.offset[1] = ch / 2 / scale - cy;
    (canvas as any).setDirty?.(true, true);
  }

  // Decorate triggerSlot on every node so action chains also get a flash. We
  // wrap LGraphNode.prototype lazily on the first node to avoid touching every
  // class globally.
  for (const n of (graph as any)._nodes ?? []) {
    if (!n._flashWrapped) {
      const orig = n.triggerSlot;
      n.triggerSlot = function (...args: any[]) { recordFlash(this); return orig.apply(this, args); };
      n._flashWrapped = true;
    }
  }

  // Trigger flash overlay (C13) — paint a fading halo around recently fired
  // nodes. canvas.onDrawForeground is invoked in graph coordinates each draw.
  const FLASH_DURATION = 320; // ms
  const overlayMarker = (canvas as any).onDrawForeground;
  (canvas as any).onDrawForeground = function (ctx: CanvasRenderingContext2D) {
    if (typeof overlayMarker === 'function') overlayMarker.call(this, ctx);
    const now = performance.now();
    let hasActive = false;
    for (const n of (graph as any)._nodes ?? []) {
      const ts = triggerFlashByNode.get(n.id);
      if (!ts) continue;
      const age = now - ts;
      if (age >= FLASH_DURATION) {
        triggerFlashByNode.delete(n.id);
        continue;
      }
      hasActive = true;
      const alpha = 1 - age / FLASH_DURATION;
      const [x, y] = n.pos || [0, 0];
      const [w, h] = n.size || [200, 60];
      ctx.save();
      ctx.strokeStyle = `rgba(255, 222, 89, ${alpha.toFixed(3)})`;
      ctx.lineWidth = 3;
      ctx.shadowColor = `rgba(255, 222, 89, ${alpha.toFixed(3)})`;
      ctx.shadowBlur = 18 * alpha;
      ctx.strokeRect(x - 4, y - 24, w + 8, h + 28);
      ctx.restore();
    }
    if (hasActive) (canvas as any).setDirty?.(true, false);
  };

  return {
    graph,
    canvas,
    pumpIoEvents,
    serialize: () => graph.serialize(),
    load: (json: any) => {
      try {
        const migrated = migrateBlueprintGraph(json);
        graph.configure(migrated);
        // Re-decorate triggerSlot on freshly loaded nodes for trigger flash.
        for (const n of (graph as any)._nodes ?? []) {
          if (!n._flashWrapped) {
            const orig = n.triggerSlot;
            n.triggerSlot = function (...args: any[]) { recordFlash(this); return orig.apply(this, args); };
            n._flashWrapped = true;
          }
          // Heal nodes whose serialized widgets_values fell out of sync with
          // properties (e.g. graphs built before widget-sync was added — every
          // widget defaulted to 0/1). For each property key that has a matching
          // widget by name (or aliased name), force the widget's displayed
          // value to the runtime property so users see real channel/value.
          syncWidgetsFromProperties(n);
        }
        // Bump legacy group font_size so titles stay readable when zoomed out.
        // Old graphs used 22 (legacy) or 32 (early v3); now 28 with extra PADY
        // headroom. Only upgrade if explicitly smaller so user-customized
        // values are preserved.
        for (const grp of (graph as any)._groups ?? []) {
          if (grp && typeof grp.font_size === 'number' && grp.font_size < 28) {
            grp.font_size = 28;
          }
        }
        (canvas as any).setDirty?.(true, true);
      } catch (e) { console.warn('blueprint load failed', e); }
    },
    resize,
    fitView,
    dispose: () => {
      graph.stop();
      try { (canvas as any).clear?.(); } catch { /* ignore */ }
    },
    getMaxChainDurationMs(kind: IoKind, channel: number, prevValue: number, nextValue: number): number {
      const eventTypeForKind: Record<IoKind, string> = {
        di: 'iosim/OnDIChanged',
        do: 'iosim/OnDOChanged',
        ad: 'iosim/OnADCrossing',
      };
      const matchType = eventTypeForKind[kind];
      function eventWouldFire(node: any): boolean {
        const edge = node.properties?.edge as 'rising' | 'falling' | 'any';
        if (kind === 'ad') {
          const th = Number(node.properties?.threshold ?? 1);
          const wasAbove = prevValue >= th;
          const nowAbove = nextValue >= th;
          if (edge === 'rising') return !wasAbove && nowAbove;
          if (edge === 'falling') return wasAbove && !nowAbove;
          return wasAbove !== nowAbove;
        }
        const wasOn = prevValue !== 0;
        const nowOn = nextValue !== 0;
        if (edge === 'rising') return !wasOn && nowOn;
        if (edge === 'falling') return wasOn && !nowOn;
        return wasOn !== nowOn;
      }
      const nodes = (graph as any)._nodes as any[] | undefined ?? [];
      const startNodes = nodes.filter(n =>
        n.type === matchType &&
        Math.max(0, Math.floor(Number(n.properties?.channel ?? 0))) === channel &&
        eventWouldFire(n),
      );
      if (startNodes.length === 0) return 0;

      // How many ms does firing a specific output slot delay the downstream?
      function slotDelayMs(node: any, slot: number): number {
        switch ((node.type as string | undefined) ?? '') {
          case 'iosim/Delay':
            return Math.max(0, Number(node.properties?.ms ?? 0));
          case 'iosim/Ramp':
            // slot 0 = 'completed' output — fires after the ramp finishes
            return slot === 0 ? Math.max(0, Number(node.properties?.ms ?? 0)) : 0;
          case 'iosim/Pulse':
            // slot 0 = 'on' (fires immediately), slot 1 = 'off' (fires after ms)
            return slot === 1 ? Math.max(0, Number(node.properties?.ms ?? 0)) : 0;
          default:
            return 0;
        }
      }

      // DFS: returns the maximum total accumulated delay reachable from `node`.
      function dfs(node: any, accum: number, visited: Set<number>): number {
        if (visited.has(node.id as number)) return accum;
        visited.add(node.id as number);
        const outputs: any[] | undefined = node.outputs;
        if (!Array.isArray(outputs) || outputs.length === 0) return accum;
        let maxDur = accum;
        for (let slot = 0; slot < outputs.length; slot++) {
          const out = outputs[slot];
          if (!out) continue;
          // Only follow exec/event output links (LiteGraph.EVENT === -1).
          if (Number(out.type) !== -1) continue;
          const linkIds: number[] = Array.isArray(out.links) ? out.links : [];
          const delay = slotDelayMs(node, slot);
          if (linkIds.length === 0) {
            // Terminal exec output — account for this node's own delay.
            maxDur = Math.max(maxDur, accum + delay);
            continue;
          }
          for (const linkId of linkIds) {
            const link = (graph as any).links[linkId];
            if (!link) continue;
            const targetNode = graph.getNodeById(link.target_id as number);
            if (!targetNode) continue;
            maxDur = Math.max(maxDur, dfs(targetNode, accum + delay, new Set(visited)));
          }
        }
        return maxDur;
      }

      let maxTotal = 0;
      for (const startNode of startNodes) {
        maxTotal = Math.max(maxTotal, dfs(startNode, 0, new Set()));
      }
      return maxTotal;
    },
  };
}

// ---------------------------------------------------------------------------
// Built-in example: Door-Open
//   On DO[10] rising → SetIO DI[20]=1 → Delay 100ms → Ramp AD[5] 0→100 in 2000ms
//   → Sequence: SetIO DI[21]=1, SetIO DI[22]=0, SetIO DI[20]=0
// Used as the seed graph for new scenes.
// ---------------------------------------------------------------------------
export function buildDoorOpenExample(): any {
  const g = new LGraph();
  const make = (type: string, x: number, y: number, props: Record<string, any> = {}): any => {
    const n: any = LiteGraph.createNode(type);
    n.pos = [x, y];
    Object.assign(n.properties, props);
    g.add(n);
    return n;
  };
  const onDo = make('iosim/OnDOChanged', 80, 120, { kind: 'do', channel: 10, edge: 'rising' });
  const setOpening = make('iosim/SetDI', 360, 80, { channel: 20, value: 1 });
  const delay1 = make('iosim/Delay', 600, 80, { ms: 100 });
  const ramp = make('iosim/Ramp', 820, 80, { kind: 'ad', channel: 5, from: 0, to: 100, ms: 2000 });
  const seq = make('iosim/Sequence', 1100, 80, {});
  const setOpen = make('iosim/SetDI', 1320, 20, { channel: 21, value: 1 });
  const setClosed = make('iosim/SetDI', 1320, 130, { channel: 22, value: 0 });
  const setOpeningOff = make('iosim/SetDI', 1320, 240, { channel: 20, value: 0 });

  // Connect exec slots.
  // onDo.exec(0) -> setOpening.exec(0)
  onDo.connect(0, setOpening, 0);
  setOpening.connect(0, delay1, 0);
  delay1.connect(0, ramp, 0);
  ramp.connect(0, seq, 0);
  seq.connect(0, setOpen, 0);
  seq.connect(1, setClosed, 0);
  seq.connect(2, setOpeningOff, 0);
  return g.serialize();
}

// ---------------------------------------------------------------------------
// Built-in example: 动感平台仿真 — 完整覆盖《动感平台统一通道协议约定 v1》中
// 4D 基础包 + 核心姿态 + 压杆/门控/载具转运的状态反馈与命令翻译。每一组节点用 LGraphGroup
// 标注分区，便于阅读。
//
// 与 defaultSeedSignals 严格保持同一套通道映射:
//   操作命令: DO[1..3]/DO[6]/DO[8..11]
//   特效命令: DO[16..22]
//   压杆命令: DO[33]/DO[34]
//   门控命令: DO[35]/DO[36]
//   载具命令: DO[44]/DO[45]/DO[46]
//   姿态反馈: AD[0..2]/AD[5]/AD[8]
//   系统状态: DI[0]/DI[1]/DI[3]/DI[5]/DI[7]
//   特效反馈: DI[16..22]
//   压杆反馈: DI[32..34]/AD[18]
//   门控反馈: DI[35..38]/AD[16]
//   载具反馈: DI[48..52]/AD[22]
// ---------------------------------------------------------------------------
export function buildMotionPlatformExample(): any {
  const g = new LGraph();
  const make = (type: string, x: number, y: number, props: Record<string, any> = {}): any => {
    const n: any = LiteGraph.createNode(type);
    if (!n) return null;
    n.pos = [x, y];
    Object.assign(n.properties, props);
    syncWidgetsFromProperties(n);
    g.add(n);
    return n;
  };
  const addGroup = (title: string, x: number, y: number, w: number, h: number, color: string): void => {
    const Group: any = (LiteGraph as any).LGraphGroup;
    if (!Group) return;
    const grp: any = new Group();
    grp.title = title;
    grp.color = color;
    // Larger title font so it stays readable at low canvas zoom; matches the
    // bumped LGraphCanvas title styling. PADY below leaves enough headroom.
    grp.font_size = 28;
    grp._bounding = [x, y, w, h];
    grp.pos = [x, y];
    grp.size = [w, h];
    g.add(grp);
  };

  // 网格常量: 每节点行距 150px、列距 270px。组内顶部预留 90px 给标题 (28pt),
  // 组间间隔 100px，避免 ④ 中 4 行节点底部与 ⑤ 标题相互压叠。
  const COL = 270, ROW = 150, PADY = 90, GAP = 100;
  const X0 = 60;
  let secY = 40;

  // ===== ① 使能链 (4 cols × 2 rows)
  {
    const cols = 4, rows = 2;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('① 使能链  DO[11] motion_enable → DI[1] enabled → DI[0] ready', 20, secY, w, h, '#2a4a6a');
    const r0 = secY + PADY, r1 = r0 + ROW;
    const onUp = make('iosim/OnDOChanged', X0 + 0 * COL, r0, { channel: 11, edge: 'rising' });
    const setEn = make('iosim/SetDI', X0 + 1 * COL, r0, { channel: 1, value: 1 });
    const dlyRdy = make('iosim/Delay', X0 + 2 * COL, r0, { ms: 200 });
    const setRdy = make('iosim/SetDI', X0 + 3 * COL, r0, { channel: 0, value: 1 });
    onUp.connect(0, setEn, 0); setEn.connect(0, dlyRdy, 0); dlyRdy.connect(0, setRdy, 0);
    const onDn = make('iosim/OnDOChanged', X0 + 0 * COL, r1, { channel: 11, edge: 'falling' });
    const seq = make('iosim/Sequence', X0 + 1 * COL, r1, {});
    const clrRdy = make('iosim/SetDI', X0 + 2 * COL, r1 - 30, { channel: 0, value: 0 });
    const clrEn = make('iosim/SetDI', X0 + 2 * COL, r1 + 50, { channel: 1, value: 0 });
    onDn.connect(0, seq, 0); seq.connect(0, clrRdy, 0); seq.connect(1, clrEn, 0);
    secY += h + GAP;
  }

  // ===== ② 急停链 (5 cols × 3 rows: rising fan-out left, falling chain right)
  {
    const cols = 5, rows = 3;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('② 急停链  DO[10] emergency_stop → DI[3]/DI[5]', 20, secY, w, h, '#7a2a2a');
    const r0 = secY + PADY;
    const onUp = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + ROW, { channel: 10, edge: 'rising' });
    const seq = make('iosim/Sequence', X0 + 1 * COL, r0 + ROW, {});
    const setEs = make('iosim/SetDI', X0 + 2 * COL, r0 + 0 * ROW, { channel: 3, value: 1 });
    const setFl = make('iosim/SetDI', X0 + 2 * COL, r0 + 1 * ROW, { channel: 5, value: 1 });
    const clrRdy = make('iosim/SetDI', X0 + 2 * COL, r0 + 2 * ROW, { channel: 0, value: 0 });
    onUp.connect(0, seq, 0); seq.connect(0, setEs, 0); seq.connect(1, setFl, 0); seq.connect(2, clrRdy, 0);
    const onDn = make('iosim/OnDOChanged', X0 + 3 * COL, r0 + ROW, { channel: 10, edge: 'falling' });
    const clrEs = make('iosim/SetDI', X0 + 4 * COL, r0 + ROW, { channel: 3, value: 0 });
    onDn.connect(0, clrEs, 0);
    secY += h + GAP;
  }

  // ===== ③ 复位链 (3 cols × 3 rows)
  {
    const cols = 3, rows = 3;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('③ 复位链  DO[9] reset rising → 清故障 + 反馈归零', 20, secY, w, h, '#5a3a2a');
    const r0 = secY + PADY;
    const onR = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + ROW, { channel: 9, edge: 'rising' });
    const seq = make('iosim/Sequence', X0 + 1 * COL, r0 + ROW, {});
    const a = make('iosim/SetDI', X0 + 2 * COL, r0 + 0 * ROW, { channel: 5, value: 0 });
    const b = make('iosim/SetDI', X0 + 2 * COL, r0 + 1 * ROW, { channel: 3, value: 0 });
    const c = make('iosim/SetAD', X0 + 2 * COL, r0 + 2 * ROW, { channel: 8, value: 0 });
    onR.connect(0, seq, 0); seq.connect(0, a, 0); seq.connect(1, b, 0); seq.connect(2, c, 0);
    secY += h + GAP;
  }

  // ===== ④ 姿态反馈跟随 + 进度推杆 (5 cols × 4 rows)
  {
    const cols = 5, rows = 4;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('④ 姿态反馈跟随 (FollowAxis 一阶滞后)  DO[1..3]/DO[6] → AD[0..2]/AD[5];  DO[11] → AD[8] 进度', 20, secY, w, h, '#2bb389');
    const r0 = secY + PADY;
    make('iosim/FollowAxis', X0 + 0 * COL, r0 + 0 * ROW, { srcKind: 'do', srcChannel: 1, dstKind: 'ad', dstChannel: 0, mode: 'lag', tau: 200 });
    make('iosim/FollowAxis', X0 + 0 * COL, r0 + 1 * ROW, { srcKind: 'do', srcChannel: 2, dstKind: 'ad', dstChannel: 1, mode: 'lag', tau: 200 });
    make('iosim/FollowAxis', X0 + 0 * COL, r0 + 2 * ROW, { srcKind: 'do', srcChannel: 3, dstKind: 'ad', dstChannel: 2, mode: 'lag', tau: 200 });
    make('iosim/FollowAxis', X0 + 0 * COL, r0 + 3 * ROW, { srcKind: 'do', srcChannel: 6, dstKind: 'ad', dstChannel: 5, mode: 'rate', ratePerSec: 60 });
    const onM = make('iosim/OnDOChanged', X0 + 2 * COL, r0 + 0 * ROW, { channel: 11, edge: 'rising' });
    const setBusy = make('iosim/SetDI', X0 + 3 * COL, r0 + 0 * ROW, { channel: 7, value: 1 });
    const ramp = make('iosim/Ramp', X0 + 3 * COL, r0 + 1 * ROW, { kind: 'ad', channel: 8, from: 0, to: 100, ms: 1500 });
    const clrBusy = make('iosim/SetDI', X0 + 4 * COL, r0 + 1 * ROW, { channel: 7, value: 0 });
    onM.connect(0, setBusy, 0); setBusy.connect(0, ramp, 0); ramp.connect(0, clrBusy, 0);
    secY += h + GAP;
  }

  // ===== ⑤ 环境特效镜像 (4 cols × 7 rows: 每行一个特效通道)
  {
    const cols = 4, rows = 7;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('⑤ 环境特效镜像  DO[16..22] → DI[16..22]  (water/snow/wind/fog/hot/light/vibrate)', 20, secY, w, h, '#3a5a8a');
    const r0 = secY + PADY;
    const effects: Array<{ ch: number; name: string }> = [
      { ch: 16, name: 'water' }, { ch: 17, name: 'snow' }, { ch: 18, name: 'wind' },
      { ch: 19, name: 'fog' }, { ch: 20, name: 'hot' }, { ch: 21, name: 'light' }, { ch: 22, name: 'vibrate' },
    ];
    effects.forEach((eff, idx) => {
      const y = r0 + idx * ROW;
      const up = make('iosim/OnDOChanged', X0 + 0 * COL, y, { channel: eff.ch, edge: 'rising' });
      const setOn = make('iosim/SetDI', X0 + 1 * COL, y, { channel: eff.ch, value: 1 });
      const dn = make('iosim/OnDOChanged', X0 + 2 * COL, y, { channel: eff.ch, edge: 'falling' });
      const setOff = make('iosim/SetDI', X0 + 3 * COL, y, { channel: eff.ch, value: 0 });
      up.connect(0, setOn, 0); dn.connect(0, setOff, 0);
    });
    secY += h + GAP;
  }

  // ===== ⑥ 门控状态机 (5 cols × 8 rows: 开门 4 行 + 关门 4 行)
  {
    const cols = 5, rows = 8;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('⑥ 门控状态机  DO[35] 开门 / DO[36] 关门 → DI[35..38] + AD[16] 位置%', 20, secY, w, h, '#7a5a2a');
    const r0 = secY + PADY;
    // 开门 (rows 0..3): rising → seq{opening=1, closed=0, ramp 0→100} → seq{opened=1, opening=0}
    const onOpen = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 1 * ROW, { channel: 35, edge: 'rising' });
    const seqOpen = make('iosim/Sequence', X0 + 1 * COL, r0 + 1 * ROW, {});
    const setOpening = make('iosim/SetDI', X0 + 2 * COL, r0 + 0 * ROW, { channel: 37, value: 1 });
    const clrClosed = make('iosim/SetDI', X0 + 2 * COL, r0 + 1 * ROW, { channel: 36, value: 0 });
    const rampOpen = make('iosim/Ramp', X0 + 2 * COL, r0 + 2 * ROW, { kind: 'ad', channel: 16, from: 0, to: 100, ms: 1800 });
    const seqOpened = make('iosim/Sequence', X0 + 3 * COL, r0 + 2 * ROW, {});
    const setOpened = make('iosim/SetDI', X0 + 4 * COL, r0 + 2 * ROW, { channel: 35, value: 1 });
    const clrOpening = make('iosim/SetDI', X0 + 4 * COL, r0 + 3 * ROW, { channel: 37, value: 0 });
    onOpen.connect(0, seqOpen, 0);
    seqOpen.connect(0, setOpening, 0); seqOpen.connect(1, clrClosed, 0); seqOpen.connect(2, rampOpen, 0);
    rampOpen.connect(0, seqOpened, 0); seqOpened.connect(0, setOpened, 0); seqOpened.connect(1, clrOpening, 0);
    // 关门 (rows 4..7)
    const onClose = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 5 * ROW, { channel: 36, edge: 'rising' });
    const seqClose = make('iosim/Sequence', X0 + 1 * COL, r0 + 5 * ROW, {});
    const setClosing = make('iosim/SetDI', X0 + 2 * COL, r0 + 4 * ROW, { channel: 38, value: 1 });
    const clrOpened = make('iosim/SetDI', X0 + 2 * COL, r0 + 5 * ROW, { channel: 35, value: 0 });
    const rampClose = make('iosim/Ramp', X0 + 2 * COL, r0 + 6 * ROW, { kind: 'ad', channel: 16, from: 100, to: 0, ms: 1800 });
    const seqClosed = make('iosim/Sequence', X0 + 3 * COL, r0 + 6 * ROW, {});
    const setClosed = make('iosim/SetDI', X0 + 4 * COL, r0 + 6 * ROW, { channel: 36, value: 1 });
    const clrClosing = make('iosim/SetDI', X0 + 4 * COL, r0 + 7 * ROW, { channel: 38, value: 0 });
    onClose.connect(0, seqClose, 0);
    seqClose.connect(0, setClosing, 0); seqClose.connect(1, clrOpened, 0); seqClose.connect(2, rampClose, 0);
    rampClose.connect(0, seqClosed, 0); seqClosed.connect(0, setClosed, 0); seqClosed.connect(1, clrClosing, 0);
    secY += h + GAP;
  }

  // ===== ⑦ 压杆状态机 (5 cols × 8 rows: 下压 4 行 + 抬升 4 行)
  {
    const cols = 5, rows = 8;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('⑦ 压杆状态机  DO[33] 下压 / DO[34] 抬升 → DI[32..34] + AD[18] 位置%', 20, secY, w, h, '#8b5e34');
    const r0 = secY + PADY;
    const onDown = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 1 * ROW, { channel: 33, edge: 'rising' });
    const seqDown = make('iosim/Sequence', X0 + 1 * COL, r0 + 1 * ROW, {});
    const setMovingDown = make('iosim/SetDI', X0 + 2 * COL, r0 + 0 * ROW, { channel: 39, value: 1 });
    const clrUp = make('iosim/SetDI', X0 + 2 * COL, r0 + 1 * ROW, { channel: 34, value: 0 });
    const rampDown = make('iosim/Ramp', X0 + 2 * COL, r0 + 2 * ROW, { kind: 'ad', channel: 18, from: 0, to: 100, ms: 3000 });
    const seqDownDone = make('iosim/Sequence', X0 + 3 * COL, r0 + 2 * ROW, {});
    const setLocked = make('iosim/SetDI', X0 + 4 * COL, r0 + 1 * ROW, { channel: 32, value: 1 });
    const setDownDone = make('iosim/SetDI', X0 + 4 * COL, r0 + 2 * ROW, { channel: 33, value: 1 });
    const clrMovingDown = make('iosim/SetDI', X0 + 4 * COL, r0 + 3 * ROW, { channel: 39, value: 0 });
    onDown.connect(0, seqDown, 0);
    seqDown.connect(0, setMovingDown, 0); seqDown.connect(1, clrUp, 0); seqDown.connect(2, rampDown, 0);
    rampDown.connect(0, seqDownDone, 0);
    seqDownDone.connect(0, setLocked, 0); seqDownDone.connect(1, setDownDone, 0); seqDownDone.connect(2, clrMovingDown, 0);

    const onUp = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 5 * ROW, { channel: 34, edge: 'rising' });
    const seqUp = make('iosim/Sequence', X0 + 1 * COL, r0 + 5 * ROW, {});
    const setMovingUp = make('iosim/SetDI', X0 + 2 * COL, r0 + 4 * ROW, { channel: 39, value: 1 });
    const clrDown = make('iosim/SetDI', X0 + 2 * COL, r0 + 5 * ROW, { channel: 33, value: 0 });
    const clrLocked = make('iosim/SetDI', X0 + 2 * COL, r0 + 6 * ROW, { channel: 32, value: 0 });
    const rampUp = make('iosim/Ramp', X0 + 2 * COL, r0 + 7 * ROW, { kind: 'ad', channel: 18, from: 100, to: 0, ms: 3000 });
    const seqUpDone = make('iosim/Sequence', X0 + 3 * COL, r0 + 7 * ROW, {});
    const setUpDone = make('iosim/SetDI', X0 + 4 * COL, r0 + 6 * ROW, { channel: 34, value: 1 });
    const clrMovingUp = make('iosim/SetDI', X0 + 4 * COL, r0 + 7 * ROW, { channel: 39, value: 0 });
    onUp.connect(0, seqUp, 0);
    seqUp.connect(0, setMovingUp, 0); seqUp.connect(1, clrDown, 0); seqUp.connect(2, clrLocked, 0); seqUp.connect(3, rampUp, 0);
    rampUp.connect(0, seqUpDone, 0);
    seqUpDone.connect(0, setUpDone, 0); seqUpDone.connect(1, clrMovingUp, 0);
    secY += h + GAP;
  }

  // ===== ⑧ 载具转运状态机 (6 cols × 10 rows: 前进 4 行 + 回退 4 行 + 保持 2 行)
  {
    const cols = 6, rows = 10;
    const w = X0 + cols * COL + 40, h = PADY + rows * ROW + 20;
    addGroup('⑧ 载具转运  DO[44] 前进 / DO[45] 回退 / DO[46] 保持 → DI[48..52] + AD[22] 位置%', 20, secY, w, h, '#5b21b6');
    const r0 = secY + PADY;
    const onPresentation = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 1 * ROW, { channel: 44, edge: 'rising' });
    const seqPresentation = make('iosim/Sequence', X0 + 1 * COL, r0 + 1 * ROW, {});
    const clrAtParked = make('iosim/SetDI', X0 + 2 * COL, r0 + 0 * ROW, { channel: 49, value: 0 });
    const clrHolding = make('iosim/SetDI', X0 + 2 * COL, r0 + 1 * ROW, { channel: 52, value: 0 });
    const setMovingPresentation = make('iosim/SetDI', X0 + 2 * COL, r0 + 2 * ROW, { channel: 50, value: 1 });
    const rampPresentation = make('iosim/Ramp', X0 + 3 * COL, r0 + 2 * ROW, { kind: 'ad', channel: 22, from: 0, to: 100, ms: 3000 });
    const seqPresentationDone = make('iosim/Sequence', X0 + 4 * COL, r0 + 2 * ROW, {});
    const setAtPresentation = make('iosim/SetDI', X0 + 5 * COL, r0 + 1 * ROW, { channel: 48, value: 1 });
    const clrMovingPresentation = make('iosim/SetDI', X0 + 5 * COL, r0 + 2 * ROW, { channel: 50, value: 0 });
    const clrMovingParked = make('iosim/SetDI', X0 + 5 * COL, r0 + 3 * ROW, { channel: 51, value: 0 });
    onPresentation.connect(0, seqPresentation, 0);
    seqPresentation.connect(0, clrAtParked, 0); seqPresentation.connect(1, clrHolding, 0); seqPresentation.connect(2, setMovingPresentation, 0); seqPresentation.connect(3, rampPresentation, 0);
    rampPresentation.connect(0, seqPresentationDone, 0);
    seqPresentationDone.connect(0, setAtPresentation, 0); seqPresentationDone.connect(1, clrMovingPresentation, 0); seqPresentationDone.connect(2, clrMovingParked, 0);

    const onParked = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 5 * ROW, { channel: 45, edge: 'rising' });
    const seqParked = make('iosim/Sequence', X0 + 1 * COL, r0 + 5 * ROW, {});
    const clrAtPresentation = make('iosim/SetDI', X0 + 2 * COL, r0 + 4 * ROW, { channel: 48, value: 0 });
    const clrHolding2 = make('iosim/SetDI', X0 + 2 * COL, r0 + 5 * ROW, { channel: 52, value: 0 });
    const setMovingParked = make('iosim/SetDI', X0 + 2 * COL, r0 + 6 * ROW, { channel: 51, value: 1 });
    const rampParked = make('iosim/Ramp', X0 + 3 * COL, r0 + 6 * ROW, { kind: 'ad', channel: 22, from: 100, to: 0, ms: 3000 });
    const seqParkedDone = make('iosim/Sequence', X0 + 4 * COL, r0 + 6 * ROW, {});
    const setAtParked = make('iosim/SetDI', X0 + 5 * COL, r0 + 5 * ROW, { channel: 49, value: 1 });
    const clrMovingPresentation2 = make('iosim/SetDI', X0 + 5 * COL, r0 + 6 * ROW, { channel: 50, value: 0 });
    const clrMovingParked2 = make('iosim/SetDI', X0 + 5 * COL, r0 + 7 * ROW, { channel: 51, value: 0 });
    onParked.connect(0, seqParked, 0);
    seqParked.connect(0, clrAtPresentation, 0); seqParked.connect(1, clrHolding2, 0); seqParked.connect(2, setMovingParked, 0); seqParked.connect(3, rampParked, 0);
    rampParked.connect(0, seqParkedDone, 0);
    seqParkedDone.connect(0, setAtParked, 0); seqParkedDone.connect(1, clrMovingPresentation2, 0); seqParkedDone.connect(2, clrMovingParked2, 0);

    const onHold = make('iosim/OnDOChanged', X0 + 0 * COL, r0 + 9 * ROW, { channel: 46, edge: 'rising' });
    const seqHold = make('iosim/Sequence', X0 + 1 * COL, r0 + 9 * ROW, {});
    const clrMovePresentationHold = make('iosim/SetDI', X0 + 2 * COL, r0 + 8 * ROW, { channel: 50, value: 0 });
    const clrMoveParkedHold = make('iosim/SetDI', X0 + 3 * COL, r0 + 8 * ROW, { channel: 51, value: 0 });
    const setHolding = make('iosim/SetDI', X0 + 4 * COL, r0 + 8 * ROW, { channel: 52, value: 1 });
    onHold.connect(0, seqHold, 0);
    seqHold.connect(0, clrMovePresentationHold, 0); seqHold.connect(1, clrMoveParkedHold, 0); seqHold.connect(2, setHolding, 0);
  }

  return g.serialize();
}
