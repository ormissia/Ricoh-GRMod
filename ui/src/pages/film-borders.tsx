import { useEffect, useRef, useState } from 'react';
import type { KeyboardEvent } from 'react';
import { createPortal } from 'react-dom';
import { grBorderRgba } from '@grmod/core/src/fw/gr4v121/aspect/gr-border-images';
import { GR_BORDER_ICONS } from '@grmod/core/src/fw/gr4v121/aspect/gr-border-previews';
import { Ico } from '../components';
import { engine } from '../engine';
import { BORDER_FORMATS, FILMEDGE_CATALOG, filmEdgeStockName, grBorderNames, type BorderFormat, type BorderPreview, type FilmFormat } from '../film-edge';
import { t } from '../i18n';
import { rgbaToCanvas } from '../pixels';
import { setFilmEdge135, useStore } from '../store';

const covers = import.meta.glob<string>('../assets/film-covers/{*,camera/*}.jpg', { eager: true, import: 'default' });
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

function BorderSample({ title, selection }: { title: string; selection: BorderPreview }) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const [failed, setFailed] = useState(false);
  useEffect(() => {
    let current = true;
    engine.filmEdgePreview(selection).then(({ width, height, rgba }) => {
      if (current && canvas.current) rgbaToCanvas(canvas.current, rgba, width, height);
    }).catch(() => { if (current) setFailed(true); });
    return () => { current = false; };
  }, []); // The caller keys each sample by its format and style or stock.
  return <figure className="film-border-sample" data-format={selection.format}>
    {selection.format !== 'GR' && <figcaption>{title}</figcaption>}
    {failed ? <p role="status" className="small muted">{t('filmEdgePreviewFailed')}</p> :
      <canvas ref={canvas} role="img" aria-label={`${title} · ${t('preview')}`} />}
  </figure>;
}

