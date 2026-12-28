import * as THREE from 'three';

/** Combine repeated opaque static parts without changing their transforms or materials. */
export function instanceStaticMeshes(root:THREE.Group):{before:number;after:number} {
  root.updateMatrixWorld(true);
  const inverse=root.matrixWorld.clone().invert();
  const groups=new Map<string,THREE.Mesh[]>();let before=0;
  root.traverse(object=>{
    if(!(object instanceof THREE.Mesh)||object instanceof THREE.InstancedMesh)return;
    before++;
    if(Array.isArray(object.material)||object.material.transparent)return;
    const key=`${object.geometry.uuid}:${object.material.uuid}`;
    const list=groups.get(key)??[];list.push(object);groups.set(key,list);
  });
  let after=before;
  for(const meshes of groups.values()){
    if(meshes.length<2)continue;
    const first=meshes[0];
    const batch=new THREE.InstancedMesh(first.geometry,first.material,meshes.length);
    batch.name=`Static batch: ${first.name||first.geometry.type}`;
    batch.castShadow=first.castShadow;batch.receiveShadow=first.receiveShadow;
    const matrix=new THREE.Matrix4();
    meshes.forEach((mesh,index)=>{matrix.multiplyMatrices(inverse,mesh.matrixWorld);batch.setMatrixAt(index,matrix);mesh.removeFromParent();});
    batch.instanceMatrix.needsUpdate=true;batch.computeBoundingSphere();root.add(batch);
    after-=meshes.length-1;
  }
  return {before,after};
}
