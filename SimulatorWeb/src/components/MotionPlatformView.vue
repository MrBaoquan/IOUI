<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue';
import type { SimulatorIoSnapshot, SimulatorMotionSnapshot } from '../types';
import { motionTargetFromSnapshot } from '../motion3d/motionTarget';
import { createIdleTarget, EFFECT_KEYS, type EffectKey, type MotionViewTarget } from '../motion3d/types';
import { motionConfigFromCapabilities, type MotionConfig } from '../motionConfig';
import { FrameMetrics } from '../motion3d/frameMetrics';
import type { InteriorStyle } from '../motion3d/premiumInterior';
import type { VenueMode } from '../motion3d/venueConfig';
import type { RoomLayout } from '../motion3d/roomLayer';
import type { EquipmentForm, CameraPreset, ScenePreset, RenderQuality, PlatformScene } from '../motion3d/platformScene';

const props = defineProps<{
  io: SimulatorIoSnapshot | null;
  motion?: SimulatorMotionSnapshot | null;
  capabilities?: unknown;
}>();

const EFFECT_LABELS: Record<EffectKey, string> = {
  water: '喷水',
  snow: '飘雪',
  wind: '风效',
  fog: '雾效',
  hot: '热风',
  light: '闪电',
  vibrate: '震动',
};

const canvasRef = ref<HTMLCanvasElement | null>(null);
const status = ref<'loading' | 'ready' | 'unsupported'>('loading');
const clamped = ref(false);
const hud = ref({ pitch: 0, yaw: 0, roll: 0, angle: 0, heave: 0, speed: 0 });
const legRange = ref({ min: 0, max: 0 });
const poseSource = ref<'command' | 'feedback'>('command');
const rodStroke = ref({ minMm: 0, maxMm: 0, outOfRange: false });
const stateFlags = ref({ systemReady: false, motionEnabled: false, emergency: false, alarm: false, fault: false, homed: false, busy: false });
const effectState = ref<Record<EffectKey, boolean>>({
  water: false, snow: false, wind: false, fog: false, hot: false, light: false, vibrate: false,
});

const scene = shallowRef<PlatformScene | null>(null);
let config: MotionConfig = motionConfigFromCapabilities(props.capabilities);
let target: MotionViewTarget = createIdleTarget();
let frameHandle = 0;
let lastFrameMs = 0;
let hudTick = 0;
let captureBefore:((now:number)=>void)|null=null;
let captureAfter:((now:number,renderMs:number)=>void)|null=null;
let observer: ResizeObserver | null = null;
let disposed = false;
const frameMetrics = new FrameMetrics();
const performanceHud = ref({ samples: 0, fps: 0, p95Ms: 0 });
function visibilityChanged(): void {
  frameMetrics.setHidden(document.hidden);
  lastFrameMs = 0;
}

function applyConfig(next: MotionConfig): void {
  config = next;
  legRange.value = { min: next.leg.strokeMinMm, max: next.leg.strokeMaxMm };
  poseSource.value = next.poseSource;
}

applyConfig(config);

function refreshTarget(): void {
  target = motionTargetFromSnapshot(props.io, { poseSource: config.poseSource, motion: props.motion });
}

watch(
  () => [props.io, props.motion],
  () => refreshTarget(),
  { immediate: true },
);

function renderLoop(nowMs: number): void {
  const instance = scene.value;
  if (!instance) {
    return;
  }
  const deltaMs = lastFrameMs === 0 ? 16 : nowMs - lastFrameMs;
  if (lastFrameMs !== 0) frameMetrics.add(deltaMs);
  lastFrameMs = nowMs;
  captureBefore?.(nowMs);
  const renderStart=performance.now();
  const readout = instance.update(target, deltaMs);
  captureAfter?.(nowMs,performance.now()-renderStart);
  if (++hudTick % 10 === 0) {
    performanceHud.value = frameMetrics.snapshot();
    clamped.value = readout.clamped;
    rodStroke.value = readout.rodStroke;
    hud.value = {
      pitch: target.pitchDeg,
      yaw: target.yawDeg,
      roll: target.rollDeg,
      angle: target.angleDeg,
      heave: target.zMm,
      speed: target.status.speedLevel,
    };
    const s = target.status;
    stateFlags.value = {
      systemReady: s.systemReady,
      motionEnabled: s.motionEnabled,
      emergency: s.emergencyActive,
      alarm: s.alarmActive,
      fault: s.faultActive,
      homed: s.homed,
      busy: s.busy,
    };
    const next = {} as Record<EffectKey, boolean>;
    for (const key of EFFECT_KEYS) next[key] = target.effects.active[key];
    effectState.value = next;
  }
  frameHandle = window.requestAnimationFrame(renderLoop);
}

