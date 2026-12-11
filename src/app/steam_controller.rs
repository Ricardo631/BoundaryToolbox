use super::*;
use steam_link::Mode;

pub(super) struct Worker {
    stop: Arc<AtomicBool>,
    join: thread::JoinHandle<()>,
    commands: Option<Sender<String>>,
}
impl Worker {
    pub(super) fn stop_and_join(self) {
        self.stop.store(true, Ordering::Release);
        let _ = self.join.join();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn host_invites_use_owned_worker_and_never_switch_rooms() -> Result<()> {
        use slint::platform::software_renderer::{MinimalSoftwareWindow, RepaintBufferType};
        slint::platform::set_platform(Box::new(ui_smoke::Offscreen(MinimalSoftwareWindow::new(
            RepaintBufferType::NewBuffer,
        ))))?;
        let ui = AppWindow::new()?;
        let c = AppController::new(ui.clone_strong())?;
        AppController::bind_steam(&c);
        let (commands, recv) = crossbeam_channel::bounded(4);
        let stop = Arc::new(AtomicBool::new(false));
        c.borrow_mut().steam = Some(Worker {
            stop: stop.clone(),
            join: thread::spawn(|| ()),
            commands: Some(commands),
        });
        ui.set_steam_host(true);
        ui.set_steam_id("109775241012345678".into());
        ui.invoke_steam_invite("".into());
        assert_eq!(recv.try_recv()?, "invite");
        ui.invoke_steam_invite("本人 · 76561198000000001".into());
        assert_eq!(recv.try_recv()?, "invite 76561198000000001");
        c.borrow_mut()
            .steam_join_requested(109775241012345679, "Steam 好友");
        assert_eq!(ui.get_steam_id(), "109775241012345678");
        assert!(c.borrow().steam.is_some() && !stop.load(Ordering::Acquire));
        ui.set_steam_host(false);
        ui.invoke_steam_invite("".into());
        assert!(recv.try_recv().is_err());
        c.borrow_mut().steam.take().unwrap().stop_and_join();
        Ok(())
    }
}
impl AppController {
    pub(super) fn bind_steam(c: &Rc<RefCell<Self>>) {
        let ui = c.borrow().ui.clone_strong();
        for host in [true, false] {
            let c = Rc::clone(c);
            let call = move || {
                let mut c = c.borrow_mut();
                if let Err(e) = c.begin_steam(host) {
                    c.ui.set_steam_status(format!("{e:#}").into());
                }
            };
            if host {
                ui.on_steam_create(call);
            } else {
                ui.on_steam_join(call);
            }
        }
        let copy = Rc::clone(c);
        let invite = Rc::clone(c);
        ui.on_steam_invite(move |friend| {
            let c = invite.borrow();
            if !c.ui.get_steam_host() || c.ui.get_steam_id().is_empty() {
                return;
            }
            let id = friend.rsplit(" · ").next().unwrap_or("").trim();
            let command = if id.is_empty() {
                "invite".into()
            } else if let Ok(n) = id.parse::<u64>() {
                format!("invite {n}")
            } else {
                c.ui.set_steam_status("请输入数字 SteamID64".into());
                return;
            };
            if let Some(channel) = c.steam.as_ref().and_then(|s| s.commands.as_ref()) {
                let _ = channel.try_send(command);
            }
        });
        ui.on_steam_copy(move || {
            let c = copy.borrow();
            if let Err(e) =
                servers::copy_text_to_clipboard(c.ui.window(), c.ui.get_steam_id().as_str())
            {
                c.ui.set_steam_status(e.to_string().into());
            }
        });
        let leave = Rc::clone(c);
        ui.on_steam_leave(move || {
            let c = leave.borrow();
            if let Some(w) = &c.steam {
                w.stop.store(true, Ordering::Release);
                c.ui.set_steam_status("正在退出 Steam 房间…".into());
            }
        });
    }

    pub(super) fn start_steam_listener(&mut self) {
        if self.listener.is_some()
            || self.steam.is_some()
            || self.stop_background.load(Ordering::Acquire)
            || !steam_link::component_dir().is_ok_and(|d| d.join("brt-steam-link.exe").is_file())
        {
            return;
        }
        let stop = Arc::new(AtomicBool::new(false));
        let cancel = stop.clone();
        let tx = self.tx.clone();
        let language = self.language();
        let join = thread::spawn(move || steam_link::listen(&cancel, &tx, language));
        self.listener = Some(Worker {
            stop,
            join,
            commands: None,
        });
    }

    pub(super) fn steam_join_requested(&mut self, id: u64, source: &str) {
        if self.steam.is_some() || self.active_fixed_room.is_some() || self.ui.get_busy() {
            let text = format!("{source} 请求加入 Lobby {id}；当前房间或操作未被替换");
            self.append_log(&text);
            self.ui.set_steam_status(text.into());
            return;
        }
        self.ui.set_page(3);
        self.ui.set_steam_join_id(id.to_string().into());
        self.append_log(&format!("{source}：自动加入 Steam Lobby {id}"));
        if let Err(e) = self.begin_steam(false) {
            self.ui.set_steam_status(format!("{e:#}").into());
        }
    }

    fn begin_steam(&mut self, host: bool) -> Result<()> {
        anyhow::ensure!(
            self.steam.is_none() && self.active_fixed_room.is_none() && !self.ui.get_busy(),
            "请先退出当前房间或等待操作完成"
        );
        let mode = if host {
            Mode::Host(
                fixed_room::room_port(self.ui.get_fixed_room_port().as_str()).ok_or_else(|| {
                    anyhow::anyhow!("游戏端口应为 1024–65535，不能用 6969、8000 或 9000")
                })?,
                self.ui.get_fixed_room_pve(),
            )
        } else {
            Mode::Guest(steam_link::lobby_id(self.ui.get_steam_join_id().as_str())?)
        };
        anyhow::ensure!(
            self.is_admin,
            "创建虚拟网卡需要管理员权限。请以相同 Windows 用户运行 Steam 与 BRT；不要关闭防火墙。"
        );
        let target = self.require_target()?;
        if let Some(w) = self.listener.take() {
            w.stop_and_join();
        }
        let (commands, recv) = crossbeam_channel::bounded(4);
        let stop = Arc::new(AtomicBool::new(false));
        let tx = self.tx.clone();
        let core = self.core.clone();
        let cancel = stop.clone();
        let language = self.language();
        let join = thread::spawn(move || {
            let status =
                match steam_link::session(&core, &target, mode, &cancel, recv, &tx, language) {
                    Ok(()) => "已退出 Steam 房间".to_string(),
                    Err(e) => format!("Steam 联机失败：{e:#}"),
                };
            let _ = tx.send(AppMessage::SteamEnded(status));
        });
        self.steam = Some(Worker {
            stop,
            join,
            commands: Some(commands),
        });
        self.ui.set_steam_host(host);
        self.ui
            .set_steam_status("正在等待 Steam 房间与 TUN 路由…".into());
        self.ui.set_steam_active(true);
        Ok(())
    }
}
