'use strict';
// The map's categories in the groups of the old ZGW map (tools/compendium-patcher, complete-map.js), each with an icon
// drawn for the companion: a badge in its group's colour with a white glyph on a 24-unit grid. No third-party icons.
// def: shown on a first start. Categories the open map has no places for stay out of the filter list.
const MapIcons = (() => {
  const glyphs = {
    chest: '<rect x="5" y="9" width="14" height="9" rx="1"/><path d="M5 12.5h14M12 11v3M6 9c0-2.2 2.4-3.5 6-3.5s6 1.3 6 3.5"/>',
    tower: '<path d="M10 19h4l-.7-9h-2.6zM8.5 10h7l-1.3-3h-4.4zM12 7V4.5M10 4.5h4"/>',
    shrine: '<path d="M12 4.5l6 7.5-6 7.5-6-7.5z"/><circle cx="12" cy="12" r="2" fill="#fff"/>',
    lightroot: '<path d="M12 19v-6M12 13c-3 0-5-2-5-5 3 0 5 2 5 5zM12 13c3 0 5-2 5-5-3 0-5 2-5 5zM8 19h8"/>',
    lab: '<path d="M10 4.5h4M11 4.5v5l-4 7.5a1.4 1.4 0 0 0 1.2 2h7.6a1.4 1.4 0 0 0 1.2-2l-4-7.5v-5M9 15h6"/>',
    dungeon: '<path d="M5 9.5l7-4.5 7 4.5M7 11v6M12 11v6M17 11v6M5 18.5h14"/>',
    gate: '<circle cx="12" cy="12" r="6"/><circle cx="12" cy="12" r="2.2" fill="#fff"/>',
    objective: '<path d="M12 5.5v8.5"/><circle cx="12" cy="17.8" r="1.3" fill="#fff"/>',
    star: '<path d="M12 5l2.1 4.3 4.7.7-3.4 3.3.8 4.7L12 15.8 7.8 18l.8-4.7L5.2 10l4.7-.7z"/>',
    flag: '<path d="M8 19V5M8 6h9l-2 3 2 3H8"/>',
    scroll: '<path d="M8 5.5h8v13H8zM10 9h4M10 12h4M10 15h3"/>',
    speech: '<path d="M5.5 6.5h13v8.5h-7l-3.5 3v-3H5.5z"/>',
    armor: '<path d="M9 5l-4 3 2 3 2-1v9h6v-9l2 1 2-3-4-3c-.5 1.5-1.5 2-3 2s-2.5-.5-3-2z"/>',
    sword: '<path d="M17.5 5.5L9.5 13.5M15 5.5h2.5V8M7.5 11.5l5 5M8 16l-2.5 2.5"/>',
    tear: '<path d="M12 4.5c3 4 5 7 5 9.7a5 5 0 0 1-10 0C7 11.5 9 8.5 12 4.5z"/>',
    tablet: '<rect x="7" y="5" width="10" height="14" rx="1"/><path d="M9.5 9h5M9.5 12h5M9.5 15h3"/>',
    orb: '<circle cx="12" cy="12" r="4.5"/><circle cx="12" cy="12" r="1.5" fill="#fff"/><path d="M12 4v2M12 18v2M4 12h2M18 12h2"/>',
    map: '<path d="M5 7.5l4.5-2 5 2 4.5-2v11l-4.5 2-5-2-4.5 2zM9.5 5.5v11M14.5 7.5v11"/>',
    blueprint: '<rect x="6" y="6" width="12" height="12"/><path d="M6 10.5h12M10.5 6v12M13 13.5h2.5v2.5"/>',
    hex: '<path d="M12 4.5l6.5 3.75v7.5L12 19.5l-6.5-3.75v-7.5z"/><path d="M12 8.5v7M9 10.25l6 3.5"/>',
    leaf: '<path d="M6.5 17.5c0-7 4-11.5 11.5-11.5 0 7-4.5 11.5-11.5 11.5zM6.5 17.5l6.5-6.5"/>',
    frog: '<path d="M6.5 15c0-3 2.5-5 5.5-5s5.5 2 5.5 5-2.5 3.5-5.5 3.5-5.5-.5-5.5-3.5z"/><circle cx="9.3" cy="8.6" r="1.7"/><circle cx="14.7" cy="8.6" r="1.7"/>',
    sign: '<rect x="5.5" y="5.5" width="13" height="7" rx="1"/><path d="M12 12.5v6.5M9 19h6M8 9h8"/>',
    crystal: '<path d="M12 4l4.5 5L12 20 7.5 9zM7.5 9h9M12 4v16"/>',
    house: '<path d="M5 12l7-6 7 6M7 11v7.5h10V11M10.8 18.5v-4h2.4v4"/>',
    horseshoe: '<path d="M8 18.5V11a4 4 0 0 1 8 0v7.5M6 18.5h4M14 18.5h4"/>',
    flower: '<circle cx="12" cy="12" r="2"/><path d="M12 10c-1.2-3 0-5.5 0-5.5s1.2 2.5 0 5.5M14 12c3-1.2 5.5 0 5.5 0s-2.5 1.2-5.5 0M12 14c1.2 3 0 5.5 0 5.5s-1.2-2.5 0-5.5M10 12c-3 1.2-5.5 0-5.5 0s2.5-1.2 5.5 0"/>',
    chasm: '<ellipse cx="12" cy="12" rx="6.8" ry="4.3"/><ellipse cx="12" cy="12.6" rx="3.3" ry="1.8" fill="#fff"/>',
    cave: '<path d="M4.5 18.5c1-6.5 4-10.5 7.5-10.5s6.5 4 7.5 10.5M9 18.5c0-3 1.3-5.3 3-5.3s3 2.3 3 5.3"/>',
    well: '<ellipse cx="12" cy="9" rx="5" ry="2"/><path d="M7 9v7c0 1.1 2.2 2 5 2s5-.9 5-2V9M12 9V5"/>',
    gear: '<circle cx="12" cy="12" r="3"/><path d="M12 5v2.2M12 16.8V19M5 12h2.2M16.8 12H19M7 7l1.6 1.6M15.4 15.4 17 17M7 17l1.6-1.6M15.4 8.6 17 7"/>',
    statue: '<circle cx="12" cy="7" r="2"/><path d="M10 10h4l1 6H9zM7.5 19h9M9 16v3M15 16v3"/>',
    blossom: '<circle cx="9" cy="10.5" r="2.5"/><circle cx="15" cy="10.5" r="2.5"/><circle cx="12" cy="7" r="2.5"/><path d="M12 13v6.5"/>',
    up: '<path d="M12 18.5V6M7 11l5-5 5 5M8 19h8"/>',
    dice: '<rect x="6" y="6" width="12" height="12" rx="2"/><circle cx="9.5" cy="9.5" r="1" fill="#fff"/><circle cx="14.5" cy="14.5" r="1" fill="#fff"/><circle cx="12" cy="12" r="1" fill="#fff"/>',
    pin: '<path d="M12 19.5s-5-5-5-9a5 5 0 0 1 10 0c0 4-5 9-5 9z"/><circle cx="12" cy="10.5" r="1.8"/>',
    bag: '<path d="M7 9.5h10l-1 9H8zM10 9.5V7.5a2 2 0 0 1 4 0v2"/>',
    bed: '<path d="M5 17.5V8M5 13.5h14v4M19 17.5v-4M8 13.5v-2.2h4v2.2"/>',
    balloon: '<circle cx="12" cy="9" r="4.2"/><path d="M12 13.2l-1 1.8h2zM12 15v4.5"/>',
    coin: '<circle cx="12" cy="12" r="5.8"/><path d="M12 8.5v7M10 10.3h3.2a1 1 0 0 1 0 2.1h-2.4a1 1 0 0 0 0 2.1H14"/>',
    statueShop: '<path d="M8 18.5h8l-1-7.5H9zM10 11V8.5a2 2 0 0 1 4 0V11M12 14v2"/>',
    pot: '<path d="M6 11.5h12v2.5a6 4.5 0 0 1-12 0zM9.5 8.5c0-1 1-1.2 1-2.5M14 8.5c0-1 1-1.2 1-2.5M5 11.5h14"/>',
    eye: '<path d="M4.5 12s3-5 7.5-5 7.5 5 7.5 5-3 5-7.5 5-7.5-5-7.5-5z"/><circle cx="12" cy="12" r="2" fill="#fff"/>',
    rocks: '<path d="M5.5 17.5l2.2-6.2 4.3-3.3 4.3 3.3 2.2 6.2zM10 13h.01M14 13h.01"/>',
    frox: '<path d="M6 15.5c0-4 3-7.5 6-7.5s6 3.5 6 7.5M8 15.5l1 3M12 15.5v3M16 15.5l-1 3M10.5 11.5h.01M13.5 11.5h.01"/>',
    cube: '<path d="M12 4.5l6.5 3.75v7.5L12 19.5l-6.5-3.75v-7.5zM5.5 8.25 12 12l6.5-3.75M12 12v7.5"/>',
    heads: '<path d="M12 19v-6.5M12 12.5l-5-5M12 12.5l5-5M12 12.5V5"/><circle cx="6.5" cy="7" r="1.3" fill="#fff"/><circle cx="17.5" cy="7" r="1.3" fill="#fff"/><circle cx="12" cy="4.8" r="1.3" fill="#fff"/>',
    fin: '<path d="M4 16.5c4 0 6-8.5 9-8.5 2 0 3.5 4 7 8.5zM4 18.5h16"/>',
    horns: '<path d="M7 5.5c0 3 2 5.5 5 5.5s5-2.5 5-5.5M9 11l-1 7.5h8L15 11"/>',
    hand: '<path d="M8 18.5v-6M10 18.5V7M12 18.5V6M14 18.5V7M16 18.5v-5"/>',
    lock: '<rect x="6.5" y="11" width="11" height="8" rx="1.5"/><path d="M9 11V8.5a3 3 0 0 1 6 0V11M12 14.2v1.8"/>',
    skull: '<path d="M7 11a5 5 0 0 1 10 0v3l-1.5 1v3h-7v-3L7 14z"/><circle cx="10" cy="12" r="1.2" fill="#fff"/><circle cx="14" cy="12" r="1.2" fill="#fff"/>',
  };
  const colors = { zgw: '#c9971c', travel: '#16907e', quests: '#d0762a', collectibles: '#2f78b8',
    explore: '#3f8a3a', shops: '#7d52b5', enemies: '#b43b33' };
  const groups = [
    ['zgw', 'Zelda Gone Wild', [['ZGW Custom Chest', 'chest', true]]],
    ['travel', 'Travel Gates', [['Skyview Tower', 'tower', true], ['Shrine of Light', 'shrine', true],
      ['Lightroot', 'lightroot', true], ['Tech Lab', 'lab', true], ['Dungeon', 'dungeon', true], ['Other Travel Gate', 'gate', true]]],
    ['quests', 'Quests', [['Quest Objective', 'objective', true], ['Main Quest', 'star', false],
      ['Side Adventure', 'flag', false], ['Shrine Quest', 'scroll', false], ['Side Quest', 'speech', false]]],
    ['collectibles', 'Collectibles & Treasure', [['Armor', 'armor', true], ['Unique Weapon', 'sword', true],
      ["Dragon's Tear", 'tear', true], ['Stone Tablet', 'tablet', true], ["Sage's Will", 'orb', true], ['Old Map', 'map', true],
      ['Yiga Schematic', 'blueprint', false], ['Schema Stone', 'hex', false], ['Korok Seed', 'leaf', false],
      ['Bubbulfrog', 'frog', false], ['Hudson Sign', 'sign', false], ['Treasure Chest', 'chest', false],
      ['Zonaite Deposit', 'crystal', false]]],
    ['explore', 'Exploration & Landmarks', [['Village', 'house', true], ['Stable', 'horseshoe', true],
      ['Great Fairy', 'flower', true], ['Chasm', 'chasm', false], ['Cave', 'cave', false], ['Well', 'well', false],
      ['Device Dispenser', 'gear', false], ['Goddess Statue', 'statue', false], ['Cherry Tree', 'blossom', false],
      ['Zonai Elevator', 'up', false], ['Minigame', 'dice', false], ['Temple Lock', 'lock', false],
      ['Discovered Location', 'pin', false]]],
    ['shops', 'Shops & Services', [['Armor Shop', 'armor', true], ['Bargainer Statue', 'statueShop', true],
      ['General Store', 'bag', false], ['Inn', 'bed', false], ['Koltin Balloon', 'balloon', false],
      ['Other Shops', 'coin', false], ['Cooking Pot', 'pot', false]]],
    ['enemies', 'Monsters & Bosses', [['Hinox', 'eye', false], ['Stone Talus', 'rocks', false], ['Frox', 'frox', false],
      ['Flux Construct', 'cube', false], ['Gleeok', 'heads', false], ['Molduga', 'fin', false], ['Lynel', 'horns', false],
      ['Gloom Spawn', 'hand', false], ['Dungeon Boss', 'skull', false]]],
  ];

  // Chests and shops sit on a rounded square, everything else on a circle; ZGW's chests carry a small star.
  function svg(color, glyph, square, star) {
    const badge = square ? `<rect x="1.5" y="1.5" width="21" height="21" rx="5" fill="${color}" stroke="#0b1210" stroke-width="1.5"/>`
      : `<circle cx="12" cy="12" r="10.6" fill="${color}" stroke="#0b1210" stroke-width="1.5"/>`;
    const mark = star ? '<path d="M19 1.2l1.2 2.4 2.6.4-1.9 1.8.5 2.6L19 7.2l-2.4 1.2.5-2.6-1.9-1.8 2.6-.4z" fill="#fff4c2" stroke="#0b1210" stroke-width=".8"/>' : '';
    return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="48" height="48">${badge}` +
      `<g fill="none" stroke="#fff" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">${glyphs[glyph]}</g>${mark}</svg>`;
  }

  const meta = new Map();
  const list = groups.map(([id, label, items]) => ({
    id, label, items: items.map(([cat, glyph, def]) => {
      const square = id === 'shops' || glyph === 'chest';
      const it = { cat, def, group: id, color: colors[id],
        url: 'data:image/svg+xml,' + encodeURIComponent(svg(colors[id], glyph, square, cat === 'ZGW Custom Chest')) };
      meta.set(cat, it);
      return it;
    }),
  }));
  const fallback = { cat: '', def: false, color: '#557', url: 'data:image/svg+xml,' + encodeURIComponent(svg('#5b6b78', 'pin')) };
  return { groups: list, meta: cat => meta.get(cat) || fallback, defaults: list.flatMap(g => g.items.filter(i => i.def).map(i => i.cat)) };
})();
