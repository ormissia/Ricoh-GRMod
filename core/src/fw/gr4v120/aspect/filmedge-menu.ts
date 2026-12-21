// SPDX-License-Identifier: GPL-2.0-only
import { FILMEDGE_CATALOG } from '../../gr4v121/aspect/filmedge-catalog';
import { FILMEDGE_FORMAT_NAMES, GR_BORDER_STYLES, filmEdgeLists } from '../../gr4v121/aspect/filmedge-selection';
import {
  FILM_COVER_SIZE, FILM_FORMAT_ICON_WIDTH, FILM_ROW_ICON_SIZE, filmEdgeCoverIndex, filmEdgeCoverRgba,
  filmEdgeFormatRgba,
} from '../../gr4v121/aspect/filmedge-covers';
import { FILM_MENU_CODE, FILM_MENU_EXPORTS } from '../../gr4v121/aspect/filmedge-menu-code';
import { FILM_PREVIEW_WIDTH, FILM_PREVIEW_HEIGHT, filmEdgePreviewIndex, filmEdgePreviewRgba } from '../../gr4v121/aspect/filmedge-previews';
import { grBorderPreview, grBorderRgba } from '../../gr4v121/aspect/gr-border-images';
import { GR_BORDER_FORMAT_ICON, GR_BORDER_ICON, GR_BORDER_ICONS } from '../../gr4v121/aspect/gr-border-previews';
import { FirmwareError } from '../../types';
import { appendAdjFunction } from './adjslots';
import { SHUTDOWN_PICTURE_ID } from './shutdown';
import { assembleWords, branchTarget, branchWord, movImmediate, movWord } from './arm';
import { ICON_CATALOG, TEXT_CATALOG, Patch, expectWord, u16le, u32le, widenTextRows } from './build';
import { BATTERY_ICON_ID } from './battery';
import { addMenuIcons, drawMenuIconTile } from './viewmenu';
import {
  ICON_OFF, ICON_ON, LIST_CONTROLLER_ID, SUBMENU_CONTROLLER_ID, TEXT_OFF, TEXT_ON,
  addListRecords, addSubmenuRecord, hookControllerFactory, installTexts, listTemplate, submenuTemplate, type StillLine,
} from './datestamp-menu';

export const FILMEDGE_MENU_ID = 0x02000200;
const MODE_ID = FILMEDGE_MENU_ID + 1;
const GATE_ID = FILMEDGE_MENU_ID + 2;
const FIRST_STOCK_MENU = FILMEDGE_MENU_ID + 16;
const TITLE = 1100;
const FORMAT_TITLE = TITLE + FILMEDGE_CATALOG.length + 1;
const GR_FORMAT = 2;
const GR_SELECTION = 0x100;
const MODE_TITLE = FORMAT_TITLE + GR_FORMAT + GR_BORDER_STYLES.length + 1;
const HIDDEN_TITLE = MODE_TITLE + 1;
const ADJ_BACK_TITLE = HIDDEN_TITLE + 1;
const GATE_TITLE = ADJ_BACK_TITLE + 1;
const GATE_HELP_TITLE = GATE_TITLE + 1;
const FIRST_GATE_TITLE = GATE_HELP_TITLE + 1;
// Above the Modern skin's 66 contiguous slots and below the end of the native icon catalog.
const FORMAT_ICON = 1216;
const COVER_ICON = FORMAT_ICON + 2;
const GR_FORMAT_ICON = 1260;
const GR_STYLE_ICON = GR_FORMAT_ICON + 1;
const ADJ_BORDER_ICON = GR_STYLE_ICON + GR_BORDER_STYLES.length;
const ADJ_BACK_ICON = ADJ_BORDER_ICON + 1;
const HIDDEN_ICON = ADJ_BACK_ICON + 1;
const FIRST_GATE_ICON = HIDDEN_ICON + 1;
const MODE_TITLES = [TEXT_OFF, TEXT_ON, HIDDEN_TITLE];
const MODE_ICONS = [ICON_OFF, ICON_ON, HIDDEN_ICON];
const GATE_OPTIONS = [
  ['Square', '方角', '方角'], ['Eared', '带耳', '帶耳'], ['Shouldered', '带肩', '帶肩'],
] as const;
const GATE_TITLES = GATE_OPTIONS.map((_, i) => FIRST_GATE_TITLE + i);
const GATE_ICONS = GATE_OPTIONS.map((_, i) => FIRST_GATE_ICON + i);
const DISABLED_GATE_ICONS = GATE_ICONS.map((id) => id + GATE_ICONS.length);
const DEFAULT_FILM_GATE = 0;
const NAMES = [
  'Okraj filmu', 'Filmkant', 'Film Border', 'Filmin reunus', 'Bordure de film', 'Filmrand', 'Περιθώριο φιλμ',
  'Filmszegély', 'Bordo pellicola', 'フィルム枠', '필름 테두리', 'Filmrand', 'Ramka filmu', 'Borda do filme',
  'Рамка плёнки', '边框', 'Borde de película', 'Filmkant', 'ขอบฟิล์ม', '邊框', 'Film kenarı',
];
const borderNames = ([english, simplified, traditional]: readonly [string, string, string]) =>
  NAMES.map((_, i) => i === 15 ? simplified : i === 19 ? traditional : english);
