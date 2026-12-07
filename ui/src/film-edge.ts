import { FILMEDGE_CATALOG } from '@grmod/core/src/fw/gr4v121/aspect/filmedge-catalog';
import { FILMEDGE_FORMAT_NAMES, GR_BORDER_STYLES } from '@grmod/core/src/fw/gr4v121/aspect/filmedge-selection';
import { t, UI_LANG } from './i18n';

export { FILMEDGE_CATALOG };
export const BORDER_FORMATS = ['off', ...FILMEDGE_FORMAT_NAMES] as const;
export type BorderFormat = (typeof BORDER_FORMATS)[number];
export type FilmFormat = Extract<BorderFormat, '135' | '120'>;
export const grBorderNames = GR_BORDER_STYLES.map(([en, zh, tw]) => UI_LANG === 'zh' ? zh : UI_LANG === 'zh-TW' ? tw : en);
export type BorderPreview = { format: 'GR'; style: number } | { format: FilmFormat; stock: string };
const stockNames = new Map(FILMEDGE_CATALOG.map(({ id, name }) => [id, name]));

export function savedFilmEdgeStocks(value: unknown): string[] {
  if (!Array.isArray(value)) return [];
  return [...new Set(value.filter((id): id is string => typeof id === 'string' && stockNames.has(id)))];
}

export const filmEdgeStockName = (id: string): string => stockNames.get(id) ?? id;
export const filmEdgeStockOrder = (ids?: readonly string[]): string => (ids ?? []).map(filmEdgeStockName).join(' → ');
export function filmEdgeLabel(ids?: readonly string[]): string {
  if (!ids?.length) return `${t('navFilmEdge135')} · GR`;
  const detail = ids.length <= 3 ? filmEdgeStockOrder(ids) : t('filmEdgeOrder', { n: ids.length });
  return `${t('navFilmEdge135')} · ${detail}`;
}
