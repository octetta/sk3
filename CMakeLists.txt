cmake_minimum_required(VERSION 3.10)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SKRED_VERSION)
string(STRIP "${SKRED_VERSION}" SKRED_VERSION)
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" SKRED_VERSION_MATCH "${SKRED_VERSION}")
if(NOT SKRED_VERSION_MATCH)
    message(FATAL_ERROR "VERSION must be MAJOR.MINOR.PATCH, got '${SKRED_VERSION}'")
endif()
set(SKRED_VERSION_MAJOR "${CMAKE_MATCH_1}")
set(SKRED_VERSION_MINOR "${CMAKE_MATCH_2}")
set(SKRED_VERSION_PATCH "${CMAKE_MATCH_3}")

set(PULP_VERSION "${SKRED_VERSION}")
set(PULP_VERSION_MAJOR "${SKRED_VERSION_MAJOR}")
set(PULP_VERSION_MINOR "${SKRED_VERSION_MINOR}")
set(PULP_VERSION_PATCH "${SKRED_VERSION_PATCH}")

project(skred VERSION "${SKRED_VERSION}" LANGUAGES C)
include(GNUInstallDirs)

option(SKRED_KSYNTH "Enable KSynth integration" ON)
option(SKRED_SCOPE "Enable SCOPE IPC" ON)
option(SKRED_UDP "Enable UDP networking" ON)

if(SKRED_KSYNTH)
    add_compile_definitions(KSYNTH=1)
endif()
if(SKRED_SCOPE)
    add_compile_definitions(SCOPE=1)
endif()
if(SKRED_UDP)
    add_compile_definitions(UDP=1)
endif()

if(SKRED_SCOPE AND WIN32)
    message(FATAL_ERROR "SCOPE=1 currently requires POSIX shared memory")
endif()