function FilmStocks({ format, ids, onChange }: { format: FilmFormat; ids: string[]; onChange: (ids: string[]) => void }) {
  const [query, setQuery] = useState('');
  const [moved, setMoved] = useState('');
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
  const toggle = (id: string): void => onChange(selected.has(id) ? ids.filter((s) => s !== id) : [...ids, id]);
  const move = (id: string, to: number): void => {
    const from = ordered.indexOf(id);
    if (from < 0 || to < 0 || to >= ordered.length || from === to) return;
    const next = [...ordered];
    next.splice(from, 1);
    next.splice(to, 0, id);
    // Reorder this format's stocks in their existing slots in the shared camera order.
    let i = 0;
    onChange(ids.map((stock) => available.has(stock) ? next[i++] : stock));
    setMoved(t('lookOrderMoved', { name: filmEdgeStockName(id), n: to + 1 }));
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
            onClick={() => onChange(ids.filter((id) => !available.has(id)))}>{t('filmEdgeClear')}</button>
        </div>
        <ol className="film-stock-order" aria-label={order}>{ordered.map((id, i) => {
          const name = filmEdgeStockName(id);
          return <li key={id} draggable data-preview={id === preview || undefined} onMouseEnter={() => setInspected(id)} onFocus={() => setInspected(id)}
            onDragStart={(e) => { e.dataTransfer.setData('application/x-grmod-film-stock', id); e.dataTransfer.effectAllowed = 'move'; }}
            onDragOver={(e) => { if (e.dataTransfer.types.includes('application/x-grmod-film-stock')) e.preventDefault(); }}
            onDrop={(e) => { e.preventDefault(); move(e.dataTransfer.getData('application/x-grmod-film-stock'), i); }}>
            <span className="film-stock-rank" aria-hidden>{i + 1}</span><FilmStockCover id={id} format={format} /><span className="film-stock-name">{name}</span>
            <button type="button" className="btn ghost icon-only small" disabled={!i} aria-label={`${t('lookOrderUp')} · ${name}`}
              title={t('lookOrderUp')} onClick={() => move(id, i - 1)}>{Ico.up}</button>
            <button type="button" className="btn ghost icon-only small" disabled={i + 1 === ordered.length}
              aria-label={`${t('lookOrderDown')} · ${name}`} title={t('lookOrderDown')} onClick={() => move(id, i + 1)}>{Ico.down}</button>
            <button type="button" className="btn ghost icon-only small" aria-label={`${t('remove')} · ${name}`}
              title={t('remove')} onClick={() => toggle(id)}>{Ico.x}</button>
          </li>;
        })}</ol>
      </section>
    </div>
    <div className="film-stock-preview-space">{preview && <BorderSample key={preview} title={filmEdgeStockName(preview)} selection={{ format, stock: preview }} />}</div>
    <span className="sr-only" aria-live="polite">{moved}</span>
  </>;
}

function FilmBorderMenu({ initial, stocks, close, apply }: {
  initial: { format: BorderFormat; style: number }; stocks: string[]; close: () => void;
  apply: (format: BorderFormat, ids: string[], style: number) => void;
}) {
  const [format, setFormat] = useState(initial.format);
  const [style, setStyle] = useState(initial.style);
  const [ids, setIds] = useState(stocks);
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
          <span>{item === 'off' ? t('filmEdgeOff') : item}</span>
        </label>)}
      </fieldset>
      {format === 'GR' && <>
        <div className="gr-border-picker">
          <fieldset className="gr-border-options">
            <legend className="sr-only">GR</legend>
            {grBorderNames.map((name, i) => <label key={name} data-selected={style === i || undefined}>
              <input type="radio" name="gr-border-style" checked={style === i} onChange={() => setStyle(i)} />
              <GrBorderLogo style={i} />
              <span>{name}</span>
            </label>)}
          </fieldset>
          <BorderSample key={style} title={grBorderNames[style]} selection={{ format, style }} />
        </div>
        <p className="small muted gr-border-note">{t('filmEdgeGrIncluded', { n: grBorderNames.length })}</p>
      </>}
      {(format === '135' || format === '120') && <FilmStocks key={format} format={format} ids={ids} onChange={setIds} />}
      <div className="dialog-actions">
        <button type="button" className="btn" onClick={close}>{t('cancel')}</button>
        <button type="button" className="btn primary" onClick={() => apply(format, ids, style)}>{t('done')}</button>
      </div>
    </div>
  </div>, document.querySelector('.app') ?? document.body);
}

export function FilmBorders() {
  const enabled = useStore((s) => s.filmEdge135);
  const ids = useStore((s) => s.filmEdge135Stocks);
  const [open, setOpen] = useState(false);
  const [lastGroup, setLastGroup] = useState<Exclude<BorderFormat, 'off'>>();
  const [lastStyle, setLastStyle] = useState(0);
  const trigger = useRef<HTMLButtonElement>(null);
  const close = (): void => { setOpen(false); trigger.current?.focus(); };
  const apply = (format: BorderFormat, stocks: string[], style: number): void => {
    if (format !== 'off') {
      setLastGroup(format);
      setLastStyle(style);
    }
    setFilmEdge135(format !== 'off', stocks);
    close();
  };
  const initialFormat = enabled ? lastGroup ?? (ids.length ? '135' : 'GR') : 'off';
  const summary = enabled ? (ids.length ? t('filmEdgeOrder', { n: ids.length }) : 'GR') : t('filmEdgeOff');
  return <>
    <button type="button" className="capsule-open film-border-open" ref={trigger} aria-haspopup="dialog" aria-expanded={open} onClick={() => setOpen(true)}>
      <span>{t('filmEdgeEdit')}</span><span className="muted film-border-summary">{summary}</span><span className="capsule-chev" aria-hidden>›</span>
    </button>
    {open && <FilmBorderMenu initial={{ format: initialFormat, style: lastStyle }} stocks={ids} close={close} apply={apply} />}
  </>;
}
