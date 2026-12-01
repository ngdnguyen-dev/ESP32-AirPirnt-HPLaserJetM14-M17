// Theme store (Auto / Light / Dark) with instant DOM & PWA theme-color sync.

export type ThemeMode = 'auto' | 'light' | 'dark';

function loadTheme(): ThemeMode {
  try {
    const saved = localStorage.getItem('ui.theme');
    if (saved === 'light' || saved === 'dark' || saved === 'auto') return saved;
  } catch {
    /* private mode */
  }
  return 'auto';
}

const mq = typeof window !== 'undefined' && window.matchMedia
  ? window.matchMedia('(prefers-color-scheme: dark)')
  : null;

export const theme = $state<{ mode: ThemeMode; systemDark: boolean }>({
  mode: loadTheme(),
  systemDark: mq ? mq.matches : false,
});

export function isDark(): boolean {
  return theme.mode === 'dark' || (theme.mode === 'auto' && theme.systemDark);
}

function applyTheme() {
  if (typeof document === 'undefined') return;
  const root = document.documentElement;
  if (theme.mode === 'auto') {
    delete root.dataset.theme;
  } else {
    root.dataset.theme = theme.mode;
  }
  const dark = isDark();
  const meta = document.getElementById('meta-theme-color') || document.querySelector('meta[name="theme-color"]');
  if (meta) meta.setAttribute('content', dark ? '#101216' : '#f3f4f7');
  const apple = document.querySelector('meta[name="apple-mobile-web-app-status-bar-style"]');
  if (apple) apple.setAttribute('content', dark ? 'black-translucent' : 'default');
}

export function setTheme(mode: ThemeMode) {
  theme.mode = mode;
  try {
    localStorage.setItem('ui.theme', mode);
  } catch {
    /* private mode */
  }
  applyTheme();
}

export function cycleTheme() {
  const next: ThemeMode = theme.mode === 'auto' ? 'light' : theme.mode === 'light' ? 'dark' : 'auto';
  setTheme(next);
}

if (mq) {
  mq.addEventListener('change', (ev) => {
    theme.systemDark = ev.matches;
    applyTheme();
  });
}

applyTheme();
