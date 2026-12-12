# BRT 19.22.4 — 登舰修复移植

19.22.4 以 19.22.3 源码为底（分支 `19.22.4`），把 19.20.71 的登舰作战（NavalBoarding / Museum）三项修复模块移入玩法补丁链，并发布 19.22.4 预览玩家包。其余 19.22.x 模块、配装、联机与安装流程不变。

## 版本构成

| 项目 | 值 |
| --- | --- |
| 工具箱版本 | **19.22.4**（`Cargo.toml` / `Cargo.lock` / Windows 资源版本） |
| 玩家包 | `BRT-19.22.4-preview-win64.zip` |
| 玩法组件 | `components/gameplay/live71a/Payload.dll`，1,727,488 字节 |
| 组件 SHA-256 | `ffbc86f85e866a906e2284040d0850c3efba6e908dadd77c3d19526f6d2e26a0` |
| 上游固定源码 | `74c68ac3e6007c36248c442a281c2b7b831cc53a` |
| 组件补丁集合 | 19.22.3 的 35 份 + 本版 3 份 = **38 份** |
| 头文件 | 50 份 + 3 份 = **53 份** |
| 构建标记 | `[BRT-PAYLOAD] live71a … patches=38 … naval-balance=1 naval-spawn=1 naval-hud=1` |
| 组件固定值 | `tools/live71a.sha256` 与 `src/core/live71a_install.rs` 的 `SHA` 同步更新 |

## 三项修复（来自 19.20.71）

| 模块 | 作用 | 与 19.20.71 的关系 |
| --- | --- | --- |
| `naval-round-balance` | 开局无人机的局不再立刻结算：只在 `RoleSelection` / `CountdownToStart` / `InProgress` 且场上没有控制器时，临时把 `TeamBotMaxNums` 指向无真人一队并调用模式自己的 `SpawnBots`，随后写回原值。 | `main.patch` 与 19.20.71 逐字节一致，SHA-256 `825a7082d2d957930cf009f83ca8c3b6e21653d65a2511516767dbacb54481d4`。 |
| `naval-spawn-single` | 拦掉登舰模式开赛时重复下发的 `RestartPlayer` / `RestartPlayerAtPlayerStart`；服务端每 0.25 秒接管或清理无主残留角色，避免复制体。 | `main.patch` 与 19.20.71 逐字节一致，SHA-256 `0fede9adc79feba2dca50e0458d8796fe49e813e95bbfa49ea998e32b0c19240`。 |
| `naval-hud-isolate` | 客户端每秒折叠属于无控制器、无 `PlayerState` 残留角色的 `InGameHUD` 控件，避免两套雷达/弹药面板；容器类控件只跳过。 | 逻辑不变，插入锚点前移（见下节），SHA-256 `870170e392ab22542715af4f73e016f27bcfd2d922c9f65d00e1a85e5d908bf5`。 |

三份 `.hpp` 与 19.20.71 逐字节一致：`NavalRoundBalance.hpp`、`NavalSpawnSingle.hpp`、`NavalHudIsolate.hpp`。开关与日志与 19.20.71 相同：

| 模块 | 关闭开关 | 日志 |
| --- | --- | --- |
| `naval-round-balance` | `BRT_NAVAL_ROUND_BALANCE=0` | `Win64\logs\BRT-naval-balance-<PID>.log` |
| `naval-spawn-single` | `BRT_NAVAL_SPAWN_SINGLE=0` | `Win64\logs\BRT-naval-spawn-<PID>.log` |
| `naval-hud-isolate` | `BRT_NAVAL_HUD_ISOLATE=0` | `Win64\logs\BRT-naval-hud-<PID>.log` |

## 锚点调整：`naval-hud-isolate`

19.20.71 把 `brt::naval_hud_isolate::ClientTick(...)` 插在 `PumpPendingClientCommands` 的 `brt::room_count::Client(...)` 之后、`if (!loggedIn) return;` 之前。19.22.x 新增的 `community-dusty-asteroids` 恰好把 `brt::dusty::Tick(world, false);` 插在 `if (!loggedIn) return;` 之后，两者上下文相邻，任一方先应用都会让另一方失配。

