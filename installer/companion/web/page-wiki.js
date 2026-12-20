// ZGW wiki: the wiki pages of the player's own ZGW app (installer/companion/zgw_wiki.py copies them out of it).
// The tab stays out of the list until a copy exists; the Home page's card and this page pick the app.
// The pages run in a sandboxed frame without the window's origin, so their scripts cannot read the companion's token;
// a click may still move the window itself, for the pages' "Map" links to the Compendium tab.
'use strict';
const ZgwWiki = (() => {
  async function wait(get, id, line) {
    for (;;) {
      const j = await get('/api/jobs?id=' + id);
      if (j.state === 'running') {
        line.textContent = j.label + '…';
        await new Promise(r => setTimeout(r, 400));
        continue;
      }
      if (j.state === 'failed') throw new Error(j.error);
      return j.result;
    }
  }

  // Asks for the ZGW app, copies its wiki and returns the new status, or null when the player cancelled.
  async function add({ post, get }, line) {
    const path = await Companion.pickPath('zgwapp', 'the ZGW app (its .exe, or app.asar)');
    if (!path) return null;
    const r = await post('/api/zgwwiki/add', { path });
    return wait(get, r.job, line);
  }

  function describe(st) {
    return `ZGW ${st.version ? st.version + ' ' : ''}wiki: ${st.pages} pages, copied from your ZGW app on ${st.unpacked}`;
  }

  // The Home page's card: what the tab shows and the buttons that set it up.
  function card(c, st, redraw) {
    const { h, post } = c;
    const line = h('p', { class: 'dim' }, st.ready ? describe(st) + '.'
      : 'Pick your ZGW app (the portable or setup .exe) and its wiki opens here in a tab of its own. '
        + 'The pages are copied from your copy of the app into the companion data folder; nothing is downloaded.');
    const run = async () => {
      try {
        const res = await add(c, line);
        if (res) { Companion.setHidden('wiki', false); redraw(); }
        else line.textContent = 'Nothing picked.';
      } catch (e) { line.replaceChildren(h('span', { class: 'bad' }, e.message)); }
    };
    return h('div', { class: 'card' },
      h('h2', null, 'ZGW wiki'),
      line,
      h('div', { class: 'row' },
        h('button', { class: st.ready ? null : 'primary', onclick: run }, st.ready ? 'Copy again from another ZGW app' : 'Choose the ZGW app…'),
        st.ready ? h('a', { class: 'btn', href: '#/wiki' }, 'Open the wiki') : null,
        st.ready ? h('button', { onclick: async () => {
          await post('/api/zgwwiki/remove');
          Companion.setHidden('wiki', true);
          redraw();
        } }, 'Remove the copy') : null));
  }

  const redraw = () => window.dispatchEvent(new HashChangeEvent('hashchange'));   // app.js shows the page again

  // A page's link to another website arrives from the frame as a message (zgw_wiki.LINK_SCRIPT); the companion opens
  // it in the default browser. Only the tab's current frame is listened to, and the server checks the address.
  const shown = { frame: null, post: null };
  window.addEventListener('message', e => {
    const url = e.data && e.data.zgwWikiOpen;
    if (!shown.frame || e.source !== shown.frame.contentWindow || typeof url !== 'string') return;
    shown.post('/api/zgwwiki/open', { url }).catch(() => {});
  });
  return { add, card, describe, redraw, shown };
})();

Companion.page('wiki', {
  title: 'ZGW wiki', order: 4.5, hidden: true,
  async render(c) {
    const { get, h, post } = c;
    const st = await get('/api/zgwwiki');
    Companion.setHidden('wiki', !st.ready);
    if (!st.ready) {
      return h('div', null, h('h1', null, 'ZGW wiki'), ZgwWiki.card(c, st, ZgwWiki.redraw));
    }
    const frame = h('iframe', { class: 'wiki-frame', src: '/wiki/', title: 'ZGW wiki',
                                sandbox: 'allow-scripts allow-popups allow-popups-to-escape-sandbox allow-top-navigation-by-user-activation' });
    Object.assign(ZgwWiki.shown, { frame, post });
    return h('div', { class: 'wiki-page' },
      h('div', { class: 'wiki-bar row' },
        h('button', { class: 'small', onclick: () => { frame.src = '/wiki/'; } }, 'Wiki home'),
        h('span', { class: 'dim' }, ZgwWiki.describe(st)),
        h('a', { class: 'btn small', href: '#/home' }, 'Change')),
      frame);
  },
});

// The tab appears as soon as a copy exists, also when another window made it.
Companion.get('/api/zgwwiki').then(st => Companion.setHidden('wiki', !st.ready), () => {});
window.addEventListener('companion:zgwwiki', ev => Companion.setHidden('wiki', !ev.detail.ready));
