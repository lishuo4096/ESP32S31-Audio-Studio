$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $dir "ESP32S31_Audio_Studio.exe"
$html = Join-Path $dir "ui\index.html"
$embed = Join-Path $dir "ui_html_embed.h"
$wv2DllSrc = Join-Path $dir "third_party\webview2\WebView2Loader.dll"
$wv2DllDst = Join-Path $dir "WebView2Loader.dll"

Write-Host "[1/3] Embedding ui/index.html -> ui_html_embed.h..."
$bytes = [System.IO.File]::ReadAllBytes($html)
$sb = New-Object System.Text.StringBuilder ($bytes.Length * 5 + 256)
[void]$sb.AppendLine("#pragma once")
[void]$sb.AppendLine("#include <cstddef>")
[void]$sb.AppendLine("static const unsigned char kUiIndexHtml[] = {")
for ($i = 0; $i -lt $bytes.Length; $i += 24) {
    $end = [Math]::Min($i + 24, $bytes.Length)
    $chunk = for ($j = $i; $j -lt $end; $j++) { "0x{0:X2}" -f $bytes[$j] }
    [void]$sb.Append("  ")
    [void]$sb.AppendLine(($chunk -join ",") + ",")
}
[void]$sb.AppendLine("  0x00")
[void]$sb.AppendLine("};")
[void]$sb.AppendLine("static constexpr size_t kUiIndexHtmlLen = $($bytes.Length);")
[System.IO.File]::WriteAllText($embed, $sb.ToString(), [System.Text.Encoding]::ASCII)

Write-Host "[2/3] Copying WebView2Loader.dll next to executable..."
Copy-Item -Force $wv2DllSrc $wv2DllDst

Write-Host "[3/3] Compiling ESP32S31_Audio_Studio.exe (C++20 Win32 + WebView2 + WinUSB)..."
& g++ -std=c++20 -O2 -municode -mwindows `
    -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 `
    -I $dir `
    (Join-Path $dir "main_webview.cpp") `
    (Join-Path $dir "s31_usb_link.cpp") `
    -o $out `
    -lwinusb -lsetupapi -lcomdlg32 -lshell32 -ldwmapi -lole32 -luuid -lgdi32 -luser32 -ladvapi32 `
    -static-libgcc -static-libstdc++ "-Wl,-Bstatic" -lwinpthread "-Wl,-Bdynamic"

if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$fi = Get-Item $out
Write-Host ("BUILD OK: " + $fi.FullName + " (" + [math]::Round($fi.Length / 1KB, 1) + " KB)")
