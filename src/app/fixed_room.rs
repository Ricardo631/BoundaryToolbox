use super::*;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum RoomAction {
    Start,
    StartPve,
    Stop,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum RoomOutcome {
    Open,
    Closed,
    AlreadyClosed,
}

pub(super) fn room_port(text: &str) -> Option<u16> {
    let text = text.trim();
    if !text.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    text.parse::<u16>()
        .ok()
        .filter(|port| *port >= 1024 && ![6969, 8000, 9000].contains(port))
}

impl RoomAction {
    fn mode_prefix(self) -> &'static str {
        match self {
            Self::Start => "PvP · ",
            Self::StartPve => "PvE · ",
            Self::Stop => "",
        }
    }

    fn execute(self, core: &InstallerCore, target: &Path, port: u16) -> Result<RoomOutcome> {
        match self {
            Self::Start => {
                core::fixed_host::start(core, target, port)?;
                Ok(RoomOutcome::Open)
            }
            Self::StartPve => {
                core::fixed_host::start_pve(core, target, port)?;
                Ok(RoomOutcome::Open)
            }
            Self::Stop => match core::fixed_host::stop(core, target, port)? {
                true => Ok(RoomOutcome::Closed),
                false => Ok(RoomOutcome::AlreadyClosed),
            },
        }
    }
}

impl AppController {
    pub(super) fn request_fixed_room(&mut self, action: RoomAction) {
        if self.steam.is_some() || self.ui.get_busy() || (action != RoomAction::Stop && self.active_fixed_room.is_some()) {
            return;
        }
        // 本次开启的房间固定使用原目录和端口；重启工具箱后也可按选定目录与端口关闭。
        let (target, port) = if let Some(room) = &self.active_fixed_room {
            room.clone()
        } else {
            let Some(port) = room_port(self.ui.get_fixed_room_port().as_str()) else {
                let message = self.tr(
                    "使用 1024 至 65535 的游戏端口，6969、8000、9000 为保留端口",
                    "Use 1024 to 65535. Ports 6969, 8000 and 9000 are reserved.",
                    "1024～65535 を指定してください。6969、8000、9000 は予約済みです",
                );
                self.ui.set_fixed_room_error(true);
                self.ui.set_fixed_room_status(message.into());
                return;
            };
            match self.require_target() {
                Ok(target) => (target, port),
                Err(error) => {
                    self.fixed_room_failure(action, port, &format!("{error:#}"));
                    return;
                }
            }
        };
        self.ui.set_fixed_room_port(port.to_string().into());
        self.ui.set_fixed_room_error(false);
        self.ui.set_busy(true);
        let status = match action {
            RoomAction::Start | RoomAction::StartPve => self.tr("正在启动", "Starting", "起動中"),
            RoomAction::Stop => self.tr("正在关闭", "Stopping", "停止中"),
        };
        self.ui
            .set_fixed_room_status(format!("{}{status} · UDP {port}", action.mode_prefix()).into());
        let tx = self.tx.clone();
        let core = self.core.clone();
        thread::spawn(move || {
            let result = action
                .execute(&core, &target, port)
                .map_err(|error| format!("{error:#}"));
            let _ = tx.send(AppMessage::FixedRoomFinished {
                target,
                port,
                action,
                result,
            });
        });
    }

    pub(super) fn finish_fixed_room(
        &mut self,
        target: PathBuf,
        port: u16,
        action: RoomAction,
        result: std::result::Result<RoomOutcome, String>,
    ) {
        self.ui.set_busy(false);
        let outcome = match result {
            Ok(outcome) => outcome,
            Err(error) => {
                self.fixed_room_failure(action, port, &error);
                return;
            }
        };
        self.active_fixed_room = (outcome == RoomOutcome::Open).then_some((target, port));
        self.ui
            .set_fixed_room_running(self.active_fixed_room.is_some());
        let state = match outcome {
            RoomOutcome::Open => self.tr("房间已开启", "Room open", "ルーム起動済み"),
            RoomOutcome::Closed => self.tr("房间已关闭", "Room closed", "ルーム停止済み"),
            RoomOutcome::AlreadyClosed => self.tr(
                "此端口没有运行中的固定房间",
                "No managed room on this port",
                "このポートに起動中の固定ルームはありません",
            ),
        };
        let status = format!("{}{state} · UDP {port}", action.mode_prefix());
        self.ui.set_fixed_room_error(false);
        self.ui.set_fixed_room_status(status.clone().into());
        self.append_log(&format!("[{}] {status}", core::now_text()));
    }

    fn fixed_room_failure(&mut self, action: RoomAction, port: u16, error: &str) {
        let reason = match action {
            RoomAction::Start | RoomAction::StartPve => self.tr("房间启动失败", "Room start failed", "ルームの起動に失敗"),
            RoomAction::Stop => self.tr("房间关闭失败", "Room stop failed", "ルームの停止に失敗"),
        };
        let status = format!("{}{reason} · UDP {port}", action.mode_prefix());
        self.ui.set_fixed_room_error(true);
        self.ui.set_fixed_room_status(status.clone().into());
        self.append_log(&format!("[{}] {status}：{error}", core::now_text()));
        self.show_error_dialog(&status, error);
    }
}


