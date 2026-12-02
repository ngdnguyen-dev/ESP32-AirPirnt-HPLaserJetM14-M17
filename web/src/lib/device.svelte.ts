// Live device state polled from GET /api/state on the ESP32-S3.

export interface Supply {
  name: string;
  color: string;
  level: number; // 0..100, < 0 unknown
}

export interface Job {
  id: number;
  name: string;
  user: string;
  state: 'pending' | 'held' | 'processing' | 'canceled' | 'aborted' | 'completed';
  reason: string;
  pages: number;
  bytes: number;
  time: number;
}

export interface PrinterState {
  name: string;
  model: string;
  connected: boolean;
  state: 'idle' | 'processing' | 'stopped';
  message: string;
  reasons: string[];
  supplies: Supply[];
  active: number;
  jobs: Job[];
}

export interface ExtraState {
  usb: {
    connected: boolean;
    has_ipp_usb: boolean;
    ipp_channels: number;
    vid_pid: string;
    manufacturer: string;
    product: string;
    serial: string;
    interfaces: string;
    ieee1284: string;
  };
  ipp: {
    probed: boolean;
    make_model: string;
    urf: string;
    pdl: string;
    uuid: string;
    state: number;
    state_reasons: string;
    toner_level: number;
    preferred_dpi: number;
    color: boolean;
  };
  proxy: {
    total_requests: number;
    print_requests: number;
    bytes_sent: number;
    errors: number;
  };
  net: {
    ap_mode: boolean;
    ssid: string;
    ip: string;
    rssi: number;
  };
  cfg: {
    wifi_ssid: string;
    printer_name: string;
    hostname: string;
  };
  rgb?: {
    mode: string;
    brightness: number;
    color: string;
    pin: number;
    status_colors?: {
      ready: string;
      print: string;
      nousb: string;
      ap: string;
      wifi: string;
      error: string;
    };
  };
  toner?: {
    page_count: number;
    calibrated: boolean;
    level: number;
    remaining: number;
    yield: number;
    base_page: number;
  };
  sys: {
    free_heap: number;
    min_free_heap?: number;
    psram_total?: number;
    psram_free?: number;
    uptime_s: number;
    reset_reason?: string;
    dry_run?: boolean;
    time_synced?: boolean;
    epoch?: number;
    fw_version?: string;
    build_date?: string;
    ota_max?: number;
    ota_part?: string;
    ota_repo?: string;
  };
}

export const device = $state({
  online: false,
  loaded: false,
  printer: null as PrinterState | null,
  extra: null as ExtraState | null,
});

type Listener = (prev: { printer: PrinterState | null }) => void;
const listeners: Listener[] = [];

export function onState(fn: Listener): () => void {
  listeners.push(fn);
  return () => listeners.splice(listeners.indexOf(fn), 1);
}

function apply(js: { printer?: PrinterState } & Partial<ExtraState>) {
  const prev = { printer: device.printer };
  device.printer = js.printer ?? null;
  if (js.usb && js.ipp && js.net && js.cfg && js.proxy && js.sys) {
    device.extra = {
      usb: js.usb,
      ipp: js.ipp,
      proxy: js.proxy,
      net: js.net,
      cfg: js.cfg,
      rgb: js.rgb,
      toner: js.toner,
      sys: js.sys,
    };
  }
  device.online = true;
  device.loaded = true;
  for (const fn of [...listeners]) fn(prev);
}

let timer: ReturnType<typeof setInterval> | undefined;

export async function refresh() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    if (r.ok) {
      apply(await r.json());
    } else {
      device.online = false;
    }
  } catch {
    device.online = false;
  }
}

export function connect() {
  clearInterval(timer);
  refresh();
  timer = setInterval(refresh, 2500);
}

document.addEventListener('visibilitychange', () => {
  if (document.visibilityState === 'visible') refresh();
});

export function inkSummary(p: PrinterState | null): string {
  if (!p || !p.supplies.length) return '';
  return p.supplies.map((s) => `${s.name} ${s.level >= 0 ? s.level + '%' : '?'}`).join(' · ');
}
