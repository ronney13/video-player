<p align="center">
  <img src="docs/icon.png" width="120" alt="Video Player">
</p>

<h1 align="center">Video Player</h1>

<p align="center">
  Player de vídeo em <b>C++</b> para <b>Windows 11</b>, com interface <b>liquid glass</b>
  e três backends de reprodução.
</p>

<p align="center">
  <img src="docs/screenshot-dark.png" width="49%" alt="Tema escuro">
  <img src="docs/screenshot-light.png" width="49%" alt="Tema claro">
</p>
<p align="center">
  <img src="docs/screenshot-settings.png" width="70%" alt="Painel de ajustes">
</p>

## ✨ Recursos

### Interface
- Janela sem borda com cantos arredondados, sombra e redimensionamento pelas bordas
- Barra de controles em vidro desenhada sob medida (GDI+): gradientes translúcidos,
  borda luminosa, aurora desfocada (blur gaussiano aproximado) por trás do vidro
- Botão de play, volume e barra de progresso no estilo **liquid glass**
- Tema **claro/escuro automático**, seguindo o modo do Windows em tempo real
  (ou forçado com `VIDEO_PLAYER_THEME=light|dark`)
- Ícones vetoriais, estados de hover, duplo clique no vídeo para tela cheia

### Reprodução (3 backends)
| Backend | Usa | Formatos |
|---|---|---|
| **libVLC** | libvlc | praticamente todos |
| **FFmpeg + SDL2** | demux/decode FFmpeg, render/áudio SDL2 | todos que o FFmpeg conhece |
| **Media Foundation** | MFPlay + codecs do Windows | o que o Windows tiver codec |

Escolha automática (libVLC → FFmpeg → Media Foundation) ou forçada com
`--backend=vlc|ffmpeg|mf`.

### Controles
- Play/pause, seek ±5s, início, volume, mudo, abrir arquivo, tela cheia
- **Playlist**: vários vídeos em sequência (próximo/anterior) com avanço automático
- **Retomar posição**: continua de onde parou em cada vídeo (últimos 100)
- **Velocidade**: 0,5x a 2x (backend com suporte)
- **Legendas externas**: carrega .srt/.vtt/.ass e liga/desliga
- **Captura de frame**: salva o quadro atual ao lado do vídeo
- **Sempre no topo**
- Arrastar-e-soltar vídeo na janela
- Linha de comando: `video_player.exe "filme.mkv" [outro.mkv ...]`
- Filtro da caixa de abrir com 19 extensões (MP4, M4V, MKV, AVI, MOV, WMV, ASF,
  WebM, MPG, MPEG, M2TS, MTS, TS, 3GP, 3G2, FLV, OGV, VOB, DIVX)

### Ajustes (`S`)
- Trocar backend ao vivo (Automático / libVLC / FFmpeg / Media Foundation)
- Atualizações automáticas on/off
- Avisar antes de instalar atualização
- Associar arquivos de vídeo
- Sempre no topo
- Salvos em `%APPDATA%\VideoPlayer\settings.ini` (Linux: `~/.config/video-player`)

### Associação de arquivos
- Registra o app para abrir vídeos (ProgID, "Abrir com" e Capabilities)
- Abre a página de Aplicativos padrão do Windows para confirmar
  (tecla `D`, opção no instalador ou `--register-associations`)

### Atualização automática
- Consulta um manifesto JSON ao abrir
- Se houver versão nova: baixa, instala em silêncio e reabre sozinho
- Servidor de teste incluso em `update-server/` (`server.ps1` + `publish.ps1`)
- Flags: `--no-update`, `--update-prompt`, `--update-url=...`, `--check-update`

### Instaladores
- **EXE** (Inno Setup): assistente em português, ícone e imagens personalizados,
  opção de associação de vídeos e atalho na área de trabalho
- **MSI** (WiX): instalação para todos os usuários, atalho no Menu Iniciar

## 🖥️ Plataformas

| Plataforma | Estado |
|---|---|
| **Windows 11** (x64) | ✅ suportado (EXE + MSI) |
| **Linux** | ✅ suporte inicial |
| — Ubuntu / Linux Mint / Debian (`.deb`) | ✅ |
| — Fedora e derivados (`.rpm`) | ✅ |
| — AppImage (qualquer distro) | ✅ |
| — Arch Linux | ✅ PKGBUILD |
| — Flatpak | ✅ `.flatpak` (`packaging/`) |

No Linux a interface é desenhada via SDL2 e o vídeo é embutido numa janela X11
filha (funciona em X11 e via XWayland). Backends no Linux: libVLC e FFmpeg.

