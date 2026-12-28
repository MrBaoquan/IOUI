import * as THREE from 'three';

export type ParticleKind = 'water' | 'snow' | 'wind' | 'fog' | 'hot';
export interface ParticleSpec {
  count:number; size:number; color:number; opacity:number; gravity:number;
  respawn:(out:THREE.Vector3)=>void;
  velocity:(out:THREE.Vector3)=>void;
  recycle:(p:THREE.Vector3)=>boolean;
}

// Real-time illustration only. Each effect has its own silhouette, lifetime and flow.
// No textures/downloads, per-frame allocations, or device writes.
const vertex=`
attribute float particleSize;
attribute float particleAlpha;
attribute float particleAngle;
uniform float viewportHeight;
varying float vAlpha;
varying float vAngle;
void main(){
  vec4 mv=modelViewMatrix*vec4(position,1.);
  gl_Position=projectionMatrix*mv;
  gl_PointSize=clamp(particleSize*viewportHeight*.5*projectionMatrix[1][1]/max(.1,-mv.z),1.,300.);
  vAlpha=particleAlpha;vAngle=particleAngle;
}`;
const fragment=`
uniform vec3 tint;
uniform float opacity;
uniform float time;
uniform int kind;
varying float vAlpha;
varying float vAngle;
float hash(vec2 p){return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453);}
float noise(vec2 p){vec2 i=floor(p),f=fract(p);f=f*f*(3.-2.*f);return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x),f.y);}
void main(){
  vec2 p=gl_PointCoord-.5;
  float c=cos(vAngle),s=sin(vAngle);p=mat2(c,-s,s,c)*p;
  float a=0.;
  if(kind==0){ // narrow droplets: bright core, soft spray edge
    a=exp(-dot(p*vec2(12.,2.8),p*vec2(12.,2.8)))*(1.-smoothstep(.32,.5,length(p)));
  }else if(kind==1){ // irregular flake silhouette, not blue glowing balls
    float theta=atan(p.y,p.x);float r=length(p);
    float edge=.23+.065*cos(theta*6.);
    a=(1.-smoothstep(edge-.07,edge+.04,r))*.88;
  }else if(kind==2){ // sparse translucent air streaks
    a=exp(-dot(p*vec2(1.8,22.),p*vec2(1.8,22.)))*(1.-smoothstep(.30,.5,abs(p.x)));
  }else if(kind==3){ // broad broken low mist, no bright circular centre
    vec2 q=p*vec2(1.,1.7);
    float n=.55*noise(p*5.+vec2(time*.12,vAngle))+.3*noise(p*11.-time*.07)+.15*noise(p*23.);
    a=pow(max(0.,1.-dot(q,q)*3.7),1.5)*smoothstep(.18,.68,n);
  }else{ // warm air: quiet wavy ribbon, not orange sparks
    float wave=sin(p.y*15.+time*2.+vAngle)*.065;
    a=exp(-pow((p.x-wave)*22.,2.))*(1.-smoothstep(.24,.5,abs(p.y)))*.45;
  }
  a*=opacity*vAlpha;if(a<.002)discard;
  gl_FragColor=vec4(tint,a);
  #include <tonemapping_fragment>
  #include <colorspace_fragment>
}`;

const durations:Record<ParticleKind,number>={water:2.3,snow:8.5,wind:3.3,fog:7,hot:3.8};
export function particleEnvelope(age:number,lifetime:number):number {
  if(age<0||age>=lifetime)return 0;
  return Math.min(1,age/.35)*Math.min(1,(lifetime-age)/1.2);
}

