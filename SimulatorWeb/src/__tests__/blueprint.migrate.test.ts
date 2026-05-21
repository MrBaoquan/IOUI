// Pure-function tests for blueprint.ts. Avoids touching LiteGraph (which would
// require a DOM) by only exercising the migration helper. Run via `npm test`.

import { describe, it, expect } from 'vitest';
import { migrateBlueprintGraph, BLUEPRINT_GRAPH_VERSION } from '../blueprint';
import { syncWidgetsFromProperties } from '../blueprint';

describe('migrateBlueprintGraph', () => {
  it('rewrites legacy iosim/SetIO into specialized iosim/SetDI/DO/AD by kind', () => {
    const legacy = {
      nodes: [
        { id: 1, type: 'iosim/SetIO', properties: { kind: 'di', channel: 5, value: 1 } },
        { id: 2, type: 'iosim/SetIO', properties: { kind: 'do', channel: 7, value: 0 } },
        { id: 3, type: 'iosim/SetIO', properties: { kind: 'ad', channel: 9, value: 42 } },
        { id: 4, type: 'iosim/Delay', properties: { ms: 100 } },
      ],
      links: [],
    };
    const upgraded = migrateBlueprintGraph(legacy);
    expect(upgraded.iosim_version).toBe(BLUEPRINT_GRAPH_VERSION);
    expect(upgraded.nodes[0].type).toBe('iosim/SetDI');
    expect(upgraded.nodes[0].properties).toEqual({ channel: 5, value: 1 });
    expect(upgraded.nodes[1].type).toBe('iosim/SetDO');
    expect(upgraded.nodes[1].properties).toEqual({ channel: 7, value: 0 });
    expect(upgraded.nodes[2].type).toBe('iosim/SetAD');
    expect(upgraded.nodes[2].properties).toEqual({ channel: 9, value: 42 });
    expect(upgraded.nodes[3].type).toBe('iosim/Delay');
    expect(upgraded.nodes[3].properties).toEqual({ ms: 100 });
  });

  it('is idempotent for already-current graphs', () => {
    const current = {
      iosim_version: BLUEPRINT_GRAPH_VERSION,
      nodes: [{ id: 1, type: 'iosim/SetDI', properties: { channel: 5, value: 1 } }],
      links: [],
    };
    const out = migrateBlueprintGraph(current);
    expect(out.iosim_version).toBe(BLUEPRINT_GRAPH_VERSION);
    expect(out.nodes[0].type).toBe('iosim/SetDI');
  });

  it('handles null / non-object input safely', () => {
    expect(migrateBlueprintGraph(null)).toBeNull();
    expect(migrateBlueprintGraph(undefined)).toBeUndefined();
    expect(migrateBlueprintGraph(42 as any)).toBe(42);
  });

  it('does not mutate the input', () => {
    const legacy = {
      nodes: [{ id: 1, type: 'iosim/SetIO', properties: { kind: 'di', channel: 5, value: 1 } }],
      links: [],
    };
    const before = JSON.stringify(legacy);
    migrateBlueprintGraph(legacy);
    expect(JSON.stringify(legacy)).toBe(before);
  });
});

// Edge-detection logic is duplicated here so it stays test-friendly without a
// full DOM. If the rules diverge, port any change into pumpIoEvents in
// blueprint.ts as well.
function detectDigitalEdge(prev: number, next: number, edge: 'rising' | 'falling' | 'any'): boolean {
  const wasOn = prev !== 0;
  const nowOn = next !== 0;
  if (edge === 'rising') return !wasOn && nowOn;
  if (edge === 'falling') return wasOn && !nowOn;
  return wasOn !== nowOn;
}

function detectADCrossing(prev: number, next: number, threshold: number, edge: 'rising' | 'falling' | 'any'): boolean {
  const wasAbove = prev >= threshold;
  const nowAbove = next >= threshold;
  if (edge === 'rising') return !wasAbove && nowAbove;
  if (edge === 'falling') return wasAbove && !nowAbove;
  return wasAbove !== nowAbove;
}

describe('digital edge detection', () => {
  it('detects rising edges only on 0→non-zero', () => {
    expect(detectDigitalEdge(0, 1, 'rising')).toBe(true);
    expect(detectDigitalEdge(1, 1, 'rising')).toBe(false);
    expect(detectDigitalEdge(1, 0, 'rising')).toBe(false);
  });
  it('detects falling edges only on non-zero→0', () => {
    expect(detectDigitalEdge(1, 0, 'falling')).toBe(true);
    expect(detectDigitalEdge(0, 0, 'falling')).toBe(false);
    expect(detectDigitalEdge(0, 1, 'falling')).toBe(false);
  });
  it('any-edge fires on either transition but not on equal values', () => {
    expect(detectDigitalEdge(0, 1, 'any')).toBe(true);
    expect(detectDigitalEdge(1, 0, 'any')).toBe(true);
    expect(detectDigitalEdge(1, 1, 'any')).toBe(false);
  });
});

describe('AD threshold crossing', () => {
  it('rising fires when crossing threshold upward', () => {
    expect(detectADCrossing(0.4, 1.2, 1, 'rising')).toBe(true);
    expect(detectADCrossing(1.2, 0.4, 1, 'rising')).toBe(false);
    expect(detectADCrossing(0.4, 0.6, 1, 'rising')).toBe(false);
  });
  it('falling fires when crossing threshold downward', () => {
    expect(detectADCrossing(1.2, 0.4, 1, 'falling')).toBe(true);
    expect(detectADCrossing(1.2, 1.5, 1, 'falling')).toBe(false);
  });
});

describe('syncWidgetsFromProperties', () => {
  it('mirrors plain-keyed properties onto matching widgets', () => {
    const node: any = {
      properties: { channel: 11, value: 1, edge: 'rising' },
      widgets: [
        { name: 'channel', value: 0 },
        { name: 'edge', value: 'falling' },
        { name: 'value', value: 0 },
      ],
    };
    syncWidgetsFromProperties(node);
    expect(node.widgets[0].value).toBe(11);
    expect(node.widgets[1].value).toBe('rising');
    expect(node.widgets[2].value).toBe(1);
  });
  it('honors widget-name aliases (srcChannel→srcCh, tau→tau(ms))', () => {
    const node: any = {
      properties: { srcChannel: 3, dstChannel: 5, tau: 250, ratePerSec: 60 },
      widgets: [
        { name: 'srcCh', value: 0 },
        { name: 'dstCh', value: 0 },
        { name: 'tau(ms)', value: 0 },
        { name: 'rate/s', value: 0 },
      ],
    };
    syncWidgetsFromProperties(node);
    expect(node.widgets[0].value).toBe(3);
    expect(node.widgets[1].value).toBe(5);
    expect(node.widgets[2].value).toBe(250);
    expect(node.widgets[3].value).toBe(60);
  });
  it('is a no-op for nodes without widgets', () => {
    expect(() => syncWidgetsFromProperties({ properties: { x: 1 } })).not.toThrow();
    expect(() => syncWidgetsFromProperties(null)).not.toThrow();
  });
});
