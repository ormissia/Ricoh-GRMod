// SPDX-License-Identifier: GPL-2.0-only
// GR IV HDF 1.21 only. The Linux companion stays on the user's card.
import { FirmwareError } from '../../types';
import { AIR_CODE, AIR_EXPORTS } from '../../gr4v121/aspect/airdrop-code';
import { assembleWords, branchWord, movImmediate, movWord } from './arm';
import { expectWord, LANGUAGES, Patch, TEXT_CATALOG, widenTextRows } from './build';
import { installUiSkinPrivateFrame } from './uiskin/privateframe';
import { UI_SKIN_LAST_PLAYBACK_REPORT } from './uiskin/playback';

const load = (r: string, n: number) => `movw ${r}, #${n & 65535}; movt ${r}, #${n >>> 16}`;
const arm = (p: Patch, source: string) => p.append(at => assembleWords(source, at), 16);

function reserveState(p: Patch): number {
  // Allocate last, after any movie AF, photo border and night mode storage.
  const heap = 0x53ad4c4c, zero = 0x53000460;
  const state = 0x55830000 + movImmediate(p.word(heap));
  expectWord(p, heap, movWord(3, state & 65535));
  expectWord(p, heap + 4, movWord(3, 0x5583, true));
  if (state < 0x55839080 || state > 0x55839600 || p.word(zero) > state)
    throw new FirmwareError('unexpected-layout', 'AirDrop state overlaps the native heap');
  p.setWord(heap, movWord(3, (state + 4096) & 65535), 'AirDrop: reserve state before the heap');
  p.setWord(zero, state + 4096, 'AirDrop: clear state on boot');
  return state;
}

// Copy the native playback frame before live-view features install their
// own draw callbacks. The Modern theme already provides its own copy.
export function airDropFrame(p: Patch) {
  const root = 0x53ecf928;
  return installUiSkinPrivateFrame(p, { [root]: 0x53593c54 }, { forceFullRootVtables: [root] });
}

// Keep the Fn controller and its delete actions untouched. Reuse just its
// list layout routine with the row record supplied in r1 instead of the
// camera's static delete choices. Internal branches remain PC-relative.
function playbackList(p: Patch, state: number) {
  widenTextRows(p, 1554);
  for (let lang = 0; lang < LANGUAGES; ++lang) {
    const row = p.word(TEXT_CATALOG + 4 * lang);
    for (let i = 0; i < 5; ++i) {
      const slot = row + (1550 + i) * 4;
      expectWord(p, slot, 0);
      p.setWord(slot, state + 16 + 96 * i, 'AirDrop: native popup label');
    }
  }
  const start = 0x531f1d50, end = 0x531f1e90;
  expectWord(p, 0x531f1d64, movWord(5, 0x5dc8));
  expectWord(p, 0x531f1d70, movWord(5, 0x53dd, true));
  expectWord(p, 0x53dd5d38, 13); // list
  expectWord(p, 0x53594768, 0xe1a0c00d); // list cursor
  for (const addr of [0x5323e7c8, 0x5323ee78, 0x53240640]) expectWord(p, addr, 0xe1a0c00d);
  return p.append(at => Array.from({ length: (end - start) / 4 }, (_, i) => {
    const site = start + i * 4, word = p.word(site);
    if (site === 0x531f1d64) return 0xe1a05001; // mov r5, r1
    if (site === 0x531f1d70) return 0xe1a00000; // nop
    if (word >>> 24 !== 0xeb) return word;
    return branchWord(at + 4 * i, site + 8 + ((word << 8) >> 6), 14, true);
  }), 16);
}

export function installAirDrop(p: Patch, frame: ReturnType<typeof airDropFrame> | undefined, pending = 0): void {
  for (const addr of [0x535f3000, 0x535f43dc, 0x5300f01c, 0x53240ee0, 0x53909b08, 0x53241240, 0x53242154, 0x535963f0]) expectWord(p, addr, 0xe1a0c00d);
  expectWord(p, 0x5329ef54, 0xe2800a01); // playback storage getter
  expectWord(p, 0x5329ef58, 0xe5d002ce);
  expectWord(p, 0x5301cc78, movWord(3, 0x722c));
  expectWord(p, 0x5301cc7c, movWord(3, 0x553b, true));
  const state = reserveState(p);
  const layout = playbackList(p, state);
  const controller = Uint8Array.from(atob(AIR_CODE), c => c.charCodeAt(0));
  const code = p.append(controller, 16);

  // Both themes use the same single-picture controller, including its 100 ms
  // timer. Hook its methods, leaving the vtable's pending-preview exit intact.
  for (const [site, offset, args] of [
    [0x53195b64, AIR_EXPORTS.air_enter, `mov r1, r0; ${load('r2', pending)}; ${load('r3', layout)}`],
    [0x53191154, AIR_EXPORTS.air_exit, ''],
    [0x53196910, AIR_EXPORTS.air_tick, ''],
  ] as const) {
    const tick = site === 0x53196910;
    expectWord(p, site, tick ? branchWord(site, 0x53750a58, 14, true) : 0xe1a0c00d);
    const resume = tick ? 'b #0x53750a58' : `mov ip, sp; b #${site + 4}`;
    const target = arm(p, `push {r0-r3, ip, lr}; ${args}
      ${load('r0', state)}; bl #${code + offset}; pop {r0-r3, ip, lr}; ${resume}`);
    p.setWord(site, branchWord(site, target, 14, tick), 'AirDrop: single-picture playback lifecycle');
  }

  // Before raw OK (8) becomes trigger 50. Other switches pass straight
  // through outside the panel, including Fn, Play, and shutter.
  const site = 0x5325825c;
  expectWord(p, site, 0xe1d130b0);
  const keys = arm(p, `ldrh r3, [r1]; cmp r3, #8; beq check
    ${load('ip', state)}; ldr ip, [ip]; cmp ip, #0; beq pass
    check: push {r0-r3, ip, lr}; ${load('r0', state)}
    bl #${code + AIR_EXPORTS.air_key}; cmp r0, #0; pop {r0-r3, ip, lr}
    movne r0, #1; bxne lr
    pass: b #${site + 4}`);
  p.setWord(site, branchWord(site, keys), 'AirDrop: playback OK and panel keys');

  // Only the playback canvas is redrawn. Keep the native image plane behind
  // it and preserve Modern's layout preparation and full-root invalidation.
  const draw = arm(p, `${load('r2', state)}; b #${code + AIR_EXPORTS.air_draw}`);
  const symbols = frame?.symbols ?? UI_SKIN_LAST_PLAYBACK_REPORT!.symbols;
  const bl = symbols.private_canvas_frame + 0xcc;
  expectWord(p, bl, branchWord(bl, symbols.private_root_dispatch, 14, true));
  p.setWord(bl, branchWord(bl, draw, 14, true), 'AirDrop: private playback draw');
  if (frame) {
    const slot = 0x53dc2db0 + 0x30;
    expectWord(p, slot, 0x5318480c);
    const render = arm(p, `${load('ip', state)}; ldr ip, [ip]; cmp ip, #1
      blo #0x5318480c; b #${frame.controllerFrame}`);
    p.setWord(slot, render, 'AirDrop: playback canvas while the panel is open');
  }
}
