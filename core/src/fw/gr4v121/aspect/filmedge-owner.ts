// SPDX-License-Identifier: GPL-2.0-only
import { assembleWords, branchWord } from '../../gr4v120/aspect/arm';
import { expectWord, type Patch } from '../../gr4v120/aspect/build';
import { installPendingFilmPlayback } from './filmedge-playback';

const budget = 0x5373737c;
const maximum = 0x538ada98;
const target = 0x538ad828;
const store = 0x53730ee0;
const release = 0x5374e1e0;

function captureDimensions(patch: Patch, sensorWindow: boolean): number {
  // ImageGeometry::GetImageSize uses VFP s0 for the photo's crop factor.
  return patch.append(at => assembleWords(`
    push {r4, r5, r6, lr}
    mov r4, r0
    mov r5, r1
    mov r6, r2
    bl #${0x538f8bb0}
    bl #${0x538f8d24}
    ldr ip, [r0]
    ldr ip, [ip, #8]
    ${sensorWindow ? 'mov r1, #0' : 'ldrb r1, [r4, #0x7e0]'}
    ldrb r2, [r4, #0x7da]
    mov r3, r5
    add r4, r4, #0x700
    vldr s0, [r4, #0xdc]
    sub sp, sp, #8
    str r6, [sp]
    mov lr, pc
    bx ip
    add sp, sp, #8
    pop {r4, r5, r6, pc}`, at), 16);
}

export function filmCaptureBudgetMethods(patch: Patch): number[] {
  return [budget, target, maximum, 0x538ad7e0, 0x538ada18, 0x538ad58c, 0x538ad56c, captureDimensions(patch, false),
    0x537334dc, 0x53733490, 0x537334c0, 0x537370a0];
}

export function installRawGainCapture(patch: Patch, ctx: number, module: number, hdrSwitch: number, hlgSkip: string, film: boolean): void {
  const site = 0x537460f8, getConfig = 0x537341bc;
  const dimensions = captureDimensions(patch, true);
  expectWord(patch, site, branchWord(site, getConfig, 14, true));
  const hook = patch.append(at => assembleWords(`
    cmp r1, #4
    bne #${getConfig}
    push {r0-r3, ip, lr}
    movw ip, #${hdrSwitch & 0xffff}; movt ip, #${hdrSwitch >>> 16}
    ldrb ip, [ip]; tst ip, #1; bne off
    ${hlgSkip}
    mov r2, r0
    movw r3, #${dimensions & 0xffff}; movt r3, #${dimensions >>> 16}
    movw r0, #${ctx & 0xffff}; movt r0, #${ctx >>> 16}
    mov r1, #5
    bl #${module}
    off: pop {r0-r3, ip, lr}
    b #${getConfig}`, at), 16);
  patch.setWord(site, branchWord(site, hook, 14, true), 'Sample this photo before Pipe1 develops its Bayer input');
  if (!film) installCaptureRelease(patch, ctx, module, 6);
}

function installCaptureRelease(patch: Patch, ctx: number, module: number, op: number): void {
  const site = 0x5374e3cc;
  expectWord(patch, site, branchWord(site, release, 14, true));
  const hook = patch.append(at => assembleWords(`
    push {r0, r1, r4, lr}
    mov r2, r1
    mov r1, #${op}
    movw r0, #${ctx & 0xffff}; movt r0, #${ctx >>> 16}
    bl #${module}
    pop {r0, r1, r4, lr}
    b #${release}`, at), 16);
  patch.setWord(site, branchWord(site, hook, 14, true), 'Release still capture photo attachments');
}

export function installFilmCaptureOwner(patch: Patch, ctx: number, module: number): void {
  const context = `movw r0, #${ctx & 0xffff}; movt r0, #${ctx >>> 16}`;
  const call = (address: number, original: number, replacement: number, name: string): void => {
    expectWord(patch, address, branchWord(address, original, 14, true));
    patch.setWord(address, branchWord(address, replacement, 14, true), name);
  };
  // Execute has copied pictures[] into its stack packet by now. r4 still holds
  // the config, and [r1 + 8] points at the packet's first picture slot.
  const submit = 0x53905bd4;
  expectWord(patch, 0x53728878, 0xe5914008);
  expectWord(patch, 0x53728950, 0xe5832a04);
  const submitCall = patch.append(at => assembleWords(`
    push {r0-r3, ip, lr}
    mov r2, r4
    ldr r3, [r1, #8]
    mov r1, #51
    ${context}
    bl #${module}
    pop {r0-r3, ip, lr}
    b #${submit}`, at), 16);
  call(0x53728974, submit, submitCall, 'Render the film border before JPEG task submission');
  const budgetCall = patch.append(at => assembleWords(`
    mov r2, r0
    mov r1, #20
    ${context}
    b #${module}`, at), 16);
  call(0x537375a0, budget, budgetCall, '135 still capture main JPEG allocation budget');
  for (const [address, original, op] of [[0x53737110, maximum, 21], [0x537371e8, target, 22]]) {
    const partitionCall = patch.append(at => assembleWords(`
      push {r4, lr}
      mov r3, r1
      mov r2, r0
      mov r1, #${op}
      ${context}
      bl #${module}
      pop {r4, pc}`, at), 16);
    call(address, original, partitionCall, '135 still capture main JPEG partition');
  }
  const storeCall = patch.append(at => assembleWords(`
    push {r4, r5, r6, lr}
    mov r4, r1
    mov r5, r2
    mov r6, r3
    bl #${store}
    push {r0, r1}
    sub sp, sp, #8
    str r4, [sp]
    ldr r2, [r5, #0x34]
    mov r3, r6
    mov r1, #23
    ${context}
    bl #${module}
    add sp, sp, #8
    pop {r0, r1}
    pop {r4, r5, r6, pc}`, at), 16);
  for (const address of [0x53732180, 0x5373219c, 0x537321b4])
    call(address, store, storeCall, '135 still capture photo geometry for playback and metadata');
  const storeCapture = 0x538e61f8;
  const checkPhoto = patch.append(at => assembleWords(`
    push {r0-r3, ip, lr}
    ldr r2, [r1, #8]
    mov r1, #25
    ${context}
    bl #${module}
    cmp r0, #0
    pop {r0-r3, ip, lr}
    beq #${storeCapture}
    mvn r0, #0
    bx lr`, at), 16);
  call(0x538e7bc0, storeCapture, checkPhoto, '135 report an incomplete capture before creating its JPEG');
  const reviewScreen = patch.append(at => assembleWords(`
    mov r2, r0
    mov r1, #26
    ${context}
    b #${module}`, at), 16);
  call(0x538208b4, 0x53820330, reviewScreen, '135 read the framed photo screen preview on first playback');
  for (const [site, original, op, stacked] of [
    [0x536c7c00, 0x536c6f18, 27, 1],
    [0x536c6e94, 0x536c6810, 28, 0],
    [0x537036e4, 0x5370a244, 29, 1],
  ]) {
    const singleCall = patch.append(at => assembleWords(`
      ${stacked ? 'ldr ip, [sp]' : ''}
      push {r0-r3, ip, lr}
      mov r2, sp
      mov r1, #${op}
      ${context}
      bl #${module}
      add sp, sp, #20
      pop {pc}`, at), 16);
    call(site, original, singleCall, '135 use the same open photo for full-size single playback');
  }
  installCaptureRelease(patch, ctx, module, 24);
  installPendingFilmPlayback(patch, ctx, module);
}
