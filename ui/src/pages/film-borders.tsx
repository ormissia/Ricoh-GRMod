import { useEffect, useMemo, useRef, useState } from 'react';
import type { KeyboardEvent } from 'react';
import { createPortal } from 'react-dom';
import { grBorderRgba } from '@grmod/core/src/fw/gr4v121/aspect/gr-border-images';
import { GR_BORDER_ICONS } from '@grmod/core/src/fw/gr4v121/aspect/gr-border-previews';
import { Ico } from '../components';
import defaultPhotoUrl from '../assets/preview.jpg';
import { BORDER_FORMATS, FILMEDGE_CATALOG, filmEdgeStockName, grBorderNames, type BorderFormat, type FilmFormat } from '../film-edge';
import { t } from '../i18n';
import { defaultCrop, rgbaToCanvas } from '../pixels';
import { previewPhoto, setFilmEdge135, useStore } from '../store';
import { MenuOrderList } from './menu-order';

const covers = import.meta.glob<string>('../assets/film-covers/{*,camera/*}.jpg', { eager: true, import: 'default' });
const borderLayers = {
  '135': () => import('../assets/border-layers/135'),
  '120': () => import('../assets/border-layers/120'),
  GR: () => import('../assets/border-layers/GR'),
};
const sharedCovers: Partial<Record<string, string>> = {
  kodak_ektachrome_e100_2: 'kodak_ektachrome_100',
  kodak_portra_800_push1: 'kodak_portra_800',
  kodak_portra_800_push2: 'kodak_portra_800',
};
const film120 = FILMEDGE_CATALOG.filter(({ supports120 }) => supports120);

function FilmStockCover({ id, format }: { id: string; format: FilmFormat }) {
  const stock = sharedCovers[id] ?? id;
  const src = covers[`../assets/film-covers/camera/${stock}.${format}.jpg`] ??
    covers[`../assets/film-covers/camera/${stock}.135.jpg`] ??
    covers[`../assets/film-covers/${stock}.jpg`];
  return src ? <img className="film-stock-cover" src={src} alt="" width={28} height={28} draggable={false} /> : null;
}

function GrBorderLogo({ style }: { style: number }) {
  const canvas = useRef<HTMLCanvasElement>(null);
  useEffect(() => {
    if (canvas.current) rgbaToCanvas(canvas.current, grBorderRgba(GR_BORDER_ICONS[style]), 40, 40);
  }, [style]);
  return <canvas className="gr-border-logo" ref={canvas} width={40} height={40} aria-hidden />;
}

function BorderSample({ title, format, id }: { title: string; format: BorderFormat; id: string }) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const [failed, setFailed] = useState(false);
  useStore((s) => s.photoRev);
  const image = previewPhoto();
  const photo = useMemo(() => {
    if (!image) {
      const fallback = new Image();
      fallback.src = defaultPhotoUrl;
      return fallback;
    }
    const source = document.createElement('canvas');
    source.width = image.width;
    source.height = image.height;
    source.getContext('2d')!.putImageData(image, 0, 0);
    return source;
  }, [image]);

  useEffect(() => {
    let current = true;
    async function paint() {
      const { width, height, layers } = await borderLayers[format]();
      if (!current) return;
      const [x, y, url] = layers[id];
      const layer = new Image();
      layer.src = url;
      await Promise.all([layer.decode(), photo instanceof HTMLImageElement && photo.decode()]);
      const target = canvas.current;
      if (!current || !target) return;
      target.width = layer.naturalWidth;
      target.height = layer.naturalHeight;
      const ctx = target.getContext('2d')!;
      const crop = defaultCrop(photo.width, photo.height);
      ctx.imageSmoothingQuality = 'high';
      ctx.drawImage(photo, crop.x, crop.y, crop.w, crop.h, x, y, width, height);
      ctx.drawImage(layer, 0, 0);
    }
    setFailed(false);
    paint().catch(() => { if (current) setFailed(true); });
    return () => { current = false; };
  }, [format, id, photo]);
  return <figure className={`film-border-sample${format === 'GR' ? ' gr-border-sample' : ''}`} data-format={format}>
    {format !== 'GR' && <figcaption>{title}</figcaption>}
    {failed ? <p role="status" className="small muted">{t('filmEdgePreviewFailed')}</p> :
      <canvas ref={canvas} role="img" aria-label={`${title} · ${t('preview')}`} />}
  </figure>;
}

