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

  // The Play switch releases with raw event 0x1d (logical action 0x15).
  hook(0x5325879c, 0x53258098, false, before(30, 'b #0x53258098'), 'Bind pending preview to the Play button');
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
    push {r4, lr}; sub sp, sp, #8; ldr ip, [fp, #-0x40]; str ip, [sp]
    mov r2, r0; mov r3, r7; ${op(34)}; add sp, sp, #8; pop {r4, pc}`);
  hook(0x536c1988, 0x536bc47c, true, initialize, 'Defer album setup until the pending capture can be shown');
  hook(0x536c1974, 0x536bc504, true, before(46, 'b #0x536bc504'), 'Drop deferred album setup when leaving playback');
  for (const [site, original] of [[0x536c1adc, 0x536bc614], [0x536c19e0, 0x536bc68c], [0x536c19ec, 0x536bc70c]]) {
    const browse = arm(`push {r0-r3, ip, lr}; mov r2, r0; ${op(47)}; pop {r0-r3, ip, lr}; b #${original}`);
    hook(site, original, true, browse, 'Resume deferred album setup for native browsing');
  }
  const single = arm(`
    push {r4, lr}; mov r2, r0; mov r3, r1; ${op(35)}; pop {r4, pc}`);
  hook(0x536c15f4, 0x536c0658, true, single, 'Present the pending capture before loading its file');
  const refresh = arm(`
    push {r0-r3, ip, lr}; ${op(38)}; cmp r0, #0; pop {r0-r3, ip, lr}
    bxne lr; b #${start}`);
  hook(0x53196964, 0x53193950, true, refresh, 'Leave pending playback retries to the single-picture timer');
  const tick = arm(`
    push {r0-r3, ip, lr}; ldr ip, [r4, #0x124]; cmp ip, #0x04000001; bne rearm
    ${op(36)}; cmp r0, #0; beq rearm
    mov r2, r0; mov r0, r4; mov r1, #2; bl #0x53193950
    rearm: pop {r0-r3, ip, lr}; b #0x53240cac`);
  hook(0x53196968, 0x53240cac, true, tick, 'Retry a pending frame or load its completed file on the playback timer');
  const gate = arm(`
    push {r4, lr}; ${op(37)}; pop {r4, pc}`);
  hook(0x536c9f18, 0x536c6680, true, gate, 'Select the completed capture by its exact saved file');
  const reply = arm(`
    cmp r1, #1; bne #0x536c9b64
    push {r0-r3, ip, lr}; ${op(48)}; cmp r0, #0; pop {r0-r3, ip, lr}
    bxne lr; b #0x536c9b64`);
  hook(0x536ca08c, 0x536c9b64, true, reply, 'Keep the preview while the completed capture reaches the album index');
  const followup = arm(`
    push {r0-r3, ip, lr}; ${op(49)}; cmp r0, #0; pop {r0-r3, ip, lr}
    movne r0, #0; bxne lr; b #0x536c6470`);
  hook(0x536c073c, 0x536c6470, true, followup, 'Suppress secondary display of an old album image during a retry');
  const commit = arm(`
    push {r0-r3, ip, lr}; mov r2, sp; ${op(42)}; add sp, sp, #20; pop {pc}`);
  hook(0x536c6b6c, 0x536c33a4, true, commit, 'Cancel stale single playback before display submit');
  const lookup = arm(`
    push {r0-r3, ip, lr}; mov r2, sp; ${op(41)}; add sp, sp, #20; pop {pc}`);
  hook(0x536fea24, 0x53701868, false, lookup, 'Resolve the pending photo on the native Media task');
  const store = arm(`
    push {r0-r3, ip, lr}
    ldr r2, [r1, #0x134]; mov r3, r1; ${op(40)}
    pop {r0-r3, ip, lr}; b #0x538e42c0`);
  hook(0x538e6654, 0x538e42c0, true, store, 'Bind the pending capture to the assigned DCF file');
  const written = arm(`
    push {r4, lr}; mov r4, r0; bl #0x537d4598
    push {r0, r1}; mov r3, r0; ldr r2, [r4, #0x10]; ${op(45)}
    pop {r0, r1}; pop {r4, pc}`);
  hook(0x538e3ad8, 0x537d4598, true, written, 'Signal the exact file write to the playback timer');

  const direction = 0x53193a6c;
  expectWord(p, direction, 0xe1a0c00d);
  p.setWord(direction, branchWord(direction, before(39, `mov ip, sp; b #${direction + 4}`)), 'Cancel pending preview when browsing');
  const exit = 0x53dc2dd0;
  expectWord(p, exit, 0x53191154);
  p.setWord(exit, before(39, 'b #0x53191154'), 'Cancel pending preview when leaving single playback');
}
