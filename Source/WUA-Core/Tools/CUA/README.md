# CUA tools

Runtime support and validation target Windows 11. Older Windows releases are not verified.

The [agent guide](../../AGENTS.md) describes the workflow. See [command lines and JSON examples](Examples.md). Use `WUA-CLI.exe CUA <Command> [Name=value]`; a leading hyphen is optional. Command, parameter and Keys key names are case-insensitive. Quote an entire argument containing spaces.

`WUA-MCP.exe` without arguments serves MCP over stdio; see [client configuration](../../../../README.md). `tools/list` is the MCP reference; `WUA-CLI.exe Help [tool] [command] [operation]` is the CLI reference. MCP keys are an array (`["CTRL","A"]`); handles and runtime IDs stay strings even if all digits. `screenshot: true` returns a PNG image content block (up to 8 MiB); `outfile` saves to disk instead. The text content block carries the complete native JSON reply, including any observation on error. `isError` reflects `ok=false`, not a supplemental image failure.

## Parameters and results

| Parameter | Meaning |
| --- | --- |
| `Session` | Normally omit to use the user's current desktop. For a [different desktop](#sessions), use its numeric Windows session ID or `Sandbox` after CreateSandbox. |
| `Handle` | Hexadecimal window handle from Inspect's `window_handle`. Omit or use 0 for the desktop where supported. |
| `OutFile` | Request a PNG at this path. Relative paths resolve in the caller's directory. Without it, return information without taking a screenshot. |

Success returns `{ "ok": true, "result": ... }`, with null when the command has no result. Failure reuses the other tools' format: `ok=false`, `hresult`, `hresult_text` and `details`, with a nonzero exit code. `ok` reports API completion; check the application's resulting state in the returned inspection.

Input and window operations return fresh inspection information. If their main API succeeds but subsequent observation, screenshot or clipboard restoration fails, `ok` stays true and `result.observation_error`, `image_error` or `clipboard_error` describes the supplemental failure using the same error format. The operation is not undone. On input failure or a lost response, inspect before continuing; some input may already have occurred.

## Inspection and windows

| Command | Parameters |
| --- | --- |
| `CUA Inspect` | `[Handle=<hex>] [Session] [OutFile] [MaxDepth=0..64] [MaxNodes=1..1024] [Root=<runtime-id>] [NameContains=<text>] [Role=<role>] [OnlyInteractive=true] [Process=<exe>]` |
| `CUA Window` | `Action=Activate|Minimize|Maximize|Close Handle=<hex> [Session] [OutFile]` |

Desktop inspection observes the virtual desktop, lists top-level windows and inspects foreground UIA. Window inspection includes owned dialogs, UIA and processed input context. All window observations include the nonclient area. Minimize and Close return desktop context; Close may display the application's confirmation dialog.

UIA defaults to depth **32** (root = 0) and **256** visited nodes. `uia_truncation_reason` identifies `max_depth`, `max_nodes`, `timeout`, `uia_error` or `json_byte_budget`; on truncation the result includes the effective limits and `uia_reached_depth` when nodes were observed. A depth limit prunes that branch only. For a crowded tree, pass a previously observed `runtime_id` as `Root` with the same window Handle. Budgets then apply from that element. This is a fresh traversal of a live subtree; it does not resume an old snapshot.

`Role` matches the returned localized role exactly; `NameContains` is a substring. Both ignore case. `OnlyInteractive` keeps enabled elements that have keyboard focusability or a supported action pattern. These filters combine, reduce **returned** elements, and do not raise traversal budgets. `uia_visited` is the pre-filter count. `parent` indexes the nearest returned ancestor, if any. Desktop-only `Process` matches the executable basename in the windows list; UIA still targets the foreground. Inspect the matching window's handle next.

A missing `point_image_px` has `point_unavailable_reason` (e.g. `offscreen`, `disabled`, `zero_size`, `outside_frame`, `geometry_changed`). Do not invent a point. For supported tree/list items use Select, which can also scroll the item into view depending on the provider.

