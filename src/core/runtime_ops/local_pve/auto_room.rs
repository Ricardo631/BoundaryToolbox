use super::{
    Binding, DIFFICULTIES, LaunchFiles, Plan, Result, menu_maps, read_map_table, udp_binding,
};
use anyhow::{Context, ensure};
use std::fs::{self, File};
use std::io::{ErrorKind, Write};
use std::os::windows::fs::MetadataExt;
use std::path::Path;

// 使用零售启动器识别的地图短名，大厅的 warehouse 行使用小写。
fn rotation(data: &[u8], mode: &str, turn: u64) -> Result<(&'static str, String, usize)> {
    let (index, &(difficulty, _)) = DIFFICULTIES
        .iter()
        .enumerate()
        .find(|(_, (_, id))| *id == mode)
        .context("原版大厅没有这档人机难度")?;
    let maps = menu_maps(data, mode)?;
    ensure!(
        maps.iter().all(|map| matches!(
            map.as_str(),
            "Warehouse" | "DataCenter" | "MiniFarm" | "CircularX" | "OSS"
        )),
        "人机表包含启动器未识别的地图"
    );
    let slot = (turn % maps.len() as u64) as usize;
    Ok((difficulty, maps[slot].clone(), index * 16 + slot))
}

pub(in crate::core) fn coop_choice(
    files: &LaunchFiles,
    turn: u64,
) -> Result<(&'static str, String)> {
    let data = read_map_table(files)?;
    let mut choices = Vec::new();
    for (_, mode) in DIFFICULTIES {
        for index in 0..menu_maps(&data, mode)?.len() {
            choices.push(rotation(&data, mode, index as u64)?);
        }
    }
    let (difficulty, map, _) = choices.swap_remove((turn % choices.len() as u64) as usize);
    Ok((difficulty, map))
}

pub(in crate::core) fn config(difficulty: &str, map: &str, port: u16) -> serde_json::Value {
    serde_json::json!({"mode":"pve", "difficulty":difficulty, "map":map, "offline":true,
        "port":port, "externalPort":port, "serverName":"BRT", "serverRegion":"LOCAL"})
}

fn room_dir(path: &Path) -> Result<()> {
    match fs::create_dir(path) {
        Ok(()) => (),
        Err(e) if e.kind() == ErrorKind::AlreadyExists => (),
        Err(e) => return Err(e.into()),
    }
    let meta = fs::symlink_metadata(path)?;
    ensure!(
        meta.is_dir() && meta.file_attributes() & 0x400 == 0,
        "自动房间目录无效"
    );
    Ok(())
}

pub(in crate::core::runtime_ops) fn stage(
    files: &LaunchFiles,
    mode: &str,
    turn: u64,
) -> Result<(LaunchFiles, Plan)> {
    stage_options(files, mode, turn, None, None, false)
}

