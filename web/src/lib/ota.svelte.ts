import { device } from './device.svelte';

export interface ReleaseInfo {
  tag: string;
  version: string;
  name: string;
  htmlUrl: string;
  binUrl: string;
  binName: string;
  binSize: number;
  updatedAt: string;
  notes: string[];
}

export const otaCheck = $state({
  checking: false,
  checked: false,
  error: '',
  release: null as ReleaseInfo | null,
  hasUpdate: false,
});

let autoChecked = false;

export function normalizeVer(v: string): string {
  return (v || '').trim().replace(/^v/i, '');
}

export function compareSemver(a: string, b: string): number {
  const pa = normalizeVer(a).split('.').map((n) => parseInt(n, 10) || 0);
  const pb = normalizeVer(b).split('.').map((n) => parseInt(n, 10) || 0);
  const len = Math.max(pa.length, pb.length, 3);
  for (let i = 0; i < len; i++) {
    const va = pa[i] ?? 0;
    const vb = pb[i] ?? 0;
    if (va !== vb) return va > vb ? 1 : -1;
  }
  return 0;
}

function parseMarkdownChanges(body: string): string[] {
  const idx = body.lastIndexOf('### ');
  const sub = idx >= 0 ? body.slice(idx) : body;
  return sub
    .split('\n')
    .map((l) => l.trim())
    .filter((l) => l.startsWith('- '))
    .map((l) => l.slice(2).replace(/`/g, ''))
    .slice(0, 6);
}

async function checkViaEsp32(signal: AbortSignal): Promise<ReleaseInfo | null> {
  const r = await fetch('/api/ota/check', { cache: 'no-store', signal });
  if (!r.ok) return null;
  const js = await r.json();
  if (!js.ok || !js.tag || !js.bin_url) return null;
  const tag = String(js.tag);
  return {
    tag,
    version: normalizeVer(String(js.version || tag)),
    name: tag,
    htmlUrl: String(js.html_url || ''),
    binUrl: String(js.bin_url),
    binName: String(js.bin_name || 'hp_airprint_s3.ino.bin'),
    binSize: Number(js.bin_size || 0),
    updatedAt: String(js.built_at || ''),
    notes: Array.isArray(js.notes) ? js.notes.map(String).slice(0, 6) : [],
  };
}

async function checkViaGithubApi(repo: string, signal: AbortSignal): Promise<ReleaseInfo> {
  const r = await fetch(`https://api.github.com/repos/${repo}/releases/latest`, {
    headers: { Accept: 'application/vnd.github+json' },
    cache: 'no-store',
    signal,
  });
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  const js = await r.json();
  const assets: Array<{ name: string; browser_download_url: string; size: number; updated_at?: string }> =
    Array.isArray(js.assets) ? js.assets : [];
  const bin =
    assets.find((a) => a.name === 'hp_airprint_s3.ino.bin') ||
    assets.find((a) => a.name.endsWith('.bin') && !/(merged|bootloader|partition)/i.test(a.name));
  if (!bin) throw new Error('No OTA .bin asset in latest release');

  const tag = String(js.tag_name || '');
  return {
    tag,
    version: normalizeVer(tag),
    name: String(js.name || tag),
    htmlUrl: String(js.html_url || `https://github.com/${repo}/releases/latest`),
    binUrl: String(bin.browser_download_url || ''),
    binName: String(bin.name || 'hp_airprint_s3.ino.bin'),
    binSize: Number(bin.size || 0),
    updatedAt: String(bin.updated_at || js.published_at || ''),
    notes: parseMarkdownChanges(String(js.body || '')),
  };
}

export async function checkGithubRelease(opts: { silent?: boolean } = {}): Promise<ReleaseInfo | null> {
  if (otaCheck.checking) return otaCheck.release;
  const repo = device.extra?.sys.ota_repo || 'ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17';
  const curVer = device.extra?.sys.fw_version || '0.0.0';

  otaCheck.checking = true;
  if (!opts.silent) otaCheck.error = '';

  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 14000);
  try {
    // 1) Primary: ESP32 /api/ota/check (uses /releases/latest redirect + release.json -> ZERO API rate limit!)
    let rel: ReleaseInfo | null = null;
    if (!device.extra?.net.ap_mode) {
      try {
        rel = await checkViaEsp32(ctrl.signal);
      } catch {
        rel = null;
      }
    }
    // 2) Fallback: direct browser check via api.github.com (e.g. when ESP32 is on offline LAN)
    if (!rel) {
      rel = await checkViaGithubApi(repo, ctrl.signal);
    }

    otaCheck.release = rel;
    otaCheck.hasUpdate = curVer !== '0.0.0' && compareSemver(rel.version, curVer) > 0;
    otaCheck.checked = true;
    otaCheck.error = '';
    return rel;
  } catch (e) {
    if (!opts.silent) {
      otaCheck.error = (e as Error).name === 'AbortError' ? 'Timeout' : (e as Error).message;
    }
    return null;
  } finally {
    clearTimeout(timer);
    otaCheck.checking = false;
  }
}

export function maybeAutoCheckRelease() {
  if (autoChecked) return;
  const ex = device.extra;
  if (!ex || ex.net.ap_mode || !ex.sys.fw_version) return;
  autoChecked = true;
  void checkGithubRelease({ silent: true });
}
