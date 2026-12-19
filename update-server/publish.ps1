# Publica uma atualização no servidor local: copia o instalador EXE para
# files\ e gera o latest.json com a versão nova.
#
# Uso:
#   powershell -ExecutionPolicy Bypass -File publish.ps1            # versão do CMakeLists
#   powershell -ExecutionPolicy Bypass -File publish.ps1 -Version 0.3.0
#   powershell -ExecutionPolicy Bypass -File publish.ps1 -BaseUrl https://meusite.com/update

param(
    [string]$Version = "",
    [string]$BaseUrl = "http://localhost:8080"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot   # raiz do video-player
$installer = Join-Path $root "dist\VideoPlayerSetup.exe"
if (-not (Test-Path $installer)) {
    throw "Instalador não encontrado. Gere primeiro: build-installers.ps1"
}

if (-not $Version) {
    $cmake = Get-Content (Join-Path $root "CMakeLists.txt") -Raw
    if ($cmake -match 'project\(video_player VERSION ([0-9.]+)') { $Version = $Matches[1] }
}
if (-not $Version) { throw "Não consegui descobrir a versão - passe -Version x.y.z" }

$files = Join-Path $PSScriptRoot "files"
New-Item -ItemType Directory -Force $files | Out-Null
$name = "VideoPlayerSetup-$Version.exe"
Copy-Item $installer (Join-Path $files $name) -Force

$json = @"
{
  "version": "$Version",
  "url": "$BaseUrl/files/$name"
}
"@
Set-Content -Path (Join-Path $PSScriptRoot "latest.json") -Value $json -Encoding ASCII

Write-Host "Publicado:" -ForegroundColor Green
Write-Host $json
Write-Host "Inicie o servidor: powershell -ExecutionPolicy Bypass -File server.ps1"
