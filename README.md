# Video Player - C++ Multiplatform Video Player

## Overview
Full-featured C++ video player for Windows 11 and Linux with liquid-glass UI, 3 backends, auto-update, installers, CI, and polished GitHub repo. UI restyled to YouTube-style hover layout on both platforms.

## Features
- **Liquid-glass blur** across program, light/dark theme following system in real time
- **3 backends**: libVLC (main/future base), FFmpeg+SDL2, Media Foundation; libVLC included in Flatpak
- **Playlist**, resume position, speed 0.5x–2x, external subtitles, frame capture, always-on-top, settings panel (S key)
- **Auto-update** on by default with tray-balloon notification + local server (`http://localhost:8080/latest.json`)
- **Windows installers**: EXE (Inno Setup) + MSI (WiX); Linux: .deb, .rpm, AppImage, .flatpak, PKGBUILD Arch
- **GitHub Actions CI**; public repo `ronney13/video-player`

## New UI (YouTube-style hover)
- Video fills window, thin seek line always visible
- Other controls appear on hover and auto-hide while playing
- Minimalista (aparece no hover) for both Windows and Linux

## Christmas Theme 🎄
- **Atalho**: Pressione `G` para alternar o tema natalino (ou configure via painel de ajustes)
- **Atalho alternativo**: `Ctrl+M` também alterna o tema (verifique se não conflita com mute)
- **Efeitos visuais**: Scrims (tampas) superior e inferior mudam para vermelho/laranja natalino
- **Cores substitutivas**: As cores de acento (progresso, botões, knobs) substituem-se por tons vermelho/laranja profundos quando ativado
- **Flag**: `g_christmasTheme` pode ser definido via configurações ou atalho
- **No painel de ajustes**: Linha "Tema de Natal" adicionada na linha 5

## Versão
- 0.3.8 (sincronizada em `CMakeLists.txt`, `src/updater.hpp`, `installer/VideoPlayerSetup.iss`, `installer/VideoPlayer.wxs`)

## Build & Install
- **Windows**: Build with MSVC/BuildTools + CMake; installers via Inno Setup + WiX
- **Linux**: Build with GCC/CMake + SDL2 + X11; Flatpak with libVLC 3.0.21 (FFmpeg n6.1, no CUDA/NVENC/Vulkan)
- Packages: `dist-linux/` has `.deb`, `.rpm`, `AppImage`, `.flatpak`, PKGBUILD Arch

## Screenshots
- `docs/screenshot-dark.png` / `docs/screenshot-light.png` / `docs/screenshot-settings.png` - updated to new layout
- Tema de Natal: scrims vermelhos substituem o escuro padrão

## License
- GPL-3.0 (FFmpeg GPL); NOTICE credits included
