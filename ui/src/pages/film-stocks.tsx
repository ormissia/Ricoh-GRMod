import { useRef, useState } from 'react';
import type { KeyboardEvent } from 'react';
import { createPortal } from 'react-dom';
import { Ico } from '../components';
import { FILMEDGE_CATALOG, filmEdgeStockName } from '../film-edge';
import { t } from '../i18n';
import { setFilmEdge135Stocks, useStore } from '../store';

const covers = import.meta.glob<string>('../assets/film-covers/*.jpg', { eager: true, import: 'default' });

function FilmStockCover({ id }: { id: string }) {
  const stock = id === 'kodak_portra_800_push1' || id === 'kodak_portra_800_push2' ? 'kodak_portra_800' : id;
  const src = covers[`../assets/film-covers/${stock}.jpg`];
  return src ? <img className="film-stock-cover" src={src} alt="" width={28} height={28} draggable={false} /> : null;
}

export function FilmStocks() {
  const ids = useStore((s) => s.filmEdge135Stocks);
  const [open, setOpen] = useState(false);
  const [query, setQuery] = useState('');
  const [moved, setMoved] = useState('');
  const trigger = useRef<HTMLButtonElement>(null);
  const selected = new Set(ids);
  const term = query.trim().toLowerCase();
  const stocks = FILMEDGE_CATALOG.filter(({ name }) => name.toLowerCase().includes(term));
  const order = t('filmEdgeOrder', { n: ids.length });
  const close = (): void => { setOpen(false); trigger.current?.focus(); };
  const toggle = (id: string): void => setFilmEdge135Stocks(selected.has(id) ? ids.filter((s) => s !== id) : [...ids, id]);
  const move = (id: string, to: number): void => {
    const from = ids.indexOf(id);
    if (from < 0 || to < 0 || to >= ids.length || from === to) return;
    const next = [...ids];
    next.splice(from, 1); next.splice(to, 0, id);
    setFilmEdge135Stocks(next);
    setMoved(t('lookOrderMoved', { name: filmEdgeStockName(id), n: to + 1 }));
  };
  const key = (e: KeyboardEvent<HTMLDivElement>): void => {
    if (e.key === 'Escape') { e.stopPropagation(); close(); return; }
    if (e.key !== 'Tab') return;
    const inputs = e.currentTarget.querySelectorAll<HTMLElement>('button:not(:disabled), input:not(:disabled)');
    const first = inputs[0], last = inputs[inputs.length - 1];
    if (e.shiftKey && document.activeElement === first) { e.preventDefault(); last.focus(); }
    if (!e.shiftKey && document.activeElement === last) { e.preventDefault(); first.focus(); }
  };
  return <>
    {!ids.length && <p className="capsule-sub small muted">{t('filmEdgeEmpty')}</p>}
    <button type="button" className="capsule-open" ref={trigger} aria-haspopup="dialog" onClick={() => { setQuery(''); setMoved(''); setOpen(true); }}>
      <span>{ids.length ? order : t('filmEdgeEdit')}</span><span className="capsule-chev" aria-hidden>›</span>
    </button>
    {open && createPortal(<div className="overlay" onMouseDown={(e) => { if (e.target === e.currentTarget) close(); }}>
      <div className="dialog film-stocks" role="dialog" aria-modal="true" aria-label={t('filmEdgeEdit')} onKeyDown={key}>
        <h3>{t('filmEdgeEdit')}</h3>
        <div className="film-stock-columns">
          <section>
            <div className="film-stock-tools"><input type="search" className="input" autoFocus value={query} aria-label={t('filmEdgeSearch')} placeholder={t('filmEdgeSearch')} spellCheck={false} onChange={(e) => setQuery(e.target.value)} />
              <button className="btn small" disabled={ids.length === FILMEDGE_CATALOG.length} onClick={() => setFilmEdge135Stocks([...ids, ...FILMEDGE_CATALOG.map((s) => s.id).filter((id) => !selected.has(id))])}>{t('copiesAll')} ({FILMEDGE_CATALOG.length})</button></div>
            <ul className="film-stock-list">{stocks.map(({ id, name, supports120 }) => <li key={id}><label>
              <input type="checkbox" checked={selected.has(id)} onChange={() => toggle(id)} />
              <FilmStockCover id={id} />
              <span className="film-stock-name">{name}</span><small className="muted">{supports120 ? '135 / 120' : '135'}</small>
            </label></li>)}
              {!stocks.length && <li className="small muted">{t('filmEdgeNoMatch')}</li>}
            </ul>
          </section>
          <section>
            <div className="film-stock-tools"><b aria-live="polite">{order}</b><button className="btn small" disabled={!ids.length} onClick={() => setFilmEdge135Stocks([])}>{t('filmEdgeClear')}</button></div>
            <ol className="film-stock-order" aria-label={order}>{ids.map((id, i) => {
              const name = filmEdgeStockName(id);
              return <li key={id} draggable onDragStart={(e) => { e.dataTransfer.setData('application/x-grmod-film-stock', id); e.dataTransfer.effectAllowed = 'move'; }}
                onDragOver={(e) => { if (e.dataTransfer.types.includes('application/x-grmod-film-stock')) e.preventDefault(); }}
                onDrop={(e) => { e.preventDefault(); move(e.dataTransfer.getData('application/x-grmod-film-stock'), i); }}>
                <span className="film-stock-rank" aria-hidden>{i + 1}</span><FilmStockCover id={id} /><span className="film-stock-name">{name}</span>
                <button type="button" className="btn ghost icon-only small" disabled={!i} aria-label={`${t('lookOrderUp')} · ${name}`} title={t('lookOrderUp')} onClick={() => move(id, i - 1)}>{Ico.up}</button>
                <button type="button" className="btn ghost icon-only small" disabled={i + 1 === ids.length} aria-label={`${t('lookOrderDown')} · ${name}`} title={t('lookOrderDown')} onClick={() => move(id, i + 1)}>{Ico.down}</button>
                <button type="button" className="btn ghost icon-only small" aria-label={`${t('remove')} · ${name}`} title={t('remove')} onClick={() => toggle(id)}>{Ico.x}</button>
              </li>;
            })}</ol>
          </section>
        </div>
        <span className="sr-only" aria-live="polite">{moved}</span>
        <div className="dialog-actions"><button type="button" className="btn primary" onClick={close}>{t('done')}</button></div>
      </div>
    </div>, document.querySelector('.app') ?? document.body)}
  </>;
}
