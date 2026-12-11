cmake_minimum_required(VERSION 3.16)
project(musicfs_backend VERSION 0.2.0 LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(FLUIDSYNTH REQUIRED IMPORTED_TARGET fluidsynth>=2.2)
pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile>=1.0.28)
option(MUSIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MUSIC_SANITIZE "Enable address and undefined behavior sanitizers" OFF)
set(MUSIC_SOUNDFONT "/usr/share/sounds/sf2/FluidR3_GM.sf2" CACHE FILEPATH "GM SoundFont for integration tests")

add_library(music_backend STATIC
        src/backend/model.c
        src/backend/music_backend.c
        src/backend/engine.c
        src/backend/catalog.c
        src/backend/storage.c
        src/backend/vendor/cJSON.c
)

target_include_directories(music_backend PUBLIC src/backend)
target_link_libraries(music_backend PRIVATE PkgConfig::FLUIDSYNTH PkgConfig::SNDFILE Threads::Threads m)
target_compile_options(music_backend PRIVATE -Wall -Wextra -Wpedantic)
if(MUSIC_WARNINGS_AS_ERRORS)
    target_compile_options(music_backend PRIVATE -Werror)
endif()
if(MUSIC_SANITIZE)
    target_compile_options(music_backend PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(music_backend PUBLIC -fsanitize=address,undefined)
endif()
include(CTest)
add_executable(music_demo examples/demo.c)
target_link_libraries(music_demo PRIVATE music_backend)
target_compile_options(music_demo PRIVATE -Wall -Wextra -Wpedantic)
if(MUSIC_WARNINGS_AS_ERRORS)
    target_compile_options(music_demo PRIVATE -Werror)
endif()
if(BUILD_TESTING)
    foreach(name model backend audio failure samples persistence catalog storage_errors paths)
        add_executable(test_${name} tests/test_${name}.c)
        target_include_directories(test_${name} PRIVATE src/backend)
        target_link_libraries(test_${name} PRIVATE music_backend PkgConfig::SNDFILE Threads::Threads m)
        target_compile_options(test_${name} PRIVATE -Wall -Wextra -Wpedantic)
        if(MUSIC_WARNINGS_AS_ERRORS)
            target_compile_options(test_${name} PRIVATE -Werror)
        endif()
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${MUSIC_SOUNDFONT}")
        add_executable(test_sync_warning tests/test_sync_warning.c)
        target_link_libraries(test_sync_warning PRIVATE music_backend)
        target_compile_options(test_sync_warning PRIVATE -Wall -Wextra -Wpedantic)
        target_link_options(test_sync_warning PRIVATE -Wl,--wrap=fsync)
        add_test(NAME sync_warning COMMAND test_sync_warning "${MUSIC_SOUNDFONT}")
        set_tests_properties(sync_warning PROPERTIES TIMEOUT 60)
    endif()
    add_test(NAME model COMMAND test_model)
    if(EXISTS "${MUSIC_SOUNDFONT}")
        add_test(NAME backend COMMAND test_backend "${MUSIC_SOUNDFONT}")
        add_test(NAME audio COMMAND test_audio "${MUSIC_SOUNDFONT}")
        add_test(NAME failure COMMAND test_failure "${MUSIC_SOUNDFONT}")
        add_test(NAME paths COMMAND test_paths "${MUSIC_SOUNDFONT}")
        add_test(NAME storage_errors COMMAND test_storage_errors "${MUSIC_SOUNDFONT}")
        add_test(NAME catalog COMMAND test_catalog "${MUSIC_SOUNDFONT}")
        add_test(NAME persistence COMMAND test_persistence "${MUSIC_SOUNDFONT}")
        add_test(NAME samples COMMAND test_samples "${MUSIC_SOUNDFONT}")
        add_test(NAME demo COMMAND music_demo "${MUSIC_SOUNDFONT}"
            "${CMAKE_CURRENT_BINARY_DIR}/example.wav" "${CMAKE_CURRENT_SOURCE_DIR}/examples/complex.notes" --data-dir "${CMAKE_CURRENT_BINARY_DIR}/demo-state")
        add_test(NAME demo_samples COMMAND music_demo "${MUSIC_SOUNDFONT}"
            "${CMAKE_CURRENT_BINARY_DIR}/example-with-samples.wav" "${CMAKE_CURRENT_SOURCE_DIR}/examples/complex.notes"
            --samples "${CMAKE_CURRENT_SOURCE_DIR}/assets/samples" --data-dir "${CMAKE_CURRENT_BINARY_DIR}/demo-samples-state")
        set_tests_properties(backend audio failure samples persistence catalog storage_errors paths PROPERTIES TIMEOUT 180)
        pkg_check_modules(PULSE_SIMPLE QUIET IMPORTED_TARGET libpulse-simple)
        find_program(PULSEAUDIO_SERVER pulseaudio)
        if(PULSE_SIMPLE_FOUND AND PULSEAUDIO_SERVER)
            add_executable(test_live tests/test_live.c)
            target_link_libraries(test_live PRIVATE music_backend PkgConfig::PULSE_SIMPLE)
            target_compile_options(test_live PRIVATE -Wall -Wextra -Wpedantic)
            if(MUSIC_WARNINGS_AS_ERRORS)
                target_compile_options(test_live PRIVATE -Werror)
            endif()
            add_test(NAME live COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_live.sh"
                $<TARGET_FILE:test_live> "${MUSIC_SOUNDFONT}" "${CMAKE_CURRENT_SOURCE_DIR}/assets/samples")
            set_tests_properties(live PROPERTIES TIMEOUT 45)
        endif()
    else()
        message(WARNING "SoundFont missing: backend/audio integration tests will not be registered")
    endif()
endif()


pkg_check_modules(FUSE3 REQUIRED IMPORTED_TARGET fuse3)

add_executable(musicfs
        src/main.c
        src/fs/inode/inode.c
        src/fs/operations.c
)

target_compile_definitions(musicfs PRIVATE FUSE_USE_VERSION=31)

target_link_libraries(musicfs PRIVATE
        music_backend
        PkgConfig::FUSE3
)
