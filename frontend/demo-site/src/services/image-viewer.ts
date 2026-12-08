import { reactive } from 'vue';

export interface OcrDisplayBlock {
  text: string;
  confidence: number | null;
  rect: { x: number; y: number; width: number; height: number } | null;
  points: Array<{ x: number; y: number }>;
}

export interface OcrViewerPayload {
  width: number;
  height: number;
  blocks: OcrDisplayBlock[];
  selectedIndex: number;
  onSelect?: (index: number) => void;
}

export interface ImageViewerPayload {
  src: string;
  title?: string;
  subtitle?: string;
  alt?: string;
  ocr?: OcrViewerPayload;
}

interface ImageViewerState {
  open: boolean;
  src: string;
  title: string;
  subtitle: string;
  alt: string;
  ocr: OcrViewerPayload | null;
}

export const imageViewerState = reactive<ImageViewerState>({
  open: false,
  src: '',
  title: '',
  subtitle: '',
  alt: '',
  ocr: null,
});

export function openImageViewer(payload: ImageViewerPayload): void {
  if (!payload.src) {
    return;
  }
  imageViewerState.open = true;
  imageViewerState.src = payload.src;
  imageViewerState.title = payload.title ?? '';
  imageViewerState.subtitle = payload.subtitle ?? '';
  imageViewerState.alt = payload.alt ?? payload.title ?? '';
  imageViewerState.ocr = payload.ocr ?? null;
}

export function closeImageViewer(): void {
  imageViewerState.open = false;
  imageViewerState.ocr = null;
}
