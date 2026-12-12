//! 用所选安装中的社区启动器管理独立 PvP 房间。

use std::collections::{HashMap, HashSet};
use std::fs::{self, File, OpenOptions};
use std::io::{ErrorKind, Read, Seek, SeekFrom, Write};
use std::os::windows::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::process::Stdio;
use std::thread;
use std::time::{Duration, Instant};

use anyhow::{Context, Result, bail, ensure};
use netstat2::{AddressFamilyFlags, ProtocolFlags, ProtocolSocketInfo, get_sockets_info};
use serde::{Deserialize, Serialize};
use sysinfo::{Pid, ProcessRefreshKind, ProcessesToUpdate, System, UpdateKind};
use uuid::Uuid;

use super::{GAME_EXE, pathing::validate_win64_path, process::kill_pids, util::hidden_command};
use super::runtime_ops::local_pve::{auto_room, spawn_room};
use super::{InstallerCore, local_profile, local_profile::room_attestation};

const WRAPPER: &str = "ServerLauncher/ProjectReboundServerLauncher.exe";
const STATE: &str = "orbital-host.json";
const PVP_MODE: &str =
    "[SERVER] Mode: /Game/Online/GameMode/PBGameMode_Rush_BP.PBGameMode_Rush_BP_C";
const DEADLINE: Duration = Duration::from_secs(90);

#[derive(Serialize, Deserialize)]
struct Owner {
    pid: u32,
    token: String,
}

fn room_path(target: &Path, port: u16) -> Result<PathBuf> {
    validate_win64_path(target)?;
    ensure!(
        port >= 1024 && ![6969, 8000, 9000].contains(&port),
        "请选择 1024 至 65535 之间空闲的游戏端口，6969、8000、9000 供档案服务使用"
    );
    let legacy = target.join(format!("BoundaryOrbital-PvP-{port}"));
    Ok(if legacy.try_exists()? { legacy } else { target.join(format!("BRT-PvP-{port}")) })
}

fn ordinary(path: &Path, dir: bool) -> Result<()> {
    let meta = fs::symlink_metadata(path)?;
    ensure!(
        meta.file_attributes() & 0x400 == 0 && if dir { meta.is_dir() } else { meta.is_file() },
        "房间路径类型异常：{}",
        path.display()
    );
    Ok(())
}

fn room_lock(room: &Path) -> Result<File> {
    ordinary(room, true)?;
    let file = room.join("orbital.lock");
    let handle = match File::create_new(&file) {
        Ok(file) => file,
        Err(e) if e.kind() == ErrorKind::AlreadyExists => {
            ordinary(&file, false)?;
            OpenOptions::new().read(true).write(true).open(&file)?
        }
        Err(e) => return Err(e.into()),
    };
    handle.try_lock().context("另一个工具箱正在操作这个房间")?;
    Ok(handle)
}

fn saved_owner(room: &Path) -> Result<Option<Owner>> {
    let path = room.join(STATE);
    if !path.try_exists()? {
        return Ok(None);
    }
    ordinary(&path, false)?;
    Ok(Some(serde_json::from_slice(&fs::read(path)?)?))
}

fn process_snapshot(ids: &[Pid]) -> System {
    let mut system = System::new();
    system.refresh_processes_specifics(
        ProcessesToUpdate::Some(ids),
        true,
        ProcessRefreshKind::nothing()
            .with_exe(UpdateKind::Always)
            .with_cwd(UpdateKind::Always)
            .with_cmd(UpdateKind::Always),
    );
    system
}

fn same_file(left: Option<&Path>, right: &Path) -> bool {
    left.and_then(|p| p.canonicalize().ok())
        .zip(right.canonicalize().ok())
        .is_some_and(|(a, b)| a.as_os_str().eq_ignore_ascii_case(b.as_os_str()))
}

fn is_owner(owner: &Owner, target: &Path, room: &Path) -> bool {
    let pid = Pid::from_u32(owner.pid);
    let system = process_snapshot(&[pid]);
    let Some(proc) = system.process(pid) else {
        return false;
    };
    if Uuid::parse_str(&owner.token).is_err() {
        return false;
    }
    let token = format!("-serverid={}", owner.token);
    same_file(proc.exe(), &target.join(WRAPPER))
        && same_file(proc.cwd(), room)
        && matches!(proc.cmd(), [_, cli, arg] if cli == "-cli" && arg == token.as_str())
}

fn udp_owners(port: u16) -> Result<HashSet<u32>> {
    let mut pids = HashSet::new();
    for socket in get_sockets_info(
        AddressFamilyFlags::IPV4 | AddressFamilyFlags::IPV6,
        ProtocolFlags::UDP,
    )? {
        if matches!(socket.protocol_socket_info, ProtocolSocketInfo::Udp(ref udp) if udp.local_port == port)
        {
            // 无进程归属的套接字也应当作已占用。
            if socket.associated_pids.is_empty() {
                pids.insert(0);
            }
            pids.extend(socket.associated_pids);
        }
    }
    Ok(pids)
}

