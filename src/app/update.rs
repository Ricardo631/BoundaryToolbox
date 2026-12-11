//! Check the BRT release channel, verify the player package and apply it transactionally.

use std::collections::HashSet;
use std::fs::{self, File};
use std::io::{Read, Write};
#[cfg(windows)]
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

use anyhow::{Context, Result, bail};
use regex::Regex;
use serde::Deserialize;
use sha2::{Digest, Sha256};
use uuid::Uuid;

use crate::core::{
    APP_VERSION, CREATE_NO_WINDOW, InstallProgress, ProgressReporter, build_blocking_http_client,
};

const RELEASES_API: &str = "https://api.github.com/repos/teacateet/BoundaryToolbox/releases";

/// GitHub 最新 release 的检查结果。
#[derive(Debug, Clone)]
pub(crate) struct UpdateCheckResult {
    pub(crate) latest_tag: String,
    pub(crate) release_url: String,
    asset: Option<GitHubAsset>,
    pub(crate) published_at: String,
    pub(crate) is_newer: bool,
}

#[derive(Debug, Deserialize)]
struct GitHubRelease {
    tag_name: String,
    html_url: String,
    published_at: Option<String>,
    #[serde(default)]
    draft: bool,
    #[serde(default)]
    assets: Vec<GitHubAsset>,
}

#[derive(Debug, Clone, Deserialize)]
struct GitHubAsset {
    name: String,
    browser_download_url: String,
    size: u64,
    digest: Option<String>,
}

/// 请求 GitHub 最新发布的 Release，并和当前版本比较。
pub(crate) fn check_latest_release(network_proxy_url: &str) -> Result<UpdateCheckResult> {
    check_release_for_version(network_proxy_url, APP_VERSION)
}

fn check_release_for_version(
    network_proxy_url: &str,
    current_version: &str,
) -> Result<UpdateCheckResult> {
    let client = build_blocking_http_client(network_proxy_url)?
        .timeout(Duration::from_secs(12))
        .build()
        .context("创建更新检查 HTTP 客户端失败")?;
    let text = client
        .get(RELEASES_API)
        .header("User-Agent", format!("boundary-toolbox/{APP_VERSION}"))
        .header("Accept", "application/vnd.github+json")
        .send()
        .context("请求 GitHub Release 列表失败")?
        .error_for_status()
        .context("GitHub Release 列表接口返回错误")?
        .text()
        .context("读取 GitHub Release 列表响应失败")?;
    let releases = serde_json::from_str::<Vec<GitHubRelease>>(&text)
        .context("解析 GitHub Release 列表失败")?;
    let release = select_latest_visible_release(releases).context("GitHub 没有可用 Release")?;
    let latest_version = normalize_version(&release.tag_name);
    let is_newer = is_version_newer(&latest_version, current_version);
    let asset = if is_newer {
        Some(verified_asset(&release)?.clone())
    } else {
        None
    };
    Ok(UpdateCheckResult {
        latest_tag: release.tag_name.clone(),
        release_url: release.html_url,
        asset,
        published_at: release.published_at.unwrap_or_else(|| "-".to_string()),
        is_newer,
    })
}

const MAX_PACKAGE: u64 = 512 * 1024 * 1024;

fn verified_asset(release: &GitHubRelease) -> Result<&GitHubAsset> {
    let tag = &release.tag_name;
    let version = tag.strip_prefix('v').context("Invalid release tag")?;
    anyhow::ensure!(
        version.split('.').count() == 3
            && version
                .split('.')
                .all(|s| !s.is_empty() && s.bytes().all(|b| b.is_ascii_digit())),
        "Invalid BRT release version: {tag}"
    );
    let name = format!("BRT-{version}-preview-win64.zip");
    let mut matches = release.assets.iter().filter(|a| a.name == name);
    let asset = matches
        .next()
        .with_context(|| format!("Release {tag} is missing {name}"))?;
    anyhow::ensure!(matches.next().is_none(), "Ambiguous release package");
    anyhow::ensure!(
        asset.browser_download_url
            == format!(
                "https://github.com/teacateet/BoundaryToolbox/releases/download/{tag}/{name}"
            ),
        "Unexpected release asset URL"
    );
    anyhow::ensure!(
        (1..=MAX_PACKAGE).contains(&asset.size),
        "Invalid release package size"
    );
    expected_hash(asset)?;
    Ok(asset)
}

