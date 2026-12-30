cmake_minimum_required(VERSION 3.21)
set(CMAKE_OSX_ARCHITECTURES arm64)
project(Melvine LANGUAGES C CXX OBJC OBJCXX)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(DEPS "${CMAKE_CURRENT_SOURCE_DIR}/build/deps")
set(GEN "${CMAKE_CURRENT_SOURCE_DIR}/build/game")
set(DISC_IMAGE "" CACHE FILEPATH "PAL disc image")
if(NOT EXISTS "${DISC_IMAGE}" OR NOT EXISTS "${GEN}/Main/register_functions.cpp")
    message(FATAL_ERROR "Run make ISO=/path/to/game.iso first.")
endif()
set(PS2R "${DEPS}/PS2Recomp")
set(RT "${PS2R}/ps2xRuntime")
set(L "${RT}/src/lib")
set(OVL "${GEN}/Overlays")
set(HOST "${DEPS}/HiddenLeaf/recomp/runtime")
set(METAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Sources/Metal")
set(APPLE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Sources/Runtime")
add_compile_options(-fno-strict-aliasing -fwrapv -ffp-contract=off)
add_compile_definitions(USE_SSE2NEON PS2X_ENABLE_IOP_RPC_TRACE=0 PS2X_IOP_RPC_TRACE=0)
add_subdirectory("${PS2R}/ps2xIOP" iop EXCLUDE_FROM_ALL)

file(GLOB_RECURSE kernel CONFIGURE_DEPENDS "${L}/Kernel/*.cpp")
add_library(ps2_runtime STATIC ${kernel}
    ${L}/game_overrides.cpp ${L}/gs/ps2_gif_arbiter.cpp ${L}/gs/ps2_gs_memory.cpp
    ${L}/gs/gs_frontend.cpp ${L}/gs/gs_cpu_backend.cpp ${L}/ps2_iop_host.cpp
    ${L}/ps2_audio.cpp ${L}/ps2_audio_vag.cpp ${L}/ps2_memory.cpp ${L}/ps2_pad.cpp
    ${L}/ps2_rom_device.cpp ${L}/ps2_vfs.cpp ${L}/hl_perf.cpp ${L}/hl_vif_dump.cpp
    ${L}/ps2_runtime.cpp ${L}/ps2_vif1_interpreter.cpp ${L}/vu/ps2_vu1_core.cpp
    ${L}/vu/ps2_vu_fast.cpp ${L}/vu/ps2_vu1_upper.cpp ${L}/vu/ps2_vu1_lower.cpp
    ${L}/games_database.cpp)
target_include_directories(ps2_runtime PUBLIC "${RT}/include" "${L}/Kernel" "${L}/gs"
    "${DEPS}/sse2neon" "${GEN}/Main" "${OVL}"
)
target_compile_definitions(ps2_runtime PRIVATE PS2X_HAS_FFMPEG=0 PS2_RUNTIME_LOGS=1)
target_link_libraries(ps2_runtime PUBLIC ps2_iop PRIVATE
    "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo"
    "-framework AVFoundation" "-framework AVFAudio" "-framework CoreAudio")

file(GLOB code "${GEN}/Main/*_0x*.cpp" "${OVL}/*_0x*.cpp")
file(GLOB inputs "${OVL}/*_table.cpp" "${GEN}/Main/register_functions.cpp")
# Clang stalls on the 190k-store registration table. Split it every 1024 stores.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/tables.awk" CONTENT [=[
/^        [a-zA-Z_0-9]+\[[0-9]+\] = / {
    if (n++ % 1024 == 0) print "        [] {" > dest
    print > dest
    if (n % 1024 == 0) print "        }();" > dest
    next
}
{
    if (n % 1024) print "        }();" > dest
    n=0
    print > dest
}
]=])
foreach(input IN LISTS inputs)
    get_filename_component(name "${input}" NAME)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    add_custom_command(OUTPUT "${output}" DEPENDS "${input}" "${CMAKE_CURRENT_BINARY_DIR}/tables.awk"
        COMMAND /usr/bin/awk -v "dest=${output}"
            -f "${CMAKE_CURRENT_BINARY_DIR}/tables.awk"
            "${input}" VERBATIM)
    list(APPEND tables "${output}")