const formatIconId = (f: number) => f === GR_FORMAT ? GR_FORMAT_ICON : FORMAT_ICON + f;

const load = (reg: string, value: number): string => `movw ${reg}, #${value & 65535}; movt ${reg}, #${value >>> 16}`;
const arm = (p: Patch, source: string): number => p.append((at) => assembleWords(source, at), 16);

export function filmEdgeMenu(patch: Patch, choices: number[], grOrder: number[]) {
  const { formats: filmFormats, stocks } = filmEdgeLists(choices);
  const formats = [...filmFormats, GR_FORMAT];
  const rows = [...stocks, grOrder];
  const membership = new Uint8Array(128);
  const coverIds = new Array<number>(GR_SELECTION + GR_BORDER_STYLES.length + 1).fill(ICON_OFF);
  for (const f of filmFormats) for (const id of stocks[f]) {
    membership[id] |= 1 << f;
    coverIds[2 * id + f] = COVER_ICON + filmEdgeCoverIndex(id, f === 1);
  }
  GR_BORDER_STYLES.forEach((_, i) => { coverIds[GR_SELECTION + i + 1] = GR_STYLE_ICON + i; });
  const covers = patch.append(u16le(coverIds), 4);
  const banks = rows.map((list) => patch.append(Uint8Array.from(list), 4));
  const supported = patch.append(membership, 4);
  // The final installer fills the state pointer's RAM address after the other features reserve their storage.
  const context = patch.append(u32le([0, ...banks, ...rows.map((list) => list.length), supported,
    0, 0, 0, TITLE, FORMAT_TITLE, FORMAT_TITLE + GR_FORMAT, covers, FORMAT_ICON, GR_FORMAT_ICON, MODE_TITLE, 0,
    ADJ_BACK_TITLE, ADJ_BACK_ICON, ...MODE_TITLES, ...MODE_ICONS,
    DEFAULT_FILM_GATE, GATE_HELP_TITLE, ...GATE_TITLES, ...GATE_ICONS, ...DISABLED_GATE_ICONS]), 4);
  const code = patch.append(Uint8Array.from(atob(FILM_MENU_CODE), (s) => s.charCodeAt(0)), 16);
  const callback = (name: keyof typeof FILM_MENU_EXPORTS) =>
    arm(patch, `${load('r0', context)}; b #${code + FILM_MENU_EXPORTS[name]}`);
  const read = callback('fm_read'), counters = callback('fm_counters');
  const captureRead = callback('fm_capture_choice');
  const save = callback('fm_save');
  const draw = arm(patch, `mov r0, r1; ${load('r1', context)}; b #${code + FILM_MENU_EXPORTS.fm_top_draw}`);
  const line: StillLine = { id: FILMEDGE_MENU_ID, after: null, draw, hdfOnly: true };
  return { choices, grOrder, formats, rows, context, code, read, captureRead, counters, save, line,
    hasFilm: filmFormats.length > 0 };
}

type FilmMenu = ReturnType<typeof filmEdgeMenu>;

type PreviewImage = { width: number; height: number; rgba: Uint8Array };

