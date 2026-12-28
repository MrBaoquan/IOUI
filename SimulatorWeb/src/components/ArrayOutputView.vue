<script setup lang="ts">
import { computed, ref } from 'vue';
import type { SimulatorSnapshot } from '../types';

const props = defineProps<{ snapshot: SimulatorSnapshot | null }>();
const mode = ref<'slots' | 'rgb' | 'scalar'>('slots');
const start = ref(1);
const stride = ref(3);
const columns = ref(16);
const array = computed(() => props.snapshot?.array);
const items = computed(() => {
  if (mode.value === 'scalar') {
    return (props.snapshot?.io.do_f ?? props.snapshot?.io.do ?? []).map((value, index) => ({
      address: index + 1, value: String(value), color: 'transparent',
    }));
  }
  const slots = array.value?.dmx_slots ?? [];
  const first = Math.max(1, Math.min(512, Math.trunc(Number(start.value)) || 1));
  const step = mode.value === 'rgb' ? Math.max(3, Math.min(512, Math.trunc(Number(stride.value)) || 3)) : 1;
  const values: Array<{ address: number; value: string; color: string }> = [];
  for (let index = first - 1; index + (mode.value === 'rgb' ? 2 : 0) < slots.length; index += step) {
    const red = slots[index];
    const green = mode.value === 'rgb' ? slots[index + 1] : red;
    const blue = mode.value === 'rgb' ? slots[index + 2] : red;
    values.push({ address: index + 1, value: mode.value === 'rgb' ? `${red},${green},${blue}` : String(red),
      color: `rgb(${red}, ${green}, ${blue})` });
  }
  return values;
});
const gridColumns = computed(() => Math.max(1, Math.min(32, Math.trunc(Number(columns.value)) || 16)));
</script>

<template>
  <section class="io-panel array-view" aria-label="插件阵列输出状态">
    <h2>阵列输出 · 仿真观察</h2>
    <p>显示当前 Simulator 实例实际收到的值。仿真状态不代表物理灯具响应；切换到 scalar 可观察 DO/OAxis 浮点镜像。</p>
    <p v-if="array">受管理：{{ array.managed ? '是' : '否' }} · 使能：{{ array.enabled ? '是' : '否' }} · 应用帧数：{{ array.frames }}</p>
    <p v-else>当前插件未提供阵列快照。请使用包含阵列通道的 Simulator 构建。</p>
    <div class="array-options">
      <label>显示 <select v-model="mode"><option value="slots">DMX 原始槽</option><option value="rgb">RGB 分组</option><option value="scalar">DO/OAxis scalar</option></select></label>
      <label>列数 <input v-model.number="columns" type="number" min="1" max="32" /></label>
      <label v-if="mode !== 'scalar'">起始槽（1 起算） <input v-model.number="start" type="number" min="1" max="512" /></label>
      <label v-if="mode === 'rgb'">分组间隔 <input v-model.number="stride" type="number" min="3" max="512" /></label>
    </div>
    <p v-if="mode === 'rgb'">RGB 按每组前三槽显示，其余槽请查看原始值。此视图不推断完整 footprint、接线顺序或灯具模式。</p>
    <div class="array-grid" :style="{ gridTemplateColumns: `repeat(${gridColumns}, minmax(64px, 1fr))` }">
      <div v-for="item in items" :key="item.address" class="array-cell" :title="`地址 ${item.address}: ${item.value}`">
        <span class="array-swatch" :style="{ background: item.color }" aria-hidden="true"></span>
        <span>{{ item.address }}</span><strong>{{ item.value }}</strong>
      </div>
    </div>
  </section>
</template>

<style scoped>
.array-view { padding: 20px; overflow: auto; }
.array-view h2 { margin-top: 0; }
.array-options { display: flex; flex-wrap: wrap; gap: 16px; align-items: center; }
.array-options label { display: flex; gap: 8px; align-items: center; }
.array-options input { width: 76px; }
.array-grid { display: grid; gap: 6px; overflow: auto; margin-top: 16px; }
.array-cell { display: grid; gap: 3px; border: 1px solid currentColor; border-radius: 4px; padding: 6px; font-size: 12px; font-variant-numeric: tabular-nums; }
.array-cell strong { font-size: 11px; overflow-wrap: anywhere; }
.array-swatch { display: block; height: 22px; border: 1px solid #888; border-radius: 2px; }
</style>
