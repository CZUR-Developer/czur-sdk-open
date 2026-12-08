<template>
  <svg
    v-if="width > 0 && height > 0"
    :viewBox="`0 0 ${width} ${height}`"
    :style="{ aspectRatio: `${width} / ${height}` }"
    class="ocr-coordinate-image"
    role="group"
    :aria-label="label"
  >
    <image :href="src" :width="width" :height="height" preserveAspectRatio="none" />
    <template v-if="showBoxes">
      <g v-for="(block, index) in blocks" :key="index">
        <component
          :is="block.points?.length >= 3 ? 'polygon' : 'rect'"
          v-if="block.rect"
          :points="block.points?.map(point => `${point.x},${point.y}`).join(' ')"
          :x="block.rect.x" :y="block.rect.y" :width="block.rect.width" :height="block.rect.height"
          class="ocr-region"
          :class="{ 'ocr-region-selected': index === selectedIndex }"
          vector-effect="non-scaling-stroke"
          role="button"
          tabindex="0"
          :aria-label="`${index + 1}. ${block.text}`"
          :aria-pressed="index === selectedIndex"
          @pointerdown.stop
          @click.stop="emit('select', index)"
          @keydown.enter.prevent="emit('select', index)"
          @keydown.space.prevent="emit('select', index)"
        >
          <title>{{ block.text }}</title>
        </component>
      </g>
    </template>
  </svg>
  <img v-else :src="src" :alt="label" class="max-h-full max-w-full object-contain" @load="emit('load', $event)" />
</template>

<script setup lang="ts">
import type { OcrDisplayBlock } from '../../services/image-viewer';

withDefaults(defineProps<{
  src: string;
  width: number;
  height: number;
  blocks?: OcrDisplayBlock[];
  selectedIndex?: number;
  showBoxes?: boolean;
  label?: string;
}>(), { blocks: () => [], selectedIndex: -1, showBoxes: true, label: '' });
const emit = defineEmits<{ select: [index: number]; load: [event: Event] }>();
</script>

<style scoped>
.ocr-coordinate-image { display: block; width: 100%; height: auto; max-height: inherit; overflow: hidden; }
.ocr-region { fill: rgb(6 182 212 / 0.08); stroke: #22d3ee; stroke-width: 1.5px; cursor: pointer; outline: none; }
.ocr-region:hover, .ocr-region:focus, .ocr-region-selected { fill: rgb(251 191 36 / 0.28); stroke: #fbbf24; stroke-width: 2.5px; }
</style>