`page_title` and `url` are best-effort summaries of an observed visible browser document. `url` requires an HTTP(S) document value; the harness does not infer navigation from text typed in the address bar. `focused_control_text` is included when current focus and a non-password UIA text/value are observed. Missing fields are unknown; these samples are not atomic.

All returned coordinates start at the screenshot's upper-left corner. Desktop coordinates start at the virtual desktop's upper-left corner, even when monitors have negative Windows coordinates. Window coordinates start at the full window's upper-left corner. UIA `bounds_image_px` and `point_image_px` already use that coordinate system. Copy the point directly into Mouse with the same Handle and Session; do not convert screen, client or DPI coordinates. Missing or inconsistent geometry produces no pointer point.

Covered window content can still be observed. Window input restores and raises the target, then verifies hit testing. A visible Click, DoubleClick or Down can activate it through normal Windows mouse handling even when Windows denies programmatic foreground activation. The application may consume that first click; inspect rather than automatically clicking again. An obstruction or modal blocker produces an error before input. Keys, Text and other mouse operations require the actual foreground target. Desktop input uses the current screen destination.

`interaction` interprets GetGUIThreadInfo into focus, capture, menu and move/size information. Its state is current for a consistent foreground sample, background for an observed background window, changed when sampling detects a transition, or unavailable when no usable context was obtained. Background retained focus is omitted. Native menu and move/size loops also omit focus and caret hints; finish or cancel the loop with Keys before Text. ESC may step back one menu level; inspect the new state before continuing. These checks do not guarantee focus remains unchanged until the next call. UIA failure/truncation is reported separately. `caret_hint` is a position hint, not an input target.

```powershell
WUA-CLI.exe CUA Inspect OutFile=desktop.png
WUA-CLI.exe CUA Inspect Handle=<hex> OutFile=window.png
WUA-CLI.exe CUA Window Action=Activate Handle=<hex>
WUA-CLI.exe CUA Window Action=Minimize Handle=<hex>
WUA-CLI.exe CUA Window Action=Maximize Handle=<hex>
WUA-CLI.exe CUA Window Action=Close Handle=<hex>
```

## Input

| Command | Parameters |
| --- | --- |
| `CUA Mouse` | `Operation=Click|DoubleClick|Move|Wheel|Drag|Down|Up X=<n> Y=<n> [Handle]` |
| `CUA Text` | `Text=<literal text> [Method=Message|Paste] [Handle]` |
| `CUA Keys` | `Keys=CTRL+A` (1-8 unique key names), `[Handle]` |
| `CUA Element` | `Operation=Invoke|SetValue|Toggle|Select|Click Handle=<hex>` and one locator; `Text` for SetValue |

These commands accept Session and OutFile. Mouse defaults to Button=Left; Click, DoubleClick, Down, Up and Drag also accept Right, Middle, X1 or X2. Wheel uses `Delta=120 Axis=Vertical|Horizontal`; positive is up/right. Drag requires ToX/ToY in the same screenshot coordinate system and optionally DurationMs. Prefer Drag for a complete gesture; Down/Move/Up remain available for scripts.

Text and Keys use current focus. With Handle, the harness activates the window and verifies that the focused control belongs to it. Click the intended edit control first.

Message is Text's default: probe WM_UNICHAR support, otherwise use WM_CHAR for a Unicode control. It leaves the clipboard untouched. Paste retains the original OLE object, supplies temporary Unicode text and sends Ctrl+V. It restores the object on a best-effort basis if clipboard ownership is unchanged; restoration does not guarantee that every original format remains readable. A new clipboard owner is left intact.

An Element locator is either `RuntimeId` (copied unchanged from Inspect), exact `AutomationId`, or the numeric `ControlType` and exact `Name` from Inspect. For the latter two, `Root=<runtime_id>` scopes the search to a subtree. WUA waits briefly for a unique enabled match (also on-screen for Click), resolves it again, then submits the action **once**. `WaitMs=1..15000` sets the budget; a runtime ID without `WaitMs` is resolved immediately. Multiple matches fail with candidate runtime IDs. Click still verifies a live physical point and does not scroll. Prefer an advertised `patterns` operation; SetValue can bypass normal keyboard behavior.

