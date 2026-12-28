import {describe,expect,it} from 'vitest';
import {MotionSmoother,vibrationOffset} from './motionSmoothing';

describe('motion continuity',()=>{
  it('reduces speed ripple on 20Hz samples without increasing ramp lag',()=>{
    const smoother=new MotionSmoother();let old=0,next=0,oldV=0,nextV=0;
    let oldAccel=0,nextAccel=0;const dt=1000/60;
    for(let frame=0;frame<600;frame++){
      const t=frame*dt,target=Math.floor(t/50)*.05;
      const a=old+(target-old)*(1-Math.exp(-dt/90));
      const b=smoother.step('z',next,target,dt);
      const av=(a-old)/(dt/1000),bv=(b-next)/(dt/1000);
      if(frame>60){oldAccel+=(av-oldV)**2;nextAccel+=(bv-nextV)**2;}
      old=a;next=b;oldV=av;nextV=bv;
    }
    console.log(JSON.stringify({metric:'20Hz ramp velocity ripple',baselineRms:Math.sqrt(oldAccel/539),revisedRms:Math.sqrt(nextAccel/539),baselineLag:9.95-old,revisedLag:9.95-next}));
    expect(nextAccel).toBeLessThan(oldAccel*.15);
    expect(9.95-next).toBeLessThan(9.95-old+.01);
  });
  it('settles to a held command and is stable across render rates',()=>{
    for(const fps of [30,60,120]){
      const smooth=new MotionSmoother();let x=0,last=0;
      for(let f=0;f<fps;f++){x=smooth.step('x',x,30,1000/fps);expect(x).toBeGreaterThanOrEqual(last-1e-10);expect(x).toBeLessThanOrEqual(30.00001);last=x;}
      expect(x).toBeCloseTo(30,5);
    }
  });
  it('keeps vibration bounded and reproducible across frame rates',()=>{
    expect(vibrationOffset(1000,1)).toEqual(vibrationOffset(1000,1));
    for(let t=0;t<2000;t+=5)expect(Math.max(...vibrationOffset(t,1).map(Math.abs))).toBeLessThanOrEqual(.0015);
    expect(vibrationOffset(100,0)).toEqual([0,0,0]);
  });
});
