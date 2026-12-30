// SPDX-License-Identifier: GPL-2.0-only
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { beforeAll, describe, expect, it } from 'vitest';
import { Engine, fw, type BuildOptions } from '../src';
import * as gr4v120 from '../src/fw/gr4v120';
import * as gr4v121 from '../src/fw/gr4v121';
import { branchWord } from '../src/fw/gr4v120/aspect/arm';
import { Patch } from '../src/fw/gr4v120/aspect/build';
import { filmEdgeMenu } from '../src/fw/gr4v120/aspect/filmedge-menu';
import { FILMEDGE_CATALOG } from '../src/fw/gr4v121/aspect/filmedge-catalog';
import { FILM_FORMAT_ICON_WIDTH, FILM_ROW_ICON_SIZE, filmEdgeCoverIndex, filmEdgeCoverRgba, filmEdgeFormatRgba } from '../src/fw/gr4v121/aspect/filmedge-covers';
import { FILM_PREVIEW_WIDTH, FILM_PREVIEW_HEIGHT, filmEdgePreviewIndex, filmEdgePreviewRgba } from '../src/fw/gr4v121/aspect/filmedge-previews';
import { filmEdgeChoices, filmEdgeLists } from '../src/fw/gr4v121/aspect/filmedge-selection';
import { filmEdgeCaptureBank } from '../src/fw/gr4v121/aspect/filmedge-stocks';

const stockPath = process.env.GRMOD_GR4_121_FIRMWARE
  || fileURLToPath(new URL('../testdata/private/official121.bin', import.meta.url));
const all = FILMEDGE_CATALOG.map((stock) => stock.id);
const three = ['ilford_hp5_plus_400', 'fujifilm_xtra_400', 'kodak_portra_400'];
const grOrder = [8, 3, 1, 4, 5, 6, 7, 2];

it('writes the GR picker row bank in the custom style order', () => {
  const patch = new Patch(new Uint8Array());
  const menu = filmEdgeMenu(patch, [], grOrder);
  expect([...patch.read(patch.word(menu.context + 12), grOrder.length)]).toEqual(grOrder);
});

it('keeps the 121 catalog numbers used by settings and saved firmware recipes', () => {
  expect(createHash('sha256').update(JSON.stringify(all.slice(0, 121))).digest('hex'))
    .toBe('f1df24d67b688eff056568c36b0bfebc09205c190e083c0a7cfdbb70271f3c80');
  expect(filmEdgeChoices(three)).toEqual([44, 39, 80]);
});

it.each([['1.11', fw.aspect], ['1.20', gr4v120.aspect]] as const)(
  'rejects 135 borders on GR IV %s', (_version, aspect) => {
    const empty = new Uint8Array();
    expect(() => aspect.installExtensions(empty, empty, [], { filmEdge135: true }))
      .toThrow(expect.objectContaining({ code: 'bad-edit' }));
  },
);

it.each([false, true])('packages only compatible selected stocks with all frame numbers (120 = %s)', (medium) => {
  const selection = ['fujifilm_c200', 'kodak_portra_400'];
  const bank = filmEdgeCaptureBank(selection, medium);
  const view = new DataView(bank.buffer, bank.byteOffset, bank.byteLength);
  const text = new TextDecoder();
  expect(text.decode(bank.subarray(0, 4))).toBe('F135');
  for (const [index, stock] of FILMEDGE_CATALOG.entries()) {
    const first = view.getUint32(8 + index * 4, true);
    const end = view.getUint32(12 + index * 4, true);
    if (selection.includes(stock.id) && (!medium || stock.supports120)) {
      expect(text.decode(bank.subarray(first, first + 4))).toBe('GFE1');
      expect(view.getUint16(first + 4, true)).toBe(medium ? 120 : 135);
      expect(view.getUint16(first + 10, true)).toBe(medium ? 99 : 36);
      expect(end).toBeGreaterThan(first + 76);
    } else expect(end).toBe(first);
  }
  expect(view.getUint32(8 + all.length * 4, true)).toBe(bank.length);
});

it.each([1, 20, 21, 42, 85, 121])('keeps %i imported stocks in order on each available format', (size) => {
  const choices = filmEdgeChoices(all.slice(0, size).reverse());
  const { formats, stocks } = filmEdgeLists(choices);
  const film120 = choices.filter((id) => FILMEDGE_CATALOG[id - 1].supports120);
  expect(stocks).toEqual([choices, film120]);
  expect(formats).toEqual(film120.length ? [0, 1] : [0]);
});

it('offers only 135 when the selected stocks have no 120 edge', () => {
  const choices = filmEdgeChoices([FILMEDGE_CATALOG.find((s) => !s.supports120)!.id]);
  expect(filmEdgeLists(choices)).toEqual({ formats: [0], stocks: [choices, []] });
});

it('omits the film formats when only GR borders are installed', () => {
  expect(filmEdgeLists(filmEdgeChoices([]))).toEqual({ formats: [], stocks: [[], []] });
});

