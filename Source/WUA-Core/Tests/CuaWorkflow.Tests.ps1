# Run inside a disposable interactive desktop with a Worker for the same build.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Executable, [Parameter(Mandatory)][switch]$DisposableDesktop)
$ErrorActionPreference = 'Stop'
if (-not $DisposableDesktop) { throw 'A disposable desktop is required' }
$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$exe = (Resolve-Path -LiteralPath $Executable).Path
. (Join-Path $PSScriptRoot CuaTestClient.ps1)
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class WorkflowFixture {
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr w, uint m, IntPtr a, IntPtr b);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr w, uint m, IntPtr a, string b);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr w, int id);
    [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint data,UIntPtr tag);
    [DllImport("user32.dll")] public static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr tag);
}
'@
function Check([bool]$ok,[string]$label) { if (!$ok) { throw "FAIL: $label" }; "PASS: $label" }
function Call { (& $exe @args) | ConvertFrom-Json }
$file = Join-Path $env:PUBLIC ("fixture-"+[guid]::NewGuid()+".json")
$launch = & $exe App Launch "Program=$exe" -- CUA TestHost "Report=$file" | ConvertFrom-Json
if (!$launch.ok) { throw "Launch: $($launch.details)" }
$fixture = Get-Process -Id $launch.result.pid
try {
    $identity = [CuaTestClient]::ProcessIdentity($fixture.Id)
    Check (!$identity.Administrator -and !$identity.UiAccess -and $fixture.SessionId -eq (Get-Process -Id $PID).SessionId) 'Ordinary same-session application token'
    $w = Call CUA WaitFor 'Title=WUA CUA Test Fixture' State=visible
    Check ($w.ok -and $w.result.window_handle) 'Wait for the visible application window'
    $handle = "Handle=$($w.result.window_handle)"
    $hwnd = [IntPtr]([Convert]::ToInt32($w.result.window_handle,16))
    $obs = (Call CUA Inspect $handle).result
    $button = $obs.elements | Where-Object name -eq 'Increment counter'
    Check ($button.control_type -eq 50000 -and $button.automation_id -eq '102') 'Inspect provides invariant control type and automation ID'
    $duplicate = [WorkflowFixture]::GetDlgItem($hwnd,105)
    [void][WorkflowFixture]::SendMessageW($duplicate,12,[IntPtr]::Zero,'Increment counter')
    $r = Call CUA Element Operation=Invoke $handle ControlType=50000 'Name=Increment counter'
    Check (!$r.ok -and $r.details -match 'matched 2' -and (Get-Content -Raw $file | ConvertFrom-Json).clicks -eq 0) 'Ambiguous targets cannot submit input'
    $scoped = Call CUA WaitFor $handle "Root=$($button.runtime_id)" ControlType=50000 'Name=Increment counter' State=enabled
    Check ($scoped.ok -and $scoped.result.runtime_id -eq $button.runtime_id) 'Subtree scope disambiguates the same name'
    [void][WorkflowFixture]::SendMessageW($duplicate,12,[IntPtr]::Zero,'Open modal dialog')
    [void][WorkflowFixture]::SendMessageW($hwnd,0x800c,[IntPtr]1,[IntPtr]::Zero)
    $r = Call CUA Element Operation=Invoke $handle ControlType=50000 'Name=Increment counter' WaitMs=4000
    $fresh = Call CUA WaitFor $handle AutomationId=102 State=enabled
    Check ($r.ok -and $fresh.ok -and $fresh.result.runtime_id -ne $button.runtime_id -and
        (Get-Content -Raw $file | ConvertFrom-Json).clicks -eq 1) 'Wait through re-render and invoke the new button exactly once'
    Check ((Call CUA WaitFor $handle "RuntimeId=$($button.runtime_id)" State=absent).ok) 'Old runtime ID is absent after re-render'
    $r = Call CUA WaitFor $handle AutomationId=101 State=text 'Text=not yet' WaitMs=1000
    Check (!$r.ok -and $r.hresult -eq -2147023436 -and $r.result.matches -eq 1 -and !$r.result.text_matches) 'Timeout retains the last successful probe'
    $r = Call CUA Element $handle Operation=SetValue AutomationId=101 'Text=edited field'
    Check ($r.ok -and (Call CUA WaitFor $handle AutomationId=101 State=text 'Text=edited field').ok) 'Exact UIA value postcondition'
    $r = Call CUA WaitFor $handle AutomationId=104 State=text 'Text=fixture-password-secret'
    Check (!$r.ok -and $r.hresult -eq -2147024891) 'Password text cannot be probed even for equality'
    $r = Call CUA WaitFor $handle AutomationId=no-such-element 'Root=1,999999' State=absent WaitMs=300
    Check (!$r.ok -and $r.result.matches -eq -1) 'Failed scope is unknown, never a successful absence'
    [WorkflowFixture]::mouse_event(1,1,0,0,[UIntPtr]::Zero)
    $state = Call CUA ControlStatus
    [WorkflowFixture]::keybd_event(0x70,0,0,[UIntPtr]::Zero)
    [WorkflowFixture]::keybd_event(0x70,0,2,[UIntPtr]::Zero)
    $r = Call CUA Element Operation=Click $handle AutomationId=102
    Check ($state.result.state -eq 'active' -and $r.ok -and (Get-Content -Raw $file | ConvertFrom-Json).clicks -eq 2) 'Ordinary external keyboard and mouse input does not interrupt the round'
    $esc = Call CUA Keys $handle Keys=ESC
    $report = Get-Content -Raw $file | ConvertFrom-Json
    Check ($esc.ok -and $report.esc_downs -eq 1 -and $report.esc_ups -eq 1 -and (Call CUA ControlStatus).result.state -eq 'active') 'WUA-tagged Esc reaches the foreground application normally'
    $scroll = $obs.elements | Where-Object name -eq 'Scroll area' | Select-Object -First 1
    $p = $scroll.point_image_px
    $dragReply = "$file.drag"
    $queuedReply = "$file.queued"
    $queued = $null
    $drag = Start-Process $exe -ArgumentList @('CUA','Mouse','Operation=Drag',$handle,"X=$($p.x)","Y=$($p.y)",
        "ToX=$($p.x+15)","ToY=$($p.y+5)",'DurationMs=2800') -WindowStyle Hidden -RedirectStandardOutput $dragReply -PassThru
    try {
        $clock = [Diagnostics.Stopwatch]::StartNew()
        do {
            if ((Get-Content -Raw $file | ConvertFrom-Json).mouse_down) { break }
            if ($drag.HasExited -or $clock.ElapsedMilliseconds -gt 4000) { throw 'Owned drag did not start' }
            Start-Sleep -Milliseconds 25
        } while ($true)
        $queued = Start-Process $exe -ArgumentList @('CUA','Element','Operation=Invoke',$handle,'AutomationId=102') `
            -WindowStyle Hidden -RedirectStandardOutput $queuedReply -PassThru
        Start-Sleep -Milliseconds 120
        $foreignTag = [UIntPtr]::new([uint32]1234)
        [WorkflowFixture]::keybd_event(27,0,0,$foreignTag)
        [WorkflowFixture]::keybd_event(27,0,0,$foreignTag)
        [WorkflowFixture]::keybd_event(27,0,2,$foreignTag)
        if (!$drag.WaitForExit(6500)) { throw 'Drag did not return after takeover' }
        $r = Get-Content -Raw -Encoding UTF8 $dragReply | ConvertFrom-Json
        $report = Get-Content -Raw $file | ConvertFrom-Json
        Check (!$r.ok -and $r.details -match 'USER_CONTROL' -and !$report.mouse_down -and $report.esc_downs -eq 1 -and
            $report.esc_ups -eq 1) 'External Esc interrupts the drag, releases the button and consumes the entire stopping press'
        if (!$queued.WaitForExit(4000)) { throw 'Queued command did not return after Esc' }
        $pending = Get-Content -Raw -Encoding UTF8 $queuedReply | ConvertFrom-Json
        Check (!$pending.ok -and $pending.details -match 'USER_CONTROL' -and $report.clicks -eq 2) 'Esc rejects an overlapping action without clicking'
    } finally {
        $drag.Dispose()
        if ($queued) { $queued.Dispose() }
        Remove-Item $dragReply,$queuedReply -ErrorAction SilentlyContinue
    }
    $apps = Call App List 'NameContains=PowerShell'
    Check ($apps.ok -and @($apps.result).Count -gt 0) 'App List searches installed display names'
    Start-Sleep -Milliseconds 2100
    $r = Call CUA Element Operation=Invoke $handle AutomationId=102
    $read = Call CUA WaitFor $handle AutomationId=102 State=present
    Check (!$r.ok -and $r.details -match 'USER_CONTROL' -and $read.ok -and (Call CUA ControlEnd).result.state -eq 'stopped' -and
        (Get-Content -Raw $file | ConvertFrom-Json).clicks -eq 2) 'Waiting, observations and ControlEnd cannot resume a stopped round'
    [WorkflowFixture]::keybd_event(27,0,0,[UIntPtr]::Zero)
    [WorkflowFixture]::keybd_event(27,0,2,[UIntPtr]::Zero)
    $null = Call CUA ControlStatus
    $report = Get-Content -Raw $file | ConvertFrom-Json
    Check ($report.esc_downs -eq 2 -and $report.esc_ups -eq 2) 'Subsequent user Esc outside control passes through'
    Check ((Call CUA ControlBegin).result.state -eq 'active') 'An explicitly requested new round enables actions again'
    $r = Call App Launch 'Name=WUA nonexistent app f26602'
    Check (!$r.ok -and $r.hresult -eq -2147023728) 'Unknown app name does not launch a fallback'
    [void]$fixture.CloseMainWindow()
    Check ((Call CUA WaitFor $handle State=absent).ok) 'Wait for the exact window to close'
    $shell = New-Object -ComObject Shell.Application
    $installed = $shell.Namespace('shell:AppsFolder').Items()
    $map = $installed | Where-Object { $_.ExtendedProperty('System.Link.TargetParsingPath') -like '*\charmap.exe' } | Select-Object -First 1
    if ($map) {
        $r = Call App Launch "Name=$($map.Name)"
        Check ($r.ok -and $r.result.disposition -eq 'new_process' -and
            (Get-Process -Id $r.result.pid).ProcessName -eq 'charmap') 'Localized Win32 Start menu launch identifies the created process'
        [void](Get-Process -Id $r.result.pid).CloseMainWindow()
    }
    $settings = $installed | Where-Object { $_.Path -like 'windows.immersivecontrolpanel_*!*' } | Select-Object -First 1
    if ($settings) {
        $first = Call App Launch "Name=$($settings.Name)"
        $again = Call App Launch "Name=$($settings.Name)"
        Check ($first.ok -and $again.ok -and $again.result.disposition -eq 'existing_process' -and
            $again.result.pid -eq $first.result.pid) 'Packaged activation reports reuse of the existing process'
        if ($first.result.disposition -eq 'new_process') { [void](Get-Process -Id $first.result.pid).CloseMainWindow() }
    }
} finally {
    $null = Call CUA ControlEnd
    if (!$fixture.HasExited) { $fixture.Kill(); $fixture.WaitForExit(3000) | Out-Null }
    $fixture.Dispose()
    Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
}
