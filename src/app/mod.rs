//! Slint 应用控制器、UI 模型和后台任务调度。

use crate::core;
use crate::{AppWindow, DriveRow, PortRow, ProxyRow};

use std::cell::RefCell;
use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::{Arc, RwLock};
use std::thread;
use std::time::Duration;

use anyhow::{Result, bail};
use crossbeam_channel::{Receiver, Sender, unbounded};
use slint::{
    CloseRequestResponse, ComponentHandle, Model, ModelRc, SharedString, Timer, TimerMode, VecModel,
};

use crate::core::{
    APP_VERSION, InstallCancelToken, InstallProgress, InstallerCore, LaunchMode, MONITORED_PORTS,
    PortConflict, PortStatusRow as CorePortStatusRow, SystemCheckReport,
    format_port_conflicts,
};

mod actions;
#[cfg(test)]
mod ui_smoke;
mod background;
mod close_guard;
mod controller;
mod diagnostics;
mod dialogs;
mod drive_scan;
mod fixed_room;
mod steam_link;
mod steam_controller;
mod steam_instance;
mod settings_actions;
mod font;
mod i18n;
mod logging;
mod messages;
mod prefs;
mod proxy_list;
mod servers;
mod system_checks;
mod target;
mod tutorial;
mod update;
mod updates;
mod window;

use background::spawn_port_thread;
use diagnostics::{
    format_process_detection_message, runtime_snapshot_has_any, summarize_runtime_processes,
};
use dialogs::estimate_dialog_text_lines;
use prefs::AppPrefs;
use proxy_list::{
    AUTO_SELECT_PROXY_URL, GithubProxyOption, fastest_github_proxy_url, initial_github_proxy_rows,
    is_auto_select_github_proxy_url, proxy_options_to_rows,
};
use update::{
    UpdateCheckResult, check_latest_release, download_release_asset,
    schedule_self_replace_and_restart, update_dialog_text, update_status_text,
};


pub(crate) fn run() -> Result<()> {
    logging::install_log_filter();
    let invite = steam_instance::launch_invite(&std::env::args_os().skip(1).collect::<Vec<_>>())?;
    let lock_path = PathBuf::from(std::env::var_os("LOCALAPPDATA").ok_or_else(|| anyhow::anyhow!("缺少 LOCALAPPDATA"))?)
        .join("BoundaryToolbox/ipc/instance.lock");
    let Some(instance) = steam_instance::Instance::open(&lock_path,invite)? else { return Ok(()) };
    let app = AppWindow::new()?;
    window::apply_adaptive_window_geometry(&app);
    let controller = AppController::new(app)?;
    AppController::bind_callbacks(&controller);
    controller.borrow().initialize_tutorial_state();
    AppController::start_background_timers(&controller);
    let mut args = std::env::args_os().skip(1);
    if args.next().as_deref() == Some(std::ffi::OsStr::new("--game-dir")) {
        let path = args.next().filter(|p| !p.is_empty()).ok_or_else(|| anyhow::anyhow!("--game-dir 需要游戏目录"))?;
        let mut c = controller.borrow_mut();
        let target = c.core.normalize_selected_path(&path)?;
        let ready = c.tr("已就绪", "Ready", "準備完了");
        c.set_current_target(Some(target), ready);
        c.start_system_check();
    } else {
        controller.borrow_mut().initialize();
    }
    let ui = controller.borrow().ui.clone_strong();
    let stop_background = controller.borrow().stop_background.clone();
    let ipc = instance.serve(controller.borrow().tx.clone(),stop_background.clone());
    if let Some(id)=invite {controller.borrow_mut().steam_join_requested(id,"Steam 启动参数");}
    controller.borrow_mut().start_steam_listener();
    let run_result=ui.run();
    stop_background.store(true, Ordering::Relaxed);
    controller.borrow_mut().shutdown();
    let _=ipc.join();
    run_result?;
    Ok(())
}

/// 工作线程发送回 Slint 主线程的消息。
#[derive(Debug, Clone)]
enum AppMessage {
    Log(String),
    SteamReady { lobby: String, local_ip: String, host_ip: String, endpoint: String },
    SteamEnded(String),
    SteamJoinRequested(u64, String),
    SteamNotice(String),
    SteamFriends(Vec<String>),
    PortRows(Vec<CorePortStatusRow>),
    FixedRoomFinished {
        target: PathBuf,
        port: u16,
        action: fixed_room::RoomAction,
        result: std::result::Result<fixed_room::RoomOutcome, String>,
    },
    GithubProxyRows {
        rows: Vec<GithubProxyOption>,
        fetched_count: usize,
        update_time: Option<String>,
    },
    GithubProxyRowsFailed(String),
    UpdateCheckFinished {
        result: UpdateCheckResult,
        automatic: bool,
    },
    UpdateCheckFailed {
        error: String,
        automatic: bool,
    },
    UpdatePrepared { stage: PathBuf, tag: String },
    UpdateRestartScheduled {
        tag: String,
    },
    UpdateDownloadFailed(String),
    SystemCheckFinished(SystemCheckReport),
    InstallProgress(InstallProgress),
    ActionFinished {
        title: String,
        status: String,
        dialog: String,
        process_status: Option<String>,
        target: Option<PathBuf>,
    },
    ActionFailed {
        title: String,
        status: String,
        error: String,
    },
    ScanFinished {
        result: Option<PathBuf>,
        dialog: String,
    },
}

/// 自定义应用内弹窗背后等待执行的动作。
enum PendingDialogAction {
    None,
    LaunchWithConflicts {
        target: PathBuf,
        mode: LaunchMode,
        conflicts: Vec<PortConflict>,
    },
    ManualPathInput,
    DownloadUpdate {
        result: UpdateCheckResult,
    },
    CloseApplication,
}

/// 供 Slint 回调共享的可变应用状态。
///
/// `AppController` 是 UI 层的唯一状态聚合点：它持有 Slint 窗口、列表模型、
/// 用户偏好和后台消息通道。真正会改文件、下载、杀进程的操作必须继续放在
/// `InstallerCore`，这里仅做调度和 UI 状态刷新。
struct AppController {
    ui: AppWindow,
    core: Arc<InstallerCore>,
    // 后台线程只允许通过 tx 发 AppMessage；UI 线程在 drain_messages 中消费 rx。
    tx: Sender<AppMessage>,
    rx: Receiver<AppMessage>,
    // 长驻后台任务通过 stop_background 退出，active_page 用于避免非当前页持续刷新。
    stop_background: Arc<AtomicBool>,
    active_page: Arc<AtomicI32>,
    port_target: Arc<RwLock<Option<PathBuf>>>,
    session_log_file: File,
    current_target: Option<PathBuf>,
    steam: Option<steam_controller::Worker>,
    listener: Option<steam_controller::Worker>,
    active_fixed_room: Option<(PathBuf, u16)>,
    // Slint 列表模型在启动时创建一次，后续原地更新，避免 ListView 绑定被替换。
    drive_model: Rc<VecModel<DriveRow>>,
    port_model: Rc<VecModel<PortRow>>,
    github_proxy_model: Rc<VecModel<ProxyRow>>,
    system_report: Option<SystemCheckReport>,
    app_prefs: AppPrefs,
    is_admin: bool,
    install_cancel: Option<InstallCancelToken>,
    auto_select_github_proxy_after_refresh: bool,
    available_update: Option<UpdateCheckResult>,
    pending_dialog_action: PendingDialogAction,
}
