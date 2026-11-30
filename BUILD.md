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

With Python 3, run the following using the `rom/rob` directories from your own Arcade Future Tone and Steam installations. The game animations stay on your computer. The mod can use the Steam preview poses without this step.

使用 Python 3，把你自己安装的街机 Future Tone 和 Steam 版的 `rom/rob` 目录作为输入。完成后把生成的 `selector-poses` 目录放在 Mod 的 DLL 旁。跳过此步骤仍可使用 Steam 原有的预览姿势。

```powershell
python .\source\prepare-arcade-poses.py <arcade-rom-rob> <steam-rom-rob> selector-poses
```
