# Boundary Resurrection Toolkit

**BRT 工具箱**是基于 Boundary 社区工具箱独立开发的 Windows 启动器，运行玩家自己安装的 Steam 版《边境》。从[玩家安装与联机指南](docs/PLAYER_GUIDE.md)开始；新玩家可以从出发页安装社区组件。BRT 的启动页、标识和验收工作由本项目维护，社区对局组件来源与许可见[来源清单](tools/component-sources.txt)。

## 近期更新

- 并入 19.20.71 的三项登舰作战（Museum）修复：开局不再直接跳结算、不再多出复制体、局内只保留一套 HUD。
- 异地好友使用实验性 Steam 房间（创建或输入 Lobby ID）；本地专服、LAN 直连与单人 PvE 保留。
- 下载代理选择增加自动选择入口，并按测速延迟优先排列可用节点。

## 快速入口

- 架构说明：[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- 代码地图：[docs/CODE_MAP.md](docs/CODE_MAP.md)
- 代码规范：[docs/STYLE.md](docs/STYLE.md)
- 本地开发：[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)
- 发布流程：[docs/RELEASE.md](docs/RELEASE.md)
- 常见问题排查：[docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md)

## 技术栈

- UI：Slint 1.16
- 主逻辑：Rust 2024
- 网络：blocking `reqwest`，后台线程执行
- 压缩包：`zip`
- 运行时诊断：`sysinfo`、`netstat2`
- Windows 集成：`windows`、`winreg`
- Steam 联机：[无头组件构建与测试](vendor/connecttool-headless/README.md)

## 常用命令

```powershell
cargo fmt --check
cargo test --locked --bin BRT
cargo build --locked --release --bin BRT
```

此分支默认生成独立启动器 `target/release/BRT.exe`。玩家测试包不内嵌私有载荷、Node.js、玩家档案或游戏文件。验收边界见[协作交接](docs/HANDOFF.md)。

## 重要约束

- 不要在 Slint 回调里做耗时文件、网络或进程操作；放到后台线程，通过 `AppMessage` 回到 UI。
- 不要把在线下载的 ProjectRebound、BoundaryMetaServer、Node.js 目录放进内嵌 payload。
- 从 19.21.0 起，设置页通过本仓库的 GitHub Release 校验并安装更新。19.20.69 需要一次手动迁移。
- 不要上传 PowerShell 脚本或本地临时构建文件。
