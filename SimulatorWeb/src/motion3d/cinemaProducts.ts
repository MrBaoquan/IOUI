import * as THREE from 'three';
import { RoundedBoxGeometry } from 'three/examples/jsm/geometries/RoundedBoxGeometry.js';
import { createCinemaSeat } from './cinemaSeat';
import { instanceStaticMeshes } from './instanceStaticMeshes';

export type EquipmentForm = 'cinema' | 'pod' | 'auditorium';
export const AUDITORIUM_ROWS = [-2.6, -0.45, 1.70, 3.85] as const;
export const AUDITORIUM_BLOCKS = [-3.55, 0, 3.55] as const;
export const SEAT_PITCH = 0.78;
export const ROW_RISE = 0.22;
export const AUDITORIUM_DECK_Y = 1.49;
type Track = <T extends { dispose(): void }>(resource: T) => T;

/** Product exterior, independent of the actuator solver and channel mapping. Metres. */
export class CinemaProducts {
  readonly ride = new THREE.Group();
  readonly pod = new THREE.Group();
  readonly liveRow = new THREE.Group();
  readonly auditorium = new THREE.Group();
  readonly skirts = new THREE.Group();
  readonly restraints: THREE.Group[] = [];
  private readonly resources: Array<{ dispose(): void }> = [];
  private batched=false;
  batchStatic():void {if(!this.batched){instanceStaticMeshes(this.auditorium);this.batched=true;}}

