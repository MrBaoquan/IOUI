import { describe, expect, it } from 'vitest';
import { Box3 } from 'three';
import { createCinemaSeat } from './cinemaSeat';

describe('cinema seat fits the authored platform layout', () => {
  it('keeps adult upholstery and cup holders inside each 0.78m seat bay', () => {
    const resources: Array<{ dispose(): void }> = [];
    const seat = createCinemaSeat(resource => { resources.push(resource); return resource; });
    const bounds = new Box3().setFromObject(seat);
    expect(bounds.min.x).toBeGreaterThan(-0.39);
    expect(bounds.max.x).toBeLessThan(0.39);
    expect(bounds.min.y).toBeGreaterThanOrEqual(-0.001);
    expect(bounds.max.y).toBeLessThan(1.40);
    expect(bounds.max.y).toBeGreaterThan(1.25);
    expect(bounds.min.z).toBeGreaterThan(-0.48);
    expect(bounds.max.z).toBeLessThan(0.48);
    resources.forEach(resource => resource.dispose());
  });
});
