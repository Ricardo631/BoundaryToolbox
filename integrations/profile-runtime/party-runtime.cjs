'use strict';
const path=require('node:path');
const {coordinator,prefix,match,mm,routes,persona}=require('./party.cjs');
const link=require('./party-link.cjs');

function launchShared(c,rpc,readRoom,register,mode,members,signal){
  const {freshRoom}=require('./native-menu.cjs'),{randomUUID}=require('node:crypto');
  const receipt=readRoom(), ipc=receipt?.controlIpc, choice=randomUUID();
  if(!rpc || rpc.destroyed || !['127.0.0.1','::ffff:127.0.0.1'].includes(rpc.remoteAddress) ||
    !freshRoom(receipt,Date.now()) || !receipt.autoPool || ipc?.v!==1 || !Number.isInteger(ipc.port) ||
    ipc.port<1024 || ipc.port>65535 || !/^[a-f0-9]{64}$/.test(ipc.nonce))throw Error('Host lobby control unavailable');
  signal.throwIfAborted();
  return new Promise((resolve,reject)=>{
    const net=require('node:net'),socket=net.createConnection({host:'127.0.0.1',port:ipc.port});
    const stop=()=>socket.destroy(); let prepared=false,bytes=Buffer.alloc(0);
    signal.addEventListener('abort',stop,{once:true});
    socket.setTimeout(100000,stop);
    socket.once('connect',()=>socket.write(JSON.stringify({v:1,op:'shared-prepare',nonce:ipc.nonce,runId:receipt.runId,
      requestId:choice,mode,members,gamePort:c.gamePort,map:c.map,clientPort:rpc.remotePort,rpcPort:rpc.localPort})+'\n'));
    const live=()=>{const r=readRoom();return !socket.destroyed && freshRoom(r,Date.now()) && r.runId===receipt.runId &&
      r.spawnChoice===choice && r.controlIpc?.nonce===ipc.nonce;};
    socket.on('data',chunk=>{
      try{
        if(prepared || bytes.length+chunk.length>2048)throw Error();
        bytes=Buffer.concat([bytes,chunk]);const i=bytes.indexOf(10);if(i<0)return;
        if(i!==bytes.length-1)throw Error();
        const msg=JSON.parse(bytes.toString()),r=readRoom();
        if(!live()||msg.op!=='prepared'||msg.requestId!==choice||r.choiceId!==choice||
          !Number.isInteger(msg.gamePort)||msg.gamePort<1024||msg.gamePort>65535||r.port!==msg.gamePort||
          JSON.stringify([...members].sort())!==JSON.stringify(msg.spawn?.members)||
          !register(choice,c.localId,msg.spawn,receipt.runId,live))throw Error();
        prepared=true;socket.setTimeout(0);resolve(c.address+':'+msg.gamePort);
      }catch{stop();}
    });
    socket.on('error',stop);socket.once('close',()=>{signal.removeEventListener('abort',stop);reject(Error('Host launch failed'));});
  });
}
function runtime(protobuf,wrap,json,env=process.env,services={}){
  const types=protobuf.loadSync(path.join(__dirname,'party.proto'));
  const type=n=>types.lookupType('BoundaryPartyProto.'+n);
  const solo=coordinator();
  let c,shared,hostRpc;
  if(env.BRT_PARTY_CONFIG){
    try {
      c=link.valid(JSON.parse(env.BRT_PARTY_CONFIG));
      if(c.localId!==env.BRT_PARTY_OWNER) throw Error();
      if(c.role==='host' && c.staticRoom)services.spawn.reserveStatic(c.staticRoom);
      if(c.role==='host') shared=link.hub(c,console.info,{
        prove:(...args)=>services.spawn.prove(...args),sync:(id,doc)=>services.spawn.sync(id,doc),forget:id=>services.spawn?.forget(id),
        launch:(mode,ids,signal)=>c.staticRoom ? services.spawn.startStatic(c.staticRoom,c.localId,ids,c.gameServerIP,signal) : launchShared(c,hostRpc,services.readRoom,services.spawn,({'EASY BOT':'Rush_PVE_Easy','NORMAL BOT':'Rush_PVE_Normal','HARD BOT':'Rush_PVE_Hard'})[mode]??mode,ids,signal)
      });
      if (shared) services.spawn?.pairFixed(Object.keys(c.peers));
    } catch {
      c=undefined;
      console.warn('[PARTY] private link disabled: check party.local.json and active Steam account');
    }
  }
  // -match 直连可能没有大厅 RPC；仅向已配对的房主回送本机连接证明。
  let direct;
  function directWitness(room,key){
    if (c?.role!=='guest' || hostRpc && !hostRpc.destroyed) throw Error();
    if (!direct) direct=link.guest(c,persona(env.BRT_PARTY_PERSONA),()=>{},()=>{direct=undefined;},
      ()=>services.spawn.exportSnapshot(c.localId));
    direct.prove(room,key);
  }
  if (c?.role==='guest') services.spawn?.setWitness(directWitness);
  const bound=new WeakMap();
  function unbind(socket){const old=bound.get(socket);bound.delete(socket);old?.close();}
  function bind(socket){
    unbind(socket);
    const id=socket.playerId, own=c && c.localId===id && socket.joinAuthenticated;
    const localName=id===env.BRT_PARTY_OWNER ? persona(env.BRT_PARTY_PERSONA):undefined;
    const entry={shared:!!own,size:0,pending:new Map(),tickets:new Set()};
    function emit(event){
      if(bound.get(socket)!==entry || socket.destroyed || socket.writableEnded)return;
      if(Object.hasOwn(event,'state')){entry.size=event.state;return;}
      if(event.push){
        if(!['BeInvitedServerCall','MemberJoinedServerCall','MemberLeftServerCall','StartCreateTicketServerCall','CreateTicketServerCall','QueryTicketServerCall'].includes(event.push))return;
        if(event.push==='CreateTicketServerCall'){
          entry.tickets.add(event.body.ticketId);
          if(entry.tickets.size>16)entry.tickets.delete(entry.tickets.values().next().value);
        }
        console.info('[PARTY] push='+event.push+' members='+entry.size);
        socket.write(event.body ? json(-1,event.push,event.body) : wrap(-1,event.push,Buffer.alloc(0)));return;}
      const call=entry.pending.get(event.id);
      if(!call || call.op!==event.op)return;
      entry.pending.delete(event.id);
      if(!event.error && call.op==='SetPresence')call.presence(call.body.Presence);
      socket.write(wrap(event.id,call.route,type(event.type).encode(event.body).finish(),event.error));
      console.info('[PARTY] rpc='+call.op+' result='+event.error+' members='+entry.size);
    }
    bound.set(socket,entry);
    if(own && c.role==='guest'){
      if(hostRpc && !hostRpc.destroyed){entry.offline=true;return;}
      direct?.close();direct=undefined;
      hostRpc=socket;
      const peer=link.guest(c,localName,emit,()=>{
        if(bound.get(socket)!==entry)return;
        console.warn('[PARTY] relay disconnected; rebind required');
        for(const [i,call] of entry.pending)emit({id:i,op:call.op,type:'Empty',body:{},error:2});
        entry.offline=true;entry.size=0;
      },services.spawn?()=>services.spawn.exportSnapshot(id):undefined); entry.call=peer.call;entry.close=()=>{if(hostRpc===socket){hostRpc=null;services.spawn?.setWitness(directWitness);}peer.close();};
      services.spawn?.setWitness((r,k)=>{if(bound.get(socket)!==entry)throw Error();peer.prove(r,k);});
    }else{
      // 旧 gate 可维持单人模板，但不能登记为共享服务上的在线好友。
      const core=own && shared ? shared.core : socket.joinAuthenticated && !c ? solo : coordinator();
      const s=core.bind(id,localName,emit);
      entry.offline=!s;entry.call=m=>core.handle(s,m);if(own && s){hostRpc=socket;services.spawn?.setWitness((r,k)=>{if(bound.get(socket)!==entry||!services.spawn.prove(id,r,k))throw Error();});}
      entry.close=()=>{if(hostRpc===socket)hostRpc=null;core.close(s);};
    }
    console.info('[PARTY] bind='+ (own?c.role:'local')+' display='+(localName?'persona':'fallback'));
  }
  function route(socket,id,rpc,bytes,presence){
    const e=bound.get(socket);
    const op=rpc.startsWith(prefix)?rpc.slice(prefix.length):rpc.startsWith(match)?rpc.slice(match.length):null;
    if(!op || !Object.hasOwn(routes,op) || (mm.has(op)?!rpc.startsWith(match):!rpc.startsWith(prefix)))return false;
    if(mm.has(op) && !e?.shared && !(e?.size>1)){
      if(op==='StartUnityMatchmaking' || !e?.tickets.size || !bytes || bytes.length>8192)return false;
      // 已离队的多人票不能落入旧单人匹配处理器。
      try { if(!e.tickets.has(type(routes[op]).decode(bytes).ticketId))return false; }
      catch { return false; }
      socket.write(wrap(id,rpc,Buffer.alloc(0),2));return true;
    }
    const deny=code=>socket.write(wrap(id,rpc,Buffer.alloc(0),code));
    // 原单人大厅在绑定前接受空 ACK，不创建身份、状态或邀请。
    if(!e){deny(['Create','SetPresence','QueryPresence'].includes(op)?0:1);return true;}
    if(e.offline || e.pending.size>=32 || e.pending.has(id)){deny(2);return true;}
    try{
      if(bytes?.length>8192) throw Error();
      const t=type(routes[op]),body=t.toObject(t.decode(bytes||Buffer.alloc(0)),{defaults:true});
      e.pending.set(id,{op,body,presence,route:rpc});e.call({op,body,id});
    }catch{e.pending.delete(id);deny(5);}
    return true;
  }
  return {bind,unbind,route};
}
module.exports={runtime,launchShared};
