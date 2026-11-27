# Run in a disposable VM's interactive session. Long Locate cases require a fixed MLE build and its guard removed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$ArtifactDirectory,
    [switch]$TestLocate
)
$ErrorActionPreference = 'Stop'
$OutputEncoding = [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
$Executable = (Resolve-Path -LiteralPath $Executable).Path
New-Item -ItemType Directory -Path $ArtifactDirectory -Force | Out-Null
$ArtifactDirectory = (Resolve-Path -LiteralPath $ArtifactDirectory).Path
. (Join-Path $PSScriptRoot 'CuaTestClient.ps1')
Add-Type -AssemblyName System.Drawing
if (-not ('WuaPathFiles' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class WuaPathFiles {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool CreateDirectoryW(string path, IntPtr security);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern uint GetFileAttributesW(string path);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern SafeFileHandle CreateFileW(string path, uint access, uint share,
        IntPtr security, uint disposition, uint attributes, IntPtr template);
    [StructLayout(LayoutKind.Sequential)]
    struct FileIdentity { public ulong VolumeSerial, LowId, HighId; }
    [DllImport("kernel32.dll", SetLastError=true)]
    static extern bool GetFileInformationByHandleEx(SafeFileHandle file, int kind,
        out FileIdentity identity, uint size);
    static string Extended(string path) { return path.StartsWith(@"\\?\") ? path : @"\\?\" + path; }
    public static bool SameFile(string first, string second) {
        using (var left = CreateFileW(Extended(first), 0, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero)) {
            if (left.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
            using (var right = CreateFileW(Extended(second), 0, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero)) {
                if (right.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
                FileIdentity leftId, rightId;
                uint size = (uint)Marshal.SizeOf(typeof(FileIdentity));
                if (!GetFileInformationByHandleEx(left, 18, out leftId, size))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                if (!GetFileInformationByHandleEx(right, 18, out rightId, size))
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                return leftId.VolumeSerial == rightId.VolumeSerial &&
                    leftId.LowId == rightId.LowId && leftId.HighId == rightId.HighId;
            }
        }
    }
    public static void Directory(string path) {
        if (!CreateDirectoryW(Extended(path), IntPtr.Zero)) {
            int error = Marshal.GetLastWin32Error();
            if (error != 183) throw new Win32Exception(error);
        }
    }
    public static bool Exists(string path) {
        if (GetFileAttributesW(Extended(path)) != UInt32.MaxValue) return true;
        int error = Marshal.GetLastWin32Error();
        if (error == 2 || error == 3) return false;
        throw new Win32Exception(error);
    }
    static FileStream Open(string path, bool write) {
        var handle = CreateFileW(Extended(path), write ? 0x40000000u : 0x80000000u,
            7, IntPtr.Zero, write ? 1u : 3u, 128, IntPtr.Zero);
        if (handle.IsInvalid) {
            int error = Marshal.GetLastWin32Error(); handle.Dispose(); throw new Win32Exception(error);
        }
        try { return new FileStream(handle, write ? FileAccess.Write : FileAccess.Read); }
        catch { handle.Dispose(); throw; }
    }
    public static void Write(string path, byte[] data) {
        using (var stream = Open(path, true)) stream.Write(data, 0, data.Length);
    }
    public static byte[] Read(string path) {
        using (var stream = Open(path, false))
        using (var buffer = new MemoryStream()) { stream.CopyTo(buffer); return buffer.ToArray(); }
    }
}
'@
}
$script:passed = 0
$script:sequence = 0
$script:recycled = @()
function Assert-Path([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw "FAIL: $Message" }
    $script:passed++
    Write-Host "PASS: $Message"
}
function Invoke-PathTool([string[]]$Arguments, [switch]$AllowError) {
    $script:sequence++
    $text = (& $Executable @Arguments) -join [Environment]::NewLine
    $code = $LASTEXITCODE
    [IO.File]::WriteAllText((Join-Path $root ("reply-{0:D2}.json" -f $script:sequence)), $text)
    $reply = $text | ConvertFrom-Json
    if ($AllowError) {
        Assert-Path (-not $reply.ok -and $code -ne 0 -and $reply.hresult -lt 0) 'Missing path returns an error'
    } elseif (-not $reply.ok -or $code -ne 0) {
        throw "Tool failed (exit $code): $text"
    }
    return $reply
}
function Assert-Png([string]$Path) {
    [byte[]]$bytes = [WuaPathFiles]::Read($Path)
    Assert-Path ($bytes.Length -gt 100 -and
        [BitConverter]::ToString($bytes, 0, 8) -eq '89-50-4E-47-0D-0A-1A-0A') "PNG bytes exist at $Path"
    $stream = [IO.MemoryStream]::new($bytes, $false)
    $image = $null
    try {
        $image = [Drawing.Image]::FromStream($stream, $true, $true)
        Assert-Path ($image.Width -gt 0 -and $image.Height -gt 0 -and
            $image.RawFormat.Guid -eq [Drawing.Imaging.ImageFormat]::Png.Guid) 'Saved PNG reopens and decodes'
    } finally {
        if ($null -ne $image) { $image.Dispose() }
        $stream.Dispose()
    }
}
function Assert-Recycled([string]$Original, [string]$InputPath, [byte[]]$Data, [string]$Child = '') {
    $before = @(Get-ChildItem -LiteralPath $bin -Filter '$I*' -Force -ErrorAction SilentlyContinue |
        ForEach-Object { $_.FullName })
    $null = Invoke-PathTool @('File', 'Recycle', "File=$InputPath")
    Assert-Path (-not [WuaPathFiles]::Exists($Original)) 'Recycled owned item is absent at its original path'
    $match = $null
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    do {
        foreach ($entry in @(Get-ChildItem -LiteralPath $bin -Filter '$I*' -Force -ErrorAction SilentlyContinue)) {
            if ($before -contains $entry.FullName) { continue }
            [byte[]]$metadata = [WuaPathFiles]::Read($entry.FullName)
            # Match the complete original path retained at the end of the metadata.
            $record = [Text.Encoding]::Unicode.GetString($metadata).TrimEnd([char]0)
            if ($record.EndsWith($Original, [StringComparison]::OrdinalIgnoreCase)) { $match = $entry; break }
        }
        if ($null -eq $match) { Start-Sleep -Milliseconds 100 }
    } while ($null -eq $match -and [DateTime]::UtcNow -lt $deadline)
    Assert-Path ($null -ne $match) 'New $I metadata records the complete original long path'
    $remainder = Join-Path $bin ('$R' + $match.Name.Substring(2))
    $content = if ($Child) { $remainder + '\' + $Child } else { $remainder }
    [byte[]]$actual = [WuaPathFiles]::Read($content)
    Assert-Path ([BitConverter]::ToString($actual) -eq
        [BitConverter]::ToString($Data)) 'Paired $R preserves owned bytes'
    [IO.File]::WriteAllBytes((Join-Path $root ("metadata-{0:D2}.bin" -f $script:sequence)), $metadata)
    $script:recycled += @{ original=$Original; metadata=$match.FullName; recycled=$remainder; content=$content }
}
function Wait-Selected([string]$Path) {
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    do {
        foreach ($window in @($shell.Windows())) {
            try {
                $view = $window.Document
                $items = $view.SelectedItems()
                for ($index = 0; $index -lt $items.Count; $index++) {
                    if ([WuaPathFiles]::SameFile($items.Item($index).Path, $Path)) {
                        Assert-Path $true "Explorer selected $Path"
                        return
                    }
                }
            } catch { }
        }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Explorer did not select the owned item within 10 seconds: $Path"
}
$drive = [IO.Path]::GetPathRoot($ArtifactDirectory)
Assert-Path ($drive -match '^[A-Za-z]:\\$') 'Recycle evidence uses a local drive'
$root = Join-Path $ArtifactDirectory ('paths-' + [Guid]::NewGuid().ToString('N'))
[WuaPathFiles]::Directory($root)
$deep = $root
for ($index = 1; $index -le 5; $index++) {
    $deep += '\路径 ' + $index + '-' + ('x' * 55)
    [WuaPathFiles]::Directory($deep)
}
$relative = $deep.Substring($root.Length + 1)
Assert-Path ($relative.Length -gt 260 -and $deep.Length -gt 260) 'Absolute and relative Unicode paths exceed MAX_PATH'
$utf8 = [Text.UTF8Encoding]::new($true)
[byte[]]$payload = $utf8.GetPreamble() + $utf8.GetBytes('first' + [char]13 + [char]10 +
    '第二行' + [char]10 + 'last' + [char]13)
$original = $deep + '\inspect 文本.txt'
[WuaPathFiles]::Write($original, $payload)
Assert-Path ([BitConverter]::ToString([WuaPathFiles]::Read($original)) -eq
    [BitConverter]::ToString($payload)) 'Independent file oracle reads the created long path'
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$bin = $drive + '$Recycle.Bin\' + $sid
# Start the Worker outside the unique caller directory to exercise relative-path resolution.
$null = Invoke-PathTool @('CUA', 'Inspect')
Push-Location -LiteralPath $root
try {
    foreach ($kind in @('dos', 'extended', 'relative')) {
        $inputPath = switch ($kind) {
            dos { $original }
            extended { '\\?\' + $original }
            relative { $relative + '\inspect 文本.txt' }
        }
        $reply = Invoke-PathTool @('Text', 'Inspect', "File=$inputPath")
        Assert-Path ($reply.result.size -eq $payload.Length -and $reply.result.bom -eq 'UTF-8' -and
            $reply.result.crlf -eq 1 -and $reply.result.lf_only -eq 1 -and $reply.result.cr_only -eq 1 -and
            $reply.result.final_line_ending -eq 'CR') "Text Inspect reads complete bytes through $kind input"
        $png = $deep + '\' + $kind + ' 截图.png'
        $output = switch ($kind) {
            dos { $png }
            extended { '\\?\' + $png }
            relative { $relative + '\' + $kind + ' 截图.png' }
        }
        $null = Invoke-PathTool @('CUA', 'Inspect', "OutFile=$output")
        Assert-Png $png
        $file = $deep + '\' + $kind + ' recycle.txt'
        [WuaPathFiles]::Write($file, $payload)
        $inputFile = switch ($kind) {
            dos { $file }
            extended { '\\?\' + $file }
            relative { $relative + '\' + $kind + ' recycle.txt' }
        }
        Assert-Recycled $file $inputFile $payload
    }
    $directory = $deep + '\recycle 目录'
    [WuaPathFiles]::Directory($directory)
    [WuaPathFiles]::Write(($directory + '\marker.txt'), $payload)
    Assert-Recycled $directory ($relative + '\recycle 目录') $payload 'marker.txt'
    if ($TestLocate) {
        $session = (Get-Process -Id $PID).SessionId
        $caps = Invoke-CuaTestRpc $Executable $session '{"method":"capabilities","params":{}}' | ConvertFrom-Json
        Assert-Path ($caps.ok -and
            (Get-Process -Id $caps.result.pid).Path -eq $Executable) 'Locate Worker uses this executable'
        $shell = New-Object -ComObject Shell.Application
        try {
            $short = $root + '\locate.txt'
            [WuaPathFiles]::Write($short, $payload)
            foreach ($kind in @('extended', 'relative')) {
                [WuaPathFiles]::Write(($deep + '\locate-' + $kind + '.txt'), $payload)
            }
            foreach ($file in @($short, $original)) {
                $null = Invoke-PathTool @('Run', 'Locate', "Path=$file")
                Wait-Selected $file
            }
            foreach ($kind in @('extended', 'relative')) {
                $file = $deep + '\locate-' + $kind + '.txt'
                $inputPath = if ($kind -eq 'extended') { '\\?\' + $file } else {
                    $relative + '\locate-' + $kind + '.txt'
                }
                $null = Invoke-PathTool @('Run', 'Locate', "Path=$inputPath")
                Wait-Selected $file
            }
            foreach ($path in @($deep, ($deep + '\'), $drive)) {
                $inputPath = $path
                # PS5 quotes space-containing native arguments without escaping their trailing backslash.
                if ($PSVersionTable.PSVersion.Major -le 5 -and $path -match '\s' -and $path.EndsWith('\')) {
                    $inputPath += '\'
                }
                $null = Invoke-PathTool @('Run', 'Locate', "Path=$inputPath")
                Assert-Path $true "Locate accepts directory or root: $path"
            }
            $null = Invoke-PathTool @('Run', 'Locate', "Path=$deep\missing-owned-file.txt") -AllowError
        } finally {
            [Runtime.InteropServices.Marshal]::FinalReleaseComObject($shell) | Out-Null
        }
    }
} finally {
    Pop-Location
    [IO.File]::WriteAllText((Join-Path $root 'recycle-evidence.json'),
        ($script:recycled | ConvertTo-Json -Depth 5), [Text.UTF8Encoding]::new($false))
}
Write-Output "Completed $script:passed path assertions. Evidence retained in $root"