const effectChips = computed(() => EFFECT_KEYS.map(key => ({ key, label: EFFECT_LABELS[key], on: effectState.value[key] })));

async function mountScene(): Promise<void> {
  const canvas = canvasRef.value;
  if (!canvas) {
    return;
  }
  try {
    const module = await import('../motion3d/platformScene');
    if (disposed) {
      return;
    }
    scene.value = new module.PlatformScene(canvas, config);
    scene.value.setScenePreset(scenePreset.value);
    scene.value.setQuality(quality.value);
    scene.value.setLayout(roomLayout.value);
    scene.value.setVenueMode(venueMode.value);
    scene.value.setInteriorStyle(interiorStyle.value);
    scene.value.setEquipmentForm(equipmentForm.value);
    scene.value.setDiagnostics(diagnostics.value);
    scene.value.setEquipmentLabels(equipmentLabels.value);
    if (autoRotate.value) scene.value.toggleAutoRotate();
    scene.value.setCameraPreset(cameraPreset.value);
    status.value = 'ready';
    lastFrameMs = 0;
    frameMetrics.reset();
    frameHandle = window.requestAnimationFrame(renderLoop);
    observer = new ResizeObserver(() => scene.value?.resize());
    observer.observe(canvas);
  } catch {
    status.value = 'unsupported';
  }
}

function resetView(): void {
  cameraPreset.value = equipmentForm.value === 'auditorium' ? 'audience' : 'platform';
  scene.value?.setCameraPreset(cameraPreset.value);
}

const presentation = ref(true);
const settingsOpen = ref(false);
const diagnostics = ref(false);
const equipmentLabels = ref(true);
function selectEquipmentLabels(event:Event):void {
  equipmentLabels.value=(event.target as HTMLInputElement).checked;
  scene.value?.setEquipmentLabels(equipmentLabels.value);
}
const activeEffects = computed(() => effectChips.value.filter(effect => effect.on));
function selectDiagnostics(event:Event):void {
  diagnostics.value=(event.target as HTMLInputElement).checked;
  scene.value?.setDiagnostics(diagnostics.value);
}

const focusScene = ref(false);
const scenePreset = ref<ScenePreset>('cinema');
const quality = ref<RenderQuality>('balanced');
const roomLayout = ref<RoomLayout>('premium');
const venueMode = ref<VenueMode>('direct');
const interiorStyle = ref<InteriorStyle>('walnut');
const equipmentForm = ref<EquipmentForm>('auditorium');
function selectInterior(event: Event): void {
  interiorStyle.value = (event.target as HTMLSelectElement).value as InteriorStyle;
  transitionScene(()=>scene.value?.setInteriorStyle(interiorStyle.value));
}
function selectEquipment(event: Event): void {
  equipmentForm.value = (event.target as HTMLSelectElement).value as EquipmentForm;
  transitionScene(()=>scene.value?.setEquipmentForm(equipmentForm.value));
  if (equipmentForm.value === 'auditorium') {
    cameraPreset.value = 'audience';
    scene.value?.setCameraPreset('audience');
  } else {
    cameraPreset.value = 'platform';
    scene.value?.setCameraPreset('platform');
  }
}
function selectVenue(event: Event): void {
  venueMode.value = (event.target as HTMLSelectElement).value as VenueMode;
  scene.value?.setVenueMode(venueMode.value);
}
function selectLayout(event: Event): void {
  roomLayout.value = (event.target as HTMLSelectElement).value as RoomLayout;
  scene.value?.setLayout(roomLayout.value);
  frameMetrics.reset();
}
function selectScene(event: Event): void {
  scenePreset.value = (event.target as HTMLSelectElement).value as ScenePreset;
  scene.value?.setScenePreset(scenePreset.value);
}
function selectQuality(event: Event): void {
  quality.value = (event.target as HTMLSelectElement).value as RenderQuality;
  scene.value?.setQuality(quality.value);
  frameMetrics.reset();
}
const cameraPreset = ref<CameraPreset>('audience');
function setMode(enabled: boolean): void {
  presentation.value = enabled;

}
function selectCamera(event: Event): void {
  cameraPreset.value = (event.target as HTMLSelectElement).value as CameraPreset;
  scene.value?.setCameraPreset(cameraPreset.value);
}

