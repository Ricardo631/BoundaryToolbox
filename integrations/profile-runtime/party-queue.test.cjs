'use strict';
const test=require('node:test'),assert=require('node:assert/strict');
const {coordinator}=require('./party.cjs'),{valid}=require('./party-link.cjs');
const ids=Array.from({length:12},(_,i)=>String(76561198000007000n+BigInt(i)));
const config={role:'host',localId:ids[0],address:'127.0.0.1',port:20000,peers:{[ids[1]]:'12'.repeat(32)}};
function harness(opts){
 const core=coordinator({hostId:ids[0],gameServerIP:'127.0.0.1:20001',...opts});
 const events=ids.map(()=>[]),sessions=ids.map((id,i)=>core.bind(id,'',e=>events[i].push(e)));
 const call=(i,op,body)=>{core.handle(sessions[i],{id:1,op,body});return events[i].filter(e=>e.op===op).at(-1);};
 const start=(i,mode='Purge')=>call(i,'StartUnityMatchmaking',{GameMode:mode,Payload:{MatchmakingRequestorUserId:ids[i]}});
 const ticket=i=>events[i].find(e=>e.push==='CreateTicketServerCall').body.ticketId;
 const assigned=i=>events[i].filter(e=>e.push==='QueryTicketServerCall'&&e.body.errorCode===0);
 return {core,events,sessions,call,start,ticket,assigned};
}
test('minimum bounds and invalid launch config',()=>{
 for(const minPlayers of [1,11,2.5,'2',false])assert.throws(()=>valid({...config,minPlayers}));
 for(const gamePort of [0,9000,20000,65536])assert.throws(()=>valid({...config,gamePort}));
 for(const minPlayers of [2,4,10])assert.equal(valid({...config,minPlayers}).minPlayers,minPlayers);
});
test('two independent ready parties reach four without leaking to fifth session',()=>{
 const {call,start,assigned,ticket}=harness({minPlayers:4});
 for(const i of [0,2]){
   const id=call(i,'Create',{}).body.PartyId;
   call(i,'SendInvitation',{partyId:id,recipientId:ids[i+1]});call(i+1,'AcceptInvitation',{partyId:id});
   assert.equal(start(i).error,2);call(i+1,'Ready',{PartyId:id});assert.equal(start(i).error,0);
   if(i===0)assert.equal(assigned(i).length,0);
 }
 assert.equal(ticket(0),ticket(1));assert.notEqual(ticket(0),ticket(2));
 for(let i=0;i<4;i++)assert.equal(assigned(i).length,1);
 assert.equal(assigned(4).length,0);assert.equal(call(4,'QueryUnityMatchmaking',{ticketId:ticket(2),userId:[ids[4]]}).error,2);
});
test('expired ticket cannot query or be claimed after reconnect',async()=>{
 const {call,start,ticket,core,sessions,assigned}=harness({ticketTTL:15});
 start(0);const id=ticket(0);await new Promise(r=>setTimeout(r,30));
 assert.equal(call(0,'QueryUnityMatchmaking',{ticketId:id,userId:[ids[0]]}).error,2);
 core.close(sessions[0]);start(1);assert.equal(assigned(1).length,0);
 const events=[];const fresh=core.bind(ids[0],'',e=>events.push(e));core.handle(fresh,{op:'QueryUnityMatchmaking',id:9,body:{ticketId:id,userId:[ids[0]]}});
 assert.equal(events.at(-1).error,2);
});
