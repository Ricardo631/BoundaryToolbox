'use strict';
const { test } = require('node:test');
const assert = require('node:assert/strict');
const { roomJournal } = require('./local-pve-host.cjs');

test('aggregate known movement events and flush only once on match end', () => {
  const lines = [];
  const record = roomJournal(line => lines.push(line));
  for (let i = 0; i < 5000; i++) record('[BRT-MOVE] event=run_press');
  record('[BRT-MOVE] event=hook_locked');
  record('[BRT-MOVE] event=unrecognized');
  record('[BRT-MOVE] event=hook_locked extra');
  assert.deepEqual(lines, []);
  record('[SERVER_LIFECYCLE] match_end_detected reason=ignored');
  record.flush();
  assert.deepEqual(lines, [
    '[BRT-MOVE] run_press=5000 hook_locked=1',
    '[SERVER_LIFECYCLE] match_end_detected'
  ]);
  record('[BRT-MOVE] event=route_retry');
  record('[SERVER] Map loaded: MiniFarm');
  record('[BRT-MOVE] event=run_speed');
  record.flush();
  assert.deepEqual(lines.slice(2), [
    '[BRT-MOVE] route_retry=1', '[SERVER] Map loaded: MiniFarm', '[BRT-MOVE] run_speed=1'
  ]);
});

test('reject malformed dash samples and reset the per-round limit', () => {
  const lines = [];
  const record = roomJournal(line => lines.push(line));
  const sample = '[BRT-DASH] stage=2 ms=500 travel=700';
  for (const data of [sample + ' extra', sample.replace('=2', '=3'), sample.replace('500', '10000')])
    record(data);
  assert.deepEqual(lines, []);
  for (let i = 0; i < 120; i++) record(sample);
  assert.deepEqual(lines, Array(96).fill(sample));
  record('[SERVER_LIFECYCLE] match_end_detected');
  record(sample);
  assert.equal(lines.length, 98);
  assert.equal(lines.at(-1), sample);
});

const dustyMap = '[SERVER] Map loaded: Dusty';
const dustySample = '[BRT-DUSTY] server generated seed=-2147483648 nodes=36581 count=0 collision=0 layout=4294967295';

test('log Dusty diagnostics only for the matching configured and loaded map', () => {
  for (const map of [undefined, 'MiniFarm', 'Dusty']) {
    const lines = [];
    const record = roomJournal(line => lines.push(line), map);
    record(dustySample);
    record(dustyMap);
    const receipts = ['existing', 'generated', 'pending', 'failed'].map(action =>
      dustySample.replace('generated', action));
    receipts.forEach(record);
    record('[SERVER_LIFECYCLE] match_end_detected reason=done');
    record(dustySample);
    record(dustyMap);
    record('[SERVER] Map loaded: MiniFarm');
    record(dustySample);
    assert.deepEqual(lines, [dustyMap, ...(map === 'Dusty' ? receipts : []),
      '[SERVER_LIFECYCLE] match_end_detected', dustyMap, '[SERVER] Map loaded: MiniFarm']);
  }
});

test('reject non-server, malformed and oversized Dusty receipts; bound logs per map load', () => {
  const lines = [];
  const record = roomJournal(line => lines.push(line), 'Dusty');
  record(dustyMap);
  for (const suffix of ['\r', '\n', '\u2028', '\u2029', '\n[SERVER_LIFECYCLE] match_started',
    ' player=123', ' '.repeat(200)]) record(dustySample + suffix);
  for (const [from, to] of [['server', 'client'], ['generated', 'unknown'], ['-2147483648', '-2147483649'],
    ['-2147483648', '2147483648'], ['nodes=36581', 'nodes=-1'], ['36581', '2147483648'],
    ['count=0', 'count=1.5'], ['collision=0', 'collision=-1'], ['4294967295', '4294967296'],
    ['4294967295', '0'.repeat(11)], ['count=0 ', '']]) record(dustySample.replace(from, to));
  assert.deepEqual(lines, [dustyMap]);
  for (let i = 0; i < 5000; i++) record(dustySample);
  record(dustyMap);
  record(dustySample);
  record('[SERVER_LIFECYCLE] match_started');
  assert.deepEqual(lines, [dustyMap, ...Array(16).fill(dustySample), dustyMap, dustySample,
    '[SERVER_LIFECYCLE] match_started']);
});
