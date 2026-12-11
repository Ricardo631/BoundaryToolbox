use super::*;
use anyhow::{Context, ensure};
use std::io::{BufRead, BufReader};
use std::net::{Ipv4Addr, SocketAddrV4};
use std::process::{Child, Stdio};
use std::time::Instant;

#[derive(Clone, Copy)]
pub(super) enum Mode {
    Host(u16, bool),
    Guest(u64),
}

pub(super) fn lobby_id(s: &str) -> Result<u64> {
    let s = s.trim();
    ensure!(
        s.bytes().all(|c| c.is_ascii_digit()),
        "Lobby ID 只能包含十进制数字"
    );
    let n = s.parse::<u64>().context("请输入完整 Steam Lobby ID")?;
    // Steam public universe, chat account, lobby instance flag.
    ensure!(
        n >> 56 == 1 && (n >> 52) & 15 == 8 && (n >> 32) & 0x40000 != 0 && n as u32 != 0,
        "不是有效的 Steam Lobby ID"
    );
    Ok(n)
}

fn ready(line: &str, mode: Mode) -> Result<(u64, SocketAddrV4, Ipv4Addr, Ipv4Addr)> {
    let parts = line.split_ascii_whitespace().collect::<Vec<_>>();
    ensure!(
        parts.len() == 6 && parts[..2] == ["BRT/1", "ready"],
        "Steam IPC 协议不匹配：{line}"
    );
    let lobby = lobby_id(parts[2])?;
    let address = |s: &str| -> Result<Ipv4Addr> {
        let ip: Ipv4Addr = s.parse()?;
        ensure!(
            matches!(ip.octets(), [10, 252, 254, 1..=254]),
            "房间地址不在 TUN 子网中"
        );
        Ok(ip)
    };
    let local = address(parts[3])?;
    let host = address(parts[4])?;
    let p = fixed_room::room_port(parts[5]).context("房间游戏端口无效")?;
    Ok((
        lobby,
        SocketAddrV4::new(
            match mode {
                Mode::Host(expected, _) => {
                    ensure!(p == expected && local == host, "房主端点不符");
                    Ipv4Addr::LOCALHOST
                }
                Mode::Guest(expected) => {
                    ensure!(
                        lobby == expected && local != host,
                        "Lobby ID 或房客路由不符"
                    );
                    host
                }
            },
            p,
        ),
        local,
        host,
    ))
}

struct Helper(Child);
impl Drop for Helper {
    fn drop(&mut self) {
        if let Some(mut stdin) = self.0.stdin.take() {
            let _ = writeln!(stdin, "leave");
        }
        let deadline = Instant::now() + Duration::from_secs(5);
        while matches!(self.0.try_wait(), Ok(None)) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(50));
        }
        if matches!(self.0.try_wait(), Ok(None)) {
            let _ = self.0.kill();
        }
        let _ = self.0.wait();
    }
}

pub(super) fn component_dir() -> Result<PathBuf> {
    Ok(std::env::current_exe()?
        .parent()
        .context("工具箱目录缺失")?
        .join("components/steam-link"))
}
pub(super) fn component_appid() -> Result<u32> {
    let id = fs::read_to_string(component_dir()?.join("steam_appid.txt"))?;
    ensure!(
        id.trim() == core::APP_ID,
        "Steam Link 需要《边境》AppID 1364020，请更新完整组件"
    );
    Ok(core::APP_ID.parse()?)
}

fn helper_error(reason: &str, language: i32) -> String {
    match reason {
        "boundary-license" => i18n::tr(language,
            "当前 Steam 账号没有《边境》许可（1364020），请切换到拥有游戏的账号。",
            "This Steam account has no Boundary license (1364020). Sign in with an account that owns the game.",
            "この Steam アカウントには Boundary（1364020）のライセンスがありません。所有アカウントでログインしてください。").into(),
        "boundary-appid" => i18n::tr(language,
            "Steam 返回的不是《边境》AppID 1364020，请更新完整组件。",
            "Steam did not return Boundary AppID 1364020. Update the complete component.",
            "Steam が返した AppID は Boundary（1364020）ではありません。コンポーネントを更新してください。").into(),
        e if e.starts_with("boundary-init ") => format!("{} {}", i18n::tr(language,
            "Steam 初始化失败。请登录拥有《边境》的账号，并确认 Steam 与 BRT 使用同一 Windows 用户及权限。",
            "Steam initialization failed. Sign in with a Boundary license and run Steam and BRT as the same Windows user and privilege level.",
            "Steam の初期化に失敗しました。Boundary 所有アカウントでログインし、Steam と BRT の Windows ユーザーと権限を合わせてください。"), &e["boundary-init ".len()..]),
        other => other.to_owned(),
    }
}

