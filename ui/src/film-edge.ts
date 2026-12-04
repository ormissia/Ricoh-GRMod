import { FILMEDGE_CATALOG } from '@grmod/core/src/fw/gr4v121/aspect/filmedge-catalog';
import { t } from './i18n';

export { FILMEDGE_CATALOG };
const stockNames = new Map(FILMEDGE_CATALOG.map(({ id, name }) => [id, name]));

export function savedFilmEdgeStocks(value: unknown): string[] {
  if (!Array.isArray(value)) return [];
  return [...new Set(value.filter((id): id is string => typeof id === 'string' && stockNames.has(id)))];
}

export const filmEdgeStockName = (id: string): string => stockNames.get(id) ?? id;
export const filmEdgeStockOrder = (ids?: readonly string[]): string => (ids ?? []).map(filmEdgeStockName).join(' → ');
export function filmEdgeLabel(ids?: readonly string[]): string {
  if (!ids?.length) return t('navFilmEdge135');
  const detail = ids.length <= 3 ? filmEdgeStockOrder(ids) : t('filmEdgeOrder', { n: ids.length });
  return `${t('navFilmEdge135')} · ${detail}`;
}
