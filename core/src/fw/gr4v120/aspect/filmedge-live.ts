// SPDX-License-Identifier: GPL-2.0-only
import { FirmwareError } from '../../types';
import { FILM_MENU_EXPORTS } from '../../gr4v121/aspect/filmedge-menu-code';
import { assembleWords, branchTarget, branchWord } from './arm';
import { OFFICIAL_RTOS_LENGTH, Patch, Program, expectWord, u16le, u32le, type RatioEntry } from './build';
import { FACTORY } from './facts';
import type { filmEdgeMenu } from './filmedge-menu';
import { SCREEN_W, SCREEN_H } from './geometry';
import { LOOK_STASH } from './lookstash';
import { UI_SKIN_LAST_LIVE_REPORT } from './uiskin/liveview';
import { UI_SKIN_LAST_RUNTIME_REPORT } from './uiskin/runtime';

const LIVE_CONTROLLER = 0x53dc0d48;
const ADJ_CONTROLLER = 0x53dcb420;
const CANVAS = 0x53ecf928;
const PREPARE = 0x535ab778;
const DRAW_SITE = 0x53591aa0;
const GROUP_DRAW = 0x53593c54;

function liveAspects(p: Patch, ratios: readonly RatioEntry[]): number {
  const sizes = Array<number>(256 * 2).fill(0);
  for (const { id, screen } of FACTORY) sizes.splice(id * 2, 2, screen[2], screen[3]);
  for (const { id, geometry: { screen } } of ratios) sizes.splice(id * 2, 2, screen.width, screen.height);
  return p.append(u16le(sizes), 4);
}

