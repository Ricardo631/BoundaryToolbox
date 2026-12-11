'use strict';
const net=require('node:net'),fs=require('node:fs'),assert=require('node:assert/strict'),crypto=require('node:crypto');
const [kit,lease,port]=process.argv.slice(2);
const read=()=>JSON.parse(fs.readFileSync(lease));
const wait=async fn=>{const end=Date.now()+30000;while(!fn()){if(Date.now()>end)throw Error('Fixture timeout');await new Promise(r=>setTimeout(r,25));}};
net.createServer(async rpc=>{
  rpc.on('error',()=>{});
  try{
    const launch=require(kit).launchShared;
    const c={address:'127.0.0.1',localId:'76561198000007901',gamePort:+port,map:'OSS'};
    const ids=[c.localId,'76561198000007902'];
    await wait(()=>fs.existsSync('start'));
    const register=(choice,owner,proof,run,live)=>{
      assert.ok(live());assert.equal(owner,c.localId);
      assert.deepEqual(proof.members,ids);
      const signature=crypto.createHmac('sha256',Buffer.alloc(32,0x73)).update(['brt-shared-room-v1',run,choice,owner,proof.verifier,ids.join(',')].join('\n')).digest('hex');
      assert.equal(proof.signature,signature);return true;
    };
    await assert.rejects(launch({...c,map:'Warehouse'},rpc,read,register,'Purge',ids,new AbortController().signal));
    const stop=new AbortController(), cancelled=launch(c,rpc,read,register,'Purge',ids,stop.signal);cancelled.catch(()=>{});
    await wait(()=>fs.existsSync('child-started'));stop.abort();await assert.rejects(cancelled);
    fs.writeFileSync('cancelled','');
    await wait(()=>fs.existsSync('restart'));
    const endpoint=await launch(c,rpc,read,register,'Purge',ids,new AbortController().signal);
    assert.equal(endpoint,c.address+':'+port);fs.writeFileSync('received',endpoint);
  }catch(e){fs.writeFileSync('failure',e.stack);}
}).listen(0,'127.0.0.1',function(){fs.writeFileSync('rpc-port',''+this.address().port);});