fn spawn_helper(args: &[&str]) -> Result<(Helper, Receiver<String>)> {
    let dir = component_dir()?;
    for f in [
        "brt-steam-link.exe",
        "steam_api64.dll",
        "steamwebrtc64.dll",
        "wintun.dll",
        "steam_appid.txt",
    ] {
        ensure!(
            dir.join(f).is_file(),
            "缺少 Steam 实验组件：{}。本地专服和单人 PvE 无需此组件。",
            dir.join(f).display()
        );
    }
    let appid = component_appid()?;
    let mut child = Helper(
        core::util::hidden_command(dir.join("brt-steam-link.exe"))
            .args(args)
            .current_dir(&dir)
            .env("SteamAppId", appid.to_string())
            .env("SteamGameId", appid.to_string())
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .context("无法启动 Steam helper")?,
    );
    let stdout = child.0.stdout.take().unwrap();
    let (send, recv) = unbounded();
    thread::spawn(move || {
        for line in BufReader::new(stdout)
            .lines()
            .map_while(std::result::Result::ok)
        {
            if send.send(line).is_err() {
                break;
            }
        }
    });
    Ok((child, recv))
}

fn join_request(line: &str) -> Result<Option<AppMessage>> {
    let Some(rest) = line.strip_prefix("BRT/1 join-request ") else {
        return Ok(None);
    };
    let (lobby, friend) = rest.split_once(' ').context("邀请事件缺少 SteamID")?;
    let friend = friend.parse::<u64>().context("邀请人 SteamID 无效")?;
    Ok(Some(AppMessage::SteamJoinRequested(
        lobby_id(lobby)?,
        format!("Steam 好友 {friend}"),
    )))
}

fn friend_labels(line: &str) -> Option<Vec<String>> {
    let mut words = line.split_ascii_whitespace();
    if words.next() != Some("BRT/1") || words.next() != Some("friends") {
        return None;
    }
    Some(
        words
            .filter_map(|s| {
                let (id, hex) = s.split_once(':')?;
                let id = id.parse::<u64>().ok()?;
                if hex.len() % 2 != 0 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
                    return None;
                }
                let bytes = (0..hex.len())
                    .step_by(2)
                    .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
                    .collect::<Vec<_>>();
                let name = String::from_utf8_lossy(&bytes).replace(char::is_control, " ");
                Some(format!("{name} · {id}"))
            })
            .collect(),
    )
}

pub(super) fn listen(stop: &AtomicBool, tx: &Sender<AppMessage>, language: i32) {
    let mut previous_error = String::new();
    while !stop.load(Ordering::Acquire) {
        let attempt = (|| -> Result<()> {
            let (_child, recv) = spawn_helper(&["listen"])?;
            while !stop.load(Ordering::Acquire) {
                match recv.recv_timeout(Duration::from_millis(100)) {
                    Ok(line) => {
                        if let Some(msg) = join_request(&line)? {
                            tx.send(msg)?;
                        } else if let Some(e) = line.strip_prefix("BRT/1 error ") {
                            bail!("{}", helper_error(e, language));
                        } else if let Some(id) = line.strip_prefix("BRT/1 listening ") {
                            ensure!(
                                id.parse::<u32>()? == component_appid()?,
                                "Steam 监听实际 AppID 不符"
                            );
                            previous_error.clear();
                        }
                    }
                    Err(crossbeam_channel::RecvTimeoutError::Timeout) => (),
                    Err(_) => bail!("Steam 邀请监听进程已退出"),
                }
            }
            Ok(())
        })();
        if let Err(e) = attempt {
            let err = e.to_string();
            if err != previous_error {
                let _ = tx.send(AppMessage::SteamNotice(err.clone()));
                let _ = tx.send(AppMessage::Log(format!(
                    "Steam 好友邀请监听不可用：{err}；稍后重试"
                )));
                previous_error = err;
            }
        }
        for _ in 0..300 {
            if stop.load(Ordering::Acquire) {
                return;
            }
            thread::sleep(Duration::from_millis(100));
        }
    }
}

