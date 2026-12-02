<script lang="ts">
  import { onMount } from 'svelte';
  import Wifi from '@lucide/svelte/icons/wifi';
  import RefreshCw from '@lucide/svelte/icons/refresh-cw';
  import RotateCcw from '@lucide/svelte/icons/rotate-ccw';
  import Power from '@lucide/svelte/icons/power';
  import Trash2 from '@lucide/svelte/icons/trash-2';
  import Save from '@lucide/svelte/icons/save';
  import LoaderCircle from '@lucide/svelte/icons/loader-circle';
  import Terminal from '@lucide/svelte/icons/terminal';
  import Usb from '@lucide/svelte/icons/usb';
  import Sparkles from '@lucide/svelte/icons/sparkles';
  import Zap from '@lucide/svelte/icons/zap';
  import Languages from '@lucide/svelte/icons/languages';
  import Sun from '@lucide/svelte/icons/sun';
  import Moon from '@lucide/svelte/icons/moon';
  import Monitor from '@lucide/svelte/icons/monitor';
  import Smartphone from '@lucide/svelte/icons/smartphone';
  import CloudUpload from '@lucide/svelte/icons/cloud-upload';
  import CloudDownload from '@lucide/svelte/icons/cloud-download';
  import Download from '@lucide/svelte/icons/download';
  import ExternalLink from '@lucide/svelte/icons/external-link';
  import CircleCheck from '@lucide/svelte/icons/circle-check';
  import TriangleAlert from '@lucide/svelte/icons/triangle-alert';
  import { device, refresh } from '../lib/device.svelte';
  import { checkGithubRelease, maybeAutoCheckRelease, otaCheck } from '../lib/ota.svelte';
  import { setTheme, theme } from '../lib/theme.svelte';
  import { formatSize } from '../lib/files.svelte';
  import { toast } from '../lib/ui.svelte';
  import { i18n, setLang, t } from '../lib/i18n.svelte';

  interface ScanNet {
    ssid: string;
    rssi: number;
    open: boolean;
  }

  let ssid = $state('');
  let pass = $state('');
  let name = $state('');
  let host = $state('');
  let inited = $state(false);
  let scanning = $state(false);
  let saving = $state(false);
  let nets = $state<ScanNet[]>([]);

  // RGB LED state
  let rgbMode = $state('status');
  let rgbBri = $state(25);
  let rgbColor = $state('#008cff');
  let rgbPin = $state(48);
  let colReady = $state('#00dc41');
  let colPrint = $state('#00b4ff');
  let colNousb = $state('#ff8c00');
  let colAp = $state('#a028ff');
  let colWifi = $state('#ffc800');
  let colError = $state('#ff1400');
  let rgbInited = $state(false);
  let rgbTimer: ReturnType<typeof setTimeout> | undefined;

  const RGB_PRESETS = [
    { hex: '#008cff', title: 'Cyan Blue' },
    { hex: '#00dc41', title: 'Emerald Green' },
    { hex: '#a855f7', title: 'Purple' },
    { hex: '#ffd28a', title: 'Warm White' },
    { hex: '#ff3b82', title: 'Pink' },
    { hex: '#ff2a1f', title: 'Red' },
  ] as const;

  let logs = $state('');
  let logsEl: HTMLPreElement;
  let autoLog = $state(true);
  let resetting = $state(false);

  // PWA install prompt support (Android Chrome / Desktop Chromium)
  interface BeforeInstallPromptEvent extends Event {
    prompt: () => Promise<void>;
    userChoice: Promise<{ outcome: 'accepted' | 'dismissed' }>;
  }
  let deferredInstall = $state<BeforeInstallPromptEvent | null>(null);
  const isStandalone = $derived(
    typeof window !== 'undefined' &&
      (window.matchMedia('(display-mode: standalone)').matches ||
        (navigator as Navigator & { standalone?: boolean }).standalone === true),
  );

  async function installPwa() {
    if (!deferredInstall) return;
    await deferredInstall.prompt();
    const res = await deferredInstall.userChoice;
    if (res.outcome === 'accepted') deferredInstall = null;
  }

  // Web OTA firmware update state
  type OtaPhase = 'idle' | 'connecting' | 'downloading' | 'uploading' | 'verifying' | 'rebooting' | 'done' | 'error';
  let otaFile = $state<File | null>(null);
  let otaInput: HTMLInputElement;
  let otaPhase = $state<OtaPhase>('idle');
  let otaPct = $state(0);
  let otaLoaded = $state(0);
  let otaTotal = $state(0);
  let otaMsg = $state('');
  let otaPollTimer: ReturnType<typeof setInterval> | undefined;
  let otaGhPollTimer: ReturnType<typeof setInterval> | undefined;
  let otaBootTimer: ReturnType<typeof setTimeout> | undefined;

  const otaBusy = $derived(
    otaPhase === 'connecting' ||
      otaPhase === 'downloading' ||
      otaPhase === 'uploading' ||
      otaPhase === 'verifying' ||
      otaPhase === 'rebooting',
  );
  const otaMergedWarn = $derived(
    Boolean(otaFile && /(merged|bootloader|partition)/i.test(otaFile.name)),
  );
  const ghChanges = $derived(otaCheck.release?.notes ?? []);

  const ex = $derived(device.extra);

  const rgbModes = $derived([
    { id: 'status', label: t('rgb_m_status') },
    { id: 'solid', label: t('rgb_m_solid') },
    { id: 'breathe', label: t('rgb_m_breathe') },
    { id: 'rainbow', label: t('rgb_m_rainbow') },
    { id: 'off', label: t('rgb_m_off') },
  ]);

  $effect(() => {
    if (ex && !inited) {
      ssid = ex.cfg.wifi_ssid || '';
      name = ex.cfg.printer_name || 'HP LaserJet M15a (ESP32)';
      host = ex.cfg.hostname || 'hp-airprint';
      inited = true;
    }
    if (ex?.rgb && !rgbInited) {
      rgbMode = ex.rgb.mode || 'status';
      rgbBri = ex.rgb.brightness ?? 25;
      rgbColor = ex.rgb.color || '#008cff';
      rgbPin = ex.rgb.pin ?? 48;
      if (ex.rgb.status_colors) {
        colReady = ex.rgb.status_colors.ready || '#00dc41';
        colPrint = ex.rgb.status_colors.print || '#00b4ff';
        colNousb = ex.rgb.status_colors.nousb || '#ff8c00';
        colAp = ex.rgb.status_colors.ap || '#a028ff';
        colWifi = ex.rgb.status_colors.wifi || '#ffc800';
        colError = ex.rgb.status_colors.error || '#ff1400';
      }
      rgbInited = true;
    }
  });

  async function pushRgb(save: boolean, opts: { notify?: boolean; preview?: string; resetColors?: boolean } = {}) {
    try {
      const params: Record<string, string> = {
        mode: rgbMode,
        brightness: String(rgbBri),
        color: rgbColor,
        pin: String(rgbPin),
        c_ready: colReady,
        c_print: colPrint,
        c_nousb: colNousb,
        c_ap: colAp,
        c_wifi: colWifi,
        c_err: colError,
        save: save ? '1' : '0',
      };
      if (opts.preview) params.preview = opts.preview;
      if (opts.resetColors) params.reset_colors = '1';
      const r = await fetch('/api/rgb', { method: 'POST', body: new URLSearchParams(params) });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      if (opts.notify) toast(opts.resetColors ? t('rgb_reset_done') : t('rgb_saved'), 'ok');
    } catch (e) {
      if (opts.notify) toast(`${t('rgb_err')}: ${(e as Error).message}`, 'error');
    }
  }

  function previewRgbDebounced(previewHex?: string) {
    clearTimeout(rgbTimer);
    rgbTimer = setTimeout(() => pushRgb(false, { preview: previewHex }), 60);
  }

  function setRgbMode(m: string) {
    rgbMode = m;
    pushRgb(true);
  }

  function pickPreset(hex: string) {
    rgbColor = hex;
    if (rgbMode === 'status' || rgbMode === 'off' || rgbMode === 'rainbow') {
      rgbMode = 'solid';
    }
    pushRgb(true);
  }

  function setRgbPin(p: number) {
    rgbPin = p;
    pushRgb(true, { notify: true });
  }

  function resetStatusColors() {
    colReady = '#00dc41';
    colPrint = '#00b4ff';
    colNousb = '#ff8c00';
    colAp = '#a028ff';
    colWifi = '#ffc800';
    colError = '#ff1400';
    pushRgb(true, { notify: true, resetColors: true });
  }

  async function scanWifi() {
    scanning = true;
    try {
      const r = await fetch('/api/scan', { cache: 'no-store' });
      if (!r.ok) throw new Error(`HTTP ${r.status}`);
      nets = await r.json();
      toast(t('st_found_wifi', { n: nets.length }), 'ok');
    } catch (e) {
      toast(`${t('st_scan_fail')}: ${(e as Error).message}`, 'error');
    } finally {
      scanning = false;
    }
  }

  async function saveConfig(ev: Event) {
    ev.preventDefault();
    if (!ssid.trim()) return toast(t('st_enter_ssid'), 'error');
    saving = true;
    try {
      const body = new URLSearchParams({
        ssid: ssid.trim(),
        pass,
        name: name.trim(),
        host: host.trim(),
      });
      const r = await fetch('/api/config', { method: 'POST', body });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      toast(t('st_saved_rebooting'), 'ok', [], 8000);
    } catch (e) {
      toast(`${t('st_save_err')}: ${(e as Error).message}`, 'error');
    } finally {
      saving = false;
    }
  }

  async function postAction(url: string, okMsg: string, failMsg: string) {
    try {
      const r = await fetch(url, { method: 'POST' });
      const js = await r.json();
      toast(js.ok ? okMsg : failMsg, js.ok ? 'ok' : 'error');
      setTimeout(refresh, 500);
      setTimeout(loadLogs, 600);
    } catch (e) {
      toast(`${failMsg}: ${(e as Error).message}`, 'error');
    }
  }

  async function toggleDryRun() {
    const next = !ex?.sys.dry_run;
    try {
      const body = new URLSearchParams({ on: next ? '1' : '0' });
      const r = await fetch('/api/devmode', { method: 'POST', body });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(`HTTP ${r.status}`);
      toast(js.dry_run ? t('st_dry_run_enabled') : t('st_dry_run_disabled'), 'ok', [], 5000);
      setTimeout(refresh, 250);
      setTimeout(loadLogs, 350);
    } catch (e) {
      toast((e as Error).message, 'error');
    }
  }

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
      setTimeout(refresh, 400);
      setTimeout(loadLogs, 500);
    } catch (e) {
      toast(`${t('st_usb_reset_fail')}: ${(e as Error).message}`, 'error');
    } finally {
      resetting = false;
    }
  }

  function onOtaPick(e: Event) {
    const f = (e.target as HTMLInputElement).files?.[0] ?? null;
    otaMsg = '';
    if (otaPhase === 'error' || otaPhase === 'done') otaPhase = 'idle';
    if (!f) {
      otaFile = null;
      return;
    }
    if (!f.name.toLowerCase().endsWith('.bin')) {
      toast(t('ota_err_ext'), 'error');
      (e.target as HTMLInputElement).value = '';
      otaFile = null;
      return;
    }
    const maxSz = ex?.sys.ota_max ?? 0;
    if (maxSz > 0 && f.size > maxSz) {
      toast(t('ota_err_size', { size: formatSize(f.size), max: formatSize(maxSz) }), 'error');
      (e.target as HTMLInputElement).value = '';
      otaFile = null;
      return;
    }
    otaFile = f;
  }

  function waitForOtaReconnect() {
    clearTimeout(otaBootTimer);
    clearInterval(otaPollTimer);
    otaBootTimer = setTimeout(() => {
      otaPollTimer = setInterval(async () => {
        try {
          const r = await fetch('/api/state', { cache: 'no-store' });
          if (r.ok) {
            clearInterval(otaPollTimer);
            otaPollTimer = undefined;
            otaPhase = 'done';
            toast(t('ota_done_reload'), 'ok');
            setTimeout(() => location.reload(), 900);
          }
        } catch {
          /* still rebooting */
        }
      }, 1500);
    }, 3000);
  }

  function startOta() {
    if (!otaFile || otaBusy) return;
    if (device.printer?.active) {
      toast(t('ota_err_busy'), 'error');
      return;
    }
    if (!confirm(t('ota_confirm', { name: otaFile.name, size: formatSize(otaFile.size) }))) {
      return;
    }

    otaPhase = 'uploading';
    otaPct = 0;
    otaLoaded = 0;
    otaTotal = otaFile.size;
    otaMsg = '';

    const form = new FormData();
    form.append('firmware', otaFile, otaFile.name);

    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/ota');
    xhr.upload.onprogress = (ev) => {
      if (ev.lengthComputable && ev.total > 0) {
        otaLoaded = ev.loaded;
        otaTotal = ev.total;
        otaPct = Math.min(100, Math.round((ev.loaded / ev.total) * 100));
        if (ev.loaded >= ev.total) otaPhase = 'verifying';
      }
    };
    xhr.onload = () => {
      let js: { ok?: boolean; message?: string } = {};
      try {
        js = JSON.parse(xhr.responseText || '{}');
      } catch {
        /* non-json */
      }
      if (xhr.status >= 200 && xhr.status < 300 && js.ok) {
        otaPhase = 'rebooting';
        otaPct = 100;
        otaMsg = '';
        toast(t('ota_rebooting'), 'ok', [], 10000);
        waitForOtaReconnect();
      } else {
        otaPhase = 'error';
        otaMsg = js.message || `HTTP ${xhr.status}`;
        toast(`${t('ota_failed')}: ${otaMsg}`, 'error', [], 7000);
        setTimeout(loadLogs, 300);
      }
    };
    xhr.onerror = () => {
      otaPhase = 'error';
      otaMsg = t('ota_net_err');
      toast(`${t('ota_failed')}: ${otaMsg}`, 'error', [], 7000);
    };
    xhr.send(form);
  }

  function formatRelDate(iso: string): string {
    if (!iso) return '';
    try {
      return new Date(iso).toLocaleString(i18n.lang === 'vi' ? 'vi-VN' : 'en-US', {
        year: 'numeric',
        month: '2-digit',
        day: '2-digit',
        hour: '2-digit',
        minute: '2-digit',
      });
    } catch {
      return iso;
    }
  }

  async function manualCheckGithub() {
    const rel = await checkGithubRelease({ silent: false });
    if (!rel) {
      toast(t('ota_gh_check_err'), 'error');
    } else if (otaCheck.hasUpdate) {
      toast(t('ota_gh_avail', { tag: rel.tag }), 'ok');
    } else {
      toast(t('ota_gh_uptodate', { tag: rel.tag }), 'ok');
    }
  }

  function startGhStatusPolling() {
    clearInterval(otaGhPollTimer);
    let lostCount = 0;
    otaGhPollTimer = setInterval(async () => {
      try {
        const r = await fetch('/api/ota/status', { cache: 'no-store' });
        if (!r.ok) throw new Error(`HTTP ${r.status}`);
        lostCount = 0;
        const st = await r.json();
        otaLoaded = Number(st.written || 0);
        otaTotal = Number(st.total || 0);
        otaPct = Number(st.percent || 0);

        if (st.state === 'connecting') {
          otaPhase = 'connecting';
        } else if (st.state === 'downloading') {
          otaPhase = 'downloading';
        } else if (st.state === 'verifying') {
          otaPhase = 'verifying';
          otaPct = 100;
        } else if (st.state === 'rebooting') {
          clearInterval(otaGhPollTimer);
          otaGhPollTimer = undefined;
          otaPhase = 'rebooting';
          otaPct = 100;
          toast(t('ota_rebooting'), 'ok', [], 10000);
          waitForOtaReconnect();
        } else if (st.state === 'error') {
          clearInterval(otaGhPollTimer);
          otaGhPollTimer = undefined;
          otaPhase = 'error';
          otaMsg = st.message || 'GitHub OTA failed';
          toast(`${t('ota_failed')}: ${otaMsg}`, 'error', [], 7000);
          setTimeout(loadLogs, 300);
        }
      } catch {
        lostCount++;
        // If ESP32 already rebooted right after finishing download/verify, wait cleanly for reconnect
        if (otaPct >= 95 || otaPhase === 'verifying' || lostCount >= 4) {
          clearInterval(otaGhPollTimer);
          otaGhPollTimer = undefined;
          otaPhase = 'rebooting';
          otaPct = 100;
          toast(t('ota_rebooting'), 'ok', [], 10000);
          waitForOtaReconnect();
        }
      }
    }, 450);
  }

  async function startGithubOta() {
    const rel = otaCheck.release;
    if (!rel?.binUrl || otaBusy) return;
    if (device.printer?.active) {
      toast(t('ota_err_busy'), 'error');
      return;
    }
    const sizeStr = rel.binSize > 0 ? formatSize(rel.binSize) : '~1.8 MB';
    if (!confirm(t('ota_gh_confirm', { tag: rel.tag, size: sizeStr }))) {
      return;
    }

    otaPhase = 'connecting';
    otaPct = 0;
    otaLoaded = 0;
    otaTotal = rel.binSize;
    otaMsg = '';

    try {
      const r = await fetch('/api/ota/github', {
        method: 'POST',
        body: new URLSearchParams({ url: rel.binUrl }),
      });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      startGhStatusPolling();
    } catch (e) {
      otaPhase = 'error';
      otaMsg = (e as Error).message;
      toast(`${t('ota_failed')}: ${otaMsg}`, 'error', [], 7000);
    }
  }

  async function loadLogs() {
    try {
      const r = await fetch('/api/logs', { cache: 'no-store' });
      if (r.ok) {
        logs = await r.text();
        if (logsEl) logsEl.scrollTop = logsEl.scrollHeight;
      }
    } catch {
      /* offline */
    }
  }

  async function clearLogs() {
    await fetch('/api/logs/clear', { method: 'POST' }).catch(() => {});
    logs = '';
  }

  onMount(() => {
    const onInstallPrompt = (e: Event) => {
      e.preventDefault();
      deferredInstall = e as BeforeInstallPromptEvent;
    };
    window.addEventListener('beforeinstallprompt', onInstallPrompt);
    loadLogs();
    maybeAutoCheckRelease();
    fetch('/api/ota/status', { cache: 'no-store' })
      .then((r) => (r.ok ? r.json() : null))
      .then((st) => {
        if (st && (st.state === 'connecting' || st.state === 'downloading' || st.state === 'verifying')) {
          otaPhase = st.state;
          otaLoaded = Number(st.written || 0);
          otaTotal = Number(st.total || 0);
          otaPct = Number(st.percent || 0);
          startGhStatusPolling();
        }
      })
      .catch(() => {});
    const id = setInterval(() => {
      if (autoLog && !otaBusy) loadLogs();
    }, 2500);
    return () => {
      window.removeEventListener('beforeinstallprompt', onInstallPrompt);
      clearInterval(id);
      clearTimeout(rgbTimer);
      clearTimeout(otaBootTimer);
      clearInterval(otaPollTimer);
      clearInterval(otaGhPollTimer);
    };
  });
