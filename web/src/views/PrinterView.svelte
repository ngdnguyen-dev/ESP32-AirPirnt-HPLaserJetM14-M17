<script lang="ts">
  import Printer from '@lucide/svelte/icons/printer';
  import Upload from '@lucide/svelte/icons/upload';
  import FolderOpen from '@lucide/svelte/icons/folder-open';
  import FileText from '@lucide/svelte/icons/file-text';
  import CircleStop from '@lucide/svelte/icons/circle-stop';
  import CircleAlert from '@lucide/svelte/icons/circle-alert';
  import RefreshCw from '@lucide/svelte/icons/refresh-cw';
  import SlidersHorizontal from '@lucide/svelte/icons/sliders-horizontal';
  import RotateCcw from '@lucide/svelte/icons/rotate-ccw';
  import LoaderCircle from '@lucide/svelte/icons/loader-circle';
  import { device, refresh, type Job, type Supply } from '../lib/device.svelte';
  import { cancelJob, statusOk, statusText } from '../lib/ipp';
  import { addFile, formatSize, isSupported } from '../lib/files.svelte';
  import { openPrint, pickFiles, toast } from '../lib/ui.svelte';
  import { i18n, pluralPages, t } from '../lib/i18n.svelte';

  const p = $derived(device.printer);
  const tn = $derived(device.extra?.toner);
  const active = $derived(p?.jobs.find((j) => j.id === p.active && (j.state === 'processing' || j.state === 'pending')));
  let input: HTMLInputElement;
  let testing = $state(false);
  let resetting = $state(false);
  let editingToner = $state(false);
  let tonerPct = $state(100);
  let tonerYield = $state(1000);
  let tonerBusy = $state(false);

  const hasPrinterIssue = $derived(
    Boolean(
      p?.connected &&
        (p.state === 'stopped' ||
          p.message === 'Printer error' ||
          p.message === 'Out of paper' ||
          p.message === 'Stopped' ||
          p.reasons.some((r) => r.endsWith('-error') || r === 'media-empty')),
    ),
  );

  async function softResetPrinter() {
    resetting = true;
    try {
      const r = await fetch('/api/usbreset', { method: 'POST' });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      if (js.ready) {
        toast(t('st_usb_reset_ok'), 'ok');
      } else {
        toast(t('st_usb_reset_still_err'), 'error', [], 7000);
      }
      await refresh();
    } catch (e) {
      toast(`${t('st_usb_reset_fail')}: ${(e as Error).message}`, 'error');
    } finally {
      resetting = false;
    }
  }

  function openTonerEditor() {
    editingToner = !editingToner;
    if (editingToner && tn) {
      tonerPct = tn.level >= 0 ? tn.level : 100;
      tonerYield = tn.yield || 1000;
    }
  }

  async function saveToner(action: 'set' | 'refill' | 'refresh') {
    tonerBusy = true;
    try {
      const body = new URLSearchParams(
        action === 'refresh'
          ? { action: 'refresh' }
          : action === 'refill'
            ? { action: 'refill', yield: String(tonerYield) }
            : { percent: String(tonerPct), yield: String(tonerYield) },
      );
      const r = await fetch('/api/toner', { method: 'POST', body });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      toast(action === 'refresh' ? t('pr_toner_refreshed') : t('pr_toner_saved'), 'ok');
      if (action !== 'refresh') editingToner = false;
      await refresh();
    } catch (e) {
      toast(`${t('pr_toner_err')}: ${(e as Error).message}`, 'error');
    } finally {
      tonerBusy = false;
    }
  }

  function tonerBarColor(lvl: number): string {
    if (lvl <= 10) return 'var(--err)';
    if (lvl <= 20) return 'var(--warn)';
    return '#111827';
  }

  function localizedMsg(msg: string): string {
    if (msg === 'Ready') return t('st_ready');
    if (msg === 'Printing') return t('st_printing');
    if (msg === 'Out of paper') return t('st_out_of_paper');
    if (msg === 'Printer error') return t('st_printer_error');
    if (msg === 'Stopped') return t('st_stopped');
    if (msg === 'Printer not connected') return t('st_not_connected');
    return msg;
  }

  const status = $derived.by(() => {
    if (!device.loaded) return { text: t('st_connecting'), tone: '' };
    if (!p) return { text: t('st_unavailable'), tone: 'err' };
    if (!p.connected) return { text: t('st_not_connected'), tone: 'warn' };
    if (p.reasons.some((r) => r.endsWith('-error')) || p.message === 'Out of paper' || p.message === 'Printer error') {
      return { text: localizedMsg(p.message), tone: 'err' };
    }
    if (p.state === 'processing') return { text: t('st_printing'), tone: 'busy' };
    return { text: t('st_ready'), tone: 'ok' };
  });

  function reasonText(r: string): string {
    if (r === 'marker-supply-low-warning' || r === 'toner-low-warning') return t('reason_toner_low');
    if (r === 'marker-supply-empty-error') return t('reason_toner_empty');
    if (r === 'media-empty' || r === 'media-empty-error') return t('reason_media_empty');
    if (r === 'media-jam-error') return t('reason_media_jam');
    if (r === 'cover-open-error') return t('reason_cover_open');
    if (r === 'offline-report') return t('reason_offline');
    if (r === 'other-error') return t('reason_other_error');
    return r.replace(/-(error|warning|report)$/, '').replace(/-/g, ' ');
  }

  function inkColor(s: Supply): string {
    const cs = s.color.match(/#[0-9a-f]{6}/gi) || ['#888'];
    return cs.length > 1 ? `linear-gradient(90deg, ${cs.join(', ')})` : cs[0];
  }

  function jobState(st: Job['state']): [string, string] {
    if (st === 'pending') return [t('job_pending'), 'busy'];
    if (st === 'held') return [t('job_held'), 'warn'];
    if (st === 'processing') return [t('job_processing'), 'busy'];
    if (st === 'completed') return [t('job_completed'), 'ok'];
    if (st === 'canceled') return [t('job_canceled'), ''];
    if (st === 'aborted') return [t('job_aborted'), 'err'];
    return [st, ''];
  }

  function ago(t0: number): string {
    if (t0 < 1.6e9) return '';
    const s = Math.max(0, Date.now() / 1000 - t0);
    if (s < 60) return t('time_just_now');
    if (s < 3600) return `${Math.round(s / 60)} ${t('time_min_ago')}`;
    if (s < 86400) return `${Math.round(s / 3600)} ${t('time_h_ago')}`;
    return `${Math.round(s / 86400)} ${t('time_d_ago')}`;
  }

  async function chooseFile() {
    const [f] = await pickFiles(t('pr_choose_file'), false);
    if (f) openPrint(f);
  }

  async function upload(e: Event) {
    const list = (e.target as HTMLInputElement).files;
    const file = list?.[0];
    (e.target as HTMLInputElement).value = '';
    if (!file) return;
    if (!isSupported(file.type, file.name)) return toast(t('pr_only_pdf_img'), 'error');
    try {
      const f = await addFile({ name: file.name, blob: file, source: 'upload' });
      openPrint(f);
    } catch (err) {
      toast(`${t('pr_cannot_open')} ${file.name}: ${(err as Error).message}`, 'error');
    }
  }

  async function printTestPage() {
    testing = true;
    try {
      const r = await fetch('/api/testprint', { method: 'POST' });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      toast(t('pr_test_sent'), 'ok');
      setTimeout(refresh, 500);
    } catch (e) {
      toast(`${t('pr_test_failed')}: ${(e as Error).message}`, 'error');
    } finally {
      testing = false;
    }
  }

  async function cancel(id: number) {
    try {
      const r = await cancelJob(id);
      if (!statusOk(r.status)) throw new Error(statusText(r));
      toast(t('pr_canceling'));
    } catch (e) {
      toast(`${t('pr_cannot_cancel')}: ${(e as Error).message}`, 'error');
    }
  }
</script>

<div class="grid">
  <section class="card hero">
    <div class="art"><Printer size={40} strokeWidth={1.5} /></div>
    <div class="grow">
      <div class="row wrap">
        <h1 class="ellipsis">{p?.name || t('nav_printer')}</h1>
        <span class="pill {status.tone}"><span class="dot"></span>{status.text}</span>
      </div>
      <p class="muted">{p?.model || ''}{p?.connected && p.message && localizedMsg(p.message) !== status.text ? ` · ${localizedMsg(p.message)}` : ''}</p>
      <div class="actions row wrap">
        <button class="btn primary" onclick={() => input.click()} disabled={!p?.connected}>
          <Upload size={17} /> {t('pr_upload_print')}
        </button>
        <button class="btn" onclick={chooseFile} disabled={!p?.connected}><FolderOpen size={17} /> {t('pr_from_files')}</button>
        <button class="btn ghost" onclick={printTestPage} disabled={!p?.connected || testing}>
          <FileText size={17} /> {testing ? t('pr_sending') : t('pr_test_page')}
        </button>
      </div>
      <input bind:this={input} type="file" accept="application/pdf,image/*" hidden onchange={upload} />
    </div>
  </section>

  {#if p && (p.reasons.length || hasPrinterIssue)}
    <section class="card card-pad alerts" class:alert-err={hasPrinterIssue}>
      <div class="alert-list">
        {#if p.reasons.length}
          {#each p.reasons as r}
            <div class="row">
              <CircleAlert size={18} class={r.endsWith('-error') || r === 'media-empty' ? 'err' : 'warn'} />
              <span>{reasonText(r)}</span>
            </div>
          {/each}
        {:else}
          <div class="row">
            <CircleAlert size={18} class="err" />
            <span>{localizedMsg(p.message)}</span>
          </div>
        {/if}
      </div>

      {#if hasPrinterIssue}
        <div class="alert-recovery">
          <button class="btn" onclick={softResetPrinter} disabled={resetting || Boolean(active)}>
            {#if resetting}<LoaderCircle size={16} class="spin" />{:else}<RotateCcw size={16} />{/if}
            {resetting ? t('st_usb_resetting') : t('st_usb_reset')}
          </button>
          <span class="muted small">{t('pr_soft_reset_hint')}</span>
        </div>
      {/if}
    </section>
  {/if}

  {#if active}
    <section class="card card-pad job">
      <div class="row">
        <div class="grow">
          <h2 class="ellipsis">{active.name}</h2>
          <p class="muted small">
            {active.state === 'pending' ? t('pr_waiting_doc') : t('page_num', { n: active.pages + 1 })} · {formatSize(active.bytes)}
            {t('pr_received')}{active.user ? ` · ${t('pr_from')} ${active.user}` : ''}
          </p>
        </div>
        <button class="btn danger" onclick={() => cancel(active.id)}><CircleStop size={17} /> {t('pr_cancel')}</button>
      </div>
      <div class="bar indeterminate"><div></div></div>
    </section>
  {/if}

  <section class="card card-pad">
    <div class="row wrap" style="margin-bottom:12px;gap:8px">
      <h2 class="grow" style="margin:0">{t('pr_toner')}</h2>
      {#if p?.connected}
        <button class="icon-btn" onclick={() => saveToner('refresh')} disabled={tonerBusy} title={t('st_refresh')} aria-label={t('st_refresh')}>
          <RefreshCw size={16} class={tonerBusy ? 'spin' : ''} />
        </button>
        <button class="btn ghost small" onclick={openTonerEditor}>
          <SlidersHorizontal size={14} /> {t('pr_toner_calibrate')}
        </button>
      {/if}
    </div>

    {#if p?.connected && tn && tn.page_count >= 0}
      <div class="row small muted" style="margin-bottom:10px">
        <span class="grow">{t('pr_toner_lifetime')}</span>
        <b>{tn.page_count.toLocaleString(i18n.lang === 'vi' ? 'vi-VN' : 'en-US')} {t('unit_pages')}</b>
      </div>
    {/if}

    {#if p?.supplies.length}
      <div class="inks">
        {#each p.supplies as s}
          <div class="ink">
            <div class="row">
              <span class="grow">{s.name.includes('CF248A') ? t('pr_toner_black_name') : s.name}</span>
              <b>{s.level >= 0 ? s.level + '%' : t('pr_toner_unknown')}</b>
            </div>
            <div class="bar">
              <div
                style:width={(s.level >= 0 ? s.level : 0) + '%'}
                style:background={s.level >= 0 ? tonerBarColor(s.level) : inkColor(s)}
              ></div>
            </div>
          </div>
        {/each}
      </div>
      {#if tn && tn.calibrated && tn.remaining >= 0}
        <p class="small" style="margin-bottom:6px">
          <b>{t('pr_toner_remaining', { rem: tn.remaining, yield: tn.yield })}</b>
        </p>
      {/if}
      <p class="muted small">{t('pr_toner_refill_note')}</p>
    {:else}
      <p class="muted small">{p?.connected ? t('pr_toner_not_reported') : t('pr_no_printer_connected')}</p>
    {/if}

    {#if editingToner && p?.connected}
      <div class="toner-edit">
        <button class="btn primary" onclick={() => saveToner('refill')} disabled={tonerBusy}>
          <RotateCcw size={15} /> {t('pr_toner_refill_btn')}
        </button>
        <div class="field">
          <div class="row small">
            <span class="label grow">{t('pr_toner_cur_pct')}</span>
            <b>{tonerPct}%</b>
          </div>
          <input class="slider" type="range" min="0" max="100" step="1" bind:value={tonerPct} />
        </div>
        <div class="field">
          <span class="label">{t('pr_toner_yield')}</span>
          <div class="row wrap" style="gap:6px">
            {#each [500, 1000, 1500, 2000] as y}
              <button type="button" class="chip" class:on={tonerYield === y} onclick={() => (tonerYield = y)}>{y}</button>
            {/each}
            <input class="input" type="number" min="100" max="50000" step="50" bind:value={tonerYield} style="width:92px" />
          </div>
        </div>
        <div class="row wrap">
          <button class="btn" onclick={() => saveToner('set')} disabled={tonerBusy}>{t('pr_toner_save')}</button>
          <button class="btn ghost" onclick={() => (editingToner = false)}>{t('pr_cancel')}</button>
        </div>
      </div>
    {/if}
  </section>

  <section class="card card-pad">
    <h2>{t('pr_recent_jobs')}</h2>
    {#if p?.jobs.length}
      <ul class="jobs">
        {#each p.jobs as j (j.id)}
          {@const [label, tone] = jobState(j.state)}
          <li class="row">
            <div class="grow">
              <div class="ellipsis">{j.name}</div>
              <div class="muted small">
                {[pluralPages(j.pages), ago(j.time), j.user].filter(Boolean).join(' · ')}
              </div>
            </div>
            <span class="pill {tone}">{label}</span>
          </li>
        {/each}
      </ul>
    {:else}
      <p class="muted">{t('pr_no_jobs')}</p>
    {/if}
  </section>

  <section class="card card-pad tips">
    <h2>{t('pr_other_ways')}</h2>
    <p class="muted small">
      {t('pr_other_ways_desc', {
        uri: device.extra?.net.ip ? `ipp://${device.extra.net.ip}:631/ipp/print` : 'port 631',
      })}
    </p>
  </section>
</div>

<style>
  .grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 18px;
  }
  .hero,
  .alerts,
  .job {
    grid-column: 1 / -1;
  }
  .hero {
    display: flex;
    gap: 22px;
    padding: 24px;
    align-items: center;
  }
  .art {
    display: grid;
    place-items: center;
    width: 92px;
    height: 92px;
    border-radius: 24px;
    background: var(--accent-soft);
    color: var(--accent);
    flex: none;
  }
  .actions {
    margin-top: 16px;
  }
  h2 {
    margin-bottom: 12px;
  }
  .alerts {
    display: grid;
    gap: 10px;
  }
  .alerts.alert-err {
    border-color: color-mix(in srgb, var(--err) 40%, var(--border));
    background: color-mix(in srgb, var(--err) 4%, var(--surface));
  }
  .alert-list {
    display: grid;
    gap: 6px;
  }
  .alert-recovery {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px 14px;
    padding-top: 10px;
    border-top: 1px solid var(--border);
  }
  .alerts :global(.warn) {
    color: var(--warn);
  }
  .alerts :global(.err) {
    color: var(--err);
  }
  .job h2 {
    margin: 0;
  }
  .job .bar {
    margin-top: 12px;
  }
  .indeterminate > div {
    width: 35%;
    animation: slide 1.4s ease-in-out infinite;
  }
  @keyframes slide {
    from {
      transform: translateX(-100%);
    }
    to {
      transform: translateX(300%);
    }
  }
  .inks {
    display: grid;
    gap: 14px;
    margin-bottom: 12px;
  }
  .ink .bar {
    height: 10px;
    margin-top: 6px;
    border-radius: 5px;
  }
  .ink .bar > div {
    border-radius: 5px;
  }
  .toner-edit {
    margin-top: 14px;
    padding-top: 14px;
    border-top: 1px solid var(--border);
    display: grid;
    gap: 12px;
  }
  .slider {
    width: 100%;
    accent-color: var(--accent);
    cursor: pointer;
  }
  .chip {
    padding: 5px 10px;
    border-radius: 999px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    color: var(--text);
    font-size: 0.82rem;
    cursor: pointer;
  }
  .chip.on {
    background: var(--accent);
    border-color: var(--accent);
    color: #fff;
  }
  .jobs {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
  }
  .jobs li {
    padding: 9px 0;
    border-top: 1px solid var(--border);
  }
  .jobs li:first-child {
    border-top: 0;
    padding-top: 0;
  }
  .tips {
    grid-column: 1 / -1;
  }
  .tips h2 {
    margin-bottom: 6px;
  }
  @media (max-width: 900px) {
    .grid {
      grid-template-columns: 1fr;
    }
    .hero {
      flex-direction: column;
      align-items: flex-start;
      gap: 14px;
      padding: 18px;
    }
    .art {
      width: 60px;
      height: 60px;
      border-radius: 16px;
    }
  }
</style>
