import { describe, expect, it } from 'vitest';
import { FrameMetrics } from './frameMetrics';

describe('frame delivery metrics', () => {
  it('keeps slow frames in p95 instead of hiding stalls', () => {
    const metrics = new FrameMetrics();
    for (let i = 0; i < 90; i++) metrics.add(16);
    for (let i = 0; i < 10; i++) metrics.add(100);
    expect(metrics.snapshot()).toEqual({ samples: 100, fps: 1000 / 24.4, p95Ms: 100 });
  });

  it('bounds memory and discards invalid intervals', () => {
    const metrics = new FrameMetrics();
    metrics.add(NaN); metrics.add(-1); metrics.add(0);
    expect(metrics.snapshot().samples).toBe(0);
    for (let i = 0; i < 250; i++) metrics.add(20);
    expect(metrics.snapshot()).toEqual({ samples: 180, fps: 50, p95Ms: 20 });
  });

  it('resets after visibility changes so background throttling does not pollute a run', () => {
    const metrics = new FrameMetrics();
    metrics.add(16);
    metrics.setHidden(true); metrics.add(2000);
    expect(metrics.snapshot().samples).toBe(0);
    metrics.setHidden(false); metrics.add(20);
    expect(metrics.snapshot()).toEqual({ samples: 1, fps: 50, p95Ms: 20 });
  });
});
