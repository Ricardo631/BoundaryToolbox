use super::{hash, linked};
use anyhow::{Context, Result, ensure};
use std::{fs, io, os::windows::ffi::OsStrExt, path::{Path, PathBuf}};
use uuid::Uuid;
use windows::{Win32::Storage::FileSystem::{ReplaceFileW, REPLACE_FILE_FLAGS}, core::PCWSTR};

pub(super) const SHA: &str = "209b339ae9bfc57d4b291c101f8cde3b20abba0739ceddce57816a2e42b29da2";
const RETAIL: &str = "181c49ffb522b3eb01014c84fd9d3a2a5c0b66ae80a6a6addff4bdd6f8125843";

pub(super) fn validated_bundle(runtime: &Path, target: &Path) -> Result<PathBuf> {
    let file = runtime.join("components/gameplay/live39/Payload.dll");
    ensure!(hash(&file).context("未能读取随包玩法组件，请完整解压新版 BRT")? == SHA,
        "随包玩法组件校验失败，请重新完整解压");
    ensure!(hash(&target.join(crate::core::GAME_EXE))? == RETAIL,
        "本包支持 Steam Build 14530908，请核对《边境》安装版本");
    Ok(file)
}

pub(super) fn inspect(target: &Path) -> Result<Option<String>> {
    let dest = target.join("Payload.dll");
    let meta = match fs::symlink_metadata(&dest) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
        other => other?,
    };
    ensure!(!linked(&meta) && meta.is_file(), "玩法组件路径无效");
    Ok(Some(hash(&dest)?))
}

// 新装由 publish 创建文件；覆盖常规旧文件时让 Windows 原子替换并保留原件。
pub(super) fn finish(target: &Path, bundled: &Path, before: &Option<String>) -> Result<bool> {
    let dest = target.join("Payload.dll");
    let current = inspect(target)?.context("玩法组件缺失")?;
    if current == SHA { return Ok(false); }
    ensure!(before.as_deref() == Some(current.as_str()), "安装期间原组件被更改");
    ensure!(crate::core::process::runtime_image_pids(&[crate::core::GAME_EXE, "ProjectReboundServerLauncher.exe"]).is_empty(),
        "请先关闭游戏和专服，再点安装社区环境");
    let backups = target.join(".brt-payload-backups");
    if !backups.try_exists()? { fs::create_dir(&backups)?; }
    ensure!(!linked(&fs::symlink_metadata(&backups)?) && backups.is_dir(), "备份目录无效");
    let id = Uuid::new_v4();
    let dir = backups.join(format!("brt-install-{id}"));
    fs::create_dir(&dir)?;
    let backup = dir.join("Payload.dll");
    let temp = target.join(format!(".brt-install-{id}.tmp"));
    let result = (|| -> Result<()> {
        let mut out = fs::File::create_new(&temp)?;
        io::copy(&mut fs::File::open(bundled)?, &mut out)?;
        out.sync_all()?;
        drop(out);
        ensure!(hash(&temp)? == SHA && inspect(target)?.as_ref() == Some(&current), "安装期间组件校验失败");
        let wide = |p: &Path| p.as_os_str().encode_wide().chain(Some(0)).collect::<Vec<u16>>();
        let (old, new, save) = (wide(&dest), wide(&temp), wide(&backup));
        unsafe { ReplaceFileW(PCWSTR(old.as_ptr()), PCWSTR(new.as_ptr()), PCWSTR(save.as_ptr()), REPLACE_FILE_FLAGS(0), None, None) }
            .context("无法替换玩法组件，请退出游戏后重试")?;
        ensure!(hash(&dest)? == SHA && hash(&backup)? == current, "安装回读失败，旧版备份位于 {}", dir.display());
        Ok(())
    })();
    let _ = fs::remove_file(&temp);
    if result.is_err() { let _ = fs::remove_dir(&dir); } // 仅移除空目录，保留任何备份。
    result?;
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unknown_regular_file_has_a_backup_digest_but_directories_are_rejected() -> Result<()> {
        let root = std::env::temp_dir().join(format!("brt-inspect-{}", Uuid::new_v4()));
        fs::create_dir(&root)?;
        let dest = root.join("Payload.dll");
        assert_eq!(inspect(&root)?, None);
        fs::write(&dest, b"private build")?;
        assert_eq!(inspect(&root)?, Some(hash(&dest)?));
        fs::remove_file(&dest)?;
        fs::create_dir(&dest)?;
        assert!(inspect(&root).is_err());
        fs::remove_dir(&dest)?;
        let other = root.join("source");
        fs::write(&other, b"untouched")?;
        // 允许创建文件符号链接时验证重解析点拒绝路径。
        match std::os::windows::fs::symlink_file(&other, &dest) {
            Ok(()) => {
                assert!(inspect(&root).is_err());
                assert_eq!(fs::read(&other)?, b"untouched");
                fs::remove_file(&dest)?;
            }
            Err(e) if e.raw_os_error() == Some(1314) => {}
            Err(e) => return Err(e.into()),
        }
        fs::remove_file(&other)?;
        fs::remove_dir(&root)?;
        Ok(())
    }
}
