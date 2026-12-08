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

set(API_SOURCES
    src/ands.c
    src/miniaudio.c
    src/midi.c
    src/util.c
    src/exp-vfs/miniz.c
    src/exp-vfs/miniz_tdef.c
    src/exp-vfs/miniz_tinfl.c
    src/exp-vfs/miniz_zip.c
    src/exp-vfs/skred_vfs.c
    src/skode-event.c
    src/skode-dict.c
    src/gen/skred_opcodes_gen.c
    src/skqueue.c
    src/udp.c
    src/udp-events.c
    src/http.c
    src/api.c
    src/synth.c
    src/synth-delay.c
    src/synth-osc.c
    src/synth-filter.c
    src/synth-voice.c
    src/synth-wave.c
    src/skode.c
    src/skode-session.c
    src/skode-ksynth-bridge.c
    src/skode-loader.c
    src/skode-opcode-exec.c
    src/skode-display-wave.c
    src/skode-diagnostics.c
    src/skode-audio-export.c
    src/skode-words-dsp.c
    src/skode-words-seq.c
    src/skode-words-data.c
    src/skode-words-system.c
    src/polyphony.c
    src/synth-alloc.c
    src/synth-ops.c
    src/automation-def.c
    src/automation-runtime.c
    src/seq.c
    src/recorder.c
)

if(SKRED_SCOPE)
    list(APPEND API_SOURCES src/scope-ipc.c)
endif()

if(SKRED_KSYNTH)
    list(APPEND API_SOURCES src/vendor/ksynth/ksynth.c)
endif()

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

# sk3 CLI and legacy compatibility aliases
add_executable(sk3 src/main.c)
target_link_libraries(sk3 PRIVATE api)
target_include_directories(sk3 PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
)

add_executable(mini-skred src/main.c)
target_link_libraries(mini-skred PRIVATE api)
target_include_directories(mini-skred PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
)

add_executable(skred src/main.c)
target_link_libraries(skred PRIVATE api)
target_include_directories(skred PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/gen"
)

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
    set(SK3_GUI_SRCS src/gui/sk3-gui-win32.c)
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
    add_executable(sk3-gui src/gui/sk3-gui-macos.m)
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
        add_executable(sk3-gui src/gui/sk3-gui-linux.c)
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

install(TARGETS api api_shared sk3 mini-skred skred
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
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

add_executable(dsp_math_tests tests/dsp_math_tests.c)
target_link_libraries(dsp_math_tests PRIVATE m)
target_include_directories(dsp_math_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_test(NAME synth.dsp-math COMMAND dsp_math_tests)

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

add_executable(host_command_tests tests/host_command_tests.c)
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

# =========================================================================
# DSP Toolkit Experiments & Standalone Examples
# =========================================================================

add_executable(render_dsp_demo tools/render_dsp_demo.c)
target_link_libraries(render_dsp_demo PRIVATE m)
target_include_directories(render_dsp_demo PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(pluck_example examples/pluck_example.c)
target_link_libraries(pluck_example PRIVATE m)
target_include_directories(pluck_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(drum_example examples/drum_example.c)
target_link_libraries(drum_example PRIVATE m)
target_include_directories(drum_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(wind_brass_example examples/wind_brass_example.c)
target_link_libraries(wind_brass_example PRIVATE m)
target_include_directories(wind_brass_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(polyblep_example examples/polyblep_example.c)
target_link_libraries(polyblep_example PRIVATE m)
target_include_directories(polyblep_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(vowel_example examples/vowel_example.c)
target_link_libraries(vowel_example PRIVATE m)
target_include_directories(vowel_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(speech_example examples/speech_example.c)
target_link_libraries(speech_example PRIVATE m)
target_include_directories(speech_example PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

# Meta-target to build all DSP experiments at once:
#   cmake --build build --target dsp_experiments
add_custom_target(dsp_experiments
    DEPENDS
        render_dsp_demo
        pluck_example
        drum_example
        wind_brass_example
        polyblep_example
        vowel_example
        speech_example
)

# Convenience target to build and run all audio demo renders:
#   cmake --build build --target run_dsp_demos
add_custom_target(run_dsp_demos
    COMMAND ${CMAKE_CURRENT_BINARY_DIR}/render_dsp_demo
    DEPENDS render_dsp_demo
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Rendering all DSP audio demo WAV files in repository root..."
)

set_source_files_properties(
    src/skode.c
    src/skode-words-dsp.c
    src/skode-words-data.c
    src/skode-words-seq.c
    src/skode-words-system.c
    PROPERTIES COMPILE_FLAGS "-Wno-multichar"
)
