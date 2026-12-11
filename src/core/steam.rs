//! Steam 启动前状态检查。

use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use regex::Regex;
use sysinfo::System;

use super::pathing::steam_registry_paths;
use super::util::hidden_command;
use super::*;

#[derive(Debug, Clone)]
struct SteamProcess {
    pid: u32,
    exe: Option<PathBuf>,
}

impl InstallerCore {
    /// 启动游戏前确认 Steam 已经在后台运行。
    ///
    /// Steam 没有运行时会尝试拉起 Steam，然后中断本次启动；
    /// 离线配置只记录日志，避免旧账号或缓存配置导致 Steam 已在线时被误判。
    pub fn ensure_steam_ready_for_launch(&self) -> Result<()> {
        let processes = collect_steam_processes();
        let roots = steam_roots(&processes);
        let steam_exe = find_steam_exe(&processes, &roots);

        if processes.is_empty() {
            self.start_steam_or_report(steam_exe.as_deref(), "Steam 未在后台运行")?;
            bail!("Steam 未在后台运行，已尝试拉起 Steam。请等待 Steam 登录并在线后再启动游戏。");
        }

        if let Some(report) = offline_config_report(&roots) {
            self.log(format!("Steam 配置中存在离线标记，但不阻止启动：{report}"));
        }

        let pids = processes
            .iter()
            .map(|process| process.pid.to_string())
            .collect::<Vec<_>>()
            .join(", ");
        self.log(format!(
            "Steam 状态检查通过：steam.exe 正在运行，PID {pids}。"
        ));
        Ok(())
    }

    fn start_steam_or_report(&self, steam_exe: Option<&Path>, reason: &str) -> Result<()> {
        let Some(steam_exe) = steam_exe else {
            bail!("{reason}，并且未找到 steam.exe。请先手动启动 Steam 并登录在线后再启动游戏。");
        };

        self.log(format!("{reason}，尝试拉起 Steam：{}", steam_exe.display()));
        hidden_command(steam_exe)
            .spawn()
            .with_context(|| format!("拉起 Steam 失败：{}", steam_exe.display()))?;
        Ok(())
    }
}

/// 收集正在运行的 steam.exe。steamwebhelper.exe 不代表主客户端已就绪，因此不纳入。
fn collect_steam_processes() -> Vec<SteamProcess> {
    let mut system = System::new_all();
    system.refresh_all();
    system
        .processes()
        .values()
        .filter(|process| {
            process
                .name()
                .to_string_lossy()
                .eq_ignore_ascii_case("steam.exe")
        })
        .map(|process| SteamProcess {
            pid: process.pid().as_u32(),
            exe: process.exe().map(Path::to_path_buf),
        })
        .collect()
}

/// 汇总 Steam 安装根目录，优先取正在运行的 steam.exe，再取注册表和默认安装目录。
fn steam_roots(processes: &[SteamProcess]) -> Vec<PathBuf> {
    let mut roots = Vec::new();
    let mut seen = HashSet::new();

    for process in processes {
        if let Some(parent) = process.exe.as_deref().and_then(Path::parent) {
            push_unique_path(&mut roots, &mut seen, parent.to_path_buf());
        }
    }

    for path in steam_registry_paths() {
        push_unique_path(&mut roots, &mut seen, path);
    }

    for path in [
        PathBuf::from(r"C:\Program Files (x86)\Steam"),
        PathBuf::from(r"C:\Program Files\Steam"),
    ] {
        push_unique_path(&mut roots, &mut seen, path);
    }

    roots
}

fn push_unique_path(paths: &mut Vec<PathBuf>, seen: &mut HashSet<String>, path: PathBuf) {
    let key = path.to_string_lossy().replace('/', "\\").to_lowercase();
    if seen.insert(key) {
        paths.push(path);
    }
}

/// 找到可用于拉起 Steam 的 steam.exe。
fn find_steam_exe(processes: &[SteamProcess], roots: &[PathBuf]) -> Option<PathBuf> {
    for process in processes {
        if let Some(exe) = process.exe.as_ref().filter(|path| path.exists()) {
            return Some(exe.clone());
        }
    }
    for root in roots {
        let candidate = root.join("steam.exe");
        if candidate.exists() {
            return Some(candidate);
        }
    }
    None
}

/// 读取 Steam 配置中的离线模式标记。读不到配置时不阻断启动，只按运行状态判断。
fn offline_config_report(roots: &[PathBuf]) -> Option<String> {
    for root in roots {
        for path in offline_config_paths(root) {
            let Ok(content) = fs::read_to_string(&path) else {
                continue;
            };
            if steam_config_requests_offline(&content) {
                return Some(format!("检测到离线配置：{}", path.display()));
            }
        }
    }
    None
}

fn offline_config_paths(root: &Path) -> Vec<PathBuf> {
    let mut paths = vec![
        root.join("config").join("loginusers.vdf"),
        root.join("config").join("config.vdf"),
    ];

    let userdata = root.join("userdata");
    if let Ok(entries) = fs::read_dir(userdata) {
        for entry in entries.flatten() {
            let local_config = entry.path().join("config").join("localconfig.vdf");
            paths.push(local_config);
        }
    }

    paths
}

/// 判断 VDF 文本是否显式要求 Steam 离线模式。
fn steam_config_requests_offline(content: &str) -> bool {
    let bool_flags = ["WantsOfflineMode", "Offline", "ForceOfflineMode"];
    bool_flags
        .iter()
        .any(|flag| vdf_bool_flag_enabled(content, flag))
        || vdf_string_flag_equals(content, "StartupMode", "Offline")
}

