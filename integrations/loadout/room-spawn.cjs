'use strict';
const crypto = require('node:crypto');
const { scopes, checkedParts, priorFor, decodeSaved } = require('./spawn-parts.cjs');
const receiverCatalog = require('./receiver-main.json');

const roles = new Set(['PEACE', 'PROBE', 'FIXER', 'SNIPER', 'FORT', 'SPIKE']);
const roomId = /^[A-Za-z0-9_-]{1,80}$/;
const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/i;
function fail(status, code) { const error = new Error(code); error.status = status; throw error; }
function shape(value, keys) {
    if (!value || typeof value !== 'object' || Array.isArray(value) ||
        Object.keys(value).length !== keys.length || !keys.every(k => Object.hasOwn(value, k))) fail(400, 'invalid-fields');
}
function account(value) {
    if (typeof value !== 'string' || !/^76561\d{12}$/.test(value)) return false;
    const number = BigInt(value);
    return number > 76561197960265728n && number <= 76561202255233023n;
}

const nameKey = value => typeof value === 'string' ? value.toLowerCase() : '';

function rememberReceiverSelection(role, id, original, merged, type) {
    const input = type.decode(original).WeaponArchive?.Skin?.SkinInfo;
    // 仅改枪饰、准星或部件时，原始 protobuf 中没有整枪颜色字段。
    if (!input || !Object.hasOwn(input, 'Id')) return;
    const value = type.decode(merged).WeaponArchive?.Skin?.SkinInfo;
    const colors = { ...role._explicitReceiverColors };
    if (input.Id && nameKey(input.Id) !== 'none' && value?.Type && nameKey(input.Id) === nameKey(value.Id))
        colors[id] = [value.Type, value.Id];
    else delete colors[id];
    role._explicitReceiverColors = colors;
}

function receiverAppearance(index, id, skin, factory, explicitColor) {
    // 只有同一枪档案实际保存套装和涂装时才申请更换机匣材质。
    const look = skin?.SkinInfo;
    if (!look || !Object.hasOwn(look, 'Type') || !Object.hasOwn(look, 'Id')) return;
    // 老写入器给未改整枪的存档补了出厂外观。它与手选出厂色同值，交给原生默认机匣。
    const recorded = Array.isArray(explicitColor) && nameKey(explicitColor[0]) === nameKey(look.Type) &&
        nameKey(explicitColor[1]) === nameKey(look.Id);
    if (!recorded && nameKey(look.Type) === nameKey(factory?.SkinInfo?.Type) &&
        nameKey(look.Id) === nameKey(factory?.SkinInfo?.Id)) return;
    const base = index.resolveBaseWeaponId(id);
    if (!Object.hasOwn(receiverCatalog.weapons, base)) return;
    const gun = receiverCatalog.weapons[base];
    const suitId = gun.suits.find(s => nameKey(s) === nameKey(look.Type));
    if (!suitId) return;
    const suit = receiverCatalog.suits[suitId];
    const paintId = Object.keys(suit.paints).find(p => nameKey(p) === nameKey(look.Id));
    if (!paintId) return;
    return { WeaponPartID: gun.part, WeaponPartSkinID: suit.skin, WeaponPartSkinPaintingID: suit.paints[paintId] };
}

