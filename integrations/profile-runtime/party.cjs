'use strict';
const {randomUUID} = require('node:crypto');
const {isIPv4} = require('node:net');
const prefix = '/party.party/', match = '/matchmaking.Matchmaking/';
const routes = Object.freeze({
  Create:'Empty', Get:'GetReq', GetParty:'GetReq', Ready:'PartyReadyRequest', Leave:'GetReq', LeaveParty:'GetReq',
  SetPresence:'SetPartyPresenceRequest', QueryPresence:'QueryPresenceReq', SendInvitation:'SendInvitationReq',
  Join:'JoinReq', AcceptInvitation:'AcceptInvitationReq', RejectInvitation:'RejectInvitationReq',
  StartUnityMatchmaking:'StartMatchmakingRequest', QueryUnityMatchmaking:'LocalTicketRequest', StopUnityMatchmaking:'LocalTicketRequest',
});
const mm = new Set(['StartUnityMatchmaking','QueryUnityMatchmaking','StopUnityMatchmaking']);
const base = 76561197960265728n;
const steamId = id => typeof id === 'string' && /^[0-9]{17}$/.test(id) && BigInt(id)>base && BigInt(id)<=base+4294967295n;
function persona(name) {
  return typeof name==='string' && name.trim() && name!=='[unknown]' && Buffer.byteLength(name)<=512 &&
    !/[\u0000-\u001f\u007f-\u009f\u2028\u2029]/u.test(name) ? name : undefined;
}
function endpoint(value) {
  const [ip,p,...extra]=String(value).split(':');
  return !extra.length && isIPv4(ip) && ip!=='0.0.0.0' && Number(ip.split('.')[0])<224 &&
    /^[1-9]\d{0,4}$/.test(p) && +p<=65535;
}
// Tickets belong to the original session objects, not just reusable account IDs.
function matchmaking(config, ttl) {
  const queued=new Set(), bySession=new Map();
  const minimum=config.minPlayers??2;
  if(!Number.isInteger(minimum)||minimum<2||minimum>10)throw Error('Invalid minimum players');
  function remove(t){
    if(!queued.delete(t))return;
    clearTimeout(t.timer);
    for(const m of t.members){bySession.delete(m);if(m.party?.ticket===t)m.party.ticket=null;}
  }
  function cancel(t,notify=true){
    if(!t || !queued.has(t))return;
    const cohort=t.cohort;
    const entries=cohort?.entries??[t];
    if(!t.assigned)cohort?.abort.abort();
    for(const entry of t.assigned?[t]:entries){
      remove(entry);
      if(notify && !entry.assigned)for(const m of entry.members)
        m.emit({push:'QueryTicketServerCall',body:{errorCode:2}});
    }
  }
  function ready(entries,address){
    if(!endpoint(address)||entries.some(t=>!queued.has(t)||t.until<=Date.now())){
      cancel(entries[0]);return;
    }
    for(const t of entries){
      t.assigned=true;
      for(const m of t.members){m.ready=false;m.emit({push:'QueryTicketServerCall',body:{errorCode:0,gameServerIP:address}});}
    }
  }
  function match(mode){
    const entries=[];let count=0;
    for(const t of queued){
      if(t.until<=Date.now()){cancel(t);continue;}
      if(t.mode!==mode||t.cohort||count+t.members.length>10)continue;
      entries.push(t);count+=t.members.length;if(count>=minimum)break;
    }
    if(count<minimum)return;
    const cohort={entries,abort:new AbortController()};
    for(const t of entries)t.cohort=cohort;
    if(!config.launch)return ready(entries,config.gameServerIP);
    Promise.resolve().then(()=>{
      cohort.abort.signal.throwIfAborted();
      return config.launch(mode,entries.flatMap(t=>t.members.map(m=>m.id)),cohort.abort.signal);
    }).then(address=>ready(entries,address),()=>cancel(entries[0]));
  }
  function start(s,b,ok,deny){
    const p=s.party,members=p?[...p.members.values()]:[s];
    if(!config.hostId || (!endpoint(config.gameServerIP)&&!config.launch) ||
        b.Payload?.MatchmakingRequestorUserId!==s.id || typeof b.GameMode!=='string' ||
        !/^[A-Za-z0-9_ -]{1,64}$/.test(b.GameMode) || p && p.leader!==s.id ||
        members.some(m=>bySession.has(m)||m!==s&&!m.ready))return deny();
    const t={members,mode:b.GameMode,ticketId:randomUUID(),until:Date.now()+ttl};
    queued.add(t);for(const m of members)bySession.set(m,t);
    t.timer=setTimeout(()=>cancel(t),ttl).unref();if(p)p.ticket=t;
    ok('StatusResponse',{StatusCode:0});
    const userIds=members.map(m=>m.id);
    for(const m of members){m.emit({push:'StartCreateTicketServerCall'});m.emit({push:'CreateTicketServerCall',body:{errorCode:0,ticketId:t.ticketId,userIds}});}
    match(t.mode);
  }
  function query(s,op,b,ok,deny){
    const t=bySession.get(s),ids=b.userId;
    if(!t || t.until<=Date.now() || b.ticketId!==t.ticketId || !Array.isArray(ids) ||
       !(ids.length===1&&ids[0]===s.id || ids.length===t.members.length&&new Set(ids).size===ids.length&&t.members.every(m=>ids.includes(m.id))))return deny();
    ok();if(op==='StopUnityMatchmaking')cancel(t);
  }
  return {start,query,busy:s=>bySession.has(s),leave:s=>cancel(bySession.get(s))};
}
function coordinator(config={}) {
  const online=new Map(), parties=new Map(), ttl=60_000;
  const queue=matchmaking(config,config.ticketTTL??180_000);
  function members(p){return [...p.members.values()];}
  function sync(p){for(const m of members(p)) m.emit({state:p.members.size});}
  function leave(s){
    queue.leave(s);
    const p=s.party; if(!p) return;
    p.members.delete(s.id); s.party=null; s.ready=false; s.emit({state:0}); p.ticket=null;
    if(p.leader===s.id){
      parties.delete(p.id);
      for(const m of members(p)){m.party=null; m.ready=false; m.emit({state:0});}
    } else sync(p);
    for(const m of members(p)) m.emit({push:'MemberLeftServerCall',body:{partyId:p.id,leftMemberId:s.id}});
  }
  function bind(id,name,emit) {
    if(online.has(id) || online.size>=64) return null;
    const s={id,name:persona(name),emit,party:null,presence:'InMatching',ready:false};
    online.set(id,s);
    return s;
  }
  function close(s){
    if(!s || online.get(s.id)!==s) return;
    online.delete(s.id); leave(s);
    for(const p of parties.values()) p.invites.delete(s.id);
  }
  function handle(s,req){
    const {op,id,body:b}=req, p=s.party;
    if(online.get(s.id)!==s) return;
    const ok=(type='Empty',body={},error=0)=>s.emit({id,op,type,body,error});
    const deny=()=>ok('Empty',{},2);
    const info=m=>({userId:m.id,platform:'Steam',platformId:m.id,displayName:m.name||m.id});
    const idle=q=>!q || q.members.size===1 && !q.ticket;

    switch(op){
    case 'Create': {
      const q=p||{id:randomUUID(),leader:s.id,members:new Map([[s.id,s]]),invites:new Map(),ticket:null};
      if(!p && queue.busy(s))return deny();
      if(!p){s.party=q; parties.set(q.id,q); sync(q);}
      return ok('CreatePartyResponse',{StatusCode:0,PartyId:q.id,PartyMembers:[...q.members.keys()]});
    }
    case 'Get': case 'GetParty':
      if(!p || b.partyId && p.id!==b.partyId) return deny();
      return ok('GetResp',{party:{partyId:p.id,leaderId:p.leader,members:members(p).map(info)}});
    case 'SetPresence':
      if(typeof b.Presence!=='string'|| !b.Presence || b.Presence.length>40) return deny();
      s.presence=b.Presence; return ok('StatusResponse',{StatusCode:0});
    case 'QueryPresence':
      return ok('QueryPartyPresenceResponse',{StatusCode:0,PartyMembers:(p?members(p):[s])
        .filter(m=>!b.userIds?.length || b.userIds.includes(m.id)).map(m=>({UserId:m.id,Status:m.presence}))});
    case 'SendInvitation': {
      const recipient=online.get(b.recipientId);
      if(!p || p.id!==b.partyId || p.leader!==s.id || p.ticket || p.members.size>=5 || !recipient ||
          queue.busy(recipient) || queue.busy(s) || recipient===s || recipient.party===p || !idle(recipient.party) || p.invites.get(recipient.id)>Date.now()) return deny();
      p.invites.set(recipient.id,Date.now()+ttl); ok();
      return recipient.emit({push:'BeInvitedServerCall',body:{partyId:p.id,invitorId:s.id,invitorPlatform:'Steam',
        invitorPlatformId:s.id,recipientId:recipient.id,senderName:s.name||s.id}});
    }
    case 'RejectInvitation': {
      const q=online.get(b.invitorId)?.party;
      if(!q || q.leader!==b.invitorId || !(q.invites.get(s.id)>Date.now())) return deny();
      q.invites.delete(s.id);return ok();
    }
    case 'AcceptInvitation': case 'Join': {
      if(p?.id===b.partyId) return ok();
      const q=parties.get(b.partyId);
      if(!q || queue.busy(s) || q.ticket || q.members.size>=5 || !(q.invites.get(s.id)>Date.now()) || !idle(p)) return deny();
      leave(s); for(const a of parties.values()) a.invites.delete(s.id);
      q.members.set(s.id,s); s.party=q; sync(q); ok();
      for(const m of members(q)) m.emit({push:'MemberJoinedServerCall',body:{partyId:q.id,joinedMemberId:s.id,
        joinedMemberPlatform:'Steam',joinedMemberPlatformId:s.id,memberName:s.name||s.id}});
      return;
    }
    case 'Leave': case 'LeaveParty':
      if(!p || b.partyId && b.partyId!==p.id) return deny();
      ok(); return leave(s);
    case 'Ready':
      if(!p || p.id!==b.PartyId) return deny();
      s.ready=true;return ok('StatusResponse',{StatusCode:0});
    case 'StartUnityMatchmaking':return queue.start(s,b,ok,deny);
    case 'QueryUnityMatchmaking':case 'StopUnityMatchmaking':return queue.query(s,op,b,ok,deny);
    default:return deny();
    }
  }
  return {bind,close,handle};
}
module.exports={coordinator,steamId,persona,endpoint,routes,mm,prefix,match};