set(SKRED_VERSION_H "${CMAKE_CURRENT_BINARY_DIR}/skred-version.h")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/skred-version.h.in"
    "${SKRED_VERSION_H}"
    @ONLY
)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sources_core.manifest" API_SOURCES_CORE REGEX "^[^#].+")
set(API_SOURCES
    ${API_SOURCES_CORE}
    src/udp.c
    src/udp-events.c
)

if(SKRED_SCOPE)
    list(APPEND API_SOURCES src/scope-ipc.c)
endif()

if(SKRED_KSYNTH)
    list(APPEND API_SOURCES src/vendor/ksynth/ksynth.c)
endif()

# Layer 1 standalone DSP kernel library (no Skode, sequencer, MIDI, net, or audio drivers)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sources_dsp.manifest" SK3_DSP_SOURCES REGEX "^[^#].+")
if(SKRED_KSYNTH)
    list(APPEND SK3_DSP_SOURCES src/vendor/ksynth/ksynth.c)
endif()

add_library(sk3_dsp STATIC ${SK3_DSP_SOURCES})
set_target_properties(sk3_dsp PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(sk3_dsp PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
)
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    target_link_libraries(sk3_dsp PUBLIC m)
endif()

# Layer 2 standalone clock & event kernel library (links sk3_dsp only)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sources_clock.manifest" SK3_CLOCK_SOURCES REGEX "^[^#].+")
add_library(sk3_clock STATIC ${SK3_CLOCK_SOURCES})
set_target_properties(sk3_clock PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(sk3_clock PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
)
target_link_libraries(sk3_clock PUBLIC sk3_dsp)
if(NOT WIN32 AND NOT EMSCRIPTEN)
    target_link_libraries(sk3_clock PUBLIC pthread)
endif()

# Layer 3A standalone Skode event/opcode runtime library (links sk3_clock only; no parser/compiler/IO)
set(SK3_MACHINE_SOURCES
    src/skode-event.c
    src/skode-opcode-exec.c
    src/gen/skred_rt_opcodes_gen.c
    src/skode-module.c
)
add_library(sk3_machine STATIC ${SK3_MACHINE_SOURCES})
set_target_properties(sk3_machine PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(sk3_machine PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
)
target_link_libraries(sk3_machine PUBLIC sk3_clock)

# Static library
add_library(api STATIC ${API_SOURCES})
set_target_properties(api PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Shared library
add_library(api_shared SHARED ${API_SOURCES})
set_target_properties(api_shared PROPERTIES
    OUTPUT_NAME api
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}"
    POSITION_INDEPENDENT_CODE ON
    WINDOWS_EXPORT_ALL_SYMBOLS ON
)

foreach(tgt api api_shared)
    target_include_directories(${tgt} PUBLIC
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
    )
    target_compile_definitions(${tgt} PUBLIC SKRED_MIDI_ENABLED=1)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${tgt} PRIVATE -ffunction-sections -fdata-sections)
    endif()
    if(EMSCRIPTEN)
        target_link_libraries(${tgt} PUBLIC "-sASYNCIFY")
    elseif(APPLE)
        find_library(COREMIDI_FRAMEWORK CoreMIDI REQUIRED)
        find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
        target_link_libraries(${tgt} PUBLIC ${COREMIDI_FRAMEWORK} ${COREFOUNDATION_FRAMEWORK})
    elseif(WIN32)
        target_link_libraries(${tgt} PUBLIC ws2_32 winmm)
    elseif(UNIX)
        find_package(ALSA REQUIRED)
        target_include_directories(${tgt} PRIVATE ${ALSA_INCLUDE_DIRS})
        target_link_libraries(${tgt} PUBLIC ${ALSA_LIBRARIES} m pthread dl)
    endif()
endforeach()

# sk3 CLI
add_executable(sk3 src/main.c src/host_commands.c src/vendor/qrcodegen/qrcodegen.c)
target_link_libraries(sk3 PRIVATE api)
target_include_directories(sk3 PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
)

if(APPLE)
    target_link_options(sk3 PRIVATE -Wl,-dead_strip "$<$<CONFIG:Release>:-Wl,-x>")
elseif(UNIX AND NOT EMSCRIPTEN AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_link_options(sk3 PRIVATE -Wl,--gc-sections "$<$<CONFIG:Release>:-Wl,-s>")
endif()

if(SKRED_SCOPE)
    add_executable(scope_reader src/scope-reader.c)
    target_link_libraries(scope_reader PRIVATE api)
    target_include_directories(scope_reader PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
    )
endif()

# GUI frontends for Linux, Windows, and macOS
if(WIN32)
    set(SK3_GUI_SRCS src/gui/sk3-gui-win32.c src/host_commands.c)
    find_program(WINDRES_BIN NAMES x86_64-w64-mingw32-windres windres)
    if(WINDRES_BIN)
        add_custom_command(
            OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/osko.res.o"
            COMMAND "${WINDRES_BIN}" -i "${CMAKE_CURRENT_SOURCE_DIR}/assets/osko.rc" -O coff -o "${CMAKE_CURRENT_BINARY_DIR}/osko.res.o"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/osko.rc" "${CMAKE_CURRENT_SOURCE_DIR}/assets/osko.ico"
            COMMENT "Compiling Windows resource icon osko.rc"
        )
        list(APPEND SK3_GUI_SRCS "${CMAKE_CURRENT_BINARY_DIR}/osko.res.o")
    endif()
    add_executable(sk3-gui WIN32 ${SK3_GUI_SRCS})
    target_link_libraries(sk3-gui PRIVATE api gdi32 comctl32 shell32 ws2_32 ole32 winmm)
    target_include_directories(sk3-gui PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gui"
    )
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_link_options(sk3-gui PRIVATE "-Wl,--subsystem,windows")
    endif()
    install(TARGETS sk3-gui RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
elseif(APPLE)
    add_executable(sk3-gui src/gui/sk3-gui-macos.m src/host_commands.c)
    target_link_libraries(sk3-gui PRIVATE api "-framework Cocoa")
    target_include_directories(sk3-gui PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/gui"
    )
    target_compile_options(sk3-gui PRIVATE -fobjc-arc)
    install(TARGETS sk3-gui RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
elseif(UNIX)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(X11_XFT QUIET x11 xft)
    endif()
    if(X11_XFT_FOUND)
        add_executable(sk3-gui src/gui/sk3-gui-linux.c src/host_commands.c)
        target_link_libraries(sk3-gui PRIVATE api ${X11_XFT_LIBRARIES} m pthread)
        target_include_directories(sk3-gui PRIVATE
            "${CMAKE_CURRENT_BINARY_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/exp-vfs"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/gui"
            ${X11_XFT_INCLUDE_DIRS}
        )
        target_link_directories(sk3-gui PRIVATE ${X11_XFT_LIBRARY_DIRS})
        install(TARGETS sk3-gui RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
endif()

# Installation headers
install(FILES
    src/api.h
    src/skred.h
    src/skred_dsp.h
    src/skred_clock.h
    src/skred_bundle.h
    src/control-events.h
    src/skode-module.h
    src/polyphony.h
    src/synth-config.h
    src/synth-types.h
    src/portable_atomic.h
    src/skode.h
    src/ands.h
    src/seq.h
    src/exp-vfs/skred_vfs.h
    "${SKRED_VERSION_H}"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/skred"
)

# Test Suite
enable_testing()

add_executable(ands_parser_tests tests/ands_parser_tests.c)
target_link_libraries(ands_parser_tests PRIVATE api)
target_include_directories(ands_parser_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME ands.parser-contract COMMAND ands_parser_tests)

add_executable(skode_append_tests tests/skode_append_tests.c)
target_link_libraries(skode_append_tests PRIVATE api)
target_include_directories(skode_append_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME ands.append-words COMMAND skode_append_tests)

add_executable(skode_state_tests tests/skode_state_tests.c)
target_link_libraries(skode_state_tests PRIVATE api)
target_include_directories(skode_state_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
target_compile_definitions(skode_state_tests PRIVATE
    SKRED_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    SKRED_TEST_TRACKS=1
    SKRED_TEST_RECORD_SCOPE=1
    SKRED_TEST_PD=1
    SKRED_TEST_FM=1
    SKRED_TEST_KSYNTH=1
    SKRED_TEST_MIDI=1
)
add_test(NAME skode.command-state COMMAND skode_state_tests)
add_test(NAME skode.session-archive COMMAND skode_state_tests --session-only)

add_executable(container_tests tests/container_tests.c)
target_link_libraries(container_tests PRIVATE api)
target_include_directories(container_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME container.isolation-and-api COMMAND container_tests)

add_executable(skqueue_tests tests/skqueue_tests.c)
target_link_libraries(skqueue_tests PRIVATE api)
target_include_directories(skqueue_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME skqueue.concurrent-publication COMMAND skqueue_tests)

add_executable(audio_command_tests tests/audio_command_tests.c)
target_link_libraries(audio_command_tests PRIVATE api)
target_include_directories(audio_command_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME audio.command-routing COMMAND audio_command_tests)

add_executable(hard_sync_tests tests/hard_sync_tests.c)
target_link_libraries(hard_sync_tests PRIVATE api)
target_include_directories(hard_sync_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.hard-sync COMMAND hard_sync_tests)

add_executable(noise_tests tests/noise_tests.c)
target_link_libraries(noise_tests PRIVATE api)
target_include_directories(noise_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.noise-generator COMMAND noise_tests)

add_executable(bandlimited_tests tests/bandlimited_tests.c)
target_link_libraries(bandlimited_tests PRIVATE api)
target_include_directories(bandlimited_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.bandlimited-wavetables COMMAND bandlimited_tests)

add_executable(midi_tests tests/midi_tests.c)
target_link_libraries(midi_tests PRIVATE api)
target_include_directories(midi_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME midi.control-event-bridge COMMAND midi_tests)

add_executable(polyphony_tests tests/polyphony_tests.c)
target_link_libraries(polyphony_tests PRIVATE api)
target_include_directories(polyphony_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
target_compile_definitions(polyphony_tests PRIVATE SKRED_TEST_TRACKS=1)
add_test(NAME polyphony.groups-pools-and-graphs COMMAND polyphony_tests)

add_executable(mksynth_equivalence_tests src/gen/test_synth_equivalence_gen.c)
target_link_libraries(mksynth_equivalence_tests PRIVATE api)
target_include_directories(mksynth_equivalence_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.mksynth-equivalence COMMAND mksynth_equivalence_tests)

add_executable(ksynth_bridge_tests tests/ksynth_bridge_tests.c)
target_link_libraries(ksynth_bridge_tests PRIVATE api)
target_include_directories(ksynth_bridge_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
target_compile_definitions(ksynth_bridge_tests PRIVATE SKRED_TEST_KSYNTH=1)
add_test(NAME ksynth.array-bridge COMMAND ksynth_bridge_tests)

add_executable(recording_tests tests/recording_tests.c)
target_link_libraries(recording_tests PRIVATE api)
target_include_directories(recording_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME recording.track-routing COMMAND recording_tests)

add_executable(http_tests tests/http_tests.c)
target_link_libraries(http_tests PRIVATE api)
target_include_directories(http_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME network.http-post-control COMMAND http_tests)

add_executable(tcp_tests tests/tcp_tests.c)
target_link_libraries(tcp_tests PRIVATE api)
target_include_directories(tcp_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME network.polymorphic-tcp-control COMMAND tcp_tests)

add_executable(bop_tests tests/bop_tests.c)
target_link_libraries(bop_tests PRIVATE api)
target_include_directories(bop_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME protocol.binary-opcode-bop COMMAND bop_tests)

add_executable(synth_ops_tests tests/synth_ops_tests.c)
target_link_libraries(synth_ops_tests PRIVATE api)
target_include_directories(synth_ops_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.shared-operations COMMAND synth_ops_tests)

add_executable(dsp_kernel_tests tests/dsp_kernel_tests.c)
target_link_libraries(dsp_kernel_tests PRIVATE sk3_dsp)
target_include_directories(dsp_kernel_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME dsp.standalone-kernel COMMAND dsp_kernel_tests)

add_executable(dsp_concurrent_tests tests/dsp_concurrent_tests.c)
target_link_libraries(dsp_concurrent_tests PRIVATE api)
target_include_directories(dsp_concurrent_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME dsp.concurrent-isolation COMMAND dsp_concurrent_tests)

add_executable(context_api_tests tests/context_api_tests.c)
target_link_libraries(context_api_tests PRIVATE api)
target_include_directories(context_api_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME api.context-isolation COMMAND context_api_tests)

add_executable(clock_kernel_tests tests/clock_kernel_tests.c)
target_link_libraries(clock_kernel_tests PRIVATE sk3_clock)
target_include_directories(clock_kernel_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME clock.standalone-kernel COMMAND clock_kernel_tests)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux"
   AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang"
   AND NOT CMAKE_C_FLAGS MATCHES "fsanitize=address")
    add_executable(rt_alloc_tests tests/rt_alloc_tests.c)
    target_link_libraries(rt_alloc_tests PRIVATE sk3_clock)
    target_include_directories(rt_alloc_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
    target_link_options(rt_alloc_tests PRIVATE
        "-Wl,--wrap=malloc"
        "-Wl,--wrap=calloc"
        "-Wl,--wrap=realloc"
        "-Wl,--wrap=free"
    )
    add_test(NAME rt.zero-alloc-audio-thread COMMAND rt_alloc_tests)
endif()

add_executable(bundle_player_tests tests/bundle_player_tests.c)
target_link_libraries(bundle_player_tests PRIVATE sk3_clock)
target_include_directories(bundle_player_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME bundle.precompiled-player COMMAND bundle_player_tests)

# Minimal Musical Machine build profile (Layer 1 + Layer 2 only; zero Skode/HTTP/UDP/miniaudio)
add_executable(sk3_machine_player src/sk3_machine_player.c)
target_link_libraries(sk3_machine_player PRIVATE sk3_clock)
target_include_directories(sk3_machine_player PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sk3_machine_player PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(sk3_machine_player PRIVATE "-Wl,--gc-sections")
endif()

add_executable(machine_demo_parity_tests tests/machine_demo_parity_tests.c)
target_link_libraries(machine_demo_parity_tests PRIVATE api)
target_include_directories(machine_demo_parity_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME machine.demo-parity
         COMMAND machine_demo_parity_tests "$<TARGET_FILE:sk3_machine_player>" "${CMAKE_CURRENT_SOURCE_DIR}/demos")

add_executable(automation_def_tests tests/automation_def_tests.c)
target_link_libraries(automation_def_tests PRIVATE api)
target_include_directories(automation_def_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME automation.definitions-and-registry COMMAND automation_def_tests)

add_executable(automation_runtime_tests tests/automation_runtime_tests.c)
target_link_libraries(automation_runtime_tests PRIVATE api)
target_include_directories(automation_runtime_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME automation.instances-and-runtime COMMAND automation_runtime_tests)

add_executable(benchmark_automation tests/benchmark_automation.c)
target_link_libraries(benchmark_automation PRIVATE api)
target_include_directories(benchmark_automation PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME automation.polyphony-benchmark COMMAND benchmark_automation)

add_executable(host_command_tests tests/host_command_tests.c src/host_commands.c)
target_link_libraries(host_command_tests PRIVATE api)
target_include_directories(host_command_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME host.command-processor COMMAND host_command_tests)

add_executable(ab_patch_tests tests/ab_patch_tests.c)
target_link_libraries(ab_patch_tests PRIVATE api)
target_include_directories(ab_patch_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
add_test(NAME synth.ab-patches COMMAND ab_patch_tests "${CMAKE_CURRENT_SOURCE_DIR}/patches/ab")

if(SKRED_SCOPE)
    add_executable(scope_ipc_tests tests/scope_ipc_tests.c)
    target_link_libraries(scope_ipc_tests PRIVATE api)
    target_include_directories(scope_ipc_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
    add_test(NAME scope.shared-memory-publication COMMAND scope_ipc_tests)
endif()

add_executable(render_equivalence_probe EXCLUDE_FROM_ALL tests/render_equivalence_probe.c)
target_link_libraries(render_equivalence_probe PRIVATE api)
target_include_directories(render_equivalence_probe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")

add_executable(synth_callback_bench EXCLUDE_FROM_ALL tests/synth_callback_bench.c)
target_link_libraries(synth_callback_bench PRIVATE api)
target_include_directories(synth_callback_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src/gen")
target_compile_definitions(synth_callback_bench PRIVATE SKRED_BENCH_PD=1 SKRED_BENCH_FM=1)

set_source_files_properties(
    src/skode.c
    src/skode-words-dsp.c
    src/skode-words-data.c
    src/skode-words-seq.c
    src/skode-words-system.c
    PROPERTIES COMPILE_FLAGS "-Wno-multichar"
)

install(TARGETS api api_shared sk3_dsp sk3_clock sk3_machine sk3 sk3_machine_player
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
