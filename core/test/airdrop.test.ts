// SPDX-License-Identifier: GPL-2.0-only
import { existsSync, readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { beforeAll, describe, expect, it } from 'vitest';
import { Engine, fw, type BuildOptions } from '../src';
import * as gr4v120 from '../src/fw/gr4v120';

const source = process.env.GRMOD_GR4_121_FIRMWARE
  || fileURLToPath(new URL('../testdata/private/official121.bin', import.meta.url));

it.each([['1.11', fw.aspect], ['1.20', gr4v120.aspect]] as const)(
  'rejects AirDrop on GR IV %s', (_version, aspect) => {
    const empty = new Uint8Array();
    expect(() => aspect.installExtensions(empty, empty, [], { airDrop: true }))
      .toThrow(expect.objectContaining({ code: 'bad-edit' }));
  },
);

describe.skipIf(!existsSync(source))('GR IV HDF 1.21 AirDrop', () => {
  let engine: Engine;
  beforeAll(async () => { engine = await Engine.open(readFileSync(source)); });

  it('advertises the feature and rejects non-boolean requests', async () => {
    expect(engine.info.features.airDrop).toBe(true);
    await expect(engine.buildFirmware([], [], [], { airDrop: 1 } as unknown as BuildOptions))
      .rejects.toMatchObject({ code: 'bad-edit' });
  });

  it.each([
    { airDrop: true },
    { airDrop: true, dateStamp: true },
    { airDrop: true, theme: 'modern' as const, filmEdge135: true, filmEdge135Stocks: [] },
    { airDrop: true, handheldNight: true, subjectAf: true, movie4k: true, videoAf: true },
    { airDrop: true, filmEdge135: true, filmEdge135Stocks: [], handheldNight: true, movie4k: true, videoAf: true },
  ])('round trips %j', async options => {
    const result = await engine.buildFirmware([], [], [], options);
    expect(Object.values(result.checks).every(Boolean)).toBe(true);
    expect(result.features.airDrop).toBe(true);
    expect(await engine.inspect(result.file)).toMatchObject({ ...options, kind: 'modified', verified: true });
  });
});
