# Boundary Resurrection Toolkit（BRT）

> 星夜正当时，举手取梦日

BRT 工具箱由 [teacateet](https://github.com/teacateet) 与 Codex 共同制作，开发过程中使用了 AI 辅助编程与测试。玩家交流 QQ 群：**1048069240**。

BRT 是为 Steam《边境》（Boundary）玩家制作的非官方 Windows 工具箱。它把社区组件安装、本机开房和原版大厅连在一起：你可以在大厅里选干员、调整配装，再用这套配装进入本机人机对局或好友房。压缩包不含游戏本体，需要先用拥有《边境》的 Steam 账号安装游戏。

**[下载 Windows x64 玩家工具箱（ZIP，19.22.6 预览版）](https://github.com/teacateet/BoundaryToolbox/releases/download/v19.22.6/BRT-19.22.6-preview-win64.zip)** · [版本说明与校验值](https://github.com/teacateet/BoundaryToolbox/releases/tag/v19.22.6) · [玩家指南](docs/PLAYER_GUIDE.md) · [全部玩家版本](https://github.com/teacateet/BoundaryToolbox/releases)

**[19.22.6 公开预览版](docs/BRT-19.22.6.md)**：新增 Dusty 空场检查与陨石补生成，以及「设置 → 干员语音修复」（仅本机 PvE）。使用完整新版玩家包，并在「出发」重新安装社区环境。

**源码版本**：复现玩家包请使用 [v19.22.6 标签](https://github.com/teacateet/BoundaryToolbox/tree/v19.22.6)。`main` 已合入该版本，并保留了[单人 PvE 进度与结算](integrations/profile-runtime/README.md)的开发代码；这部分不在已发布的 19.22.6 玩家包中。

## 开始一局本机人机

1. 确认已安装 Steam 版《边境》**Build 14530908**。退出游戏、旧工具箱和专服，把下载的 ZIP 完整解压到新文件夹。
2. 打开新文件夹里的 `BRT.exe`，在安装向导确认 Steam 游戏目录；未检测到时可点「选择游戏目录」或「重新检测」。点 **「安装社区环境」**，看到 **100%** 和 `live71a` 已就绪后再继续。目录可写时不需要管理员权限。从旧版升级也要安装；完整 ZIP 已带离线依赖。
3. 打开 **「本机人机匹配」→「进入原版大厅」**，在游戏里选 **「人机对战」** 和难度/地图。首次提示选择地区时选「东亚（香港）」。点匹配后保持工具箱开着，等地图加载、角色出生。

**友方人机补位键是 `F9`，不是 `F8`。** 房主在游戏标题页按 `F9` 打开菜单，再选「友方人机补位 → 开启」。默认关闭，从下一场支持补位的本机 PvE 对局生效，不改变当前对局。

## 它是怎么工作的？

| 环节 | BRT 的做法 |
| --- | --- |
| 安装与升级 | 工具箱识别 Steam 安装目录，校验随包的离线社区基础组件和玩法修复 `live71a`。升级已识别的旧版本会备份原 DLL，保留玩家配装和房间设置。从 19.21.0 起支持应用内检查并更新工具箱。 |
| 从大厅进入对局 | 本机运行 Node.js 档案服务，把角色、武器和配件提供给原版大厅。支持原生人机选图、选模式与难度卡；玩家选好后，工具箱启动对应地图的社区专服，等房间就绪，再把这次匹配交给它。 |
| 本机 PvE 机动 | 19.22.5 调整 AI 加速、钩索选点和分散集合，修复 J.E.T. 连续突进距离过短的问题。 |
| 登舰作战（Museum）修复 | 19.22.4 并入三项登舰修复：开局无人机的局不再直接跳结算、拦掉开赛重复出生避免多出复制体、局内只保留一套 HUD。 |
| 首次出生与死亡换人 | 首命把镜头交回角色；主枪已进背包但双手持续空闲时，才触发原有装备动作。死亡后按 Esc 换人，即使很快点下部署，客户端也会先记住已确认的干员。若角色迟迟没有出生，本机 PvE 专服核对本次部署并走原生复活流程；等本人接管角色后再恢复移动和转向。 |
| 玩家与肩挂标敌 | 本机人机中，默认按 Z 标中敌人，或让侦察探针扫到敌人，对应职业图标会跟随目标，雷达平面上的圆点和高度线表示目标在自己的上方或下方。转身不会提前清掉有效标记；最后一个来源撤标后图标消失。运动感应器按原版规则给出范围警报。 |
| 雷达上的弹药箱 | 本机 PvE 小地图用游戏原有的弹药箱图标显示已对玩家标记的补给点；同一个箱子只画一次，超出雷达范围、失去信号或角色阵亡时撤下。 |
| 钩索再次使用 | 专服等当前地图的网络驱动就绪，再将它绑定到该地图的关卡集合。钩索仍按游戏原有的时间冷却，客户端收到结束通知后可以再次出钩。 |
| 和朋友联机 | 支持实验性 Steam 房间（进入「联机 → Steam」按需开启监听，创建房间或粘贴 Lobby ID 加入）、固定好友房（含个人主副武器配装与 Party 私有配对）以及局域网直连。 |
| 局内 Steam 昵称 | 按 Tab 打开比分板，本人姓名栏使用当前 Steam 会话的昵称；队友的公开昵称可用时显示，否则保留游戏原名。开启原版主播模式时保留匿名显示。 |

[19.22.6 版本说明与校验值](https://github.com/teacateet/BoundaryToolbox/releases/tag/v19.22.6) · [19.22.6 更新说明](docs/BRT-19.22.6.md) · [玩家安装与联机指南](docs/PLAYER_GUIDE.md) · [CircularX 死亡换人的键鼠实测](docs/BRT-LIVE39.md)

## 使用的社区项目

感谢下面这些上游项目。BRT 复用了社区已有的启动器、专服和档案服务，在它们之上补了本机匹配、配装衔接、玩法修复和安装校验。

| 项目 | 在 BRT 中的用途 |
| --- | --- |
| [STanJK/rust-boundary-tool-box](https://github.com/STanJK/rust-boundary-tool-box) | Windows 工具箱基底，提供 Rust／Slint 界面及安装、联机代码。 |
| [STanJK/ProjectRebound](https://github.com/STanJK/ProjectRebound) | 社区运行环境和专服启动器。BRT 使用 Stable、V0.8.4 发行组件；`live71a` 在其 C++ 源码和 SDK 上构建。 |
| [STanJK/BoundaryMetaServer](https://github.com/STanJK/BoundaryMetaServer) | 角色和配装档案服务。BRT 适配 ProjectRebound V0.8.4 随附的版本。 |
| [slint-ui/slint](https://github.com/slint-ui/slint) · [nodejs/node](https://github.com/nodejs/node) · [subframe7536/maple-font](https://github.com/subframe7536/maple-font) | 分别用于桌面界面、档案服务运行时，以及可选的中文字体。 |

[完整资源清单与固定版本](docs/UPSTREAM-SOURCES.md)列出了直接使用的项目及只用于协议对照的仓库。第三方组件的来源和许可证说明见[随包来源清单](tools/component-sources.txt)。

## 从源码构建启动器

在 Windows x64 上准备 Rust（MSVC 工具链）、Node.js 和 `tar`。下载 [ProjectRebound V0.8.4 的 Release.zip](https://github.com/STanJK/ProjectRebound/releases/tag/V0.8.4)，从仓库根目录运行：

```powershell
node integrations/profile-runtime/pack-release.cjs "C:\Downloads\Release.zip"
cargo build --locked --release --bin BRT
```

第一条命令先核对上游包的 SHA-256，再提取编译所需的档案服务源码；第二条生成 `target/release/BRT.exe`。只想游玩的玩家请使用上方完整 ZIP。开发者可继续阅读[项目架构](docs/ARCHITECTURE.md)和[代码地图](docs/CODE_MAP.md)。

遇到问题可以[提交 Issue](https://github.com/teacateet/BoundaryToolbox/issues)，注明工具箱版本、地图、难度和出现问题的步骤。截图或日志请先遮住 Steam 账号、外网地址和房间密码。