fn vdf_bool_flag_enabled(content: &str, flag: &str) -> bool {
    let pattern = format!(r#""{}"\s+"?1"?"#, regex::escape(flag));
    Regex::new(&format!("(?i){pattern}"))
        .map(|regex| regex.is_match(content))
        .unwrap_or(false)
}

fn vdf_string_flag_equals(content: &str, key: &str, value: &str) -> bool {
    let pattern = format!(r#""{}"\s+"{}""#, regex::escape(key), regex::escape(value));
    Regex::new(&format!("(?i){pattern}"))
        .map(|regex| regex.is_match(content))
        .unwrap_or(false)
}

/// 只返回活动账号在活动 Steam 安装中的本机缓存名，绝不参与登录或远端查名。
#[allow(dead_code)]
pub(crate) fn active_persona_name(steam_id: &str) -> Option<String> {
    use super::local_profile::legacy_client::active_owner;
    if active_owner().as_deref() != Some(steam_id) {
        return None;
    }
    let mut roots = HashSet::new();
    for process in collect_steam_processes() {
        roots.insert(process.exe?.canonicalize().ok()?.parent()?.to_owned());
    }
    if roots.len() != 1 {
        return None;
    }
    let text = fs::read_to_string(roots.into_iter().next()?.join("config/loginusers.vdf")).ok()?;
    let name = cached_persona(&text, steam_id)?;
    (active_owner().as_deref() == Some(steam_id)).then_some(name)
}

fn cached_persona(text: &str, id: &str) -> Option<String> {
    if text.len() > 4 * 1024 * 1024 || id.len() != 17 || !id.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    enum Item {
        Str(String),
        Open,
        Close,
    }
    let mut chars = text.trim_start_matches('\u{feff}').chars().peekable();
    let mut next = || -> Result<Option<Item>, ()> {
        while let Some(c) = chars.next() {
            match c {
                c if c.is_whitespace() => continue,
                '/' if chars.next() == Some('/') => {
                    for x in chars.by_ref() {
                        if x == '\n' {
                            break;
                        }
                    }
                }
                '{' => return Ok(Some(Item::Open)),
                '}' => return Ok(Some(Item::Close)),
                '"' => {
                    let mut value = String::new();
                    loop {
                        match chars.next().ok_or(())? {
                            '"' => break,
                            '\\' => match chars.next().ok_or(())? {
                                c @ ('"' | '\\') => value.push(c),
                                'n' => value.push('\n'),
                                'r' => value.push('\r'),
                                't' => value.push('\t'),
                                c => {
                                    value.push('\\');
                                    value.push(c);
                                }
                            },
                            c => value.push(c),
                        }
                    }
                    return Ok(Some(Item::Str(value)));
                }
                _ => return Err(()),
            }
        }
        Ok(None)
    };
    let mut scope = Vec::<String>::new();
    let (mut users, mut matched, mut found) = (false, false, None);
    while let Some(token) = next().ok()? {
        let key = match token {
            Item::Close => {
                scope.pop()?;
                continue;
            }
            Item::Str(s) => s,
            _ => return None,
        };
        let users_key = scope.is_empty() && key.eq_ignore_ascii_case("users");
        let selected = scope.len() == 1 && scope[0].eq_ignore_ascii_case("users") && key == id;
        let persona = scope.len() == 2
            && scope[0].eq_ignore_ascii_case("users")
            && scope[1] == id
            && key.eq_ignore_ascii_case("PersonaName");
        match next().ok()?? {
            Item::Open if !persona && scope.len() < 32 => {
                if users_key && std::mem::replace(&mut users, true)
                    || selected && std::mem::replace(&mut matched, true)
                {
                    return None;
                }
                scope.push(key);
            }
            Item::Str(s) if !users_key && !selected => {
                if persona
                    && (s.trim().is_empty()
                        || s.chars().any(char::is_control)
                        || found.replace(s).is_some())
                {
                    return None;
                }
            }
            _ => return None,
        }
    }
    scope.is_empty().then_some(found).flatten()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn persona_requires_exact_unique_branch_and_valid_text() {
        let id = "76561197960265729";
        let fixture = r#""users" { "76561197960265730" { "PersonaName" "wrong" "MostRecent" "1" }
            "76561197960265729" { "AccountName" "private" "PersonaName" "小\"MiX\\猫" } }"#;
        assert_eq!(cached_persona(fixture, id).as_deref(), Some("小\"MiX\\猫"));
        assert!(cached_persona(fixture, "76561197960265731").is_none());
        for bad in [
            format!("{fixture}{fixture}"),
            fixture.replace("AccountName", "PersonaName"),
            fixture.trim_end_matches('}').to_string(),
            fixture.replace("76561197960265730", id),
        ] {
            assert!(cached_persona(&bad, id).is_none());
        }
    }

    #[test]
    fn detects_wants_offline_mode() {
        let content = r#""WantsOfflineMode" "1""#;
        assert!(steam_config_requests_offline(content));
    }

    #[test]
    fn ignores_online_mode() {
        let content = r#""WantsOfflineMode" "0""#;
        assert!(!steam_config_requests_offline(content));
    }

    #[test]
    fn detects_startup_offline_mode_case_insensitively() {
        let content = r#""startupmode" "offline""#;
        assert!(steam_config_requests_offline(content));
    }
}
