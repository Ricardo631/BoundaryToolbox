//! 从已校验的上游发布包补齐所选 Steam 安装；不运行下载内容。
use super::{
    InstallCancelToken, InstallProgress, InstallerCore, ProgressReporter,
    pathing::validate_win64_path,
};
use anyhow::{Context, Result, bail, ensure};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File},
    io::{self, Read, Seek},
    path::{Component, Path, PathBuf},
};
use uuid::Uuid;
use zip::ZipArchive;
#[path = "live71a_install.rs"]
mod live71a;

pub const REPOSITORY: &str = "https://github.com/STanJK/ProjectRebound";
const META: &str = "BoundaryMetaServer-main/";
const REQUIRED: &[&str] = &[
    "dxgi.dll",
    "DT_ItemType.json",
    "steam_appid.txt",
    "Payload.dll",
    "nodejs/node.exe",
    "ServerLauncher/ProjectReboundServerLauncher.exe",
    "ServerLauncher/slint_cpp.dll",
    "ServerLauncher/serverconfig.json",
    "BoundaryMetaServer-main/index.js",
    "BoundaryMetaServer-main/game/loadoutStore.js",
    "BoundaryMetaServer-main/game/definitions/DT_WeaponDefinition.json",
    "BoundaryMetaServer-main/game/definitions/DT_GameModeDefinition.json",
    "BoundaryMetaServer-main/node_modules/body-parser/package.json",
    "BoundaryMetaServer-main/node_modules/express/package.json",
    "BoundaryMetaServer-main/node_modules/protobufjs/package.json",
];

const OFFLINE_PINS: &str = include_str!("../../tools/offline-components.sha256");
const VERSION_MARKER: &str = "project_rebound_version.txt";

fn check(cancel: &InstallCancelToken) -> Result<()> {
    ensure!(!cancel.is_cancelled(), "安装已取消");
    Ok(())
}


fn hash(path: &Path) -> Result<String> {
    let mut sha = Sha256::new();
    io::copy(&mut File::open(path)?, &mut sha)?;
    Ok(format!("{:x}", sha.finalize()))
}
fn present(root: &Path) -> bool {
    REQUIRED
        .iter()
        .all(|p| fs::metadata(root.join(p)).is_ok_and(|m| m.is_file() && m.len() > 0))
}
fn selected(group: usize, name: &str) -> Option<&str> {
    match group {
        0 => name
            .strip_prefix("Release/")
            .filter(|s| matches!(*s, "dxgi.dll" | "DT_ItemType.json" | "steam_appid.txt")),
        1 if matches!(
            name,
            "Payload.dll"
                | VERSION_MARKER
                | "ServerLauncher/ProjectReboundServerLauncher.exe"
                | "ServerLauncher/slint_cpp.dll"
                | "ServerLauncher/serverconfig.json"
        ) =>
        {
            Some(name)
        }
        1 => name
            .strip_prefix(META)
            .filter(|p| {
                matches!(
                    *p,
                    "index.js" | "package.json" | "package-lock.json" | "LICENSE.txt"
                ) || p.starts_with("game/")
                    || p.starts_with("node_modules/")
            })
            .map(|_| name),
        2 => match name.strip_prefix("node-v24.22.3-win-x64/")? {
            "node.exe" => Some("nodejs/node.exe"),
            "LICENSE" => Some("nodejs/LICENSE"),
            _ => None,
        },
        _ => None,
    }
}

fn verified_archive(path: &Path, expected: &str, cancel: &InstallCancelToken) -> Result<File> {
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    let mut file = File::open(path).with_context(|| format!(
        "缺少离线组件 {name} 或无法读取。请将完整玩家 ZIP 重新解压到新文件夹，再运行其中的 BRT.exe。"
    ))?;
    let mut sha = Sha256::new();
    let mut buffer = [0u8; 64 * 1024];
    loop {
        check(cancel)?;
        let read = file.read(&mut buffer).with_context(|| format!("无法读取离线组件：{}", path.display()))?;
        if read == 0 { break; }
        sha.update(&buffer[..read]);
    }
    ensure!(format!("{:x}", sha.finalize()) == expected,
        "离线组件 {name} 校验失败。请重新解压完整玩家 ZIP，再点「安装社区环境」。");
    file.rewind().with_context(|| format!("无法重新定位离线组件：{}", path.display()))?;
    Ok(file)
}