function weapon(store, type, role, data, selected) {
    if (selected === 'None') return { WeaponID: 'None', WeaponPartSlotTypeArray: [], WeaponPartConfigs: [] };
    const id = store.nativeWeaponId(role, selected);
    if (typeof selected !== 'string' || !id) fail(422, 'weapon-outside-selected-role');
    const stock = decodeSaved(store, type, store.buildDefaultWeaponArchiveRaw(role, id), role, id);
    const parts = checkedParts(store, id, stock.WeaponArchive.Parts);
    if (parts.size !== scopes.length) fail(409, 'incomplete-retail-parts');
    // 出厂表只补齐从未修改的槽，同枪明确卸下也是有效选择。
    const saved = priorFor(store, data, role, id);
    let appearance = stock.WeaponArchive.Skin;
    let receiver;
    if (saved !== null) {
        const source = decodeSaved(store, type, saved, role, id);
        for (const part of source.WeaponArchive.Parts) parts.set(part.SlotId, part);
        appearance = source.WeaponArchive.Skin || appearance;
        receiver = receiverAppearance(store.getRoleDefinition(role).index, id, source.WeaponArchive.Skin,
            stock.WeaponArchive.Skin, data._explicitReceiverColors?.[id]);
    }
    const slots = [...parts.keys()].sort((a, b) => a - b);
    const compact = value => typeof value === 'string' && value ? value : 'None';
    const view = item => ({ SkinItem:compact(item?.Info?.Type ?? item?.SkinInfo?.Type),
        PaintItem:compact(item?.Info?.Id ?? item?.SkinInfo?.Id), SpecialSlot:compact(item?.SpecialSlot),
        Ornament:compact(item?.Ornament ?? item?.WeaponOrnament) });
    const result = { WeaponID: id, OrnamentID: compact(appearance?.WeaponOrnament), ArchiveAppearance:view(appearance),
        WeaponPartSlotTypeArray: slots, WeaponPartConfigs: slots.map(key => {
            const row = parts.get(key), look = view(row.Ornament);
            return { WeaponPartID:compact(row.PartId), WeaponPartSkinID:look.SkinItem, WeaponPartSpecialSkinID:look.SpecialSlot,
                WeaponPartSkinPaintingID:look.PaintItem, ArchiveOrnament:look.Ornament };
        }) };
    if (receiver) result.ReceiverMainAppearance = receiver;
    // 原生 protobuf 没有 WeaponClassID；结构化存档若明确提供才发布，其他情况由当前实际武器保留。
    const legacy = data.loadoutSnapshot?.weaponConfigs?.[id];
    const knownClass = legacy?.weaponClassId ?? legacy?.WeaponClassID;
    if (knownClass !== undefined) {
        if (typeof knownClass !== 'string' || !/^[A-Za-z0-9_-]{1,128}$/.test(knownClass)) fail(409,'invalid-saved-class-id');
        result.WeaponClassID = knownClass;
    }
    return result;
}

function playerRoles(store, player, localOwner, remote) {
    let document = remote === undefined ? store.load(player) : remote;
    if (document === null && localOwner === player) {
        // 已登录的本机房主可能从未改装；只有确实不存在的个人档才能使用只读出厂装备。
        try {
            if (!require('node:fs').lstatSync(store._playerPath(player), {throwIfNoEntry:false}))
                document = {playerId:player, roles:{}};
        } catch { /* 读取错误仍按原行为拒绝。 */ }
    }
    if (!document || document.playerId !== player || !document.roles) fail(404, 'player-profile-missing');
    if (typeof document.roles !== 'object' || Array.isArray(document.roles)) fail(409, 'invalid-saved-role');
    const result = new Map();
    for (const [name, data] of Object.entries(document.roles)) {
        const role = name.toUpperCase();
        if (!roles.has(role)) continue;
        if (result.has(role) || !data || typeof data !== 'object' || Array.isArray(data))
            fail(409, 'invalid-saved-role');
        result.set(role, data);
    }
    // 已认证的个人档只保存编辑过的干员；其余人用各自原厂装备，不能从别的玩家补。
    for (const role of roles) if (!result.has(role)) result.set(role, {});
    return result;
}

function normalizedEquipment(store, role, data) {
    const effective = store.getNormalizedRoleData(role, data);
    for (const key of ['leftPylon', 'rightPylon', 'mobilityModule', 'meleeWeapon']) {
        const actual = store.toFlatItemId(data[key], null);
        if (actual === null || actual === 'None') continue;
        const scoped = key === 'meleeWeapon' ?
            (store.getRoleDefinition(role).role.meleeWeaponScope.has(actual) ? actual : null) :
            store.scopedEquipmentId(role, key, actual);
        if (!scoped || effective[key] !== scoped) fail(409, 'invalid-saved-equipment');
    }
    return effective;
}

// 只投递本人明确保存的角色外观。缺少字段与选择「卸下」在原作档案里含义不同。
function characterAppearance(store, role, data) {
    const { role:definition } = store.getRoleDefinition(role);
    const result = {};
    if (['_skinData','_skinToken','_ornamentId'].some(key => Object.hasOwn(data, key))) {
        const suit = store.getNativeRoleSkinConfig(role, data).Suit;
        const legacy = role === 'PEACE' && suit.SkinItem === 'PEACE_TOK-DOS-01';
        if (!legacy && !definition.spaceSuitSkinScope.has(suit.SkinItem)) fail(409, 'invalid-saved-character-suit');
        const raw = suit.PaintItem || '';
        const paint = legacy ? (raw === '' || raw === 'None' || raw === suit.SkinItem + '_PTOriginal' ? raw : null)
            : require('./role-paint-scope.cjs').canonicalCharacterPaint(suit.SkinItem, raw);
        // 老版本允许所有同前缀且属于角色涂装类型的值。仅对这种已经落盘的旧值跳过配色，保留原始档案和当次其余装备。
        const staleLegacyPaint = paint === null && raw.startsWith(suit.SkinItem + '_') &&
            store.getRoleDefinition(role).index.getItemType(raw) === 'EPBItemType::CharacterSuitePainting';
        if (paint === null && !staleLegacyPaint) fail(409, 'invalid-saved-character-paint');
        result.SpacesuitID = suit.SkinItem;
        result.SpacesuitSkinPaintingID = paint || 'None';
    }
    for (const [key, field, scope] of [['_armBadgeId','ArmBadgeID','armBadgeScope'],
                                      ['_headAccessoryId','HeadAccessoryID','headAccessoryScope']]) {
        if (!Object.hasOwn(data, key)) continue;
        const value = data[key] === '' ? 'None' : data[key];
        if (typeof value !== 'string' || (value !== 'None' && !definition[scope].has(value)))
            fail(409, 'invalid-saved-character-accessory');
        result[field] = value;
    }
    return Object.keys(result).length ? result : undefined;
}

