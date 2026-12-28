/** Exact critically damped response to a held sample; position AND velocity stay continuous. */
export class MotionSmoother {
  private velocity = new Map<string,number>();
  step(key:string,current:number,target:number,dtMs:number):number {
    if(!Number.isFinite(target))return current;
    const dt=Math.max(0,Math.min(dtMs,100))/1000;
    const omega=24;
    const v=this.velocity.get(key)??0, offset=current-target;
    const c=v+omega*offset, decay=Math.exp(-omega*dt);
    this.velocity.set(key,(v-omega*c*dt)*decay);
    return target+(offset+c*dt)*decay;
  }
}

/** Time-based bounded vibration, not frame-rate-dependent random translation. Maximum 1.5mm. */
export function vibrationOffset(timeMs:number,level:number):readonly[number,number,number]{
  const t=timeMs/1000,amp=.0015*Math.max(0,Math.min(1,level));
  if(!amp)return [0,0,0];
  return [amp*.45*Math.sin(t*Math.PI*2*11),amp*Math.sin(t*Math.PI*2*13),amp*.35*Math.sin(t*Math.PI*2*9+.6)];
}
