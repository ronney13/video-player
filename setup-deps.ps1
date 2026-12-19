# Baixa as dependências opcionais dos backends alternativos para vendor\:
#   - libVLC (NuGet: VideoLAN.LibVLC.Windows)  -> vendor\libvlc
#   - SDL2 (dev VC)                            -> vendor\SDL2
#   - FFmpeg shared (BtbN builds)              -> vendor\ffmpeg
#
# Uso: powershell -ExecutionPolicy Bypass -File setup-deps.ps1

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$root   = $PSScriptRoot
$vendor = Join-Path $root "vendor"
$tmp    = Join-Path $env:TEMP "video-player-deps"
New-Item -ItemType Directory -Force $vendor, $tmp | Out-Null

function Get-Dep($url, $dest) {
    if (Test-Path $dest) { Write-Host "Já existe: $dest"; return }
    Write-Host "Baixando: $url"
    Invoke-WebRequest -Uri $url -OutFile $dest -UseBasicParsing
}

# ---------------------------------------------------------------------------
# libVLC -> vendor\libvlc\{include\vlc, lib, bin\{dlls, plugins}}
# ---------------------------------------------------------------------------
if (-not (Test-Path "$vendor\libvlc\lib\libvlc.lib")) {
    $zip = "$tmp\libvlc.zip"
    Get-Dep "https://www.nuget.org/api/v2/package/VideoLAN.LibVLC.Windows" $zip

    $out = "$tmp\libvlc"
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive $zip $out -Force

    # o pacote tem pastas por arquitetura (x64/x86/arm64): usa a x64
    $archDir = Get-ChildItem $out -Recurse -Directory |
               Where-Object { $_.Name -eq "x64" -and (Test-Path "$($_.FullName)\libvlc.dll") } |
               Select-Object -First 1
    if (-not $archDir) { throw "Pasta x64 do libVLC não encontrada no pacote." }
    $src = $archDir.FullName

    New-Item -ItemType Directory -Force "$vendor\libvlc\include", "$vendor\libvlc\lib", "$vendor\libvlc\bin" | Out-Null
    Copy-Item "$src\include\vlc" "$vendor\libvlc\include\vlc" -Recurse -Force
    Copy-Item "$src\libvlc.lib", "$src\libvlccore.lib" "$vendor\libvlc\lib\" -Force
    Copy-Item "$src\libvlc.dll", "$src\libvlccore.dll" "$vendor\libvlc\bin\" -Force
    Copy-Item "$src\plugins" "$vendor\libvlc\bin\plugins" -Recurse -Force
    if (Test-Path "$src\lua") { Copy-Item "$src\lua" "$vendor\libvlc\bin\lua" -Recurse -Force }
    Write-Host "libVLC ok." -ForegroundColor Green
}

# ---------------------------------------------------------------------------
# SDL2 -> vendor\SDL2
# ---------------------------------------------------------------------------
if (-not (Test-Path "$vendor\SDL2\include\SDL.h")) {
    $releases = Invoke-RestMethod "https://api.github.com/repos/libsdl-org/SDL/releases?per_page=100"
    $asset = $releases.assets | Where-Object { $_.name -like "SDL2-devel-*-VC.zip" } | Select-Object -First 1
    if (-not $asset) { throw "Pacote SDL2 (VC) não encontrado no GitHub." }

    $zip = "$tmp\SDL2.zip"
    Get-Dep $asset.browser_download_url $zip

    $out = "$tmp\sdl2"
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive $zip $out -Force
    $inner = Get-ChildItem $out -Directory | Select-Object -First 1
    Move-Item $inner.FullName "$vendor\SDL2"
    Write-Host "SDL2 ok." -ForegroundColor Green
}

# ---------------------------------------------------------------------------
# FFmpeg shared -> vendor\ffmpeg\{bin, include, lib}
# ---------------------------------------------------------------------------
if (-not (Test-Path "$vendor\ffmpeg\include\libavcodec\avcodec.h")) {
    $zip = "$tmp\ffmpeg.zip"
    Get-Dep "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl-shared.zip" $zip

    $out = "$tmp\ffmpeg"
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
    Expand-Archive $zip $out -Force
    $inner = Get-ChildItem $out -Directory | Select-Object -First 1
    Move-Item $inner.FullName "$vendor\ffmpeg"
    Write-Host "FFmpeg ok." -ForegroundColor Green
}

Write-Host "`nDependências prontas em vendor\" -ForegroundColor Green