fn extract(
    archives: Vec<(&str, File)>,
    stage: &Path,
    cancel: &InstallCancelToken,
) -> Result<Vec<PathBuf>> {
    let mut files = Vec::new();
    for (group, (archive_name, file)) in archives.into_iter().enumerate() {
        let mut z = ZipArchive::new(file).with_context(|| format!("无法打开 ZIP：{archive_name}"))?;
        for i in 0..z.len() {
            check(cancel)?;
            let mut entry = z.by_index(i).with_context(|| format!("无法读取 {archive_name} 条目 #{i}"))?;
            if entry.is_dir() {
                continue;
            }
            let Some(name) = selected(group, entry.name()) else {
                continue;
            };
            ensure!(
                !entry.is_symlink()
                    && !name.contains(['\\', ':'])
                    && Path::new(name)
                        .components()
                        .all(|c| matches!(c, Component::Normal(_))),
                "归档中存在无效路径"
            );
            let rel = PathBuf::from(name);
            let dest = stage.join(&rel);
            let parent = dest.parent().unwrap();
            fs::create_dir_all(parent).with_context(|| format!("无法创建解压目录：{}", parent.display()))?;
            let mut out = File::create_new(&dest).with_context(|| format!("无法创建暂存文件：{}", dest.display()))?;
            io::copy(&mut entry, &mut out).with_context(|| format!("无法将 {archive_name} 解压到 {}", dest.display()))?;
            files.push(rel);
        }
    }
    ensure!(present(stage), "发布包缺少必要的运行文件");
    // 上游的 Warehouse 不是原作普通人机队列地图。只改暂存的新配置，保留玩家已有选择。
    let config = stage.join("ServerLauncher/serverconfig.json");
    let mut settings: serde_json::Value = serde_json::from_slice(&fs::read(&config)?)?;
    ensure!(settings["offline"] == true && settings["difficulty"] == "normal" && settings["mode"] == "pve", "发布包内房间配置与预期不符");
    settings["map"] = "CircularX".into();
    settings["serverName"] = "BRT".into();
    fs::write(config, serde_json::to_vec_pretty(&settings)?)?;
    Ok(files)
}

fn linked(meta: &fs::Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        meta.file_attributes() & 0x400 != 0
    }
    #[cfg(not(windows))]
    {
        meta.file_type().is_symlink()
    }
}
fn pending(target: &Path, stage: &Path, files: &[PathBuf]) -> Result<Vec<PathBuf>> {
    let mut add = Vec::new();
    for rel in files {
        let mut path = target.to_path_buf();
        for part in rel.components() {
            path.push(part);
            match fs::symlink_metadata(&path) {
                Ok(meta) => ensure!(!linked(&meta), "组件路径含重定向：{}", path.display()),
                Err(e) if e.kind() == io::ErrorKind::NotFound => break,
                Err(e) => return Err(e).with_context(|| format!("无法检查现有组件路径：{}", path.display())),
            }
        }
        let dest = target.join(rel);
        if dest.try_exists().with_context(|| format!("无法检查现有组件：{}", dest.display()))? {
            ensure!(dest.is_file(), "路径不是文件：{}", dest.display());
            if rel == Path::new("ServerLauncher/serverconfig.json") {
                continue;
            }
            // 上游标记仅供显示版本；它不证明该目录里的二进制兼容性。
            // 保留玩家原件，也不让它阻止补齐缺失运行文件。
            if rel == Path::new(VERSION_MARKER) {
                continue;
            }
            if rel == Path::new("steam_appid.txt")
                && fs::read_to_string(&dest)?.trim() == fs::read_to_string(stage.join(rel))?.trim()
            {
                continue;
            }
            ensure!(
                hash(&dest)? == hash(&stage.join(rel))?,
                "现有组件与随包版本不同，已保留原件：{}。请把本次安装日志发给维护者；Steam 验证不会替换社区组件。",
                rel.display()
            );
        } else {
            add.push(rel.clone());
        }
    }
    Ok(add)
}
fn ensure_parents(path: &Path, created: &mut Vec<PathBuf>) -> Result<()> {
    if path.is_dir() {
        ensure!(!linked(&fs::symlink_metadata(path)?), "组件目录含重定向");
        return Ok(());
    }
    ensure_parents(path.parent().context("无效目录")?, created)?;
    fs::create_dir(path)?;
    created.push(path.to_path_buf());
    Ok(())
}
fn publish(
    stage: &Path,
    target: &Path,
    files: &[PathBuf],
    cancel: &InstallCancelToken,
) -> Result<()> {
    let (mut made, mut dirs) = (Vec::new(), Vec::new());
    let result = (|| -> Result<()> {
        for rel in files {
            check(cancel)?;
            let dest = target.join(rel);
            ensure_parents(dest.parent().unwrap(), &mut dirs)?;
            let mut source = File::open(stage.join(rel))?;
            let mut out = File::create_new(&dest)?;
            made.push(dest);
            io::copy(&mut source, &mut out)?;
        }
        Ok(())
    })();
    if result.is_err() {
        for path in made.iter().rev() {
            let _ = fs::remove_file(path);
        }
        for dir in dirs.iter().rev() {
            let _ = fs::remove_dir(dir);
        }
    }
    result
}

