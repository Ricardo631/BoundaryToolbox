// Offline IPC test. Never initializes Steam, installs adapters or changes routes.
const { spawn, spawnSync } = require('node:child_process');
const { createInterface } = require('node:readline');
const { once } = require('node:events');
const assert = require('node:assert/strict');
const path = require('node:path');
const exe = path.resolve(process.argv[2] ?? 'target/debug/components/steam-link/brt-steam-link.exe');
async function probe(command) {
  const p = spawn(exe, ['--probe-stdio'], { windowsHide: true, stdio: ['pipe', 'pipe', 'inherit'] });
  const timer = setTimeout(() => p.kill(), 4000);
  const exit = once(p, 'exit');
  const lines = createInterface({input:p.stdout})[Symbol.asyncIterator]();
  try {
    assert.equal((await lines.next()).value, 'BRT/1 version 1');
    p.stdin.write('status\n');
    assert.equal((await lines.next()).value, 'BRT/1 idle');
    for (const request of ['invite','invite 42']) {
      p.stdin.write(request+'\n');
      assert.equal((await lines.next()).value,'BRT/1 invite no-host');
    }
    if (command) p.stdin.write('leave\n'); else p.stdin.end();
    assert.equal((await lines.next()).value, 'BRT/1 closed');
    assert.deepEqual(await exit, [0,null]);
    console.log(command ? 'status -> idle; leave -> closed; exit 0' : 'status -> idle; EOF -> closed; exit 0');
  } finally { clearTimeout(timer); p.stdin.destroy(); if(p.exitCode===null && !p.signalCode) p.kill(); }
}
(async () => {
  for(const [args, code, prefix] of [
    [['--version'],0,'BRT/1 version 19.22.0'], [['join','42'],2,'BRT/1 error Usage:'], [['+connect_lobby','42'],2,'BRT/1 error Usage:'], [['create','6969'],2,'BRT/1 error Usage:']
  ]) {
    const r = spawnSync(exe,args,{encoding:'utf8',timeout:4000,windowsHide:true});
    assert.equal(r.status,code,r.error?.message); assert.ok(r.stdout.trim().startsWith(prefix));
    console.log(args.join(' '), JSON.stringify(r.stdout.trim()), 'exit',code);
  }
  await probe(true); await probe(false);
})().catch(e=>{console.error(e);process.exitCode=1});
