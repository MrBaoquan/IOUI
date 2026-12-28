import {describe,it,expect} from 'vitest';
import * as THREE from 'three';
import {EffectsLayer} from './effectsLayer';
import {ROOM} from './roomLayer';
import {createIdleTarget} from './types';

describe('local effect fixture layout',()=>{
  it('keeps local service columns outside the ride and removes them for tiered seating',()=>{
    const root=new THREE.Group(),layer=new EffectsLayer(root,ROOM);
    const before=root.children.filter(o=>o.visible).length;
    layer.setAuditorium(true);
    const hidden=root.children.filter(o=>!o.visible&&o.type!=='Points');
    expect(hidden.length).toBeGreaterThan(10);
    expect(root.children.filter(o=>o.visible).length).toBeLessThan(before);
    layer.setAuditorium(false);
    expect(hidden.every(o=>o.visible)).toBe(true);
    const effects=createIdleTarget().effects;
    effects.active.snow=true;effects.levels.snow=1;
    layer.update(effects,16);
    const snow=root.getObjectByName('Effect particles: snow');
    expect(snow).toBeDefined();
    layer.dispose();
  });
});
