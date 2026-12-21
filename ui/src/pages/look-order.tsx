import { useMemo } from 'react';
import { Ico } from '../components';
import { t } from '../i18n';
import { MenuOrderButtons, MenuOrderGrip, useMenuOrder } from './menu-order';
import { useStore, hasLookLayout, isGr3, KEEP_VISIBLE, lookHiddenNow, lookMonoOnly, lookName, lookOrderNow, moveLookTo, resetLookLayout, setLookHidden } from '../store';

/**
 * The Image Control menu order and hidden looks, a view of its own. A row is taken by its grip (at
 * once), by the rest of the row with the mouse (after a few pixels) or with a finger (held for a
 * moment); it lifts, follows the pointer, and the other rows slide out of its way. On release it
 * settles into its place. The arrows move a row by one, the eye hides a look from every camera
 * list (Standard and the monochrome Standard cannot be hidden); those moves glide too (FLIP).
 */
export function LookOrderView() {
  const changed = useStore((s) => hasLookLayout(s));
  // names follow the language and the slots' own names (a primitive, so the store hook stays stable);
  // the order and the hidden keys of the open camera family (GR III keeps its own), as primitives too
  const nameList = useStore((s) => lookOrderNow(s).map((k) => `${k}\u0001${lookName(k, s)}`).join('\u0000'));
  const names = useMemo(() => new Map(nameList.split('\u0000').map((x) => x.split('\u0001') as [string, string])), [nameList]);
  const orderList = useStore((s) => lookOrderNow(s).join(','));
  const hiddenList = useStore((s) => lookHiddenNow(s).join(','));
  const monoList = useStore((s) => lookOrderNow(s).filter((k) => lookMonoOnly(k, s)).join(','));
  const gr3 = useStore((s) => (s.info ? s.info.family === 'gr3x' : isGr3(s.model)));
  const order = useMemo(() => (orderList ? orderList.split(',') : []), [orderList]);
  const hidden = useMemo(() => new Set(hiddenList ? hiddenList.split(',') : []), [hiddenList]);
  const monoOnly = useMemo(() => new Set(monoList ? monoList.split(',') : []), [monoList]);
  const nameOf = (k: string): string => names.get(k) ?? lookName(k);

  const { listRef, lifted, said, onDown, snapshot, move } = useMenuOrder(moveLookTo, nameOf);

  return (
    <div className="looks">
      <div className="card look-card" data-tour="ic-order">
        <ol className="look-list" ref={listRef} aria-label={t('lookOrderTitle')}>
          {order.map((k, i) => {
            const isHidden = hidden.has(k);
            const mono = monoOnly.has(k);
            const keep = KEEP_VISIBLE.includes(k);
            return (
              <li key={k} data-key={k} className={`look-slot ${lifted === k ? 'lifted' : ''}`} onPointerDown={(e) => onDown(e, k)}>
                <div className={`look-row ${isHidden ? 'hidden' : ''} ${lifted === k ? 'lifted' : ''}`}>
                  <MenuOrderGrip />
                  <span className="look-name">{nameOf(k)}{mono ? <em className="look-mono">{t('lookOrderMono')}</em> : null}</span>
                  {isHidden && <span className="look-tag">{t('lookOrderHiddenTag')}</span>}
                  <span className="look-btns">
                    <MenuOrderButtons name={nameOf(k)} index={i} length={order.length} move={(to) => move(k, to)} />
                    <button
                      className={`btn ghost icon-only look-eye ${isHidden ? 'on' : ''}`} title={keep ? t(gr3 ? 'lookOrderKeepStandardGr3' : 'lookOrderKeepStandard') : isHidden ? t('lookOrderShow') : t('lookOrderHide')}
                      aria-label={`${isHidden ? t('lookOrderShow') : t('lookOrderHide')} · ${nameOf(k)}`} aria-pressed={isHidden} disabled={keep} onClick={() => setLookHidden(k, !isHidden)}
                    >{isHidden ? Ico.eyeOff : Ico.eye}</button>
                  </span>
                </div>
              </li>
            );
          })}
        </ol>
      </div>
      <aside className="card look-info">
        <div className="look-info-head">
          <span className="page-icon soft-ico">{Ico.updown}</span>
          <div className="soft-text">
            <b>{t('lookOrderTitle')}</b>
          </div>
        </div>
        <div className="chips look-stats">
          <span className="chip">{t('lookOrderShown', { n: order.length - hidden.size })}</span>
          <span className={`chip ${hidden.size ? 'warn' : 'muted'}`}>{t('lookOrderCount', { n: hidden.size })}</span>
        </div>
        {gr3 && <p className="muted small look-order-hint">{t('lookOrderGr3Note')}</p>}
        <button className="btn small look-order-reset" disabled={!changed} onClick={() => { snapshot(); resetLookLayout(); }}>{Ico.refresh}<span>{t('lookOrderReset')}</span></button>
      </aside>
      <span className="sr-only" aria-live="polite">{said}</span>
    </div>
  );
}
