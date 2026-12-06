import { getVersion } from '@tauri-apps/api/app';
import { esc, icon, refreshIcons } from '../util.js';
import { t } from '../i18n.js';

export async function render(el) {
  let version = '';
  try {
    version = await getVersion();
  } catch {
    version = 'dev';
  }
  function draw() {
    el.innerHTML = `
    <div class="page">
      <div class="hero">
        <h1>${esc(t('about.title'))}</h1>
        <p class="dim">${esc(t('about.intro'))}</p>
      </div>
      <div class="card">
        <h2>${icon('info')}${esc(t('brand.name'))} ${esc(t('about.launcherWord'))}</h2>

        <dl class="kv">
          <dt>${esc(t('about.version'))}</dt><dd>${esc(version)}</dd>
          <dt>${esc(t('about.licence'))}</dt><dd>GPL-3.0-or-later</dd>
          <dt>${esc(t('about.builtWith'))}</dt><dd>Tauri 2, Lucide icons (ISC)</dd>
          <dt>${esc(t('about.credits'))}</dt><dd>${esc(t('about.creditsText'))}</dd>
        </dl>
      </div>
      <div class="banner warn">
        ${icon('triangle-alert')}
        <div>${esc(t('about.legal'))}</div>
      </div>
    </div>`;
    refreshIcons();
  }

  draw();
}
