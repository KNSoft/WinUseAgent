# Stdio integration; no Worker or desktop input needed. Optional FixtureHandle is for a disposable VM only.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Executable, [string]$FixtureHandle, [switch]$Sandbox)
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Executable).Path
$encoding = [Text.UTF8Encoding]::new($false)
$file = [IO.Path]::GetTempFileName()
$info = [Diagnostics.ProcessStartInfo]::new($exe)
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardInput = $true
$info.RedirectStandardOutput = $true
$info.StandardOutputEncoding = $encoding
$server = [Diagnostics.Process]::Start($info)
$stdin = $server.StandardInput.BaseStream

function Write-Message([string]$Line) {
    $bytes = $encoding.GetBytes("$Line`n")
    $stdin.Write($bytes, 0, $bytes.Length)
    $stdin.Flush()
}
function Read-Reply {
    $task = $server.StandardOutput.ReadLineAsync()
    if (-not $task.Wait(35000) -or -not $task.Result) { throw 'Missing stdio reply' }
    return ($task.Result | ConvertFrom-Json)
}
function Request($Id, [string]$Method, $Params = @{}) {
    Write-Message (@{jsonrpc='2.0'; id=$Id; method=$Method; params=$Params} | ConvertTo-Json -Depth 8 -Compress)
    $response = Read-Reply
    if ($response.jsonrpc -ne '2.0' -or $response.id -cne $Id) { throw "Wrong response for $Id" }
    return $response
}
function Check([bool]$Ok, [string]$Name) {
    if (-not $Ok) { throw "FAIL: $Name" }
    Write-Output "PASS: $Name"
}
try {
    # .NET Framework may already have written the UTF-8 preamble when it opened this pipe.
    $bom = if ($server.StandardInput.Encoding.GetPreamble().Length -eq 0) { [char]0xfeff } else { '' }
    Write-Message ("$bom" + '{"jsonrpc":"2.0","method":"ping","id":"BOM"}')
    Check ((Read-Reply).id -ceq 'BOM') 'Accept an initial Windows UTF-8 BOM'
    Write-Message '{'
    $bad = Read-Reply
    Check ($bad.error.code -eq -32700 -and $null -eq $bad.id) 'Recover from malformed JSON'
    Check ((Request 0 'tools/list').error.code -eq -32600) 'Require initialization'
    $init = Request 1 initialize @{protocolVersion='2025-11-25'; capabilities=@{}; clientInfo=@{name='test';version='1'}}
    Check ($init.result.protocolVersion -eq '2025-11-25' -and $null -ne $init.result.capabilities.tools) 'Negotiate tools'
    Write-Message '{"jsonrpc":"2.0","method":"notifications/initialized"}'
    $list = (Request 'catalog' 'tools/list').result.tools
    $inspect = $list | Where-Object name -eq cua_inspect
    $click = $list | Where-Object name -eq cua_element_click
    $props = $inspect.inputSchema.properties
    Check ($props.max_depth.maximum -eq 64 -and $props.max_nodes.maximum -eq 1024 -and $null -eq $props.backend -and
        $click.inputSchema.required -contains 'handle' -and $click.inputSchema.oneOf.required -contains 'automation_id' -and
        $null -eq $click.inputSchema.properties.x -and
        $null -ne $props.screenshot -and -not $inspect.inputSchema.additionalProperties) 'Discover public typed schemas'
    $create = $list | Where-Object name -eq cua_session_create_sandbox
    Check ($null -ne $create -and $null -eq $create.inputSchema.properties.session -and
        $props.session.oneOf.const -contains 'Sandbox') 'Discover explicit creation and the Sandbox selector'
    $keys = $list | Where-Object name -eq cua_keys
    Check ($keys.inputSchema.properties.keys.description -match '\bWIN\b') 'Discover supported keys over MCP'
    Check (@($list | Where-Object name -in 'cua_wait_for','cua_control_status','app_list','app_launch').Count -eq 4) 'Discover waiting, control status and target-session apps'
    Check (@($list | Where-Object name -in 'cua_control_begin','cua_control_end').Count -eq 2) 'Discover explicit control round boundaries'
    $ambiguous = Request 'mixed-locator' 'tools/call' @{name='cua_invoke';arguments=@{handle='1';runtime_id='2';automation_id='ok'}}
    Check ($ambiguous.result.isError -and $ambiguous.result.content[0].text -match 'exactly one locator') 'Reject mixed locators before starting a Worker'
    Check ((Request 2 'unknown').error.code -eq -32601) 'Unknown protocol method'
    Check ((Request 3 'tools/call' @{name='CUA Server';arguments=@{}}).error.code -eq -32602) 'Reject internal roles'
    [IO.File]::WriteAllBytes($file, [byte[]]@(65,13,10,66))
    # A tool notification must neither execute an action nor produce a reply.
    Write-Message (@{jsonrpc='2.0';method='tools/call';params=@{name='file_recycle';arguments=@{file=$file}}} |
        ConvertTo-Json -Depth 5 -Compress)
    $ok = Request 'file' 'tools/call' @{name='text_inspect';arguments=@{file=$file}}
    $data = $ok.result.content[0].text | ConvertFrom-Json
    Check (-not $ok.result.isError -and $data.ok -and $data.result.size -eq 4 -and $data.result.crlf -eq 1) 'Invoke a real tool, ignore call notification'
    $err = Request 4 'tools/call' @{name='text_inspect';arguments=@{}}
    Check ($err.result.isError -and -not ($err.result.content[0].text | ConvertFrom-Json).ok) 'Missing arguments do not reuse previous call state'
    $err = Request 5 'tools/call' @{name='cua_inspect';arguments=@{max_depth='32'}}
    Check ($err.result.isError -and $err.result.content[0].text -match 'max_depth') 'Reject wrong JSON types without starting a Worker'
    $err = Request 6 'tools/call' @{name='cua_inspect';arguments=@{backend='gdi'}}
    Check $err.result.isError 'Private RPC options are not MCP tools or arguments'
    $err = Request 'route' 'tools/call' @{name='cua_inspect';arguments=@{session=2000000000}}
    Check ($err.result.isError -and -not ($err.result.content[0].text | ConvertFrom-Json).ok) 'MCP refuses an unavailable Windows session without fallback'
    $err = Request 'bad-selector' 'tools/call' @{name='cua_inspect';arguments=@{session='123'}}
    Check ($err.result.isError -and $err.result.content[0].text -match 'numeric Windows logon session ID') 'Reject stringified numeric session IDs'
    $err = Request 7 'tools/call' @{name='text_inspect';arguments=@{file="$file.missing"}}
    Check ($err.result.isError -and ($err.result.content[0].text | ConvertFrom-Json).hresult -lt 0) 'Retain native tool errors'
    Write-Message ('x' * 1048577)
    Check ((Read-Reply).error.code -eq -32700) 'Drain oversized frame'
    Check ($null -ne (Request 8 ping).result) 'Respond immediately after oversized frame'
    if ($FixtureHandle) {
        $target = @{handle=$FixtureHandle}
        if ($Sandbox) { $target.session = 'Sandbox' }
        $picture = Request 9 'tools/call' @{name='cua_inspect';arguments=($target + @{screenshot=$true})}
        $image = $picture.result.content[1]
        $obs = ($picture.result.content[0].text | ConvertFrom-Json).result
        $png = [Convert]::FromBase64String($image.data)
        $width = [Net.IPAddress]::NetworkToHostOrder([BitConverter]::ToInt32($png, 16))
        Check (-not $picture.result.isError -and $image.type -eq 'image' -and $image.mimeType -eq 'image/png' -and
            [BitConverter]::ToString($png,0,8) -eq '89-50-4E-47-0D-0A-1A-0A' -and $width -eq $obs.geometry.width -and
            $null -eq $obs.png_base64) 'MCP returns a real PNG block without duplicating it in text'
        $failed = Request 10 'tools/call' @{name='cua_click';arguments=($target + @{x=[int]$obs.geometry.width;y=0})}
        $errorData = $failed.result.content[0].text | ConvertFrom-Json
        Check ($failed.result.isError -and $errorData.result.geometry.width -eq $obs.geometry.width -and
            $errorData.details -match '0\.\.') 'Failed MCP action preserves range guidance and observation'
    }
    $stdin.Close()
    Check ($server.WaitForExit(5000) -and $server.ExitCode -eq 0) 'Clean EOF'
} finally {
    if (-not $server.HasExited) { $server.Kill() }
    $server.Dispose()
    Remove-Item -LiteralPath $file -ErrorAction SilentlyContinue
}
