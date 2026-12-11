//! 应用剪贴板操作。

use super::*;

use anyhow::Context;

#[cfg(windows)]
use windows::Win32::{
    Foundation::{GlobalFree, HANDLE, HWND},
    System::{
        DataExchange::{CloseClipboard, EmptyClipboard, OpenClipboard, SetClipboardData},
        Memory::{GMEM_MOVEABLE, GlobalAlloc, GlobalLock, GlobalUnlock},
        Ole::CF_UNICODETEXT,
    },
};

impl AppController {
    pub(super) fn copy_feedback_group(&mut self) {
        if let Err(error) = copy_feedback(&self.ui, |text| copy_text_to_clipboard(self.ui.window(), text)) {
            self.show_error_dialog(
                self.tr("复制群号失败", "Could not copy group number", "グループ番号をコピーできません"),
                &error.to_string(),
            );
        }
    }


}

pub(super) fn copy_feedback(ui: &AppWindow, write: impl FnOnce(&str) -> Result<()>) -> Result<()> {
    let result = write(ui.get_feedback_group().as_str());
    ui.set_feedback_copied(result.is_ok());
    result
}



#[cfg(windows)]
struct ClipboardGuard;

#[cfg(windows)]
impl Drop for ClipboardGuard {
    fn drop(&mut self) {
        let _ = unsafe { CloseClipboard() };
    }
}

#[cfg(windows)]
pub(super) fn copy_text_to_clipboard(window: &slint::Window, text: &str) -> Result<()> {
    use slint::winit_030::{WinitWindowAccessor, winit::raw_window_handle::{HasWindowHandle, RawWindowHandle}};
    let owner = window.with_winit_window(|win| {
        match win.window_handle().ok()?.as_raw() {
            RawWindowHandle::Win32(handle) => Some(HWND(handle.hwnd.get() as *mut _)),
            _ => None,
        }
    }).flatten().context("无法取得工具箱窗口句柄")?;
    let wide_text = text
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect::<Vec<_>>();
    let byte_len = wide_text
        .len()
        .checked_mul(std::mem::size_of::<u16>())
        .context("剪贴板文本过长")?;

    unsafe {
        OpenClipboard(Some(owner)).context("打开系统剪贴板失败")?;
        let _clipboard = ClipboardGuard;
        EmptyClipboard().context("清空系统剪贴板失败")?;

        let memory = GlobalAlloc(GMEM_MOVEABLE, byte_len).context("分配剪贴板内存失败")?;
        let locked = GlobalLock(memory).cast::<u16>();
        if locked.is_null() {
            let _ = GlobalFree(Some(memory));
            bail!("锁定剪贴板内存失败");
        }

        std::ptr::copy_nonoverlapping(wide_text.as_ptr(), locked, wide_text.len());
        let _ = GlobalUnlock(memory);

        let handle = HANDLE(memory.0);
        match SetClipboardData(u32::from(CF_UNICODETEXT.0), Some(handle)) {
            Ok(_) => Ok(()),
            Err(error) => {
                let _ = GlobalFree(Some(memory));
                Err(error).context("写入系统剪贴板失败")
            }
        }
    }
}

#[cfg(not(windows))]
pub(super) fn copy_text_to_clipboard(_window: &slint::Window, _text: &str) -> Result<()> {
    bail!("当前平台不支持复制到剪贴板");
}


