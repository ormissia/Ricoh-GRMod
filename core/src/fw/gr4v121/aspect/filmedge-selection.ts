// SPDX-License-Identifier: GPL-2.0-only
import { FirmwareError } from '../../types';
import { FILMEDGE_CATALOG } from './filmedge-catalog';

/** Zero is the camera's Off value. Reordering a build must not change a stock's saved number. */
export function filmEdgeChoices(ids?: readonly string[]): number[] {
  if (ids === undefined) return FILMEDGE_CATALOG.map((_, i) => i + 1);
  if (!Array.isArray(ids) || ids.length < 1 || ids.length > FILMEDGE_CATALOG.length)
    throw new FirmwareError('bad-edit', 'Select between 1 and ' + FILMEDGE_CATALOG.length + ' 135 film stocks');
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
  return { formats: film120.length ? [0, 1] : [0], stocks: [Array.from(choices), film120] };
}
