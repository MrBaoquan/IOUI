import * as THREE from 'three';

/** Local brand idle animation; decorative waves never represent telemetry. */
export class BrandScreen {
  readonly texture: THREE.CanvasTexture;
  private readonly canvas = document.createElement('canvas');
  private readonly context: CanvasRenderingContext2D | null;
  private elapsed = 0;
  private lastFrame = -1;

  constructor() {
    this.canvas.width = 1600; this.canvas.height = 600;
    this.context = this.canvas.getContext('2d');
    this.texture = new THREE.CanvasTexture(this.canvas);
    this.texture.colorSpace = THREE.SRGBColorSpace;
    this.update(0);
  }

  update(deltaMs: number): void {
    this.elapsed += Math.max(0, Math.min(deltaMs, 200));
    const frame = Math.floor(this.elapsed / 83);
    if (frame === this.lastFrame || !this.context) return;
    this.lastFrame = frame;
    const ctx=this.context, w=this.canvas.width, h=this.canvas.height, t=this.elapsed/1000;
    const bg=ctx.createLinearGradient(0,0,w,h);
    bg.addColorStop(0,'#07121f');bg.addColorStop(.6,'#132d40');bg.addColorStop(1,'#07121b');
    ctx.fillStyle=bg;ctx.fillRect(0,0,w,h);
    for(let line=0;line<18;line++) {
      ctx.beginPath();
      for(let x=0;x<=w;x+=12) {
        const y=430+Math.sin(x/280+t*.45+line*.13)*42+line*5;
        if(x===0)ctx.moveTo(x,y);else ctx.lineTo(x,y);
      }
      ctx.strokeStyle=`rgba(${line%3===0?'212,179,121':'79,158,184'},${.12+line*.009})`;
      ctx.lineWidth=1.3;ctx.stroke();
    }
    ctx.fillStyle='#d1b37f';ctx.fillRect(120,115,72,4);
    ctx.font='500 25px "Segoe UI", sans-serif';ctx.fillText('ANDA · IMMERSIVE EXPERIENCE',120,170);
    ctx.fillStyle='#eff3f2';ctx.font='600 72px "Microsoft YaHei", sans-serif';
    ctx.fillText('安达创展',120,265);
    ctx.font='400 48px "Microsoft YaHei", sans-serif';ctx.fillText('集成式动感影院播控平台',120,335);
    ctx.fillStyle='#9eafbc';ctx.font='24px "Microsoft YaHei", sans-serif';
    ctx.fillText('沉浸影像  /  动作编排  /  多感官协同',124,390);
    ctx.font='18px "Microsoft YaHei", sans-serif';ctx.fillStyle='#8093a0';
    ctx.fillText('品牌待机动画 · 非设备反馈',120,555);
    this.texture.needsUpdate=true;
  }

  dispose():void {this.texture.dispose();}
}
