# The explicit switch permits creating and discarding test-owned Windows Sandbox guests.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$McpExecutable,
    [Parameter(Mandatory)][string]$ArtifactDirectory,
    [Parameter(Mandatory)][switch]$DisposableSandbox
)
$ErrorActionPreference = 'Stop'
$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
if (-not $DisposableSandbox) { throw 'A disposable Windows Sandbox is required.' }
$exe = (Resolve-Path -LiteralPath $Executable).Path
$mcp = (Resolve-Path -LiteralPath $McpExecutable).Path
$artifacts = New-Item -Type Directory -Path $ArtifactDirectory -Force
function Check([bool]$Ok, [string]$Name) {
    if (-not $Ok) { throw "FAIL: $Name" }
    Write-Output "PASS: $Name"
}
function ActiveIds {
    $list = & wsb.exe list --raw | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0) { throw 'Cannot enumerate Windows Sandboxes.' }
    return $list.WindowsSandboxEnvironments | ForEach-Object { $_.Id } | Where-Object { $_ }
}
function Guest([string]$Script) {
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes('$ErrorActionPreference="Stop";' + $Script))
    $r = & wsb.exe exec --id $script:id -r ExistingLogin -c "powershell.exe -NoProfile -WindowStyle Hidden -EncodedCommand $encoded" --raw | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or $r.ExitCode -ne 0) { throw "Guest fixture check failed: $($r.ExitCode)" }
}
function McpCall([string]$Tool, [hashtable]$Arguments) {
    $call = @{jsonrpc='2.0';id=2;method='tools/call';params=@{name=$Tool;arguments=$Arguments}}
    $lines = @(
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"sandbox-test","version":"1"}}}'
        '{"jsonrpc":"2.0","method":"notifications/initialized"}'
        ($call | ConvertTo-Json -Depth 5 -Compress)
    ) | & $mcp
    if ($LASTEXITCODE -ne 0 -or $lines.Count -ne 2) { throw "Missing MCP reply for $Tool" }
    $r = $lines[1] | ConvertFrom-Json
    if ($r.id -ne 2 -or $null -eq $r.result.content) { throw "Invalid MCP reply for $Tool" }
    return $r.result.content[0].text | ConvertFrom-Json
}
$before = @(ActiveIds)
$owned = $false
$probe = & $exe CUA Session List Session=Sandbox | ConvertFrom-Json
if ($probe.ok -or $probe.hresult -ne -2147023728) { throw 'An existing WUA sandbox or setup is present; refusing to reuse it.' }
try {
    $absent = McpCall 'cua_inspect' @{session='Sandbox'}
    Check (-not $absent.ok -and $absent.details -match 'CreateSandbox first' -and
        ((@(ActiveIds) -join ',') -eq ($before -join ','))) 'No implicit sandbox or host fallback before creation'
    $created = & $exe CUA Session CreateSandbox | ConvertFrom-Json
    if (-not $created.ok) { throw "CreateSandbox: $($created.details)" }
    $owned = $true
    $new = @(ActiveIds | Where-Object { $before -notcontains $_ })
    Check ($created.result.id -ceq 'Sandbox' -and $new.Count -eq 1) 'Explicit creation returns a ready guest'
    $script:id = $new[0]
    $reused = McpCall 'cua_session_create_sandbox' @{}
    $list = & $exe CUA Session List Session=sandbox | ConvertFrom-Json
    $active = @(ActiveIds)
    Check ($reused.ok -and $list.result[0].state -eq 'ready' -and $active -contains $script:id -and
        $active.Count -eq ($before.Count + 1)) 'Independent CLI and MCP clients reuse only the owned guest'
    $round = McpCall 'cua_control_begin' @{session='Sandbox'}
    $status = & $exe CUA ControlStatus Session=Sandbox | ConvertFrom-Json
    $ended = McpCall 'cua_control_end' @{session='Sandbox'}
    Check ($round.result.state -eq 'active' -and $status.result.state -eq 'active' -and
        $ended.result.state -eq 'ready') 'CLI and MCP share a control round in the selected desktop'

    $started = McpCall 'app_launch' @{session='Sandbox';program='C:\WuaIn\WUA-Host.exe';arguments='CUA TestHost Report=C:\Users\Public\wua-test.json'}
    $appeared = McpCall 'cua_wait_for' @{session='Sandbox';title='WUA CUA Test Fixture';state='visible'}
    Check ($started.ok -and $started.result.pid -gt 0 -and $appeared.result.matched) 'MCP launch and window wait run inside the selected sandbox'
    $desk = McpCall 'cua_inspect' @{session='Sandbox';process='WUA-Host.exe'}
    $window = @($desk.result.windows | Where-Object title -eq 'WUA CUA Test Fixture')
    Check ($desk.ok -and $window.Count -eq 1) 'Sandbox selector observes the actual guest fixture'
    $h = $window[0].window_handle
    Guest @'
$session = (Get-Process -Id $PID).SessionId
foreach ($arguments in @(@('CUA','Inspect'), @('CUA','Inspect',"Session=$session"))) {
    $r = & C:\WuaIn\WUA-Host.exe @arguments 'Process=WUA-Host.exe' | ConvertFrom-Json
    if (-not $r.ok -or -not ($r.result.windows.title -contains 'WUA CUA Test Fixture')) { exit 1 }
}
'@
    Write-Output 'PASS: Omitted and numeric sessions still observe the caller desktop inside the guest'
    Push-Location $artifacts.FullName
    try {
        $obs = & $exe CUA Inspect Session=Sandbox "Handle=$h" 'OutFile=沙盒 fixture.png' | ConvertFrom-Json
        $png = [IO.File]::ReadAllBytes((Join-Path $artifacts.FullName '沙盒 fixture.png'))
        Check ($obs.ok -and [BitConverter]::ToString($png,0,8) -eq '89-50-4E-47-0D-0A-1A-0A' -and
            [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png,16)) -eq $obs.result.geometry.width) 'OutFile saves the guest PNG relative to the host caller'
        $button = $obs.result.elements | Where-Object name -eq 'Increment counter'
        $missing = Join-Path ([guid]::NewGuid().ToString()) 'after.png'
        $clicked = & $exe CUA Element Session=Sandbox Operation=Click "Handle=$h" "RuntimeId=$($button.runtime_id)" "OutFile=$missing" | ConvertFrom-Json
        Check ($clicked.ok -and $clicked.result.image_error.hresult -lt 0 -and $clicked.result.geometry.width -gt 0) 'Host save failure preserves successful guest input and observation'
        Guest 'if ((Get-Content C:\Users\Public\wua-test.json -Raw -Encoding UTF8 | ConvertFrom-Json).clicks -ne 1) {exit 1}'
        $failed = & $exe CUA Inspect Session=Sandbox "Handle=$h" "OutFile=$missing" | ConvertFrom-Json
        Check (-not $failed.ok -and $failed.result.image_error.hresult -lt 0) 'An explicit screenshot save failure fails Inspect'
    } finally { Pop-Location }
    & (Join-Path $PSScriptRoot 'Mcp.Tests.ps1') -Executable $mcp -FixtureHandle $h -Sandbox

    & wsb.exe stop --id $script:id --raw
    if ($LASTEXITCODE -ne 0) { throw 'Unable to simulate external close' }
    $absent = & $exe CUA Inspect Session=Sandbox | ConvertFrom-Json
    Check (-not $absent.ok -and $absent.details -match 'CreateSandbox first' -and
        @(ActiveIds).Count -eq $before.Count) 'A closed guest is never recreated by Inspect'
    $created = McpCall 'cua_session_create_sandbox' @{}
    $new = @(ActiveIds | Where-Object { $before -notcontains $_ })
    Check ($created.ok -and $created.result.id -ceq 'Sandbox' -and $new.Count -eq 1 -and
        $new[0] -ne $script:id) 'An explicit MCP CreateSandbox replaces the externally closed guest'
    $script:id = $new[0]
    $stubHash = (Get-FileHash -LiteralPath $mcp).Hash
    $coreHash = (Get-FileHash -LiteralPath (Join-Path (Split-Path $mcp) 'WUA-Core.dll')).Hash
    Guest "if ((Get-FileHash C:\WuaIn\WUA-Host.exe).Hash -ne '$stubHash' -or (Get-FileHash C:\WuaIn\WUA-Core.dll).Hash -ne '$coreHash') { exit 1 }"
    Check ((& $exe CUA Session List Session=Sandbox | ConvertFrom-Json).ok) 'CLI reaches the Worker started from the MCP stub and its matching DLL'
    $destroyed = McpCall 'cua_session_destroy' @{session='Sandbox'}
    Check ($destroyed.ok -and ((@(ActiveIds) -join ',') -eq ($before -join ','))) 'Destroy discards only the owned guest'
    $owned = $false
    $absent = & $exe CUA Inspect Session=Sandbox | ConvertFrom-Json
    Check (-not $absent.ok -and $absent.details -match 'CreateSandbox first') 'Destroy resets the explicit creation requirement'
} finally {
    if ($owned) { & $exe CUA Session Destroy Session=Sandbox | Out-Host }
}