function pairedIcon(id: number, logo: PreviewImage, preview: PreviewImage, gap: number) {
  const previewX = logo.width + gap;
  const w = previewX + preview.width, h = Math.max(logo.height, preview.height);
  const px = new Uint8Array(w * h * 4);
  for (const [x, image] of [[0, logo], [previewX, preview]] as const) {
    const top = Math.floor((h - image.height) / 2);
    const stride = image.width * 4;
    for (let y = 0; y < image.height; y++) {
      px.set(image.rgba.subarray(y * stride, (y + 1) * stride), ((top + y) * w + x) * 4);
    }
  }
  return { id, w, h, px };
}

function adjBackIcon(): Uint8Array {
  const size = FILM_ROW_ICON_SIZE;
  const pixels = drawMenuIconTile(size, size, [1, 1]);
  for (let y = 10; y <= 30; y++) {
    const x = 13 + Math.abs(y - 20);
    const start = (y * size + x) * 4;
    pixels.fill(255, start, start + 12);
  }
  return pixels;
}

function hiddenBorderIcon(): Uint8Array {
  const pixels = grBorderRgba(GR_BORDER_ICON);
  for (let y = 7; y <= 32; y++) {
    const x = 39 - y;
    const start = (y * FILM_ROW_ICON_SIZE + x - 1) * 4;
    pixels.fill(255, start, start + 12);
  }
  return pixels;
}

function filmGateIcon(gate: number, disabled = false): Uint8Array {
  const size = FILM_ROW_ICON_SIZE;
  const pixels = drawMenuIconTile(size, size, [1, 1]);
  const left = 7, right = 32;
  const opening = (x: number) => {
    const corner = Math.min(x - left, right - x);
    if (gate === 1) return corner > 3 ? [13, 26] : [10, 29];
    return [10 + (gate === 2 ? Math.max(0, Math.min(6, corner - 2)) : 0), 29];
  };
  for (let x = left; x <= right; x++) {
    const [top, bottom] = opening(x);
    const [prevTop, prevBottom] = opening(x - 1), [nextTop, nextBottom] = opening(x + 1);
    for (let y = top; y <= bottom; y++) {
      if (x === left || x === right || y <= Math.max(top + 1, prevTop, nextTop) ||
          y >= Math.min(bottom - 1, prevBottom, nextBottom)) {
        const start = (y * size + x) * 4;
        pixels.fill(disabled ? 128 : 255, start, start + 3);
      }
    }
  }
  return pixels;
}

