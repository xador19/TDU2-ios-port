# tdu2 - ReXGlue Recompiled Project
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(tdu2 LANGUAGES CXX)
if(IOS)
    # src/tdu2_ios_screen.mm; enabled before the SDK is added, as the SDK enables them in its
    # project() on Apple.
    enable_language(C OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# Sources
set(TDU2_SOURCES
    src/main.cpp
    src/tdu2_settings_menu.cpp
)

if(WIN32)
    add_executable(tdu2 WIN32 ${TDU2_SOURCES})
elseif(IOS)
    # An app bundle (ios/README.md): the runtime, the GPU plugin, the game module and MoltenVK
    # go in its Frameworks folder. The game files are not in the bundle; they are copied into
    # the app's Documents folder.
    set(TDU2_IOS_BUNDLE_ID "com.example.tdu2" CACHE STRING
        "iOS app identifier, unique to your Apple Developer team")
    add_executable(tdu2 MACOSX_BUNDLE ${TDU2_SOURCES} src/tdu2_ios.cpp src/tdu2_ios_screen.mm
                   src/tdu2_ios_touch.mm)
    set_target_properties(tdu2 PROPERTIES
        OUTPUT_NAME TDU2
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/ios/Info.plist.in"
        MACOSX_BUNDLE_GUI_IDENTIFIER "${TDU2_IOS_BUNDLE_ID}"
        MACOSX_BUNDLE_BUNDLE_NAME "TDU2"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0"
        MACOSX_BUNDLE_BUNDLE_VERSION "1")
    target_link_libraries(tdu2 PRIVATE "-framework UIKit" "-framework GameController"
                          "-framework QuartzCore" "-framework CoreGraphics")
    add_custom_command(TARGET tdu2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${REXGLUE_IOS_MOLTENVK_FRAMEWORK}"
            "$<TARGET_FILE_DIR:tdu2>/Frameworks/MoltenVK.framework"
        VERBATIM)
    # The home-screen icon (ios/make_icon.py), when it was made on this Mac.
    file(GLOB TDU2_IOS_ICONS "${CMAKE_CURRENT_SOURCE_DIR}/ios/local-res/AppIcon*.png")
    if(TDU2_IOS_ICONS)
        add_custom_command(TARGET tdu2 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TDU2_IOS_ICONS}
                "$<TARGET_FILE_DIR:tdu2>"
            VERBATIM)
    endif()
else()
    add_executable(tdu2 ${TDU2_SOURCES})
endif()

# ShiftGlue's GPU plugin (Vulkan native executor + Xenos fallback), loaded at runtime with
# --gpu_plugin=fh1. Its D3D12 path only loads prebuilt shader packs, so run on Vulkan.
rexglue_setup_target(tdu2 GPU_PLUGINS fh1)

# rex/ui headers include imgui.h. The installed SDK ships it in its include dir;
# a source-tree SDK (REXSDK_DIR) doesn't propagate it through rex::runtime.
if(REXSDK_DIR)
    target_include_directories(tdu2 PRIVATE "${REXSDK_DIR}/thirdparty/imgui")
endif()

# Symbols (PDBs) for the SDK's GPU plugin and runtime, same optimization, so the
# sampling profiler (tools/sampler) can name their functions.
# (CodeView PDBs are Windows only.)
option(TDU2_SDK_DEBUG_INFO "Build PDBs for rexgpu-fh1 and rexruntime" ${WIN32})
if(REXSDK_DIR AND TDU2_SDK_DEBUG_INFO)
    foreach(sdk_target rexgpu-fh1 rexruntime)
        if(TARGET ${sdk_target})
            target_compile_options(${sdk_target} PRIVATE -g -gcodeview)
            target_link_options(${sdk_target} PRIVATE -g)
        endif()
    endforeach()
endif()

# A linker map of the recompiled game module, to name its sub_XXXXXXXX functions
# from sampled addresses, and the bodies of its mid-asm hooks
# (config/testdrive2_dll_hooks.toml).
if(TARGET tdu2_TestDrive2_DLL)
    if(WIN32)
        target_link_options(tdu2_TestDrive2_DLL PRIVATE "-Wl,/MAP")
    endif()
    # The module's function registration is one function of about 190,000 calls, run once at
    # start: clang's optimizer spends over half an hour on it at -O3, and at -O0 on ARM64
    # GlobalISel's Localizer is quadratic in it. Unoptimized with FastISel, it builds quickly
    # (its own compile, without the -O3 precompiled header).
    set_source_files_properties(generated/testdrive2_dll/tdu2_register.cpp PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON COMPILE_OPTIONS "-O0;-fno-global-isel")
    target_sources(tdu2_TestDrive2_DLL PRIVATE src/tdu2_guest_hooks.cpp src/tdu2_recorder.cpp
                                                src/tdu2_game_log.cpp src/tdu2_casino.cpp
                                                src/tdu2_casino_slots.cpp src/tdu2_orb.cpp
                                                src/tdu2_online_world.cpp src/tdu2_quality.cpp)
    # Line-level symbols for the hand-written sources only (the PDB of the generated code
    # has just its public names), for the sampler's SAMPLER_LINES.
    if(TDU2_SDK_DEBUG_INFO)
        set_source_files_properties(src/tdu2_guest_hooks.cpp src/tdu2_recorder.cpp
                                    PROPERTIES COMPILE_OPTIONS "-g;-gcodeview")
        target_link_options(tdu2_TestDrive2_DLL PRIVATE -g)
    endif()
endif()
