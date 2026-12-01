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
  import { device, refresh } from '../lib/device.svelte';
  import { formatSize } from '../lib/files.svelte';
  import { toast } from '../lib/ui.svelte';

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
  let rgbInited = $state(false);
  let rgbTimer: ReturnType<typeof setTimeout> | undefined;

  const RGB_MODES = [
    { id: 'status', label: 'Status' },
    { id: 'solid', label: 'Solid' },
    { id: 'breathe', label: 'Breathe' },
    { id: 'rainbow', label: 'Rainbow' },
    { id: 'off', label: 'Off' },
  ] as const;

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

  const ex = $derived(device.extra);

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
      rgbInited = true;
    }
  });

  async function pushRgb(save: boolean, notify = false) {
    try {
      const body = new URLSearchParams({
        mode: rgbMode,
        brightness: String(rgbBri),
        color: rgbColor,
        pin: String(rgbPin),
        save: save ? '1' : '0',
      });
      const r = await fetch('/api/rgb', { method: 'POST', body });
      const js = await r.json();
      if (!r.ok || !js.ok) throw new Error(js.message || `HTTP ${r.status}`);
      if (notify) toast('RGB LED saved', 'ok');
    } catch (e) {
      if (notify) toast(`RGB error: ${(e as Error).message}`, 'error');
    }
  }

  function previewRgbDebounced() {
    clearTimeout(rgbTimer);
    rgbTimer = setTimeout(() => pushRgb(false, false), 60);
  }

  function setRgbMode(m: string) {
    rgbMode = m;
    pushRgb(true, false);
  }

  function pickPreset(hex: string) {
    rgbColor = hex;
    if (rgbMode === 'status' || rgbMode === 'off' || rgbMode === 'rainbow') {
      rgbMode = 'solid';
    }
    pushRgb(true, false);
  }

  function setRgbPin(p: number) {
    rgbPin = p;
    pushRgb(true, true);
  }

  async function scanWifi() {
    scanning = true;
    try {
      const r = await fetch('/api/scan', { cache: 'no-store' });
      if (!r.ok) throw new Error(`HTTP ${r.status}`);
      nets = await r.json();
      toast(`Found ${nets.length} Wi-Fi network${nets.length === 1 ? '' : 's'}`, 'ok');
    } catch (e) {
      toast(`Scan failed: ${(e as Error).message}`, 'error');
    } finally {
      scanning = false;
    }
  }

  async function saveConfig(ev: Event) {
    ev.preventDefault();
    if (!ssid.trim()) return toast('Enter a Wi-Fi SSID', 'error');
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
      toast(js.message || 'Saved! ESP32-S3 is rebooting…', 'ok', [], 8000);
    } catch (e) {
      toast(`Save error: ${(e as Error).message}`, 'error');
    } finally {
      saving = false;
    }
  }

  async function postAction(url: string, label: string) {
    try {
      const r = await fetch(url, { method: 'POST' });
      const js = await r.json();
      toast(js.message || label, js.ok ? 'ok' : 'error');
      setTimeout(refresh, 500);
      setTimeout(loadLogs, 600);
    } catch (e) {
      toast(`${label}: ${(e as Error).message}`, 'error');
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
    loadLogs();
    const id = setInterval(() => {
      if (autoLog) loadLogs();
    }, 2500);
    return () => {
      clearInterval(id);
      clearTimeout(rgbTimer);
    };
  });
</script>

