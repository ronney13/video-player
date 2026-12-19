# Compila o Video Player e gera os instaladores (MSI + EXE) em dist\.
#
# Uso:
#   powershell -ExecutionPolicy Bypass -File build-installers.ps1

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Push-Location $root

try {
    # ---- 0. Assets visuais (ícone, imagens do assistente) ----
    if (-not (Test-Path "$root\assets\app.ico")) {
        & "$root\tools\make-assets.ps1"
    }

    # ---- 1. Localiza o Visual Studio / MSVC ----
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "vswhere não encontrado. Instale o Visual Studio Build Tools com o workload 'C++ Build Tools'."
    }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw "MSVC (workload C++) não encontrado no Visual Studio." }
    $devCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"

    # ---- 2. Localiza o CMake ----
    $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
    if (-not $cmake) {
        $cmake = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse `
                    -Filter cmake.exe -ErrorAction SilentlyContinue |
                 Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $cmake -and (Test-Path "C:\Program Files\CMake\bin\cmake.exe")) {
        $cmake = "C:\Program Files\CMake\bin\cmake.exe"
    }
    if (-not $cmake) { throw "CMake não encontrado. Instale com: winget install Kitware.CMake" }

    # ---- 3. Compila o app ----
    Write-Host "==> Compilando video_player.exe" -ForegroundColor Cyan
    $bat = Join-Path $env:TEMP "build-video-player.bat"
    @"
@echo off
call "$devCmd" -arch=amd64 -no_logo
if errorlevel 1 exit /b 1
"$cmake" -S . -B build
if errorlevel 1 exit /b 1
"$cmake" --build build --config Release
"@ | Set-Content -Encoding ASCII $bat
    cmd /c $bat
    if ($LASTEXITCODE -ne 0) { throw "Falha na compilação do app." }

    $exe = Join-Path $root "build\Release\video_player.exe"
    if (-not (Test-Path $exe)) { throw "video_player.exe não foi gerado." }

    # ---- 4. Prepara a pasta de staging (exe + DLLs + plugins) ----
    Write-Host "==> Preparando staging" -ForegroundColor Cyan
    $stage = Join-Path $root "dist\stage"
    Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $stage | Out-Null
    Copy-Item "$root\build\Release\*" $stage -Recurse -Force

    # poda: DLLs do FFmpeg não usadas e plugins do VLC que não servem para
    # tocar vídeo (DVD nav, streaming de saída, visualizações...)
    Remove-Item "$stage\avfilter-*.dll", "$stage\avdevice-*.dll" -Force -ErrorAction SilentlyContinue
    $prune = @("access_output", "stream_out", "visualization", "services_discovery",
               "mux", "video_splitter", "lua", "logger")
    foreach ($d in $prune) {
        Remove-Item (Join-Path $stage "plugins\$d") -Recurse -Force -ErrorAction SilentlyContinue
    }
    Write-Host "    staging: $([math]::Round((Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum / 1MB, 1)) MB"

    # ---- 5. MSI (WiX) ----
    Write-Host "==> Gerando MSI (WiX)" -ForegroundColor Cyan
    $wix = (Get-Command wix -ErrorAction SilentlyContinue).Source
    if (-not $wix) { $wix = Join-Path $env:USERPROFILE ".dotnet\tools\wix.exe" }
    if (-not (Test-Path $wix)) { throw "WiX não encontrado. Instale com: dotnet tool install --global wix" }

    & $wix build "installer\VideoPlayer.wxs" -arch x64 -d "StageDir=$stage" -d "IconPath=$root\assets\app.ico" -o "dist\VideoPlayer.msi"
    if ($LASTEXITCODE -ne 0) { throw "Falha ao gerar o MSI." }

    # ---- 6. EXE (Inno Setup) ----
    Write-Host "==> Gerando EXE (Inno Setup)" -ForegroundColor Cyan
    $iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
              "$env:LOCALAPPDATA\Programs\Inno Setup 7\ISCC.exe",
              "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
              "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
            Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw "Inno Setup não encontrado. Instale com: winget install JRSoftware.InnoSetup" }

    # o antivírus às vezes segura o arquivo de saída (EndUpdateResource 110)
    $ok = $false
    for ($tentativa = 1; $tentativa -le 3 -and -not $ok; $tentativa++) {
        & $iscc "installer\VideoPlayerSetup.iss"
        $ok = ($LASTEXITCODE -eq 0)
        if (-not $ok) {
            Write-Host "ISCC falhou (tentativa $tentativa/3), tentando de novo em 10s..." -ForegroundColor Yellow
            Start-Sleep -Seconds 10
        }
    }
    if (-not $ok) { throw "Falha ao gerar o EXE." }

    # ---- 7. Resumo ----
    Write-Host "`nInstaladores prontos em dist\:" -ForegroundColor Green
    Get-ChildItem dist -File | ForEach-Object {
        Write-Host (" - {0} ({1:N1} MB)" -f $_.Name, ($_.Length / 1MB))
    }
}
finally {
    Pop-Location
}