function movedOrder<T>(order: readonly T[], item: T, to: number): T[] | undefined {
  const from = order.indexOf(item);
  if (from < 0 || to < 0 || to >= order.length || from === to) return;
  const next = [...order];
  next.splice(from, 1);
  next.splice(to, 0, item);
  return next;
}

function GrBorders({ style, select, order, onChange }: {
  style: number; select: (style: number) => void; order: number[]; onChange: (order: number[]) => void;
}) {
  return <>
    <div className="gr-border-picker">
      <fieldset className="gr-border-options">
        <legend className="sr-only">GR</legend>
        <MenuOrderList label={t('icViewOrder')} className="gr-border-order" activeId={String(style)}
          moveTo={(key, to) => {
            const next = movedOrder(order, Number(key), to);
            if (next) onChange(next);
          }}
          items={order.map((id) => ({
            id: String(id),
            name: grBorderNames[id - 1],
            content: <label>
              <input type="radio" name="gr-border-style" checked={style === id} onChange={() => select(id)} />
              <GrBorderLogo style={id - 1} />
              <span>{grBorderNames[id - 1]}</span>
            </label>,
          }))} />
      </fieldset>
      <BorderSample title={grBorderNames[style - 1]} format="GR" id={String(style)} />
    </div>
    <p className="small muted gr-border-note">{t('filmEdgeGrIncluded', { n: order.length })}</p>
  </>;
}

function FilmStocks({ format, ids, onChange }: { format: FilmFormat; ids: string[]; onChange: (ids: string[]) => void }) {
  const [query, setQuery] = useState('');
  const [inspected, setInspected] = useState('');
  const catalog = format === '120' ? film120 : FILMEDGE_CATALOG;
  const available = new Set(catalog.map(({ id }) => id));
  const selected = new Set(ids);
  const ordered = ids.filter((id) => available.has(id));
  const term = query.trim().toLowerCase();
  const stocks = catalog.filter(({ name }) => name.toLowerCase().includes(term));
  const visible = ordered.includes(inspected) || stocks.some(({ id }) => id === inspected);
  const preview = visible ? inspected : (!term && ordered.length ? ordered[0] : stocks[0]?.id);
  const order = t('filmEdgeOrder', { n: ordered.length });
  const clearLabel = film120.some(({ id }) => selected.has(id))
    ? t('filmEdgeClearShared', { other: format === '135' ? '120' : '135' }) : t('filmEdgeClear');
  const toggle = (id: string): void => onChange(selected.has(id) ? ids.filter((s) => s !== id) : [...ids, id]);
  const move = (id: string, to: number): void => {
    const next = movedOrder(ordered, id, to);
    if (!next) return;
    // Reorder this format's stocks in their existing slots in the shared camera order.
    let i = 0;
    onChange(ids.map((stock) => available.has(stock) ? next[i++] : stock));
  };
  return <>
    <div className="film-stock-columns">
      <section>
        <div className="film-stock-tools">
          <input type="search" className="input" value={query} aria-label={t('filmEdgeSearch')} placeholder={t('filmEdgeSearch')} spellCheck={false}
            onChange={(e) => { setQuery(e.target.value); setInspected(''); }} />
          <button type="button" className="btn small" disabled={ordered.length === catalog.length}
            onClick={() => onChange([...ids, ...catalog.map((stock) => stock.id).filter((id) => !selected.has(id))])}>
            {t('copiesAll')} ({catalog.length})
          </button>
        </div>
        <ul className="film-stock-list">{stocks.map(({ id, name }) => <li key={id} data-preview={id === preview || undefined}
          onMouseEnter={() => setInspected(id)} onFocus={() => setInspected(id)}><label>
            <input type="checkbox" checked={selected.has(id)} onChange={() => toggle(id)} />
            <FilmStockCover id={id} format={format} />
            <span className="film-stock-name">{name}</span>
          </label></li>)}
          {!stocks.length && <li className="small muted">{t('filmEdgeNoMatch')}</li>}
        </ul>
      </section>
      <section>
        <div className="film-stock-tools">
          <b aria-live="polite">{order}</b>
          <button type="button" className="btn small" disabled={!ordered.length}
            onClick={() => onChange(ids.filter((id) => !available.has(id)))}>{clearLabel}</button>
        </div>
        <MenuOrderList label={order} className="film-stock-order" activeId={preview} onInspect={setInspected} moveTo={move}
          items={ordered.map((id, index) => {
            const name = filmEdgeStockName(id);
            return {
              id, name,
              content: <>
                <span className="film-stock-rank" aria-hidden>{index + 1}</span>
                <FilmStockCover id={id} format={format} />
                <span className="film-stock-name">{name}</span>
              </>,
              action: <button type="button" className="btn ghost icon-only" aria-label={`${t('remove')} · ${name}`}
                title={t('remove')} onClick={() => toggle(id)}>{Ico.x}</button>,
            };
          })} />
      </section>
    </div>
    <div className="film-stock-preview-space">{preview && <BorderSample title={filmEdgeStockName(preview)}
      format={format} id={preview} />}</div>
  </>;
}

