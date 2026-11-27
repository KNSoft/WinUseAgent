# CUA 验证与部署说明

CUA 工具在 `WUA-Core.dll` 中实现。`WUA-CLI.exe` 和 `WUA-MCP.exe` 是独立入口，各自只需同目录下对应版本及架构的核心 DLL。用法见 [Agent Guide](Source/WUA-Core/AGENTS.md)、[命令参考](Source/WUA-Core/Tools/CUA/README.md) 和 [调用示例](Source/WUA-Core/Tools/CUA/Examples.md)。

## 依赖与长路径

现使用正式 NuGet 包 `KNSoft.MakeLifeEasier 1.0.13-beta` 和 `KNSoft.NDK 1.2.76-beta`。`PS_CreateProcess` 已提供 CreationFlags，原本地包和构建补丁已移除；构建步骤见 README。

文件读写及截图 OutFile 使用新版 MLE 的动态 NT 路径转换；相对 OutFile 和 Run Locate 的 Path 在 CLI 端解析，避免 Worker 工作目录影响保存或定位位置。版本信息读取和 Run Restrict 的 Program 使用扩展 DOS 路径；Restrict 保留原有令牌和环境继承行为。File Recycle 使用 Shell PIDL / IFileOperation；Shell 解析需要普通 DOS / UNC 名称，不能直接传入 `\\?\` 前缀。

正式 MLE 1.0.13-beta 的 `Shell_LocateItem` 仍有固定 `MAX_PATH` 数组及越界风险。按用户要求，PIDL 修复只保留在本地 `E:\KNSoft\KNSoft.MakeLifeEasier\Source\KNSoft.MakeLifeEasier\Shell\Shell.c`，不 commit、不 push，也没有替换 NuGet 包。使用正式依赖的 Run Locate 暂不应接收长路径；完整支持需要后续发布该 MLE 修复并更新依赖。本地修复的验证与正式包验证分别记录。

## 2026-10-13 依赖与长路径验证

在同一专用 Windows 11 x64 VM `28000.2956` 的真实 RDP Session 2 中验证；`LongPathsEnabled=0`，未改长路径策略。证据位于 `Source/OutDir/WuaLongPath-20261013`，本轮检查点 ID 为 `adab6bc4-c3f0-466c-9aae-5f1126dc91da`。

- 正式 NuGet 依赖：x64、x86 各 24 项通过，覆盖带 Unicode 和空格的普通 DOS、扩展 DOS、相对长路径；独立读取文本字节、解码 PNG，并核对回收站新增 `$I` 完整原路径及配对 `$R` 内容。
- 本地 MLE 修复版：x64、x86 各 33 项通过，另核对短、长、扩展及调用方相对路径的 Explorer 实际选择，以及目录、尾分隔符、驱动器根和缺失文件。选择按卷序列号／文件 ID 比较，兼容 Explorer 返回 8.3 名称；目标在打开目录前准备，避免复用旧选中状态。PS5 尾分隔符交付由独立 argv 程序核对。
- 两种架构的真实 `Utils/Process.c` 对短路径和 383 字符长路径返回相同产品名。最终 Run Restrict 接受普通 DOS 的 401 字符 Program，实际子进程路径和命令行已规范化为扩展路径。

最终整套 solution 的 x64/x86 Debug/Release Rebuild 和代码分析均成功：WUA 自身 0 警告，NDK 头文件每配置 9 条诊断，其他警告及错误为 0；43 个编译输入前后哈希一致。部署、调用方及 Worker 的二进制路径、哈希、SID、Session 和令牌信息分别核对。正式包未替换为本地库。

本轮仍有以下边界，未把 API 成功或测试超时当作应用成功：

- Run Restrict 的短、长路径在此 runner 中均出现 `0xc0000142` 应用初始化错误；已验证创建 API 和实际子进程，未宣称目标程序初始化成功。Run Elevate 短路径的实际文件写入和退出成功；长 Program 在 45 秒内未取得返回及可靠的写入证据，原因尚未确认。
- EXE 部署到超过 260 字符的路径时，两种架构的真实 Worker 都能启动，GDI 图片解码成功，但 WGC 返回 `0x8001FFFF`。仅增加 `longPathAware=true` 的同代码对照没有改善，因此没有改生产 manifest 或系统策略；目前应将 EXE 放在短路径目录，长 OutFile 不受这个部署问题影响。
- Explorer 已打开的长目录没有列出随后新建的文件，Locate 返回成功但未实际选中；原生文件读取、目录枚举和截图证实这一现象，具体原因尚未确认。继续以 Inspect 核对实际界面状态。

最终原生枚举、实际字节读取和 SHA-256 核对共 453 个文件／48 张 PNG，其中 71 个文件路径超过 260 字符；二次清单一致。记录见证据目录的 `evidence-final-collected.json` 和对应 bundle 的 `index.json`。VM 已恢复到本轮开始前状态并关机，只删除本轮检查点，原有两个检查点、磁盘完整链及网卡均核对保留；仅删除本轮新建的主机 DPAPI 凭据。清理结果及中间失败记录保留在 `control`。

UNC 转换保留，但本轮未进行网络共享实测。全部 GUI 操作只发生在 VM；未操作主机光标键盘、未读取主机密码文件、未休眠本机。

## 2026-10-08 虚拟机验证

专用 VM 为 `ZPigeon-Win11-26H1`，ID `BD0484E6-87F2-46CD-9E5D-43098A0B60E5`，Windows 11 x64 `28000.2956`。本轮检查点 ID 为 `e4a57ca1-82dd-4df9-834a-5925ae8d40f7`，证据目录为 `Source/OutDir/CuaVm-20261008-025643`。下列结果来自实际应用或独立 Windows 状态检查，不仅是 API 返回成功：

- 管理员真实 RDP Session 2：x64 WGC Harness 136 项、GDI Harness 123 项、x86 Harness 131 项、RPC 阴性测试 14 项通过。覆盖窗口／桌面观察、UIA RuntimeId、键鼠、Message／Paste、剪贴板恢复、窗口状态、Worker 重启及 UIA provider 卡住后的有限等待和原生观察／输入可用性。
- 管理员 100% 桌面：DPI unaware、system aware、PMv2 及各自的 RTL 镜像控件，共六组输入和 caret 坐标检查通过。
- ChildSession 46 项通过：并发 CreateChild 复用、Preview 显隐、隐藏预览下截图／UIA／输入、两次 Worker 故障恢复、父会话保护、Destroy 注销以及再次创建均经 OS 状态核对。
- 删除测试用保存凭据后，两次 Child Worker 故障恢复保持同一登录和 Explorer；重复 CreateChild 复用会话，随后 Destroy 完成。生产 CLI 没有接收或保存密码的接口。
- Windows Notepad：通过公有 CUA 命令观察、Message 输入、按键保存并关闭；独立读取保存文件确认 `WUA harness verification 中文 🙂`。
- 普通用户真实 Session 6、150% 桌面：Harness 130 项和六组 DPI／RTL 输入及 caret 坐标检查通过。runner／Worker 均为 SID 结尾 1006，admin=false、UIAccess=false、Mandatory Label RID 8192；最终二进制的跨账户 `CUA Inspect Session=2` 返回 `E_ACCESSDENIED`。

管理员测试账号 SID 结尾 1005。另一次启动验证中，Medium RID 8192 的过滤管理员调用方成功启动同 SID、High RID 12288、admin=true、UIAccess=true 的 Worker；独立 OS 检查确认仅一个 launcher 和 Worker。该项使用 VM 内临时自动同意的 UAC 策略，原值已恢复；没有验证人工 UAC 同意／取消路径。

测试仅操作 VM 桌面，未使用主机 CUA 或键鼠，未读取主机密码文件，未休眠本机。运行过程中发现并修复了 RuntimeId 有符号边界、普通用户窗口激活、当前会话 UIAccess 启动失败回退，以及原生菜单循环中的焦点／输入提示误导。每次失败的证据保留，最终回归使用部署哈希一致的二进制。

整套 solution 的 x64/x86 Debug/Release 编译和代码分析通过：WUA 自身 0 警告，NDK 头文件每配置仍有 5 条既有诊断。源码的 BOM／CRLF／行宽、项目引用、PMv2 manifest、PowerShell 5.1 语法，以及 23 个公开分支的命令和 JSON 示例均通过检查。

已恢复本轮开始前的 VM 检查点并保持关机；仅删除本轮检查点，原有两个检查点、磁盘和网卡保留。VM 内测试账户／设置由回滚还原，临时凭据 helper 正常退出并删除保存凭据；仅删除本轮两份主机 DPAPI 文件，其他凭据保留。最终 726 份证据文件逐文件 SHA-256 核对通过；记录见证据目录中的 `evidence-final-collected.json`、`auth-final-cleanup.json` 和 `vm-cleanup-result.json`。

## 行为与限制

- `ok` 表示主要 API 调用成功，不保证目标应用接受输入。操作后的观察、截图或剪贴板恢复错误不能作为自动重发输入的依据。
- 只有指定 OutFile 才截图；窗口图片包含非客户区，UIA 和 caret 已转换到对应截图像素坐标。图像、UIA、GetGUIThreadInfo 不是原子采样；HWND 没有跨调用的身份保证。
- UIA 每 Worker 使用一个 MTA 线程。超时结束调用方等待，底层请求仍需完成回收；永久阻塞的 provider 会让后续 UIA 持续忙。Element 超时后仍可能执行，不自动重发。
- Paste 按既定取舍保留 OleGetClipboard 对象，恢复前检查所有权，尽力恢复；对象引用不是独立数据快照。异常 OLE 源可能阻塞，没有严格执行时限。
- 原生菜单和移动／大小循环不输出焦点或 caret 提示，Text 拒绝向循环后面保留的编辑框输入；Keys 可用于完成或取消循环。UIA focused 只表示 provider 报告的焦点。
- Worker 按当前令牌能力尽力运行。管理员组账户尝试 UAC 和 UIAccess，失败仍可继续；其他账户直接运行。RPC 要求同用户 SID 且至少 medium 完整性。

Windows 10、旧版 Windows Server、多显示器负坐标尚未运行验证。Session 参数已预留其他 Windows 会话的路由，但仅可选择已有的同账户 Worker，不支持任意会话登录；当前只创建一个 ChildSession。

## 可选 ChildSession 设置

`CUA Session EnableChildSession` 显式启用 Windows Child Sessions，并补充默认凭据委派的 `TERMSRV/localhost` 项和密码登录设置。CreateChild 不自动修改系统配置。

委派策略位于 `HKLM\SOFTWARE\Policies\Microsoft\Windows\CredentialsDelegation`，密码登录值位于 `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\PasswordLess\Device`；两种架构均访问 64 位视图，组织策略可能覆盖本地值。这些设置不保证免除系统凭据提示。需要认证时由用户在 Windows 系统窗口输入；CLI 不接收或保存密码。保留已登录 ChildSession 可避免 Worker 重启时重新认证，隐藏 Preview 不注销会话。

## 此前主机设置：需要用户定夺

以下设置来自此前主机测试，本轮 VM 验证未修改这些主机配置：

| 设置 | 测试前 | 此前测试后 |
| --- | --- | --- |
| Windows Child Sessions | 关闭 | 启用 |
| AllowDefaultCredentials、AllowDefCredentialsWhenNTLMOnly | DWORD 1 | 未改 |
| 两个同名子键中的字符串 2147483647 | 不存在 | TERMSRV/localhost |
| DevicePasswordLessBuildVersion | 2 | 0 |

既有 `TERMSRV/*` 项未改。原值备份位于 `Source/OutDir/ChildSessionDemo-20261001/registry-backup.json` 和 `original-enabled.txt`。用户需决定保留或恢复这些设置；不能因本轮 VM 成功便视为已批准长期改变主机配置。
