import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { PointerEvent as ReactPointerEvent, ReactNode } from 'react';
import { Ico } from '../components';
import { uiScale } from '../fit';
import { t } from '../i18n';

/** The easing of everything that moves in the list: fast at first, then a long soft landing (no overshoot). */
const EASE_OUT = 'cubic-bezier(0.22, 1, 0.36, 1)';
export const reducedMotion = (): boolean => window.matchMedia('(prefers-reduced-motion: reduce)').matches;

/** A row being dragged. Positions are in the list's layout pixels (the interface may be zoomed: see fit.ts). */
interface MenuDrag {
  key: string; li: HTMLElement; rows: HTMLElement[];
  from: number; to: number;
  /** each row's place in the list (offsetTop / offsetHeight) when the drag began */
  tops: number[]; heights: number[];
  /** how far the others move to make room: the dragged row's height and the gap under it */
  step: number;
  /** the pointer (window pixels) where the row was taken, and where it is now */
  startY: number; y: number; pointerId: number;
  startScroll: number;
  shifts: number[];
  frame: number;
}
/** A press on a row that may become a drag: the mouse has to move a little first, a finger has to stay a moment. */
interface MenuPress { key: string; li: HTMLElement; pointerId: number; type: string; x: number; y: number; timer: number }
/** Where the rows were on screen before the order changed, so that they can glide to their new places. */
interface MenuFlip { tops: Map<string, number>; focus: HTMLElement | null; lifted?: string; reveal?: string }

/** Scrolls `list` so that `row` is inside it (a row moved with the keyboard stays in sight). */
function keepInView(list: HTMLElement, row: HTMLElement): void {
  const pad = 6;
  if (row.offsetTop - pad < list.scrollTop) list.scrollTop = row.offsetTop - pad;
  else if (row.offsetTop + row.offsetHeight + pad > list.scrollTop + list.clientHeight) list.scrollTop = row.offsetTop + row.offsetHeight + pad - list.clientHeight;
}

