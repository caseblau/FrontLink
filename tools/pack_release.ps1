# Makes a FrontLink release from what build.bat and installer\build_installer.bat built (from MiusPlayer's
# tools/pack_release.ps1, 0BSD):
#   <Out>\FrontLink-<version>.zip   mod/bin/rel/x64/basic_network.codelib, mod/frontlink/frontlink.ini,
#                                   mod/frontlink/offsets/gtmf.ini, mod/manifest.json (version, network version,
#                                   supported game builds, SHA-256 of each file)
#   <Out>\FrontLinkSetup.exe        the installer, which downloads that zip from the repository's latest release
# The game's own program files (root\programs\*.progpack) are not in it: the installer makes them from the player's
# own game. Works in Windows PowerShell 5.1 and PowerShell 7.
#   pack_release.ps1 [-Out dist]
param([string]$Out = "dist")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$rel = Get-Content (Join-Path $root "release.json") -Raw | ConvertFrom-Json
$version = [string]$rel.version
$out = if ([System.IO.Path]::IsPathRooted($Out)) { $Out } else { Join-Path $root $Out }
New-Item -ItemType Directory -Force -Path $out | Out-Null

$files = [ordered]@{
    "bin/rel/x64/basic_network.codelib" = Join-Path $root "build\basic_network.codelib"
    "frontlink/frontlink.ini"           = Join-Path $root "frontlink.ini"
    "frontlink/offsets/gtmf.ini"        = Join-Path $root "offsets\gtmf.ini"
}
foreach ($f in $files.Values) { if (-not (Test-Path $f)) { throw "not built or missing: $f" } }

# every build the database knows must be in release.json, and the other way round
$db = Get-Content (Join-Path $root "offsets\gtmf.ini") | Where-Object { $_ -match '^\[build\.([^\]]+)\]' } | ForEach-Object { $Matches[1] }
foreach ($b in $rel.builds) { if ($db -notcontains $b) { throw "release.json lists $b, which offsets\gtmf.ini does not know" } }
foreach ($b in $db) { if (@($rel.builds) -notcontains $b) { throw "offsets\gtmf.ini knows $b, which release.json does not list" } }

function Get-Sha256([byte[]]$b) {
    $h = [System.Security.Cryptography.SHA256]::Create()
    try { -join ($h.ComputeHash($b) | ForEach-Object { $_.ToString("x2") }) } finally { $h.Dispose() }
}

$entries = [ordered]@{}
foreach ($k in $files.Keys) { $entries[$k] = [System.IO.File]::ReadAllBytes($files[$k]) }
$list = @()
foreach ($k in $entries.Keys) { $list += [ordered]@{ path = $k; sha256 = (Get-Sha256 $entries[$k]) } }
$manifest = [ordered]@{ version = $version; network = [int]$rel.network; builds = @($rel.builds); files = $list }
$json = $manifest | ConvertTo-Json -Depth 5
$entries["manifest.json"] = [System.Text.Encoding]::UTF8.GetBytes($json)

# entry names with forward slashes (Compress-Archive in Windows PowerShell writes backslashes)
Add-Type -AssemblyName System.IO.Compression
$zipPath = Join-Path $out "FrontLink-$version.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath }
$fs = [System.IO.File]::Open($zipPath, [System.IO.FileMode]::CreateNew)
$zip = New-Object System.IO.Compression.ZipArchive($fs, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($k in $entries.Keys) {
        $e = $zip.CreateEntry("mod/" + $k, [System.IO.Compression.CompressionLevel]::Optimal)
        $s = $e.Open()
        try { $s.Write($entries[$k], 0, $entries[$k].Length) } finally { $s.Dispose() }
    }
} finally { $zip.Dispose(); $fs.Dispose() }

$setup = Join-Path $root "installer\build\FrontLinkSetup.exe"
if (-not (Test-Path $setup)) { throw "not built: $setup" }
Copy-Item $setup (Join-Path $out "FrontLinkSetup.exe") -Force
"FrontLink $version -> $zipPath"
$json
