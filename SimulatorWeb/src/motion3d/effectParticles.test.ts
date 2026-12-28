import {describe,it,expect} from 'vitest';
import * as THREE from 'three';
import {EffectParticles,particleEnvelope,type ParticleSpec} from './effectParticles';

const spec:ParticleSpec={count:24,size:.1,color:0xffffff,opacity:.3,gravity:0,
  respawn:p=>p.set(0,1,0),velocity:p=>p.set(1,0,0),recycle:()=>false};
describe('environment effect lifecycles',()=>{
  it('fades individual particles at both lifetime boundaries',()=>{
    expect(particleEnvelope(0,7)).toBe(0);
    expect(particleEnvelope(2,7)).toBe(1);
    expect(particleEnvelope(6.8,7)).toBeLessThan(.2);
    expect(particleEnvelope(7,7)).toBe(0);
  });
  it('starts at emitters, disperses over time and leaves a tail after off',()=>{
    const system=new EffectParticles('fog',spec);
    system.update(1,.1);
    const attr=system.points.geometry.getAttribute('particleAlpha');
    expect(Array.from(attr.array).filter(v=>v>0).length).toBeLessThan(spec.count);
    for(let i=0;i<25;i++)system.update(1,.1);
    expect(system.points.visible).toBe(true);
    system.update(0,.1);
    expect(system.points.visible).toBe(true);
    for(let i=0;i<100;i++)system.update(0,.1);
    expect(system.points.visible).toBe(false);
    system.dispose();
  });
  it('keeps malformed time and intensity from poisoning vertex data',()=>{
    const system=new EffectParticles('snow',spec);
    system.update(Number.NaN,Number.NaN);system.update(4,5);
    const positions=system.points.geometry.getAttribute('position');
    expect(Array.from(positions.array).every(Number.isFinite)).toBe(true);
    expect(system.points.material.depthWrite).toBe(false);
    expect(system.points).toBeInstanceOf(THREE.Points);
    system.dispose();
  });
});