export function installFilmLivePreview(
  p: Patch, menu: ReturnType<typeof filmEdgeMenu>, fn: number, jpeg: { drawLive: number; fitLive: number; gateInset: number },
  ratios: readonly RatioEntry[], modern: boolean, hlgStyle?: number,
): number {
  const context = p.append(u32le([menu.context, fn, jpeg.drawLive, jpeg.fitLive, liveAspects(p, ratios),
    hlgStyle === undefined ? 0 : LOOK_STASH, hlgStyle ?? 0, SCREEN_W, SCREEN_H, jpeg.gateInset]), 4);
  const load = (reg: string) => `movw ${reg},#${context & 65535}; movt ${reg},#${context >>> 16}`;
  const callback = (name: keyof typeof FILM_MENU_EXPORTS) => menu.code + FILM_MENU_EXPORTS[name];
  const arm = (source: string) => p.append((at) => assembleWords(source, at), 16);
  const update = (vtable: number, adj: boolean) => {
    const slot = vtable + 0x2c;
    const prior = p.word(slot);
    const wrapper = arm(`push {r4,lr}; mov r4,r0; bl #${prior}; mov r0,r4; ${load('r1')};
      mov r2,#${Number(adj)}; bl #${callback('fm_live_update')}; pop {r4,pc}`);
    p.setWord(slot, wrapper, 'live border: update after the native controller');
  };
  update(LIVE_CONTROLLER, false);
  update(ADJ_CONTROLLER, true);

  // Changes invalidate on the UI loop. Promote dirty children on the affected canvas so it clears the guide just once.
  const prepare = arm(`push {r4,lr}; mov r4,r0; bl #${PREPARE}; mov r0,r4;
    ${load('r1')}; bl #${callback('fm_live_prepare')}; pop {r4,pc}`);
  expectWord(p, CANVAS + 0x48, PREPARE);
  p.setWord(CANVAS + 0x48, prepare, 'live border: repaint the guide under dirty widgets');

  const drawing = (controller: 'r8' | 'r2', target: number) => arm(`push {r0-r3,ip,lr}; mov r2,${controller};
    ${load('r3')}; bl #${callback('fm_live_draw')}; pop {r0-r3,ip,lr}; b #${target}`);
  const original = p.word(DRAW_SITE);
  const target = branchTarget(DRAW_SITE, original);
  if (original >>> 24 !== 0xeb ||
      (target !== GROUP_DRAW && (target < 0x53000000 + OFFICIAL_RTOS_LENGTH || target >= p.next(4))))
    throw new FirmwareError('unexpected-layout', 'live border: native canvas drawing');
  p.setWord(DRAW_SITE, branchWord(DRAW_SITE, drawing('r8', target), 14, true), 'live border: under the native widgets');

  const program = new Program(p);
  if (modern) {
    const live = UI_SKIN_LAST_LIVE_REPORT?.symbols;
    const wheel = UI_SKIN_LAST_RUNTIME_REPORT?.symbols;
    if (!live || !wheel)
      throw new FirmwareError('internal', 'live border: missing Modern view bindings');
    update(live.live_controller_vtable, false);
    update(wheel.wheel05_adj_controller, true);
    for (const [entry, start] of [[live.live_root_draw, 0xe92d47f0], [wheel.wheel05_root_draw, 0xe92d53f0]]) {
      expectWord(p, entry, start);
      p.setWord(entry, branchWord(entry, drawing('r2', program.target(entry))), 'live border: under the Modern widgets');
    }
  }

  const replaceCall = (site: number, native: number, wrapper: number, reason: string) => {
    expectWord(p, site, branchWord(site, native, 14, true));
    p.setWord(site, branchWord(site, wrapper, 14, true), reason);
  };
  // Refit style changes even when the stock LCD task does not change the input.
  const video = 0x5392f3a0;
  replaceCall(0x5392f7a8, video, arm(`push {r4,lr}; mov r4,r0; bl #${video}; mov r0,r4;
    ${load('r1')}; bl #${callback('fm_live_video')}; pop {r4,pc}`), 'live border: fit the LCD video plane');

  // Retain the device in the native Main setup's unused stack word before r6 becomes the input descriptor.
  const pickInput = 0x5392c024, setGeometry = 0x5392c13c, geometryDone = 0x5392c17c;
  program.expect(0x5392bfc4, 'sub sp,sp,#0x24', 'live border: native Main setup stack');
  program.expect(pickInput, 'ldrb r3,[r6,#0xaa]', 'live border: native Main input');
  program.expect(setGeometry, 'ldr r1,[fp,#-0x30]', 'live border: native Main geometry');
  program.expect(geometryDone, 'mov r0,r4', 'live border: native Main setup exit');
  p.setWord(pickInput, branchWord(pickInput, arm(`str r6,[fp,#-0x2c]; ldrb r3,[r6,#0xaa]; b #${pickInput + 4}`)),
    'live border: retain the LCD device during input setup');
  p.setWord(setGeometry, branchWord(setGeometry, arm(`mov r0,r5; ldr r1,[fp,#-0x2c]; ${load('r2')};
    bl #${callback('fm_live_configure')}; cmp r0,#0; bne #${geometryDone}; ldr r1,[fp,#-0x30]; b #${setGeometry + 4}`)),
    'live border: program fitted geometry during native input setup');

  // Change the destination of the stock AF/grid projection. Its virtual input remains the native camera geometry.
  const projection = 0x537a1af0;
  replaceCall(0x533b04fc, projection, arm(`push {r0-r3,ip,lr}; mov r0,r2; ${load('r1')};
    bl #${callback('fm_live_project')}; pop {r0-r3,ip,lr}; b #${projection}`), 'live border: project AF and grid to the fitted viewport');
  const touch = (reg: 'r1' | 'r2', original: number, begin: boolean) =>
    arm(`push {r0-r3,ip,lr}; mov r0,${reg}; ${load('r1')}; mov r2,#${Number(begin)}; bl #${callback('fm_live_touch')};
      cmp r0,#0; pop {r0-r3,ip,lr}; ${begin ? 'moveq r0,#0; bxeq lr;' : ''} b #${original}`);
  replaceCall(0x5327538c, 0x533ae834, touch('r1', 0x533ae834, true), 'live border: touch AF starts inside the photo');
  const pointer = touch('r2', 0x53275d14, false);
  for (const site of [0x53275ff0, 0x5327610c, 0x53276204])
    replaceCall(site, 0x53275d14, pointer, 'live border: map touch AF to native coordinates');
  return arm(`${load('r0')}; b #${callback('fm_live_active')}`);
}