export function useMenuOrder(moveTo: (key: string, to: number) => void, nameOf: (key: string) => string) {
  const listRef = useRef<HTMLOListElement>(null);
  const [lifted, setLifted] = useState<string | null>(null);
  const [said, setSaid] = useState('');
  const drag = useRef<MenuDrag | null>(null);
  const press = useRef<MenuPress | null>(null);
  const flip = useRef<MenuFlip | null>(null);

  const rowsOf = (): HTMLElement[] => Array.from(listRef.current?.children ?? []) as HTMLElement[];
  /** Remember where every row is now (as seen, with any movement under way); call before the order changes. */
  const snapshot = (extra?: { lifted?: string; reveal?: string }): void => {
    const tops = new Map<string, number>();
    for (const r of rowsOf()) tops.set(r.dataset.key!, r.getBoundingClientRect().top);
    const a = document.activeElement as HTMLElement | null;
    flip.current = { tops, focus: a && listRef.current?.contains(a) ? a : null, ...extra };
  };

  // After a change of order: drop what the drag left on the rows and let every row glide from where
  // it was seen to its new place. Runs before the browser paints, so nothing jumps.
  useLayoutEffect(() => {
    const f = flip.current; const list = listRef.current;
    if (!f || !list) return;
    flip.current = null;
    const rows = rowsOf();
    for (const r of rows) { r.getAnimations().forEach((a) => a.cancel()); r.style.transform = ''; r.style.zIndex = ''; }
    // A row moved with its arrow keeps the keyboard focus (the browser drops it when the row is moved in the page).
    const b = f.focus as HTMLButtonElement | null;
    if (b?.isConnected && (b.disabled || b !== document.activeElement)) {
      const to = b.disabled ? b.closest('.look-btns')?.querySelector<HTMLButtonElement>('button:not(:disabled)') : b;
      to?.focus({ preventScroll: true });
    }
    if (f.reveal) { const r = rows.find((x) => x.dataset.key === f.reveal); if (r) keepInView(list, r); }
    if (reducedMotion()) return;
    const k = uiScale() || 1;
    for (const r of rows) {
      const was = f.tops.get(r.dataset.key!);
      if (was === undefined) continue;
      const dy = (was - r.getBoundingClientRect().top) / k;
      if (Math.abs(dy) < 0.5) continue;
      const own = r.dataset.key === f.lifted;
      if (own) r.style.zIndex = '3'; // the dropped row stays above the others until it has landed
      const a = r.animate([{ transform: `translate3d(0, ${dy}px, 0)` }, { transform: 'translate3d(0, 0, 0)' }], { duration: own ? 300 : 360, easing: EASE_OUT });
      if (own) a.onfinish = a.oncancel = () => { r.style.zIndex = ''; };
    }
  });

  // One frame of a drag: scroll near the edges, put the row under the pointer, move the others aside.
  const tick = (): void => {
    const d = drag.current; const list = listRef.current;
    if (!d || !list) return;
    const k = uiScale() || 1;
    const box = list.getBoundingClientRect();
    const edge = Math.min(56 * k, box.height / 4);
    let v = 0;
    if (d.y < box.top + edge) v = -(1 - Math.max(0, d.y - box.top) / edge);
    else if (d.y > box.bottom - edge) v = 1 - Math.max(0, box.bottom - d.y) / edge;
    if (v) list.scrollTop += Math.sign(v) * Math.max(1, Math.round(Math.min(1, Math.abs(v)) ** 2 * 18));
    const last = d.rows.length - 1;
    const lo = d.tops[0] - d.tops[d.from];
    const hi = d.tops[last] + d.heights[last] - d.heights[d.from] - d.tops[d.from];
    const dy = Math.max(lo, Math.min(hi, (d.y - d.startY) / k + (list.scrollTop - d.startScroll)));
    d.li.style.transform = `translate3d(0, ${dy}px, 0)`;
    const centre = d.tops[d.from] + dy + d.heights[d.from] / 2;
    let to = d.from;
    for (let i = 0; i <= last; i++) {
      if (i === d.from) continue;
      const mid = d.tops[i] + d.heights[i] / 2;
      let s = 0;
      // (at a bound the centres meet exactly: the first and last places must still be reachable)
      if (i < d.from && centre <= mid) { s = d.step; to--; }
      else if (i > d.from && centre >= mid) { s = -d.step; to++; }
      if (s !== d.shifts[i]) { d.shifts[i] = s; d.rows[i].style.transform = s ? `translate3d(0, ${s}px, 0)` : ''; }
    }
    d.to = to;
    d.frame = requestAnimationFrame(tick);
  };

  const begin = (p: MenuPress, y: number): void => {
    const list = listRef.current;
    clearTimeout(p.timer);
    press.current = null;
    if (!list || drag.current) return;
    const rows = rowsOf();
    const from = rows.indexOf(p.li);
    if (from < 0) return;
    rows.forEach((r) => r.getAnimations().forEach((a) => a.finish()));
    const tops = rows.map((r) => r.offsetTop); const heights = rows.map((r) => r.offsetHeight);
    const gap = rows.length > 1 ? tops[1] - tops[0] - heights[0] : 0;
    drag.current = {
      key: p.key, li: p.li, rows, from, to: from, tops, heights, step: heights[from] + gap,
      startY: p.y, y, pointerId: p.pointerId, startScroll: list.scrollTop, shifts: rows.map(() => 0), frame: 0,
    };
    p.li.classList.add('lifted'); // at once (React renders it too): the row must not glide after the pointer
    list.classList.add('sorting');
    document.documentElement.classList.add('look-grabbing');
    setLifted(p.key);
    drag.current.frame = requestAnimationFrame(tick);
  };

  const drop = (cancel: boolean): void => {
    const d = drag.current;
    if (!d) return;
    drag.current = null;
    cancelAnimationFrame(d.frame);
    // where the rows are seen now (some may still be sliding aside), before their transitions are switched off
    snapshot({ lifted: d.key });
    listRef.current?.classList.remove('sorting');
    d.li.classList.remove('lifted');
    document.documentElement.classList.remove('look-grabbing');
    const to = cancel ? d.from : d.to;
    setLifted(null);
    if (to !== d.from) { moveTo(d.key, to); setSaid(t('lookOrderMoved', { name: nameOf(d.key), n: to + 1 })); }
  };
  const dropRef = useRef(drop); dropRef.current = drop;
  const beginRef = useRef(begin); beginRef.current = begin;

  useEffect(() => {
    const unpress = (): void => { if (press.current) { clearTimeout(press.current.timer); press.current = null; } };
    const move = (e: PointerEvent): void => {
      const p = press.current;
      if (p && e.pointerId === p.pointerId) {
        const far = Math.hypot(e.clientX - p.x, e.clientY - p.y);
        if (p.type === 'touch') { if (far > 8) unpress(); } // the finger scrolls the list instead
        else if (far > 4) beginRef.current(p, e.clientY);
        return;
      }
      const d = drag.current;
      if (d && e.pointerId === d.pointerId) { d.y = e.clientY; e.preventDefault(); }
    };
    const up = (e: PointerEvent): void => {
      if (press.current?.pointerId === e.pointerId) unpress();
      if (drag.current?.pointerId === e.pointerId) dropRef.current(e.type === 'pointercancel');
    };
    const key = (e: KeyboardEvent): void => { if (e.key === 'Escape' && drag.current) { e.preventDefault(); e.stopPropagation(); dropRef.current(true); } };
    const blur = (): void => { unpress(); dropRef.current(true); };
    // while a finger drags, the page must not scroll (or the browser takes the gesture over)
    const touch = (e: TouchEvent): void => { if (drag.current) e.preventDefault(); };
    const menu = (e: Event): void => { if (drag.current || press.current?.type === 'touch') e.preventDefault(); };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
    window.addEventListener('pointercancel', up);
    window.addEventListener('keydown', key, true);
    window.addEventListener('blur', blur);
    window.addEventListener('touchmove', touch, { passive: false });
    window.addEventListener('contextmenu', menu);
    return () => {
      unpress();
      const d = drag.current;
      if (d) { cancelAnimationFrame(d.frame); drag.current = null; document.documentElement.classList.remove('look-grabbing'); }
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      window.removeEventListener('pointercancel', up);
      window.removeEventListener('keydown', key, true);
      window.removeEventListener('blur', blur);
      window.removeEventListener('touchmove', touch);
      window.removeEventListener('contextmenu', menu);
    };
  }, []);

  const onDown = (e: ReactPointerEvent<HTMLLIElement>, key: string): void => {
    if (drag.current || press.current || e.button !== 0 || (e.target as HTMLElement).closest('button, input, label')) return;
    const p: MenuPress = { key, li: e.currentTarget, pointerId: e.pointerId, type: e.pointerType, x: e.clientX, y: e.clientY, timer: 0 };
    if ((e.target as HTMLElement).closest('.look-grip')) { e.preventDefault(); begin(p, e.clientY); return; }
    press.current = p;
    if (p.type === 'touch') p.timer = window.setTimeout(() => { if (press.current === p) beginRef.current(p, p.y); }, 320);
  };
  const move = (key: string, to: number): void => {
    snapshot({ reveal: key });
    moveTo(key, to);
    setSaid(t('lookOrderMoved', { name: nameOf(key), n: to + 1 }));
  };

  return { listRef, lifted, said, onDown, snapshot, move };
}