  constructor() {
    const track: Track = resource => { this.resources.push(resource); return resource; };
    const mat = (color:number,roughness=.5,metalness=.1) => track(new THREE.MeshStandardMaterial({color,roughness,metalness}));
    const shell=mat(0xd4d1c6,.32,.25), dark=mat(0x171d26,.6,.25), bronze=mat(0xb19769,.36,.7);
    const carpet=mat(0x302d35,.99), black=mat(0x090e14,.85), vent=mat(0x53616e,.45,.6);
    const light=track(new THREE.MeshStandardMaterial({color:0xe8c58b,emissive:0xf1b96c,emissiveIntensity:1.1}));
    const geometries=new Map<string,THREE.BufferGeometry>();
    const block=(parent:THREE.Group,w:number,h:number,d:number,material:THREE.Material,x:number,y:number,z:number,r=.025)=>{
      const key=[w,h,d,r].join(',');
      if(!geometries.has(key))geometries.set(key,track(new RoundedBoxGeometry(w,h,d,2,Math.min(r,w/3,h/3,d/3))));
      const mesh=new THREE.Mesh(geometries.get(key)!,material);mesh.position.set(x,y,z);parent.add(mesh);return mesh;
    };
    const seat=createCinemaSeat(track);
    const addSeat=(parent:THREE.Group,x:number,y:number,z:number)=>{
      const copy=seat.clone(true);copy.position.set(x,y,z);parent.add(copy);return copy;
    };
    const badge=(parent:THREE.Group,text:string,w:number,x:number,y:number,z:number)=>{
      // Tests retain geometry without requesting a browser-only canvas implementation.
      if(typeof navigator==='undefined'||/jsdom/i.test(navigator.userAgent))return;
      const canvas=document.createElement('canvas');canvas.width=768;canvas.height=96;
      const ctx=canvas.getContext('2d');if(!ctx)return;
      ctx.fillStyle='#131c27';ctx.fillRect(0,0,768,96);ctx.fillStyle='#dbc190';
      ctx.font='500 31px "Microsoft YaHei", sans-serif';ctx.textAlign='center';ctx.fillText(text,384,60);
      const texture=track(new THREE.CanvasTexture(canvas));texture.colorSpace=THREE.SRGBColorSpace;
      const material=track(new THREE.MeshBasicMaterial({map:texture}));
      const plaque=new THREE.Mesh(track(new THREE.PlaneGeometry(w,w/8)),material);
      plaque.position.set(x,y,z);plaque.rotation.y=Math.PI;parent.add(plaque);
    };
    const restraint=(parent:THREE.Group,width:number,z:number)=>{
      const pivot=new THREE.Group();pivot.position.set(0,.58,z+.28);parent.add(pivot);
      for(const x of [-width/2,width/2])block(pivot,.035,.035,.48,bronze,x,0,-.24,.012);
      block(pivot,width+.05,.065,.065,dark,0,0,-.48,.024);
      this.restraints.push(pivot);
    };
    // Six-seat simulator: two upholstered rows, formed side panels, toe guards and rear fascia.
    this.ride.name='Six-seat finished ride module';
    block(this.ride,2.70,.20,2.65,dark,0,.02,0,.09);
    block(this.ride,2.60,.045,2.55,carpet,0,.135,0,.03);
    for(const z of [-.68,.68]) {
      const rise=z>0?.18:0;
      if(rise)block(this.ride,2.42,rise,1.20,dark,0,.16+rise/2,z,.035);
      for(const x of [-SEAT_PITCH,0,SEAT_PITCH])addSeat(this.ride,x,.16+rise,z);
      restraint(this.ride,2.12,z);
      this.restraints[this.restraints.length-1].position.y+=rise;
    }
    for(const side of [-1,1]) {
      block(this.ride,.13,.42,2.55,shell,side*1.29,.30,0,.06);
      block(this.ride,.022,.026,2.22,bronze,side*1.365,.40,0,.006);
      for(let i=0;i<9;i++)block(this.ride,.008,.10,.045,vent,side*1.36,.25,-.70+i*.16,.002);
    }
    block(this.ride,2.45,.28,.12,shell,0,.25,1.27,.04);
    block(this.ride,2.35,.025,.025,light,0,.145,-1.32,.006);
    badge(this.ride,'ANDA  /  MULTISENSORY RIDE',1.8,0,.29,1.335);

    // Single seat VR product, including sculpted cheeks and a tethered headset dock.
    this.pod.name='Single-seat VR experience pod';
    block(this.pod,1.64,.23,1.85,dark,0,.02,0,.10);
    const podSeat=addSeat(this.pod,0,.14,.06);podSeat.scale.setScalar(1.2);
    for(const side of [-1,1]) {
      block(this.pod,.21,.70,1.55,shell,side*.69,.47,.02,.10);
      block(this.pod,.025,.045,1.22,bronze,side*.81,.47,.01,.009);
      block(this.pod,.18,.11,.26,dark,side*.69,.86,-.40,.035);
    }
    block(this.pod,.40,.19,.20,black,.68,.99,-.37,.07).rotation.y=-.22;
    block(this.pod,.31,.10,.012,vent,.68,1.01,-.48,.025);
    block(this.pod,1.32,.40,.17,shell,0,.37,.78,.06);
    badge(this.pod,'ANDA  /  VR MOTION',1.1,0,.40,.875);
    restraint(this.pod,1.05,.05);

    // Active three-seat row uses the same moving frame; surrounding rows stay static examples.
    this.liveRow.name='Signal-connected three-seat row';
    block(this.liveRow,2.56,.18,1.34,dark,0,.02,0,.06);
    for(const x of [-SEAT_PITCH,0,SEAT_PITCH])addSeat(this.liveRow,x,.12,0);
    block(this.liveRow,2.40,.025,.025,light,0,.13,.65,.006);
    badge(this.liveRow,'信号接入座椅组  /  SIMULATOR-1',2.15,0,.34,.67);

    // Finished service plinth keeps the mechanism inspectable above its protective lower housing.
    this.skirts.name='Protective lower service housing';
    for(const side of [-1,1]) {
      block(this.skirts,.075,.70,2.40,dark,side*1.48,.61,0,.03);
      block(this.skirts,.010,.035,2.12,bronze,side*1.522,.80,0,.006);
      for(let i=0;i<10;i++)block(this.skirts,.01,.15,.045,vent,side*1.524,.55,-.85+i*.18,.003);
    }
    for(const z of [-1.17,1.17])block(this.skirts,2.96,.68,.075,dark,0,.60,z,.03);

    this.auditorium.name='Tiered 36-seat auditorium / static layout examples';
    // Four rows of nine seats, two 0.99m longitudinal aisles and perimeter circulation.
    AUDITORIUM_ROWS.forEach((z,row)=>{
      const deckY=AUDITORIUM_DECK_Y+row*ROW_RISE;
      for(const x of AUDITORIUM_BLOCKS) {
        // Front centre is an open mechanism well, not a solid tier through the moving base.
        if(row!==0||x!==0)block(this.auditorium,2.65,deckY,2.15,carpet,x,deckY/2,z+.35,.012);
        block(this.auditorium,2.58,.018,.025,light,x,deckY+.009,z-.70,.004);
        // Front centre is reserved for the real signal-connected row.
        if(row!==0||x!==0) {
          const module=new THREE.Group();module.name=`Static seating example ${row+1}:${x}`;
          module.position.set(x,deckY,z);this.auditorium.add(module);
          block(module,2.50,.18,1.30,dark,0,.07,0,.05);
          for(const sx of [-SEAT_PITCH,0,SEAT_PITCH])addSeat(module,sx,.17,0);
          badge(module,`${String.fromCharCode(65+row)}排  /  布置示意`,1.5,0,.40,.68);
        }
      }
    });
    // Rear service fascia closes the riser structure with regular inspection panels.
    for(const x of AUDITORIUM_BLOCKS) {
      block(this.auditorium,2.65,2.08,.10,dark,x,1.04,5.31,.015);
      for(const sx of [-.86,0,.86]) {
        block(this.auditorium,.79,1.20,.025,vent,x+sx,1.07,5.375,.018);
        block(this.auditorium,.76,1.16,.027,dark,x+sx,1.07,5.39,.016);
        block(this.auditorium,.035,.12,.028,bronze,x+sx+.28,1.07,5.41,.008);
      }
      block(this.auditorium,2.52,.022,.025,light,x,2.12,5.38,.005);
    }
    for(const aisleX of [-1.775,1.775,-5.50,5.50]) {
      // Entry approach to front deck, then shallow inter-row steps along the full auditorium.
      for(let i=0;i<10;i++) {
        const h=AUDITORIUM_DECK_Y*(i+1)/10;
        block(this.auditorium,.90,h,.29,dark,aisleX,h/2,-6.10+i*.29,.006);
        block(this.auditorium,.83,.015,.025,light,aisleX,h+.008,-6.10+i*.29+.13,.004);
      }
      for(let row=0;row<4;row++)for(let step=0;step<2;step++) {
        const h=AUDITORIUM_DECK_Y+row*ROW_RISE+step*ROW_RISE/2;
        const z=-3.01+row*2.15+step*1.075;
        block(this.auditorium,.90,h,1.075,dark,aisleX,h/2,z,.006);
        block(this.auditorium,.80,.015,.025,light,aisleX,h+.008,z-.51,.004);
      }
    }
    // Side loudspeakers, acoustic grille cloth and stand-off mounts are aligned to each row.
    for(const side of [-1,1])for(const z of [-3.1,1.1,5.2]) {
      const speaker=block(this.auditorium,.30,.62,.43,dark,side*7.55,3.35,z,.045);
      speaker.rotation.z=side*.08;
      block(this.auditorium,.012,.53,.35,black,side*7.38,3.35,z,.015);
      block(this.auditorium,.18,.13,.20,vent,side*7.80,3.35,z,.012);
    }
    [this.ride,this.pod,this.liveRow,this.auditorium,this.skirts].forEach(group=>group.traverse(object=>{
      if(object instanceof THREE.Mesh){object.castShadow=true;object.receiveShadow=true;}
    }));
    this.setForm('cinema');
  }

  setForm(form:EquipmentForm):void {
    this.ride.visible=form==='cinema';this.pod.visible=form==='pod';
    this.liveRow.visible=form==='auditorium';this.auditorium.visible=form==='auditorium';
    this.skirts.visible=form!=='auditorium';
  }
  dispose():void {
    this.auditorium.traverse(object=>{if(object instanceof THREE.InstancedMesh)object.dispose();});
    this.resources.forEach(resource=>resource.dispose());this.resources.length=0;
  }
}
