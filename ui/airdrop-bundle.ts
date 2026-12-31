// SPDX-License-Identifier: GPL-2.0-only
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import type { Plugin } from 'vite';

// Private GR IV HDF bundle with rebuilt Owly, matching script and notices.
// Never collect other files from the card (photos and transfer logs can be present).
const hashes = {
  'AIRPROBE.BIN': '522bfcb08e941cbe6f2b633049a3caa9c48dcb060c104489768f920c28a60dcd',
  'GRLAIR.SH': 'cb93e4924dbb83309697a4688052f4b98c48297a83c4ec59c351bfe301f4a9fc',
  'GRLAIRH.BIN': '68cdb86dbd207fdf7c62188941b487d931202e13c47d9210db01a2551068f2aa',
  'GRLRADIO.BIN': '6ca0df70925cae99d154d0aa9318a4d842351083da29acd388967090ef62fc5b',
  'LICENSE.TXT': 'b5d7744475094ec5cffbd71382c410f98b155acf6b742a563dac78137332eeaa',
  'NXPFW.BIN': 'd39c3cd3e5d1c36fa04b123166c7bb3286a16bcd3ae2f3ceddd8fada14be4948',
  'OWLY.BIN': '8ab3ed0631941029b78ab7215b37086b2b7218441f39ffaba81a6e139b85daac',
};

export function airDropBundle(dir: string): Plugin {
  const files = Object.entries(hashes).map(([name, sha256]) => {
    const source = readFileSync(join(dir, name));
    if (createHash('sha256').update(source).digest('hex') !== sha256)
      throw new Error(`GR Mod GR IV HDF: unexpected AIRDROP/${name}`);
    return { name, sha256, source };
  });
  return {
    name: 'grmod-local-airdrop',
    config: () => ({
      define: { __GRMOD_AIRDROP__: JSON.stringify(files.map(({ name, sha256, source }) => ({ name, sha256, size: source.length }))) },
    }),
    buildStart() {
      for (const { name, source } of files) this.emitFile({ type: 'asset', fileName: `airdrop/${name}`, source });
    },
  };
}