const autoRotate = ref(false);
function toggleAutoRotate(): void {
  autoRotate.value = scene.value?.toggleAutoRotate() ?? false;
}

// capabilities 可能在三维视图挂载后才到达（异步）：约定变化时重建场景。
watch(
  () => props.capabilities,
  next => {
    const nextConfig = motionConfigFromCapabilities(next);
    const changed = JSON.stringify(nextConfig) !== JSON.stringify(config);
    applyConfig(nextConfig);
    refreshTarget();
    if (changed && scene.value) {
      scene.value.dispose();
      scene.value = null;
      window.cancelAnimationFrame(frameHandle);
      observer?.disconnect();
      observer = null;
      status.value = 'loading';
      void mountScene();
    }
  },
);

onMounted(() => {
  document.addEventListener('visibilitychange', visibilityChanged);
  visibilityChanged();
  void mountScene();
});

onBeforeUnmount(() => {
  captureBefore=null;captureAfter=null;
  if(transitionTimer)window.clearTimeout(transitionTimer);
  disposed = true;
  document.removeEventListener('visibilitychange', visibilityChanged);
  window.cancelAnimationFrame(frameHandle);
  observer?.disconnect();
  observer = null;
  scene.value?.dispose();
  scene.value = null;
});

const sceneVeil=ref(false);
let transitionTimer=0;
function transitionScene(apply:()=>void):void {
  sceneVeil.value=true;
  window.clearTimeout(transitionTimer);
  transitionTimer=window.setTimeout(()=>{apply();sceneVeil.value=false;},380);
}

