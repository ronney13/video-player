cmake_minimum_required(VERSION 3.20)
project(video_player VERSION 0.3.8 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}")

# ===========================================================================
# Windows
# ===========================================================================
if(WIN32)

# ícone do app (gerado por tools/make-assets.ps1)
set(APP_ICON "${ROOT}/assets/app.ico")
if(NOT EXISTS "${APP_ICON}")
    message(FATAL_ERROR "assets/app.ico não existe - rode: powershell -ExecutionPolicy Bypass -File tools/make-assets.ps1")
endif()
configure_file("${APP_ICON}" "${CMAKE_CURRENT_BINARY_DIR}/app.ico" COPYONLY)
configure_file(src/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)

add_executable(video_player WIN32
    src/main.cpp
    src/player_mf.cpp
    src/updater.cpp
    src/associations.cpp
    src/settings.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
)

target_compile_definitions(video_player PRIVATE UNICODE _UNICODE)
target_link_libraries(video_player PRIVATE
    mfplay mfplat mfuuid mf
    ole32 shlwapi comdlg32 shell32 user32 gdi32
    gdiplus winhttp dwmapi advapi32
)

if(MSVC)
    target_compile_options(video_player PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(video_player PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# libVLC (opcional) - vendor\libvlc via setup-deps.ps1
# ---------------------------------------------------------------------------
set(VLC_ROOT "${ROOT}/vendor/libvlc" CACHE PATH "SDK do libVLC")
if(EXISTS "${VLC_ROOT}/lib/libvlc.lib" AND EXISTS "${VLC_ROOT}/include/vlc/vlc.h")
    message(STATUS "libVLC: ${VLC_ROOT}")
    target_sources(video_player PRIVATE src/player_vlc.cpp)
    target_include_directories(video_player SYSTEM PRIVATE "${VLC_ROOT}/include")
    target_link_directories(video_player PRIVATE "${VLC_ROOT}/lib")
    target_link_libraries(video_player PRIVATE libvlc)
    target_compile_definitions(video_player PRIVATE HAVE_VLC=1)
    add_custom_command(TARGET video_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${VLC_ROOT}/bin/libvlc.dll"
                "${VLC_ROOT}/bin/libvlccore.dll"
                "$<TARGET_FILE_DIR:video_player>"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${VLC_ROOT}/bin/plugins"
                "$<TARGET_FILE_DIR:video_player>/plugins"
        COMMENT "Copiando runtime do libVLC")
endif()

# ---------------------------------------------------------------------------
# FFmpeg + SDL2 (opcional) - vendor\ffmpeg e vendor\SDL2 via setup-deps.ps1
# ---------------------------------------------------------------------------
set(SDL2_ROOT   "${ROOT}/vendor/SDL2"   CACHE PATH "SDL2 (VC)")
set(FFMPEG_ROOT "${ROOT}/vendor/ffmpeg" CACHE PATH "FFmpeg shared")

if(EXISTS "${FFMPEG_ROOT}/include/libavcodec/avcodec.h" AND EXISTS "${SDL2_ROOT}/include/SDL.h")
    message(STATUS "FFmpeg: ${FFMPEG_ROOT}")
    message(STATUS "SDL2:   ${SDL2_ROOT}")
    target_sources(video_player PRIVATE src/player_ffmpeg.cpp)
    target_include_directories(video_player SYSTEM PRIVATE
        "${FFMPEG_ROOT}/include"
        "${SDL2_ROOT}/include")
    target_link_directories(video_player PRIVATE
        "${FFMPEG_ROOT}/lib"
        "${SDL2_ROOT}/lib/x64")
    target_link_libraries(video_player PRIVATE
        avformat avcodec avutil swscale swresample SDL2)
    target_compile_definitions(video_player PRIVATE HAVE_FFMPEG=1)

    # só as DLLs que o app usa (avfilter/avdevice ficam de fora)
    file(GLOB FFMPEG_ALL_DLLS "${FFMPEG_ROOT}/bin/*.dll")
    set(FFMPEG_DLLS)
    foreach(dll ${FFMPEG_ALL_DLLS})
        get_filename_component(name "${dll}" NAME)
        if(name MATCHES "^av(codec|format|util)-" OR name MATCHES "^sw(scale|resample)-")
            list(APPEND FFMPEG_DLLS "${dll}")
        endif()
    endforeach()
    add_custom_command(TARGET video_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${FFMPEG_DLLS}
                "${SDL2_ROOT}/lib/x64/SDL2.dll"
                "$<TARGET_FILE_DIR:video_player>"
        COMMENT "Copiando DLLs do FFmpeg/SDL2")
endif()

# ---------------------------------------------------------------------------
# mpv (opcional) - vendor\mpv via setup-deps.ps1 (ou sistema)
# ---------------------------------------------------------------------------
set(MPV_ROOT "${ROOT}/vendor/mpv" CACHE PATH "SDK do mpv")
if(EXISTS "${MPV_ROOT}/lib/libmpv.lib" OR EXISTS "${MPV_ROOT}/lib/libmpv.dll")
    message(STATUS "mpv: ${MPV_ROOT}")
    target_sources(video_player PRIVATE src/player_mpv.cpp)
    target_include_directories(video_player SYSTEM PRIVATE "${MPV_ROOT}/include")
    target_link_directories(video_player PRIVATE "${MPV_ROOT}/lib")
    target_link_libraries(video_player PRIVATE libmpv)
    target_compile_definitions(video_player PRIVATE HAVE_MPV=1)
    add_custom_command(TARGET video_player POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${MPV_ROOT}/bin/libmpv.dll"
                "$<TARGET_FILE_DIR:video_player>"
        COMMENT "Copiando runtime do mpv")
endif()

# ---------------------------------------------------------------------------
# Teste mínimo do MFPlay (só para diagnóstico, não é instalado)
# ---------------------------------------------------------------------------
add_executable(mf_min WIN32 tests/mf_min.cpp)
target_link_libraries(mf_min PRIVATE mfplay mfplat mfuuid mf ole32 shell32)

add_executable(vlc_min tests/vlc_min.cpp)
if(EXISTS "${VLC_ROOT}/lib/libvlc.lib")
    target_include_directories(vlc_min SYSTEM PRIVATE "${VLC_ROOT}/include")
    target_link_directories(vlc_min PRIVATE "${VLC_ROOT}/lib")
    target_link_libraries(vlc_min PRIVATE libvlc mfplat mfuuid mf ole32)
endif()

# ===========================================================================
# Linux
# ===========================================================================
else()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2 SDL2_ttf)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)
pkg_check_modules(XEXT IMPORTED_TARGET xext)