<div class="grid">
  <section class="card card-pad">
    <div class="row wrap head">
      <h2 class="grow"><Wifi size={18} /> Wi-Fi &amp; AirPrint</h2>
      <button class="btn" onclick={scanWifi} disabled={scanning}>
        {#if scanning}<LoaderCircle size={16} class="spin" />{:else}<RefreshCw size={16} />{/if}
        Scan Wi-Fi
      </button>
    </div>

    {#if ex?.net.ap_mode}
      <p class="banner warn">
        Setup AP mode active (<b>HP-AirPrint-Setup</b> · {ex.net.ip}). Pick your 2.4 GHz Wi-Fi below and save.
      </p>
    {:else if ex}
      <p class="muted small" style="margin-bottom:12px">
        Connected to <b>{ex.net.ssid}</b> · IP <b>{ex.net.ip}</b> ({ex.net.rssi} dBm) · AirPrint URI:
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
            <span class="muted small">{n.rssi} dBm{n.open ? ' · Open' : ''}</span>
          </button>
        {/each}
      </div>
    {/if}

    <form class="form" onsubmit={saveConfig}>
      <div class="field">
        <span class="label">Wi-Fi SSID (2.4 GHz)</span>
        <input class="input" bind:value={ssid} required placeholder="Your router Wi-Fi name" />
      </div>
      <div class="field">
        <span class="label">Wi-Fi Password</span>
        <input
          class="input"
          type="password"
          bind:value={pass}
          placeholder="Leave blank to keep existing password (or for open Wi-Fi)"
        />
      </div>
      <div class="field">
        <span class="label">AirPrint Printer Name</span>
        <input class="input" bind:value={name} required placeholder="HP LaserJet M15a (ESP32)" />
      </div>
      <div class="field">
        <span class="label">Hostname (.local)</span>
        <input class="input" bind:value={host} required placeholder="hp-airprint" />
      </div>
      <div class="row wrap" style="margin-top:4px">
        <button class="btn primary" type="submit" disabled={saving}>
          {#if saving}<LoaderCircle size={17} class="spin" />{:else}<Save size={17} />{/if}
          Save &amp; Reboot
        </button>
        <span class="muted small">Hold BOOT button (GPIO 0) 5s to reset Wi-Fi back to AP setup.</span>
      </div>
    </form>
  </section>

  <section class="card card-pad">
    <div class="row wrap head">
      <h2 class="grow"><Usb size={18} /> USB &amp; AirPrint Diagnostics</h2>
    </div>
    {#if ex}
      <dl class="specs">
        <div><dt>USB Device</dt><dd>{ex.usb.connected ? `${ex.usb.vid_pid} · ${ex.usb.product || 'Unknown'}` : 'Not connected'}</dd></div>
        <div><dt>Serial</dt><dd>{ex.usb.serial || '—'}</dd></div>
        <div><dt>USB Channel</dt><dd>{ex.usb.ipp_channels} channel(s) {ex.usb.interfaces ? `(${ex.usb.interfaces})` : ''}</dd></div>
        <div><dt>URF / DPI</dt><dd>{ex.ipp.urf || '—'} ({ex.ipp.preferred_dpi} dpi)</dd></div>
        <div><dt>PDLs</dt><dd class="wrap-all">{ex.ipp.pdl || '—'}</dd></div>
        <div><dt>UUID</dt><dd class="wrap-all">{ex.ipp.uuid || '—'}</dd></div>
        <div><dt>Print traffic</dt><dd>{ex.proxy.print_requests} print jobs · {formatSize(ex.proxy.bytes_sent)} · {ex.proxy.total_requests} IPP req ({ex.proxy.errors} err)</dd></div>
        <div><dt>ESP32-S3 System</dt><dd>Free RAM {Math.round(ex.sys.free_heap / 1024)} KB · Uptime {Math.floor(ex.sys.uptime_s / 60)}m {ex.sys.uptime_s % 60}s</dd></div>
      </dl>
      {#if ex.usb.ieee1284}
        <p class="muted small wrap-all" style="margin-top:10px"><b>IEEE 1284:</b> {ex.usb.ieee1284}</p>
      {/if}
    {:else}
      <p class="muted">Loading device info…</p>
    {/if}

    <div class="row wrap" style="margin-top:16px">
      <button class="btn" onclick={() => postAction('/api/probe', 'Re-probe USB')}>
        <RefreshCw size={16} /> Re-probe USB
      </button>
      <button class="btn" onclick={() => postAction('/api/usbreset', 'USB Soft Reset')}>
        <RotateCcw size={16} /> USB Soft Reset
      </button>
      <button class="btn danger" onclick={() => postAction('/api/reboot', 'Reboot')}>
        <Power size={16} /> Reboot ESP32
      </button>
    </div>
  </section>

  <section class="card card-pad full">
    <div class="row wrap head">
      <h2 class="grow"><Sparkles size={18} /> Onboard RGB LED</h2>
      <button class="btn" onclick={() => postAction('/api/identify', 'Identify LED')}>
        <Zap size={15} /> Flash Identify
      </button>
    </div>

    <div class="rgb-layout">
      <div class="field">
        <span class="label">LED Mode</span>
        <div class="pills">
          {#each RGB_MODES as m}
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
          <span class="label grow">Brightness</span>
          <span class="small muted"><b>{rgbBri}%</b></span>
        </div>
        <input
          class="slider"
          type="range"
          min="0"
          max="100"
          step="1"
          bind:value={rgbBri}
          oninput={previewRgbDebounced}
          onchange={() => pushRgb(true, false)}
        />
      </div>

      <div class="field">
        <span class="label">Color (Solid / Breathe)</span>
        <div class="row wrap" style="gap:8px">
          <input
            class="color-pick"
            type="color"
            bind:value={rgbColor}
            oninput={() => {
              if (rgbMode !== 'solid' && rgbMode !== 'breathe') rgbMode = 'solid';
              previewRgbDebounced();
            }}
            onchange={() => pushRgb(true, false)}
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
        <span class="label">ESP32-S3 RGB Pin</span>
        <div class="pills">
          <button type="button" class="pill" class:on={rgbPin === 48} onclick={() => setRgbPin(48)}>GPIO 48 (Default)</button>
          <button type="button" class="pill" class:on={rgbPin === 38} onclick={() => setRgbPin(38)}>GPIO 38 (v1.1)</button>
        </div>
      </div>
    </div>

    {#if rgbMode === 'status'}
      <div class="legend small muted">
        <span><i class="dot" style="background:#00dc41"></i> Ready</span>
        <span><i class="dot" style="background:#00b4ff"></i> Printing</span>
        <span><i class="dot" style="background:#ff8c00"></i> USB Unplugged</span>
        <span><i class="dot" style="background:#a028ff"></i> AP Setup</span>
        <span><i class="dot" style="background:#ff2000"></i> Out of Paper / Error</span>
      </div>
    {/if}
  </section>

  <section class="card card-pad full">
    <div class="row wrap head">
      <h2 class="grow"><Terminal size={18} /> Live Logs</h2>
      <label class="row small muted" style="cursor:pointer">
        <input type="checkbox" bind:checked={autoLog} /> Auto-refresh
      </label>
      <button class="btn" onclick={loadLogs}><RefreshCw size={15} /> Refresh</button>
      <button class="btn ghost" onclick={clearLogs}><Trash2 size={15} /> Clear</button>
    </div>
    <pre class="logs" bind:this={logsEl}>{logs || '(No logs yet)'}</pre>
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
  .legend {
    display: flex;
    flex-wrap: wrap;
    gap: 14px;
    margin-top: 14px;
    padding-top: 10px;
    border-top: 1px solid var(--border);
  }
  .legend span {
    display: inline-flex;
    align-items: center;
    gap: 6px;
  }
  .dot {
    display: inline-block;
    width: 9px;
    height: 9px;
    border-radius: 999px;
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
  code {
    font-size: 0.85em;
    padding: 1px 5px;
    border-radius: 5px;
    background: var(--surface-3);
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
    .rgb-layout {
      grid-template-columns: 1fr;
    }
    .specs > div {
      grid-template-columns: 1fr;
      gap: 2px;
    }
  }
</style>
