'use strict';
const tls=require('node:tls'), {isIPv4}=require('node:net');
const {coordinator,steamId,persona,endpoint,routes}=require('./party.cjs');
// 专用 PSK 套件：每个玩家一把独立密钥，不接收 HTTP、档案路径或通用 RPC。
const ssl={minVersion:'TLSv1.2',maxVersion:'TLSv1.2',ciphers:'PSK-AES128-GCM-SHA256'};
const key=v=>typeof v==='string' && /^[a-f0-9]{64}$/.test(v);
function valid(c){
  if(!c || !steamId(c.localId) || !isIPv4(c.address) || !endpoint(c.address+':1') || !Number.isInteger(c.port) ||
    c.port<=0 || c.port>65535) throw Error('Invalid Party address or account');
  if(c.role==='guest' && key(c.key)) return c;
  if(c.role==='host' && Number.isInteger(c.minPlayers??2) && (c.minPlayers??2)>=2 && (c.minPlayers??2)<=10 && (c.gameServerIP===undefined || endpoint(c.gameServerIP)) &&
    (c.staticRoom===undefined || c.gameServerIP && !c.autoHost && /^pve-[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i.test(c.staticRoom)) &&
    (c.autoHost===undefined || typeof c.autoHost==='boolean') && (c.gamePort===undefined || Number.isInteger(c.gamePort) && c.gamePort>=1024 && c.gamePort<=65535 && ![6969,8000,9000,9001,c.port].includes(c.gamePort)) &&
    (c.map===undefined || typeof c.map==='string' && /^[A-Za-z0-9]{1,40}$/.test(c.map)) && c.peers && Object.getPrototypeOf(c.peers)===Object.prototype){
    const keys=Object.entries(c.peers);
    if(keys.length>0 && keys.length<=32 && new Set(Object.values(c.peers)).size===keys.length &&
      keys.every(([id,k])=>steamId(id)&&id!==c.localId&&key(k)) &&
      (c.address.startsWith('127.') || !c.gameServerIP?.startsWith('127.')))return c;
  }
  throw Error('Invalid private Party configuration');
}
function lines(sock,read,limit=16384){
  let data=Buffer.alloc(0);
  sock.on('data',chunk=>{
    data=Buffer.concat([data,chunk]);
    try{
      let i;
      while((i=data.indexOf(10))!==-1){if(i>limit) throw Error();read(JSON.parse(data.subarray(0,i)));data=data.subarray(i+1);}
      if(data.length>limit) throw Error();
    }catch{sock.destroy();}
  });
}
function send(sock,msg){
  if(!sock.destroyed && sock.writableLength<524288)sock.write(JSON.stringify(msg)+'\n');
  else sock.destroy();
}
function hub(c,log=console.info,services={}){
  valid(c);
  const refresh=new Map();
  const core=coordinator({hostId:c.localId,gameServerIP:c.gameServerIP,minPlayers:c.minPlayers,
    launch:!c.gameServerIP || c.autoHost || c.staticRoom?async (mode,ids,signal)=>{
      await Promise.all(ids.filter(id=>id!==c.localId).map(id=>{
        const ask=refresh.get(id);if(!ask)throw Error('Peer offline');
        return ask(signal);
      }));
      signal.throwIfAborted();return services.launch(mode,ids,signal);
    }:undefined});
  const identities=new WeakMap();
  const server=tls.createServer({...ssl,handshakeTimeout:4000,pskCallback(sock,id){
    if(!Object.hasOwn(c.peers,id))return null;
    identities.set(sock,id);return Buffer.from(c.peers[id],'hex');
  }},sock=>{
    const id=identities.get(sock);
    if(!id){sock.destroy();return;}
    let s, pending;
    function refreshSnapshot(signal){
      if(pending || signal.aborted)return Promise.reject(Error('Snapshot cancelled'));
      return new Promise((resolve,reject)=>{
        const nonce=require('node:crypto').randomUUID();
        const end=ok=>{clearTimeout(timer);signal.removeEventListener('abort',abort);pending=null;ok?resolve():reject(Error('Snapshot unavailable'));};
        const abort=()=>end(false), timer=setTimeout(abort,5000).unref();
        pending={nonce,end};signal.addEventListener('abort',abort,{once:true});
        send(sock,{kind:'refresh',nonce});
      });
    }
    sock.setTimeout(4000,()=>sock.destroy());
    lines(sock,msg=>{
      if(!s){
        if(msg.kind!=='hello')return sock.destroy();
        s=core.bind(id,persona(msg.name),e=>send(sock,e));if(!s)return sock.destroy();
        refresh.set(id,refreshSnapshot);sock.setTimeout(0);sock.setKeepAlive(true,10000);send(sock,{kind:'bound'});return;
      }
      if(msg.kind==='witness'){if(typeof msg.roomId!=='string'||msg.roomId.length!==40||typeof msg.connectionId!=='string'||msg.connectionId.length!==36)return sock.destroy();services.prove?.(id,msg.roomId,msg.connectionId);return;}
      if(msg.kind==='snapshot'){
        if(msg.nonce && pending?.nonce!==msg.nonce)return sock.destroy();
        services.sync(id,msg.document);
        if(msg.nonce)pending.end(true);
        return;
      }
      if(Buffer.byteLength(JSON.stringify(msg))>16384 || !Number.isSafeInteger(msg.id)||!Object.hasOwn(routes,msg.op)||!msg.body||typeof msg.body!=='object')return sock.destroy();
      core.handle(s,msg);
    },270336);
    sock.on('error',()=>{});sock.once('close',()=>{
      if(s){refresh.delete(id);pending?.end(false);services.forget?.(id);core.close(s);}
    });
  });
  server.maxConnections=48;
  server.on('error',e=>log('[PARTY] relay offline: '+e.code));
  server.listen(c.port,c.address);
  return {core,server};
}
function guest(c,name,emit,lost,snapshot){
  valid(c);
  // 不使用 X.509；双方必须完成这个唯一 PSK 套件的握手才能传输数据。
  const sock=tls.connect({...ssl,host:c.address,port:c.port,rejectUnauthorized:false,
    pskCallback:()=>({identity:c.localId,psk:Buffer.from(c.key,'hex')})});
  const queue=[]; let ready=false;
  sock.setTimeout(4000,()=>sock.destroy());sock.on('error',()=>{});sock.once('close',lost);
  sock.once('secureConnect',()=>send(sock,{kind:'hello',name}));
  function sync(nonce){
    if(snapshot)send(sock,{kind:'snapshot',nonce,document:snapshot()});
    else if(nonce)throw Error('Snapshot service unavailable');
  }
  lines(sock,msg=>{
    if(!ready){if(msg.kind!=='bound')return sock.destroy();ready=true;sock.setTimeout(0);sock.setKeepAlive(true,10000);
      sync();for(const m of queue.splice(0))send(sock,m);return;}
    if(msg.kind==='refresh'){sync(msg.nonce);return;}
    emit(msg);
  });
  return {prove:(roomId,connectionId)=>{if(!ready)throw Error('Disconnected');sync();send(sock,{kind:'witness',roomId,connectionId});},call(m){if(ready){if(['Ready','StartUnityMatchmaking'].includes(m.op))sync();send(sock,m);}else if(queue.length<16)queue.push(m);else sock.destroy();},close(){sock.destroy();}};
}
module.exports={hub,guest,valid};
