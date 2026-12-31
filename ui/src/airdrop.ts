// SPDX-License-Identifier: GPL-2.0-only
import { card } from '@grmod/core';
import { host, HostError, sha256Hex } from './host';
import { t } from './i18n';

declare const __GRMOD_AIRDROP__: readonly { name: string; size: number; sha256: string }[];
const files = typeof __GRMOD_AIRDROP__ === 'undefined' ? [] : __GRMOD_AIRDROP__;
export const airDropBundled = files.length > 0;

// Prepare and verify everything before the first card mutation. Leave previews,
// logs and unrecognized files alone. Park older versions like the firmware plan.
export async function airDropPlan(root: string, stamp: string): Promise<card.PlanStep[]> {
  const dir = ['GRLIFE', 'AIRDROP'];
  const entries = await host.list(host.join(root, ...dir));
  const steps: card.PlanStep[] = [];
  for (const { name, size, sha256 } of files) {
    const existing = entries.find(e => e.name.toUpperCase() === name);
    if (existing) {
      if (existing.dir) throw new HostError('exists', host.join(root, ...dir, existing.name));
      const from = [...dir, existing.name];
      if (existing.size === size && await sha256Hex(await host.read(host.join(root, ...from))) === sha256) continue;
      steps.push({ op: 'move', from, to: [card.PARK_ROOT, `parked-${stamp}`, ...from] });
    }
    const res = await fetch(`/airdrop/${name}`, { cache: 'no-store' });
    const data = new Uint8Array(await res.arrayBuffer());
    if (!res.ok || data.length !== size || await sha256Hex(data) !== sha256)
      throw new HostError('verify', `${name} · ${t('verifyFailed')}`);
    steps.push({ op: 'write', path: [...dir, name], data });
  }
  return steps;
}
