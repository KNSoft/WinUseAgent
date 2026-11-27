# Deploy each stub with only its DLL. No Worker, sandbox or desktop input needed.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$BuildDirectory)
$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$root = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ("WUA stubs " + [guid]::NewGuid()))
try {
    foreach ($kind in 'CLI','MCP') {
        $dir = New-Item -ItemType Directory -Path (Join-Path $root.FullName $kind)
        Copy-Item -LiteralPath (Join-Path $build "WUA-$kind.exe"),(Join-Path $build 'WUA-Core.dll') -Destination $dir
    }
    $cli = Join-Path $root.FullName 'CLI/WUA-CLI.exe'
    $mcp = Join-Path $root.FullName 'MCP/WUA-MCP.exe'
    # EOF on stdin makes an accidental MCP loop in the CLI fail the assertion rather than hang.
    $help = '' | & $cli | ConvertFrom-Json
    $keys = $help.result.tools | Where-Object name -eq 'CUA Keys'
    if (-not $help.ok -or $keys.inputSchema.properties.keys.description -notmatch '\bWIN\b') { throw 'Missing CLI help' }
    $fixture = Join-Path $root.FullName 'sample text.txt'
    [IO.File]::WriteAllBytes($fixture, [byte[]]@(65,13,10,66))
    $r = & $cli Text Inspect "File=$fixture" | ConvertFrom-Json
    if (-not $r.ok -or $r.result.size -ne 4 -or $r.result.crlf -ne 1) { throw 'CLI tool failed' }
    $r = '' | & $cli MCP | ConvertFrom-Json
    if ($LASTEXITCODE -eq 0 -or $null -eq $r -or $r.ok) { throw 'CLI accepted the old MCP selector' }
    $output = & $mcp Text Inspect "File=$fixture"
    if ($LASTEXITCODE -eq 0 -or $output) { throw 'MCP accepted a public CLI command' }
    Write-Output 'PASS: Standalone CLI tool, no-argument help and distinct entry modes'
    & (Join-Path $PSScriptRoot 'Mcp.Tests.ps1') -Executable $mcp
} finally {
    Remove-Item -LiteralPath $root.FullName -Recurse -Force
}