fn expected_hash(asset: &GitHubAsset) -> Result<&str> {
    asset
        .digest
        .as_deref()
        .and_then(|d| d.strip_prefix("sha256:"))
        .filter(|s| s.len() == 64 && s.bytes().all(|b| b.is_ascii_hexdigit()))
        .context("Release package has no valid published SHA-256; update refused")
}

fn verify_size_and_hash(asset: &GitHubAsset, size: u64, digest: &str) -> Result<()> {
    anyhow::ensure!(
        size == asset.size,
        "Incomplete package: expected {} bytes, received {size}",
        asset.size
    );
    anyhow::ensure!(
        expected_hash(asset)?.eq_ignore_ascii_case(digest),
        "Release package SHA-256 mismatch"
    );
    Ok(())
}

/// Download only into a fresh staging directory on the installation volume.
pub(crate) fn download_release_asset(
    result: &UpdateCheckResult,
    stage: &Path,
    proxy_prefix: &str,
    network_proxy_url: &str,
    progress: ProgressReporter,
) -> Result<PathBuf> {
    let asset = result
        .asset
        .as_ref()
        .context("No verified player package")?;
    let asset_url = asset.browser_download_url.as_str();
    report_update_progress(
        &progress,
        0.02,
        "准备下载更新",
        "正在准备从 GitHub Release 下载更新。",
    );
    report_update_progress(
        &progress,
        0.04,
        "测速下载代理",
        "正在测试 GitHub 代理节点速度。",
    );
    let selection =
        crate::core::select_fastest_github_proxy(proxy_prefix, asset_url, network_proxy_url);
    let download_url = crate::core::proxied_github_url(&selection.prefix, asset_url);
    report_update_progress(
        &progress,
        0.05,
        "下载更新",
        format!(
            "使用下载代理：{}；可用 {}/{}",
            selection.display_label(),
            selection.reachable_count,
            selection.tested_count
        ),
    );
    download_asset_to_dir(&download_url, stage, asset, network_proxy_url, &progress)
}

/// 生成并启动外部更新助手，等待当前进程退出后替换当前 exe 并重启。
pub(crate) fn schedule_self_replace_and_restart(stage: &Path) -> Result<()> {
    let current_exe = std::env::current_exe().context("获取当前程序路径失败")?;
    let current_dir = current_exe
        .parent()
        .map(Path::to_path_buf)
        .context("当前程序路径没有父目录")?;
    anyhow::ensure!(
        current_exe
            .file_name()
            .is_some_and(|n| n.eq_ignore_ascii_case("BRT.exe")),
        "Run the player package as BRT.exe before updating"
    );
    let log_path = stage.join("self_update.log");
    let script_path = stage.join("apply_update.ps1");
    let script = build_self_update_script(
        std::process::id(),
        &stage.join("files"),
        &current_dir,
        &log_path,
    );
    fs::write(&script_path, format!("\u{feff}{script}")).context("Cannot write update helper")?;

    let mut command = Command::new("powershell");
    command
        .arg("-NoProfile")
        .arg("-ExecutionPolicy")
        .arg("Bypass")
        .arg("-WindowStyle")
        .arg("Hidden")
        .arg("-File")
        .arg(&script_path);
    #[cfg(windows)]
    command.creation_flags(CREATE_NO_WINDOW);
    command
        .spawn()
        .with_context(|| format!("启动更新助手失败：{}", script_path.display()))?;
    Ok(())
}

fn build_self_update_script(
    process_id: u32,
    source: &Path,
    working_dir: &Path,
    log_path: &Path,
) -> String {
    format!(
        "$WaitId = {process_id}\r\n$Source = {}\r\n$Root = {}\r\n$LogPath = {}\r\n{}",
        powershell_single_quoted_path(source),
        powershell_single_quoted_path(working_dir),
        powershell_single_quoted_path(log_path),
        include_str!("apply_update.ps1")
    )
}