fn game_has_port(target: &Path, wrapper_pid: u32, port: u16) -> Result<bool> {
    let owners = udp_owners(port)?;
    if owners.len() != 1 {
        return Ok(false);
    }
    let Some(id) = owners.into_iter().next().filter(|id| *id != 0) else {
        return Ok(false);
    };
    let pid = Pid::from_u32(id);
    let sys = process_snapshot(&[pid]);
    Ok(sys.process(pid).is_some_and(|p| {
        p.parent() == Some(Pid::from_u32(wrapper_pid)) && same_file(p.exe(), &target.join(GAME_EXE))
    }))
}

fn configure(room: &Path, port: u16) -> Result<()> {
    let path = room.join("serverconfig.json");
    let config = serde_json::json!({"map":"Warehouse", "mode":"pvp", "serverName":"BRT", "serverRegion":"LOCAL", "offline":true, "port":port, "externalPort":port});
    match File::create_new(&path) {
        Ok(mut file) => file.write_all(&serde_json::to_vec_pretty(&config)?)?,
        Err(e) if e.kind() == ErrorKind::AlreadyExists => {
            ordinary(&path, false)?;
            let value: serde_json::Value = serde_json::from_slice(&fs::read(&path)?)?;
            for field in ["map", "mode", "offline", "port", "externalPort"] {
                ensure!(
                    value[field] == config[field],
                    "房间配置 {field} 已被修改，请检查 {}",
                    path.display()
                );
            }
        }
        Err(e) => return Err(e.into()),
    }
    Ok(())
}

fn log_ends(room: &Path) -> Result<HashMap<PathBuf, u64>> {
    let mut files = HashMap::new();
    let dir = room.join("logs");
    if !dir.try_exists()? {
        return Ok(files);
    }
    ordinary(&dir, true)?;
    for entry in fs::read_dir(dir)? {
        let entry = entry?;
        let name = entry.file_name();
        let name = name.to_string_lossy();
        if name.starts_with("log-") && name.ends_with(".txt") && entry.file_type()?.is_file() {
            files.insert(entry.path(), entry.metadata()?.len());
        }
    }
    Ok(files)
}

fn startup_log(room: &Path, baseline: &HashMap<PathBuf, u64>, map: &str, mode_line: &str) -> Result<bool> {
    for (path, size) in log_ends(room)? {
        let offset = baseline.get(&path).copied().unwrap_or(0);
        if size == offset {
            continue;
        }
        let mut file = File::open(&path)?;
        file.seek(SeekFrom::Start(if size < offset { 0 } else { offset }))?;
        let mut bytes = Vec::new();
        file.take(512 * 1024).read_to_end(&mut bytes)?;
        let log = String::from_utf8_lossy(&bytes);
        ensure!(
            !log.contains("[Launcher] Server exited unexpectedly.")
                && !log.contains("[Launcher] CRITICAL:"),
            "游戏在开放房间前退出，详见 {}",
            path.display()
        );
        let map_line = format!("[SERVER] Map loaded: {map}");
        if log.lines().any(|line| line.trim_end() == map_line)
            && log.lines().any(|line| line.trim_end() == mode_line)
            && log.lines().any(|line| line.trim_end() == "[SERVER] Server is now listening.")
        {
            return Ok(true);
        }
    }
    Ok(false)
}

fn profile(core: &InstallerCore, target: &Path) -> Result<(String, [u8; 32])> {
    let files = super::process::launch_files(target);
    let account = spawn_room::active_owner().context("请先登录 Steam 再开启个人配装房间")?;
    core.launch_login_server(&files)?;
    let lease = local_profile::running_pve_room_lease(&core.installer_home, &files)?
        .context("[FIXED-SPAWN] room-unregistered：需要托管档案服务")?;
    Ok((account, room_attestation::read(&lease)?))
}

pub(crate) fn start(core: &InstallerCore, target: &Path, port: u16) -> Result<()> {
    start_room(core, target, port, false)
}

pub(crate) fn start_pve(core: &InstallerCore, target: &Path, port: u16) -> Result<()> {
    start_room(core, target, port, true)
}

fn coop_path(target: &Path, port: u16) -> PathBuf {
    target.join(format!("BRT-Coop-{port}"))
}