it('provides a menu sample for each stock and gauge listed by the camera', () => {
  for (const [i, stock] of FILMEDGE_CATALOG.entries()) {
    expect(filmEdgePreviewIndex(i + 1, false)).toBeGreaterThanOrEqual(0);
    expect(filmEdgePreviewIndex(i + 1, true) >= 0).toBe(stock.supports120);
  }
  const [portra] = filmEdgeChoices(['kodak_portra_400']);
  const samples = [false, true].map(medium => filmEdgePreviewRgba(filmEdgePreviewIndex(portra, medium)));
  expect(samples[0]).toHaveLength(FILM_PREVIEW_WIDTH * FILM_PREVIEW_HEIGHT * 4);
  expect(samples[1]).toHaveLength(samples[0].length);
  expect(Buffer.from(samples[0]).equals(samples[1])).toBe(false);
});

it('shows the cover for the selected gauge in the camera picker', () => {
  const [portra, xtra, fuji400, astia] = filmEdgeChoices([
    'kodak_portra_400', 'fujifilm_xtra_400', 'fujifilm_400', 'fujifilm_astia_100f',
  ]);
  for (const stock of [portra, xtra]) {
    const small = filmEdgeCoverIndex(stock, false), medium = filmEdgeCoverIndex(stock, true);
    expect(small).not.toBe(filmEdgeCoverIndex(0, false));
    expect(medium).not.toBe(filmEdgeCoverIndex(0, true));
    expect(Buffer.from(filmEdgeCoverRgba(small)).equals(filmEdgeCoverRgba(medium))).toBe(false);
  }
  expect(filmEdgeCoverIndex(fuji400, false)).not.toBe(filmEdgeCoverIndex(0, false));
  expect(filmEdgeCoverIndex(fuji400, true)).toBe(filmEdgeCoverIndex(fuji400, false));
  expect(filmEdgeCoverIndex(astia, true)).toBe(filmEdgeCoverIndex(0, true));
  expect(filmEdgeCoverRgba(filmEdgeCoverIndex(portra, true), true)).toHaveLength(FILM_ROW_ICON_SIZE ** 2 * 4);
});

it.each([
  [false, 8, 31, [12, 17, 27, 25]],
  [true, 10, 29, [14, 12, 21, 27]],
] as const)('shares the unnumbered format icon with missing covers (120 = %s)', (medium, left, right, [x0, y0, x1, y1]) => {
  const icon = filmEdgeFormatRgba(medium);
  const rowCover = filmEdgeCoverRgba(filmEdgeCoverIndex(0, medium), true);
  const stride = FILM_FORMAT_ICON_WIDTH * 4, rowStride = FILM_ROW_ICON_SIZE * 4;
  expect(icon).toHaveLength(stride * FILM_ROW_ICON_SIZE);
  const columns = new Set<number>();
  const pixels = new DataView(icon.buffer, icon.byteOffset, icon.byteLength);
  for (let y = 0; y < FILM_ROW_ICON_SIZE; y++) {
    expect(icon.subarray(y * stride, y * stride + rowStride)).toEqual(rowCover.subarray(y * rowStride, (y + 1) * rowStride));
    for (let x = 0; x < FILM_FORMAT_ICON_WIDTH; x++) {
      const pixel = pixels.getUint32(y * stride + x * 4);
      if (x === 0 || x >= 39 || y === 0 || y === 39) expect(pixel & 255).toBe(0);
      else if (x === 1 || x === 38 || y === 1 || y === 38) expect(pixel).toBe(0x808080ff);
      else if (pixel !== 0x353536ff) columns.add(x);
      if (x >= x0 && x <= x1 && y >= y0 && y <= y1) expect(pixel).toBe(0xffffffff);
    }
  }
  expect([Math.min(...columns), Math.max(...columns)]).toEqual([left, right]);
});

it.each([['unknown'], ['kodak_portra_endura'], [three[0], three[0]], new Array(122).fill(three[0])])(
  'rejects an unknown, non-film, repeated or oversized selection', (...ids: string[]) => {
    expect(() => filmEdgeChoices(ids)).toThrow(expect.objectContaining({ code: 'bad-edit' }));
  },
);

