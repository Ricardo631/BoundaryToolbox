//! 每个 Windows 用户一个 BRT。锁随进程释放；回环端点与随机令牌保存在用户目录。
use super::*;
use anyhow::{Context, ensure};
use std::io::{Read, Seek};
use std::net::{Ipv4Addr, SocketAddrV4, TcpListener, TcpStream};
use std::time::Instant;

pub(super) fn launch_invite(args: &[std::ffi::OsString]) -> Result<Option<u64>> {
    let first = args.first().and_then(|v| v.to_str()).unwrap_or("");
    if first == "+connect_lobby" {
        ensure!(args.len() == 2, "+connect_lobby 需要一个 Lobby ID");
        return steam_link::lobby_id(args[1].to_str().unwrap_or("")).map(Some);
    }
    if let Some(rest) = first.strip_prefix("steam://joinlobby/") {
        ensure!(args.len() == 1, "Steam URI 不接受附加参数");
        return uri_lobby(rest, steam_link::component_appid()?).map(Some);
    }
    Ok(None)
}

fn uri_lobby(rest: &str, appid: u32) -> Result<u64> {
    let parts: Vec<_> = rest.split('/').collect();
    ensure!(matches!(parts.len(), 2 | 3), "Steam URI 格式无效");
    ensure!(
        parts[0].parse::<u32>()? == appid,
        "邀请 AppID 与本机组件不符"
    );
    if parts.len() == 3 {
        parts[2].parse::<u64>().context("邀请人 ID 无效")?;
    }
    steam_link::lobby_id(parts[1])
}

pub(super) struct Instance {
    _lock: File,
    socket: TcpListener,
    token: String,
    endpoint: PathBuf,
}
impl Drop for Instance {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.endpoint);
    }
}

// 固定长度帧：36 字节 UUID、8 字节 Lobby ID（0 = 已运行查询）。
const FRAME: usize = 44;
fn request(file: &mut File, lobby: u64) -> Result<()> {
    file.rewind()?;
    let mut endpoint = String::new();
    (&mut *file).take(128).read_to_string(&mut endpoint)?;
    let (port, token) = endpoint.trim().split_once(' ').context("IPC 尚未就绪")?;
    ensure!(
        uuid::Uuid::parse_str(token).is_ok() && token.len() == 36,
        "IPC 令牌无效"
    );
    let addr = SocketAddrV4::new(Ipv4Addr::LOCALHOST, port.parse()?);
    let timeout = Duration::from_millis(500);
    let mut stream = TcpStream::connect_timeout(&addr.into(), timeout)?;
    stream.set_read_timeout(Some(timeout))?;
    stream.set_write_timeout(Some(timeout))?;
    let mut frame = [0; FRAME];
    frame[..36].copy_from_slice(token.as_bytes());
    frame[36..].copy_from_slice(&lobby.to_be_bytes());
    stream.write_all(&frame)?;
    let mut ack = [0];
    stream.read_exact(&mut ack)?;
    ensure!(ack == [1], "已有实例拒绝此请求");
    Ok(())
}

impl Instance {
    pub(super) fn open(path: &Path, invite: Option<u64>) -> Result<Option<Self>> {
        fs::create_dir_all(path.parent().context("IPC 缺少父目录")?)?;
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)?;
        let until = Instant::now() + Duration::from_secs(4);
        loop {
            match file.try_lock() {
                Ok(()) => break,
                Err(std::fs::TryLockError::WouldBlock) => {
                    // Windows 的文件锁同时阻止其他句柄读取，因此元数据独立保存。
                    if File::open(path.with_extension("endpoint"))
                        .ok()
                        .is_some_and(|mut f| request(&mut f, invite.unwrap_or(0)).is_ok())
                    {
                        return Ok(None);
                    }
                    ensure!(Instant::now() < until, "已有 BRT 实例未确认 IPC 请求");
                    thread::sleep(Duration::from_millis(80));
                }
                Err(e) => return Err(e.into()),
            }
        }
        let socket = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
        socket.set_nonblocking(true)?;
        let token = uuid::Uuid::new_v4().to_string();
        let endpoint = path.with_extension("endpoint");
        fs::write(
            &endpoint,
            format!("{} {token}", socket.local_addr()?.port()),
        )?;
        Ok(Some(Self {
            _lock: file,
            socket,
            token,
            endpoint,
        }))
    }

    pub(super) fn serve(
        self,
        tx: Sender<AppMessage>,
        stop: Arc<AtomicBool>,
    ) -> thread::JoinHandle<()> {
        thread::spawn(move || {
            while !stop.load(Ordering::Acquire) {
                match self.socket.accept() {
                    Ok((mut stream, _)) => {
                        if stream
                            .set_read_timeout(Some(Duration::from_millis(250)))
                            .is_err()
                        {
                            continue;
                        }
                        let _ = stream.set_write_timeout(Some(Duration::from_millis(250)));
                        let mut frame = [0; FRAME];
                        if stream.read_exact(&mut frame).is_err()
                            || frame[..36] != *self.token.as_bytes()
                        {
                            continue;
                        }
                        let id = u64::from_be_bytes(frame[36..].try_into().unwrap());
                        let accepted = id == 0
                            || (steam_link::lobby_id(&id.to_string()).is_ok()
                                && tx
                                    .send(AppMessage::SteamJoinRequested(id, "BRT IPC".into()))
                                    .is_ok());
                        let _ = stream.write_all(&[u8::from(accepted)]);
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                        thread::sleep(Duration::from_millis(30))
                    }
                    Err(_) => break,
                }
            }
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn duplicate_forwards_once_and_lock_releases() {
        let dir = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        let path = dir.join("instance.lock");
        let stop = Arc::new(AtomicBool::new(false));
        let (tx, rx) = unbounded();
        let primary = Instance::open(&path, None)
            .unwrap()
            .unwrap()
            .serve(tx, stop.clone());
        let id = 109775241012345678;
        assert!(Instance::open(&path, Some(id)).unwrap().is_none());
        assert!(matches!(rx.try_recv(),Ok(AppMessage::SteamJoinRequested(i,_)) if i==id));
        assert!(rx.try_recv().is_err());
        stop.store(true, Ordering::Release);
        primary.join().unwrap();
        assert!(!path.with_extension("endpoint").exists());
        assert!(Instance::open(&path, None).unwrap().is_some());
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn parse_launch() {
        assert_eq!(
            uri_lobby("1364020/109775241012345678/42", 1364020).unwrap(),
            109775241012345678
        );
        assert!(uri_lobby("480/109775241012345678", 1364020).is_err());
        assert!(uri_lobby("1364020/109775241012345678/42/shell", 1364020).is_err());
        for (args, valid) in [
            (vec!["+connect_lobby", "109775241012345678"], true),
            (vec!["+connect_lobby", "42"], false),
            (vec!["+connect_lobby"], false),
            (vec!["+connect_lobby", "109775241012345678", "shell"], false),
        ] {
            assert_eq!(
                launch_invite(&args.into_iter().map(Into::into).collect::<Vec<_>>()).is_ok(),
                valid
            );
        }
    }
}