fn write_room_value(path: &Path, value: &serde_json::Value) -> Result<()> {
    let tmp = path.with_extension(format!("{}.tmp", Uuid::new_v4()));
    let mut file = File::create_new(&tmp)?;
    let write = file.write_all(&serde_json::to_vec_pretty(value)?);
    drop(file);
    if let Err(error) = write.and_then(|_| fs::rename(&tmp, path)) {
        let _ = fs::remove_file(tmp);
        return Err(error.into());
    }
    Ok(())
}

fn coop_config(target: &Path, room: &Path, port: u16) -> Result<(String, String, u64)> {
    let rotation = room.join("rotation.json");
    let turn: u64 = if rotation.try_exists()? {
        ordinary(&rotation, false)?;
        serde_json::from_slice(&fs::read(&rotation)?)?
    } else { 0 };
    let files = super::process::launch_files(target);
    let (difficulty, map) = auto_room::coop_choice(&files, turn)?;
    let config = auto_room::config(difficulty, &map, port);
    let path = room.join("serverconfig.json");
    if path.try_exists()? {
        ordinary(&path, false)?;
        let saved: serde_json::Value = serde_json::from_slice(&fs::read(&path)?)?;
        let previous = auto_room::coop_choice(&files, turn.saturating_sub(1))?;
        ensure!(saved == config || saved == auto_room::config(previous.0, &previous.1, port),
            "好友房间配置已由其他程序修改，请检查 {}", path.display());
    }
    write_room_value(&path, &config)?;
    let suffix = match difficulty { "easy" => "Easy", "normal" => "Normal", "hard" => "Hard", _ => bail!("不支持的 PvE 难度") };
    let bp = format!("BP_PBGameMode_Rush_PVE_{suffix}");
    Ok((map, format!("[SERVER] Mode: /Game/Online/GameMode/{bp}.{bp}_C"), turn))
}

fn start_room(core: &InstallerCore, target: &Path, port: u16, coop: bool) -> Result<()> {
    start_or_reuse(core, target, port, coop, true).map(|_| ())
}

pub(crate) fn start_for_steam(core: &InstallerCore, target: &Path, port: u16, coop: bool, tun: std::net::Ipv4Addr) -> Result<String> {
    let token = start_or_reuse(core, target, port, coop, false)?;
    // Only advertise a Steam room if its real game socket accepts the tunnel address.
    let reachable = (|| -> Result<bool> {
        let sockets = get_sockets_info(AddressFamilyFlags::IPV4, ProtocolFlags::UDP)?;
        Ok(sockets.iter().any(|s| matches!(&s.protocol_socket_info,
            ProtocolSocketInfo::Udp(u) if u.local_port == port &&
            (u.local_addr == std::net::IpAddr::V4(std::net::Ipv4Addr::UNSPECIFIED) || u.local_addr == std::net::IpAddr::V4(tun)))))
    })();
    match reachable {
        Ok(true) => Ok(token),
        result => {
            stop_for_steam(core, target, port, coop, &token)?;
            result?;
            bail!("专服 UDP {port} 没有监听通配 IPv4 或房主 TUN 地址 {tun}");
        }
    }
}

fn receipt(core: &InstallerCore, token: &str) -> Result<PathBuf> {
    let id = Uuid::parse_str(token)?;
    let dir = core.installer_home.join("profile-runtime");
    ordinary(&dir, true)?;
    Ok(dir.join(format!("fixed-{id}.json")))
}

fn revoke(core: &InstallerCore, owner: &Owner) -> Result<()> {
    if !core.installer_home.join("profile-runtime").try_exists()? { return Ok(()); }
    let path = receipt(core, &owner.token)?;
    if path.try_exists()? {
        ordinary(&path, false)?;
        fs::remove_file(path)?;
        core.log("[FIXED-SPAWN] room-retired");
    }
    Ok(())
}

