'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const path = require('node:path');
const { execFileSync } = require('node:child_process');
const root = process.env.BRT_COMPONENTS || path.resolve(__dirname, '..');
const menu = require(path.join(root, 'native-menu/native-menu.cjs'));
const { createReadyRoomSession } = require(path.join(root, 'native-menu/ready-room.cjs'));
const { offlineRoom } = require(path.join(root, 'fixed-server/local-pve-host.cjs'));
const archive = process.env.BOUNDARY_RELEASE_084 || path.join(root, 'offline/server.zip');
const table = JSON.parse(execFileSync('tar', ['-xOf', archive,
  'BoundaryMetaServer-main/game/definitions/DT_GameModeDefinition.json'], { windowsHide:true }));
const lease = () => ({ v:1, autoPool:true, nextMatch:1, mode:'pve', offline:true, runId:'test',
  expiresAt:Date.now()+12000, controlIpc:{v:1,port:20501,nonce:'a'.repeat(64)} });

test('native artwork and selectable playlists require a valid pool lease', t => {
  const base = {PVP:[]};
  const native = menu.withPvePlaylists(base, table, () => undefined).PVE;
  assert.equal(native.length, 3);
  for (const card of native) assert.equal(card.PlotImage[0].zh, card.Name);
  const rows = menu.withPvePlaylists(base, table, lease).PVE;
  assert.equal(new Set(rows.map(r => r.Name)).size, rows.length);
  assert.equal(rows.length, menu.nextCards(table).length + 3);
  assert.ok(rows.some(r => r.Name === 'BRT_NEXT_Lab_NavalBoarding_Museum'));
  for (const row of rows) {
    assert.ok(row.PlotImage[0].zh && row.PlotImage[1].en);
    assert.equal(row.LargePlotImage[0].zh, 'PVEBG');
  }
  t.diagnostic(rows.length + ' cards including ' + (rows.length-3) + ' local choices');
  assert.equal(menu.withPvePlaylists(base,table,()=>({...lease(),expiresAt:0})).PVE.length,3);
});

test('every selectable pair resolves to the same offline map and game class', () => {
  for (const {id,pairs} of menu.nextCards(table)) for (const {mode,map} of pairs) {
    const difficulty = mode.startsWith('Rush_PVE_') ? mode.slice(9).toLowerCase() : mode;
    const host = offlineRoom([map,difficulty,'20502','http://127.0.0.1:8000'], false);
    const gameClass = host.args.find(v=>v.startsWith('-mode=')).slice(6);
    const receipt = {...lease(),difficulty,map,gameClass,port:20502};
    const selected = {input:id,mode,map,runId:receipt.runId};
    const result = menu.inspectRoom(receipt,()=>table,Date.now(),selected);
    assert.equal(result.plan?.map,map,id);
    assert.ok(host.args.includes('-pve'));
    assert.ok(host.args.includes('-MULTIHOME=127.0.0.1'));
    assert.equal(menu.inspectRoom({...receipt,gameClass:'wrong'},()=>table,Date.now(),selected).reason,'mode-class');
  }
});

test('shared co-op and PvP retain external binding and original map restrictions', () => {
  const values = (map, mode) => [map, mode, '20502', 'http://127.0.0.1:8000'];
  for (const mode of ['easy', 'Rush']) {
    const args = offlineRoom(values('Warehouse', mode)).args;
    assert.equal(args.some(arg => arg.startsWith('-MULTIHOME=')), false);
    assert.equal(args.includes('-pve'), mode === 'easy');
  }
  assert.throws(() => offlineRoom(values('Museum', 'NavalBoarding'), true));
  assert.throws(() => offlineRoom(values('MiniFarm', 'easy'), true));
});

test('Museum only queues for an authenticated local request; stale cards fail closed', () => {
  let room = lease();
  const session = createReadyRoomSession(()=>table,()=>room);
  const start = authenticated => session.start('test','test','BRT_NEXT_Lab_NavalBoarding_Museum','t',1,
    {authenticated,ids:['east'],published:[{RegionId:'east'}]});
  assert.equal(start(false).status,'unavailable');
  assert.equal(start(true).status,'queued');
  room = undefined;
  assert.equal(start(true).status,'unavailable');
});