</script>

<div class="grid">
  <section class="card card-pad full pref-card">
    <div class="pref-grid">
      <div class="row wrap" style="gap:12px">
        <div class="grow">
          <h2 class="pref-h"><Languages size={18} /> {t('st_lang_title')}</h2>
          <span class="muted small">{t('st_lang_hint')}</span>
        </div>
        <div class="pills">
          <button type="button" class="pill" class:on={i18n.lang === 'vi'} onclick={() => setLang('vi')}>
            Tiếng Việt
          </button>
          <button type="button" class="pill" class:on={i18n.lang === 'en'} onclick={() => setLang('en')}>
            English
          </button>
        </div>
      </div>

      <div class="row wrap" style="gap:12px">
        <div class="grow">
          <h2 class="pref-h">
            {#if theme.mode === 'light'}<Sun size={18} />{:else if theme.mode === 'dark'}<Moon size={18} />{:else}<Monitor size={18} />{/if}
            {t('st_theme_title')}
          </h2>
          <span class="muted small">{t('st_theme_hint')}</span>
        </div>
        <div class="pills">
          <button type="button" class="pill" class:on={theme.mode === 'auto'} onclick={() => setTheme('auto')}>
            <Monitor size={14} /> {t('theme_auto')}
          </button>
          <button type="button" class="pill" class:on={theme.mode === 'light'} onclick={() => setTheme('light')}>
            <Sun size={14} /> {t('theme_light')}
          </button>
          <button type="button" class="pill" class:on={theme.mode === 'dark'} onclick={() => setTheme('dark')}>
            <Moon size={14} /> {t('theme_dark')}
          </button>
        </div>
      </div>
    </div>

    <div class="pwa-row row wrap">
      <div class="grow">
        <div class="pref-sub"><Smartphone size={15} /> {t('pwa_title')}</div>
        <span class="muted small">{isStandalone ? t('pwa_installed') : t('pwa_hint')}</span>
      </div>
      {#if deferredInstall && !isStandalone}
        <button type="button" class="btn primary small" onclick={installPwa}>
          <Smartphone size={15} /> {t('pwa_install_btn')}
        </button>
      {/if}
    </div>
  </section>

  <section class="card card-pad">
    <div class="row wrap head">
      <h2 class="grow"><Wifi size={18} /> {t('st_wifi_title')}</h2>
      <button class="btn" onclick={scanWifi} disabled={scanning}>
        {#if scanning}<LoaderCircle size={16} class="spin" />{:else}<RefreshCw size={16} />{/if}
        {t('st_scan_wifi')}
      </button>
    </div>

    {#if ex?.net.ap_mode}
      <p class="banner warn">{t('st_ap_banner', { ip: ex.net.ip })}</p>
    {:else if ex}
      <p class="muted small" style="margin-bottom:12px">
        {t('st_sta_info', { ssid: ex.net.ssid, ip: ex.net.ip, rssi: ex.net.rssi })}
        <code>ipp://{ex.net.ip}:631/ipp/print</code>
      </p>
    {/if}

    {#if nets.length}
      <div class="nets">
        {#each nets as n}
          <button
            type="button"
            class="net"
            class:on={ssid === n.ssid}
            onclick={() => (ssid = n.ssid)}
          >
            <span class="ellipsis"><b>{n.ssid}</b></span>
            <span class="muted small">{n.rssi} dBm{n.open ? ` · ${t('st_open_net')}` : ''}</span>
          </button>
        {/each}
      </div>
    {/if}

    <form class="form" onsubmit={saveConfig}>
      <div class="field">
        <span class="label">{t('st_ssid_label')}</span>
        <input class="input" bind:value={ssid} required placeholder={t('st_ssid_ph')} />
      </div>
      <div class="field">
        <span class="label">{t('st_pass_label')}</span>
        <input class="input" type="password" bind:value={pass} placeholder={t('st_pass_ph')} />
      </div>
      <div class="field">
        <span class="label">{t('st_name_label')}</span>
        <input class="input" bind:value={name} required placeholder="HP LaserJet M15a (ESP32)" />
      </div>
      <div class="field">
        <span class="label">{t('st_host_label')}</span>
        <input class="input" bind:value={host} required placeholder="hp-airprint" />
      </div>
      <div class="row wrap" style="margin-top:4px">
        <button class="btn primary" type="submit" disabled={saving}>
          {#if saving}<LoaderCircle size={17} class="spin" />{:else}<Save size={17} />{/if}
          {t('st_save_reboot')}
        </button>
        <span class="muted small">{t('st_boot_hint')}</span>
      </div>
    </form>
  </section>

  <section class="card card-pad">
    <div class="row wrap head">
      <h2 class="grow"><Usb size={18} /> {t('st_diag_title')}</h2>
    </div>
    {#if ex}
      <dl class="specs">
        <div><dt>{t('st_usb_dev')}</dt><dd>{ex.usb.connected ? `${ex.usb.vid_pid} · ${ex.usb.product || 'Unknown'}` : t('st_not_connected')}</dd></div>
        <div><dt>{t('st_serial')}</dt><dd>{ex.usb.serial || '—'}</dd></div>
        <div><dt>{t('st_usb_ch')}</dt><dd>{ex.usb.ipp_channels} {t('st_channel_unit')} {ex.usb.interfaces ? `(${ex.usb.interfaces})` : ''}</dd></div>
        <div><dt>URF / DPI</dt><dd>{ex.ipp.urf || '—'} ({ex.ipp.preferred_dpi} dpi)</dd></div>
        <div><dt>PDLs</dt><dd class="wrap-all">{ex.ipp.pdl || '—'}</dd></div>
        <div><dt>UUID</dt><dd class="wrap-all">{ex.ipp.uuid || '—'}</dd></div>
        <div><dt>{t('st_traffic')}</dt><dd>{t('st_traffic_fmt', { jobs: ex.proxy.print_requests, bytes: formatSize(ex.proxy.bytes_sent), req: ex.proxy.total_requests, err: ex.proxy.errors })}</dd></div>
        <div>
          <dt>{t('st_sys')}</dt>
          <dd>{t('st_sys_fmt', {
            ram: Math.round(ex.sys.free_heap / 1024),
            min: Math.round((ex.sys.min_free_heap ?? ex.sys.free_heap) / 1024),
            rst: ex.sys.reset_reason || 'poweron',
            m: Math.floor(ex.sys.uptime_s / 60),
            s: ex.sys.uptime_s % 60,
          })}</dd>
        </div>
        <div>
          <dt>{t('st_psram')}</dt>
          <dd>
            {#if ex.sys.psram_total && ex.sys.psram_total > 0}
              <span class="psram-dot" aria-hidden="true">●</span>
              {t('st_psram_fmt', {
                used: formatSize(Math.max(0, ex.sys.psram_total - (ex.sys.psram_free ?? ex.sys.psram_total))),
                total: formatSize(ex.sys.psram_total),
                free: formatSize(ex.sys.psram_free ?? 0),
              })}
            {:else}
              <span class="muted">{t('st_psram_none')}</span>
            {/if}
          </dd>
        </div>
        {#if ex.sys.fw_version}
          <div><dt>Firmware</dt><dd>v{ex.sys.fw_version}{ex.sys.ota_part ? ` (${ex.sys.ota_part})` : ''}{ex.sys.build_date ? ` · ${ex.sys.build_date}` : ''}</dd></div>
        {/if}
      </dl>
      {#if ex.usb.ieee1284}
        <p class="muted small wrap-all" style="margin-top:10px"><b>IEEE 1284:</b> {ex.usb.ieee1284}</p>
      {/if}
    {:else}
      <p class="muted">{t('st_loading')}</p>
    {/if}

    <div class="row wrap" style="margin-top:16px">
      <button class="btn" onclick={() => postAction('/api/probe', t('st_reprobe_ok'), t('st_reprobe_fail'))}>
        <RefreshCw size={16} /> {t('st_reprobe')}
      </button>
      <button class="btn" onclick={softResetPrinter} disabled={resetting || !ex?.usb.connected}>
        {#if resetting}<LoaderCircle size={16} class="spin" />{:else}<RotateCcw size={16} />{/if}
        {resetting ? t('st_usb_resetting') : t('st_usb_reset')}
      </button>
      <button class="btn" class:primary={ex?.sys.dry_run} onclick={toggleDryRun}>
        <Zap size={16} /> {ex?.sys.dry_run ? t('st_dry_run_on') : t('st_dry_run_off')}
      </button>
      <button class="btn danger" onclick={() => postAction('/api/reboot', t('st_rebooting'), t('st_reboot'))}>
        <Power size={16} /> {t('st_reboot')}
      </button>
    </div>
  </section>

  <section class="card card-pad full">
    <div class="row wrap head">
      <h2 class="grow"><Sparkles size={18} /> {t('rgb_title')}</h2>
      <button class="btn" onclick={() => postAction('/api/identify', t('rgb_flashing'), t('rgb_err'))}>
        <Zap size={15} /> {t('rgb_flash')}
      </button>
    </div>

    <div class="rgb-layout">
      <div class="field">
        <span class="label">{t('rgb_mode')}</span>
        <div class="pills">
          {#each rgbModes as m}
            <button
              type="button"
              class="pill"
              class:on={rgbMode === m.id}
              onclick={() => setRgbMode(m.id)}
            >{m.label}</button>
          {/each}
        </div>
      </div>

      <div class="field">
        <div class="row">
          <span class="label grow">{t('rgb_brightness')}</span>
          <span class="small muted"><b>{rgbBri}%</b></span>
        </div>
        <input
          class="slider"
          type="range"
          min="0"
          max="100"
          step="1"
          bind:value={rgbBri}
          oninput={() => previewRgbDebounced()}
          onchange={() => pushRgb(true)}
        />
      </div>

      <div class="field">
        <span class="label">{t('rgb_color')}</span>
        <div class="row wrap" style="gap:8px">
          <input
            class="color-pick"
            type="color"
            bind:value={rgbColor}
            oninput={() => {
              if (rgbMode !== 'solid' && rgbMode !== 'breathe') rgbMode = 'solid';
              previewRgbDebounced();
            }}
            onchange={() => pushRgb(true)}
          />
          {#each RGB_PRESETS as c}
            <button
              type="button"
              class="swatch"
              class:on={rgbColor.toLowerCase() === c.hex && (rgbMode === 'solid' || rgbMode === 'breathe')}
              style="background:{c.hex}"
              title={c.title}
              aria-label={c.title}
              onclick={() => pickPreset(c.hex)}
            ></button>
          {/each}
          <code class="small">{rgbColor.toUpperCase()}</code>
        </div>
      </div>

      <div class="field">
        <span class="label">{t('rgb_pin')}</span>
        <div class="pills">
          <button type="button" class="pill" class:on={rgbPin === 48} onclick={() => setRgbPin(48)}>{t('rgb_pin_def')}</button>
          <button type="button" class="pill" class:on={rgbPin === 38} onclick={() => setRgbPin(38)}>{t('rgb_pin_v11')}</button>
        </div>
      </div>
    </div>

    <div class="status-colors">
      <div class="row wrap" style="margin-bottom:8px;gap:8px">
        <div class="grow">
          <span class="label">{t('rgb_status_colors_title')}</span>
          <div class="muted small">{t('rgb_status_colors_hint')}</div>
        </div>
        <button type="button" class="btn ghost small" onclick={resetStatusColors}>
          <RotateCcw size={14} /> {t('rgb_reset_colors')}
        </button>
      </div>

      <div class="sc-grid">
        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colReady}
            oninput={() => previewRgbDebounced(colReady)}
            onchange={() => pushRgb(true, { preview: colReady })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_ready')}</b>
            <code class="small">{colReady.toUpperCase()}</code>
          </span>
        </label>

        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colPrint}
            oninput={() => previewRgbDebounced(colPrint)}
            onchange={() => pushRgb(true, { preview: colPrint })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_print')}</b>
            <code class="small">{colPrint.toUpperCase()}</code>
          </span>
        </label>

        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colError}
            oninput={() => previewRgbDebounced(colError)}
            onchange={() => pushRgb(true, { preview: colError })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_error')}</b>
            <code class="small">{colError.toUpperCase()}</code>
          </span>
        </label>

        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colNousb}
            oninput={() => previewRgbDebounced(colNousb)}
            onchange={() => pushRgb(true, { preview: colNousb })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_nousb')}</b>
            <code class="small">{colNousb.toUpperCase()}</code>
          </span>
        </label>

        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colAp}
            oninput={() => previewRgbDebounced(colAp)}
            onchange={() => pushRgb(true, { preview: colAp })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_ap')}</b>
            <code class="small">{colAp.toUpperCase()}</code>
          </span>
        </label>

        <label class="sc-item">
          <input
            class="color-pick"
            type="color"
            bind:value={colWifi}
            oninput={() => previewRgbDebounced(colWifi)}
            onchange={() => pushRgb(true, { preview: colWifi })}
          />
          <span class="sc-txt">
            <b>{t('rgb_st_wifi')}</b>
            <code class="small">{colWifi.toUpperCase()}</code>
          </span>
        </label>
      </div>
    </div>
  </section>

  <section class="card card-pad full">
    <div class="row wrap head">
      <h2 class="grow"><CloudUpload size={18} /> {t('ota_title')}</h2>
      {#if ex?.sys.fw_version}
        <span class="badge">v{ex.sys.fw_version}{ex.sys.ota_part ? ` · ${ex.sys.ota_part}` : ''}</span>
      {/if}
    </div>
    <p class="muted small" style="margin-bottom:12px">{t('ota_desc')}</p>

    {#if ex?.sys.fw_version}
      <div class="ota-meta small muted">
        <span>{t('ota_current')}: <b>v{ex.sys.fw_version}</b>{#if ex.sys.build_date} ({ex.sys.build_date}){/if}</span>
        {#if ex.sys.ota_part}<span>{t('ota_partition')}: <code>{ex.sys.ota_part}</code></span>{/if}
        {#if ex.sys.ota_max}<span>{t('ota_max_size')}: <b>{formatSize(ex.sys.ota_max)}</b></span>{/if}
      </div>
    {/if}

    <div class="gh-box" class:gh-new={otaCheck.hasUpdate}>
      <div class="row wrap" style="gap:8px;margin-bottom:8px">
        <span class="grow" style="display:inline-flex;align-items:center;gap:7px;font-weight:600">
          <CloudDownload size={17} /> {t('ota_gh_title')}
        </span>
        <button type="button" class="btn small" onclick={manualCheckGithub} disabled={otaCheck.checking || otaBusy}>
          {#if otaCheck.checking}<LoaderCircle size={15} class="spin" />{:else}<RefreshCw size={15} />{/if}
          {otaCheck.checking ? t('ota_gh_checking') : t('ota_gh_check')}
        </button>
      </div>

      {#if ex?.net.ap_mode}
        <p class="muted small">{t('ota_gh_ap_note')}</p>
      {:else if otaCheck.release}
        {@const rel = otaCheck.release}
        <div class="row wrap" style="gap:8px;margin-bottom:8px">
          <span class="pill {otaCheck.hasUpdate ? 'ok' : ''}">
            {otaCheck.hasUpdate ? t('ota_gh_avail', { tag: rel.tag }) : t('ota_gh_uptodate', { tag: rel.tag })}
          </span>
          <span class="muted small">
            {rel.binName}{rel.binSize > 0 ? ` · ${formatSize(rel.binSize)}` : ''}{rel.updatedAt ? ` · ${formatRelDate(rel.updatedAt)}` : ''}
          </span>
          <a class="small gh-link" href={rel.htmlUrl} target="_blank" rel="noreferrer">
            {t('ota_gh_view_notes')} <ExternalLink size={13} />
          </a>
        </div>

        {#if ghChanges.length}
          <ul class="gh-changes small muted">
            {#each ghChanges as line}
              <li>{line}</li>
            {/each}
          </ul>
        {/if}

        <div class="row wrap" style="gap:8px;margin-top:10px">
          <button
            type="button"
            class="btn {otaCheck.hasUpdate ? 'primary' : ''}"
            onclick={startGithubOta}
            disabled={otaBusy || Boolean(device.printer?.active)}
          >
            {#if otaBusy}<LoaderCircle size={16} class="spin" />{:else}<CloudDownload size={16} />{/if}
            {otaCheck.hasUpdate ? t('ota_gh_update_btn') : t('ota_gh_reinstall_btn')}
          </button>
          <a class="btn ghost" href={rel.binUrl} target="_blank" rel="noreferrer">
            <Download size={15} /> {t('ota_gh_download_btn')}
          </a>
        </div>
      {:else if otaCheck.error}
        <p class="small err">{t('ota_gh_check_err')} ({otaCheck.error})</p>
      {/if}
    </div>

    <div class="ota-div small muted">{t('ota_manual_divider')}</div>

    <div class="ota-row">
      <input
        bind:this={otaInput}
        type="file"
        accept=".bin,application/octet-stream"
        hidden
        disabled={otaBusy}
        onchange={onOtaPick}
      />
      <button type="button" class="btn" onclick={() => otaInput.click()} disabled={otaBusy}>
        <CloudUpload size={16} /> {t('ota_pick_file')}
      </button>
      <div class="ota-file grow ellipsis">
        {#if otaFile}
          <b>{otaFile.name}</b>
          <span class="muted small"> · {formatSize(otaFile.size)}</span>
        {:else}
          <span class="muted small">{t('ota_no_file')}</span>
        {/if}
      </div>
      <button
        type="button"
        class="btn primary"
        onclick={startOta}
        disabled={!otaFile || otaBusy || Boolean(device.printer?.active)}
      >
        {#if otaBusy}<LoaderCircle size={16} class="spin" />{:else}<CloudUpload size={16} />{/if}
        {t('ota_flash_btn')}
      </button>
    </div>

    {#if otaMergedWarn}
      <p class="banner warn row" style="margin-top:10px;margin-bottom:0">
        <TriangleAlert size={16} /> <span>{t('ota_warn_merged')}</span>
      </p>
    {/if}

    {#if otaPhase !== 'idle'}
      <div class="ota-status">
        <div class="row small">
          {#if otaPhase === 'done'}
            <CircleCheck size={16} style="color:var(--ok)" />
            <span class="grow"><b>{t('ota_done_reload')}</b></span>
          {:else if otaPhase === 'error'}
            <TriangleAlert size={16} style="color:var(--err)" />
            <span class="grow err"><b>{t('ota_failed')}:</b> {otaMsg}</span>
          {:else}
            <LoaderCircle size={16} class="spin" />
            <span class="grow">
              {#if otaPhase === 'connecting'}
                {t('ota_gh_connecting')}
              {:else if otaPhase === 'downloading'}
                {t('ota_gh_downloading', { pct: otaPct })} ({formatSize(otaLoaded)} / {formatSize(otaTotal)})
              {:else if otaPhase === 'uploading'}
                {t('ota_uploading', { pct: otaPct })} ({formatSize(otaLoaded)} / {formatSize(otaTotal)})
              {:else if otaPhase === 'verifying'}
                {t('ota_verifying')}
              {:else}
                {t('ota_rebooting')}
              {/if}
            </span>
          {/if}
        </div>
        {#if otaPhase === 'connecting' || otaPhase === 'downloading' || otaPhase === 'uploading' || otaPhase === 'verifying' || otaPhase === 'rebooting' || otaPhase === 'done'}
          <div class="bar" style="margin-top:8px">
            <div style:width="{otaPhase === 'connecting' ? 8 : otaPct}%"></div>
          </div>
        {/if}
      </div>
    {/if}

    <p class="muted small" style="margin-top:10px">{t('ota_hint')}</p>
  </section>

  <section class="card card-pad full">
    <div class="row wrap head">
      <h2 class="grow"><Terminal size={18} /> {t('st_logs_title')}</h2>
      <label class="row small muted" style="cursor:pointer">
        <input type="checkbox" bind:checked={autoLog} /> {t('st_auto_refresh')}
      </label>
      <button class="btn" onclick={loadLogs}><RefreshCw size={15} /> {t('st_refresh')}</button>
      <button class="btn ghost" onclick={clearLogs}><Trash2 size={15} /> {t('st_clear')}</button>
    </div>
    <pre class="logs" bind:this={logsEl}>{logs || t('st_no_logs')}</pre>
  </section>
</div>

<style>
  .grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 18px;
  }
  .full {
    grid-column: 1 / -1;
  }
  .pref-grid {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 16px 24px;
    align-items: center;
  }
  .pref-h {
    display: flex;
    align-items: center;
    gap: 8px;
    margin: 0 0 3px;
  }
  .pref-sub {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    font-weight: 600;
    font-size: 0.9rem;
    margin-bottom: 2px;
  }
  .pwa-row {
    margin-top: 14px;
    padding-top: 12px;
    border-top: 1px solid var(--border);
    gap: 10px;
  }
  .head {
    margin-bottom: 12px;
  }
  .head h2 {
    display: flex;
    align-items: center;
    gap: 8px;
    margin: 0;
  }
  .banner {
    padding: 10px 12px;
    border-radius: 10px;
    font-size: 0.88rem;
    margin-bottom: 12px;
    background: color-mix(in srgb, var(--warn) 14%, transparent);
    border: 1px solid color-mix(in srgb, var(--warn) 40%, transparent);
  }
  .nets {
    display: grid;
    gap: 6px;
    max-height: 170px;
    overflow: auto;
    margin-bottom: 14px;
  }
  .net {
    display: flex;
    justify-content: space-between;
    align-items: center;
    gap: 10px;
    padding: 8px 11px;
    border-radius: 9px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    color: var(--text);
    cursor: pointer;
    text-align: left;
  }
  .net:hover,
  .net.on {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .form {
    display: grid;
    gap: 12px;
  }
  .rgb-layout {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 14px 20px;
    align-items: start;
  }
  .pills {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    padding: 6px 12px;
    border-radius: 999px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    color: var(--text);
    font-size: 0.85rem;
    font-weight: 500;
    cursor: pointer;
  }
  .pill:hover {
    border-color: var(--accent);
  }
  .pill.on {
    background: var(--accent);
    border-color: var(--accent);
    color: #fff;
  }
  .slider {
    width: 100%;
    accent-color: var(--accent);
    cursor: pointer;
  }
  .color-pick {
    width: 36px;
    height: 30px;
    padding: 2px;
    border-radius: 7px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    cursor: pointer;
    flex: none;
  }
  .swatch {
    width: 24px;
    height: 24px;
    border-radius: 999px;
    border: 2px solid transparent;
    box-shadow: inset 0 0 0 1px rgba(0, 0, 0, 0.2);
    cursor: pointer;
  }
  .swatch.on {
    border-color: var(--text);
    transform: scale(1.12);
  }
  .status-colors {
    margin-top: 16px;
    padding-top: 14px;
    border-top: 1px solid var(--border);
  }
  .sc-grid {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: 10px;
  }
  .sc-item {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 9px 11px;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    cursor: pointer;
  }
  .sc-item:hover {
    border-color: var(--accent);
  }
  .sc-txt {
    display: grid;
    gap: 2px;
    min-width: 0;
    font-size: 0.84rem;
  }
  .sc-txt b {
    font-weight: 600;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .specs {
    display: grid;
    gap: 8px;
    margin: 0;
    font-size: 0.88rem;
  }
  .specs > div {
    display: grid;
    grid-template-columns: 120px 1fr;
    gap: 8px;
    padding-bottom: 6px;
    border-bottom: 1px solid var(--border);
  }
  .specs dt {
    color: var(--muted);
    font-weight: 600;
  }
  .specs dd {
    margin: 0;
  }
  .wrap-all {
    word-break: break-word;
  }
  .badge {
    display: inline-flex;
    align-items: center;
    padding: 3px 10px;
    border-radius: 999px;
    font-size: 0.8rem;
    font-weight: 600;
    background: var(--accent-soft);
    color: var(--accent);
  }
  .ota-meta {
    display: flex;
    flex-wrap: wrap;
    gap: 8px 18px;
    margin-bottom: 12px;
  }
  .gh-box {
    padding: 13px 14px;
    border-radius: 11px;
    border: 1px solid var(--border);
    background: var(--surface-2);
    margin-bottom: 12px;
  }
  .gh-box.gh-new {
    border-color: color-mix(in srgb, var(--ok) 45%, var(--border));
    background: color-mix(in srgb, var(--ok) 6%, var(--surface-2));
  }
  .gh-link {
    display: inline-flex;
    align-items: center;
    gap: 4px;
    text-decoration: none;
  }
  .gh-link:hover {
    text-decoration: underline;
  }
  .gh-changes {
    margin: 6px 0 0;
    padding-left: 18px;
    display: grid;
    gap: 3px;
  }
  .ota-div {
    margin: 12px 0 8px;
    font-weight: 500;
  }
  .ota-row {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 10px;
    padding: 12px;
    border-radius: 10px;
    border: 1px dashed var(--border);
    background: var(--surface-2);
  }
  .ota-file {
    min-width: 180px;
  }
  .ota-status {
    margin-top: 12px;
    padding: 10px 12px;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: var(--surface-2);
  }
  code {
    font-size: 0.85em;
    padding: 1px 5px;
    border-radius: 5px;
    background: var(--surface-3);
  }
  .psram-dot {
    color: var(--ok, #16a34a);
    margin-right: 4px;
  }
  .logs {
    margin: 0;
    padding: 12px;
    border-radius: 10px;
    background: #0f172a;
    color: #e2e8f0;
    font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
    font-size: 0.78rem;
    line-height: 1.45;
    max-height: 360px;
    overflow: auto;
    white-space: pre-wrap;
    word-break: break-word;
  }
  @media (max-width: 900px) {
    .grid,
    .pref-grid,
    .rgb-layout {
      grid-template-columns: 1fr;
    }
    .sc-grid {
      grid-template-columns: repeat(2, 1fr);
    }
    .specs > div {
      grid-template-columns: 1fr;
      gap: 2px;
    }
  }
  @media (max-width: 540px) {
    .sc-grid {
      grid-template-columns: 1fr;
    }
  }
</style>