## 📁 Estrutura

```
video-player/
├── CMakeLists.txt           # Windows e Linux
├── setup-deps.ps1           # baixa libVLC/SDL2/FFmpeg p/ o build Windows
├── build-installers.ps1     # compila e gera MSI + EXE em dist\
├── tools/make-assets.ps1    # gera ícone e imagens do instalador
├── assets/                  # app.ico, wizard.bmp, fontes do Linux
├── installer/               # .iss (Inno) e .wxs (WiX)
├── packaging/               # deb/rpm/AppImage (script), Flatpak, PKGBUILD, .desktop
├── update-server/           # servidor de atualização local
├── src/
│   ├── main.cpp             # Windows: janela + interface glass + atalhos
│   ├── main_linux.cpp       # Linux: SDL2 + canvas de software + X11 do vídeo
│   ├── player.hpp           # interface IVideoPlayer
│   ├── player_mf.cpp        # backend Media Foundation (Windows)
│   ├── player_vlc.cpp       # backend libVLC
│   ├── player_ffmpeg.cpp    # backend FFmpeg + SDL2
│   ├── updater.hpp/.cpp     # auto-atualização (WinHTTP)
│   ├── associations.hpp/.cpp  # associação de arquivos (Windows)
│   ├── settings.hpp/.cpp    # configurações persistentes
│   └── app.rc.in            # recurso do ícone
└── tests/mf_min.cpp         # teste mínimo do MFPlay (diagnóstico)
```

## 🔧 Compilar (Windows)

Requisitos: MSVC (Build Tools com workload C++), CMake 3.20+.

```sh
# dependências opcionais dos backends alternativos
powershell -ExecutionPolicy Bypass -File setup-deps.ps1
powershell -ExecutionPolicy Bypass -File tools\make-assets.ps1

# compilar
cmake -B build
cmake --build build --config Release
```

O executável sai em `build\Release\video_player.exe`. Sem as dependências
opcionais, compila só com o backend Media Foundation.

## 🔧 Compilar (Linux)

Dependências (Ubuntu 24.04 / Linux Mint 22 / Debian):

```sh
sudo apt install build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev \
    libvlc-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev \
    libswresample-dev libx11-dev
```

Compilar e empacotar:

```sh
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
bash packaging/build-linux-packages.sh   # .deb + .rpm + AppImage em dist-linux/
```

Flatpak (manifest em `packaging/org.ronney.VideoPlayer.json`):

```sh
flatpak-builder --install-deps-from=flathub --force-clean builddir \
    packaging/org.ronney.VideoPlayer.json
```

Arch Linux: `packaging/PKGBUILD` (`makepkg -si`).

## 📦 Instaladores

```sh
powershell -ExecutionPolicy Bypass -File build-installers.ps1
```

Gera `dist\VideoPlayerSetup.exe` (Inno Setup) e `dist\VideoPlayer.msi` (WiX).
Requer Inno Setup 6 e WiX v5 (opcionais, cada um gera seu formato).

## ⌨️ Atalhos

| Tecla | Ação |
|---|---|
| Espaço | Play / Pause |
| ← / → | Voltar / avançar 5s |
| Home | Voltar ao início |
| ↑ / ↓ | Volume |
| M | Mudo |
| N / P | Próximo / anterior da playlist |
| [ / ] | Velocidade -/+ |
| V | Carregar/toggle legenda |
| C | Capturar frame |
| T | Sempre no topo |
| S | Ajustes |
| D | Registrar associações e abrir "Aplicativos padrão" |
| O | Abrir arquivo |
| F / F11 | Tela cheia |
| Esc | Sair da tela cheia / fechar |

Roda do mouse ajusta o volume. Duplo clique no vídeo alterna tela cheia.

## 🎬 Baseado no VLC

O motor principal do player é a **libVLC** (do VLC media player, da
VideoLAN) e as próximas versões vão aprofundar essa base - Media Foundation
e FFmpeg+SDL2 ficam como alternativas. Créditos e licenças de terceiros em
[NOTICE](NOTICE).

## 📜 Licença

Este projeto é distribuído sob a **GNU General Public License v3.0** (ver
[LICENSE](LICENSE)).

Bibliotecas de terceiros usadas nos binários:
- [FFmpeg](https://ffmpeg.org/) (build GPL) — GPL
- [libVLC](https://www.videolan.org/) — LGPL 2.1+
- [SDL2](https://www.libsdl.org/) — zlib
- Media Foundation / GDI+ / WinHTTP / DWM — APIs do Windows
