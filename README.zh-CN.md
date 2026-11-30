# 歌姬互动换装与 PV 互动 0.16.1

**Windows x64 · Steam build 11004484**

[下载（Releases）](https://github.com/BqCai/DivaDressingRoomInteraction/releases) · [English README](README.md)

在《初音未来 Project DIVA MEGA39’s+》的 **PV 中**与角色互动：抓住并摆动手臂、腿、头、躯干、头发和衣物，用手指戳身体。互动时可以用 FreeCamVR 时停。也可用于 VR。

安装包包含 `Miku Interaction Stage`。换装预览和桌面 PV 基础互动可直接使用。PV 锁定角色、时停和 VR 手柄需要单独安装 [Zaknafein-rgb 的 FreeCamVR](https://github.com/Zaknafein-rgb/DivaDressingRoomInteraction/releases/tag/Timestop_Interaction)。

## 安装

1. 安装 [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader)。
2. 下载本站 Release，将 `Miku Interaction Stage` 解压到游戏的 `mods`。若需要 PV 锁定和时停，从上面的作者预发布中只取 `FreeCamVR` 文件夹，放至相同目录。配置了 `priority` 时同时列出两项。
3. 想用 VR：照常安装 divaVR 并配好 OpenXR 运行环境（Quest Link / Air Link / Virtual Desktop）。FreeCamVR 通过同一个 OpenXR 会话读取手柄。
   本包**不包含** divaVR：它是第三方 mod，发布在 Discord（https://discord.gg/lewddiva），没有允许转载的许可，请到那里获取。
   配合 FreeCamVR 默认的 `vr_render_scale = 1.3`，推荐把 `divaVR/config.toml` 里设为下面的值（原版 -50 对应渲染倍率 1.0，改渲染倍率时按比例调整）：

   ```toml
   eye_offset = -65.0
   ```

已知冲突：替换角色渲染流程的 mod（例如 *X Song Pack*）会让互动 mod 找不到角色，请禁用。*Blushing Accessory* 这类脸部网格 mod 在脸部被戳变形时可能出现撕裂。

## 快速上手（PV）

1. 开始一首 PV。按 **F8**（FreeCamVR）把相机锁定到角色；按 **T** 切换到下一个角色。
2. 按 **P** 时停（可选；PV 播放中也能互动）。
3. 按 **F6** 开始和锁定的角色互动，再按 **F6** 或 **Esc** 结束。

## 操作

### FreeCamVR

| 键盘 | Quest | 功能 |
| --- | --- | --- |
| F8 | 右手 A | 开 / 关相机锁定 |
| T 或 F10 | 右摇杆按下 | 切换到下一个角色 |
| P | 右手 B | 时停 / 解除时停 |
| W / S | 左摇杆上 / 下 | 拉近 / 拉远 |
| A / D | 摇杆左 / 右 | 绕角色转圈 |
| 空格 / Ctrl | Y / X | 升高 / 降低 |
| 方向键 | | 转向 / 俯仰 |
| 鼠标右键拖动 | | 环视（桌面模式，互动时关闭） |
| Z / X | | 缩放；VR 中为放大 / 缩小世界比例 |
| F9 | | 复位 |

所有按键都可以在 `FreeCamVR/config.toml` 里修改。

### Miku Interaction Stage

| 鼠标 / 键盘 | VR | 功能 |
| --- | --- | --- |
| F6 | | 开始 / 结束互动 |
| F5 | | 显示 / 隐藏提示 |
| 在身体上左键拖动 | 握持键（grip） | **抓握**：前臂 / 小腿 = 双骨骼 IK，上臂 / 大腿 = 整条肢体，头部，头发 / 衣物链，胸 / 背 = 让身体倾斜，髋部 = 拉动骨盆（脚保持着地） |
| 右键单击 | | 切换左键的**戳**模式 |
| 按住左键（戳模式） | 扳机，指尖贴在皮肤上 | **戳**；拖动可让凹陷跟着滑动；VR 中凹陷深度取决于指尖戳进去多深 |

VR 中画出来的手会固定在抓住的位置上（肢体跟不过来时不会再陷进身体里），戳的手指会停在凹陷底部。

如果 FreeCamVR 已锁定角色，互动会随锁定目标切换。未加载 FreeCamVR 时，默认与舞台上第一个可用角色互动。

## 调整戳的手感

在 `Miku Interaction Stage/config.toml` 的 `[poke]` 段。互动中修改并保存，大约一秒内生效。每个键都有注释，主要的几个：

| 键 | 作用 |
| --- | --- |
| `depth_mm` | 完全按下时的凹陷深度 |
| `tip_radius_mm`、`finger_thickness_mm` | 指尖大小 / 手指粗细（防穿模） |
| `fat_spread` | 凹陷有多软、多宽（脂肪回弹） |
| `<部位>_soft`、`<部位>_radius_mm` | 各部位的深度倍率和影响范围（finger、hand、foot、breast、belly、chest、thigh、knee、shin、upper_arm、forearm、neck、cheek_mouth、eye_nose、skull、other） |
| `shear_max_mm`、`push_shear`、`shear_bulge` | 手指拖动或斜着戳时带动皮肤：前方堆起、后方拉伸 |
| `finger_angle_deg` | 鼠标戳：手指戳入皮肤的角度 |
| `refine_edge_mm` | 运行时在凹陷周围细分粗糙网格（0 = 关闭） |

## 说明

- `MikuStage.log`（互动）和 `FreeCamVR.log` 能解释大多数问题：找到了哪些关节、抓到了什么、戳的耗时。
- 骨骼特殊的服装会按动作骨骼和服装自带的父子关系处理；如果某个部件还是跟不上，日志里 `ex parents: …` / `actor items …` 这几行会说明原因。
- 装不装高刷（High Frame Rate）mod 都能时停。没装时，游戏自带的帧率限制器会在冻结的时钟上一直等下去；FreeCamVR 会检测到这个等待（第一次时停时画面会顿约 0.25 秒），然后只给这一处调用真实时间。日志里 `[freeze] rendering stalled … (real time)` 这一行就是它。如果画面仍然停住 1.5 秒，时停会自动解除。
- 编译方法见 [BUILD.md](BUILD.md)。FreeCamVR 的源码随作者的预发布提供。

## 换装预览

在《初音未来 Project DIVA MEGA39’s+》的换装预览里与角色互动。Mod 沿用当前预览灯光、换装背景、角色模型和物理，增加鼠标手势、衣装专属动作和可保存的好感度。 本版本中开关互动改为 **F6**（原为 F8），开关提示为 **F5**。

### 前置依赖

| 项目 | 用途 |
| --- | --- |
| 《初音未来 Project DIVA MEGA39’s+》Steam 版，Windows x64，build **11004484** | 所有功能。[Steam 商店](https://store.steampowered.com/app/1761390/Hatsune_Miku_Project_DIVA_Mega_Mix/) |
| DivaModLoader | 所有功能。先按上游说明配置游戏目录。[DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader) |

### 安装和进入互动

1. 退出游戏。下载本页顶部的安装包，把整个 `Miku Interaction Stage` 文件夹解压到游戏的 `mods` 目录。确认 `config.toml` 和 `MikuStage.dll` 都在 `mods/Miku Interaction Stage` 下。更新时，先备份 `affinity.ini`、`interaction-poses.ini` 和 `interaction-settings`，再把旧 Mod 文件夹移出 `mods`。安装新版后，可将备份复制回去。
2. 使用 DivaModLoader 启动游戏。如果已配置 `priority` 列表，将 `Miku Interaction Stage` 加入列表。
3. 打开游戏的「自定义」，选中服装，在弹出的菜单里点「预览」。看到角色预览后让游戏窗口保持在前台，再按 **F6**。进入后相机会拉近，换装界面会隐藏。

互动期间静音游戏的音乐流，包括仍在播放的试听歌曲。退出后恢复原音量。

| 区域 | 操作与反馈 |
| --- | --- |
| 头顶 | 按住左键慢拖。歌姬会自然闭眼、轻轻微笑。左右拖动带动头和肩胸，向上推远，向下拉近。停约 0.7 秒后手掌收拢。 |
| 脸颊 | 按住左键捏拉。长按约 1.2 秒或拉得太远会扣 1 点好感度，每次按住最多扣一次。按右键或 **T** 切换指尖轻戳。 |
| 鼻尖 | 左键轻点。按住约 0.4 秒变为轻捏，扣 1 点好感度。 |
| 重音蒂特公式服裙边 | 点粉色裙边提起。提起时按住一侧裙边轻拖，重音只移动同一侧的手，松开后裙边轻晃回位。短点裙边放下，重音松手后会轻顺两侧裙褶。 |
| 嘴唇 | 按住左键可持续亲吻。 |
| 胸部 | 紫色标记亮起后按住左键轻拖。手的位置与朝向跟随当前衣料，上身随拖动轻微转动，松手后回正。持续按住会出现爱心并增加好感度。 |

重音提起裙摆时会微抬眉心、轻轻眯眼，露出含蓄的笑和更明显的原版腮红。保持姿势时每约 1.45 秒增加 1 点好感度。放下立即停止计分，表情逐渐恢复，腮红随后淡出。

提裙时主镜头维持原来的近景。重音公式服进入互动后，按 **F10** 独立开关右下角低机位小窗。小窗沿用游戏的换装背景和色彩处理，皮肤光照和泛光按小窗镜头单独计算。裙摆放下时，小窗也可以保持开启。

初音未来、巡音流歌、MEIKO、重音蒂特和弱音白使用自动服装适配。更换服装后，模组会重新从当前上衣的蒙皮网格计算接触点和法线。缺少独立衣料骨时仍可跟随表面和带动上身，局部衣料位移会跳过。定位失败时，这件衣装仍可使用其他兼容互动。

初音的接触范围围绕衣装自带的胸部骨骼取值，所以原版服装的领带结、胸前的挂饰等向前凸起的部件不会被当成接触点，左右两侧各落在胸部本体上。

慢速摸头和持续亲吻也会获得好感度。好感度共用原有进度，存于 Mod 目录的 `affinity.ini`，上限为 100。旧进度超出 100 时，进入互动会把存档归整到 100。摸头和亲吻会触发原生腮红，松手约 2.7 秒后开始淡出。满 12 点后，互动时保留浅腮红。

**F5** 开关左下角的说明。**F6** 或 **Esc** 退出互动。

**Page Down** 向前、**Page Up** 向后切换衣装姿势，**Ctrl+Page Down** 为当前衣装保存。退出时恢复进入前的姿势。未安装 FreeCamVR 时也可用 P、Shift+P 和 Ctrl+P。ZIP 附带 274 套衣装的街机姿势索引和 `Install-Arcade-Poses.cmd`。解压后可运行它，从自己的游戏文件生成动作包。详见[街机姿势安装](BUILD.md#optional-arcade-outfit-poses--可选街机衣装姿势)。

卸载时，把整个 `Miku Interaction Stage` 文件夹移出 `mods`。可以先备份好感度文件 `affinity.ini`。

MEIKO 原版与 V3 的微笑、唇部和眉眼动作现在使用较轻的力度。拖动时上身绕当帧胸椎支点小幅转动，松手后回正。重音蒂特和弱音白的原版服装同样采用较轻的动作，重音蒂特的接触范围适配了原版侧身站姿。初音沿用标准力度。

### 想调整当前衣装时

只想使用互动的话，选中衣装、进入「预览」，然后按 **F6** 就可以。新增兼容衣装会自动适配，不需要填写设置。

| 你想做什么 | 在衣装预览里按什么 |
| --- | --- |
| 调整这件衣装的表现 | **F7** 自动创建并打开 `outfit-settings.ini`。例如可填 `ClothPercent=70`。 |
| 为自定义角色填写不同的骨名 | **Shift + F7** 自动创建并打开 `character-rig.ini`。同一角色模型的多件衣装共用它。 |

两份文件都已经绑定到当前衣装或模型，保存在 `interaction-settings` 下。示例可在 `settings-examples` 中查看。**留空沿用自动值**。保存后退出并重新进入互动即可生效。

旧版中文路径的配置会继续生效。首次用快捷键打开时，安装中的 Mod 会把旧配置的已填值复制到新建的英文文件。之后用快捷键编辑英文文件即可。

### 骨名和衣装选项

自定义角色沿用兼容的游戏成年角色槽和换装预览骨架时，可填写上衣蒙皮里实际使用的胸部参考骨、左侧衣料骨和右侧衣料骨。左右按角色自己的方向填写。衣料骨可填 `none`，以停用这一侧的局部位移。

衣装设置还可覆盖本衣装的骨名。`ClothPercent`（衣料跟随强度）可填 0–150，`FacingPercent`（侧身接触阈值）可填 15–95。大多数衣装保持留空即可。已有的 `interaction-rigs.ini` 会继续读取，同级的新设置优先使用已填写的项目，衣装设置优先于角色设置。

### 衣装扩展

附加 DLL 可以包含 `source/OutfitExtension.h`，从已加载的 `MikuStage.dll` 获取 `MikuInteractionSetOutfitCallback`。回调会收到衣装进入、互动帧和离开事件，可以用 `outer_object` 将额外效果限定在单件衣装。附加 DLL 在自己的 `OnFrame` 注册一次，回调用于同步游戏表现。事件数据只在回调期间有效。

```c
static void on_outfit(const MikuOutfitEvent *event) {
    if (event->abi != MIKU_OUTFIT_ABI || event->size < sizeof(*event)) return;
    if (event->outer_object != my_outfit_object) return;
    if (event->event == MIKU_OUTFIT_ENTER) start_my_costume_effect();
    if (event->event == MIKU_OUTFIT_LEAVE) stop_my_costume_effect();
}
```

宿主保留一个回调，可由附加 DLL 在内部按衣装分发。注册函数返回先前的回调。接入方应在同一个游戏线程注销，再卸载自身 DLL。回调可读取 `gesture`、`contact` 和 `torso_ready`，避免对未初始化的模型运行依赖接触区域的效果。

### 常见问题

**F6 没反应。** 检查游戏是否为 build 11004484、Mod 是否启用，以及 `config.toml` 和 `MikuStage.dll` 是否都在 `mods/Miku Interaction Stage` 下。打开衣装的「预览」后，在游戏窗口按 F6。

**导入的衣装互动项较少。** 自动适配需要兼容的模型与骨架。按 **F7** 或 **Shift+F7** 查看当前衣装或角色的设置。

**F5 或 F6 打开了游戏测试菜单。** Debug 3.0 的 EnableDebugMode 占用这两个键。使用互动时把它移出 DivaModLoader 的加载列表。

### 从源码构建

在 Windows x64 下安装 PowerShell 和 [Zig](https://ziglang.org/download/)，然后在仓库根目录运行：

```powershell
.\source\build.ps1
```

若 Zig 没有加入 `PATH`，可传入 `-Zig 'C:\path\to\zig.exe'`。编译产物 `MikuStage.dll` 位于仓库根目录。详见 [BUILD.md](BUILD.md)。

## 许可证和署名

感谢 [Zaknafein-rgb](https://github.com/Zaknafein-rgb/DivaDressingRoomInteraction/releases/tag/Timestop_Interaction) 贡献 PV / VR 互动。更新详见 [CHANGELOG.md](CHANGELOG.md)。

本项目的原创源码、构建工具与文档采用 [MIT License](LICENSE)，版权为 © 2026 BqCai and contributors。本 Mod 为独立同人项目。游戏资源、角色及第三方内容的权利归各自权利人。授权范围、依赖和素材署名见[版权与第三方声明](THIRD-PARTY-NOTICES.md)。

欢迎在 [GitHub Issues](https://github.com/BqCai/DivaDressingRoomInteraction/issues) 提交问题，附上游戏 build、Mod 和加载器版本、衣装名称及复现步骤。版本变更见 [更新记录](CHANGELOG.md)。
