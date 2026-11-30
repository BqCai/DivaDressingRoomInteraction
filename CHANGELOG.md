# Changelog / 更新记录

## v0.16.1

- Added the 274-outfit arcade pose index and a Windows launcher for local pose installation. The interaction DLL is identical to v0.16.0.
- 新增 274 套街机衣装姿势索引及 Windows 导入入口。互动 DLL 与 v0.16.0 相同。

## v0.16.0

- Integrated dressing-room outfit poses, per-outfit pose saves, neck corrections, and the F10 inset fix with the PV and VR edition.
- Added complete eye closure when patting, gentler cheek deformation near the eyes, affinity penalties for hard or prolonged pinches, and nose taps and pinches.
- Use F6 for interaction and F5 for the guide. Page Down and Page Up cycle outfit poses. FreeCamVR uses P to freeze PVs.
- Optional arcade pose generation uses the player’s own source files.

- 合并换装姿势、衣装姿势收藏、头颈修复和 F10 小窗修复，并保留 PV 与 VR 互动。
- 加入摸头闭眼、眼周轻量变形、捏脸扣好感和鼻尖轻点、轻捏。
- F6 开关互动，F5 开关提示。换装间用 Page Down／Page Up 切姿势，PV 用 FreeCamVR 的 P 时停。
- 可选街机衣装姿势由玩家从自己的资源生成。

## PV edition (2026-11-30)

- Interaction in PV playback on the character locked by FreeCamVR, including while the scene is frozen (FreeCamVR P / right B).
- VR hands via FreeCamVR (`FreeCamVR_GetHands`): grip grabs, trigger pokes; the grabbing hand sticks to the grabbed bone.
- Grab anywhere: two-bone IK for arms and legs (hinged knees / elbows, hip limits), whole-limb aim, chest / back lean, hip drag with planted feet; hair and cloth chains.
- Pokes anywhere on the body: per-part softness, membrane-over-fat dent profile, finger-shaped groove for oblique pokes, skin shear and pile-up, runtime subdivision of coarse meshes, finger collision.
- Joint positions from the motion skeleton when a costume skin lacks them; costume extra bones follow their parent links from the skin ex data.
- All poke parameters in `config.toml` `[poke]`, reloaded while playing.
- Toggle key F8 -> F6.

## PV 版（2026-11-30）

- 可在 PV 播放中与 FreeCamVR 锁定的角色互动，场景时停时也可以（FreeCamVR 的 P / 右手 B）。
- 通过 FreeCamVR 支持 VR 手：握持键抓握，扳机戳；抓握的手固定在被抓的骨骼上。
- 全身可抓：手臂和腿用双骨骼 IK（膝 / 肘铰链，髋关节限位），整条肢体指向，胸 / 背倾斜，拖动髋部时脚保持着地；头发和衣物链。
- 全身可戳：分部位软硬，膜下脂肪凹陷形状，斜戳的手指形凹槽，皮肤剪切和堆起，粗糙网格运行时细分，手指碰撞。
- 服装蒙皮缺少关节时从动作骨骼取关节位置；服装额外骨骼按蒙皮扩展数据的父子关系跟随。
- 戳的参数全部放在 `config.toml` 的 `[poke]`，游戏中修改即时重新读取。
- 开关键 F8 -> F6。

## v0.13.8

- The GitHub edition includes the native dressing-room plugin, bilingual guides, and English-named setting examples.
- The supported game version is Windows x64 Steam build 11004484.

- GitHub 发行版包含换装互动插件、中英文说明和英文命名的设置示例。
- 支持 Windows x64 Steam build 11004484。
