import { describe, expect, it } from 'vitest';
import { Euler, Matrix4, Quaternion, Vector3 } from 'three';
import { PlatformBellows } from './platformBellows';

describe('flexible product enclosure',()=>{
  it('anchors lower edge while following the solved upper frame across forms and poses',()=>{
    const enclosure=new PlatformBellows();
    const geometry=enclosure.mesh.geometry;
    for(const form of ['cinema','pod','auditorium'] as const){
      enclosure.setForm(form);
      const q=new Quaternion().setFromEuler(new Euler(.18,0,-.12));
      const matrix=new Matrix4().compose(new Vector3(0,1.72,0),q,new Vector3(1,1,1));
      enclosure.update(matrix);
      expect(enclosure.mesh.geometry).toBe(geometry);
      const positions=geometry.getAttribute('position');
      expect(positions.getY(0)).toBeCloseTo(.88);
      const hx=form==='cinema'?1.25:1.07,hz=form==='cinema'?1.12:form==='pod'?.73:.57;
      const top=new Vector3(-hx,-.09,-hz).applyMatrix4(matrix);
      expect(positions.getX(48)).toBeCloseTo(top.x);
      expect(positions.getY(48)).toBeCloseTo(top.y);
      expect(positions.getZ(48)).toBeCloseTo(top.z);
      expect(Array.from(positions.array).every(Number.isFinite)).toBe(true);
    }
    enclosure.dispose();
  });
});
