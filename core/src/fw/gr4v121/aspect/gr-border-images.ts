// SPDX-License-Identifier: GPL-2.0-only
import { unzlibSync } from 'fflate';
import { GR_BORDER_PREVIEWS, GR_BORDER_PREVIEW_SIZE } from './gr-border-previews';

export function grBorderRgba(image: string): Uint8Array<ArrayBuffer> {
  return unzlibSync(Uint8Array.from(atob(image), (ch) => ch.charCodeAt(0)));
}

export function grBorderPreview(style: number) {
  const [width, height] = GR_BORDER_PREVIEW_SIZE;
  return { width, height, rgba: grBorderRgba(GR_BORDER_PREVIEWS[style]) };
}
