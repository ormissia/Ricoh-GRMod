// SPDX-License-Identifier: GPL-2.0-only
import { adr } from '../target';
import { FILMEDGE_CATALOG } from '../../gr4v121/aspect/filmedge-catalog';
import { FILM_MENU_CODE, FILM_MENU_EXPORTS } from '../../gr4v121/aspect/filmedge-menu-code';
import { FirmwareError } from '../../types';
import { assembleWords, branchTarget, branchWord, movImmediate, movWord } from './arm';
import { Patch, expectWord, u32le, widenTextRows } from './build';
import {
  LIST_CONTROLLER_ID, SUBMENU_CONTROLLER_ID, TEXT_OFF, TOP_SET_TITLE, addListRecords, addSubmenuRecord,
  hookControllerFactory, installTexts, listTemplate, submenuTemplate, type StillLine,
} from './datestamp-menu';

export const FILMEDGE_MENU_ID = 0x02000200;
const OFF_ID = FILMEDGE_MENU_ID + 1;
const FORMAT_ID = FILMEDGE_MENU_ID + 16;
const STOCK_ID = FORMAT_ID + 1;
const TITLE = 1100;
const FORMAT = TITLE + FILMEDGE_CATALOG.length + 1;
const STOCK = FORMAT + 1;
const FORMAT_NAMES = STOCK + 1;
const LIST_TEXT = adr(0x5359e0ac), TOP_VALUE = adr(0x5359d740), SUB_VALUE = adr(0x535a64b4);
const NAMES = [
  'Okraj filmu', 'Filmkant', 'Film Border', 'Filmin reunus', 'Bordure de film', 'Filmrand', 'Περιθώριο φιλμ',
  'Filmszegély', 'Bordo pellicola', 'フィルム枠', '필름 테두리', 'Filmrand', 'Ramka filmu', 'Borda do filme',
  'Рамка плёнки', '片边', 'Borde de película', 'Filmkant', 'ขอบฟิล์ม', '片邊', 'Film kenarı',
];
const FORMATS = [
  'Formát filmu', 'Filmformat', 'Film Format', 'Filmikoko', 'Format de film', 'Filmformat', 'Φορμά φιλμ',
  'Filmformátum', 'Formato pellicola', 'フィルム判型', '필름 규격', 'Filmformaat', 'Format filmu', 'Formato de filme',
  'Формат плёнки', '画幅', 'Formato de película', 'Filmformat', 'รูปแบบฟิล์ม', '畫幅', 'Film formatı',
];
const STOCKS = [
  'Film', 'Film', 'Film Stock', 'Filmi', 'Pellicule', 'Film', 'Φιλμ',
  'Film', 'Pellicola', 'フィルム', '필름', 'Film', 'Film', 'Filme',
  'Плёнка', '胶卷', 'Película', 'Film', 'ฟิล์ม', '膠卷', 'Film',
];

export function filmEdgeLists(choices: readonly number[]): { formats: number[]; stocks: [number[], number[]] } {
  const film120 = choices.filter((id) => FILMEDGE_CATALOG[id - 1].supports120);
  return { formats: film120.length ? [0, 1] : [0], stocks: [Array.from(choices), film120] };
}

const load = (reg: string, value: number): string => `movw ${reg}, #${value & 65535}; movt ${reg}, #${value >>> 16}`;
const arm = (p: Patch, source: string): number => p.append((at) => assembleWords(source, at), 16);

export function filmEdgeMenu(patch: Patch, choices: number[]) {
  const { formats, stocks } = filmEdgeLists(choices);
  const membership = new Uint8Array(128);
  for (const f of formats) for (const id of stocks[f]) membership[id] |= 1 << f;
  const banks = stocks.map((rows) => patch.append(Uint8Array.from(rows), 4));
  const supported = patch.append(membership, 4);
  // The final installer fills the state pointer's RAM address after the other features reserve their storage.
  const context = patch.append(u32le([0, ...banks, ...stocks.map((rows) => rows.length), supported]), 4);
  const code = patch.append(Uint8Array.from(atob(FILM_MENU_CODE), (s) => s.charCodeAt(0)), 16);
  const callback = (name: keyof typeof FILM_MENU_EXPORTS, reg: string) =>
    arm(patch, `${load(reg, context)}; b #${code + FILM_MENU_EXPORTS[name]}`);
  const read = callback('fm_read', 'r0'), counters = callback('fm_counters', 'r0');
  const format = callback('fm_format', 'r0'), count = callback('fm_stock_count', 'r0');
  const stockAt = callback('fm_stock_at', 'r1'), remembered = callback('fm_remembered', 'r0');
  const choose = callback('fm_choose', 'r2'), save = callback('fm_save', 'r0');
  const stockText = arm(patch, `push {r4, lr}; bl #${read}; cmp r0, #0; mov r0, r0, lsr #1
    movwne r1, #${TITLE}; addne r0, r1, r0; moveq r0, #${TEXT_OFF}; pop {r4, pc}`);
  const draw = arm(patch, `push {r4, lr}; mov r4, r1; bl #${stockText}; mov r1, r0; mov r0, r4
    bl #${TOP_VALUE}; mov r0, r4; movw r1, #${TITLE}; pop {r4, lr}; b #${TOP_SET_TITLE}`);
  const line: StillLine = { id: FILMEDGE_MENU_ID, after: null, draw, hdfOnly: true };
  return { choices, formats, context, read, counters, format, count, stockAt, stockText, remembered, choose, save, line };
}

