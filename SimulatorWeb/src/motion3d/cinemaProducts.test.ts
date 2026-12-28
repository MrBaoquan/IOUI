import { describe, expect, it } from 'vitest';
import { Box3, Mesh } from 'three';
import { CinemaProducts, AUDITORIUM_BLOCKS, AUDITORIUM_ROWS } from './cinemaProducts';

describe('cinema product installation',()=>{
  it('reduces static auditorium draws while keeping the same world bounds',()=>{
    const products=new CinemaProducts();
    const bounds=new Box3().setFromObject(products.auditorium);
    const count=()=>{let n=0;products.auditorium.traverse(o=>{if(o instanceof Mesh)n++;});return n;};
    const before=count();products.batchStatic();const after=count();
    const actual=new Box3().setFromObject(products.auditorium);
    expect(after).toBeLessThan(before*.25);
    expect(bounds.min.distanceTo(actual.min)).toBeLessThan(.00001);
    expect(bounds.max.distanceTo(actual.max)).toBeLessThan(.00001);
    console.log(JSON.stringify({metric:'static auditorium mesh submissions',before,after}));
    products.dispose();
  });
  it('provides 33 static seats and reserves the front centre three for the connected platform',()=>{
    const products=new CinemaProducts();
    const examples=products.auditorium.children.filter(child=>child.name.startsWith('Static seating example'));
    expect(examples).toHaveLength(11);
    expect(examples.flatMap(group=>group.children.filter(child=>child.name==='Upholstered cinema recliner'))).toHaveLength(33);
    expect(products.liveRow.children.filter(child=>child.name==='Upholstered cinema recliner')).toHaveLength(3);
    for(const group of examples){
      const bounds=new Box3().setFromObject(group);
      expect(bounds.max.x-bounds.min.x).toBeLessThan(2.65);
      expect(bounds.max.z-bounds.min.z).toBeLessThan(1.5);
      expect(bounds.max.y).toBeLessThan(4.1);
    }
    expect(AUDITORIUM_BLOCKS[1]-AUDITORIUM_BLOCKS[0]-2.65).toBeGreaterThanOrEqual(.89);
    expect(AUDITORIUM_ROWS[1]-AUDITORIUM_ROWS[0]-1.5).toBeGreaterThan(.6);
    products.dispose();
  });
  it('switches products without replacing geometries or moving static examples',()=>{
    const products=new CinemaProducts();
    const before=products.auditorium.children.map(child=>[child.uuid,child.position.toArray()]);
    products.setForm('auditorium');expect(products.liveRow.visible).toBe(true);expect(products.ride.visible).toBe(false);
    products.setForm('pod');expect(products.pod.visible).toBe(true);expect(products.auditorium.visible).toBe(false);
    products.setForm('auditorium');
    expect(products.auditorium.children.map(child=>[child.uuid,child.position.toArray()])).toEqual(before);
    products.dispose();
  });
});
