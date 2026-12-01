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
  notes: string;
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

export async function checkGithubRelease(opts: { silent?: boolean } = {}): Promise<ReleaseInfo | null> {
  if (otaCheck.checking) return otaCheck.release;
  const repo = device.extra?.sys.ota_repo || 'ngdnguyen-dev/ESP32-AirPirnt-HPLaserJetM14-M17';
  const curVer = device.extra?.sys.fw_version || '0.0.0';

  otaCheck.checking = true;
  if (!opts.silent) otaCheck.error = '';

  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 7000);
  try {
    const r = await fetch(`https://api.github.com/repos/${repo}/releases/latest`, {
      headers: { Accept: 'application/vnd.github+json' },
      cache: 'no-store',
      signal: ctrl.signal,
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
    const version = normalizeVer(tag);
    const rel: ReleaseInfo = {
      tag,
      version,
      name: String(js.name || tag),
      htmlUrl: String(js.html_url || `https://github.com/${repo}/releases/latest`),
      binUrl: String(bin.browser_download_url || ''),
      binName: String(bin.name || 'hp_airprint_s3.ino.bin'),
      binSize: Number(bin.size || 0),
      updatedAt: String(bin.updated_at || js.published_at || ''),
      notes: String(js.body || ''),
    };
    otaCheck.release = rel;
    otaCheck.hasUpdate = curVer !== '0.0.0' && compareSemver(version, curVer) > 0;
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