type FilmMenu = ReturnType<typeof filmEdgeMenu>;

/** A single ScrollListView serves the native select records. Its constructor normally reserves only
 * the maximum of the original 126 records. Each selected record still controls its visible row count. */
function reserveRows(p: Patch, count: number): void {
  const call = 0x531dd354, longest = 0x531d8d48;
  expectWord(p, call, branchWord(call, longest, 14, true));
  const sized = arm(p, `push {r4, lr}; bl #${longest}; cmp r0, #${count}; movlo r0, #${count}; pop {r4, pc}`);
  p.setWord(call, branchWord(call, sized, 14, true), 'film stock selector row capacity');
}

export function installFilmEdgeMenu(p: Patch, m: FilmMenu): void {
  const labels = [
    { id: TITLE, names: NAMES }, { id: FORMAT, names: FORMATS }, { id: STOCK, names: STOCKS },
    ...m.formats.map((f) => ({ id: FORMAT_NAMES + f, names: f ? '120' : '135' })),
    ...m.choices.map((id) => ({ id: TITLE + id, names: FILMEDGE_CATALOG[id - 1].name })),
  ];
  widenTextRows(p, Math.max(...labels.map((x) => x.id)));
  installTexts(p, labels);
  reserveRows(p, m.choices.length);

  const viewValue = (get: number, base: number) => arm(p, `push {r4, lr}; mov r4, r1; bl #${get}
    movw r1, #${base}; add r1, r1, r0; mov r0, r4; pop {r4, lr}; b #${SUB_VALUE}`);
  const sub = submenuTemplate(p), root = new DataView(sub.buffer);
  root.setUint16(2, TITLE, true);
  sub[6] = 3;
  const rootRows = [
    [TEXT_OFF, OFF_ID, 0], [FORMAT, FORMAT_ID, viewValue(m.format, FORMAT_NAMES)], [STOCK, STOCK_ID, viewValue(m.stockText, 0)],
  ];
  rootRows.forEach(([title, id, value], i) => {
    root.setUint16(8 + 2 * i, title, true);
    root.setUint32(0x14 + 4 * i, id, true);
    root.setUint32(0x28 + 4 * i, 540, true);
    root.setUint32(0x3c + 8 * i, value, true);
    root.setUint32(0x40 + 8 * i, 0, true);
  });
  addSubmenuRecord(p, FILMEDGE_MENU_ID, sub, 'film border options');

  const selectFormat = arm(p, `mov r0, #1; b #${m.choose}`);
  const selectStock = arm(p, `mov r0, #2; b #${m.choose}`);
  const showFormat = arm(p, `cmp r2, #${m.formats.length}; bxhs lr; mov r0, r1; movw r1, #${FORMAT_NAMES}
    add r1, r1, r2; b #${LIST_TEXT}`);
  const isFormat = arm(p, `push {r4, lr}; mov r4, r1; bl #${m.format}; cmp r0, r4; moveq r0, #1; movne r0, #0; pop {r4, pc}`);
  const showStock = arm(p, `push {r4, lr}; mov r4, r1; mov r0, r2; bl #${m.stockAt}; cmp r0, #0; popeq {r4, pc}
    movw r1, #${TITLE}; add r1, r1, r0; mov r0, r4; pop {r4, lr}; b #${LIST_TEXT}`);
  const isStock = arm(p, `push {r4, lr}; mov r0, r1; bl #${m.stockAt}; cmp r0, #0; popeq {r4, pc}
    mov r4, r0; bl #${m.remembered}; cmp r0, r4; moveq r0, #1; movne r0, #0; pop {r4, pc}`);
  const lists = [
    [FORMAT_ID, FORMAT, arm(p, `mov r0, #${m.formats.length}; bx lr`), showFormat, selectFormat, isFormat],
    [STOCK_ID, STOCK, m.count, showStock, selectStock, isStock],
  ];
  addListRecords(p, lists.map(([id, title, count, draw, set, current]) => {
    const record = listTemplate(p), v = new DataView(record.buffer);
    v.setUint16(4, title, true);
    for (const [offset, fn] of [[12, count], [20, draw], [36, set], [44, current]]) {
      v.setUint32(offset, fn, true);
      v.setUint32(offset + 4, 0, true);
    }
    return { id, record };
  }), 'film format and stock lists');
  hookControllerFactory(p, `${load('ip', FILMEDGE_MENU_ID)}; cmp r1, ip
    movweq r1, #${SUBMENU_CONTROLLER_ID & 65535}; movteq r1, #${SUBMENU_CONTROLLER_ID >>> 16}; beq prior
    ${load('ip', FORMAT_ID)}; sub ip, r1, ip; cmp ip, #1
    movwls r1, #${LIST_CONTROLLER_ID & 65535}; movtls r1, #${LIST_CONTROLLER_ID >>> 16}; b prior`, 'film border controllers');

  // Native OK and touch converge here with (controller, destination, current menu). Off is an action.
  const open = 0x531e417c, navigate = 0x5318408c, redrawRoot = 0x531e4478;
  expectWord(p, open, branchWord(open, navigate));
  const off = arm(p, `${load('ip', OFF_ID)}; cmp r1, ip; bne #${navigate}
    sub ip, ip, #1; cmp r2, ip; bne #${navigate}; push {r4, lr}; mov r4, r0
    mov r0, #0; mov r1, #0; bl #${m.choose}; mov r0, r4; pop {r4, lr}; b #${redrawRoot}`);
  p.setWord(open, branchWord(open, off), 'film border: confirm Off directly');

  // Shutdown Picture (record 74) may have already enlarged this APData store.
  const bound = 0x53aaa1b0, recordCount = 76, existing = p.word(bound);
  if (existing === 0xe58d9000) {
    const grow = p.append((at) => [movWord(3, recordCount), 0xe58d3000, branchWord(at + 8, bound + 4)], 16);
    p.setWord(bound, branchWord(bound, grow), 'APData: room for film settings record 75');
  } else {
    const grow = branchTarget(bound, existing);
    expectWord(p, grow, movWord(3, 75)); expectWord(p, grow + 4, 0xe58d3000);
    expectWord(p, grow + 8, branchWord(grow + 8, bound + 4));
    p.setWord(grow, movWord(3, recordCount), 'APData: room for film settings after power-off pictures');
  }
  const saveSite = 0x533f3f9c, before = p.word(saveSite);
  let original: number;
  if (before === 0xe1a0c00d) original = arm(p, `mov ip, sp; b #${saveSite + 4}`);
  else original = branchTarget(saveSite, before);
  const save = arm(p, `push {r4, lr}; bl #${original}; mov r4, r0; bl #${m.save}; mov r0, r4; pop {r4, pc}`);
  p.setWord(saveSite, branchWord(saveSite, save), 'film settings with original camera settings save');
}

export function finishFilmEdgeSettings(p: Patch, menu: FilmMenu): void {
  const heapStart = 0x53ad4c4c, zeroEnd = 0x53000460;
  const bases = [0x55839080, 0x55839280, 0x55839300];
  const word = p.word(heapStart), base = ((movImmediate(p.word(heapStart + 4)) << 16) | movImmediate(word)) >>> 0;
  if (!bases.includes(base) || p.word(zeroEnd) > base) throw new FirmwareError('unexpected-layout', 'film settings heap layout');
  expectWord(p, heapStart, movWord(3, base & 0xffff));
  expectWord(p, heapStart + 4, movWord(3, base >>> 16, true));
  expectWord(p, menu.context, 0);
  const after = base + 0x80;
  p.setWord(menu.context, base, 'film settings: the initially empty runtime slot');
  p.setWord(heapStart, movWord(3, after & 65535), 'film settings: reserve an aligned slot before the heap');
  p.setWord(zeroEnd, after, 'film settings: clear the slot at startup');
}