pub(in crate::core::runtime_ops) fn stage_options(
    files: &LaunchFiles, mode: &str, turn: u64, game_port: Option<u16>, requested_map: Option<&str>, shared: bool
) -> Result<(LaunchFiles, Plan)> {
    let table = read_map_table(files)?;
    let pvp = shared && matches!(mode, "Purge" | "Rush" | "CapFlag" | "Conquest");
    let catalog: Vec<serde_json::Value> = serde_json::from_str(include_str!("../../../../integrations/native-menu/bot-mode-catalog.json"))?;
    let lab = (!shared).then(|| catalog.iter().find(|r| r["id"] == mode)).flatten();
    let (difficulty, mut map, slot) = if let Some(rule) = lab {
        let maps = rule["maps"].as_array().context("模式地图缺失")?;
        ensure!(!maps.is_empty() && requested_map.is_some(), "实验模式需要指定地图");
        (mode, String::new(), 688)
    } else if pvp {
        let maps = menu_maps(&table, mode)?;
        (mode, maps[(turn % maps.len() as u64) as usize].clone(), 50)
    } else { rotation(&table, mode, turn)? };
    if let Some(selected) = requested_map {
        let supported = if let Some(rule) = lab {
            menu_maps(&table, rule["source"].as_str().context("模式来源缺失")?)?.iter().any(|m| m == selected)
                && rule["maps"].as_array().is_some_and(|maps| maps.iter().any(|m| m == selected))
        } else {
            menu_maps(&table, mode)?.iter().any(|m| m == selected) || (!shared &&
                matches!(selected, "Warehouse"|"OSS"|"MiniFarm"|"CircularX"|"DataCenter") &&
                (mode != "Rush_PVE_Hard" || selected != "DataCenter"))
        };
        ensure!(supported, "所选模式不支持指定地图");
        map = selected.to_owned();
    }
    ensure!(matches!(map.as_str(), "Warehouse"|"OSS"|"MiniFarm"|"CircularX"|"DataCenter"|"RelayStation"|"Oriolus"|"GangesRiver"|"Museum"|"Dusty"), "未知地图");
    ensure!(game_port.is_none_or(|p| p >= 1024 && ![6969,8000,9000,9001].contains(&p)), "不可用的游戏端口");
    let target = files.game_exe.parent().context("缺少游戏目录")?;
    for offset in 0..if game_port.is_some() {1} else {8} {
        let port = game_port.unwrap_or(19770 + slot as u16 + offset * 64);
        if udp_binding(port, None)? != Binding::Free {
            continue;
        }
        let dir = target.join(format!("BRT-Auto-{difficulty}-{map}-{port}"));
        room_dir(&dir)?;
        let path = dir.join("serverconfig.json");
        let mut expected = config(difficulty, &map, port);
        if pvp { expected["mode"]="pvp".into(); expected["playlist"]=mode.into(); }
        match File::create_new(&path) {
            Ok(mut f) => f.write_all(&serde_json::to_vec_pretty(&expected)?)?,
            Err(e) if e.kind() == ErrorKind::AlreadyExists => {
                let info = fs::symlink_metadata(&path)?;
                ensure!(
                    info.is_file() && info.file_attributes() & 0x400 == 0 && info.len() <= 8192,
                    "自动房间配置无效：{}",
                    path.display()
                );
                let saved: serde_json::Value = serde_json::from_slice(&fs::read(&path)?)?;
                ensure!(
                    saved == expected,
                    "自动房间配置与本次选择不同：{}",
                    path.display()
                );
            }
            Err(e) => return Err(e.into()),
        }
        let mut plan = Plan::read_mode_dir(&dir, (pvp || lab.is_some()).then_some(mode))?;
        plan.local_only = !shared;
        if shared || lab.is_some() || requested_map.is_some() { plan.use_local_archive_host(files)?; }
        return Ok((files.clone(), plan));
    }
    anyhow::bail!("本机自动人机的游戏端口均被占用")
}

pub(in crate::core::runtime_ops) fn stage_managed(files: &LaunchFiles, mode: &str, turn: u64) -> Result<(LaunchFiles, Plan)> {
    let (files, mut plan) = stage(files, mode, turn)?;
    plan.use_local_archive_host(&files)?;
    Ok((files, plan))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn museum_stages_only_for_local_naval_boarding() -> Result<()> {
        let root = std::env::temp_dir().join(uuid::Uuid::new_v4().to_string());
        let files = crate::core::process::launch_files(&root);
        let definitions = files.server_dir.join("game/definitions");
        fs::create_dir_all(&definitions)?;
        fs::write(definitions.join("DT_GameModeDefinition.json"),
            br#"[{"Name":"DT_GameModeDefinition","Rows":{"NavalBoarding":{"MapsForMatch":[{"RowName":"Museum"}]}}}]"#)?;
        let stage = |map, shared| stage_options(&files, "NavalBoarding", 0, None, Some(map), shared);
        let (_, plan) = stage("Museum", false)?;
        assert_eq!(plan.map, "Museum");
        assert_eq!(plan.launch_key(), "NavalBoarding");
        assert_eq!(plan.mode_class, "/Game/Online/GameMode/PBGameMode_NavalBoardingRush_BP.PBGameMode_NavalBoardingRush_BP_C");
        assert!(plan.managed_host.is_some() && plan.local_only);
        drop(plan);
        assert!(stage("Dusty", false).is_err());
        assert!(stage("Museum", true).is_err());
        fs::write(definitions.join("DT_GameModeDefinition.json"),
            br#"[{"Name":"DT_GameModeDefinition","Rows":{"Rush_PVE_Easy":{"MapsForMatch":[{"RowName":"warehouse"}]}}}]"#)?;
        for shared in [true, false] {
            let (_, plan) = stage_options(&files, "Rush_PVE_Easy", 0, None, Some("Warehouse"), shared)?;
            assert!(plan.managed_host.is_some());
            assert_eq!(plan.local_only, !shared);
        }
        fs::remove_dir_all(root)?;
        Ok(())
    }
}