本版把 HUD 调用前移到同一个 tick 中 `brt::bots::Menu(...)` 之前：

```cpp
    if (localPlayer == nullptr)
        return;

    brt::naval_hud_isolate::ClientTick(world, localPlayer, 0.016f);
    brt::bots::Menu(world, localPlayer);
    brt::room_count::Client(world, localPlayer);
    if (!loggedIn) return;
```

锚点依赖 `community-balanced-bots` 与 `community-room-count` 插入的行，二者都随 `-IncludePveLayers` 固定启用，因此与 `community-dusty-asteroids` 是否存在无关，模块顺序也不再敏感。调用时机仍在登录判定之前，与 19.20.71 的语义一致。

## 兼容性验证

本机（无实机对局）结果：

1. **补丁链**：38 份补丁按序 `git apply --check` 全部通过；新增三个模块排在 `community-party-spawn` 之后。
2. **编译**：MSBuild 17.14.37906 + MSVC 14.44（`v143`；上游工程默认 `v145`），`/std:c++latest /permissive-`，0 error。
3. **警告**：与 19.22.3 基线逐项一致，共 562 条（`C4309` 270、`C4369` 270、`C4244` 18、`C4834` 2、`MSB8029` 2），无新增，且没有一条涉及 `Naval*`。
4. **A/B 对比**：同一源码树的 19.22.3 基线（35 份补丁、`-BuildLabel live70`）DLL 为 1,708,032 字节，加入三项修复后为 1,727,488 字节（+19,456）。MSVC 输出不是逐字节可复现的，与 19.22.3 已发布组件（1,703,936 字节）大小不同属正常，功能差异只来自本版三项修复。
5. **导出表**：两份 DLL 的导出均为 4 个符号且完全一致，安装器与启动器依赖的模块契约未变。
6. **标记**：`patches=38 … naval-balance=1 naval-spawn=1 naval-hud=1` 已写入 DLL 的 server 与 client 两路日志字符串。
7. **安装链路**：`cargo test --release --bin BRT offline_install_repeat_and_repair -- --ignored`（`BRT_COMPONENTS` 指向本版解压包）通过：首次安装 945 个文件、重复安装「无需修复」、删表后「修复完成」，安装后 `Payload.dll` 哈希等于固定值。

## 实机复核与组件更名

- 19.22.4 首次发布的组件（`live70` 名、SHA-256 `4a1fac13…`）已由发布负责人实机复核：三项登舰修复均成功加载并生效。
- 复核后按要求把组件名称由 `live70` 改为 `live71a`，同步改动：包内目录 `components/gameplay/live71a/`、固定值文件 `tools/live71a.sha256`、Rust 模块 `src/core/live71a_install.rs`、安装提示与打包脚本参数 `-Live71aComponent`、构建标签 `-BuildLabel live71a`。
- 补丁集与头文件未变（38 份补丁、53 个头文件，全部哈希同上），因此行为与已复核版本一致；组件因重新构建产生新的 SHA-256 `ffbc86f8…`，已在固定值中更新。
- 版本号保持 19.22.4（按发布决定，不递增），玩家包重新生成并覆盖 `D:\1\BRT相关` 下的同名产物。

## 与 19.20.71 的功能模块差别

### 玩法补丁模块

19.20.71 与 19.22.4 共有的 32 份补丁逐字节一致；差别只在新增模块：

| 类别 | 模块 |
| --- | --- |
| 19.22.4 新增（登舰修复，本次移植） | `naval-round-balance`、`naval-spawn-single`、`naval-hud-isolate` |
| 19.22.4 新增（19.22.x 既有） | `community-dusty-asteroids`、`community-career-settlement`、`community-party-spawn` |
| 19.20.71 有、19.22.4 已不再应用 | `dev-rig`（仅 `-IncludeDevRig` 开发构建使用） |
| 两版构建均不应用 | `community-bot-ensure`、`community-hud-dedupe`、`community-orphan-pawn`（19.20.70 旧模块，已被三项重写修复取代）；`community-bot-team-mark`、`community-trial-birth`、`community-native-armory`（源码在树内，未接入构建链） |

### 工具箱本体

