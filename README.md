# ChatGPT 多开器

GhostProxifier 的 Windows x64 插件，使用 C++17 编写。多个实例共享本机安装的 ChatGPT.exe，每个实例使用独立的用户数据目录，可分别选择网络节点。

这是独立开发的第三方插件，与 OpenAI 无隶属关系。使用前请先安装包含 ChatGPT.exe 的 Windows 桌面应用。

## 安装和使用

1. 在 Ghost Proxifier 1.3.0 或更高版本的插件商店中搜索「ChatGPT 多开器」。也可以从 [GitHub Releases](https://github.com/liliBestCoder/ghost-chatgpt-launcher/releases/latest) 下载正式版 .gpkg，开启插件开发者模式后选择「从本地安装」。
2. 启用插件。使用代理时，在 Ghost 中授权插件使用对应上游节点。也可以在新建时选择直连。
3. 打开「ChatGPT 多开器」，展开顶部路径查看自动定位结果。点击「新建实例」，填写名称、选择节点并检查数据目录。
4. 点击「启动」，按 Ghost 提示确认。首次使用时在新窗口登录该账号。重复新建即可添加其他账号。「启动全部」依次提交尚未运行且目录检查通过的实例。
5. 停止前先保存工作。停止后可修改名称和节点，或移除实例。移除只删除 Ghost 中的实例配置，磁盘上的登录数据仍会保留。

![模拟宿主中的面板，使用示例数据](preview.png)

## 程序路径与目录分配

- 通过 Windows 应用包注册信息查找 `OpenAI.Codex_2p2nqsd0c76g0` 下最新可用的 `app\ChatGPT.exe`。找不到时检查本机常用安装目录，最后允许手动填写完整路径。
- 插件不读取 `targets.json`，不申请借用卡片的权限，也不复制已有账号数据。面板通过 Ghost 的自有目标接口管理插件创建的实例。
- 从 `%USERPROFILE%\Codex-Account2` 起选择空闲编号，跳过磁盘已存在的路径和插件已分配的目录。例如 2、3、4 都存在时，新实例使用 5。其他手工配置但尚未生成目录的卡片不会被检测到。目录放在 `%USERPROFILE%` 而不是 `%APPDATA%`：打包版 ChatGPT 会把 `%APPDATA%` 重定向到 `%LOCALAPPDATA%\Packages\OpenAI.Codex_2p2nqsd0c76g0\LocalCache\Roaming`，路径变长后 Skydive 的任务库（`<CODEX_HOME>\skydive\tasks\...\primary.sqlite3`）会超过 260 字符而无法创建，导致“Couldn't load saved tasks”和语音不可用。
- 每个实例将 `--user-data-dir` 参数和 `CODEX_HOME` 环境变量设置为同一绝对路径。启动前检查两者是否一致，以及是否和其他自有实例重复。
- 新建时不再回退到 `%APPDATA%`。插件会检查数据路径和上级目录；旧的 `%APPDATA%` 实例还会检查打包应用的 `LocalCache\Roaming` 对应路径。经过目录联接、目录符号链接或卷挂载点的实例不能从面板启动，“启动全部”也会跳过。正常的旧目录仍可用，首次启动前允许数据目录尚未创建。
- 如果看到目录联接提示，请先保留原实例和数据。需要继续使用原账号时，先核实真实目录并备份，再将启动参数和 `CODEX_HOME` 一起迁移到该目录。面板的“编辑”不能修改启动参数；也可以新建独立实例重新登录。不要删除联接指向的数据。插件不会自动迁移，也无法拦截从宿主或其他入口直接发起的启动。
- Ghost 的更新接口不允许修改已保存的程序路径。应用换版后若旧路径失效，先检查 Ghost 是否已更新路径。保留原有实例和数据，避免误删。
- 申请 `ghost.target.v1`、`ghost.upstream.v1`、`ghost.egress.v1`，分别用于管理自有目标、列出节点和使用已授权的上游。启动由 Ghost 审批。

## 构建和验证

需要 Windows x64、Visual Studio 2022 的 C++ 桌面开发工具、Windows SDK、CMake 和 Python 3。在项目根目录执行以下 PowerShell 命令。

```powershell
.\build.ps1
python tests/smoke.py
python tests/smoke.py --ui
```

构建输出在 `dist`。测试从安装包启动真实的插件程序，需要本机已安装 ChatGPT。测试在 NTFS 临时目录中创建联接，通过模拟 Ghost API 检查握手、程序定位、目录分配、启动拦截、生命周期及退出。`--ui` 还需要 Python Playwright 和本机 Chrome，会操作面板并在 `build` 生成截图。测试不会启动真实 ChatGPT，也不会改动 Ghost 的卡片。

## 来源

部分宿主通信和回环界面代码改自 ghost-chrome-launcher，许可见 [LICENSE](LICENSE)。打包工具来自 ghost-plugin-sdk，许可见 [tools/LICENSE](tools/LICENSE)。nlohmann/json 的许可随源码及插件包附带。