endforeach()
add_library(guest OBJECT ${code} ${tables})
target_link_libraries(guest PRIVATE ps2_runtime)
set_target_properties(guest PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 64)
target_compile_options(guest PRIVATE -O1)
set_source_files_properties(${tables} PROPERTIES COMPILE_OPTIONS "-O0" SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON)
target_precompile_headers(guest PRIVATE <ps2_runtime_macros.h> <ps2_runtime.h>
    <ps2_recompiled_functions.h> <ps2_recompiled_stubs.h> <ps2_syscalls.h> <ps2_stubs.h>)
add_executable(Melvine MACOSX_BUNDLE Sources/Runtime/NativeMain.cpp Sources/Runtime/Projection.cpp Sources/Online/ModeSelect.cpp ${HOST}/un5_overlays.cpp
    ${HOST}/hl_bench.cpp ${HOST}/hl_prof.cpp)
target_link_libraries(Melvine PRIVATE guest ps2_runtime)
set_target_properties(Melvine PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build/native")
# Changing Info.plist after linking invalidates the bundle signature.
set(minimum "${CMAKE_OSX_DEPLOYMENT_TARGET}")
if(NOT minimum)
    execute_process(COMMAND sw_vers -productVersion OUTPUT_VARIABLE version OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REGEX MATCH "^[0-9]+[.][0-9]+" minimum "${version}")
endif()
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist" info)
string(REPLACE "<string>13.0</string>" "<string>${minimum}</string>" info "${info}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Native.plist" CONTENT "${info}")
set_target_properties(Melvine PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Native.plist")
set(ARMSX2 "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ARMSX2")
set(SPU "${ARMSX2}/pcsx2/SPU2")
set(BRIDGE "${DEPS}/HiddenLeaf/recomp/android")
add_library(spu2 STATIC "${BRIDGE}/spu2/hl_spu2.cpp"
    ${SPU}/ADSR.cpp ${SPU}/Debug.cpp ${SPU}/Dma.cpp ${SPU}/Mixer.cpp ${SPU}/ReadInput.cpp
    ${SPU}/RegTable.cpp ${SPU}/Reverb.cpp ${SPU}/ReverbResample.cpp ${SPU}/spu2_neon.cpp ${SPU}/spu2sys.cpp)
target_include_directories(spu2 PRIVATE "${APPLE_DIR}" "${BRIDGE}/host" "${BRIDGE}/spu2/compat" "${ARMSX2}/pcsx2" "${ARMSX2}"
    "${ARMSX2}/3rdparty/fmt/include" "${PS2R}/ps2xIOP/src")
target_compile_definitions(spu2 PRIVATE PCSX2_CORE)
target_link_libraries(Melvine PRIVATE spu2)
set(BOOT_ELF "${GEN}/SLES_556.05")
set_target_properties(Melvine PROPERTIES LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/Native.plist;${BOOT_ELF};${DISC_IMAGE};${CMAKE_CURRENT_SOURCE_DIR}/Bundle.cmake")
add_custom_command(TARGET Melvine POST_BUILD
    COMMAND ${CMAKE_COMMAND} "-DAPP=$<TARGET_BUNDLE_DIR:Melvine>" "-DDISC=${DISC_IMAGE}"
        "-DELF=${BOOT_ELF}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Bundle.cmake"
    VERBATIM)
target_sources(ps2_runtime PRIVATE ${L}/hl_vu_worker.cpp)
set_source_files_properties(${L}/ps2_runtime.cpp ${L}/Kernel/EeScheduler.cpp ${L}/ps2_memory.cpp
    ${L}/gs/gs_frontend.cpp ${L}/ps2_pad.cpp ${L}/ps2_vif1_interpreter.cpp ${L}/hl_vu_worker.cpp
    PROPERTIES COMPILE_DEFINITIONS "MELVINE_PAL;MELVINE_WORKER")

set(TEST_SRC "${PS2R}/ps2xTest/src")
add_executable(RuntimeIO EXCLUDE_FROM_ALL Tests/RuntimeIO.cpp
    ${TEST_SRC}/test_function_table.cpp ${TEST_SRC}/ps2_runtime_io_tests.cpp)
target_include_directories(RuntimeIO PRIVATE "${PS2R}/ps2xTest/include")
target_link_libraries(RuntimeIO PRIVATE ps2_runtime)

foreach(notice IN ITEMS "${PS2R}/LICENSE" "${DEPS}/sse2neon/LICENSE"
        "${ARMSX2}/COPYING.GPLv3" "${ARMSX2}/3rdparty/fmt/LICENSE"
)
    get_filename_component(folder "${notice}" DIRECTORY)
    get_filename_component(origin "${folder}" NAME)
    set_source_files_properties("${notice}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/Licenses/${origin}")
    target_sources(Melvine PRIVATE "${notice}")
endforeach()

set_source_files_properties(${L}/gs/gs_cpu_backend.cpp PROPERTIES COMPILE_DEFINITIONS MELVINE_METAL
    INCLUDE_DIRECTORIES "${METAL_DIR};${APPLE_DIR}")
set_source_files_properties(${L}/Kernel/Stubs/Pad.cpp ${L}/Kernel/Stubs/MPEG.cpp ${L}/ps2_audio.cpp
    PROPERTIES COMPILE_DEFINITIONS MELVINE_PAL)
set_source_files_properties(${L}/gs/gs_frontend.cpp ${L}/ps2_runtime.cpp ${L}/ps2_audio.cpp
    ${L}/Kernel/Stubs/MPEG.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${METAL_DIR};${APPLE_DIR}")
target_include_directories(ps2_runtime PRIVATE "${METAL_DIR}")
target_sources(ps2_runtime PRIVATE Sources/Metal/GSDevice.mm Sources/Runtime/AppleHost.mm Sources/Runtime/AppleAudio.mm)
set_source_files_properties(Sources/Metal/GSDevice.mm Sources/Runtime/AppleHost.mm Sources/Runtime/AppleAudio.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(ps2_runtime PRIVATE "-framework Metal" "-framework Foundation" "-framework QuartzCore" "-framework CoreGraphics" "-framework AppKit" "-framework GameController")
set(metal_sources Sources/Metal/Display.metal Sources/Metal/GSLayout.h Sources/Metal/Raster.metal)
set_source_files_properties(${metal_sources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources HEADER_FILE_ONLY TRUE)
target_sources(Melvine PRIVATE ${metal_sources})
set_property(TARGET Melvine APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Sources/Metal/Display.metal;${CMAKE_CURRENT_SOURCE_DIR}/Sources/Metal/GSLayout.h;${CMAKE_CURRENT_SOURCE_DIR}/Sources/Metal/Raster.metal")

target_link_options(Melvine PRIVATE -Wl,-dead_strip -Wl,-dead_strip_dylibs)

target_sources(ps2_runtime PRIVATE Sources/Online/Online.cpp Sources/Online/Transport.mm Sources/Online/Lobby.mm Sources/Online/Session.mm)
set_source_files_properties(Sources/Online/Transport.mm Sources/Online/Lobby.mm Sources/Online/Session.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(ps2_runtime PRIVATE "-framework Network" "-framework Security")
add_executable(MenuTests EXCLUDE_FROM_ALL Tests/Lobby.mm ${TEST_SRC}/test_function_table.cpp)
target_include_directories(MenuTests PRIVATE "${PS2R}/ps2xTest/include")
target_link_libraries(MenuTests PRIVATE ps2_runtime)
