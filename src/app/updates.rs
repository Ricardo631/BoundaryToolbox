//! Settings actions for the BRT release channel.

use super::*;

impl AppController {
    pub(super) fn start_update_check(&mut self, automatic: bool) {
        if self.ui.get_update_checking() || self.ui.get_busy() {
            return;
        }
        self.available_update = None;
        self.ui.set_update_available(false);
        self.ui.set_update_checking(true);
        self.ui.set_update_status_text(
            self.tr("更新：检查中…", "Checking for updates…", "更新を確認中…")
                .into(),
        );
        let tx = self.tx.clone();
        let proxy = self.core.network_proxy_url();
        thread::spawn(move || {
            let message = match check_latest_release(&proxy) {
                Ok(result) => AppMessage::UpdateCheckFinished { result, automatic },
                Err(e) => AppMessage::UpdateCheckFailed {
                    error: format!("{e:#}"),
                    automatic,
                },
            };
            let _ = tx.send(message);
        });
    }

    pub(super) fn ensure_update_idle(&self) -> Result<()> {
        anyhow::ensure!(
            self.steam.is_none() && self.active_fixed_room.is_none(),
            "请先退出 Steam 房间并停止托管专服，再安装更新。"
        );
        // A managed game may outlive a target selection change.
        let mut system = sysinfo::System::new();
        system.refresh_processes(sysinfo::ProcessesToUpdate::All, true);
        anyhow::ensure!(
            !system
                .processes()
                .values()
                .any(|p| p.name().eq_ignore_ascii_case(core::GAME_EXE)),
            "Boundary 客户端或专服仍在运行，请先退出再更新。"
        );
        if let Some(target) = &self.current_target {
            anyhow::ensure!(
                !runtime_snapshot_has_any(&self.core.collect_runtime_processes(target)?),
                "游戏或后台服务仍在运行，请先停止，再安装更新。"
            );
        }
        Ok(())
    }

    pub(super) fn start_update_download(&mut self, result: UpdateCheckResult) {
        if self.ui.get_update_checking() || self.ui.get_busy() || !result.is_newer {
            return;
        }
        if let Err(e) = self.ensure_update_idle() {
            self.show_error_dialog(
                self.tr("无法更新", "Cannot update", "更新できません"),
                &format!("{e:#}"),
            );
            return;
        }
        self.hide_app_dialog();
        self.ui.set_busy(true);
        self.ui.set_update_checking(true);
        self.ui.set_install_progress_cancelable(false);
        self.ui.set_install_progress_dialog_title(
            self.tr(
                "下载并安装更新",
                "Download and install",
                "更新をダウンロードしてインストール",
            )
            .into(),
        );
        self.ui.set_install_progress_visible(true);
        self.ui.set_install_progress_value(0.0);
        self.ui.set_install_progress_percent("0%".into());
        self.ui.set_install_progress_title(
            self.tr("准备下载更新", "Preparing update", "更新準備中")
                .into(),
        );
        self.set_install_progress_detail_text("");
        let tx = self.tx.clone();
        let proxy_prefix = self.core.github_proxy_prefix();
        let proxy = self.core.network_proxy_url();
        let reporter = tx.clone();
        thread::spawn(move || {
            let progress: core::ProgressReporter = Arc::new(move |p| {
                let _ = reporter.send(AppMessage::InstallProgress(p));
            });
            let message = match update::create_update_stage() {
                Ok(stage) => {
                    let prepared = download_release_asset(
                        &result,
                        &stage,
                        &proxy_prefix,
                        &proxy,
                        progress.clone(),
                    )
                    .and_then(|zip| update::prepare_package(&zip, &stage, progress));
                    match prepared {
                        Ok(()) => AppMessage::UpdatePrepared {
                            stage,
                            tag: result.latest_tag,
                        },
                        Err(e) => {
                            let _ = fs::remove_dir_all(stage);
                            AppMessage::UpdateDownloadFailed(format!("{e:#}"))
                        }
                    }
                }
                Err(e) => AppMessage::UpdateDownloadFailed(format!("{e:#}")),
            };
            let _ = tx.send(message);
        });
    }
}