const recording=ref(false);
const recordingError=ref('');
const recordingDownload=ref('');
const tourTitle=ref('');
const recordingMetricsDownload=ref('');
async function recordShowcase():Promise<void>{
  const canvas=canvasRef.value;if(!canvas||recording.value)return;
  if(window.innerWidth!==1920||window.innerHeight!==1080){recordingError.value='请将展示窗口设为 1920 × 1080 后录制';return;}
  if(!window.MediaRecorder){recordingError.value='当前浏览器不支持原生录制';return;}
  recordingError.value='';recording.value=true;settingsOpen.value=false;focusScene.value=true;
  equipmentLabels.value=false;scene.value?.setEquipmentLabels(false);
  quality.value='high';scene.value?.setQuality('high');scene.value?.setRecordingProfile(true);
  const output=document.createElement('canvas');output.width=1920;output.height=1080;
  const context=output.getContext('2d')!;
  const stream=output.captureStream(0);
  const captureTrack=stream.getVideoTracks()[0] as CanvasCaptureMediaStreamTrack;
  const mime=MediaRecorder.isTypeSupported('video/webm;codecs=vp8')?'video/webm;codecs=vp8':'video/webm';
  const recorder=new MediaRecorder(stream,{mimeType:mime,videoBitsPerSecond:18000000});
  const chunks:Blob[]=[];
  recorder.ondataavailable=event=>{if(event.data.size)chunks.push(event.data);};
  recorder.onstop=()=>{
    if(recordingDownload.value)URL.revokeObjectURL(recordingDownload.value);
    const url=URL.createObjectURL(new Blob(chunks,{type:mime}));recordingDownload.value=url;
    stream.getTracks().forEach(track=>track.stop());
    scene.value?.setRecordingProfile(false);
    if(recordingMetricsDownload.value)URL.revokeObjectURL(recordingMetricsDownload.value);
    recordingMetricsDownload.value=URL.createObjectURL(new Blob([JSON.stringify({mime,samples},null,2)],{type:'application/json'}));
  };
  const shots:Array<{at:number;title:string;camera:CameraPreset;form?:EquipmentForm;style?:InteriorStyle;layout?:RoomLayout;diagnostics?:boolean}>=[
    {at:0,title:'六座动感平台 · 俯仰 / 横滚 / 升沉',camera:'platform',form:'cinema',style:'midnight',layout:'premium',diagnostics:false},
    {at:6,title:'执行机构 · 连续姿态响应',camera:'mechanism',diagnostics:true},
    {at:11,title:'飘雪 · 上部机组覆盖体验区',camera:'platform',diagnostics:false},
    {at:17,title:'低位雾 · 贴地扩散与尾雾',camera:'lounge'},
    {at:22,title:'细雾喷射 · 局部送风',camera:'side'},
    {at:27,title:'单人 VR 动感舱 · 场景适配',camera:'platform',form:'pod',style:'champagne'},
    {at:31,title:'阶梯影院 · 多座布局',camera:'audience',form:'auditorium',style:'walnut'},
  ];
  const samples:Array<{at:number;interval:number;renderMs:number;composeMs:number}>=[];
  const overlay=document.createElement('canvas');overlay.width=1920;overlay.height=1080;
  const ink=overlay.getContext('2d')!;let overlayKey='';
  let index=-1,start=0,nextCapture=0,lastOutput=0;
  let elapsed=0;
  const prepare=(now:number)=>{
    if(!recording.value)return;
    elapsed=(now-start)/1000;
    let next=0;for(let i=0;i<shots.length;i++)if(elapsed>=shots[i].at)next=i;
    if(next!==index){index=next;const shot=shots[index];tourTitle.value=shot.title;
      scene.value?.setCameraPreset(shot.camera);cameraPreset.value=shot.camera;
      if(shot.form||shot.style||shot.layout)transitionScene(()=>{
        if(shot.form){equipmentForm.value=shot.form;scene.value?.setEquipmentForm(shot.form);}
        if(shot.style){interiorStyle.value=shot.style;scene.value?.setInteriorStyle(shot.style);}
        if(shot.layout){roomLayout.value=shot.layout;scene.value?.setLayout(shot.layout);}
      });
      if(shot.diagnostics!==undefined){diagnostics.value=shot.diagnostics;scene.value?.setDiagnostics(shot.diagnostics);}
    }
  };
  const draw=(now:number,renderMs:number)=>{
    if(now<nextCapture-.5)return;
    nextCapture+=(Math.floor(Math.max(0,now-nextCapture)/(1000/30))+1)*(1000/30);
    const composeStart=performance.now();
    context.drawImage(canvas,0,0,1920,1080);
    // A brief dip conceals replacement geometry; camera changes remain continuous in the app.
    const age=elapsed-shots[index].at;
    if(index>0&&(shots[index].form||shots[index].style)){
      const opacity=Math.max(0,1-Math.abs(age-.38)/.38);
      if(opacity>0){context.fillStyle=`rgba(7,12,18,${opacity})`;context.fillRect(0,0,1920,1080);}
    }
    const active=effectChips.value.filter(effect=>effect.on).map(effect=>effect.label).join(' · ');
    const key=`${index}:${active}`;
    if(key!==overlayKey){
      overlayKey=key;ink.clearRect(0,0,1920,1080);
      const gradient=ink.createLinearGradient(0,840,0,1080);gradient.addColorStop(0,'rgba(5,10,17,0)');gradient.addColorStop(1,'rgba(5,10,17,.90)');
      ink.fillStyle=gradient;ink.fillRect(0,840,1920,240);
      ink.fillStyle='#d0b481';ink.fillRect(72,934,40,3);
      ink.fillStyle='#f0f3f5';ink.font='500 32px "Microsoft YaHei",sans-serif';ink.fillText(tourTitle.value,72,990);
      ink.fillStyle='#bcc7d0';ink.font='19px "Microsoft YaHei",sans-serif';
      ink.fillText('SIMULATOR  /  仿真演示 · 独立测试动作序列',72,1032);
      if(index>=2&&index<=4)ink.fillText(active?`实时特效信号：${active}`:'等待特效信号',1180,1032);
      if(index===6)ink.fillText('前排中组接入信号，其余座椅为布局示意',1180,1032);
    }
    context.drawImage(overlay,0,0);
    context.fillStyle='#d0b481';context.fillRect(72,1054,1776*Math.min(1,elapsed/35),2);
    captureTrack.requestFrame();
    samples.push({at:elapsed,interval:lastOutput?now-lastOutput:0,renderMs,composeMs:performance.now()-composeStart});lastOutput=now;
    if(elapsed>=35){recording.value=false;captureBefore=null;captureAfter=null;window.setTimeout(()=>recorder.stop(),100);return;}
  };
  // Let native layout resize the renderer before starting the source capture.
  window.setTimeout(()=>{scene.value?.resize();start=performance.now();nextCapture=start;recorder.start(1000);captureBefore=prepare;captureAfter=draw;},500);
}
</script>

