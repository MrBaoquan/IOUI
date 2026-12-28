import * as THREE from 'three';
import { RoundedBoxGeometry } from 'three/examples/jsm/geometries/RoundedBoxGeometry.js';
import { VENUE } from './venueConfig';

export type InteriorStyle = 'walnut' | 'champagne' | 'midnight';

/** Cutaway interior. Furniture stays outside the central motion/door envelope. Metres. */
export class PremiumInterior {
  readonly group = new THREE.Group();
  private readonly styleDetails = { walnut: new THREE.Group(), champagne: new THREE.Group(), midnight: new THREE.Group() };
  readonly ceiling = new THREE.Group();
  private themeMaterials: THREE.MeshStandardMaterial[] = [];
  private readonly lounge = new THREE.Group();
  private readonly resources: Array<{ dispose(): void }> = [];

  constructor() {
    this.group.name = 'Premium experience lounge';
    this.group.add(this.ceiling);
    const mat = (color: number, roughness = 0.8, metalness = 0) => this.track(new THREE.MeshStandardMaterial({ color, roughness, metalness }));
    // Small deterministic material maps add grain without external assets or downloads.
    const surface = (kind: 'wood' | 'fabric') => {
      const size=128; const data=new Uint8Array(size*size*4);
      for(let y=0;y<size;y++)for(let x=0;x<size;x++) {
        const noise=((x*73856093 ^ y*19349663)>>>0)%97/97;
        const value=kind==='wood' ? 218+18*Math.sin(x*0.55+Math.sin(y*0.06)*1.4)+noise*14 : 224+((x+y)%2)*14+noise*14;
        const at=(y*size+x)*4; data[at]=data[at+1]=data[at+2]=Math.min(255,value);data[at+3]=255;
      }
      const texture=this.track(new THREE.DataTexture(data,size,size,THREE.RGBAFormat));
      texture.wrapS=texture.wrapT=THREE.RepeatWrapping;
      texture.repeat.set(kind==='wood'?2:12,kind==='wood'?1:12);
      texture.colorSpace=THREE.SRGBColorSpace;texture.needsUpdate=true;return texture;
    };
    const walnut = mat(0x5a3928, 0.64);
    walnut.map=surface('wood');
    const oakEdge = mat(0x886345, 0.65);
    const acoustic = mat(0x333e49, 0.98);
    const stone = mat(0x8c887c, 0.63);
    const bronze = mat(0x8c714b, 0.32, 0.78);
    const charcoal = mat(0x171c24, 0.6, 0.25);
    const fabric = mat(0x9c9685, 0.96);
    fabric.map=surface('fabric');
    const pillow = mat(0x465c60, 1);
    const carpet = mat(0x575954, 1);
    carpet.map=fabric.map;
    const leaf = mat(0x344d3a, 0.95);
    const lamp = this.track(new THREE.MeshStandardMaterial({ color: 0xffdfad, emissive: 0xffc782, emissiveIntensity: 2.5 }));
    this.themeMaterials = [walnut, oakEdge, acoustic, stone, bronze, fabric, pillow, carpet, lamp];
    const geometries = new Map<string, THREE.BufferGeometry>();
    const box = (w: number, h: number, d: number, radius = 0) => {
      const key = [w, h, d, radius].join(',');
      if (!geometries.has(key)) geometries.set(key, this.track(radius ? new RoundedBoxGeometry(w, h, d, 2, radius) : new THREE.BoxGeometry(w, h, d)));
      return geometries.get(key)!;
    };
    const add = (geometry: THREE.BufferGeometry, material: THREE.Material, x: number, y: number, z: number, name = '') => {
      const mesh = new THREE.Mesh(geometry, material);
      mesh.position.set(x, y, z); mesh.name = name; parent.add(mesh); return mesh;
    };
    let parent: THREE.Group = this.group;
    const block = (w: number, h: number, d: number, material: THREE.Material, x: number, y: number, z: number, radius = 0) => add(box(w,h,d,radius),material,x,y,z);

    // Left acoustic wall: single-sided interior faces make exterior orbit a natural cutaway.
    const wallPlane = this.track(new THREE.PlaneGeometry(19.6, VENUE.height-.2));
    const wall = add(wallPlane, acoustic, -7.98, VENUE.height/2, 0);
    wall.rotation.y = Math.PI / 2;
    for (const z of [-8.5, -6.8, -5.1, -3.4, -1.7, 0, 1.7, 3.4, 5.1, 6.8, 8.5]) {
      block(0.11, 3.5, 1.48, walnut, -7.9, 2.05, z);
      // Narrow battens give the timber a directional grain and precise rhythm.
      for (let n=0;n<8;n++) block(0.04,3.38,0.018,oakEdge,-7.83,2.05,z-0.63+n*0.18);
      block(0.025,0.025,1.35,lamp,-7.79,3.85,z);
    }
    // Low right boundary preserves an unobstructed inspection view of the machinery.
    block(0.20,0.48,19.6,charcoal,7.92,0.24,0);
    block(0.025,0.025,19.4,lamp,7.80,0.48,0);

    // Screen surround and shallow stage: a dark architectural frame, not a luminous box.
    block(15.5,0.16,0.55,walnut,0,0.08,-9.58);
    for(const x of [-7.55,7.55]) {
      block(0.32,4.5,0.40,walnut,x,2.5,-9.55);
      block(0.035,4.2,0.035,lamp,x-Math.sign(x)*0.18,2.5,-9.32);
    }
    block(15.5,0.26,0.4,walnut,0,4.85,-9.55);

    const ceilingBlock = (...args: Parameters<typeof block>) => {
      const mesh = block(...args); this.ceiling.add(mesh); return mesh;
    };
    // Floating perimeter soffit keeps the centre open for overhead inspection.
    for(const x of [-7.54,7.54]) {
      ceilingBlock(0.72,0.20,19.1,charcoal,x,5.03,0);
      ceilingBlock(0.04,0.025,18.8,lamp,x-Math.sign(x)*0.36,4.91,0);
    }
    for(const z of [-9.35,9.35]) {
      ceilingBlock(14.4,0.20,0.62,charcoal,0,5.03,z);
      ceilingBlock(14.1,0.025,0.035,lamp,0,4.91,z-Math.sign(z)*0.32);
    }
    // Raise the entire connected soffit assembly; technical rafts use VENUE height separately.
    this.ceiling.position.y=VENUE.height-5.2;

    // Integrated technical pilasters support functional emitters at the wall line.
    for (const side of [-1,1]) for (const z of [-2,2]) {
      block(0.30,3.8,1.15,charcoal,side*7.80,1.9,z);
      block(0.025,3.45,0.025,bronze,side*7.63,1.9,z-0.55);
      block(0.025,3.45,0.025,bronze,side*7.63,1.9,z+0.55);
    }
    const lounge=this.lounge;lounge.name='Waiting lounge zone';lounge.position.set(2.2,0,2.6);this.group.add(lounge);
    parent=lounge;

    // Waiting lounge in the right rear corner, separated from the moving carrier aisle.
    block(2.85,0.018,3.0,carpet,3.85,0.012,4.65,0.025).name='Waiting area rug';
    const sofa = new THREE.Group(); sofa.name = 'Waiting sofa'; sofa.position.set(4.48,0,4.55); parent.add(sofa);
    const sofaPart=(w:number,h:number,d:number,m:THREE.Material,x:number,y:number,z:number,r=0.04)=>{
      const mesh=new THREE.Mesh(box(w,h,d,r),m);mesh.position.set(x,y,z);sofa.add(mesh);
    };
    sofaPart(0.86,0.25,2.45,charcoal,0,0.23,0);
    sofaPart(0.72,0.20,2.25,fabric,-0.05,0.43,0,0.08);
    sofaPart(0.22,0.70,2.45,fabric,0.34,0.65,0,0.07);
    for(const z of [-1.13,1.13])sofaPart(0.86,0.4,0.18,fabric,0,0.63,z,0.06);
    for(const z of [-0.72,0.72])sofaPart(0.18,0.36,0.42,pillow,0.12,0.72,z,0.06);
    const tableGeo=this.track(new THREE.CylinderGeometry(0.47,0.47,0.055,48));
    add(tableGeo,stone,3.25,0.48,4.6,'Lounge coffee table');
    add(this.track(new THREE.CylinderGeometry(0.17,0.23,0.44,32)),bronze,3.25,0.23,4.6);
    block(0.20,0.025,0.27,charcoal,3.30,0.523,4.57,0.008);
    const cupGeo=this.track(new THREE.CylinderGeometry(0.045,0.035,0.08,20));
    add(cupGeo,stone,3.1,0.55,4.75);

    parent=this.group;
    // Console at the rear only; no ornamental objects inside the machinery envelope.
    block(2.0,0.75,0.38,walnut,0.25,0.4,9.28,0.025);
    block(2.06,0.045,0.42,stone,0.25,0.80,9.28,0.012);
    for(const x of [-0.5,1.0])block(0.02,0.55,0.025,bronze,x,0.4,9.07);
    // Sculptural planter: confined to the lounge perimeter, no water/snow emitter interference.
    add(this.track(new THREE.CylinderGeometry(0.25,0.18,0.48,32)),stone,6.95,0.24,5.25);
    const leafGeo=this.track(new THREE.SphereGeometry(1,12,8));
    for(let i=0;i<9;i++) {
      const angle=i*2.4;
      const frond=add(leafGeo,leaf,6.95+Math.cos(angle)*0.14,0.94+(i%3)*0.15,5.25+Math.sin(angle)*0.14);
      frond.scale.set(0.055,0.5,0.16);frond.rotation.z=Math.cos(angle)*0.55;frond.rotation.x=Math.sin(angle)*0.45;
    }
    // Distinct architectural accents, not just material recolouring.
    for (const detail of Object.values(this.styleDetails)) this.group.add(detail);
    parent=this.styleDetails.champagne;
    for(const side of [-1,1]) {
      // Pleated acoustic drapery beside the screen, clear of the projection surface.
      for(let i=0;i<9;i++) {
        const pleat=block(0.10,4.2,0.13,fabric,side*(7.02+i*0.07),2.45,-9.25);
        pleat.position.z += (i%2)*0.05;
      }
      block(0.8,0.055,0.28,bronze,side*7.32,4.58,-9.25);
    }
    parent=this.styleDetails.midnight;
    for(const side of [-1,1])for(const z of [-6,-2,2,6]) {
      const fin=block(0.055,3.4,0.07,lamp,side*7.57,2.25,z);
      fin.rotation.x=0.10;
    }
    parent=this.styleDetails.walnut;
    for(const x of [-6.5,6.5])block(0.05,3.9,0.06,bronze,x,2.45,-9.20);
    this.setStyle('walnut');
    parent=this.group;
    // Real warm fill lights, limited to two non-shadow lights for a predictable render budget.
    for(const z of [-3.5,4.5]) {
      const light=new THREE.PointLight(0xffd5a0,16,9,2);
      light.position.set(-3.7,3.7,z);this.group.add(light);
    }
    this.group.traverse(object=>{if(object instanceof THREE.Mesh){object.castShadow=true;object.receiveShadow=true;}});
  }

  setStyle(style: InteriorStyle): void {
    Object.entries(this.styleDetails).forEach(([key,group])=>group.visible=key===style);
    const palettes: Record<InteriorStyle, number[]> = {
      walnut: [0x5a3928,0x886345,0x333e49,0x8c887c,0x8c714b,0x9c9685,0x465c60,0x575954,0xffdfad],
      champagne: [0x807467,0xab9472,0x38343a,0xb6b0a1,0xb99b62,0xb1a591,0x634e58,0x655b5a,0xffe5bb],
      midnight: [0x233746,0x486477,0x152433,0x657887,0x768f9d,0x6c8190,0x244a61,0x283b4b,0xb7dce9],
    };
    this.themeMaterials.forEach((material,index)=>material.color.setHex(palettes[style][index]));
    const lamp=this.themeMaterials[8];lamp.emissive.setHex(style==='midnight'?0x8bc9e8:0xffc782);
  }

  private track<T extends { dispose(): void }>(resource:T):T {this.resources.push(resource);return resource;}
  setAuditorium(enabled:boolean):void {this.lounge.visible=!enabled;}
  dispose():void {this.resources.forEach(resource=>resource.dispose());this.resources.length=0;}
}