describe.skipIf(!existsSync(stockPath))('GR IV HDF 1.21 film borders', () => {
  let engine: Engine;
  beforeAll(async () => { engine = await Engine.open(readFileSync(stockPath)); });

  it('advertises the option and requires a boolean and a valid selection', async () => {
    expect(engine.info.features.filmEdge135).toBe(true);
    for (const opts of [{ filmEdge135: 'yes' }, { filmEdge135: true, filmEdge135Stocks: 'stock' },
      { filmEdge135: true, filmEdge135Stocks: [all[0], all[0]] },
      { filmEdge135: true, filmEdgeGrOrder: [1, 2, 3, 4, 5, 6, 7, 7] }]) {
      await expect(engine.buildFirmware([], [], [], opts as BuildOptions)).rejects.toMatchObject({ code: 'bad-edit' });
    }
  });

  it('builds and reads back GR borders without a film stock', async () => {
    const options = { filmEdge135: true, filmEdge135Stocks: [], filmEdgeGrOrder: grOrder };
    const result = await engine.buildFirmware([], [], [], options);
    expect(Object.values(result.checks).every(Boolean)).toBe(true);
    expect(result.features).toMatchObject(options);
    expect(await engine.inspect(result.file)).toMatchObject({ ...options, kind: 'modified', verified: true });
  });

  it.each([
    { filmEdge135Stocks: undefined, hdrGainMap: false, hlgPhoto: false },
    { filmEdge135Stocks: three, hdrGainMap: true, hlgPhoto: false },
    { filmEdge135Stocks: three.slice().reverse(), hdrGainMap: false, hlgPhoto: true },
  ])('round-trips the ordered camera list with HDR $hdrGainMap and HLG $hlgPhoto', async ({ filmEdge135Stocks, hdrGainMap, hlgPhoto }) => {
    const expected = filmEdge135Stocks ?? all;
    const result = await engine.buildFirmware([], [], [], { filmEdge135: true, filmEdge135Stocks, hdrGainMap, hlgPhoto });
    expect(Object.values(result.checks).every((check) => check === true)).toBe(true);
    expect(result.features).toMatchObject({ filmEdge135: true, filmEdge135Stocks: expected });
    const summary = await engine.inspect(result.file);
    expect(summary).toMatchObject({ kind: 'modified', verified: true, filmEdge135: true, filmEdge135Stocks: expected,
      filmEdgeGrOrder: [1, 2, 3, 4, 5, 6, 7, 8] });
    expect(summary.hdrGainMap).toBe(hdrGainMap || undefined);
    expect(summary.hlgPhoto).toBe(hlgPhoto || undefined);

    const built = new fw.Firmware(result.file);
    const section = built.sections().find((s) => s.name === 'RTOS')!;
    const rtos = Buffer.from(fw.sectionData(built.decoded, section));
    const pipe1 = 0x537460f8;
    expect(rtos.readUInt32LE(pipe1 - 0x53000000) !== branchWord(pipe1, 0x537341bc, 14, true)).toBe(hdrGainMap);
    // Check the native capture, Store and playback calls in the exported RTOS.
    for (const [site, original] of [
      [0x53728974, 0x53905bd4], [0x537375a0, 0x5373737c], [0x53732180, 0x53730ee0], [0x538208b4, 0x53820330],
      [0x536c7c00, 0x536c6f18], [0x536c6e94, 0x536c6810], [0x537036e4, 0x5370a244],
    ]) {
      const instruction = rtos.readUInt32LE(site - 0x53000000);
      expect(instruction >>> 24).toBe(0xeb);
      expect(instruction).not.toBe(branchWord(site, original, 14, true));
    }
    const recordEnd = rtos.length - 16;
    const length = rtos.readUInt32LE(recordEnd);
    const choices = filmEdgeChoices(expected);
    const order = rtos.indexOf(Buffer.from([choices.length, ...choices]), recordEnd - length);
    expect(order).toBeGreaterThanOrEqual(recordEnd - length);
    expect(order + choices.length).toBeLessThan(recordEnd);
    for (const [position, value] of [[order, 0], [order + 1, 0], [order + 1, 127], [order + 1, choices[1]]]) {
      const original = rtos[position];
      rtos[position] = value;
      expect(gr4v121.readExtensionFeatures(rtos)).toBeNull();
      rtos[position] = original;
    }
  });

  it('uses the standalone HDR build when film borders are off', async () => {
    const hdr = await engine.buildFirmware([], [], [], { hdrGainMap: true, filmEdge135: false, filmEdge135Stocks: three });
    const golden = JSON.parse(readFileSync(new URL('./golden-builds.json', import.meta.url), 'utf8'));
    expect(hdr.sha256).toBe(golden['gr4-1.21']['HDR gain map']);
    const summary = await engine.inspect(hdr.file);
    expect(summary.filmEdge135).toBeUndefined();
    expect(summary.filmEdge135Stocks).toBeUndefined();
  });

  it.each([false, true])('builds XPan with HDR, film borders, date imprint and grain set to %s', async (filmGrain) => {
    const ratios = [{ name: '65:24', ratio: '65:24' }];
    const result = await engine.buildFirmware([], ratios, [], {
      dateStamp: true, filmGrain, filmEdge135: true, filmEdge135Stocks: three, hdrGainMap: true,
    });
    expect(Object.values(result.checks).every(Boolean)).toBe(true);
    const inspected = await engine.inspect(result.file);
    expect(inspected).toMatchObject({
      verified: true, dateStamp: true, filmEdge135Stocks: three, hdrGainMap: true,
      ratios: [expect.objectContaining({ name: '65:24', sizes: expect.arrayContaining([[6192, 2272]]) })],
    });
    expect(!!inspected.filmGrain).toBe(filmGrain);
  });
});
