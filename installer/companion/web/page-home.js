// Play: start the game, choose the profile it starts with (its saves and mod list), and what the companion found.
'use strict';
(() => {
  const played = s => s == null ? 'Not played yet' : s < 60 ? 'Under a minute played'
    : s < 3600 ? Math.floor(s / 60) + ' min played' : Math.floor(s / 3600) + ' h ' + Math.floor(s % 3600 / 60) + ' min played';
  const modText = m => !m.all ? 'No mods installed' : !m.on ? 'Mods off' : `${m.on} of ${m.all} mods on`;
  let timer = null;

  function facts(p) {
    return [p.play_seconds == null && p.last_played ? null : played(p.play_seconds), p.last_played && 'last started ' + new Date(p.last_played * 1000).toLocaleString(),
      modText(p.mods), p.saves ? null : 'no saves yet'].filter(Boolean).join(' · ');
  }

  async function playBox(c) {
    const { get, post, h } = c;
    const box = h('div', null);
    const note = h('p', { class: 'bad', role: 'alert', hidden: true });
    let shown = '', creating = false, renaming = null, busy = false;

    async function act(path, body) {
      if (busy) return;
      busy = true;
      note.hidden = true;
      const buttons = [...box.querySelectorAll('button:not(:disabled)')];
      buttons.forEach(b => { b.disabled = true; });
      try {
        await post(path, body);
        creating = false;
        renaming = null;
      } catch (e) {
        note.textContent = e.message;
        note.hidden = false;
        buttons.forEach(b => { b.disabled = false; });
        busy = false;
        return refresh();   // an open form stays as it was typed
      }
      busy = false;
      await refresh(true);
      Companion.refreshStatus();
    }

    function createForm() {
      const name = h('input', { type: 'text', maxlength: 40, required: true, placeholder: 'Name', 'aria-label': 'Profile name' });
      const saves = h('select', { 'aria-label': 'Saves' }, h('option', { value: 'new' }, 'Start a new game'),
        h('option', { value: 'copy' }, 'Copy the saves of the profile in use'));
      const mods = h('select', { 'aria-label': 'Mods' }, h('option', { value: 'same' }, 'Same mods as the profile in use'),
        h('option', { value: 'none' }, 'All mods off'));
      return h('form', { class: 'card', onsubmit: e => {
        e.preventDefault();
        act('/api/play/create', { name: name.value, saves: saves.value, mods: mods.value });
      } }, h('h2', null, 'New profile'),
      h('div', { class: 'row' }, name, saves, mods, h('button', { class: 'primary', type: 'submit' }, 'Create'),
        h('button', { type: 'button', onclick: () => { creating = false; refresh(true); } }, 'Cancel')));
    }

    function row(p, v) {
      if (renaming === p.id) {
        const name = h('input', { type: 'text', maxlength: 40, required: true, value: p.name, 'aria-label': 'Profile name' });
        return h('form', { class: 'card row', onsubmit: e => { e.preventDefault(); act('/api/play/rename', { id: p.id, name: name.value }); } },
          name, h('button', { class: 'primary', type: 'submit' }, 'Rename'),
          h('button', { type: 'button', onclick: () => { renaming = null; refresh(true); } }, 'Cancel'));
      }
      const busy = v.running || v.building, off = busy || v.override;
      return h('div', { class: 'card play-row' },
        h('div', { class: 'play-what' },
          h('div', null, h('b', null, p.name), ' ', p.current && h('span', { class: 'pill' }, 'In use')),
          h('div', { class: 'dim' }, p.exists ? facts(p) : 'Its folder is missing: ' + p.path)),
        p.current ? null : h('button', { disabled: off || !p.exists, onclick: () => act('/api/play/select', { id: p.id }) }, 'Use'),
        h('button', { disabled: busy, onclick: () => { renaming = p.id; refresh(true); } }, 'Rename'),
        p.main || p.current ? null : h('button', { disabled: busy, onclick: () => {
          if (window.confirm(`Remove ${p.name}? Its saves move to the profiles-removed folder of the install.`)) act('/api/play/remove', { id: p.id });
        } }, 'Remove'));
    }

    function draw(v) {
      const here = v.profiles.find(p => p.current);
      const busy = v.running || v.building;
      const start = h('button', { class: 'primary play-button', disabled: busy || !v.ready,
        onclick: () => act('/api/play/start', {}) }, v.building ? 'Rebuilding…' : v.running ? 'Running' : 'Play');
      box.replaceChildren(...[
        h('div', { class: 'card play-main' }, start,
          h('div', { class: 'play-what' }, h('div', { class: 'play-name' }, here ? here.name : 'Another save folder'),
            h('div', { class: 'dim' }, here ? facts(here) : v.folder))),
        note,
        !v.ready && h('p', { class: 'warn' }, 'The game is not built in this install yet. Run the setup first.'),
        !busy && v.exit_code ? h('p', { class: 'warn' }, `The game closed with an error (code ${v.exit_code}). `, h('a', { href: '#/report' }, 'Report a problem')) : null,
        v.override && h('p', { class: 'warn' }, 'TOTK_PROFILE_DIR is set in the environment, so the save folder cannot be changed here.'),
        !here && !v.override && h('p', { class: 'warn' }, 'totk.ini names a save folder that is not one of these profiles (profile_dir). Remove that line to use profiles.'),
        h('div', { class: 'row play-head' }, h('h2', null, 'Profiles'),
          h('button', { disabled: busy || v.override || !here || creating, onclick: () => { creating = true; refresh(true); } }, 'New profile')),
        h('p', { class: 'dim' }, 'Each profile has its own saves and mod list. Display, controls and other settings are shared. '
          + (v.building ? 'The setup is building the game for your mods; it starts by itself when that is done.' : v.running ? 'Close the game to change profiles.' : 'A new mod with code makes the game rebuild at its next start.')),
        creating && createForm(),
        ...v.profiles.map(p => row(p, v))].filter(Boolean));
      const field = box.querySelector('form input');
      if (field) field.focus();
    }

    // Redrawn only when something changed, so an open form keeps its text and the focus stays.
    async function refresh(force) {
      if (busy) return;
      const v = await get('/api/play');
      const key = JSON.stringify(v);
      if (!force && (key === shown || creating || renaming)) return;
      shown = key;
      draw(v);
    }
    await refresh(true);
    clearInterval(timer);
    timer = setInterval(() => {
      if (c.stale()) return clearInterval(timer);
      refresh().catch(() => {});   // the offline bar tells when the companion is gone
    }, 2000);
    return box;
  }

  Companion.page('home', {
    title: 'Play', order: 1,
    async render(c) {
      const { get, h } = c;
      const [info, wiki] = await Promise.all([get('/api/info'), get('/api/zgwwiki')]);
      return h('div', null,
        h('h1', null, 'Play'),
        info.install ? await playBox(c)
          : h('p', { class: 'warn' }, 'No game install was found. Start the companion from the game (F1) or from the install\'s shortcut.'),
        ZgwWiki.card(c, wiki, ZgwWiki.redraw),
        h('p', { class: 'dim' }, 'Companion data: ', h('span', { class: 'mono' }, info.state)));
    },
  });
})();
