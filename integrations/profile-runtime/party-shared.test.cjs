'use strict';
const assert=require('node:assert/strict'),net=require('node:net'),crypto=require('node:crypto');
const fs=require('node:fs'),path=require('node:path'),{once}=require('node:events');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function auto({clients,event,ids,storage,guns}){
  const [host,guest]=clients, file=require('../native-menu/native-menu.cjs').roomFileFor(host.meta.appDir);
  const run=crypto.randomUUID(), nonce=crypto.randomBytes(32).toString('hex'), token=crypto.randomBytes(32).toString('hex');
  const verifier=crypto.createHash('sha256').update(Buffer.from(token,'hex')).digest('hex');
  const sockets=new Set(),requests=[];
  const server=net.createServer(socket=>{
    sockets.add(socket);socket.on('error',()=>{});socket.once('close',()=>sockets.delete(socket));
    let line='';socket.on('data',s=>{line+=s;if(line.endsWith('\n'))requests.push({socket,msg:JSON.parse(line)});});
  });
  server.listen(0,'127.0.0.1');await once(server,'listening');
  let choice=null,receipt;
  const update=()=>fs.writeFileSync(file,JSON.stringify({...receipt,expiresAt:Date.now()+14000}));
  receipt={v:1,autoPool:true,mode:'pve',offline:true,runId:run,controlIpc:{v:1,nonce,port:server.address().port}};
  update();const timer=setInterval(update,4000);
  async function wait(fn){for(let i=0;i<100;i++){if(fn())return;await delay(40);}throw Error('condition timed out');}
  async function post(i,route,body,key=token){
    const res=await fetch('http://127.0.0.1:'+clients[i].ports[0]+route,{method:'POST',headers:{authorization:'Bearer '+key,'content-type':'application/json'},body:JSON.stringify(body)});
    const text=await res.text();return {status:res.status,data:text?JSON.parse(text):null};
  }
  const room=(op,body,key)=>post(0,'/api/brt/v1/rooms/pve-'+choice+'/spawn/'+op,body,key);
  async function enqueue(i){await clients[i].call('StartUnityMatchmaking',{GameMode:'Purge',Payload:{MatchmakingRequestorUserId:ids[i]}},'StatusResponse');return (await event(i,'CreateTicketServerCall')).ticketId;}
  try{
    for(let i=0;i<2;i++)await clients[i].client.equip('Peace',1,guns[i]);
    for(const how of ['failure','cancel','ready']){
      const a=await enqueue(0);await host.call('QueryUnityMatchmaking',{ticketId:a,userId:[ids[0]]});
      assert.equal(requests.length,0);
      const b=await enqueue(1);await wait(()=>requests.length===1);
      const {msg,socket}=requests.shift();assert.equal(msg.op,'shared-prepare');assert.equal(msg.nonce,nonce);assert.equal(msg.mode,'Purge');assert.deepEqual(msg.members,ids.slice(0,2));
      await guest.call('QueryUnityMatchmaking',{ticketId:b,userId:[ids[1]]});assert.ok(!guest.client.pushes.some(p=>p.op==='QueryTicketServerCall'));
      if(how!=='ready'){
        if(how==='failure')socket.destroy();else await guest.call('StopUnityMatchmaking',{ticketId:b,userId:[ids[1]]});
        for(let i=0;i<2;i++)assert.notEqual((await event(i,'QueryTicketServerCall')).errorCode,0);
        await wait(()=>!sockets.size);continue;
      }
      choice=msg.requestId;
      Object.assign(receipt,{port:22994,choiceId:choice,spawnChoice:choice});update();
      const signature=crypto.createHmac('sha256',Buffer.from('ab'.repeat(32),'hex')).update(
        ['brt-shared-room-v1',run,choice,ids[0],verifier,msg.members.join(',')].join('\n')).digest('hex');
      socket.write(JSON.stringify({op:'prepared',requestId:choice,gamePort:22994,spawn:{owner:ids[0],members:msg.members,verifier,signature}})+'\n');
      for(let i=0;i<2;i++)assert.deepEqual(await event(i,'QueryTicketServerCall'),{errorCode:0,gameServerIP:'127.0.0.1:22994'});
    }
    const bodies=ids.map(authenticatedSteamId=>({authenticatedSteamId,connectionId:crypto.randomUUID()}));
    for(let i=0;i<3;i++)assert.equal((await room('session-menu',{...bodies[i],previousConnectionId:null})).status,403);
    assert.equal((await room('challenge',bodies[2])).status,403);
    assert.equal((await room('challenge',bodies[0],'00'.repeat(32))).status,403);
    for(let i=0;i<2;i++){
      assert.deepEqual((await room('challenge',bodies[i])).data,{verified:false});
      if(i===1){await post(0,'/api/brt/v1/party/witness',{roomId:'pve-'+choice,connectionId:bodies[i].connectionId});assert.equal((await room('admit',bodies[i])).status,403);}
      assert.equal((await post(i,'/api/brt/v1/party/witness',{roomId:'pve-'+choice,connectionId:bodies[i].connectionId})).status,204);
      for(let n=0;n<20 && !(await room('challenge',bodies[i])).data.verified;n++)await delay(20);
    }
    await Promise.all([0,1].map(async i=>{
      const b=bodies[i],m=await room('session-menu',{...b,previousConnectionId:null});
      assert.equal(m.status,200);assert.equal(m.data.roles.find(r=>r.CharacterID==='PEACE').InventoryItems[0],guns[i]);
      assert.equal((await room('session-menu-applied',b)).status,204);
      assert.equal((await room('admit',b)).status,204);
      assert.equal((await room('login-menu',b)).status,409);
      for(const life of [1,2]){
        const args={connectionId:b.connectionId,selection:{role:'PEACE'},life};
        for(const [op,body] of [['prepare',args],['birth-plan',{...args,authenticatedSteamId:ids[i]}]]){
          const reply=await room(op,body);assert.equal(reply.status,200);assert.equal(reply.data.loadout.FirstWeaponPartData.WeaponID,guns[i]);assert.equal(reply.data.authenticatedSteamId,ids[i]);
        }
      }
    }));
    assert.deepEqual(fs.readdirSync(path.join(storage[0].source,'data/loadouts')),[ids[0]+'.json']);
    const settlement={kills:3,deaths:1,outcome:'win'};
    assert.equal((await room('career-settle',{...settlement,player:ids[1],connectionId:bodies[1].connectionId})).status,403);
    for(let i=0;i<2;i++)assert.equal((await room('career-settle',{...settlement,player:ids[0],connectionId:bodies[0].connectionId})).status,204);
    const careerDir=path.join(storage[0].source,'data/career');
    assert.deepEqual(fs.readdirSync(careerDir),[ids[0]+'.json']);
    assert.equal(JSON.parse(fs.readFileSync(path.join(careerDir,ids[0]+'.json'))).datapoints.Games_Career,'1');
    guest.client.close();
    for(let i=0;i<20 && (await room('admit',bodies[1])).status!==403;i++)await delay(25);
    assert.equal((await room('admit',bodies[1])).status,403);assert.equal((await room('admit',bodies[0])).status,204);
    console.log('PASS two authenticated profile processes, simulated launcher control: failure, cancel, delayed Purge readiness, game connection witness, two independent menus and lives, no guest disk, revoke on disconnect');
  }finally{clearInterval(timer);for(const s of sockets)s.destroy();await new Promise(r=>server.close(r));fs.rmSync(file,{force:true});}
}
async function staticMenus({clients,event,ids,guns,staticRoom,secret,gameServerIP}){
  const send=(i,url,body)=>fetch('http://127.0.0.1:'+clients[i].ports[0]+url,{method:'POST',headers:{authorization:'Bearer '+secret,'content-type':'application/json'},body:JSON.stringify(body)});
  const spawn=(op,body)=>send(0,'/api/brt/v1/rooms/'+staticRoom+'/spawn/'+op,body);
  const sessions=ids.map(authenticatedSteamId=>({authenticatedSteamId,connectionId:crypto.randomUUID()}));
  assert.equal((await spawn('challenge',sessions[0])).status,403);
  for(let i=0;i<2;i++){
    await clients[i].call('StartUnityMatchmaking',{GameMode:'Purge',Payload:{MatchmakingRequestorUserId:ids[i]}},'StatusResponse');
    await event(i,'CreateTicketServerCall');
  }
  assert.equal((await spawn('challenge',sessions[2])).status,403);
  await Promise.all([0,1].map(async i=>{
    assert.equal((await event(i,'QueryTicketServerCall')).gameServerIP,gameServerIP);
    const s=sessions[i];
    assert.deepEqual(await (await spawn('challenge',s)).json(),{verified:false});
    assert.equal((await send(i,'/api/brt/v1/party/witness',{roomId:staticRoom,connectionId:s.connectionId})).status,204);
    for(let j=0;j<30 && !(await (await spawn('challenge',s)).json()).verified;j++)await delay(15);
    const result=await spawn('login-menu',s);assert.equal(result.status,200);const doc=await result.json();
    assert.equal(doc.authenticatedSteamId,ids[i]);assert.equal(doc.roles.find(r=>r.CharacterID==='PEACE').InventoryItems[0],guns[i]);
    assert.equal((await spawn('login-menu',s)).status,409);
  }));
  console.log('PASS reserved static room: deny before match, refresh peer, prove both connections, independently serve each initial login-menu exactly once');
}
module.exports={auto,staticMenus};
