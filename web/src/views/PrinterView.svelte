<script lang="ts">
  import Printer from '@lucide/svelte/icons/printer';
  import Upload from '@lucide/svelte/icons/upload';
  import FolderOpen from '@lucide/svelte/icons/folder-open';
  import FileText from '@lucide/svelte/icons/file-text';
  import CircleStop from '@lucide/svelte/icons/circle-stop';
  import CircleAlert from '@lucide/svelte/icons/circle-alert';
  import { device, refresh, type Job, type Supply } from '../lib/device.svelte';
  import { cancelJob, statusOk, statusText } from '../lib/ipp';
  import { addFile, formatSize, isSupported } from '../lib/files.svelte';
  import { openPrint, pickFiles, toast } from '../lib/ui.svelte';
  import { pluralPages, t } from '../lib/i18n.svelte';

  const p = $derived(device.printer);
  const active = $derived(p?.jobs.find((j) => j.id === p.active && (j.state === 'processing' || j.state === 'pending')));
  let input: HTMLInputElement;
  let testing = $state(false);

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

  {#if p && p.reasons.length}
    <section class="card card-pad alerts">
      {#each p.reasons as r}
        <div class="row">
          <CircleAlert size={18} class={r.endsWith('-error') ? 'err' : 'warn'} />
          <span>{reasonText(r)}</span>
        </div>
      {/each}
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
    <h2>{t('pr_toner')}</h2>
    {#if p?.supplies.length}
      <div class="inks">
        {#each p.supplies as s}
          <div class="ink">
            <div class="row"><span class="grow">{s.name}</span><b>{s.level >= 0 ? s.level + '%' : t('pr_toner_unknown')}</b></div>
            <div class="bar">
              <div style:width={(s.level >= 0 ? s.level : 0) + '%'} style:background={inkColor(s)}></div>
            </div>
          </div>
        {/each}
      </div>
      <p class="muted small">{t('pr_toner_refill_note')}</p>
    {:else}
      <p class="muted">{p?.connected ? t('pr_toner_not_reported') : t('pr_no_printer_connected')}</p>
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
    gap: 6px;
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