`CUA WaitFor` (`cua_wait_for`) accepts `State=present|absent|visible|enabled|text` and `WaitMs` (default 5000, max 15000). For an element pass the same window Handle and locator; `State=text` requires exact `Text`, and refuses password controls. For a window use its nonzero `Handle` or exact, case-sensitive `Title` (title searches visible top-level windows). Timeout returns the last sample: `matches=-1` means unknown. A missing root, failed provider or deadline never establishes absence. Waits do not send input.

### Desktop control and Esc

The first desktop action starts a round in the selected session. A click-through pale-blue gradient extends 54 logical pixels inward from each display edge. The hint at the top reads **WUA in control - Press Esc to stop**, in the system UI font. Submitting input briefly deepens the blue; after about 600 ms it returns to its resting shade. The indicator takes no focus and is excluded from WUA screenshots. Inspect and WaitFor alone never show it.

`CUA ControlStatus` (`cua_control_status`) reports `ready`, `active`, `stopped` or `unavailable`. During an active round, an external Esc ends control and is consumed, including repeats and key-up. WUA's own Esc reaches the application. Other keyboard and mouse input passes through; focus, held-modifier and hit-target checks still apply. WUA releases its held buttons and rejects further input from the stopped round. An operation already submitted to Windows cannot be undone.

Finish with `CUA ControlEnd` (`cua_control_end`). An abandoned active round also ends after a minute without an action in progress. **An Esc stop never expires in the running Worker**: observation, idle time and ControlEnd cannot clear it. Only on a new user request, call `CUA ControlBegin` (`cua_control_begin`) to start again. If the keyboard hook or capture exclusion is unavailable, desktop actions fail; observation remains possible.

```powershell
WUA-CLI.exe CUA Mouse Operation=Click Handle=<hex> X=120 Y=80
WUA-CLI.exe CUA Mouse Operation=DoubleClick Handle=<hex> X=120 Y=80
WUA-CLI.exe CUA Mouse Operation=Move Handle=<hex> X=120 Y=80
WUA-CLI.exe CUA Mouse Operation=Wheel Handle=<hex> X=120 Y=80 Delta=-120
WUA-CLI.exe CUA Mouse Operation=Drag Handle=<hex> X=120 Y=80 ToX=400 ToY=200
WUA-CLI.exe CUA Mouse Operation=Down Handle=<hex> X=120 Y=80
WUA-CLI.exe CUA Mouse Operation=Up Handle=<hex> X=120 Y=80
WUA-CLI.exe CUA Text Handle=<hex> "Text=hello" OutFile=typed.png
WUA-CLI.exe CUA Text Handle=<hex> Method=Paste "Text=hello"
WUA-CLI.exe CUA Keys Handle=<hex> Keys=CTRL+A
WUA-CLI.exe CUA Element Operation=Invoke Handle=<hex> RuntimeId=<runtime-id>
WUA-CLI.exe CUA Element Operation=SetValue Handle=<hex> RuntimeId=<runtime-id> "Text=hello"
WUA-CLI.exe CUA Element Operation=Toggle Handle=<hex> RuntimeId=<runtime-id>
WUA-CLI.exe CUA Element Operation=Select Handle=<hex> RuntimeId=<runtime-id>
```

## Sessions

Prefer the user's current desktop. Consider a child session only to avoid interrupting the user's work; single-instance apps may refuse a second copy or reuse the user's existing window. Choose Windows Sandbox only for an explicit isolation requirement: a fresh guest does not inherit the user's installed apps, files or sign-ins.

### Windows child sessions

Numeric sessions denote Windows logon desktops. CreateChild needs an **elevated parent Worker**, since that process starts the child Worker. An unelevated client may use an already elevated parent Worker. If elevation is required, launch from an administrator terminal; restarting only the client does not replace an existing non-elevated Worker. Do not stop a Worker that owns an in-use child.

