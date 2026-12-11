'use strict';
const assert=require('node:assert/strict'), fs=require('node:fs'), path=require('node:path'), os=require('node:os');
const crypto=require('node:crypto'), {spawn}=require('node:child_process'),{once}=require('node:events');
const {managed,extractRelease}=require('../loadout/fixture-kit.cjs');
const {store}=require('./career.cjs');
const catalog={roles:new Set(['PROBE']),weapons:new Set(['GSW-AR'])}, alice='76561198000003001',bob='76561198000003002';
if (process.argv[2]==='writer') {
    const disk=store(process.argv[3],catalog);
    for(let i=0;;i++) {
        try {disk.settle(alice,process.argv[4],{Kill_Career:'1'});break;}
        catch(e){if(e.code!=='EEXIST'||i===100) throw e;Atomics.wait(new Int32Array(new SharedArrayBuffer(4)),0,0,10);}
    }
} else main().catch(e=>{console.error(e);process.exitCode=1});
async function main(){
    const root=fs.mkdtempSync(path.join(os.tmpdir(),'brt-career-test-'));
    const cwd=process.cwd();
    try {
        const source=extractRelease(root), {appDir,careerDir}=managed(root,source);
        process.chdir(appDir);
        const proto=require(path.join(appDir,'node_modules/protobufjs'));
        const types=proto.loadSync('./game/proto/Response/GetDataStatisticsInfoResponse.proto');
        const point=types.lookupType('ProjectBoundary.PlayerDatapoint');
        for(const [value,wire] of [['5','1005'],['300','10ac02'],['9007199254740993','108180808080808010']])
            assert.equal(Buffer.from(point.encode(point.fromObject({Value:value})).finish()).toString('hex'),wire);
        const events=proto.loadSync('./game/proto/Response/eventtracking.proto');
        const req=events.lookupType('ProjectBoundary.RecordReq').decode(Buffer.from('08071201781a060a016e120164','hex'));
        assert.deepEqual([req.originId,req.events[0].name,req.events[0].data],['x','n','d']);
        const rpc=require(path.join(appDir,'career.cjs'));
        const status=events.lookupType('ProjectBoundary.RecordResp');
        for(const name of ['AddDataStatisticsInfo','InternalAddDataStatisticsInfo','InternalSetDataStatisticsInfo','InternalBatchAddDataStatisticsInfo']){
            const route='/playerdata.PlayerDataClient/'+name;
            assert.ok(rpc.handles(route)); assert.notEqual(status.decode(rpc.rpc(proto,route,{playerId:alice,joinAuthenticated:true},Buffer.alloc(0))).StatusCode,0);
        }
        assert.equal(status.decode(rpc.rpc(proto,'/eventtracking.EventTracking/Record',{},Buffer.from('08071201781a060a016e120164','hex'))).StatusCode,0);
        assert.ok(!fs.existsSync(careerDir));
        const disk=store(careerDir,catalog);
        assert.deepEqual(disk.load(alice).datapoints,{});
        assert.equal(disk.settle(alice,'one',{Games_Career:'1',Kill_Career:'5',KillStreak_Career:'3',UsageCount_PROBE:'1','Fire_GSW-AR':'5'}),true);
        assert.equal(disk.settle(alice,'one',{Kill_Career:'5'}),false);
        assert.deepEqual(disk.load(bob).datapoints,{});
        assert.throws(()=>disk.settle(bob,'bad',{Career_Kill:'5'}));
        assert.throws(()=>disk.settle(bob,'bad',{Fire_UNKNOWN:'1'}));
        assert.throws(()=>disk.load('../other'));
        const jobs=['two','three','three','four'].map(id=>once(spawn(process.execPath,[__filename,'writer',careerDir,id],{windowsHide:true,stdio:'inherit'}),'exit'));
        for(const [code] of await Promise.all(jobs)) assert.equal(code,0);
        assert.equal(disk.load(alice).datapoints.Kill_Career,'8');
        disk.settle(alice,'five',{KillStreak_Career:'1'}); assert.equal(disk.load(alice).datapoints.KillStreak_Career,'3');
        const bFile=path.join(careerDir,bob+'.json');
        for(const broken of ['invalid','{"schemaVersion":1}',JSON.stringify({...disk.load(alice),userId:bob,datapoints:{Kill_Career:5}})]){
            fs.writeFileSync(bFile,broken); assert.throws(()=>disk.load(bob)); assert.throws(()=>disk.settle(bob,'six',{Games_Career:'1'})); assert.equal(fs.readFileSync(bFile,'utf8'),broken);
        }
        fs.unlinkSync(bFile);
        const key=crypto.randomBytes(32), secret=crypto.randomBytes(32), run=crypto.randomUUID(), choice=crypto.randomUUID();
        const verifier=crypto.createHash('sha256').update(secret).digest('hex');
        const signature=crypto.createHmac('sha256',key).update(['brt-local-room-v1',run,choice,alice,verifier].join('\n')).digest('hex');
        let handler,live=true;
        const register=require(path.join(appDir,'room-spawn.cjs')).installRoomSpawn({post:(route,fn)=>handler=fn},()=>require(path.join(appDir,'game/loadoutStore.js')).getLoadoutStore(),()=>{},undefined,key.toString('hex'));
        assert.ok(register(choice,alice,{owner:alice,verifier,signature},run,()=>live));
        function call(op,body,token=secret.toString('hex')){
            let code=200;
            handler({headers:{authorization:'Bearer '+token},socket:{remoteAddress:'127.0.0.1'},params:{op,room:'pve-'+choice},body},
                {set(){},status(n){code=n;return this},json(){},end(){}});
            return code;
        }
        const final={player:alice,kills:5,deaths:2,outcome:'win'};
        assert.notEqual(call('career-settle',final),204);
        assert.equal(call('session-menu',{connectionId:crypto.randomUUID(),previousConnectionId:null,authenticatedSteamId:alice}),200);
        assert.equal(call('career-settle',final,'0'.repeat(64)),403);
        assert.equal(call('career-settle',{...final,player:bob}),403);
        assert.equal(call('career-settle',final),204);
        assert.equal(call('career-settle',final),204);
        assert.deepEqual([disk.load(alice).datapoints.Games_Career,disk.load(alice).datapoints.Wins_Career,disk.load(alice).datapoints.Death_Career],['2','1','2']);
        live=false; assert.equal(call('career-settle',final),403);
        console.log('PASS: retail wire bytes, event mapping, untrusted writers, isolated accounts, concurrent processes, restart/replay, corruption, authenticated local room settlement');
    } finally {process.chdir(cwd);fs.rmSync(root,{recursive:true,force:true});}
}