fn start_or_reuse(core: &InstallerCore, target: &Path, port: u16, coop: bool, reuse: bool) -> Result<String> {
    let room = room_path(target, port)?;
    let room = if coop { coop_path(target, port) } else { room };
    ensure!(
        target.join(WRAPPER).is_file(),
        "所选安装缺少社区服务器启动器"
    );
    match fs::create_dir(&room) {
        Ok(()) => (),
        Err(e) if e.kind() == ErrorKind::AlreadyExists => (),
        Err(e) => return Err(e).context("创建固定服房间目录失败"),
    }
    let _lock = room_lock(&room)?;
    if let Some(owner) = saved_owner(&room)? {
        if is_owner(&owner, target, &room) {
            ensure!(reuse, "此专服已在运行；请先停止房间");
            ensure!(
                game_has_port(target, owner.pid, port)?,
                "此房间进程仍在切图，请稍后重试"
            );
            let proof = receipt(core, &owner.token)?;
            ensure!(proof.is_file(), "[FIXED-SPAWN] room-unregistered：请先关闭旧房间再重新开房");
            let (account, signer) = profile(core, target)?;
            ordinary(&proof, false)?;
            let value: serde_json::Value = serde_json::from_slice(&fs::read(proof)?)?;
            let expected = room_attestation::sign(&signer, &format!("fixed-v1:{}", owner.pid),
                &Uuid::parse_str(&owner.token)?.to_string(), &account, value["verifier"].as_str().unwrap_or_default());
            ensure!(value["pid"] == owner.pid && value["owner"] == account && value["signature"] == expected,
                "固定房的账号或档案服务已变更，请关闭房间后重新开启");
            return Ok(owner.token);
        }
        revoke(core, &owner)?;
        fs::remove_file(room.join(STATE))?;
    }
    ensure!(
        udp_owners(port)?.is_empty(),
        "UDP {port} 正被其他程序使用，请选择其他端口"
    );
    let (map, mode, turn) = if coop {
        coop_config(target, &room, port)?
    } else {
        configure(&room, port)?;
        ("Warehouse".to_owned(), PVP_MODE.to_owned(), 0)
    };
    let baseline = log_ends(&room)?;
    let (account, signer) = profile(core, target)?;
    let choice = Uuid::new_v4();
    let token = choice.simple().to_string();
    let path = receipt(core, &token)?;
    let grant = spawn_room::Grant::issue(choice, account.clone(), &token, &signer)?;
    // 游戏按启动工作目录查找相对资源，房间必须与原 ServerLauncher 同级。
    let mut cmd = hidden_command(target.join(WRAPPER));
    spawn_room::clear(&mut cmd);
    grant.attach(&mut cmd);
    let mut child = cmd.env("BRT_SHARED_ROOM", "1")
        .current_dir(&room)
        .arg("-cli")
        .arg(format!("-serverid={token}"))
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .context("启动好友房间失败")?;
    let owner = Owner {
        pid: child.id(),
        token,
    };
    let state = room.join(STATE);
    let result = (|| -> Result<()> {
        let mut proof = File::create_new(&state)?;
        proof.write_all(&serde_json::to_vec(&owner)?)?;
        proof.sync_all()?;
        write_room_value(&path, &grant.fixed_proof(owner.pid, &signer))?;
        core.log(format!("[FIXED-SPAWN] room-registered choice={choice} port={port}"));
        let started = Instant::now();
        while started.elapsed() < DEADLINE {
            if let Some(status) = child.try_wait()? {
                bail!("固定服启动器已退出，退出码 {status}");
            }
            if startup_log(&room, &baseline, &map, &mode)? && game_has_port(target, owner.pid, port)? {
                ensure!(spawn_room::active_owner().as_ref() == Some(&account), "开房期间 Steam 账号已切换");
                core.log("[FIXED-SPAWN] 专服配件回读见 logs/BRT-archive-<PID>.log：born-weapon same=0 表示当次回读不匹配，same=1 表示匹配");
                if coop {
                    write_room_value(&room.join("rotation.json"), &serde_json::json!(turn + 1))?;
                }
                return Ok(());
            }
            thread::sleep(Duration::from_millis(500));
        }
        bail!(
            "等待 UDP {port} 开放超时，详见 {}",
            room.join("logs").display()
        );
    })();
    if result.is_err() {
        if child.try_wait()?.is_none() {
            kill_pids(&[child.id()])?;
            child.wait()?;
        }
        revoke(core, &owner)?;
        if state.try_exists()? {
            fs::remove_file(state)?;
        }
    }
    result.map(|_| owner.token)
}

pub(crate) fn stop(core: &InstallerCore, target: &Path, port: u16) -> Result<bool> {
    let room = room_path(target, port)?;
    let pvp = stop_room(core, target, &room, None)?;
    let coop = stop_room(core, target, &coop_path(target, port), None)?;
    Ok(pvp || coop)
}

pub(crate) fn stop_for_steam(core: &InstallerCore, target: &Path, port: u16, coop: bool, token: &str) -> Result<bool> {
    let room = if coop { coop_path(target, port) } else { room_path(target, port)? };
    stop_room(core, target, &room, Some(token))
}

fn stop_room(core: &InstallerCore, target: &Path, room: &Path, token: Option<&str>) -> Result<bool> {
    if !room.try_exists()? {
        return Ok(false);
    }
    let _lock = room_lock(&room)?;
    let Some(owner) = saved_owner(&room)? else {
        return Ok(false);
    };
    if token.is_some_and(|t| t != owner.token) { return Ok(false); }
    let ours = is_owner(&owner, target, &room);
    if ours {
        kill_pids(&[owner.pid])?;
    }
    revoke(core, &owner)?;
    fs::remove_file(room.join(STATE))?;
    Ok(ours)
}