impl InstallerCore {
    pub fn install_community(
        &self,
        target: &Path,
        progress: ProgressReporter,
        cancel: InstallCancelToken,
    ) -> Result<String> {
        validate_win64_path(target)?;
        ensure!(
            target.join(super::GAME_EXE).is_file() && !linked(&fs::symlink_metadata(target)?),
            "请选择游戏本体所在的 Win64 目录"
        );
        check(&cancel)?;
        let bundled = live71a::validated_bundle(&self.runtime_dir, target)?;
        self.install_verified_components(target, progress, cancel, &bundled)
    }

    fn install_verified_components(
        &self,
        target: &Path,
        progress: ProgressReporter,
        cancel: InstallCancelToken,
        bundled: &Path,
    ) -> Result<String> {
        let payload = live71a::inspect(target)?;
        if present(target) {
            let changed = live71a::finish(target, bundled, &payload)?;
            return Ok(if changed {
                "已更新本地人机玩法至 live71a，已备份旧组件并保留玩家配装。".into()
            } else { "社区环境已安装，live71a 已就绪，无需修复；现有组件和玩家配装均保持不变。".into() });
        }
        let cache = self.installer_home.join("install");
        fs::create_dir_all(&cache)?;
        let notify = |value, title: &str, detail: &str| {
            progress(InstallProgress {
                value,
                title: title.to_owned(),
                detail: detail.to_owned(),
            })
        };
        let mut archives = Vec::new();
        let source = self.runtime_dir.join("components/offline");
        for (index, pin) in OFFLINE_PINS.lines().enumerate() {
            let (digest,name) = pin.split_once("  ").context("Invalid embedded offline manifest")?;
            notify(index as f32 / 4.0, "校验随包离线组件", name);
            archives.push((name, verified_archive(&source.join(name),digest,&cancel)?));
        }
        let stage = cache.join(format!("stage-{}", Uuid::new_v4()));
        fs::create_dir(&stage)?;
        let result = (|| -> Result<String> {
            notify(0.77, "校验安装文件", "正在检查现有组件与档案。");
            let mut files = extract(archives, &stage, &cancel)?;
            if payload.is_some() {
                files.retain(|p| p != Path::new("Payload.dll"));
            } else {
                fs::copy(bundled, stage.join("Payload.dll"))?;
                ensure!(hash(&stage.join("Payload.dll"))? == live71a::SHA, "玩法组件校验失败");
            }
            let add = pending(target, &stage, &files)?;
            check(&cancel)?;
            notify(0.90, "安装社区组件", "仅补齐缺失文件，保留现有房间配置。");
            publish(&stage, target, &add, &cancel)?;
            live71a::finish(target, bundled, &payload)?;
            if !present(target) {
                bail!("安装目录的文件在操作期间发生变化，请重新检查");
            }
            notify(1.0, "安装完成", "ProjectRebound V0.8.4 · BRT live71a");
            Ok(format!(
                "社区环境{}完成：已补齐 {} 个文件，live71a 已就绪。现在可以进入原版大厅。",
                if payload.is_some() { "修复" } else { "安装" },
                add.len()
            ))
        })();
        let _ = fs::remove_dir_all(&stage);
        result
    }
}

#[cfg(test)]
#[test]
#[ignore = "requires BRT_COMPONENTS from an extracted player ZIP"]
fn offline_install_repeat_and_repair() -> Result<()> {
    use std::sync::Arc;
    let components = PathBuf::from(std::env::var_os("BRT_COMPONENTS").context("BRT_COMPONENTS")?);
    let bundle = components.join("gameplay/live71a/Payload.dll");
    ensure!(hash(&bundle)? == live71a::SHA, "unexpected live71a");
    let root = std::env::temp_dir().join(Uuid::new_v4().to_string());
    let target = root.join("Win64");
    fs::create_dir_all(&target)?;
    let mut core = InstallerCore::new(Arc::new(|_| {}))?;
    core.runtime_dir = components.parent().context("package root")?.into();
    core.installer_home = root.join("cache");
    let install = || core.install_verified_components(
        &target, Arc::new(|_| {}), InstallCancelToken::new(), &bundle,
    );
    let first = install()?;
    println!("{first}");
    assert!(first.contains("安装完成") && present(&target));
    let config = target.join("ServerLauncher/serverconfig.json");
    fs::write(&config, br#"{"marker":"keep"}"#)?;
    let repeat = install()?;
    println!("{repeat}");
    assert!(repeat.contains("无需修复"));
    let table = target.join("BoundaryMetaServer-main/game/definitions/DT_GameModeDefinition.json");
    let digest = hash(&table)?;
    fs::remove_file(&table)?;
    assert!(!present(&target));
    let repair = install()?;
    println!("{repair}");
    assert!(repair.contains("修复完成"));
    assert_eq!(hash(&table)?, digest);
    assert_eq!(hash(&target.join("Payload.dll"))?, live71a::SHA);
    assert_eq!(fs::read(&config)?, br#"{"marker":"keep"}"#);
    fs::remove_dir_all(root)?;
    Ok(())
}
