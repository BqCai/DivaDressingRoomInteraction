# Build from source / 从源码构建

## Plugin / 原生插件

Open PowerShell in the checkout on Windows x64 with Zig on `PATH`. Run the following to build `MikuStage.dll` in the checkout root. Pass `-Zig` and the full path to your executable to use a different Zig installation.

在 Windows x64 上进入仓库根目录，打开 PowerShell 并确认可以执行 Zig。运行以下命令后，根目录会生成 `MikuStage.dll`。也可以用 `-Zig` 指定 Zig 可执行文件的完整路径。

```powershell
.\source\build.ps1
```

For a local install, copy `MikuStage.dll` and `config.toml` to `mods/Miku Interaction Stage` in your game directory. The `settings-examples` folder contains editable examples.

本地安装时，将 `MikuStage.dll` 和 `config.toml` 放入游戏的 `mods/Miku Interaction Stage` 目录。`settings-examples` 中提供可编辑的设置示例。

## Optional arcade outfit poses / 可选街机衣装姿势

The ZIP ships the 274-outfit index. The motion archive is built on your own computer from these inputs.

- Arcade Future Tone: `mot_db.farc` and `mot_ALL_SELECTOR_POSE.farc` from its `rom/rob` folder.
- Steam Mega Mix+: `mot_db.farc`. If it is still inside `diva_main.cpk`, use a CPK tool to export `rom_switch/rom/rob/mot_db.farc` to a folder of your choice.

With Python 3 installed, close the game and double-click `Install-Arcade-Poses.cmd` in the extracted mod folder. Pick the Arcade folder when prompted. If the loose Steam database is unavailable beside the game, select the folder containing the exported Steam database. On success, both files will be under `selector-poses` beside `MikuStage.dll`. The Steam preview poses remain available without this step.

安装包附带 274 套衣装的索引。动作包使用以下文件在本机生成。

- 街机 Future Tone 的 `rom/rob` 下的 `mot_db.farc` 和 `mot_ALL_SELECTOR_POSE.farc`。
- Steam Mega Mix+ 的 `mot_db.farc`。若该文件仍在 `diva_main.cpk` 里，可用 CPK 工具将 `rom_switch/rom/rob/mot_db.farc` 导出到自己选定的文件夹。

安装 Python 3，退出游戏，从解压后的 Mod 目录双击 `Install-Arcade-Poses.cmd`。先选择街机目录。若 Steam 游戏目录中没有散装动作数据库，再选择刚导出的 Steam 数据库文件夹。成功后，两个文件会写入 DLL 旁的 `selector-poses`。跳过导入也可使用 Steam 原有的预览姿势。

You can also run the command below and choose an output folder. / 也可以用下面的命令指定输入和输出目录。

```powershell
python .\source\prepare-arcade-poses.py "D:\Arcade\rom\rob" "D:\SteamMotionDatabase" ".\selector-poses"
```