<template>
  <section class="platform-view simulator-viewport" :class="{ 'presentation-stage': focusScene, 'sim-recording': recording }" aria-label="动感平台仿真">
    <header class="sim-toolbar">
      <div class="sim-title"><strong>动感平台仿真</strong><span>3D 场景</span></div>
      <div class="sim-primary-controls">
        <select aria-label="设备形态" :value="equipmentForm" @change="selectEquipment">
          <option value="auditorium">36席阶梯影院</option><option value="cinema">六座特效乘骑</option><option value="pod">单人 VR 动感舱</option>
        </select>
        <select aria-label="选择相机视角" :value="cameraPreset" @change="selectCamera">
          <option value="platform">设备视角</option><option value="wide">全景</option><option value="audience">观众席</option>
          <option value="screen">银幕</option><option value="lounge">厅内体验</option><option value="mechanism">机构近景</option><option value="side">侧面</option>
        </select>
        <button type="button" :aria-pressed="autoRotate" @click="toggleAutoRotate">环绕</button>
        <button type="button" @click="resetView">复位</button>
        <button type="button" :aria-expanded="settingsOpen" aria-controls="sim-scene-settings" @click="settingsOpen = !settingsOpen">场景设置 <span aria-hidden="true">{{ settingsOpen ? '−' : '+' }}</span></button>
        <button type="button" :aria-pressed="focusScene" @click="focusScene = !focusScene">{{ focusScene ? '显示控制台' : '仅看场景' }}</button>
        <button type="button" @click="recordShowcase">录制展示</button>
        <a v-if="recordingMetricsDownload && !recording" :href="recordingMetricsDownload" download="Simulator-recording-metrics.json">录制指标</a>
        <a v-if="recordingDownload && !recording" :href="recordingDownload" download="Simulator-1080p-showcase.webm">保存录制</a>
      </div>
    </header>

    <div v-if="settingsOpen" id="sim-scene-settings" class="sim-settings">
      <label>装修<select aria-label="装修风格" :value="interiorStyle" @change="selectInterior"><option value="walnut">胡桃木</option><option value="champagne">香槟金</option><option value="midnight">深蓝</option></select></label>
      <label>布置<select aria-label="场景布置" :value="roomLayout" @change="selectLayout"><option value="premium">影院内装</option><option value="theater">工程场景</option><option value="exhibition">开放展厅</option><option value="service">机构检修</option></select></label>
      <label>入场<select aria-label="场地方案" :value="equipmentForm === 'auditorium' ? 'fixed' : venueMode" :disabled="equipmentForm === 'auditorium'" @change="selectVenue"><option v-if="equipmentForm === 'auditorium'" value="fixed">固定排椅</option><option value="track">轨道隔离门</option><option value="direct">无门直登</option></select></label>
      <label>布光<select aria-label="场景布光" :value="scenePreset" @change="selectScene"><option value="cinema">影院</option><option value="studio">摄影棚</option><option value="inspection">检视</option></select></label>
      <label>画质<select aria-label="渲染质量" :value="quality" @change="selectQuality"><option value="balanced">流畅</option><option value="high">精细阴影</option></select></label>
      <label class="sim-check"><input type="checkbox" :checked="diagnostics" @change="selectDiagnostics" />机构辅助</label>
      <label class="sim-check"><input type="checkbox" :checked="equipmentLabels" @change="selectEquipmentLabels" />设备名称</label>
      <label class="sim-check"><input type="checkbox" :checked="!presentation" @change="setMode(!presentation)" />显示读数</label>
    </div>

    <div class="sim-stage">
      <canvas ref="canvasRef" class="platform-canvas" aria-label="三维仿真场景"></canvas>
      <div class="sim-transition-veil" :class="{ visible: sceneVeil }"></div>
      <span v-if="recordingError" class="sim-record-error">{{ recordingError }}</span>
      <div v-if="status !== 'ready'" class="sim-loading" role="status">{{ status === 'loading' ? '正在加载场景…' : '三维场景不可用，请检查 WebGL 支持' }}</div>
      <div v-else class="sim-scene-caption">
        <span>仿真预览</span><span v-if="equipmentForm === 'auditorium'">前排中组接入信号 · 其余座椅为布置示意</span><span v-else>16 × 20 m · {{ venueMode === 'track' ? '轨道转运' : '固定体验位' }}</span>
      </div>
      <div class="sim-alerts" role="status" aria-live="polite">
        <strong v-if="stateFlags.emergency" class="is-danger">急停已激活</strong>
        <strong v-else-if="stateFlags.fault" class="is-danger">设备故障</strong>
        <strong v-else-if="stateFlags.alarm">设备告警</strong>
        <strong v-if="clamped">姿态超出配置行程，模型已限位</strong>
        <strong v-if="rodStroke.outOfRange">电缸超出配置行程</strong>
      </div>
    </div>

    <footer class="sim-statusbar">
      <div class="sim-status-group"><span class="sim-state" :class="{ ready: stateFlags.systemReady }"><i></i>{{ stateFlags.systemReady ? '系统就绪' : '等待就绪' }}</span><span>{{ stateFlags.motionEnabled ? '运动已使能' : '运动未使能' }}</span><span v-if="stateFlags.busy">执行中</span><span v-if="stateFlags.homed">已回零</span></div>
      <div class="sim-status-group sim-effects"><span class="sim-muted">特效</span><span v-if="!activeEffects.length">未开启</span><span v-for="effect in activeEffects" :key="effect.key">{{ effect.label }}</span></div>
      <div v-if="!presentation" class="sim-readouts"><span>俯仰 {{ hud.pitch.toFixed(1) }}°</span><span>偏航 {{ hud.yaw.toFixed(1) }}°</span><span>横滚 {{ hud.roll.toFixed(1) }}°</span><span>升降 {{ hud.heave.toFixed(0) }} mm</span><span>转台 {{ hud.angle.toFixed(1) }}°</span><span>{{ poseSource === 'feedback' ? 'AD 反馈' : 'DO 指令' }}</span><span>电缸 {{ rodStroke.minMm.toFixed(0) }}–{{ rodStroke.maxMm.toFixed(0) }} mm / {{ legRange.min }}–{{ legRange.max }}</span><span v-if="performanceHud.samples >= 30" title="浏览器帧间隔统计，非 GPU 耗时">{{ performanceHud.fps.toFixed(0) }} FPS · P95 {{ performanceHud.p95Ms.toFixed(1) }} ms</span></div>
    </footer>
  </section>
</template>
