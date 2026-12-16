'use strict';
// Leaflet zoom from which a kind of place is named on the map (0 shows all of Hyrule in about 750 pixels, 2 one
// 1000-unit cell in 250), or undefined for never. Towns, temples and the large areas name the overview; the smallest
// spots and the places that also have their own marker wait until the map is close.
function labelZoom(kind) {
  if (/^(City|Dungeon|SkyArchipelago|SpotBig)/.test(kind)) return 1;
  if (/^(Stable|District|SpotMiddle)/.test(kind)) return 2;
  if (/^SpotSmall/.test(kind)) return 3;
  if (/^(Shrine|Tower|CheckPoint|CaveEntrance|Shop)/.test(kind)) return 4;
}

// Place names drawn on one canvas above the map pictures and below the markers, each just under its place's dot. A
// name that would overlap one drawn before it is left out; places are drawn in order of importance, so the larger
// place keeps its name.
const PlaceNames = L.Layer.extend({
  initialize(places) { this.places = places; },
  onAdd(map) {
    this.canvas = L.DomUtil.create('canvas', 'atlas-names');
    map.getPane('names').appendChild(this.canvas);
    map.on('move resize viewreset zoomend', this.draw, this);
    map.on('zoomstart', this.hide, this);
    this.draw();
  },
  onRemove(map) {
    map.off('move resize viewreset zoomend', this.draw, this);
    map.off('zoomstart', this.hide, this);
    this.canvas.remove();
  },
  hide() { this.canvas.style.visibility = 'hidden'; },
  draw() {
    const map = this._map, size = map.getSize(), ratio = Math.min(devicePixelRatio || 1, 2), zoom = map.getZoom();
    L.DomUtil.setPosition(this.canvas, map.containerPointToLayerPoint([0, 0]));
    Object.assign(this.canvas, { width: size.x * ratio, height: size.y * ratio });
    Object.assign(this.canvas.style, { width: size.x + 'px', height: size.y + 'px', visibility: 'visible' });
    const ctx = this.canvas.getContext('2d');
    ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';
    ctx.lineJoin = 'round';
    const boxes = [];
    for (const p of this.places) {
      if (p.zoom > zoom) continue;
      const pt = map.latLngToContainerPoint([-p.z, p.x]);
      if (pt.x < -100 || pt.y < -20 || pt.x > size.x + 100 || pt.y > size.y + 20) continue;
      const major = p.zoom <= 1, px = major ? (zoom <= 1 ? 12.5 : 14) : 11.5;
      ctx.font = (major ? '700 ' : '500 ') + px + 'px system-ui, sans-serif';
      const half = ctx.measureText(p.name).width / 2 + 3, y = pt.y + 6 + px / 2;
      const box = [pt.x - half, y - px / 2 - 2, pt.x + half, y + px / 2 + 2];
      if (boxes.some(b => box[0] < b[2] && box[2] > b[0] && box[1] < b[3] && box[3] > b[1])) continue;
      boxes.push(box);
      ctx.lineWidth = 3.2;
      ctx.strokeStyle = 'rgba(0, 0, 0, 0.82)';
      ctx.strokeText(p.name, pt.x, y);
      ctx.fillStyle = major ? 'rgba(245, 224, 152, 0.95)' : 'rgba(232, 238, 234, 0.88)';
      ctx.fillText(p.name, pt.x, y);
    }
  },
});