function FilmBorderMenu({ initial, stocks, grOrder, close, apply }: {
  initial: { format: BorderFormat; style: number }; stocks: string[]; grOrder: number[]; close: () => void;
  apply: (format: BorderFormat, ids: string[], style: number, grOrder: number[]) => void;
}) {
  const [format, setFormat] = useState(initial.format);
  const [style, setStyle] = useState(initial.style);
  const [ids, setIds] = useState(stocks);
  const [order, setOrder] = useState(grOrder);
  const key = (e: KeyboardEvent<HTMLDivElement>): void => {
    if (e.key === 'Escape') { e.stopPropagation(); close(); return; }
    if (e.key !== 'Tab') return;
    const inputs = e.currentTarget.querySelectorAll<HTMLElement>('button:not(:disabled), input:not([type="radio"]):not(:disabled), input[type="radio"]:checked');
    const first = inputs[0], last = inputs[inputs.length - 1];
    if (e.shiftKey && document.activeElement === first) { e.preventDefault(); last.focus(); }
    if (!e.shiftKey && document.activeElement === last) { e.preventDefault(); first.focus(); }
  };
  return createPortal(<div className="overlay" onMouseDown={(e) => { if (e.target === e.currentTarget) close(); }}>
    <div className="dialog film-borders" role="dialog" aria-modal="true" aria-label={t('filmEdgeEdit')} onKeyDown={key}>
      <h3>{t('filmEdgeEdit')}</h3>
      <fieldset className="film-border-formats">
        <legend className="sr-only">{t('navFilmEdge135')}</legend>
        {BORDER_FORMATS.map((item) => <label key={item} data-selected={format === item || undefined}>
          <input type="radio" name="border-format" checked={format === item} autoFocus={initial.format === item} onChange={() => setFormat(item)} />
          <span>{item}</span>
        </label>)}
      </fieldset>
      {format === 'GR' ? <GrBorders style={style} select={setStyle} order={order} onChange={setOrder} /> :
        <FilmStocks key={format} format={format} ids={ids} onChange={setIds} />}
      <div className="dialog-actions">
        <button type="button" className="btn" onClick={close}>{t('cancel')}</button>
        <button type="button" className="btn primary" onClick={() => apply(format, ids, style, order)}>{t('done')}</button>
      </div>
    </div>
  </div>, document.querySelector('.app') ?? document.body);
}

export function FilmBorders() {
  const enabled = useStore((s) => s.filmEdge135);
  const ids = useStore((s) => s.filmEdge135Stocks);
  const order = useStore((s) => s.filmEdgeGrOrder);
  const [open, setOpen] = useState(false);
  const [lastGroup, setLastGroup] = useState<BorderFormat>();
  const [lastStyle, setLastStyle] = useState<number>();
  const trigger = useRef<HTMLButtonElement>(null);
  const close = (): void => { setOpen(false); trigger.current?.focus(); };
  const apply = (format: BorderFormat, stocks: string[], style: number, grOrder: number[]): void => {
    setLastGroup(format);
    setLastStyle(style);
    setFilmEdge135(true, stocks, grOrder);
    close();
  };
  const initialFormat = lastGroup ?? (ids.length ? '135' : 'GR');
  const summary = enabled ? (ids.length ? t('filmEdgeOrder', { n: ids.length }) : 'GR') : t('filmEdgeOff');
  return <>
    <button type="button" className="capsule-open film-border-open" ref={trigger} aria-haspopup="dialog" aria-expanded={open} onClick={() => setOpen(true)}>
      <span>{t('filmEdgeEdit')}</span><span className="muted film-border-summary">{summary}</span><span className="capsule-chev" aria-hidden>›</span>
    </button>
    {open && <FilmBorderMenu initial={{ format: initialFormat, style: lastStyle ?? order[0] }} stocks={ids} grOrder={order} close={close} apply={apply} />}
  </>;
}
