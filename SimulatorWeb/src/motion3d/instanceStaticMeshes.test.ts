import {describe,it,expect} from 'vitest';
import * as THREE from 'three';
import {instanceStaticMeshes} from './instanceStaticMeshes';
describe('static geometry batching',()=>{
  it('preserves world bounds under nested transforms and shares geometry',()=>{
    const root=new THREE.Group();root.position.set(2,0,3);
    const geo=new THREE.BoxGeometry(),mat=new THREE.MeshStandardMaterial();
    for(let i=0;i<20;i++){const group=new THREE.Group();group.position.set(i,1,i/2);group.rotation.y=.2;
      const mesh=new THREE.Mesh(geo,mat);mesh.position.y=.4;group.add(mesh);root.add(group);}
    const before=new THREE.Box3().setFromObject(root);const result=instanceStaticMeshes(root);
    const after=new THREE.Box3().setFromObject(root);
    expect(result).toEqual({before:20,after:1});
    expect(before.min.distanceTo(after.min)).toBeLessThan(.00001);
    expect(before.max.distanceTo(after.max)).toBeLessThan(.00001);
    expect(root.children.find(x=>x instanceof THREE.InstancedMesh)).toBeDefined();
  });
});
