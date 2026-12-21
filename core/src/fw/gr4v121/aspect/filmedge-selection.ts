// SPDX-License-Identifier: GPL-2.0-only
import { FirmwareError } from '../../types';
import { FILMEDGE_CATALOG } from './filmedge-catalog';

export const FILMEDGE_FORMAT_NAMES = ['135', '120', 'GR'] as const;

export const GR_BORDER_STYLES = [
  ['Left Nameplate', '左侧铭牌', '左側銘牌'],
  ['Stacked Nameplate', '居中铭牌', '置中銘牌'],
  ['White Mat', '白框字标', '白框字標'],
  ['Wordmark Footer', '底栏字标', '底欄字標'],
  ['Header and Exposure', '字标与曝光', '字標與曝光'],
  ['Exposure Overlay', '曝光叠印', '曝光疊印'],
  ['Charcoal Mat', '深灰铜字', '深灰銅字'],
  ['Festive Overlay', '节日叠印', '節日疊印'],
] as const;

export const GR_BORDER_IDS: readonly number[] = GR_BORDER_STYLES.map((_, i) => i + 1);

export function isGrBorderOrder(order: unknown): order is number[] {
  return Array.isArray(order) && order.length === GR_BORDER_IDS.length && GR_BORDER_IDS.every(id => order.includes(id));
}

export function grBorderChoices(order?: readonly number[]): number[] {
  if (order === undefined) return [...GR_BORDER_IDS];
  if (!isGrBorderOrder(order)) throw new FirmwareError('bad-edit', 'GR border order must contain each style once');
  return [...order];
}

/** Zero is the camera's Off value. Reordering a build must not change a stock's saved number. */
export function filmEdgeChoices(ids?: readonly string[]): number[] {
  if (ids === undefined) return FILMEDGE_CATALOG.map((_, i) => i + 1);
  if (!Array.isArray(ids) || ids.length > FILMEDGE_CATALOG.length)
    throw new FirmwareError('bad-edit', 'Select up to ' + FILMEDGE_CATALOG.length + ' 135 film stocks');
  const choices = Array.from(ids, (id) => {
    const i = FILMEDGE_CATALOG.findIndex((stock) => stock.id === id);
    if (i < 0) throw new FirmwareError('bad-edit', 'Unknown 135 film stock: ' + String(id));
    return i + 1;
  });
  if (new Set(choices).size !== choices.length) throw new FirmwareError('bad-edit', 'Duplicate 135 film stock');
  return choices;
}

/** Keep the Mac ordering in each camera menu. The 120 menu needs a 120 border for the stock. */
export function filmEdgeLists(choices: readonly number[]): { formats: number[]; stocks: [number[], number[]] } {
  const film120 = choices.filter((id) => FILMEDGE_CATALOG[id - 1].supports120);
  const stocks: [number[], number[]] = [Array.from(choices), film120];
  const formats = [0, 1].filter((format) => stocks[format].length > 0);
  return { formats, stocks };
}
