import { describe, expect, it } from 'vitest';
import { Group } from 'three';
import { StatusLayer } from './statusLayer';
import { createIdleTarget } from './types';

describe('product view diagnostic aids',()=>{
  it('hides circular aids by default without losing underlying fault state',()=>{
    const cabin=new Group(),carrier=new Group(),platform=new Group();
    const layer=new StatusLayer({cabin,carrier,platform},{beacon:{x:1,y:0,z:0},ringRadius:1.95,gauge:{x:1,y:.35,z:.3,height:.7}});
    const status={...createIdleTarget().status,homed:true,busy:true,emergencyActive:true};
    layer.update(status,16);
    expect([...cabin.children,...carrier.children,...platform.children].every(object=>!object.visible)).toBe(true);
    layer.setDiagnostics(true);layer.update(status,16);
    expect([...carrier.children,...platform.children].every(object=>object.visible)).toBe(true);
    layer.setDiagnostics(false);layer.update(status,16);
    expect([...carrier.children,...platform.children].every(object=>!object.visible)).toBe(true);
    expect(status.emergencyActive).toBe(true);
    layer.dispose();
  });
});
