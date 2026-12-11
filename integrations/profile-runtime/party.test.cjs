'use strict';
const assert=require('node:assert/strict'), fs=require('node:fs'), path=require('node:path');
const crypto=require('node:crypto'), udp=require('node:dgram'), {once}=require('node:events');
const {prefix,match,mm,routes}=require('./party.cjs');
const link=require('./party-link.cjs');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function exercise({area,snapshot,dependencies,copyApplication,serve,nativeClient,allocatePorts}){
  const ids=['76561197960685729','76561197960685730','76561197960685731'];
  const names=['Host 混合 Case','Guest 小猫',''];
  const guns=['PEACE_GSW-AR','PEACE_RU-AKM'];
  const storage=[], clients=[];
  const endpoint=udp.createSocket('udp4');
  endpoint.on('message',(b,i)=>endpoint.send(b,i.port,i.address));endpoint.bind(0,'127.0.0.1');await once(endpoint,'listening');
  const gameServerIP='127.0.0.1:'+endpoint.address().port;
  const port=(await allocatePorts())[0],key=crypto.randomBytes(32).toString('hex');
  const config=[{role:'host',address:'127.0.0.1',port,localId:ids[0],peers:{[ids[1]]:key},gameServerIP},
    {role:'guest',address:'127.0.0.1',port,localId:ids[1],key}];
  async function enter(i,fn){
    const {home,source}=storage[i];
    const env={...process.env,BRT_TEST_SIGNER:'ab'.repeat(32),BRT_PARTY_OWNER:ids[i],BRT_PARTY_PERSONA:names[i]};
    await serve(home,source,env,async service=>{
      const {meta,ports,request}=service;
      const client=await nativeClient(meta.appDir,ports[1],request,ids[i]);
      const protobuf=require(path.join(meta.appDir,'node_modules/protobufjs'));
      const schema=protobuf.loadSync(path.join(meta.appDir,'party.proto'));
      const type=n=>schema.lookupType('BoundaryPartyProto.'+n);
      const call=async(op,body={},result='Empty')=>{
        const bytes=await client.wire((mm.has(op)?match:prefix)+op,type(routes[op]).encode(body).finish());
        return type(result).decode(bytes);
      };
      clients[i]={client,call,meta,ports};
      try{await fn();}finally{client.close();}
    });
  }
  async function event(i,op){
    const {call,client}=clients[i];
    for(let j=0;j<25;j++){
      await call('QueryPresence',{},'QueryPartyPresenceResponse');
      const n=client.pushes.findIndex(e=>e.op===op);
      if(n>=0)return client.pushes.splice(n,1)[0].body;
      await delay(25);
    }
    throw Error('Missing '+op);
  }
  try{
    for(let i=0;i<2;i++){
      const home=path.join(area,'party-home-'+i),source=path.join(area,'party-source-'+i);
      fs.mkdirSync(home);copyApplication(snapshot,dependencies,source);
      const file=path.join(home,'party.local.json');fs.writeFileSync(file,JSON.stringify(config[i]));
      storage.push({home,source,file});
    }
    const hashes=[];
    await enter(0,async()=>enter(1,async()=>{
      const [a,b]=clients;
      let done;const until=new Promise(r=>{done=r;});
      const bad=link.guest({...config[1],key:crypto.randomBytes(32).toString('hex')},'Injected',()=>assert.fail('bad PSK got a frame'),()=>done());
      try{await Promise.race([until,delay(4500).then(()=>{throw Error('wrong PSK not rejected');})]);}finally{bad.close();}
      const pa=await a.call('Create',{},'CreatePartyResponse'), pb=await b.call('Create',{},'CreatePartyResponse');
      assert.notEqual(pa.PartyId,pb.PartyId);const partyId=pa.PartyId;
      await independentStatic(clients,event,ids);
      await assert.rejects(b.call('Join',{partyId}));
      await a.call('SendInvitation',{partyId,recipientId:ids[1]});assert.equal((await event(1,'BeInvitedServerCall')).senderName,names[0]);
      await b.call('RejectInvitation',{invitorId:ids[0]});await assert.rejects(b.call('AcceptInvitation',{partyId}));
      await a.call('SendInvitation',{partyId,recipientId:ids[1]});await event(1,'BeInvitedServerCall');
      await b.call('AcceptInvitation',{partyId});await b.call('Join',{partyId});
      for(let i=0;i<2;i++)assert.equal((await event(i,'MemberJoinedServerCall')).memberName,names[1]);
      const info=(await b.call('GetParty',{partyId},'GetResp')).party;
      assert.deepEqual(info.members.map(m=>[m.userId,m.displayName]),ids.slice(0,2).map((id,i)=>[id,names[i]]));
      await b.call('SetPresence',{Presence:'InHall'},'StatusResponse');
      assert.equal((await a.call('QueryPresence',{userIds:[ids[1]]},'QueryPartyPresenceResponse')).PartyMembers[0].Status,'InHall');
      for(let i=0;i<2;i++){
        await clients[i].client.equip('Peace',1,guns[i]);
        assert.equal((await clients[i].client.archive('Peace'))[0].PrimaryWeapon,guns[i]);
      }
      const start={Payload:{MatchmakingRequestorUserId:ids[0]},GameMode:'Rush_PVE_Normal'};
      await assert.rejects(a.call('StartUnityMatchmaking',start));
      await b.call('Ready',{PartyId:partyId},'StatusResponse');await a.call('StartUnityMatchmaking',start,'StatusResponse');
      const ticket=await event(0,'CreateTicketServerCall');assert.deepEqual(ticket,await event(1,'CreateTicketServerCall'));
      assert.deepEqual(ticket.userIds,ids.slice(0,2));
      await assert.rejects(a.call('QueryUnityMatchmaking',{ticketId:crypto.randomUUID(),userId:[ids[0]]}));
      await a.call('QueryUnityMatchmaking',{ticketId:ticket.ticketId,userId:[ids[0]]});
      for(let i=0;i<2;i++){
        const body=await event(i,'QueryTicketServerCall');assert.equal(body.gameServerIP,gameServerIP);
        const socket=udp.createSocket('udp4');
        try{const reply=once(socket,'message',{signal:AbortSignal.timeout(2000)});
          socket.send(ids[i],Number(body.gameServerIP.split(':')[1]),'127.0.0.1');
          assert.equal((await reply)[0].toString(),ids[i]);
        }finally{socket.close();}
      }
      await b.call('Leave',{partyId});
      assert.equal((await event(0,'MemberLeftServerCall')).leftMemberId,ids[1]);
      await assert.rejects(b.call('QueryUnityMatchmaking',{ticketId:ticket.ticketId,userId:[ids[1]]}));
      for(let i=0;i<2;i++){
        const data=path.join(storage[i].source,'data/loadouts');
        assert.deepEqual(fs.readdirSync(data),[ids[i]+'.json']);
        hashes[i]=fs.readFileSync(path.join(data,ids[i]+'.json'));
        assert.equal(JSON.parse(hashes[i]).playerId,ids[i]);
      }
    }));
    await enter(0,()=>enter(1,async()=>{
      for(let i=0;i<2;i++){
        assert.equal((await clients[i].client.archive('Peace'))[0].PrimaryWeapon,guns[i]);
        assert.deepEqual(fs.readFileSync(path.join(storage[i].source,'data/loadouts',ids[i]+'.json')),hashes[i]);
        assert.equal(fs.readFileSync(storage[i].file,'utf8'),JSON.stringify(config[i]));
      }
    }));
    const staticRoom='pve-'+crypto.randomUUID(),secret=crypto.randomBytes(32).toString('hex');
    config[0].staticRoom=staticRoom;fs.writeFileSync(storage[0].file,JSON.stringify(config[0]));
    const secrets=path.join(storage[0].home,'spawn-rooms.local.json');fs.writeFileSync(secrets,JSON.stringify({[staticRoom]:secret}));
    await enter(0,()=>enter(1,()=>require('./party-shared.test.cjs').staticMenus({clients,event,ids,guns,staticRoom,secret,gameServerIP})));
    fs.unlinkSync(secrets);delete config[0].staticRoom;
    delete config[0].gameServerIP;
    fs.writeFileSync(storage[0].file,JSON.stringify(config[0]));
    await enter(0,()=>enter(1,()=>require('./party-shared.test.cjs').auto({clients,event,ids,storage,guns})));
    checkIsolation(ids,names);
    console.log('PASS two managed profile processes: private PSK invite/reject/accept/join, names, presence, ready, identical UDP ticket, leave, separate native loadouts after restart');
  }finally{endpoint.close();}
}
async function independentStatic(clients,event,ids){
  const [a,b]=clients;
  const enqueue=async(i,GameMode)=>{await clients[i].call('StartUnityMatchmaking',{GameMode,Payload:{MatchmakingRequestorUserId:ids[i]}},'StatusResponse');return (await event(i,'CreateTicketServerCall')).ticketId;};
  const request=(i,ticketId)=>({ticketId,userId:[ids[i]]});
  const first=await enqueue(0,'Purge'),other=await enqueue(1,'Rush');
  await a.call('QueryUnityMatchmaking',request(0,first));await b.call('QueryUnityMatchmaking',request(1,other));
  for(const {client} of clients)assert.ok(!client.pushes.some(p=>p.op==='QueryTicketServerCall'));
  await b.call('StopUnityMatchmaking',request(1,other));assert.notEqual((await event(1,'QueryTicketServerCall')).errorCode,0);
  await a.call('StopUnityMatchmaking',request(0,first));assert.notEqual((await event(0,'QueryTicketServerCall')).errorCode,0);
  await assert.rejects(a.call('QueryUnityMatchmaking',request(0,first)));
  const tickets=[await enqueue(0,'Purge'),await enqueue(1,'Purge')];assert.notEqual(...tickets);
  assert.deepEqual(await event(0,'QueryTicketServerCall'),await event(1,'QueryTicketServerCall'));
  for(let i=0;i<2;i++)await clients[i].call('StopUnityMatchmaking',request(i,tickets[i]));
  console.log('PASS independent native queues: wait, different modes, cancellation, stale tickets, same PvP endpoint');
}
// 不读取本机 Steam 缓存，用第三条合成会话核对定向投递及缺名回退。
function checkIsolation(ids,names){
  const {coordinator,persona}=require('./party.cjs');const core=coordinator({hostId:ids[0],gameServerIP:'127.0.0.1:7777'});
  const events=[[],[],[]],s=ids.map((id,i)=>core.bind(id,names[i],e=>events[i].push(e)));
  const call=(i,op,body={})=>{core.handle(s[i],{id:1,op,body});return events[i].filter(e=>e.op===op).at(-1);};
  const partyId=call(0,'Create').body.PartyId;
  assert.equal(call(0,'SendInvitation',{partyId,recipientId:ids[1]}).error,0);
  assert.equal(call(2,'Join',{partyId}).error,2);assert.equal(call(2,'Get',{partyId}).error,2);
  call(1,'AcceptInvitation',{partyId});call(1,'Ready',{PartyId:partyId});
  call(0,'StartUnityMatchmaking',{GameMode:'Rush_PVE_Normal',Payload:{MatchmakingRequestorUserId:ids[0]}});
  const ticketId=events[0].find(e=>e.push==='CreateTicketServerCall').body.ticketId;
  assert.equal(call(2,'QueryUnityMatchmaking',{ticketId,userId:[ids[2]]}).error,2);
  call(0,'QueryUnityMatchmaking',{ticketId,userId:[ids[0]]});call(0,'QueryUnityMatchmaking',{ticketId,userId:[ids[0]]});
  for(const i of [0,1])assert.equal(events[i].filter(e=>e.push==='QueryTicketServerCall').length,1);
  assert.ok(!events[2].some(e=>e.push));
  core.close(s[0]);assert.equal(call(1,'Get',{partyId}).error,2);
  const solo=call(2,'Create').body.PartyId;assert.equal(call(2,'Get',{partyId:solo}).body.party.members[0].displayName,ids[2]);
  assert.equal(persona('bad\nname'),undefined);assert.equal(persona('[unknown]'),undefined);
  console.log('PASS outsider isolation, no replay broadcast, leader disconnect, safe display fallback');
}
module.exports={exercise};