add_executable(video_player src/main_linux.cpp src/settings.cpp)
target_compile_definitions(video_player PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(video_player PRIVATE PkgConfig::SDL2 PkgConfig::X11)
if(XEXT_FOUND)
    target_link_libraries(video_player PRIVATE PkgConfig::XEXT)
    target_compile_definitions(video_player PRIVATE HAVE_XSHAPE=1)
endif()
target_compile_options(video_player PRIVATE -Wall -Wextra)

# libVLC do sistema
pkg_check_modules(VLC IMPORTED_TARGET libvlc)
if(VLC_FOUND)
    message(STATUS "libVLC: sistema")
    target_sources(video_player PRIVATE src/player_vlc.cpp)
    target_link_libraries(video_player PRIVATE PkgConfig::VLC)
    target_compile_definitions(video_player PRIVATE HAVE_VLC=1)
endif()

# FFmpeg do sistema
pkg_check_modules(FFMPEG IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
if(FFMPEG_FOUND)
    message(STATUS "FFmpeg: sistema")
    target_sources(video_player PRIVATE src/player_ffmpeg.cpp)
    target_link_libraries(video_player PRIVATE PkgConfig::FFMPEG)
    target_compile_definitions(video_player PRIVATE HAVE_FFMPEG=1)
endif()

install(TARGETS video_player RUNTIME DESTINATION bin)
install(DIRECTORY assets/fonts DESTINATION share/video-player)
install(FILES packaging/video-player.desktop DESTINATION share/applications)
install(FILES docs/icon.png DESTINATION share/icons/hicolor/256x256/apps RENAME video-player.png)

endif()
