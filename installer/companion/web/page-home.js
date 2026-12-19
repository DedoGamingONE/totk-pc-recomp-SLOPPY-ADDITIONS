// Home: what the companion found (install, profile) and where each tool is.
'use strict';
Companion.page('home', {
  title: 'Home', order: 1,
  async render(c) {
    const { get, h } = c;
    const [info, wiki] = await Promise.all([get('/api/info'), get('/api/zgwwiki')]);
    return h('div', null,
      h('h1', null, 'TotK Companion'),
      h('p', { class: 'dim' }, 'Tools that run beside the game: they work with the game closed, and the window can stay on a second monitor while you play.'),
      h('div', { class: 'card grid2' },
        h('span', { class: 'dim' }, 'Install'), h('span', { class: 'mono' }, info.install || 'none found'),
        h('span', { class: 'dim' }, 'Companion data'), h('span', { class: 'mono' }, info.state)),
      info.install ? null : h('p', { class: 'warn' }, 'No game install was found. Start the companion from the game (F1) or from the install\'s shortcut.'),
      ZgwWiki.card(c, wiki, ZgwWiki.redraw));
  },
});