// 选角使用的六个槽按游戏 EPBCharacterSlotType 排列，与档案写入的操作编号不同。
const menuSlots = ['primaryWeapon', 'secondaryWeapon', 'leftPylon', 'rightPylon', 'meleeWeapon', 'mobilityModule'];
function initialMenu(store, player, localOwner, remote) {
    const entries = [];
    for (const [role, data] of playerRoles(store, player, localOwner, remote)) {
        const effective = normalizedEquipment(store, role, data);
        const inventory = menuSlots.map(key => effective[key]);
        if (inventory.some(id => typeof id !== 'string' || !id.length)) fail(409, 'invalid-role-menu');
        entries.push({ CharacterID:role, InventoryItems:inventory });
    }
    return entries;
}

function spawnSelection(input) {
    const saved = input != null && !Object.hasOwn(input, 'primary') && !Object.hasOwn(input, 'secondary');
    shape(input, saved ? ['role'] : ['role', 'primary', 'secondary']);
    if (typeof input.role !== 'string' || !roles.has(input.role.toUpperCase())) fail(422, 'invalid-selected-role');
    const role = input.role.toUpperCase();
    if (saved) return {mode:'saved', role};
    if (typeof input.primary !== 'string' || typeof input.secondary !== 'string') fail(422, 'weapon-outside-selected-role');
    return {mode:'chosen', role, primary:input.primary, secondary:input.secondary};
}

function savedWeapon(store, role, data, effective, key) {
    if (Object.hasOwn(data, key)) {
        const raw = store.toFlatItemId(data[key], null);
        const id = raw === 'None' ? raw : store.nativeWeaponId(role, raw);
        // 档案存在但不属于这个干员时，不能用正常化器补的原厂枪冒充读档成功。
        if (!id || effective[key] !== id) fail(409, 'invalid-saved-weapon-slot');
    }
    return effective[key];
}

function selectedLoadout(store, type, player, selection, localOwner, remote) {
    const role = selection.role;
    const data = playerRoles(store, player, localOwner, remote).get(role);
    if (!data) fail(409, 'selected-role-not-uniquely-saved');
    const effective = normalizedEquipment(store, role, data);
    try {
        const character = characterAppearance(store, role, data);
        return { CharacterID: role, ...(character ? { CharacterData:character } : {}),
            FirstWeaponPartData: weapon(store, type, role, data, selection.mode === 'saved' ?
                savedWeapon(store, role, data, effective, 'primaryWeapon') : selection.primary),
            SecondWeaponPartData: weapon(store, type, role, data, selection.mode === 'saved' ?
                savedWeapon(store, role, data, effective, 'secondaryWeapon') : selection.secondary),
            LeftLauncherData: { ID: effective.leftPylon }, RightLauncherData: { ID: effective.rightPylon },
            MobilityModuleData: { MobilityModuleID: effective.mobilityModule }, MeleeWeaponData: { ID: effective.meleeWeapon } };
    } catch (error) {
        if (error.status) throw error;
        fail(409, 'invalid-saved-weapon-config');
    }
}