| 方向 | 内容 |
| --- | --- |
| 19.22.x 新增 | Steam 联机与原生菜单会话（`src/app/steam_link.rs`、`steam_controller.rs`、`steam_instance.rs`）、离线环境安装（`core/live71a_install.rs`）、防火墙规则（`core/firewall.rs`）、应用内更新与设置动作（`app/apply_update.ps1`、`app/settings_actions.rs`）、房主生涯结算与 Party 房 |
| 19.20.71 有、19.22.x 移除 | VNT/Tailscale 组网（`vnt_platform.rs`、`app/vnt_*`、`steam_directory.rs`、好友房/好友邀请/公开房/服务器列表）、`core/live45_install.rs`~`live47_install.rs`、`core/obsolete_components.rs` 等 |

因此 19.22.4 的联机路径是 Steam 大厅 + Party 房，不再有 19.20.71 的 VNT/Tailscale 房间；登舰修复本身只作用于玩法 DLL，与联机路径无关。

## 复现构建

```powershell
pwsh -File integrations/gameplay/community-stack/build-payload.ps1 `
  -SourceRoot <固定的 74c68ac 源码树> -OutputDirectory <新目录> -Version main -BuildLabel live71a `
  -IncludeBirthTrace -IncludePreorderReady -IncludeOwnerGameplay -IncludeNativeArchive `
  -IncludeFirstLoadout -IncludePveLayers -PlatformToolset v143
```

脚本默认取 `C:\Program Files\Microsoft Visual Studio\2022\BuildTools\…\MSBuild.exe`，找不到时按 `vswhere` 自动发现；上游工程默认 `PlatformToolset=v145`，本机只装了 v143，因此用 `-PlatformToolset v143` 覆盖（新增的可选参数，不传时行为与以前一致）。本版组件即用上述命令在本机构建。

## 玩家包

```powershell
cargo build --release --locked --bin BRT
pwsh -File tools/package-preview.ps1 -OutputDirectory D:\1\BRT相关 `
  -Live71aComponent <构建出的 Payload.dll> `
  -OfflineDirectory D:\1\BRT相关\BRT-19.22.2-preview-win64\components\offline `
  -SteamLinkDirectory D:\1\BRT相关\BRT-19.22.2-preview-win64\components\steam-link
```

产物 `BRT-19.22.4-preview-win64.zip`（`D:\1\BRT相关`，66,140,778 字节，SHA-256 `af9b5e7531962f056c26ee63fe6c458cc9211ec4e4ba5f02edfb6530f12278e3`），内容与 19.22.3 同构，仅以下不同：

| 文件 | 19.22.4 |
| --- | --- |
| `BRT.exe` | 26,308,608 字节，`ProductVersion=19.22.4`，SHA-256 `1b57b95372a3b1cd96e2545c411ab259126a26cdec87f150bed990496cf9b3c0` |
| `components/gameplay/live71a/Payload.dll` | 1,727,488 字节，SHA-256 `ffbc86f8…`（含三项登舰修复） |
| `BRT-玩家安装指南.html` | 由新版 `docs/PLAYER_GUIDE.md` 生成，含登舰修复说明与三个关闭开关 |
| `PARTY.md` | 版本行更新为 19.22.4，其余不变 |
| `components/*` 离线三包、Steam Link、配装与档案组件 | 与 19.22.3 逐字节相同（`SHA256SUMS.txt` 内部一致） |

包内 `SHA256SUMS.txt` 在打包时对每个条目逐一复算校验。

## 已知限制

- 三项修复已实机复核：组件按 `live70` 名称发布后确认三项修复均成功加载并生效；更名 `live71a` 只改组件标识与构建标签，补丁集未变。
- 死亡瞬间同归于尽导致的客户端崩溃、人机干员越界与人机移动不在本版范围。
- 未实机确认 `naval-hud-isolate` 在存在 `community-dusty-asteroids` 时的折叠顺序；两处调用互不读写同一状态，编译期已确认无冲突。
- 组件的 MSVC 输出不是逐字节可复现的：同一源码在不同时间构建会得到不同 SHA-256，发布以 `tools/live71a.sha256` 与 `live71a_install.rs` 中记录的值为准。
