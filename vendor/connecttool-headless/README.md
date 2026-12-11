# BRT Steam Link（实验组件）

固定版本：[ConnectTool 7a2d7aae](https://github.com/moeleak/connecttool-qt/tree/7a2d7aae95010a38badb6f6cc501a685601d9cfa)。仅复用 VPN 帧、IP 协商、Steam Networking Messages 和 Windows Wintun 层；不编译 Qt、QML、音频、更新器或 TCP 转发。原 Boost 定时器改为标准 C++ 线程。仅支持 BRT v1 Lobby，不承诺兼容上游桌面版。

## 构建与私测部署

Windows x64、CMake ≥ 3.25、支持 C++23 的 MSVC、Windows SDK、兼容的 Steamworks SDK（public/steam 和 redistributable_bin/win64）。普通玩家不需要 SDK、Qt 或 Boost，不在游戏目录部署 DLL。用开发者 PowerShell：
```powershell
.\tools\build-steam-link.ps1 -Sdk C:\SDKs\Steamworks -Wintun C:\Redist\wintun.dll -WebRtc C:\Redist\steamwebrtc64.dll
cargo build --locked
```
默认把实验组件放在 debug BRT 同级的 `components/steam-link/`；也可用 `-OutputDirectory` 为其他 BRT 构建准备独立目录。脚本不下载依赖，核对 DLL 签名；如果 CMake 不在 PATH，请传入 `-CMake`。私测预览包用 `tools/package-preview.ps1 -SteamLinkDirectory <目录> -SteamTestPreview`（其他既有打包参数不变）；默认预览包不含组件。当前组件只接受《边境》的 1364020。正式发布前确认 AppID、SDK、Wintun 和各二进制分发条件。

## 玩家流程

单账号核对（不启动游戏、不开网卡、不发送邀请）：`node tools/test-steam-boundary-live.cjs --live`。该命令同时运行监听与独立私有诊断大厅，核对实际 AppID 和本地大厅数据回读，用未标记的大厅验证拒绝加入，然后退房。需管理员权限的主机 TUN 验收另用 `node tools/test-steam-invite-live.cjs --live`。诊断大厅不是可加入的 BRT 游戏房。

两端均安装同版社区环境，Steam 在线且互为好友。联机页默认打开 Steam。房主选 PvP/PvE 和 UDP 端口，创建后 BRT 等待 TUN 就绪及本地专服持有指定 UDP 端口，再以回环地址启动房主客户端，然后显示可复制的 Lobby ID。房客输入 ID 后等待房主本人发布的游戏端口和实际 TUN 路由就绪，自动用房主 TUN IP 启动。进入 Lobby、看到成员或获得本机 IP 均不算游戏连接成功。

点击退出或关闭 BRT 会结束本次 helper，并只关闭本次创建、身份令牌仍匹配的专服；不会杀游戏或已有本地房。Steam 掉线、房主离开、地址变化或 helper 退出将结束会话，不迁移主机或自动重连。本地 / LAN 页和出发页不依赖 Steam Link。

## 安全与 IPC

### 接受 / 发出好友邀请

- 装好私测组件后，BRT 空闲时运行 `listen` helper，仅监听 Steam 回调，不建房、不创建 TUN。房主路由就绪后点「邀请 Steam 好友」；若无头进程无法显示浮层，在同一行选择好友，再点「邀请所选好友」。手动复制 Lobby ID 仍可用。
- 好友接受邀请时，helper 输出 `BRT/1 join-request <lobby-id> <friend-steamid>`。BRT 空闲时自动进入房客流程；已在 Steam 房间、本地房间或忙碌时不会退出或替换。只有原有的房主好友验证、房间端口、房主 TUN 路由均通过后才会启动游戏。
- 可直接向 BRT 传 `BRT.exe +connect_lobby 109775241012345678` 或单一参数 `"steam://joinlobby/1364020/109775241012345678/76561198000000001"`（示例 ID）。同一 Windows 用户已有 BRT 时，通过本机用户目录下的实例锁、回环端口与随机令牌转交，只接受固定长度数字消息，不转发任意命令。Steam 原生协议处理器不被替换。
- 双方须使用当前组件并拥有《边境》。`1364020` 是《边境》，改写文本不会赋予 Steamworks 授权，也不会把 Steam 默认启动目标改为 BRT。Steam 冷启动会启动该 AppID 注册的游戏；只有 Steam 启动配置或用户已有启动器**实际将参数交给 BRT** 时，BRT 才能接管。无头 helper 没有渲染窗口，调用 overlay API 不等于浮层可见。参考 [Valve 大厅文档](https://partner.steamgames.com/doc/features/multiplayer/matchmaking)、[Steam Overlay](https://partner.steamgames.com/doc/features/overlay)。

- 仅好友房，不列出公共 Lobby；核对协议、所有者、成员资格与好友关系。Windows 专用 TUN 使用 10.252.254.0/24，与已有非默认 IPv4 路由重叠则拒绝启动。只承载选定游戏端口的非分片 IPv4 UDP，拒绝其他协议与广播。不会修改整机防火墙；房主可能要单独允许该专服的 UDP 入站。
- Wintun 配置可能要求管理员权限；Steam 与 BRT 必须在同一 Windows 用户下运行。不同提权级别可能使 SteamAPI_Init 失败。不要禁用 UAC 或防火墙。不修改《边境》的 AppID 或 DLL。
- 控制：`listen`、`create <UDP_PORT>`、`join <LOBBY_ID>` 或 `+connect_lobby <LOBBY_ID>`。stdout 使用 `BRT/1`：`listening <appid>`、`join-request`、`waiting`、`ready <lobby> <local-ip> <owner-ip> <port>`、`invite <result>`、`friends [<SteamID>:<UTF8-hex> ...]` 或 `error <reason>`。管道命令：`invite` 请求浮层并枚举本账号好友，`invite <SteamID>` 直接邀请指定好友，`status` 查询，`leave` 或 EOF 退出。离线探针 `--probe-stdio` 不调用 Steam 或修改网络。
- 本机离线测试不能证明 Steam 实际穿透、中继、TUN 清理或专服监听非回环地址。发布前用两台异网 Windows、独立账号，验证 PvP/PvE、默认/自选端口、结束后重建、取消、异常断线、路由/网卡无残留及实际出生成局。