// 普通专服应用使用各自的房间密钥。旧大厅票据、客户端提供的玩家 ID 和公共 REST 不参与出生认证。
function installRoomSpawn(app, getStore, type, configured = process.env.BRT_SPAWN_ROOMS,
    signer = process.env.BRT_PROFILE_ROOM_SIGNER) {
    delete process.env.BRT_PROFILE_ROOM_SIGNER;
    const signingKey = typeof signer === 'string' && /^[a-f0-9]{64}$/.test(signer) ? Buffer.from(signer, 'hex') : null;
    const definitions = configured ? JSON.parse(configured) : {};
    if (!definitions || typeof definitions !== 'object' || Array.isArray(definitions) ||
        (configured && !Object.keys(definitions).length) || Object.keys(definitions).length > 64) throw Error('Invalid BRT spawn rooms');
    const digest = key => crypto.createHash('sha256').update(Buffer.from(key, 'hex')).digest();
    const rooms = new Map(), distinct = new Set();
    let reservedId;
    if(process.env.BRT_PARTY_CONFIG){
        try{const configuredParty=JSON.parse(process.env.BRT_PARTY_CONFIG);if(configuredParty.role==='host')reservedId=configuredParty.staticRoom;}catch{}
    }
    for (const [id, secret] of Object.entries(definitions)) {
        if (!roomId.test(id) || typeof secret !== 'string' || !/^[0-9a-f]{64}$/.test(secret) || distinct.has(secret))
            throw Error('Invalid or reused BRT room credential');
        rooms.set(id, { reserved:id===reservedId,verifier:digest(secret), sessions:new Map(), accounts:new Map() });
        distinct.add(secret);
    }
    // 本机菜单只有一个正在交接或游玩的专服。登记来自大厅控制连接，HTTP 没有登记接口。
    let local;
    const peers=new Map(), challenges=new Map(), witnesses=new Map();
    let witness;
    // 固定专服可先于大厅或房客启动。每次请求复核签名回执与启动器存活状态，
    // 不复用自动匹配的 local 槽，也不把房间 bearer 写到回执。
    const fixed = new Map();
    const fs = require('node:fs'), path = require('node:path');
    const lease = path.basename(path.dirname(__dirname)) === 'apps' &&
        require('./native-menu.cjs').roomFileFor(__dirname);
    const paired = new Set();
    function fixedRoom(id) {
        if (!lease || typeof id !== 'string' || !id.startsWith('pve-') || !uuid.test(id.slice(4))) return;
        const cached = fixed.get(id);
        try {
            const file = path.join(path.dirname(lease), 'fixed-' + id.slice(4) + '.json');
            const info = fs.lstatSync(file);
            if (!info.isFile() || info.nlink !== 1 || info.size > 1024 || !signingKey) throw Error();
            const {pid, owner, verifier, signature} = JSON.parse(fs.readFileSync(file, 'utf8'));
            if (!Number.isSafeInteger(pid) || pid <= 0 || pid > 0xffffffff || !account(owner) ||
                owner !== process.env.BRT_PARTY_OWNER || !/^[a-f0-9]{64}$/.test(verifier) ||
                !/^[a-f0-9]{64}$/.test(signature)) throw Error();
            const run = 'fixed-v1:' + pid;
            const mac = crypto.createHmac('sha256', signingKey)
                .update(['brt-local-room-v1',run,id.slice(4),owner,verifier].join('\n')).digest();
            if (!crypto.timingSafeEqual(mac, Buffer.from(signature,'hex'))) throw Error();
            process.kill(pid, 0);
            if (cached) {
                if (cached.signature !== signature) throw Error();
                return cached;
            }
            const room = {id, run, owner, signature, verifier:Buffer.from(verifier,'hex'), fixed:true,
                members:new Set([owner]), sessions:new Map(), accounts:new Map(), logins:new Map(),
                challenges:new Map(), witnesses:new Map()};
            fixed.set(id,room);
            room.timer = setInterval(() => fixedRoom(id), 1000).unref();
            trace(room,'room-registered');
            return room;
        } catch {
            if (cached) {
                clearInterval(cached.timer);
                fixed.delete(id);
                trace(cached,'room-retired');
            }
        }
    }
    app.post('/api/brt/v1/party/witness',(req,res)=>{
        const {roomId:id,connectionId:key}=req.body??{};
        if(!['127.0.0.1','::1','::ffff:127.0.0.1'].includes(req.socket.remoteAddress)||typeof id!=='string'||!id.startsWith('pve-')||!uuid.test(id.slice(4))||!uuid.test(key))return res.status(403).end();
        const hosted = fixedRoom(id);
        if (hosted) return res.status(registerLocal.prove(hosted.owner,id,key) ? 204 : 403).end();
        if (!witness) return res.status(403).end();
        try{witness(id,key);res.status(204).end();}catch{res.status(403).end();}
    });
    function exportSnapshot(player) {
        if(!account(player))fail(403,'invalid-player');
        const store=getStore(), file=store._playerPath(player);
        const stat=require('node:fs').lstatSync(file,{throwIfNoEntry:false});
        if(stat && (!stat.isFile()||stat.size>262144||stat.nlink!==1))fail(409,'invalid-profile');
        const doc=store.load(player);
        if(doc===null && stat || doc && doc.playerId!==player)fail(409,'invalid-profile');
        return validate(player,{playerId:player,roles:doc?.roles??{}});
    }
    function validate(player,doc) {
        shape(doc,['playerId','roles']);if(doc.playerId!==player||!account(player))fail(403,'wrong-player');
        const bytes=JSON.stringify(doc);if(Buffer.byteLength(bytes)>262144)fail(413,'snapshot-limit');
        let nodes=0;
        function check(v,depth){
            if(++nodes>8192||depth>12)fail(400,'snapshot-complexity');
            if(v && typeof v==='object')for(const [k,value] of Object.entries(v)){
                if(['__proto__','constructor','prototype'].includes(k)||k.length>128)fail(400,'snapshot-key');
                check(value,depth+1);
            }
        }
        const copy=JSON.parse(bytes);check(copy,0);
        if(!copy.roles || typeof copy.roles!=='object'||Array.isArray(copy.roles)||Object.keys(copy.roles).length>6 ||
            Object.keys(copy.roles).some(k=>!roles.has(k.toUpperCase())))fail(400,'invalid-roles');
        const store=getStore();
        for(const [k,data] of playerRoles(store,player,null,copy)){
            selectedLoadout(store,type(),player,{mode:'saved',role:k},null,copy);
            for(const [gun,raw] of Object.entries(data._weaponArchives??{})){
                const id=store.nativeWeaponId(k,gun);if(!id)fail(409,'invalid-saved-weapon');
                decodeSaved(store,type(),raw,k,id);
            }
        }
        return copy;
    }
    function remote(room,player){
        if(!room.members)return undefined;
        if(!room.members.has(player))fail(403,'wrong-local-player');
        if(player===room.owner)return undefined;
        if(!peers.has(player))fail(403,'peer-offline');
        return peers.get(player);
    }
    function retire() {
        if (!local) return;
        clearInterval(local.timer);
        challenges.clear();witnesses.clear();local.sessions.clear(); local.accounts.clear();
        if(local.members)for(const id of local.members)peers.delete(id);
        local = undefined;
    }
    function current() {
        if (local) {
            try { if (!local.live()) retire(); } catch { retire(); }
        }
        return local;
    }
    function trace(room, event, life) {
        if (room?.owner) console.log((room.fixed ? '[FIXED-SPAWN] ' : '[PVE-SPAWN] ') + JSON.stringify({run:room.run,choice:room.id.slice(4), event, life}));
    }
    function registerLocal(choice, owner, proof, run, live) {
        if (!uuid.test(choice) || !account(owner) || owner !== proof?.owner || typeof proof.verifier !== 'string' ||
            !/^[0-9a-f]{64}$/.test(proof.verifier) || !signingKey || !uuid.test(run) ||
            typeof proof.signature !== 'string' || !/^[0-9a-f]{64}$/.test(proof.signature) || typeof live !== 'function') return false;
        const ids=proof.members;
        if(ids!==undefined && (!Array.isArray(ids)||ids.length<2||ids.length>10||ids.some((v,i)=>!account(v)||i>0&&ids[i-1]>=v||v!==owner&&!peers.has(v))))return false;
        const fields=ids?['brt-shared-room-v1',run,choice,owner,proof.verifier,ids.join(',')]:['brt-local-room-v1',run,choice,owner,proof.verifier];
        const mac = crypto.createHmac('sha256', signingKey).update(fields.join('\n')).digest();
        if (!crypto.timingSafeEqual(mac,Buffer.from(proof.signature,'hex')) || !live()) return false;
        const id = 'pve-' + choice;
        if (rooms.has(id)) return false;
        if (current()?.id === id || ids && current()) return false;
        retire();
        local = { id, run, owner, members:ids && new Set(ids), logins:new Map(), verifier:Buffer.from(proof.verifier,'hex'), sessions:new Map(), accounts:new Map(), live,
            timer:setInterval(current, 1000).unref() };
        trace(local, 'room-registered');
        return true;
    }
    const cutoff = 2 * 60 * 60 * 1000;
    app.post('/api/brt/v1/rooms/:room/spawn/:op', (req, res) => {
        res.set('Cache-Control', 'no-store');
        let room;
        try {
            const supplied = /^Bearer ([0-9a-f]{64})$/.exec(req.headers.authorization || '');
            if (!['127.0.0.1', '::1', '::ffff:127.0.0.1'].includes(req.socket.remoteAddress) || !supplied) fail(403, 'room-auth-required');
            const configuredRoom=rooms.get(req.params.room);
            room = local?.id===req.params.room ? current() : configuredRoom?.reserved ? undefined : configuredRoom ?? fixedRoom(req.params.room);
            if (!room && req.params.room.startsWith('pve-')) console.warn('[SPAWN] room-unregistered');
            if (!room || !crypto.timingSafeEqual(room.verifier, digest(supplied[1]))) fail(403, 'room-auth-required');
            const now = Date.now(), body = req.body;
            const pending = room.challenges ?? challenges, proven = room.witnesses ?? witnesses;
            function admitted(id) {
                if(room.members && proven.get(id)!==body.connectionId)fail(403,'game-connection-not-proven');
                if(!room.owner || (room.members ? !room.members.has(id) : room.owner!==id))fail(403,'wrong-local-player');
                return remote(room,id);
            }
            function login(id) {
                let entry=room.logins.get(id);if(!entry){entry={};room.logins.set(id,entry);}
                return entry;
            }
            function drop(key, member) {
                room.sessions.delete(key);
                if (room.accounts.get(member.player) === key) room.accounts.delete(member.player);
            }
            for (const [key, member] of room.sessions) if (now - member.touched > cutoff) drop(key, member);
            switch (req.params.op) {
            case 'challenge': {
                shape(body,['connectionId','authenticatedSteamId']);
                const id=body.authenticatedSteamId,key=body.connectionId;
                // 配对名单只允许发起挑战；取得快照仍需通过 PSK 和连接证明。
                if (room.fixed && account(id) && uuid.test(key) && paired.has(id)) room.members.add(id);
                if(!room.members?.has(id)||!uuid.test(key))fail(403,'not-a-shared-member');
                if(proven.get(id)===key)return res.json({verified:true});
                for(const [k,v] of pending)if(v.until<=now)pending.delete(k);
                if(pending.size>=32 && !pending.has(key))fail(429,'challenge-limit');
                const old=pending.get(key);if(old && old.id!==id)fail(403,'wrong-member');
                if(!old)pending.set(key,{id,until:now+30000});
                return res.json({verified:false});
            }
            case 'career-settle': {
                if (!room.owner || (!room.fixed && room !== current()) || room.owner !== body?.player || room.members && (!room.members.has(room.owner)||proven.get(room.owner)!==body?.connectionId)) fail(403, 'wrong-local-player');
                const {connectionId,...record}=body;
                if(!room.members && connectionId!==undefined)fail(400,'invalid-career-fields');
                require('./career.cjs').settlement({...room,loginSession:room.logins.get(room.owner)?.session},record);
                return res.status(204).end();
            }
            case 'birth-plan': {
                shape(body, ['connectionId', 'authenticatedSteamId', 'life', 'selection']);
                const player=body.authenticatedSteamId,snapshotDoc=admitted(player);
                if (!uuid.test(body.connectionId) || !Number.isSafeInteger(body.life) || body.life < 1)
                    fail(400, 'invalid-birth-request');
                const selected = spawnSelection(body.selection);
                const loadout = selectedLoadout(getStore(), type(), player, selected, room.owner, snapshotDoc);
                if (room.fixed) trace(room,'birth-plan-returned',body.life);
                return res.json({ version:1, roomId:room.id, connectionId:body.connectionId,
                    authenticatedSteamId:player, life:body.life, loadout });
            }
            case 'session-menu': {
                shape(body, ['connectionId', 'previousConnectionId', 'authenticatedSteamId']);
                const player=body.authenticatedSteamId,snapshotDoc=admitted(player),state=login(player);
                const { connectionId, previousConnectionId } = body;
                if (!uuid.test(connectionId) || (previousConnectionId !== null && !uuid.test(previousConnectionId)) ||
                    previousConnectionId === connectionId) fail(400, 'invalid-login-request');
                const previous = state.session;
                const active = room.sessions.get(room.accounts.get(player));
                if (previous && previous.connectionId === connectionId) {
                    if (previous.previousConnectionId !== previousConnectionId || previous.applied) fail(409, 'initial-menu-already-used');
                    return res.json(previous.snapshot);
                }
                if (previous ? previous.connectionId !== previousConnectionId :
                    previousConnectionId !== null || state.sent || active?.menu || active?.life)
                    fail(409, 'login-connection-mismatch');
                const roles = initialMenu(getStore(), player, room.owner,snapshotDoc);
                const snapshot = {version:1, roomId:room.id, connectionId, authenticatedSteamId:player, roles};
                state.session = {connectionId, previousConnectionId, applied:false, snapshot};
                state.sent = true;
                return res.json(snapshot);
            }
            case 'session-menu-applied': {
                shape(body, ['connectionId', 'authenticatedSteamId']);
                const player=body.authenticatedSteamId,snapshotDoc=admitted(player),state=login(player);
                if (!uuid.test(body.connectionId)) fail(400, 'invalid-login-request');
                if (!state.session || state.session.connectionId !== body.connectionId)
                    fail(409, 'login-connection-mismatch');
                state.session.applied = true;
                delete state.session.snapshot;
                return res.status(204).end();
            }
            case 'login-menu': {
                shape(body, ['connectionId', 'authenticatedSteamId']);
                const player=body.authenticatedSteamId,snapshotDoc=admitted(player),state=login(player);
                if (!uuid.test(body.connectionId)) fail(400, 'invalid-login-request');
                const active = room.sessions.get(room.accounts.get(player));
                if (state.sent || active?.menu || active?.life) fail(409, 'initial-menu-already-used');
                const roles = initialMenu(getStore(), player, room.owner,snapshotDoc);
                state.sent = true;
                return res.json({version:1, roomId:room.id, connectionId:body.connectionId,
                    authenticatedSteamId:player, roles});
            }
            case 'admit': {
                shape(body, ['connectionId', 'authenticatedSteamId']);
                if (!uuid.test(body.connectionId) || !account(body.authenticatedSteamId)) fail(400, 'invalid-authenticated-member');
                if (room.owner) admitted(body.authenticatedSteamId);
                const old = room.sessions.get(body.connectionId);
                if (old && (old.player !== body.authenticatedSteamId || old.closed)) fail(409, 'connection-already-bound');
                if (old) { old.touched = now; break; }
                if (room.sessions.size >= 1024) fail(503, 'room-member-limit');
                const previous = room.sessions.get(room.accounts.get(body.authenticatedSteamId));
                if (previous) previous.closed = true;
                room.sessions.set(body.connectionId, {player:body.authenticatedSteamId, touched:now, closed:false, life:0});
                room.accounts.set(body.authenticatedSteamId, body.connectionId);
                trace(room, 'member-admitted');
                break;
            }
            case 'menu':
            case 'leave':
            case 'prepare': {
                const leave = req.params.op === 'leave';
                shape(body, req.params.op === 'prepare' ? ['connectionId', 'life', 'selection'] : ['connectionId']);
                const member = room.sessions.get(body.connectionId);
                if (!member || member.closed || room.accounts.get(member.player) !== body.connectionId) fail(403, 'inactive-member');
                if(room.members && proven.get(member.player)!==body.connectionId)fail(403,'inactive-member');
                const remoteDoc=remote(room,member.player);
                member.touched = now;
                if (leave) { member.closed = true; room.accounts.delete(member.player); break; }
                if (req.params.op === 'menu') {
                    if (member.life !== 0) fail(409, 'first-menu-closed');
                    if (!member.menu) {
                        member.menu = { version:1, roomId:req.params.room, connectionId:body.connectionId,
                            authenticatedSteamId:member.player, roles:initialMenu(getStore(), member.player, room.owner,remoteDoc) };
                        trace(room, 'menu-read');
                    }
                    return res.json(member.menu);
                }
                if (!Number.isSafeInteger(body.life) || body.life < 1) fail(400, 'invalid-life');
                const selected = spawnSelection(body.selection);
                const signature = JSON.stringify(selected);
                const deliver = value => {
                    if (room.owner) res.once('finish', () => {
                        if (!member.closed && (local === room || fixed.get(room.id) === room) && (member.sentLife || 0) < value.life) {
                            member.sentLife = value.life; trace(room, 'loadout-returned', value.life);
                        }
                    });
                    return res.json(value);
                };
                if (body.life === member.life && member.signature === signature) return deliver(member.output);
                if (body.life !== member.life + 1) fail(409, 'stale-or-conflicting-life');
                const loadout = selectedLoadout(getStore(), type(), member.player, selected, room.owner,remoteDoc);
                const result = { version:1, roomId:req.params.room, connectionId:body.connectionId,
                    authenticatedSteamId:member.player, life:body.life, loadout };
                member.signature = signature;
                member.life = body.life;
                member.output = result;
                return deliver(result);
            }
            default: fail(404, 'unknown-operation');
            }
            return res.status(204).end();
        } catch (error) {
            if (room?.fixed) {
                const reason = error.status ? error.message : 'spawn-service-failed';
                trace(room, ['birth-plan','prepare','session-menu'].includes(req.params.op)
                    ? 'loadout-unavailable:' + reason : 'rejected:' + reason);
            }
            return res.status(error.status || 500).json({ error: error.status ? error.message : 'spawn-service-failed' });
        }
    });
    // 这条原生 RPC 返回可用装备目录，无配件、槽位占用或出生回执。
    let matchCatalogTypes;
    registerLocal.matchCatalog = (socket, request, protobuf) => {
        const room = current();
        const owner = room?.owner;
        const loopback = ip => ip === '127.0.0.1' || ip === '::ffff:127.0.0.1' || ip === '::1';
        if (!owner || socket?.joinAuthenticated !== true || socket.playerId !== owner || !loopback(socket.localAddress) ||
            !loopback(socket.remoteAddress) || !request || request.length > 128) return null;
        if (!matchCatalogTypes) {
            const schema = protobuf.parse(`syntax = "proto3";
                message MatchCatalogRequest { string userId = 1; }
                message RoleItems { string characterId = 1; repeated string pods = 2;
                    repeated string mobility = 3; repeated string melee = 4; repeated string weapons = 5; }
                message MatchCatalogResponse { string userId = 1; repeated RoleItems equipment = 2; }`).root;
            matchCatalogTypes = [schema.lookupType('MatchCatalogRequest'), schema.lookupType('MatchCatalogResponse')];
        }
        const [input, output] = matchCatalogTypes;
        try { if (input.decode(request).userId !== owner) return null; }
        catch { return null; }
        const store = getStore(), equipment = [];
        for (const role of roles) {
            const def = store.getRoleDefinition(role).role;
            if (!def) return null;
            equipment.push({ characterId:role, pods:[...def.podScope], mobility:[...def.mobilityScope],
                melee:[...def.meleeWeaponScope], weapons:[...def.weaponScope] });
        }
        // 普通本机房使用和原生 QueryAssets 一致的全解锁目录。原作另有一个语义未确定的数字字段，保留零值。
        return Buffer.from(output.encode({userId:owner, equipment}).finish());
    };
    registerLocal.reserveStatic=id=>{
        const room=rooms.get(id);if(!room)throw Error('Static room credential not configured');
        room.reserved=true;
    };
    registerLocal.startStatic=(id,owner,ids,address,signal)=>{
        const room=rooms.get(id);
        if(!room?.reserved || current()||ids.some(p=>p!==owner&&!peers.has(p)))throw Error('Static room not available');
        const until=Date.now()+cutoff;
        local={id,owner,run:crypto.randomUUID(),verifier:room.verifier,members:new Set(ids),logins:new Map(),accounts:new Map(),sessions:new Map(),
            live:()=>!signal.aborted && Date.now()<until, timer:setInterval(current,1000).unref()};
        return address;
    };
    registerLocal.pairFixed=ids=>{for (const id of ids) if (account(id)) paired.add(id);};
    registerLocal.setWitness=fn=>{witness=fn;};
    registerLocal.prove=(id,roomId,connectionId)=>{
        const room=local?.id===roomId ? current() : fixedRoom(roomId);
        const queue=room?.challenges ?? challenges, pending=queue.get(connectionId);
        if(room?.id!==roomId || (room.fixed && id!==room.owner && !peers.has(id)) || !room.members?.has(id) || !pending || pending.id!==id || pending.until<=Date.now())return false;
        queue.delete(connectionId);(room.witnesses ?? witnesses).set(id,connectionId);return true;
    };
    registerLocal.exportSnapshot=exportSnapshot;
    registerLocal.sync=(id,doc)=>peers.set(id,validate(id,doc));
    registerLocal.forget=id=>{
        peers.delete(id);witnesses.delete(id);for(const [key,v] of challenges)if(v.id===id)challenges.delete(key);
        for(const room of fixed.values()) {
            room.members.delete(id);room.witnesses.delete(id);room.accounts.delete(id);
            for(const [k,v] of room.challenges)if(v.id===id)room.challenges.delete(k);
            for(const [k,v] of room.sessions)if(v.player===id)room.sessions.delete(k);
        }
        if(local?.members?.delete(id)){
            local.logins.delete(id);local.accounts.delete(id);
            for(const [key,m] of local.sessions)if(m.player===id)local.sessions.delete(key);
        }
    };
    return registerLocal;
}

module.exports = { installRoomSpawn, rememberReceiverSelection };