function addBorderPreviews(p: Patch, iconbin: Uint8Array, m: FilmMenu): Uint8Array {
  const images = new Map<string, ReturnType<typeof pairedIcon>>();
  const covers = new Set<number>();
  // Ratio, flash and shutdown icons may already occupy slots below the battery icons.
  let next = 800;
  const allocate = () => {
    while (next < BATTERY_ICON_ID && p.word(ICON_CATALOG + next * 4) !== 0) next++;
    if (next >= BATTERY_ICON_ID) throw new FirmwareError('no-space', 'No icon slot for the border preview');
    return next++;
  };
  const grLogos = GR_BORDER_ICONS.map((item) =>
    ({ width: FILM_ROW_ICON_SIZE, height: FILM_ROW_ICON_SIZE, rgba: grBorderRgba(item) }));
  const grPreviews: ReturnType<typeof pairedIcon>[] = [];
  m.rows.forEach((choices, format) => {
    if (!choices.length) return;
    const ids = choices.map(choice => {
      if (format === GR_FORMAT) {
        const id = allocate();
        grPreviews.push(pairedIcon(id, grLogos[choice - 1], grBorderPreview(choice - 1), 16));
        return id;
      }
      const cover = filmEdgeCoverIndex(choice, format === 1), swatch = filmEdgePreviewIndex(choice, format === 1);
      covers.add(cover);
      const key = `${cover}/${swatch}`;
      let image = images.get(key);
      if (!image) {
        image = pairedIcon(allocate(), { width: FILM_COVER_SIZE, height: FILM_COVER_SIZE, rgba: filmEdgeCoverRgba(cover) },
          { width: FILM_PREVIEW_WIDTH, height: FILM_PREVIEW_HEIGHT, rgba: filmEdgePreviewRgba(swatch) }, 16);
        images.set(key, image);
      }
      return image.id;
    });
    p.setWord(m.context + 32 + 4 * format, p.append(u16le(ids), 4), 'border preview icons in row order');
  });
  const rowIcons = m.formats.map((format) => ({
    id: formatIconId(format), w: FILM_FORMAT_ICON_WIDTH, h: FILM_ROW_ICON_SIZE,
    px: format === GR_FORMAT ? grBorderRgba(GR_BORDER_FORMAT_ICON) : filmEdgeFormatRgba(format === 1),
  }));
  for (const cover of covers) {
    const id = COVER_ICON + cover;
    if (id >= GR_FORMAT_ICON) throw new FirmwareError('no-space', 'No icon slot for the film stock cover');
    rowIcons.push({ id, w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: filmEdgeCoverRgba(cover, true) });
  }
  const grIcons = grLogos.map(({ width: w, height: h, rgba: px }, i) => ({ id: GR_STYLE_ICON + i, w, h, px }));
  if (ICON_CATALOG + (FIRST_GATE_ICON + GATE_ICONS.length + DISABLED_GATE_ICONS.length) * 4 > TEXT_CATALOG)
    throw new FirmwareError('no-space', 'No icon slots for the border menu');
  rowIcons.push({ id: ADJ_BORDER_ICON, w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: grBorderRgba(GR_BORDER_ICON) });
  rowIcons.push({ id: ADJ_BACK_ICON, w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: adjBackIcon() });
  rowIcons.push({ id: HIDDEN_ICON, w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: hiddenBorderIcon() });
  if (m.hasFilm) GATE_ICONS.forEach((id, gate) => {
    rowIcons.push({ id, w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: filmGateIcon(gate) });
    rowIcons.push({ id: DISABLED_GATE_ICONS[gate], w: FILM_ROW_ICON_SIZE, h: FILM_ROW_ICON_SIZE, px: filmGateIcon(gate, true) });
  });
  return addMenuIcons(p, iconbin, [...images.values(), ...grPreviews, ...rowIcons, ...grIcons]);
}

