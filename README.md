# AutoHouse · Mewgenics 猫舍助手

[English](README.en.md) · [安装和卸载](docs/PLAYER.md) · [猫舍手册](docs/DESK.md)

**0.8.0 RC1 试玩候选** 适用于 Windows x64 和 Steam build 27561992。请用备份过的测试槽试用。新版托管、特殊家具和浮栏仍待完整实机跨夜验证。

从 [Releases](https://github.com/zylGalaxy/Mewgenics-AutoHouse-Public/releases) 获取已发布的 Windows 玩家包。若列表为空，说明二进制包尚未公开。解压整个压缩包，退出游戏，双击 AutoHouse.exe，选择存档后点“备份并安装”。源码压缩包需要自行构建。

## 从一个房间开始

先用游戏右侧浮栏打开猫舍手册，在设置中指定受管房间。默认所有房间手动管理。详细操作在本机浏览器完成。

- **猫舍日常**　手动核对清理和分房，或在本次连接中启用次日起每日清粪、每日分房。每日最多移动五只猫。
- **家具**　根据实际库存和摆放位置预览单件、局部、指定房间或全屋布局。检查性教育书、海马、瓶盖、节育及繁殖抑制家具适用的房间。确认后逐步执行。
- **育种和出征**　保存目标，比较配对和冒险候选。出征试选不自动装盒。用户版不开放活猫处置、测试补粮或遗传增强。

## 从源码构建

准备 Windows x64、Visual Studio 2022 C++ 工具链、CMake、Python 3.12、Git 和 PowerShell 7.5 以上。在仓库根目录执行以下命令。

```powershell
pwsh -File tools/Sync-Dependencies.ps1
cmake -S . -B build/player -G "Visual Studio 17 2022" -A x64 -DAUTOHOUSE_USER_EDITION=ON -DBUILD_TESTING=ON
cmake --build build/player --config Release --parallel 6
ctest --test-dir build/player -C Release --output-on-failure
python -X utf8 tools/tests/test_player_actions.py
pwsh -File tools/New-AutoHousePackage.ps1 -BuildDirectory build/player -OutputDirectory build/package
```

打包脚本会校验固定版本的 Python 嵌入包，支持用 -PythonArchive 指定已下载的原版 ZIP。游戏资源由安装器在玩家电脑上提取。[第三方许可](THIRD_PARTY_NOTICES.md)