export function MenuOrderGrip() {
  return <span className="look-grip" title={t('lookOrderDrag')} aria-hidden>{Ico.grip}</span>;
}

export function MenuOrderButtons({ name, index, length, move }: {
  name: string; index: number; length: number; move: (to: number) => void;
}) {
  return <>
    <button type="button" className="btn ghost icon-only" title={t('lookOrderUp')} aria-label={`${t('lookOrderUp')} · ${name}`}
      disabled={index === 0} onClick={() => move(index - 1)}>{Ico.up}</button>
    <button type="button" className="btn ghost icon-only" title={t('lookOrderDown')} aria-label={`${t('lookOrderDown')} · ${name}`}
      disabled={index === length - 1} onClick={() => move(index + 1)}>{Ico.down}</button>
  </>;
}

interface MenuOrderItem {
  id: string;
  name: string;
  content: ReactNode;
  action?: ReactNode;
}

export function MenuOrderList({ items, label, className, activeId, moveTo, onInspect }: {
  items: readonly MenuOrderItem[]; label: string; className: string; activeId?: string;
  moveTo: (id: string, to: number) => void;
  onInspect?: (id: string) => void;
}) {
  const { listRef, lifted, said, onDown, move } = useMenuOrder(moveTo, (id) => items.find((item) => item.id === id)?.name ?? id);
  return <>
    <ol className={`look-list ${className}`} ref={listRef} role="list" aria-label={label}>
      {items.map(({ id, name, content, action }, index) => {
        const moving = lifted === id ? ' lifted' : '';
        const inspect = () => { if (!lifted) onInspect?.(id); };
        return <li key={id} className={`look-slot${moving}`} data-key={id} onPointerDown={(e) => onDown(e, id)}
          onMouseEnter={inspect} onFocus={inspect}>
          <div className={`look-row${moving}`} data-selected={activeId === id || undefined}>
            <MenuOrderGrip />
            {content}
            <span className="look-btns">
              <MenuOrderButtons name={name} index={index} length={items.length} move={(to) => move(id, to)} />
              {action}
            </span>
          </div>
        </li>;
      })}
    </ol>
    <span className="sr-only" role="status">{said}</span>
  </>;
}