function installBorderPreview(p: Patch, m: FilmMenu): void {
  const endScreen = 0x020000c4, initRows = 0x53225c9c, listInit = 0x5359453c;
  const rowsAt = 0x53225c5c, existingRows = p.word(rowsAt) & 0xff;
  expectWord(p, rowsAt, 0xe3a02000 | existingRows);
  expectWord(p, initRows, branchWord(initRows, listInit, 14, true));
  const capacity = Math.max(...m.rows.map(list => list.length));
  if (capacity > existingRows) {
    const types = p.append(new Uint8Array(capacity).fill(0x15), 4);
    const init = arm(p, `${load('r1', types)}; mov r2, #${capacity}; b #${listInit}`);
    p.setWord(initRows, branchWord(initRows, init, 14, true), 'End Screen list: capacity for selected films');
  }

  // The native End Screen controller owns the graphic, scrolling list, focus callback and OK/Back buttons.
  // Its power-off picture mode may already have installed handlers on these same entry points.
  const refresh = 0x5322619c, mode = `${load('ip', m.context)}; ldr ip, [ip]; ldr ip, [ip, #4]; cmp ip, #0`;
  const handlers = [
    [refresh, 0xe1a0c00d, 'mov ip, sp', 1, FILM_MENU_EXPORTS.fm_preview_refresh],
    [0x53226254, 0xe1a0c00d, 'mov ip, sp', 1, FILM_MENU_EXPORTS.fm_preview_footer],
    [0x5322605c, 0xe5900168, 'ldr r0, [r0, #0x168]', 1, FILM_MENU_EXPORTS.fm_preview_confirm],
    [0x53226010, 0xe1a0c00d, 'mov ip, sp', 2, FILM_MENU_EXPORTS.fm_preview_down],
  ] as const;
  for (const [site, first, instruction, reg, offset] of handlers) {
    const before = p.word(site);
    if (before !== first && before >>> 24 !== 0xea) throw new FirmwareError('unexpected-layout', 'End Screen controller callback');
    const next = before === first ? `${instruction}; b #${site + 4}` : `b #${branchTarget(site, before)}`;
    let restore = '';
    if (site === refresh) {
      // The picture module restores its own title and rows. The unmodified controller assumes two rows for life.
      const rowsAndTitle = before === first
        ? 'ldr r0, [r4, #0x168]; mov r1, #2; bl #0x53594dd4; ldr r0, [r4, #0x15c]; movw r1, #743; bl #0x535a2ea4' : '';
      restore = `push {r4, lr}; mov r4, r0; bl #${m.code + FILM_MENU_EXPORTS.fm_preview_restore}
        ${rowsAndTitle}; mov r0, r4; pop {r4, lr}`;
    }
    const handler = arm(p, `${mode}; beq previous; ${load(`r${reg}`, m.context)}; b #${m.code + offset}
      previous: ${restore}; ${next}`);
    p.setWord(site, branchWord(site, handler), 'End Screen: film stock selector');
  }

  const keys = [0x532568dc, 0x53257ea8];
  const before = p.word(keys[0]);
  if (before >>> 24 !== 0xeb) throw new FirmwareError('unexpected-layout', 'End Screen key map');
  const currentId = branchTarget(keys[0], before);
  const pickerRange = (reg: string, miss: string) => `cmp ${reg}, #${FILMEDGE_FORMAT_NAMES.length}; bhs ${miss}
    ${FILMEDGE_FORMAT_NAMES.map((_, f) => m.rows[f].length ? '' : `cmp ${reg}, #${f}; beq ${miss}`).join('\n')}`;
  const keyMap = arm(p, `push {r4, lr}; bl #${currentId}; ${load('r4', FIRST_STOCK_MENU)}
    sub r4, r0, r4; ${pickerRange('r4', 'done')}
    ${load('r0', endScreen)}; done: pop {r4, pc}`);
  for (const site of keys) {
    expectWord(p, site, branchWord(site, currentId, 14, true));
    p.setWord(site, branchWord(site, keyMap, 14, true), 'film stock list: End Screen keys');
  }

  hookControllerFactory(p, `${load('ip', FILMEDGE_MENU_ID)}; cmp r1, ip
    movweq r1, #${SUBMENU_CONTROLLER_ID & 65535}; movteq r1, #${SUBMENU_CONTROLLER_ID >>> 16}; beq prior
    ${load('ip', MODE_ID)}; cmp r1, ip; beq border_list
    ${m.hasFilm ? `${load('ip', GATE_ID)}; cmp r1, ip; beq border_list` : ''}
    ${load('ip', FIRST_STOCK_MENU)}; sub ip, r1, ip; ${pickerRange('ip', 'other')}
    add ip, ip, #1; ${load('r1', endScreen)}; b mode
    other: ${load('ip', endScreen)}; cmp r1, ip; beq original
    ${load('ip', SHUTDOWN_PICTURE_ID)}; cmp r1, ip; bne prior
    original: mov ip, #0
    mode: ${load('r3', m.context)}; ldr r3, [r3]; str ip, [r3, #4]; b prior
    border_list: ${load('r1', LIST_CONTROLLER_ID)}; b prior`, 'film border controllers');
}

function installBorderOptionLists(p: Patch, m: FilmMenu): void {
  const context = load('r0', m.context);
  const recordFor = (id: number, title: number, count: number, kind: 'mode' | 'gate') => {
    const record = listTemplate(p), list = new DataView(record.buffer);
    const address = (fn: 'draw' | 'set' | 'current') => m.code + FILM_MENU_EXPORTS[`fm_${kind}_${fn}`];
    list.setUint16(4, title, true);
    list.setUint32(0x0c, arm(p, `mov r0, #${count}; bx lr`), true);
    list.setUint32(0x14, arm(p, `mov r0, r1; mov r1, r2; ${load('r2', m.context)}; b #${address('draw')}`), true);
    list.setUint32(0x24, arm(p, `${context}; b #${address('set')}`), true);
    list.setUint32(0x2c, arm(p, `${context}; b #${address('current')}`), true);
    for (const off of [0x10, 0x18, 0x28, 0x30]) list.setUint32(off, 0, true);
    return { id, record };
  };
  const records = [recordFor(MODE_ID, MODE_TITLE, MODE_TITLES.length, 'mode')];
  if (m.hasFilm) records.push(recordFor(GATE_ID, GATE_HELP_TITLE, GATE_TITLES.length, 'gate'));
  addListRecords(p, records, 'film border options');
  if (!m.hasFilm) return;

  // SubMenuController routes both touch and OK here. Leave every other destination alone.
  const navigate = 0x5318408c, site = 0x531e417c;
  expectWord(p, site, branchWord(site, navigate));
  const guard = arm(p, `${load('ip', GATE_ID)}; cmp r1, ip; bne #${navigate}
    push {r0-r2, lr}; ${context}; bl #${m.code + FILM_MENU_EXPORTS.fm_format}
    cmp r0, #${GR_FORMAT}; pop {r0-r2, lr}; bxeq lr; b #${navigate}`);
  p.setWord(site, branchWord(site, guard), 'film gate: unavailable for GR styles');
}