Companion.page('map', {
  title: 'Compendium', order: 4,
  render({ get, post, h, withToken, stale }) {
    const status = h('span', { class: 'dim', role: 'status' });
    const main = h('div', { class: 'atlas' });
    const choose = h('button', { onclick: async () => {
      try {
        const { path } = await post('/api/pick', { kind: 'romfs' });
        if (path && !stale()) open({ folder: path });
      } catch (e) { status.textContent = e.message; }
    } }, 'Choose RomFS…');
    // Offered after a failed ZGW load: opens vanilla for this session and keeps the stored choice.
    const vanillaButton = h('button', { hidden: true, onclick: () => open({ source: 'vanilla', remember: false }) },
      'Open vanilla map');
    let seq = 0, dispose = () => {}, keepId = null;
    async function open(request) {
      const current = ++seq;
      status.textContent = request.zgw || request.source === 'zgw' ? 'Reading vanilla and ZGW map data…' : 'Reading vanilla map…';
      choose.disabled = true;
      vanillaButton.hidden = true;
      try {
        const data = await post('/api/map/open', request);
        const prefs = await get('/api/map/prefs').catch(() => ({ story: 'after' }));
        const marks = (await get('/api/map/marks').catch(() => ({ marks: {} }))).marks;
        if (stale() || current !== seq) return;   // a late answer for an older choice is dropped
        dispose();
        status.textContent = (data.source === 'ZGW' ? 'Vanilla + ZGW' : 'Vanilla') + ' · English pack ' + data.version +
          ' · ' + data.markers.length + ' places';
        dispose = show(data, prefs, marks);
      } catch (e) {
        if (current === seq) {
          // The working map stays; only the message changes.
          status.textContent = e.message;
          vanillaButton.hidden = !/ZGW/.test(e.message);
        }
      } finally { choose.disabled = false; }
    }
    function show(data, prefs, marks) {
      const args = new URLSearchParams(location.hash.split('?')[1] || '');
      const panel = h('div', { class: 'atlas-map', 'aria-label': 'World map' });
      const results = h('div', { class: 'atlas-results' });
      const detail = h('div', { class: 'atlas-detail' });
      const search = h('input', { type: 'search', placeholder: 'Search places', 'aria-label': 'Search places', oninput: filter });
      const kind = h('select', { 'aria-label': 'Category', onchange: filter },
        h('option', { value: '' }, 'All categories'),
        [...new Set(data.markers.map(m => m.kind))].sort().map(k => h('option', { value: k }, k.replace(/([a-z])([A-Z])/g, '$1 $2'))));
      const layer = h('select', { 'aria-label': 'Layer', onchange: switchLayer },
        Object.entries(data.layers).map(([v, name]) => h('option', { value: v }, name)));
      // Regions whose map art changes with a regional quest. The game picks per save; the player picks here.
      const source = h('select', { 'aria-label': 'Map data', onchange: async () => {
        const value = source.value;
        source.value = data.source === 'ZGW' ? 'zgw' : 'vanilla';   // the shown map stays until the new one loads
        keepId = selected ? selected.id : null;
        if (value === 'pick') {
          try {
            const { path } = await post('/api/pick', { kind: 'zgw' });
            if (path && !stale()) open({ zgw: path });
          } catch (e) { status.textContent = e.message; }
        } else open({ source: value });
      } }, h('option', { value: 'vanilla' }, 'Vanilla map data'),
        data.zgw_folder ? h('option', { value: 'zgw' }, 'Vanilla + ZGW') : null,
        h('option', { value: 'pick' }, 'Add ZGW from its romfs folder…'));
      source.value = data.source === 'ZGW' ? 'zgw' : 'vanilla';
      const story = h('select', { 'aria-label': 'Story state', hidden: !data.stories.length, onchange: () => {
        post('/api/map/prefs', { story: story.value }).catch(() => {});
        drawTiles();
      } }, h('option', { value: 'after' }, 'Map after the regional quests'),
        h('option', { value: 'before' }, 'Map before the regional quests'));
      story.value = prefs.story;
      const progress = h('select', { 'aria-label': 'Save or backup', onchange: () => { slot.replaceChildren(); loadFlags(); } }, h('option', { value: '' }, 'No save selected'));
      const slot = h('select', { 'aria-label': 'Save slot', hidden: true, onchange: () => { loadFlags(); } });
      const saveNote = h('small', { class: 'dim' });
      const liveNote = h('small', { class: 'dim' });
      const live = h('input', { type: 'checkbox', onchange: track });
      const keep = (key, box) => post('/api/map/prefs', { [key]: box.checked }).catch(() => {});
      const chestBox = h('input', { type: 'checkbox', checked: prefs.chests, onchange: () => { keep('chests', chestBox); loadChests(); } });
      const heroBox = h('input', { type: 'checkbox', checked: prefs.hero, onchange: () => { keep('hero', heroBox); loadHero(); } });
      const hideDone = h('input', { type: 'checkbox', checked: prefs.hide_done, onchange: () => { keep('hide_done', hideDone); filter(); } });
      const namesBox = h('input', { type: 'checkbox', checked: prefs.labels, onchange: () => { keep('labels', namesBox); drawNames(); } });
      const importNote = h('small', { class: 'dim', role: 'status' });
      // The old ZGW-based map's progress and preferences come in only from a file the player picks.
      const importButton = h('button', { onclick: async () => {
        try {
          const { path } = await post('/api/pick', { kind: 'mapstate' });
          if (!path || stale()) return;
          const r = await post('/api/map/legacy', { path });
          if (stale()) return;
          if (r.already) importNote.textContent = 'This file was already imported.';
          else importNote.textContent = 'Imported ' + r.marks + ' marks and ' + r.prefs + ' settings from the old map.' +
            (r.pending ? ' ' + r.pending + ' marks wait for places this map does not show yet.' : '');
          if (!r.already) open({ source: data.source === 'ZGW' ? 'zgw' : 'vanilla', remember: false });
        } catch (e) { importNote.textContent = e.message; }
      } }, 'Import old map progress…');
      const heroNote = h('small', { class: 'dim' });
      main.replaceChildren(panel, h('div', { class: 'atlas-sidebar' }, source, layer, story, search, kind, progress, slot, saveNote,
        h('label', null, chestBox, ' Treasure chests'), h('label', null, hideDone, ' Hide done places'),
        h('label', null, namesBox, ' Place names'),
        h('label', null, heroBox, ' Hero Path'), heroNote,
        h('label', null, live, ' Follow live position'), liveNote, importButton, importNote, detail, results));
      // Same world axes and origin as complete-map.js STOCK_CRS. At zoom 2 a 1000-unit cell is 250 CSS pixels; zoom 5
      // draws the game's sharpest map images (api_map.ZOOMS) at 2000 pixels a cell.
      const crs = L.Util.extend({}, L.CRS.Simple, { transformation: new L.Transformation(1/16, 375, -1/16, 312.5) });
      const bounds = [[-5000, -6000], [5000, 6000]];
      const map = L.map(panel, { crs, minZoom: 0, maxZoom: 6, maxBounds: bounds, preferCanvas: true }).setView([0, 0], 1);
      map.createPane('names').style.zIndex = 350;
      map.getPane('names').style.pointerEvents = 'none';
      // One name per place and layer, the most important kinds first.
      const named = new Map();
      for (const m of data.markers) {
        const zoom = labelZoom(m.kind), key = m.layer + '|' + m.name;
        if (zoom !== undefined && !(named.get(key)?.zoom <= zoom)) named.set(key, { name: m.name, x: m.x, z: m.z, layer: m.layer, zoom });
      }
      const placesByLayer = {};
      for (const p of [...named.values()].sort((a, b) => a.zoom - b.zoom)) (placesByLayer[p.layer] ||= []).push(p);
      let names;
      function drawNames() {
        if (names) names.remove();
        names = namesBox.checked ? new PlaceNames(placesByLayer[layer.value] || []).addTo(map) : null;
      }
      const observer = new ResizeObserver(() => map.invalidateSize());
      observer.observe(panel);
      const points = L.layerGroup().addTo(map);
      const trail = L.layerGroup().addTo(map);
      let tiles, selected, focus, player, liveTimer, generation = 0, flags = {}, chestList = null, heroPoints = null, heroSeq = 0;
      const all = () => chestBox.checked && chestList ? data.markers.concat(chestList) : data.markers;
      const at = p => [-p.z, p.x];
      // The player's own mark wins over the save. Opened chests are not read from the save yet, so without a mark
      // a chest never claims a state.
      const marked = m => Object.prototype.hasOwnProperty.call(marks, m.id);
      const done = m => marked(m) ? marks[m.id] : flags[m.id] === true;
      const visit = m => marked(m) ? (marks[m.id] ? 'Marked done' : 'Marked not done') :
        m.kind === 'Chest' ? 'Opened state unknown' :
        flags[m.id] === true ? 'Visited' : flags[m.id] === false ? 'Not visited' : 'Visit unknown';
      async function mark(m, value) {
        try {
          marks = (await post('/api/map/marks', { id: m.id, done: value })).marks;
        } catch (e) { detail.append(h('div', null, e.message)); return; }
        if (stale()) return;
        filter();
        if (m.layer === layer.value) select(m, false);
      }
      function select(m, center = true) {
        selected = m;
        if (center) map.setView(at(m), 3);
        if (focus) focus.remove();
        focus = L.circleMarker(at(m), { radius: 10, color: '#fff', weight: 3, interactive: false }).addTo(map);
        detail.replaceChildren(h('strong', null, m.name), h('div', null, m.kind, ' · ', visit(m)),
          m.source === 'ZGW' ? h('div', { class: 'dim' }, 'Added by ZGW') : '',
          h('div', { class: 'mono' }, [m.x, -m.z, m.y].map(Math.round).join(', ')),
          h('div', { class: 'row' }, h('button', { onclick: () => mark(m, true) }, 'Mark as done'),
            h('button', { onclick: () => mark(m, false) }, 'Mark as not done'),
            marked(m) ? h('button', { onclick: () => mark(m, null) }, 'Clear my mark') : null),
          h('a', { href: '#/map?id=' + encodeURIComponent(m.id) }, 'Link to this place'));
      }
      function filter() {
        const q = search.value.toLowerCase().trim();
        const matches = all().filter(m => m.layer === layer.value && (!kind.value || kind.value === m.kind) &&
          m.name.toLowerCase().includes(q) && !(hideDone.checked && done(m)));
        points.clearLayers();
        if (focus) focus.remove();
        // A selected place on the shown layer stays selected, even when the filter now hides it.
        const keep = selected && selected.layer === layer.value && all().includes(selected) ? selected : null;
        selected = null;
        detail.textContent = matches.length + ' places';
        results.replaceChildren(...matches.map(m => {
          L.circleMarker(at(m), { radius: 4, weight: 1.5, color: '#12201e', fillOpacity: 1,
            fillColor: done(m) ? '#8be9bb' : '#ffda82' }).bindTooltip(h('span', null, m.name))
            .on('click', () => select(m, false)).addTo(points);
          return h('button', { onclick: () => select(m) }, m.name,
            h('small', null, m.kind + ' · ' + Math.round(m.x) + ', ' + Math.round(-m.z)));
        }));
        if (keep) select(keep, false);
      }
      function drawTiles() {
        if (tiles) tiles.remove();
        const key = layer.value;
        tiles = L.tileLayer(withToken('/api/map/tile?v=' + data.fingerprint + '&story=' + story.value + '&cell=' + key + '/{z}/{x}/{y}'),
          { tileSize: 250, bounds, noWrap: true, minNativeZoom: 2, maxNativeZoom: 5, maxZoom: 6 }).addTo(map);
      }
      function switchLayer() { drawTiles(); drawNames(); filter(); drawHero(); }
      let chestsLoading = null;
      async function loadChests(then) {
        if (chestBox.checked && !chestList && chestsLoading) { await chestsLoading; if (stale()) return; }
        if (chestBox.checked && !chestList) {
          let finish;
          chestsLoading = new Promise(r => { finish = r; });
          try { await fetchChests(); } finally { chestsLoading = null; finish(); }
          if (stale() || !chestList) return;
        }
        filter();
        if (then) then();
      }
      async function fetchChests() {
        detail.textContent = 'Reading chests…';
        try {
          chestList = (await post('/api/map/chests', { v: data.fingerprint })).chests;
          if (!kind.querySelector('option[value="Chest"]')) kind.append(h('option', { value: 'Chest' }, 'Chest'));
          // Imported marks for chests resolve once the chests are known.
          marks = (await get('/api/map/marks').catch(() => ({ marks }))).marks;
        } catch (e) { if (!stale()) detail.textContent = e.message; }
      }
      function drawHero() {
        trail.clearLayers();
        if (!heroBox.checked || !heroPoints) return;
        // Break the line after every warp point (the game marks the last point before fast travel) and at every
        // change of layer; show only the selected layer's parts.
        let run = [], warped = false;
        const flush = () => { if (run.length > 1) L.polyline(run, { color: '#ff8a3d', weight: 2, opacity: 0.85, interactive: false }).addTo(trail); run = []; };
        for (const [x, z, lay, warp] of heroPoints) {
          if (lay !== layer.value || warped) flush();
          if (lay === layer.value) run.push(at({ x, z }));
          warped = !!warp;
        }
        flush();
        const last = heroPoints[heroPoints.length - 1];
        if (last && last[2] === layer.value)
          L.circleMarker(at({ x: last[0], z: last[1] }), { radius: 5, color: '#ff8a3d', fillOpacity: 1, interactive: false }).addTo(trail);
      }
      async function loadHero() {
        const request = ++heroSeq;
        heroPoints = null;
        drawHero();
        heroNote.textContent = '';
        const id = progress.value;
        if (!heroBox.checked) return;
        if (!id) { heroNote.textContent = 'Choose a save to show its Hero Path.'; return; }
        heroNote.textContent = 'Reading the Hero Path…';
        try {
          const r = await post('/api/map/hero', { slot: slot.value || null,
            user: id === 'current' ? progress.dataset.user : null, backup: id === 'current' ? null : id });
          if (request !== heroSeq || stale()) return;
          heroPoints = r.points;
          heroNote.textContent = heroPoints && heroPoints.length ? heroPoints.length + ' points. The dot is the newest.' : 'This slot has no Hero Path.';
          drawHero();
        } catch (e) { if (request === heroSeq) heroNote.textContent = e.message; }
      }
      async function loadFlags() {
        const request = ++generation;
        const keep = selected;
        const id = progress.value;
        slot.hidden = !id;
        flags = {};
        saveNote.textContent = id ? 'Reading progress…' : '';
        function update() { filter(); if (keep && keep.layer === layer.value) select(keep, false); }
        update();
        if (!id) { loadHero(); return; }
        try {
          const result = await post('/api/map/progress', { v: data.fingerprint, slot: slot.value || null,
            user: id === 'current' ? progress.dataset.user : null, backup: id === 'current' ? null : id });
          if (request !== generation || stale()) return;
          if (!slot.value) slot.replaceChildren(...result.slots.map(s => h('option', null, s)));
          loadHero();
          flags = result.flags;
          saveNote.textContent = 'Green marks visited or done places. Gold includes unknown visits.';
          const active = selected;
          filter();
          if (active) select(active, false);
        } catch (e) { if (request === generation) saveNote.textContent = e.message; }
      }
      get('/api/saves').then(({ profile: p }) => {
        if (!p || stale()) return;
        if (p.user) {
          progress.dataset.user = p.user;
          progress.append(h('option', { value: 'current' }, 'Current save'));
        }
        for (const b of p.backups) progress.append(h('option', { value: b.name }, b.label || b.name));
      }).catch(() => { saveNote.textContent = 'Saves unavailable.'; });
      const client = crypto.randomUUID().replaceAll('-', '');
      let liveSeq = 0;
      function stopLive() {
        ++liveSeq;
        clearTimeout(liveTimer);
        if (player) player.remove();
        player = null;
        liveNote.textContent = '';
        post('/api/map/live', { client, follow: false }).catch(() => {}); // expiry also covers a closed window
      }
      async function track() {
        if (!live.checked || stale()) { stopLive(); return; }
        const seq = ++liveSeq;
        let pos, error;
        try { pos = (await post('/api/map/live', { client, follow: true })).position; }
        catch (e) { error = e.message; }
        if (seq !== liveSeq || !live.checked || stale()) return;
        if (pos) {
          liveNote.textContent = '';
          const key = Object.keys(data.layers).find(k => data.layers[k].toLowerCase() === String(pos.layer).toLowerCase());
          if (key && key !== layer.value) { layer.value = key; switchLayer(); }
          if (player) player.setLatLng(at(pos));
          else player = L.circleMarker(at(pos), { color: '#fff', fillColor: '#168eff', fillOpacity: 1, radius: 8 }).addTo(map);
          map.panTo(at(pos), { animate: false });
        } else {
          if (player) player.remove();
          player = null;
          liveNote.textContent = error || 'Waiting for a position. Load a save to begin. Older builds need the in-game feed enabled.';
        }
        liveTimer = setTimeout(track, 500);
      }
      // Links of the old ZGW-based map: ?chest=<actor hash>, ?marker=<its ID>, ?layer=surface|sky|depths and a view
      // from x (north-south), y (east-west) and zoom z. Its marker IDs resolve as api_map.legacy_target says.
      let want = keepId || args.get('id') || '';
      const oldId = !want && (args.get('chest') ? 'zgw:' + args.get('chest').toLowerCase() : args.get('marker') || '');
      const oldLayer = { surface: 'G', sky: 'S', depths: 'U' }[args.get('layer')];
      if (oldLayer && data.layers[oldLayer]) layer.value = oldLayer;
      let oldChest = null;
      if (oldId) {
        const place = /^rom:loc:(\w+)$/.exec(oldId);
        const found = place ? data.markers.filter(m => m.location === place[1]) : [];
        const hash = /^zgw:([0-9a-f]{16})$/.exec(oldId);
        if (found.length === 1) want = found[0].id;
        else if (hash) oldChest = BigInt('0x' + hash[1]).toString();
        else want = oldId;
      }
      const kept = !!keepId;
      keepId = null;
      const linked = data.markers.find(m => m.id === want);
      if (linked) layer.value = linked.layer;
      switchLayer();
      if (!want && !oldChest && args.get('x') && args.get('y')) {
        const view = [Number(args.get('x')), Number(args.get('y'))], zoom = Number(args.get('z') || 2);
        if (view.every(Number.isFinite)) map.setView(view, Number.isFinite(zoom) ? zoom : 2);
      }
      if (linked) select(linked);
      else if (oldChest) {
        chestBox.checked = true;
        loadChests(() => {
          const chest = (chestList || []).filter(m => m.id.endsWith('/TBox/' + oldChest));
          if (chest.length !== 1) {
            detail.textContent = data.source === 'ZGW' ? 'This place is unavailable on this map.' :
              'This place comes from ZGW. Choose Vanilla + ZGW under map data to see it.';
            return;
          }
          layer.value = chest[0].layer; switchLayer(); select(chest[0]);
        });
      } else if (/^ZGW\//.test(want) && data.source !== 'ZGW') {
        // A saved link to mod-only content never loads ZGW by itself.
        detail.textContent = 'This place comes from ZGW. Choose Vanilla + ZGW under map data to see it.';
      } else if (/^(ZGW\/)?(MainField|MinusField)\/TBox\/\d+$/.test(want)) {
        chestBox.checked = true;
        loadChests(() => {
          const chest = (chestList || []).find(m => m.id === want);
          if (!chest) { detail.textContent = 'This place is unavailable on this map.'; return; }
          layer.value = chest.layer; switchLayer(); select(chest);
        });
      } else if (want) detail.textContent = kept ? 'The selected place is not on this map.' : 'This place is unavailable on this map.';
      if (chestBox.checked && !chestList && !chestsLoading) loadChests();
      if (heroBox.checked) loadHero();
      const remove = () => {
        if (live.checked) stopLive();
        live.checked = false;
        observer.disconnect();
        map.remove();
        window.removeEventListener('hashchange', remove);
      };
      window.addEventListener('hashchange', remove);
      return remove;
    }
    open({});
    return h('div', { class: 'atlas-page' }, h('div', { class: 'row' }, h('h1', null, 'Compendium'), status, vanillaButton, choose), main);
  }
});
