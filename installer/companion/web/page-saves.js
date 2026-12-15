// Saves: the profile in use, whether the game holds it, the slots of the committed save and the backup store.
// Later the save manager adds its actions to this page (Companion.savesActions).
'use strict';
(() => {
  const fmtTime = s => s ? new Date(s * 1000).toLocaleString() : '';
  const fmtSize = n => n == null ? '' : n > 1048576 ? (n / 1048576).toFixed(1) + ' MB' : Math.round(n / 1024) + ' KB';
  const reasonText = { commit: 'Saved in game', boot: 'Game start', manual: 'Your snapshot', 'pre-edit': 'Before an edit',
                       'pre-import': 'Before an import', 'pre-restore': 'Before a restore', 'pre-update': 'Before an update' };

  function chooser({ h, post }, cands, note) {
    const box = h('div', { class: 'card' }, h('h2', null, 'Which saves?'), h('p', { class: 'dim' }, note));
    for (const c of cands) {
      box.append(h('div', { class: 'row' },
        h('button', { onclick: async () => { await post('/api/saves/choose', { profile: c.path }); Companion.refreshStatus(); location.reload(); } }, 'Use this'),
        h('span', { class: 'mono' }, c.path),
        h('span', { class: 'dim' }, c.users.length ? `${c.users.length} user(s) with saves` : 'no saves')));
    }
    return box;
  }

  function rupeeCell({ h, post }, profile, slot) {
    const cell = h('td', null);
    const value = slot.rupees == null ? '—' : String(slot.rupees);
    if (!profile.consistent || profile.in_use !== false || !slot.edit_digest) {
      cell.append(h('span', { title: slot.read_only || 'Read-only' }, value));
      return cell;
    }
    function reset(text) {
      cell.replaceChildren(h('button', { title: 'Edit rupees in ' + slot.slot, onclick: edit }, text + ' · Edit'));
    }
    function edit() {
      const field = h('input', { type: 'number', min: 0, max: 999999, step: 1, required: true,
        value, 'aria-label': 'Rupees for ' + slot.slot });
      const note = h('p', { class: 'dim', role: 'status' }, 'A complete backup is verified before saving.');
      const submit = h('button', { type: 'submit', class: 'primary' }, 'Back up and save');
      const cancel = h('button', { type: 'button', onclick: () => reset(value) }, 'Cancel');
      const form = h('form', { onsubmit: async e => {
        e.preventDefault();
        const amount = field.valueAsNumber;
        if (amount === slot.rupees) { reset(value); return; }
        submit.disabled = cancel.disabled = field.disabled = true;
        try {
          await post('/api/saves/rupees', { profile: profile.path, user: profile.user, slot: slot.slot,
            digest: slot.edit_digest, amount });
          location.reload();
        } catch (err) {
          note.className = 'bad';
          note.textContent = err.message;
          cancel.disabled = false;
        }
      } }, h('b', null, slot.slot + ' · Rupees'), note, h('div', { class: 'row' }, field, submit, cancel));
      cell.replaceChildren(form);
      field.select();
    }
    reset(value);
    return cell;
  }

  Companion.page('saves', {
    title: 'Saves', order: 2,
    async render(ctx) {
      const { get, h } = ctx;
      const user = new URLSearchParams(location.hash.split('?')[1] || '').get('user');
      const r = await get('/api/saves' + (user ? '?user=' + encodeURIComponent(user) : ''));
      const out = h('div', null, h('h1', null, 'Saves'));
      if (!r.profile) {
        out.append(r.candidates.length
          ? chooser(ctx, r.candidates, 'More than one install on this PC has saves, and the companion was not started from one of them. Pick the one you play.')
          : h('p', { class: 'warn' }, 'No save profile found. Start the companion from the game (F1) or from the Start menu entry the setup made.'));
        return out;
      }
      const p = r.profile;
      const lock = p.in_use === true ? h('span', { class: 'pill warn' }, 'The game is running: read-only')
        : p.in_use === false ? h('span', { class: 'pill ok' }, 'The game is closed')
        : h('span', { class: 'pill bad' }, 'Cannot check the profile lock');
      out.append(h('div', { class: 'card grid2' },
        h('span', { class: 'dim' }, 'Profile'), h('span', { class: 'mono' }, p.path),
        h('span', { class: 'dim' }, 'Status'), h('span', null, lock),
        h('span', { class: 'dim' }, 'User'), p.users.length > 1
          ? h('select', { onchange: e => { location.hash = '#/saves?user=' + e.target.value; } },
              p.users.map(u => h('option', { value: u, selected: u === p.user }, u + (u === p.active_user ? ' (plays now)' : ''))))
          : h('span', { class: 'mono' }, p.user || 'none')));
      if (p.user) {
        out.append(h('h2', null, 'Slots'));
        if (!p.consistent) out.append(h('p', { class: 'warn' }, 'The save could not be read in one piece right now (' + p.error + '). Try again in a moment.'));
        const rows = p.slots.map(s => h('tr', null,
          h('td', null, s.slot), h('td', null, fmtTime(s.modified)),
          h('td', null, s.error ? h('span', { class: 'bad' }, s.error) : s.known ? s.layout : h('span', { class: 'warn' }, 'unknown layout ' + s.version + ' (read-only)')),
          rupeeCell(ctx, p, s), h('td', null, s.hearts != null ? (s.hearts / 4) : ''), h('td', null, fmtSize(s.size))));
        out.append(h('table', null, h('tr', null, ['Slot', 'Saved', 'Layout', 'Rupees', 'Hearts', 'Size'].map(t => h('th', null, t))), rows));
        if (Companion.savesActions) out.append(Companion.savesActions.slots(ctx, p));
      }
      out.append(h('h2', null, `Backups (${p.backups.length})`));
      out.append(h('p', { class: 'dim' }, 'The game keeps a copy of your save before every in-game save and at each start when the save changed. Your own snapshots are never removed automatically.'));
      out.append(h('table', null, h('tr', null, ['When', 'Kind', 'Name', 'Game', 'Size', ''].map(t => h('th', null, t))),
        p.backups.map(b => h('tr', null,
          h('td', null, b.created ? new Date(b.created).toLocaleString() : b.name),
          h('td', null, reasonText[b.reason] || b.reason), h('td', null, b.label || ''),
          h('td', null, b.game_version || ''), h('td', null, fmtSize(b.size)),
          h('td', null, Companion.savesActions ? Companion.savesActions.backup(ctx, p, b) : '')))));
      return out;
    },
  });
})();