export class EffectParticles {
  readonly points:THREE.Points<THREE.BufferGeometry,THREE.ShaderMaterial>;
  private readonly positions:Float32Array;
  private readonly velocities:Float32Array;
  private readonly ages:Float32Array;
  private readonly sizes:Float32Array;
  private readonly alphas:Float32Array;
  private readonly angles:Float32Array;
  private readonly strengths:Float32Array;
  private readonly point=new THREE.Vector3();
  private readonly viewport=new THREE.Vector2();
  private elapsed=0;
  private previousLevel=0;
  private tail=1;
  constructor(readonly kind:ParticleKind,private readonly spec:ParticleSpec){
    const n=spec.count;this.positions=new Float32Array(n*3);this.velocities=new Float32Array(n*3);
    this.ages=new Float32Array(n);this.sizes=new Float32Array(n);this.alphas=new Float32Array(n);
    this.angles=new Float32Array(n);this.strengths=new Float32Array(n);
    for(let i=0;i<n;i++){this.ages[i]=-1;this.angles[i]=kind==='fog'||kind==='wind'?0:i*2.399963;}
    const geometry=new THREE.BufferGeometry();
    geometry.setAttribute('position',new THREE.BufferAttribute(this.positions,3).setUsage(THREE.DynamicDrawUsage));
    geometry.setAttribute('particleSize',new THREE.BufferAttribute(this.sizes,1).setUsage(THREE.DynamicDrawUsage));
    geometry.setAttribute('particleAlpha',new THREE.BufferAttribute(this.alphas,1).setUsage(THREE.DynamicDrawUsage));
    geometry.setAttribute('particleAngle',new THREE.BufferAttribute(this.angles,1).setUsage(THREE.DynamicDrawUsage));
    const material=new THREE.ShaderMaterial({vertexShader:vertex,fragmentShader:fragment,uniforms:{
      tint:{value:new THREE.Color(spec.color)},opacity:{value:spec.opacity},time:{value:0},
      viewportHeight:{value:1080},kind:{value:['water','snow','wind','fog','hot'].indexOf(kind)},
    },transparent:true,depthWrite:false,depthTest:true,blending:THREE.NormalBlending});
    this.points=new THREE.Points(geometry,material);this.points.name=`Effect particles: ${kind}`;
    this.points.frustumCulled=false;this.points.visible=false;this.points.renderOrder=kind==='fog'?4:3;
    this.points.onBeforeRender=renderer=>{renderer.getDrawingBufferSize(this.viewport);material.uniforms.viewportHeight.value=this.viewport.y;};
  }
  update(level:number,dt:number):void{
    level=Number.isFinite(level)?THREE.MathUtils.clamp(level,0,1):0;
    dt=Number.isFinite(dt)?THREE.MathUtils.clamp(dt,0,.1):0;
    this.elapsed+=dt;
    const life=durations[this.kind],n=this.ages.length;
    if(level>.02&&this.previousLevel<=.02){
      // Restart at real outlets, stagger emission instead of a synchronous particle burst.
      for(let i=0;i<n;i++)if(this.ages[i]<0)this.ages[i]=-i/n*life-.001;
      this.tail=1;
    }
    if(level<=.02)this.tail*=Math.exp(-dt/(this.kind==='fog'?1.8:.7));else this.tail=1;
    let visible=false;
    for(let i=0;i<n;i++){
      const o=i*3;let age=this.ages[i];
      if(age<0){
        if(level<=.02){this.alphas[i]=0;continue;}
        age+=dt;if(age<0){this.ages[i]=age;this.alphas[i]=0;continue;}
        this.spawn(i,level);age=0;
      }
      this.point.fromArray(this.positions,o);
      if(age>=life||this.spec.recycle(this.point)){
        if(level>.02){this.spawn(i,level);age=0;}else{this.ages[i]=-1;this.alphas[i]=0;continue;}
      }
      age+=dt;this.ages[i]=age;
      this.velocities[o+1]+=this.spec.gravity*dt;
      const sway=this.kind==='snow'?.18*Math.sin(this.elapsed*1.4+i):0;
      this.positions[o]+=(this.velocities[o]+sway)*dt;
      this.positions[o+1]+=this.velocities[o+1]*dt;
      this.positions[o+2]+=(this.velocities[o+2]+sway*.4)*dt;
      this.sizes[i]=this.spec.size*(.68+(i%17)/28)*(this.kind==='fog'?1+1.5*age/life:1);
      const floorFade=this.kind==='snow'||this.kind==='water'?Math.min(1,Math.max(0,this.positions[o+1]-.1)/.35):1;
      this.alphas[i]=particleEnvelope(age,life)*this.strengths[i]*this.tail*floorFade;
      if(this.kind==='snow')this.angles[i]+=dt*(.35+(i%5)*.12);
      visible ||= this.alphas[i]>.003;
    }
    this.previousLevel=level;this.points.visible=visible;
    this.points.material.uniforms.time.value=this.elapsed;
    for(const name of ['position','particleAlpha','particleSize','particleAngle'])this.points.geometry.getAttribute(name).needsUpdate=true;
  }
  private spawn(i:number,level:number):void{
    const o=i*3;this.spec.respawn(this.point);this.point.toArray(this.positions,o);
    this.spec.velocity(this.point);this.point.toArray(this.velocities,o);
    this.strengths[i]=.35+.65*level;
  }
  dispose():void{this.points.removeFromParent();this.points.geometry.dispose();this.points.material.dispose();}
}
