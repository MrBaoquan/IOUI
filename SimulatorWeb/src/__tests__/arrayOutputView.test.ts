import { describe, expect, it } from 'vitest';
import { createApp, nextTick } from 'vue';
import ArrayOutputView from '../components/ArrayOutputView.vue';
import type { SimulatorSnapshot } from '../types';

describe('ArrayOutputView', () => {
  it('shows received slot512, groups RGB without discarding scalar precision', async () => {
    const slots = Array(512).fill(0);
    slots[0] = 128; slots[1] = 64; slots[2] = 32; slots[511] = 123;
    const snapshot: SimulatorSnapshot = {
      plugin_name: 'Simulator', preset: 'motion', effects: {}, ui: {},
      door: { position_percent: 0, angle: 0, opened: false, closed: true, opening: false, closing: false },
      io: { counts: { do: 255, di: 255, ad: 255 }, do: [12], do_f: [12.5], di: [], ad: [] },
      array: { simulation: true, managed: true, enabled: true, frames: 2, dmx_slots: slots },
    };
    const host = document.createElement('div');
    const app = createApp(ArrayOutputView, { snapshot });
    app.mount(host);
    try {
      expect(host.querySelectorAll('.array-cell')).toHaveLength(512);
      expect(host.querySelector('.array-cell:last-child')?.textContent).toContain('123');
      const mode = host.querySelector('select')!;
      mode.value = 'rgb'; mode.dispatchEvent(new Event('change')); await nextTick();
      expect(host.querySelectorAll('.array-cell')).toHaveLength(170);
      expect(host.querySelector('.array-cell')?.textContent).toContain('128,64,32');
      mode.value = 'scalar'; mode.dispatchEvent(new Event('change')); await nextTick();
      expect(host.querySelector('.array-cell')?.textContent).toContain('12.5');
    } finally { app.unmount(); }
  });

  it('reports missing plugin support without inventing output values', () => {
    const host = document.createElement('div');
    const app = createApp(ArrayOutputView, { snapshot: null });
    app.mount(host);
    try {
      expect(host.textContent).toContain('未提供阵列快照');
      expect(host.querySelectorAll('.array-cell')).toHaveLength(0);
    } finally { app.unmount(); }
  });
});
