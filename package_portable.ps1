$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ver = "2.2.1"
$dist = Join-Path $dir "dist"
$stage = Join-Path $dist "ESP32S31_Audio_Studio_v${ver}_Portable"
$zip = Join-Path $dist "ESP32S31_Audio_Studio_v${ver}_Portable_win64.zip"

& (Join-Path $dir "build.ps1")

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Copy-Item (Join-Path $dir "ESP32S31_Audio_Studio.exe") $stage
Copy-Item (Join-Path $dir "WebView2Loader.dll") $stage

$readme = @"
ESP32-S31 Audio Studio v$ver (Portable Win64)
=============================================
1. Double-click ESP32S31_Audio_Studio.exe to run (no installation or driver needed on Win10/11).
2. In Settings, enable "Launch at Windows Startup" to auto-start silently in the system tray (~3.5 MB RAM).
   If you move this portable folder to another location, simply open the app once and it will auto-sync the startup path.
3. Supports command-line flag: ESP32S31_Audio_Studio.exe --minimized
"@
[System.IO.File]::WriteAllText((Join-Path $stage "README.txt"), $readme, [System.Text.Encoding]::UTF8)

if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path "$stage\*" -DestinationPath $zip -CompressionLevel Optimal
$fi = Get-Item $zip
Write-Host ("PORTABLE ZIP READY: " + $fi.FullName + " (" + [math]::Round($fi.Length / 1KB, 1) + " KB)")