export function installFilmEdgeMenu(p: Patch, m: FilmMenu, iconbin: Uint8Array): Uint8Array {
  const labels = [
    { id: TITLE, names: NAMES },
    ...m.formats.map((f) => ({ id: FORMAT_TITLE + f, names: FILMEDGE_FORMAT_NAMES[f] })),
    ...m.choices.map((id) => ({ id: TITLE + id, names: FILMEDGE_CATALOG[id - 1].name })),
    ...GR_BORDER_STYLES.map((preset, i) => ({ id: FORMAT_TITLE + GR_FORMAT + i + 1, names: borderNames(preset) })),
    { id: MODE_TITLE, names: borderNames(['Border Mode', '边框模式', '邊框模式']) },
    { id: HIDDEN_TITLE, names: borderNames(['On, Hide in Live View', '开启但不展示边框', '開啟但不顯示邊框']) },
    { id: ADJ_BACK_TITLE, names: borderNames(['Back', '返回', '返回']) },
  ];
  if (m.hasFilm) labels.push(
    { id: GATE_TITLE, names: borderNames(['Film Gate', '片门', '片門']) },
    { id: GATE_HELP_TITLE, names: borderNames(['Film Gate (Film Borders Only)', '片门（仅胶片边框生效）', '片門（僅膠片邊框生效）']) },
    ...GATE_OPTIONS.map((names, i) => ({ id: GATE_TITLES[i], names: borderNames(names) })),
  );
  const adjTitles = new Array<number>(GR_SELECTION + GR_BORDER_STYLES.length + 1).fill(TEXT_OFF);
  let title = m.hasFilm ? FIRST_GATE_TITLE + GATE_TITLES.length : GATE_TITLE;
  for (const f of m.formats) for (const choice of m.rows[f]) {
    if (f === GR_FORMAT) {
      adjTitles[GR_SELECTION + choice] = FORMAT_TITLE + GR_FORMAT + choice;
    } else {
      adjTitles[2 * choice + f] = title;
      labels.push({ id: title++, names: `${FILMEDGE_FORMAT_NAMES[f]}  ${FILMEDGE_CATALOG[choice - 1].name}` });
    }
  }
  p.setWord(m.context + 72, p.append(u16le(adjTitles), 4), 'ADJ border titles by selection');
  widenTextRows(p, Math.max(...labels.map((x) => x.id)));
  installTexts(p, labels);
  const icons = addBorderPreviews(p, iconbin, m);
  installBorderPreview(p, m);
  installBorderOptionLists(p, m);

  const valueDrawer = (name: 'fm_mode_icon' | 'fm_gate_icon') =>
    arm(p, `mov r0, r1; ${load('r1', m.context)}; b #${m.code + FILM_MENU_EXPORTS[name]}`);
  const rootRows = [[MODE_TITLE, MODE_ID, valueDrawer('fm_mode_icon')]];
  if (m.hasFilm) rootRows.push([GATE_TITLE, GATE_ID, valueDrawer('fm_gate_icon')]);
  rootRows.push(...m.formats.map((f) => [FORMAT_TITLE + f, FIRST_STOCK_MENU + f,
      arm(p, `mov r0, r1; ${load('r1', m.context)}; mov r2, #${f}; b #${m.code + FILM_MENU_EXPORTS.fm_sub_draw}`)]),
  );
  const sub = submenuTemplate(p), root = new DataView(sub.buffer);
  root.setUint16(2, TITLE, true);
  sub[6] = rootRows.length;
  rootRows.forEach(([title, id, value], i) => {
    root.setUint16(8 + 2 * i, title, true);
    root.setUint32(0x14 + 4 * i, id, true);
    root.setUint32(0x28 + 4 * i, 540, true);
    root.setUint32(0x3c + 8 * i, value, true);
    root.setUint32(0x40 + 8 * i, 0, true);
  });
  addSubmenuRecord(p, FILMEDGE_MENU_ID, sub, 'film border options');

  installFilmCounterStore(p, m);
  return icons;
}