```powershell
WUA-CLI.exe CUA Session CreateChild Width=1600 Height=900 Show=false
WUA-CLI.exe CUA Session List
WUA-CLI.exe CUA Inspect Session=<id> OutFile=child.png
WUA-CLI.exe CUA Session Preview Session=<id> Show=true
WUA-CLI.exe CUA Session Preview Session=<id> Show=false
WUA-CLI.exe CUA Session Destroy Session=<id>
```

CreateChild defaults to 1920x1080 and a hidden preview. It waits for login, desktop and Worker readiness, then returns `result.id`. When Windows prompts for credentials, guide the user to enter their password in the system window. A retained child with matching resolution is reused; recoverable startup or Worker failures receive bounded internal retries without replacing its login. Show applies only to initial creation; Preview changes visibility without reconnecting or changing resolution. Preview and Destroy require an owned child's numeric ID and return null on success. Closing the preview or Destroy ends the child and its Worker. List reports diagnostic state; dimensions and preview visibility apply to owned children, and details/error fields appear only when present.

Workers start hidden under the same account. Standard accounts operate directly; administrator accounts try UAC elevation and UIAccess, retaining available privileges if either attempt fails. Other Windows session IDs can select an existing same-account Worker; this does not implement arbitrary-session logon or Worker startup.

`CUA Session EnableChildSession` optionally enables Windows child sessions, localhost credential delegation and password login. It reports each setting's applied/changed/error status and tries UAC if an administrator account needs write access. CreateChild never changes these settings automatically. Windows may still show a credential prompt: guide the user to enter their password in that system window. The CLI accepts no password and saves none. See [machine settings](../../../../notice.md).

### Windows Sandbox

`CUA Session CreateSandbox` (`cua_session_create_sandbox {}`) starts and connects a Windows Sandbox and waits for its guest Worker and graphics desktop. It requires Windows Sandbox and [wsb.exe](https://learn.microsoft.com/windows/security/application-security/application-isolation/windows-sandbox/windows-sandbox-cli) on Windows 11 24H2 or later. In MCP use the returned string `id` as `session`, e.g. `{"session":"Sandbox"}`. A second explicit CreateSandbox reuses a ready instance.

`Session=Sandbox` is accepted by Inspect, WaitFor, ControlStatus/Begin/End, Window, Mouse, Keys, Text, Element, App List/Launch, Run Locate, Session List and Session Destroy. Only CreateSandbox starts a sandbox. `OutFile` is on the **host**, relative to the caller; `Run Locate` and `App Launch Program` take **absolute guest paths**. The sandbox has its own apps and files. Clipboard redirection is disabled. `Session List Session=Sandbox` checks guest readiness; unqualified List enumerates Windows logon sessions. Destroy (or closing the sandbox) discards the guest.

## Other tools

`App List [NameContains=<text>]` lists matching registered Start menu display names (up to 512; narrow the filter if needed). `App Launch Name=<exact name>` or `App Launch Program=<absolute .exe> -- <argument tail>` runs in the selected session with ordinary user rights. In MCP use `app_list` / `app_launch`; `arguments` is the raw Windows argument tail for `program`, not a shell command. Launch reports `new_process`, `existing_process`, or `activation_submitted` when the shell did not supply a PID. When the reported process already owns the foreground, `window_handle` and `window_preexisting` describe that sample. A new process can hand off to an existing instance. Use WaitFor to confirm the desired window.

| Command | Parameters |
| --- | --- |
| `Run Locate` | `Path=<file or directory> [Session]`; open Explorer and select the item |
| `Run Elevate` | `Program=<path> -- <arguments>`; ShellExecute runas |
| `Run Restrict` | `Program=<path> Level=AuthenticatedUsers|Users -- <arguments>` |
| `Text Inspect` | `File=<path>`; size, encoding, BOM and line endings |
| `File Recycle` | `File=<path>`; move to Recycle Bin |

Run Elevate and Run Restrict start programs in the caller's session. For ordinary startup in another session, use `App Launch`. Outside Sandbox, relative Locate paths resolve in the caller's directory. Keep resolved Locate paths below 260 characters until the pending dependency fix is released. See [runtime design](Architecture.md) and [tests](../../Tests/README.md) for implementation details.
