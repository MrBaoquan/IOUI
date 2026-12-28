import {describe,expect,it} from 'vitest';
import {cinematicEase} from './cameraMotion';
describe('cinematic camera easing',()=>{
  it('starts and stops with zero velocity without overshooting',()=>{
    expect(cinematicEase(-1)).toBe(0);expect(cinematicEase(2)).toBe(1);
    let last=0;for(let n=0;n<=100;n++){const x=cinematicEase(n/100);expect(x).toBeGreaterThanOrEqual(last);expect(x).toBeLessThanOrEqual(1);last=x;}
    expect(cinematicEase(.001)).toBeLessThan(.00000002);
    expect(1-cinematicEase(.999)).toBeLessThan(.00000002);
  });
});
