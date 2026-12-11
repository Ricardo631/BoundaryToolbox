'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const totals = new Set('Games Wins Loses Kill Death Headshot Hit Fire KdMultiple1000 KillStreak KillDistance KillInOneLife'.split(' '));
const roles = new Set('UsageCount UsageTime Kill Death Score Level Exp KillInOneLife'.split(' '));
const weapons = new Set('Fire Hit Kill Damage Headshot'.split(' '));
const max = (1n << 63n) - 1n;
function check(ok) { if (!ok) throw Error('Invalid career record or identity'); }
function account(id) {
    // 不规范化大小写，也不把不同游戏 ID 投影到同一个文件名。
    check(typeof id === 'string' && /^[A-Za-z0-9_-]{1,80}$/.test(id) && !/^(con|prn|aux|nul|com[0-9]|lpt[0-9])$/i.test(id));
    return id;
}
function points(data, catalog) {
    check(data && typeof data === 'object' && !Array.isArray(data));
    for (const [key, value] of Object.entries(data)) {
        const i = key.indexOf('_'), metric = key.slice(0,i), id = key.slice(i+1);
        check(i > 0 && (id === 'Career' && totals.has(metric) || id === 'Player' && ['Level','Exp'].includes(metric) ||
            roles.has(metric) && catalog.roles.has(id) || weapons.has(metric) && (catalog.weapons.has(id) || [...catalog.roles.values()].some(role => role?.weaponScope?.has(id)))));
        check(typeof value === 'string' && /^(0|[1-9]\d{0,18})$/.test(value) && BigInt(value) <= max);
    }
}
function store(root, catalog) {
    function safeDir(dir) {
        const stat = fs.lstatSync(dir,{throwIfNoEntry:false});
        if (stat) check(stat.isDirectory() && !stat.isSymbolicLink() && path.relative(dir,fs.realpathSync.native(dir)) === '');
        else safeDir(path.dirname(dir));
    }
    function load(id) {
        const file = path.join(root,account(id)+'.json');
        safeDir(root);
        const stat = fs.lstatSync(file,{throwIfNoEntry:false});
        if (!stat) return {schemaVersion:1,userId:id,datapoints:{},appliedSettlements:[]};
        check(stat.isFile() && !stat.isSymbolicLink() && stat.nlink === 1);
        const doc = JSON.parse(fs.readFileSync(file,'utf8'));
        check(doc.schemaVersion === 1 && doc.userId === id && Array.isArray(doc.appliedSettlements) &&
            doc.appliedSettlements.every(s => typeof s === 'string' && s.length > 0 && s.length <= 200) &&
            new Set(doc.appliedSettlements).size === doc.appliedSettlements.length);
        points(doc.datapoints,catalog);
        return doc;
    }
    function settle(id, match, delta) {
        account(id); check(typeof match === 'string' && /^[A-Za-z0-9:_-]{1,200}$/.test(match)); points(delta,catalog);
        safeDir(root); fs.mkdirSync(root,{recursive:true}); safeDir(root);
        const file = path.join(root,id+'.json'), lock = file+'.lock';
        // 跨进程排他。若进程在提交中被强杀，保留锁并拒绝写入，绝不靠超时抢锁。
        const handle = fs.openSync(lock,'wx'), temp = file+'.'+crypto.randomUUID()+'.tmp';
        try {
            const doc = load(id);
            if (doc.appliedSettlements.includes(match)) return false;
            for (const [key,v] of Object.entries(delta)) {
                const old = BigInt(doc.datapoints[key] || '0'), value = BigInt(v);
                check(!key.startsWith('Level_')); // 绝对等级不是单局增量。
                const next = /^(KdMultiple1000_|KillStreak_|KillDistance_|KillInOneLife_)/.test(key) ?
                    (value > old ? value : old) : old + value;
                check(next <= max); doc.datapoints[key] = String(next);
            }
            doc.appliedSettlements.push(match);
            const fd = fs.openSync(temp,'wx');
            try { fs.writeFileSync(fd,JSON.stringify(doc)+'\n'); fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
            fs.renameSync(temp,file);
            return true;
        } finally { try { fs.rmSync(temp,{force:true}); } finally { fs.closeSync(handle); fs.unlinkSync(lock); } }
    }
    return {load, settle};
}
let instance;
function runtime() {
    return instance ??= store(require('./profile-location.json').careerDir,require('./game/definitionIndex.js').getDefinitionIndex());
}
function settlement(room,body) {
    const id = account(body.player);
    check(room.owner === id && room.loginSession?.connectionId && Object.keys(body).sort().join(',') === 'deaths,kills,outcome,player');
    for (const v of [body.kills,body.deaths]) check(Number.isInteger(v) && v>=0 && v<=2147483647);
    check(['win','loss','unknown'].includes(body.outcome));
    const delta = {Games_Career:'1', Kill_Career:String(body.kills), Death_Career:String(body.deaths)};
    if (body.outcome !== 'unknown') delta[body.outcome === 'win' ? 'Wins_Career' : 'Loses_Career'] = '1';
    runtime().settle(id,[room.run,room.id,id].join(':'),delta);
}
const prefix='/playerdata.PlayerDataClient/';
const writeRoutes=new Set(['AddDataStatisticsInfo','InternalAddDataStatisticsInfo','InternalSetDataStatisticsInfo','InternalBatchAddDataStatisticsInfo'].map(x=>prefix+x));
const record='/eventtracking.EventTracking/Record', get=prefix+'GetDataStatisticsInfo';
function handles(route) { return route === get || route === record || writeRoutes.has(route); }
let schemas;
function rpc(proto,route,socket,bytes) {
    schemas ??= [proto.loadSync('./game/proto/Response/GetDataStatisticsInfoResponse.proto'),
        proto.loadSync('./game/proto/Response/eventtracking.proto')];
    const type = (i,n) => schemas[i].lookupType('ProjectBoundary.'+n);
    let status=0, rows=[];
    try {
        check(bytes.length <= 1048576);
        if (route === get) {
            const id = account(socket.joinAuthenticated && socket.playerId), req = type(0,'CareerGetReq').decode(bytes);
            check(!req.userId || req.userId === id);
            rows = Object.entries(runtime().load(id).datapoints).map(([Key,Value])=>({Key,Value}));
        } else if (route === record) {
            const {events} = type(1,'RecordReq').decode(bytes);
            // 只记录数量，不记录任意 event.data、昵称、凭据或 originId。
            if (process.env.BRT_CAREER_TRACE === '1') console.log('[career] Record events='+events.length+' source=unverified');
        } else {
            if (route === prefix+'AddDataStatisticsInfo') type(0,'CareerAddReq').decode(bytes);
            if (process.env.BRT_CAREER_TRACE === '1') console.log('[career] '+route.slice(prefix.length)+' source=unverified');
            status=403; // 零售增量没有可靠局号；房间适配器是唯一写方。
        }
    } catch { status=400; }
    const out = route === get ? type(0,'GetDataStatisticsInfoResponse') : type(1,'RecordResp');
    return out.encode(out.fromObject({StatusCode:status,Datapoints:rows})).finish();
}
module.exports = { store, handles, rpc, settlement };
