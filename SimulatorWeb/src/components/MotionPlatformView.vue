<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue';
import type { SimulatorIoSnapshot, SimulatorMotionSnapshot } from '../types';
import { motionTargetFromSnapshot } from '../motion3d/motionTarget';
import { createIdleTarget, EFFECT_KEYS, type EffectKey, type MotionViewTarget } from '../motion3d/types';
import { motionConfigFromCapabilities, type MotionConfig } from '../motionConfig';
import type { PlatformScene } from '../motion3d/platformScene';

const props = defineProps<{
  io: SimulatorIoSnapshot | null;
  motion?: SimulatorMotionSnapshot | null;
  capabilities?: unknown;
}>();

const EFFECT_LABELS: Record<EffectKey, string> = {
  water: '水',
  snow: '雪',
  wind: '风',
  fog: '雾',
  hot: '热',
  light: '闪',
  vibrate: '震',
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
let observer: ResizeObserver | null = null;
let disposed = false;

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
  lastFrameMs = nowMs;
  const readout = instance.update(target, deltaMs);
  if (++hudTick % 10 === 0) {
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
    status.value = 'ready';
    lastFrameMs = 0;
    frameHandle = window.requestAnimationFrame(renderLoop);
    observer = new ResizeObserver(() => scene.value?.resize());
    observer.observe(canvas);
  } catch {
    status.value = 'unsupported';
  }
}

function resetView(): void {
  scene.value?.resetView();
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
  void mountScene();
});

onBeforeUnmount(() => {
  disposed = true;
  window.cancelAnimationFrame(frameHandle);
  observer?.disconnect();
  observer = null;
  scene.value?.dispose();
  scene.value = null;
});
</script>

<template>
  <div class="platform-view">
    <canvas ref="canvasRef" class="platform-canvas"></canvas>
    <div v-if="status !== 'ready'" class="platform-note">
      {{ status === 'loading' ? '正在加载三维视图…' : '当前环境不支持 WebGL，三维视图不可用' }}
    </div>
    <template v-else>
      <!-- 浮层由一层网格统一定位：左上 HUD / 右上操作 / 左下元信息 / 右下图例。
           四者各自绝对定位时，窄屏下左下角元信息会压住右下角图例；改成栅格后
           列宽自动让位，任何宽度下都不会互相覆盖。 -->
      <div class="platform-overlay">
        <div class="platform-hud">
          <span>俯仰 {{ hud.pitch.toFixed(1) }}°</span>
          <span>偏航 {{ hud.yaw.toFixed(1) }}°</span>
          <span>横滚 {{ hud.roll.toFixed(1) }}°</span>
          <span>转台 {{ hud.angle.toFixed(1) }}°</span>
          <span>升降 {{ hud.heave.toFixed(0) }} mm</span>
          <span v-if="hud.speed">速度 {{ hud.speed }}</span>
          <b v-if="clamped" class="platform-clamp">超出配置行程，模型已钳制</b>
          <b v-if="rodStroke.outOfRange" class="platform-clamp">电缸超出配置行程</b>
        </div>

        <div class="platform-actions">
          <button class="mini-action" type="button" :class="{ active: autoRotate }" @click="toggleAutoRotate">环绕</button>
          <button class="mini-action" type="button" @click="resetView">复位视角</button>
        </div>

        <div class="platform-meta">
          <span>姿态源 {{ poseSource === 'feedback' ? 'AD 实际反馈' : 'DO 指令' }}</span>
          <span>电缸 {{ rodStroke.minMm.toFixed(0) }}–{{ rodStroke.maxMm.toFixed(0) }} / 配置 {{ legRange.min }}–{{ legRange.max }} mm</span>
        </div>

        <!-- 基础信号控制类图例：对应场景中的灯柱 / 地面环 / 转台环 -->
        <div class="platform-legend">
          <div class="legend-row">
            <span class="legend-item" :class="{ on: stateFlags.systemReady || stateFlags.motionEnabled }"><i class="dot green"></i>就绪/使能</span>
            <span class="legend-item" :class="{ on: stateFlags.alarm }"><i class="dot amber"></i>告警</span>
            <span class="legend-item" :class="{ on: stateFlags.fault || stateFlags.emergency }"><i class="dot red"></i>故障/急停</span>
            <span class="legend-item" :class="{ on: stateFlags.homed }"><i class="dot green"></i>回零</span>
            <span class="legend-item" :class="{ on: stateFlags.busy }"><i class="dot teal"></i>执行中</span>
          </div>
          <div class="legend-row">
            <span v-for="chip in effectChips" :key="chip.key" class="effect-chip" :class="{ on: chip.on }">{{ chip.label }}</span>
          </div>
        </div>
      </div>
    </template>
  </div>
</template>
