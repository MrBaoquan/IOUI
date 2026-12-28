import * as THREE from 'three';

/** Flexible visual enclosure. Follows the solved upper frame; never changes actuator kinematics. */
export class PlatformBellows {
  readonly mesh: THREE.Mesh;
  private readonly geometry = new THREE.BufferGeometry();
  private readonly material = new THREE.MeshStandardMaterial({color:0x252a30,roughness:.92,side:THREE.DoubleSide});
  private readonly positions = new Float32Array(13*4*3);
  private topHalfX=1.25;
  private topHalfZ=1.12;
  private readonly point=new THREE.Vector3();

  constructor(){
    const indices:number[]=[];
    for(let ring=0;ring<12;ring++)for(let side=0;side<4;side++){
      const a=ring*4+side,b=ring*4+(side+1)%4,c=(ring+1)*4+side,d=(ring+1)*4+(side+1)%4;
      indices.push(a,c,b,b,c,d);
    }
    this.geometry.setIndex(indices);
    this.geometry.setAttribute('position',new THREE.BufferAttribute(this.positions,3));
    this.mesh=new THREE.Mesh(this.geometry,this.material);
    this.mesh.name='Flexible rectangular motion enclosure';
    this.mesh.castShadow=true;this.mesh.receiveShadow=true;this.mesh.frustumCulled=false;
  }

  setForm(form:'cinema'|'pod'|'auditorium'):void {
    this.topHalfX=form==='cinema'?1.25:1.07;
    this.topHalfZ=form==='cinema'?1.12:form==='pod'?.73:.57;
  }

  update(upperMatrix:THREE.Matrix4):void {
    const signs=[[-1,-1],[1,-1],[1,1],[-1,1]];
    for(let ring=0;ring<=12;ring++){
      const t=ring/12, fold=ring%2===0?0:.045;
      signs.forEach(([sx,sz],corner)=>{
        this.point.set(sx*this.topHalfX,-.09,sz*this.topHalfZ).applyMatrix4(upperMatrix);
        const at=(ring*4+corner)*3;
        this.positions[at]=sx*1.37*(1-t)+this.point.x*t+sx*fold;
        this.positions[at+1]=.88*(1-t)+this.point.y*t;
        this.positions[at+2]=sz*.96*(1-t)+this.point.z*t+sz*fold;
      });
    }
    this.geometry.attributes.position.needsUpdate=true;
    this.geometry.computeVertexNormals();
  }
  dispose():void{this.geometry.dispose();this.material.dispose();}
}