pub(super) fn session(
    core: &InstallerCore,
    target: &Path,
    mode: Mode,
    stop: &AtomicBool,
    commands: Receiver<String>,
    tx: &Sender<AppMessage>,
    language: i32,
) -> Result<()> {
    let (op, arg) = match mode {
        Mode::Host(p, _) => ("create", p.to_string()),
        Mode::Guest(l) => ("join", l.to_string()),
    };
    let (mut child, recv) = spawn_helper(&[op, &arg])?;
    let until = Instant::now() + Duration::from_secs(80);
    let mut owned = None;
    let mut launched = false;
    let work = (|| -> Result<()> {
        while !stop.load(Ordering::Acquire) {
            if let Ok(cmd) = commands.try_recv() {
                if launched && matches!(mode, Mode::Host(..)) {
                    writeln!(
                        child
                            .0
                            .stdin
                            .as_mut()
                            .context("Steam helper 输入管道已关闭")?,
                        "{cmd}"
                    )?;
                }
            }
            match recv.recv_timeout(Duration::from_millis(100)) {
                Ok(line) => {
                    if let Some(msg) = line.strip_prefix("BRT/1 error ") {
                        bail!("{}", helper_error(msg, language));
                    }
                    if let Some(msg) = join_request(&line)? {
                        tx.send(msg)?;
                        continue;
                    }
                    if let Some(labels) = friend_labels(&line) {
                        tx.send(AppMessage::SteamFriends(labels))?;
                        continue;
                    }
                    if let Some(result) = line.strip_prefix("BRT/1 invite ") {
                        let status = match result {
                            "overlay-requested" => {
                                "已请求 Steam 浮层；若不可见，可在下方选择好友直接邀请"
                            }
                            "overlay-unavailable" => {
                                "无头进程没有可用浮层；请在下方选择好友直接邀请"
                            }
                            "sent" => "Steam 已接受发送邀请请求（不代表好友已入房）",
                            "not-friend" => "该 SteamID 不是当前账号的好友",
                            "no-host" => "只有当前房主可以发出邀请",
                            _ => "Steam 未能发送邀请",
                        };
                        tx.send(AppMessage::SteamNotice(status.into()))?;
                        continue;
                    }
                    if line == "BRT/1 waiting" {
                        continue;
                    }
                    let (lobby, endpoint, local, host) = ready(&line, mode)?;
                    if launched {
                        continue;
                    }
                    let launch = LaunchMode::Join(endpoint);
                    let conflicts = core.launch_port_conflicts(target, launch)?;
                    ensure!(
                        conflicts.is_empty(),
                        "本地客户端端口冲突：{}",
                        format_port_conflicts(&conflicts)
                    );
                    if let Mode::Host(p, coop) = mode {
                        let token = core::fixed_host::start_for_steam(target, p, coop, host)?;
                        owned = Some((p, coop, token));
                    }
                    if stop.load(Ordering::Acquire) {
                        break;
                    }
                    ensure!(
                        child.0.try_wait()?.is_none(),
                        "Steam helper 在游戏启动前退出"
                    );
                    core.launch(target, launch)?;
                    launched = true;
                    let _ = tx.send(AppMessage::SteamReady {
                        lobby: lobby.to_string(),
                        local_ip: local.to_string(),
                        host_ip: host.to_string(),
                        endpoint: endpoint.to_string(),
                    });
                }
                Err(crossbeam_channel::RecvTimeoutError::Timeout) => {
                    ensure!(launched || Instant::now() < until, "等待 Steam/TUN 超时")
                }
                Err(_) => bail!("Steam helper 意外退出：{:?}", child.0.wait()?),
            }
        }
        Ok(())
    })();
    drop(child);
    if let Some((p, coop, token)) = owned {
        core::fixed_host::stop_for_steam(target, p, coop, &token)
            .context("回收本次 Steam 专服失败")?;
    }
    work
}

#[cfg(test)]
mod tests {
    use super::*;
    const L: u64 = 109775241012345678;
    #[test]
    fn license_and_init_errors_stay_distinct() {
        assert!(helper_error("boundary-license", i18n::LANGUAGE_ZH).contains("没有《边境》许可"));
        assert!(helper_error("boundary-appid", i18n::LANGUAGE_EN).contains("1364020"));
        assert!(
            helper_error("boundary-init NoSteamClient", i18n::LANGUAGE_JA)
                .ends_with("NoSteamClient")
        );
        assert_eq!(
            helper_error("TUN start failed", i18n::LANGUAGE_EN),
            "TUN start failed"
        );
    }
    #[test]
    fn parses_invites_separately_from_ready() {
        assert_eq!(
            friend_labels("BRT/1 friends 42:e78cab0a 43:gg").unwrap(),
            vec!["猫  · 42"]
        );
        assert!(
            matches!(join_request(&format!("BRT/1 join-request {L} 42")).unwrap(),
            Some(AppMessage::SteamJoinRequested(id, _)) if id==L)
        );
        assert!(join_request("BRT/1 join-request 42 11").is_err());
        assert!(join_request(&format!("BRT/1 join-request {L} 0\ninvite")).is_err());
        assert!(join_request("BRT/1 invite sent").unwrap().is_none());
    }
    #[test]
    fn guest_uses_owner_and_published_port() {
        let l = format!("BRT/1 ready {L} 10.252.254.8 10.252.254.9 18777");
        assert_eq!(
            ready(&l, Mode::Guest(L)).unwrap().1.to_string(),
            "10.252.254.9:18777"
        );
        for bad in [
            l.replace(".9", ".8"),
            l.replace(".9", " .9"),
            l.replace("18777", "6969"),
            l.replace("BRT/1", "BRT/2"),
        ] {
            assert!(ready(&bad, Mode::Guest(L)).is_err());
        }
        assert!(ready(&l, Mode::Guest(L + 1)).is_err());
        assert_eq!(
            ready(&l.replace(".9", ".8"), Mode::Host(18777, false))
                .unwrap()
                .1
                .to_string(),
            "127.0.0.1:18777"
        );
    }
}
