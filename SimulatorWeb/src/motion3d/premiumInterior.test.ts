import { describe, expect, it } from 'vitest';
import { Box3, Vector3 } from 'three';
import { PremiumInterior } from './premiumInterior';

describe('premium interior spatial constraints', () => {
  it('keeps waiting furniture outside the central carrier corridor', () => {
    const interior = new PremiumInterior();
    interior.group.updateMatrixWorld(true);
    for (const name of ['Waiting sofa', 'Waiting area rug', 'Lounge coffee table']) {
      const item = interior.group.getObjectByName(name);
      expect(item, name).toBeDefined();
      const bounds = new Box3().setFromObject(item!);
      expect(bounds.min.x, name).toBeGreaterThan(4.4);
      expect(bounds.max.x, name).toBeLessThan(8);
      expect(bounds.max.z, name).toBeLessThan(10);
    }
    interior.dispose();
  });

  it('allows overhead cutaway without deleting geometry or moving furniture', () => {
    const interior = new PremiumInterior();
    const sofa = interior.group.getObjectByName('Waiting sofa')!;
    const before = sofa.getWorldPosition(new Vector3());
    interior.ceiling.visible = false;
    expect(sofa.getWorldPosition(new Vector3())).toEqual(before);
    expect(sofa.visible).toBe(true);
    expect(interior.ceiling.children.length).toBe(8);
    interior.dispose();
  });

  it('switches architectural styles without moving furniture or replacing GPU resources', () => {
    const interior = new PremiumInterior();
    interior.group.updateMatrixWorld(true);
    const snapshot = () => {
      const result: unknown[] = [];
      interior.group.traverse(object => {
        const mesh = object as import('three').Mesh;
        result.push([object.uuid, object.matrixWorld.toArray(), mesh.geometry?.uuid]);
      });
      return result;
    };
    const original = snapshot();
    for (const style of ['champagne', 'midnight', 'walnut', 'midnight', 'champagne'] as const) {
      interior.setStyle(style);
      interior.group.updateMatrixWorld(true);
      expect(snapshot()).toEqual(original);
    }
    interior.dispose();
  });
});
