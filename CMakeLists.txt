cmake_minimum_required(VERSION 3.24)
project(G2NOTR_DLSS_OVERDRIVE VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Link MSVC CRT statically (/MT) so binaries never fail on older VC++ Redistributables
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT WIN32)
    message(FATAL_ERROR "G2NOTR-DLSS-OVERDRIVE targets Windows (Win32 x86 bridge + Win64 x64 Streamline host).")
endif()

option(USE_OFFICIAL_STREAMLINE_SDK "Use official NVIDIA-RTX/Streamline SDK headers for Host64" OFF)
set(STREAMLINE_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/Streamline" CACHE PATH "Path to NVIDIA-RTX/Streamline root")

set(SHARED_SOURCES
    src/shared/logger.cpp
    src/shared/config.cpp
)

set(SHARED_HEADERS
    src/shared/ipc_protocol.h
    src/shared/ipc_names.h
    src/shared/logger.h
    src/shared/config.h
    src/shared/camera_math.h
    include/g2_dlss_api.h
)

# ============================================================================
# Target 1 (Win32 / x86): G2_DLSS_Bridge32.dll
# Loaded inside 32-bit Gothic2.exe by patched SaiyansKing GD3D11
# ============================================================================
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(STATUS "Configuring 32-bit target: G2_DLSS_Bridge32.dll (for Gothic2.exe + GD3D11)")

    add_library(G2_DLSS_Bridge32 SHARED
        ${SHARED_SOURCES}
        ${SHARED_HEADERS}
        src/bridge32/dllmain_32.cpp
        src/bridge32/bridge_core.cpp
        src/bridge32/bridge_core.h
        src/bridge32/d3d11_shared_ring.cpp
        src/bridge32/d3d11_shared_ring.h
        src/bridge32/d3d11_motion_vectors.cpp
        src/bridge32/d3d11_motion_vectors.h
        src/bridge32/host_launcher.cpp
        src/bridge32/host_launcher.h
        src/bridge32/hotkeys_32.cpp
        src/bridge32/hotkeys_32.h
        src/bridge32/g2_dlss_bridge32.def
    )

    target_include_directories(G2_DLSS_Bridge32 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    target_compile_definitions(G2_DLSS_Bridge32 PRIVATE
        G2DLSS_BRIDGE_EXPORTS
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
    )

    if(MSVC)
        target_compile_options(G2_DLSS_Bridge32 PRIVATE /W4 /MP /EHsc /permissive-)
        target_link_options(G2_DLSS_Bridge32 PRIVATE /INCREMENTAL:NO)
    endif()

    target_link_libraries(G2_DLSS_Bridge32 PRIVATE
        d3d11
        dxgi
        d3dcompiler
        dxguid
        user32
        advapi32
    )

# ============================================================================
# Target 2 (x64): G2_DLSS_Host64.exe
# Native 64-bit DirectX 12 + NVIDIA Streamline (DLSS SR + FG + Reflex) + HDR
# ============================================================================
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(STATUS "Configuring 64-bit target: G2_DLSS_Host64.exe (D3D12 + NVIDIA Streamline + Native HDR)")

    add_executable(G2_DLSS_Host64 WIN32
        ${SHARED_SOURCES}
        ${SHARED_HEADERS}
        src/host64/main_host64.cpp
        src/host64/sl_abi_compat.h
        src/host64/streamline_engine.cpp
        src/host64/streamline_engine.h
        src/host64/hdr_pipeline.cpp
        src/host64/hdr_pipeline.h
        src/host64/d3d12_renderer.cpp
        src/host64/d3d12_renderer.h
        src/host64/osd_overlay.cpp
        src/host64/osd_overlay.h
    )

    target_include_directories(G2_DLSS_Host64 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    if(USE_OFFICIAL_STREAMLINE_SDK AND EXISTS "${STREAMLINE_SDK_DIR}/include/sl.h")
        target_include_directories(G2_DLSS_Host64 PRIVATE "${STREAMLINE_SDK_DIR}/include")
        target_compile_definitions(G2_DLSS_Host64 PRIVATE G2_USE_OFFICIAL_SL_HEADERS=1)
        message(STATUS "[G2_DLSS_Host64] Using official NVIDIA Streamline SDK headers: ${STREAMLINE_SDK_DIR}/include")
    else()
        target_compile_definitions(G2_DLSS_Host64 PRIVATE G2_USE_OFFICIAL_SL_HEADERS=0)
        message(STATUS "[G2_DLSS_Host64] Using built-in Streamline 2.7+ ABI-compatible headers")
    endif()

    target_compile_definitions(G2_DLSS_Host64 PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        UNICODE
        _UNICODE
    )

    if(MSVC)
        target_compile_options(G2_DLSS_Host64 PRIVATE /W4 /MP /EHsc /permissive-)
        target_link_options(G2_DLSS_Host64 PRIVATE /INCREMENTAL:NO)
    endif()

    target_link_libraries(G2_DLSS_Host64 PRIVATE
        d3d12
        dxgi
        d3dcompiler
        dxguid
        user32
        gdi32
        gdiplus
        shell32
        advapi32
    )
endif()
