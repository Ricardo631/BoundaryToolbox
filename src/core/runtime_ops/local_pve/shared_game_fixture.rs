//! 只用于集成测试的 UDP 子进程，不加载零售游戏或玩家数据。
use std::{env,fs,thread,time::Duration,net::UdpSocket};
fn main() {
    let args:Vec<String>=env::args().skip(1).collect();
    let value=|key:&str|args.iter().find_map(|a|a.strip_prefix(key)).unwrap();
    assert!(args.contains(&"-server".to_owned()));
    assert!(env::var("BRT_PROFILE_ROOM_SIGNER").is_err());
    assert_eq!(env::var("BRT_SHARED_ROOM").as_deref(),Ok("1"));
    assert_eq!(env::var("BRT_LOCAL_SPAWN_TOKEN").unwrap().len(),64);
    let port=value("-port=").parse::<u16>().unwrap();
    let _udp=UdpSocket::bind(("0.0.0.0",port)).unwrap();
    fs::write("../child-started",std::process::id().to_string()).unwrap();
    while !std::path::Path::new("../publish-fixture").exists(){thread::sleep(Duration::from_millis(25));}
    println!("[SERVER] Map loaded: {}",value("-map="));
    println!("[SERVER] Mode: {}",value("-mode="));
    println!("[SERVER] Port: {port}");
    println!("[SERVER] Server is now listening.");
    thread::sleep(Duration::from_secs(50));
}