fn safe_package_path(name: &str) -> bool {
    let allowed = name.starts_with("components/")
        || matches!(name, "BRT.exe" | "SHA256SUMS.txt")
        || (!name.contains('/')
            && [".md", ".html", ".txt"]
                .iter()
                .any(|suffix| name.ends_with(suffix)));
    allowed
        && name.split('/').all(|part| {
            let device = part.split('.').next().unwrap_or("").to_ascii_uppercase();
            !part.is_empty()
                && !part.ends_with(['.', ' '])
                && !part
                    .chars()
                    .any(|c| c.is_control() || r#"<>:"\|?*"#.contains(c))
                && !matches!(
                    device.as_str(),
                    "CON" | "AUX" | "PRN" | "NUL" | "CONIN$" | "CONOUT$"
                )
                && !(device.starts_with("COM") || device.starts_with("LPT"))
                    .then(|| device.chars().skip(3).collect::<String>())
                    .is_some_and(|s| {
                        matches!(
                            s.as_str(),
                            "1" | "2" | "3" | "4" | "5" | "6" | "7" | "8" | "9" | "¹" | "²" | "³"
                        )
                    })
        })
}

pub(super) fn prepare_package(zip: &Path, stage: &Path, progress: ProgressReporter) -> Result<()> {
    report_update_progress(&progress, 0.98, "解压更新", "正在准备完整玩家包。");
    unpack_package(zip, &stage.join("files"))
}

fn unpack_package(path: &Path, dest: &Path) -> Result<()> {
    let mut zip = zip::ZipArchive::new(File::open(path)?)?;
    anyhow::ensure!(zip.len() <= 4096, "Too many package entries");
    fs::create_dir(dest)?;
    let mut seen = HashSet::new();
    let mut budget = 2 * 1024 * 1024 * 1024u64;
    for i in 0..zip.len() {
        let entry = zip.by_index(i)?;
        let name = entry.name().to_owned();
        anyhow::ensure!(
            !entry.is_symlink()
                && !entry.is_dir()
                && entry.enclosed_name().is_some()
                && safe_package_path(&name)
                && seen.insert(name.to_lowercase()),
            "Invalid or duplicate package path: {name}"
        );
        let size = entry.size();
        budget = budget
            .checked_sub(size)
            .context("Unpacked package too large")?;
        let to = dest.join(name);
        fs::create_dir_all(to.parent().context("Missing package directory")?)?;
        let copied = std::io::copy(&mut entry.take(size + 1), &mut File::create_new(to)?)?;
        anyhow::ensure!(copied == size, "Invalid uncompressed entry size");
    }
    validate_downloaded_exe(&dest.join("BRT.exe"))?;
    anyhow::ensure!(
        seen.contains("sha256sums.txt"),
        "Missing player package manifest"
    );
    Ok(())
}

pub(super) fn create_update_stage() -> Result<PathBuf> {
    let exe = std::env::current_exe()?;
    let stage = exe
        .parent()
        .context("Missing executable directory")?
        .join(format!(".brt-update-{}", Uuid::new_v4()));
    fs::create_dir(&stage)
        .context("Cannot stage the update beside BRT.exe; check install directory permissions")?;
    Ok(stage)
}

fn powershell_single_quoted_path(path: &Path) -> String {
    let text = path.to_string_lossy().replace('\'', "''");
    format!("'{text}'")
}

fn download_asset_to_dir(
    url: &str,
    dir: &Path,
    asset: &GitHubAsset,
    network_proxy_url: &str,
    progress: &ProgressReporter,
) -> Result<PathBuf> {
    fs::create_dir_all(dir).with_context(|| format!("创建下载目录失败：{}", dir.display()))?;
    let target = dir.join("package.zip");
    let temp = dir.join("package.partial");
    let mut response = build_blocking_http_client(network_proxy_url)?
        .timeout(Duration::from_secs(180))
        .build()
        .context("创建更新下载 HTTP 客户端失败")?
        .get(url)
        .header("User-Agent", format!("boundary-toolbox/{APP_VERSION}"))
        .send()
        .context("请求更新文件失败")?
        .error_for_status()
        .context("更新文件下载接口返回错误")?;
    let total_size = Some(asset.size);
    let mut digest = Sha256::new();

    {
        let mut output = File::create_new(&temp)
            .with_context(|| format!("创建临时下载文件失败：{}", temp.display()))?;
        let mut buffer = [0u8; 64 * 1024];
        let mut downloaded = 0u64;
        let mut last_report = 0u64;
        loop {
            let count = response.read(&mut buffer).context("读取更新文件失败")?;
            if count == 0 {
                break;
            }
            anyhow::ensure!(
                downloaded + count as u64 <= asset.size,
                "Response exceeds published size"
            );
            digest.update(&buffer[..count]);
            output
                .write_all(&buffer[..count])
                .context("写入更新文件失败")?;
            downloaded += count as u64;
            if downloaded == total_size.unwrap_or_default()
                || downloaded.saturating_sub(last_report) >= 512 * 1024
            {
                last_report = downloaded;
                report_update_progress(
                    progress,
                    download_progress_value(downloaded, total_size),
                    "下载更新",
                    download_detail(downloaded, total_size),
                );
            }
        }
        verify_size_and_hash(asset, downloaded, &format!("{:x}", digest.finalize()))?;
        output
            .flush()
            .with_context(|| format!("刷新临时下载文件失败：{}", temp.display()))?;
    }

    report_update_progress(
        progress,
        0.88,
        "校验更新文件",
        "已核对发布包大小和 SHA-256。",
    );
    report_update_progress(
        progress,
        0.94,
        "保存更新文件",
        format!("保存更新文件：{}", target.display()),
    );
    if target.exists() {
        fs::remove_file(&target)
            .with_context(|| format!("替换旧更新文件失败：{}", target.display()))?;
    }
    fs::rename(&temp, &target).with_context(|| {
        format!(
            "保存更新文件失败：{} -> {}",
            temp.display(),
            target.display()
        )
    })?;
    report_update_progress(
        progress,
        0.98,
        "保存更新文件",
        format!("保存更新文件：{}", target.display()),
    );
    Ok(target)
}

fn download_progress_value(downloaded: u64, total_size: Option<u64>) -> f32 {
    let fraction = match total_size {
        Some(total) if total > 0 => downloaded as f32 / total as f32,
        _ => downloaded as f32 / (80 * 1024 * 1024) as f32,
    };
    (0.08 + fraction.clamp(0.0, 1.0) * 0.78).min(0.86)
}

fn download_detail(downloaded: u64, total_size: Option<u64>) -> String {
    match total_size {
        Some(total) if total > 0 => format!(
            "更新文件：已下载 {} / {}",
            format_size(downloaded),
            format_size(total)
        ),
        _ => format!("更新文件：已下载 {}", format_size(downloaded)),
    }
}

fn format_size(bytes: u64) -> String {
    const KB: f64 = 1024.0;
    const MB: f64 = KB * 1024.0;
    let bytes = bytes as f64;
    if bytes >= MB {
        format!("{:.1} MB", bytes / MB)
    } else if bytes >= KB {
        format!("{:.1} KB", bytes / KB)
    } else {
        format!("{bytes:.0} B")
    }
}

fn report_update_progress(
    progress: &ProgressReporter,
    value: f32,
    title: &str,
    detail: impl Into<String>,
) {
    progress(InstallProgress {
        value,
        title: title.to_string(),
        detail: detail.into(),
    });
}

fn validate_downloaded_exe(path: &Path) -> Result<()> {
    let mut file =
        File::open(path).with_context(|| format!("读取更新文件失败：{}", path.display()))?;
    let mut magic = [0u8; 2];
    file.read_exact(&mut magic)
        .with_context(|| format!("更新文件为空或不完整：{}", path.display()))?;
    if magic != *b"MZ" {
        bail!("下载结果不是有效的 Windows 可执行文件");
    }
    Ok(())
}

/// 设置页紧凑状态文本。
pub(crate) fn update_status_text(result: &UpdateCheckResult, language: i32) -> String {
    if result.is_newer {
        format!(
            "{}{}",
            crate::app::i18n::tr(language, "发现新版本：", "New version: ", "新バージョン: "),
            format_version_for_display(&result.latest_tag)
        )
    } else {
        format!(
            "{}{}",
            crate::app::i18n::tr(language, "已是最新：", "Up to date: ", "最新版です: "),
            format_version_for_display(APP_VERSION)
        )
    }
}

/// 弹窗详细文本。
pub(crate) fn update_dialog_text(result: &UpdateCheckResult, language: i32) -> String {
    format!(
        "{}: {} → {}\n{}\n{}",
        crate::app::i18n::tr(language, "工具箱版本", "Toolbox version", "ツールボックス"),
        APP_VERSION,
        result.latest_tag,
        result.published_at,
        result.release_url
    )
}

fn format_version_for_display(value: &str) -> String {
    value
        .trim()
        .trim_start_matches(['v', 'V'])
        .trim()
        .to_string()
}

fn normalize_version(value: &str) -> String {
    value
        .trim()
        .trim_start_matches(['v', 'V'])
        .trim()
        .to_string()
}

fn select_latest_visible_release(releases: Vec<GitHubRelease>) -> Option<GitHubRelease> {
    releases.into_iter().find(|release| !release.draft)
}

fn is_version_newer(latest: &str, current: &str) -> bool {
    let latest_parts = version_parts(latest);
    let current_parts = version_parts(current);
    if latest_parts.is_empty() {
        return false;
    }
    let max_len = latest_parts.len().max(current_parts.len());
    for index in 0..max_len {
        let latest_value = *latest_parts.get(index).unwrap_or(&0);
        let current_value = *current_parts.get(index).unwrap_or(&0);
        if latest_value != current_value {
            return latest_value > current_value;
        }
    }
    false
}

fn version_parts(value: &str) -> Vec<u64> {
    let Ok(regex) = Regex::new(r"\d+") else {
        return Vec::new();
    };
    regex
        .find_iter(&normalize_version(value))
        .filter_map(|part| part.as_str().parse::<u64>().ok())
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compares_plain_and_v_prefixed_versions() {
        assert!(is_version_newer("v19.19.84", "19.19.83"));
        assert!(!is_version_newer("v19.19.84", "19.19.84"));
    }

    #[test]
    fn compares_beta_prefixed_versions() {
        assert!(is_version_newer("beta19.19.85", "19.19.84"));
        assert!(!is_version_newer("beta19.19.83", "19.19.84"));
    }

    #[test]
    fn extracts_numeric_parts_from_mixed_tags() {
        assert_eq!(
            version_parts("release-v19.19.84-hotfix.2"),
            vec![19, 19, 84, 2]
        );
    }

    #[test]
    fn selects_first_non_draft_release() {
        let releases = vec![
            GitHubRelease {
                tag_name: "v99.0.0".to_string(),
                html_url: "https://example.invalid/draft".to_string(),
                published_at: None,
                draft: true,
                assets: Vec::new(),
            },
            GitHubRelease {
                tag_name: "beta19.19.85".to_string(),
                html_url: "https://example.invalid/release".to_string(),
                published_at: None,
                draft: false,
                assets: Vec::new(),
            },
        ];

        assert_eq!(
            select_latest_visible_release(releases).map(|release| release.tag_name),
            Some("beta19.19.85".to_string())
        );
    }

    fn release_fixture() -> GitHubRelease {
        serde_json::from_value(serde_json::json!({
          "tag_name":"v19.21.0","html_url":"https://github.com/teacateet/BoundaryToolbox/releases/tag/v19.21.0",
          "assets":[{"name":"other.exe","browser_download_url":"unused","size":12},
            {"name":"BRT-19.21.0-preview-win64.zip","size":3,"digest":format!("sha256:{:x}",Sha256::digest(b"abc")),
             "browser_download_url":"https://github.com/teacateet/BoundaryToolbox/releases/download/v19.21.0/BRT-19.21.0-preview-win64.zip"}]
        })).unwrap()
    }

    #[test]
    fn release_selects_only_exact_versioned_player_zip() {
        let mut r = release_fixture();
        assert_eq!(verified_asset(&r).unwrap().size, 3);
        r.assets[1].browser_download_url.push_str("?other");
        assert!(verified_asset(&r).is_err());
        r.assets.pop();
        assert!(verified_asset(&r).is_err());
    }

    #[test]
    fn refuses_missing_or_invalid_release_integrity_metadata() {
        for d in [
            None,
            Some("sha1:123".into()),
            Some(format!("sha256:{}", "x".repeat(64))),
        ] {
            let mut r = release_fixture();
            r.assets[1].digest = d;
            assert!(verified_asset(&r).is_err());
        }
        let mut r = release_fixture();
        r.assets[1].size = 0;
        assert!(verified_asset(&r).is_err());
    }

    #[test]
    fn rejects_truncated_and_same_length_corrupt_downloads() {
        let r = release_fixture();
        let a = verified_asset(&r).unwrap();
        let sha = format!("{:x}", Sha256::digest(b"abc"));
        assert!(verify_size_and_hash(a, 3, &sha).is_ok());
        assert!(verify_size_and_hash(a, 2, &sha).is_err());
        assert!(verify_size_and_hash(a, 3, &format!("{:x}", Sha256::digest(b"abd"))).is_err());
    }

    #[test]
    fn refuses_windows_aliases_links_to_profile_and_traversal_names() {
        for s in [
            "../BRT.exe",
            "components/../profile.txt",
            "components/aux.txt",
            "components/file:stream",
            "components/a. ",
            "components/COM1.dll",
            "components/x\\evil",
            "orbital_profile/log.txt",
            "components//p",
            "C:/evil",
            "components/./x",
        ] {
            assert!(!safe_package_path(s), "{s}");
        }
        assert!(safe_package_path("components/gameplay/live39/Payload.dll"));
    }

    fn unpack_fixture(names: &[(&str, &[u8])]) -> Result<()> {
        let root = std::env::temp_dir().join(format!("brt-unpack-test-{}", Uuid::new_v4()));
        fs::create_dir(&root)?;
        let result = (|| {
            let path = root.join("fixture.zip");
            let mut z = zip::ZipWriter::new(File::create(&path)?);
            for (name, data) in names {
                z.start_file(*name, zip::write::SimpleFileOptions::default())?;
                z.write_all(data)?;
            }
            drop(z.finish()?);
            let dest = root.join("files");
            unpack_package(&path, &dest)?;
            for (name, data) in names {
                assert_eq!(&fs::read(dest.join(name))?, data);
            }
            Ok(())
        })();
        fs::remove_dir_all(root)?;
        result
    }

    #[test]
    fn extracts_executable_components_and_guide_together() {
        assert!(
            unpack_fixture(&[
                ("BRT.exe", b"MZ-test"),
                ("SHA256SUMS.txt", b"manifest"),
                ("components/a.cjs", b"new component"),
                ("BRT-玩家安装指南.html", b"guide")
            ])
            .is_ok()
        );
    }

    #[test]
    fn rejects_missing_executable_manifest_and_case_collisions() {
        assert!(unpack_fixture(&[("SHA256SUMS.txt", b"manifest")]).is_err());
        assert!(unpack_fixture(&[("BRT.exe", b"MZ")]).is_err());
        assert!(
            unpack_fixture(&[
                ("BRT.exe", b"MZ"),
                ("SHA256SUMS.txt", b"manifest"),
                ("components/X", b"x"),
                ("components/x", b"y")
            ])
            .is_err()
        );
    }

    // Optional release audit. It uses the production checker and downloader, but
    // supplies an older comparison version; this is not a legacy binary test.
    #[test]
    #[ignore = "requires a published release and an isolated evidence directory"]
    fn published_player_package_verifies_and_unpacks() -> Result<()> {
        let old = std::env::var("BRT_AUDIT_FROM_VERSION")?;
        let expected_tag = std::env::var("BRT_AUDIT_EXPECT_TAG")?;
        let root =
            PathBuf::from(std::env::var_os("BRT_AUDIT_DEST").context("Missing audit destination")?);
        fs::create_dir(&root)?;
        let r = check_release_for_version("", &old)?;
        anyhow::ensure!(
            r.is_newer && r.latest_tag == expected_tag,
            "Unexpected published version"
        );
        let progress: ProgressReporter = std::sync::Arc::new(|_| {});
        let asset = r.asset.as_ref().context("Missing verified release asset")?;
        let zip = download_asset_to_dir(&asset.browser_download_url, &root, asset, "", &progress)?;
        prepare_package(&zip, &root, progress)?;
        println!(
            "Verified and unpacked {} from {} ({} bytes, {})",
            r.latest_tag,
            old,
            asset.size,
            expected_hash(asset)?
        );
        Ok(())
    }

    #[test]
    fn escapes_powershell_single_quoted_paths() {
        let escaped = powershell_single_quoted_path(Path::new(r"C:\O'Brien\tool.exe"));
        assert_eq!(escaped, r"'C:\O''Brien\tool.exe'");
    }
}
