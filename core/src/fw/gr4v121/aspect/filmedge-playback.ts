// SPDX-License-Identifier: GPL-2.0-only
import { assembleWords, branchWord } from '../../gr4v120/aspect/arm';
import { expectWord, type Patch } from '../../gr4v120/aspect/build';

export function installPendingFilmPlayback(p: Patch, ctx: number, module: number): void {
  const op = (n: number) => `movw r0, #${ctx & 0xffff}; movt r0, #${ctx >>> 16}; mov r1, #${n}; bl #${module}`;
  const arm = (source: string) => p.append((at) => assembleWords(source, at), 16);
  const hook = (site: number, original: number, link: boolean, replacement: number, name: string) => {
    expectWord(p, site, branchWord(site, original, 14, link));
    p.setWord(site, branchWord(site, replacement, 14, link), name);
  };
  const before = (n: number, tail: string) => arm(`
    push {r0-r3, ip, lr}; ${op(n)}; pop {r0-r3, ip, lr}; ${tail}`);

  hook(0x5325841c, 0x53258098, false, before(30, 'b #0x53258098'), 'Bind pending preview to the Play button');
  const start = arm(`
    push {r0, r1, r4, lr}; ${op(31)}; mov r2, r0
    pop {r0, r1, r4, lr}; b #0x53193950`);
  hook(0x53195bb8, 0x53193950, true, start, 'Tag the first single-picture request');
  hook(0x53195cf4, 0x53193950, false, start, 'Keep the same photo on a single-picture retry');
  const clone = arm(`
    push {r0, r4, r5, lr}; bl #0x5379e81c
    ldr r2, [sp]; ${op(32)}; pop {r0, r4, r5, pc}`);
  hook(0x532638c8, 0x5379e81c, true, clone, 'Associate the exact queued single-picture command');
  const postInit = arm(`
    push {r0-r3, ip, lr}; add r2, sp, #8; ${op(33)}
    pop {r0-r3, ip, lr}; b #0x5325e950`);
  hook(0x532634c4, 0x5325e950, true, postInit, 'Carry the Play generation into the first album request');
  const initialize = arm(`
    push {r0-r2, r4, r5, lr}; mov r2, r7; ldr r3, [fp, #-0x40]; ${op(34)}
    ldr r0, [sp]; ldr r1, [sp, #4]; ldr r2, [sp, #8]; bl #0x536bc47c; mov r4, r0; ${op(38)}
    mov r0, r4; add sp, sp, #12; pop {r4, r5, pc}`);
  hook(0x536c1988, 0x536bc47c, true, initialize, 'Recover the generation before native album setup');
  hook(0x536ca60c, 0x536eb59c, true, before(36, 'b #0x536eb59c'), 'Display buffered preview before the album waits on media');
  const single = arm(`
    push {r0, r1, r4, lr}; mov r2, r1; ${op(35)}
    ldr r0, [sp]; ldr r1, [sp, #4]; bl #0x536c0658; mov r4, r0; ${op(38)}
    mov r0, r4; add sp, sp, #8; pop {r4, pc}`);
  hook(0x536c15f4, 0x536c0658, true, single, 'Match preview to the original single-picture request');
  const gate = arm(`
    push {r4, lr}; ${op(37)}; pop {r4, pc}`);
  hook(0x536c9f18, 0x536c6680, true, gate, 'Prepare first frame and select its exact saved file');
  const lookup = arm(`
    push {r0-r3, ip, lr}; mov r2, sp; ${op(41)}; add sp, sp, #20; pop {pc}`);
  hook(0x536fea24, 0x53701868, false, lookup, 'Resolve the pending photo on the native Media task');
  const store = arm(`
    push {r0-r3, ip, lr}
    ldr r2, [r1, #0x134]; add r3, r1, #0x480
    ldrh ip, [r3, #8]; ldrh r1, [r3, #10]; orr ip, r1, ip, lsl #16
    ldrb r3, [r3, #12]; sub sp, sp, #8; str ip, [sp]; ${op(40)}
    add sp, sp, #8; pop {r0-r3, ip, lr}; b #0x538e42c0`);
  hook(0x538e6654, 0x538e42c0, true, store, 'Bind the pending capture to the assigned DCF file');

  const direction = 0x53193a6c;
  expectWord(p, direction, 0xe1a0c00d);
  p.setWord(direction, branchWord(direction, before(39, `mov ip, sp; b #${direction + 4}`)), 'Cancel pending preview when browsing');
  const exit = 0x53dc2dd0;
  expectWord(p, exit, 0x53191154);
  p.setWord(exit, before(39, 'b #0x53191154'), 'Cancel pending preview when leaving single playback');
}