function installFilmCounterStore(p: Patch, m: FilmMenu): void {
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

/** The native ADJ strip shows border settings and commits only on confirmation. */
export function installFilmEdgeAdj(p: Patch, m: FilmMenu, fn: number): number {
  const entry = (name: keyof typeof FILM_MENU_EXPORTS) => m.code + FILM_MENU_EXPORTS[name];
  const handler = (name: keyof typeof FILM_MENU_EXPORTS, contextReg = 'r0') =>
    arm(p, `${load(contextReg, m.context)}; b #${entry(name)}`);
  const allocateRows = 0x531bdaec;
  expectWord(p, allocateRows, 0xe12fff32); // The constructor asks each function for its maximum row count.
  const capacity = Math.max(1 + MODE_TITLES.length, 1 + Number(m.hasFilm) + m.formats.length,
    ...m.rows.map((rows) => 1 + rows.length));
  const count = arm(p, `${load('ip', allocateRows + 4)}; cmp lr, ip; movweq r0, #${capacity}; bxeq lr
    ${load('r0', m.context)}; b #${entry('fm_adj_count')}`);
  const reset = handler('fm_adj_reset');
  const table = appendAdjFunction(p, fn, {
    name: TITLE, icon: ADJ_BORDER_ICON, text: handler('fm_adj_text', 'r2'),
    count, current: handler('fm_adj_current'), draw: handler('fm_adj_draw', 'r2'), enter: reset, leave: reset,
    // The native setter also runs as the highlight moves. Only confirmation commits the border.
    set: arm(p, 'bx lr'),
  });

  const slotFunction = 0x531bf0c0;
  const action = (name: 'fm_adj_confirm' | 'fm_adj_restore_focus', original: number) => arm(p,
    `push {r4, lr}; mov r4, r0; ldrb r1, [r4, #0x1fc]; bl #${slotFunction}
    cmp r0, #${fn}; bne native
    mov r0, r4; ${load('r1', m.context)}; bl #${entry(name)}
    cmp r0, #0; popne {r4, pc}
    native: mov r0, r4; pop {r4, lr}; b #${original}`);
  const confirm = 0x531bd654;
  const accept = action('fm_adj_confirm', confirm);
  // The OK key and the on-screen OK button have separate calls to the same native action.
  for (const [site, link] of [[0x531c1414, true], [0x531bd680, false]] as const) {
    expectWord(p, site, branchWord(site, confirm, 14, link));
    p.setWord(site, branchWord(site, accept, 14, link), 'ADJ: confirm the focused border');
  }
  const restore = 0x531c0b7c, focusSite = 0x531c0d94;
  expectWord(p, focusSite, branchWord(focusSite, restore, 14, true));
  p.setWord(focusSite, branchWord(focusSite, action('fm_adj_restore_focus', restore), 14, true),
    'ADJ border: restore focus to the current page');
  return table;
}

export function finishFilmEdgeSettings(p: Patch, menu: FilmMenu): void {
  const heapStart = 0x53ad4c4c, zeroEnd = 0x53000460;
  const bases = [0x55839080, 0x55839280, 0x55839300];
  const word = p.word(heapStart), base = ((movImmediate(p.word(heapStart + 4)) << 16) | movImmediate(word)) >>> 0;
  if (!bases.includes(base) || p.word(zeroEnd) > base) throw new FirmwareError('unexpected-layout', 'film settings heap layout');
  expectWord(p, heapStart, movWord(3, base & 0xffff));
  expectWord(p, heapStart + 4, movWord(3, base >>> 16, true));
  expectWord(p, menu.context, 0);
  const after = base + 0x100;
  p.setWord(menu.context, base, 'film settings: the initially empty runtime slot');
  p.setWord(heapStart, movWord(3, after & 65535), 'film settings: reserve an aligned slot before the heap');
  p.setWord(zeroEnd, after, 'film settings: clear the slot at startup');
}
