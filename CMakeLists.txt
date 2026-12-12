cmake_minimum_required(VERSION 3.24)
project(Snowling VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Static CRT (/MT in Release, /MTd in Debug) for a self-contained single .exe
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Locate fxc.exe from the Windows 10/11 SDK
find_program(FXC_EXECUTABLE
    NAMES fxc fxc.exe
    HINTS
        "$ENV{WindowsSdkDir}bin/$ENV{WindowsSDKVersion}/x64"
        "$ENV{WindowsSdkVerBinPath}x64"
    PATHS
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22621.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.22000.0/x64"
        "C:/Program Files (x86)/Windows Kits/10/bin/10.0.19041.0/x64"
)

if(NOT FXC_EXECUTABLE)
    file(GLOB WIN_SDK_FXC_CANDIDATES "C:/Program Files (x86)/Windows Kits/10/bin/*/x64/fxc.exe")
    list(SORT WIN_SDK_FXC_CANDIDATES ORDER DESCENDING)
    list(GET WIN_SDK_FXC_CANDIDATES 0 FXC_EXECUTABLE)
endif()

if(NOT FXC_EXECUTABLE)
    message(FATAL_ERROR "Could not locate fxc.exe in Windows SDK. Ensure Windows 10/11 SDK is installed.")
endif()
message(STATUS "Using FXC: ${FXC_EXECUTABLE}")

set(SHADER_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders")
file(MAKE_DIRECTORY "${SHADER_GEN_DIR}")

set(GENERATED_SHADER_HEADERS "")

function(compile_hlsl_shader HLSL_FILE ENTRY_POINT PROFILE VAR_NAME OUT_HEADER)
    set(IN_PATH "${CMAKE_CURRENT_SOURCE_DIR}/${HLSL_FILE}")
    set(OUT_PATH "${SHADER_GEN_DIR}/${OUT_HEADER}")
    set(FXC_FLAGS /nologo /WX /T ${PROFILE} /E ${ENTRY_POINT} /Vn ${VAR_NAME} /Fh "${OUT_PATH}" /I "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        list(APPEND FXC_FLAGS /Zi /Od)
    else()
        list(APPEND FXC_FLAGS /O3)
    endif()

    add_custom_command(
        OUTPUT "${OUT_PATH}"
        COMMAND "${FXC_EXECUTABLE}" ${FXC_FLAGS} "${IN_PATH}"
        DEPENDS "${IN_PATH}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.hlsli"
        COMMENT "Compiling HLSL ${HLSL_FILE} (${ENTRY_POINT} -> ${PROFILE})"
        VERBATIM
    )
    list(APPEND GENERATED_SHADER_HEADERS "${OUT_PATH}")
    set(GENERATED_SHADER_HEADERS "${GENERATED_SHADER_HEADERS}" PARENT_SCOPE)
endfunction()

# Build-time compiled HLSL SM5.0 shaders
compile_hlsl_shader("shaders/flakes.hlsl"        "VSMain"    "vs_5_0" "g_vs_flakes"        "flakes_vs.h")
compile_hlsl_shader("shaders/flakes.hlsl"        "PSMain"    "ps_5_0" "g_ps_flakes"        "flakes_ps.h")
compile_hlsl_shader("shaders/flakes.hlsl"        "VSDynMain" "vs_5_0" "g_vs_dyn_flakes"    "dyn_flakes_vs.h")
compile_hlsl_shader("shaders/flakes.hlsl"        "PSDynMain" "ps_5_0" "g_ps_dyn_flakes"    "dyn_flakes_ps.h")
compile_hlsl_shader("shaders/debug_overlay.hlsl" "VSMain"    "vs_5_0" "g_vs_debug_overlay" "debug_overlay_vs.h")
compile_hlsl_shader("shaders/debug_overlay.hlsl" "PSMain"    "ps_5_0" "g_ps_debug_overlay" "debug_overlay_ps.h")
compile_hlsl_shader("shaders/punchout.hlsl"      "VSMain"    "vs_5_0" "g_vs_punchout"      "punchout_vs.h")
compile_hlsl_shader("shaders/punchout.hlsl"      "PSMain"    "ps_5_0" "g_ps_punchout"      "punchout_ps.h")
compile_hlsl_shader("shaders/window_deco.hlsl"   "VSMain"    "vs_5_0" "g_vs_window_deco"   "window_deco_vs.h")
compile_hlsl_shader("shaders/window_deco.hlsl"   "PSMain"    "ps_5_0" "g_ps_window_deco"   "window_deco_ps.h")
compile_hlsl_shader("shaders/frost.hlsl"         "VSMain"    "vs_5_0" "g_vs_frost"         "frost_vs.h")
compile_hlsl_shader("shaders/frost.hlsl"         "PSMain"    "ps_5_0" "g_ps_frost"         "frost_ps.h")
compile_hlsl_shader("shaders/snowman.hlsl"       "VSMain"    "vs_5_0" "g_vs_snowman"       "snowman_vs.h")
compile_hlsl_shader("shaders/snowman.hlsl"       "PSMain"    "ps_5_0" "g_ps_snowman"       "snowman_ps.h")

add_executable(Snowling WIN32
    src/main.cpp
    src/core/app_controller.cpp
    src/core/auto_pause.cpp
    src/core/config.cpp
    src/core/dcomp_renderer.cpp
    src/core/debug_hud.cpp
    src/core/interval_ops.cpp
    src/core/logger.cpp
    src/core/monitor_mgr.cpp
    src/core/tray_hotkey.cpp
    src/core/window_tracker.cpp
    src/weather/snow/flake_sim.cpp
    src/weather/snow/frost_generator.cpp
    src/weather/snow/frost_preview.cpp
    src/weather/snow/frost_system.cpp
    src/weather/snow/icicle_system.cpp
    src/weather/snow/ledge_heightmap.cpp
    src/weather/snow/snow_module.cpp
    src/weather/snow/snowman.cpp
    tests/selftest.cpp
    ${GENERATED_SHADER_HEADERS}
)

target_include_directories(Snowling PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_compile_definitions(Snowling PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

option(SNOWLING_ASAN "Enable AddressSanitizer (Debug builds)" OFF)

if(MSVC)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" SNOWLING_NATIVE_SRC_DIR)
    target_compile_options(Snowling PRIVATE
        /W4
        /WX
        /GS
        /sdl
        /permissive-
        /Zc:__cplusplus
        /EHsc
        "/d1trimfile:${SNOWLING_NATIVE_SRC_DIR}"
        $<$<BOOL:${SNOWLING_ASAN}>:/fsanitize=address;/Z7;/Od>
        $<$<NOT:$<BOOL:${SNOWLING_ASAN}>>:/guard:cf;/guard:ehcont>
        $<$<AND:$<CONFIG:Release>,$<NOT:$<BOOL:${SNOWLING_ASAN}>>>:/O2;/GL;/Qspectre>
    )
    target_link_options(Snowling PRIVATE
        /DYNAMICBASE
        /HIGHENTROPYVA
        /NXCOMPAT
        /CETCOMPAT
        $<$<NOT:$<BOOL:${SNOWLING_ASAN}>>:/guard:cf;/guard:ehcont>
        $<$<AND:$<CONFIG:Release>,$<NOT:$<BOOL:${SNOWLING_ASAN}>>>:/LTCG;/OPT:REF;/OPT:ICF;/PDBALTPATH:%_PDB%>
    )
endif()

target_link_libraries(Snowling PRIVATE
    d3d11
    dxgi
    dcomp
    dwmapi
    shcore
    shell32
    user32
    gdi32
    advapi32
    wtsapi32
    powrprof
    ole32
    windowscodecs
)
