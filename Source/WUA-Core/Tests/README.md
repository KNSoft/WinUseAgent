# GUI integration tests

`pwsh -File Stubs.Tests.ps1 -BuildDirectory <release-directory>` copies each stub into a separate directory with its matching `WUA-Core.dll`. It checks CLI help, a real tool call and mode separation, then runs `Mcp.Tests.ps1` on the MCP-only deployment.

`pwsh -File Mcp.Tests.ps1 -Executable <WUA-MCP.exe>` tests the actual stdio handshake, discovery, notification silence, framing, typed calls, errors and EOF. By default it uses a temporary file and starts no Worker. Inside a disposable VM only, add `-FixtureHandle <hex>` to check the inline PNG and failed-action observation against a live test window.

`pwsh -File CuaSandbox.Tests.ps1 -Executable <WUA-CLI.exe> -McpExecutable <WUA-MCP.exe> -ArtifactDirectory <directory> -DisposableSandbox` runs on a Windows Sandbox-capable host. CLI and MCP may come from different architectures. It checks cross-client routing, guest input, PNG delivery, failures, external close, creation by each stub and destruction. It refuses to claim a pre-existing WUA Sandbox.

Run input tests in a disposable VM's interactive session, never on the physical host or a desktop in active human use. Tests create their own GUI and independently verify received messages, text, focus, coordinates, process identity and session lifecycle. An elevated runner is needed for cross-session fault injection.

`CuaWorkflow.Tests.ps1 -Executable <WUA-CLI.exe> -DisposableDesktop` checks ordinary app launch, unique live locators across a control re-render, waits, password redaction, Esc ownership and held-input cleanup. `CuaIndicator.Tests.ps1 -Executable <WUA-CLI.exe> -ArtifactDirectory <directory> -DisposableDesktop` checks focus, click-through, independent HWND enumeration and exact fixture pixels underneath the edges and Esc hint in WGC/GDI window and desktop PNGs.

```powershell
pwsh -File CuaHarness.Tests.ps1 -Executable <WUA-CLI.exe> -ArtifactDirectory <directory> -TestServerRestart -TestUiaTimeout
pwsh -File CuaTransport.Tests.ps1 -Exe <WUA-CLI.exe> -SessionId <id>
pwsh -File CuaSessions.Tests.ps1 -Executable <WUA-CLI.exe> -ArtifactDirectory <directory> -DisposableChild
pwsh -File CuaDpi.Tests.ps1 -Executable <WUA-CLI.exe> -ArtifactDirectory <directory> -RequireScaledDesktop
```

Harness tests use WGC by default; `-Backend gdi` exercises GDI. `-ReuseServer` preserves an existing Server and is incompatible with TestServerRestart and TestUiaTimeout. These are test-runner switches. Transport tests require a running Server and never stop it. Session tests refuse to reuse or destroy another test's child.

Public calls select an exact numeric Windows Session ID, or omit Session for the caller's session. Handle is a hexadecimal HWND; omit it or use zero for the desktop. Window coordinates and screenshots use the full window, including its non-client area. UIA actions use Handle and the native RuntimeId from Inspect. Tests cover activation, minimize/maximize, obstruction, UIA/focus/caret and standard listbox selection, mouse buttons and double-click messages, requested and failed OutFile, Message/Paste text, OLE clipboard restoration and WM_CHAR/WM_UNICHAR. Error tests verify common HRESULT output and Inspect guidance after uncertain delivery. Fixture counters detect unintended replay, including a cancelled RPC call waiting for the input gate. TestUiaTimeout stalls a fixture provider, verifies bounded waiting and native captures from the same Worker, then checks real mouse input received by another fixture; it does not claim to cancel the provider call.

Session tests run synchronous CreateChild in hidden caller processes so the runner can inspect pending login and the parent's responsiveness. They cover same-child reuse, numeric routing, actual preview visibility, bounded Worker recovery without replacing the authenticated logon and destruction. Add `-ConfigureChildSessions` only inside a disposable Hyper-V guest restored from a checkpoint afterward. This calls the optional EnableChildSession command and changes guest settings; it does not save passwords or guarantee removal of the Windows credential prompt. Without that switch configuration is left untouched.

`CuaTestClient.ps1` calls the private TestRpc entry with raw UTF-8 request files and supplies independent Windows oracles. Transport tests check JSON/size validation, rejected removed/unknown fields, Worker identity, unavailable sessions and caller authorization over local Windows RPC. TestRpc does not start a Server. RPC runtime framing is not a custom harness protocol. Private requests contain method and params only; all replies use the same success/error structure as other WUA tools.

DPI tests compare caret coordinates against an oracle in the target's UI thread and independently measure frame origins with Win32/DWM. They cover unaware, system-aware and PerMonitorV2 windows, including mirrored controls. `-RequireScaledDesktop` requires scaling above 100%; omit it for a baseline run. Preserve evidence outside the source tree, normally under Source/OutDir.

`CuaPaths.Tests.ps1 -Executable <exe> -ArtifactDirectory <directory>` validates paths longer than MAX_PATH with Unicode names: ordinary DOS, extended DOS and relative paths for Text Inspect, PNG output and File Recycle. It checks independently generated text bytes, decodes saved PNGs and verifies the Recycle Bin's new $I metadata plus matching $R bytes. Evidence remains under a unique directory. Run it only in a disposable VM's interactive session.

The optional `-TestLocate` long-path suite is for the future fixed MLE build after removing the guard in Locate.c. Official 1.0.13-beta uses a MAX_PATH buffer: the released harness rejects longer resolved Locate paths before calling MLE. The suite matches file IDs for short, long, extended and caller-relative paths, directories, trailing separators and a drive root. Targets are prepared before opening their directory so selection tests do not depend on Explorer updating an existing view. Stop the test-owned Worker before changing binaries; its executable must match this runner's build.
