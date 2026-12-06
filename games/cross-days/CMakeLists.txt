cmake_minimum_required(VERSION 3.16)

# Cross Days isolated CMake configuration (A4-M1 + A4-M2 + A4-M3).
# Supports both:
#  1) Standalone isolated builds (no edits to root CMakeLists.txt / KotonohaGames.cmake):
#     pass -DKOTONOHA_BUILD_DIR=<isolated-kotonoha-build-dir>
#  2) Integrated add_subdirectory() builds once globally registered in a later milestone.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(CrossDaysIsolated VERSION 0.3.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    include(CTest)

    set(KOTONOHA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH
        "Kotonoha repository root")
    set(KOTONOHA_BUILD_DIR "" CACHE PATH
        "Isolated Kotonoha root build directory containing KotonohaEngine")
    option(KOTONOHA_ENABLE_PCM_DIAGNOSTICS
        "Enable opt-in DEV-only pre-mix PCM diagnostics in Cross Days" OFF)
    if(NOT KOTONOHA_BUILD_DIR)
        message(FATAL_ERROR
            "Standalone CrossDays build requires -DKOTONOHA_BUILD_DIR=<path>")
    endif()

    find_package(ZLIB REQUIRED)
    find_package(SDL3 CONFIG REQUIRED)
    find_package(SDL3_ttf CONFIG REQUIRED)
    find_package(json-c CONFIG REQUIRED)
    find_package(imgui CONFIG REQUIRED)

    # Resolve KotonohaEngine library produced by the isolated baseline build.
    find_library(KOTONOHA_ENGINE_LIB
        NAMES kotonoha KotonohaEngine libkotonoha
        PATHS
            "${KOTONOHA_BUILD_DIR}/outputs/Release"
            "${KOTONOHA_BUILD_DIR}/outputs/lib/Release"
            "${KOTONOHA_BUILD_DIR}/lib/Release"
            "${KOTONOHA_BUILD_DIR}/outputs"
            "${KOTONOHA_BUILD_DIR}/lib"
        NO_DEFAULT_PATH
        REQUIRED
    )

    add_library(KotonohaEngine INTERFACE)
    target_include_directories(KotonohaEngine INTERFACE
        "${KOTONOHA_ROOT}/lib/include"
        "${KOTONOHA_BUILD_DIR}/generated"
        "${KOTONOHA_BUILD_DIR}/generated/include"
    )
    target_link_libraries(KotonohaEngine INTERFACE
        "${KOTONOHA_ENGINE_LIB}"
        SDL3::SDL3
    )
    # Match the linked engine's public feature definitions exactly. Engine.hpp
    # contains feature-dependent members; a mismatched definition is an ABI bug.
    if(NOT EXISTS "${KOTONOHA_BUILD_DIR}/CMakeCache.txt")
        message(FATAL_ERROR "Kotonoha build cache is required for ABI-safe linking")
    endif()
    load_cache("${KOTONOHA_BUILD_DIR}" READ_WITH_PREFIX _ENGINE_
        KOTONOHA_DISTRIBUTION_BUILD KOTONOHA_ENABLE_PLAYER_DUBBING
        KOTONOHA_ENABLE_MCP KOTONOHA_ENABLE_UPSCALER KOTONOHA_ENABLE_PCM_DIAGNOSTICS)
    foreach(_flag KOTONOHA_ENABLE_MCP KOTONOHA_ENABLE_UPSCALER)
        if(NOT DEFINED _ENGINE_${_flag})
            message(FATAL_ERROR "Missing engine feature ${_flag} in linked build cache")
        endif()
        target_compile_definitions(KotonohaEngine INTERFACE
            ${_flag}=$<BOOL:${_ENGINE_${_flag}}>)
    endforeach()
    if(_ENGINE_KOTONOHA_DISTRIBUTION_BUILD)
        target_compile_definitions(KotonohaEngine INTERFACE KOTONOHA_DISTRIBUTION_BUILD=1)
        if(_ENGINE_KOTONOHA_ENABLE_PLAYER_DUBBING)
            target_compile_definitions(KotonohaEngine INTERFACE KOTONOHA_PLAYER_DUBBING=1)
        endif()
    elseif(_ENGINE_KOTONOHA_ENABLE_PCM_DIAGNOSTICS)
        target_compile_definitions(KotonohaEngine INTERFACE KOTONOHA_ENABLE_PCM_DIAGNOSTICS=1)
    endif()
    if(KOTONOHA_ENABLE_PCM_DIAGNOSTICS AND NOT _ENGINE_KOTONOHA_ENABLE_PCM_DIAGNOSTICS)
        message(FATAL_ERROR "Requested PCM diagnostics missing in linked engine")
    endif()

    set(_CROSS_DAYS_STANDALONE ON)
else()
    find_package(ZLIB REQUIRED)
    set(_CROSS_DAYS_STANDALONE OFF)
endif()

add_library(CrossDaysProvider STATIC
    src/StkPidxIndex.cpp
    src/StkPidxRawAssetStream.cpp
    src/StkPidxArchive.cpp
    src/CrossDaysGpkCatalog.cpp
    src/CrossDaysGpkStore.cpp
    src/CrossDaysEnglishPatchLayer.cpp
    src/CrossDaysAssetProvider.cpp
)

target_compile_features(CrossDaysProvider PUBLIC cxx_std_17)
set_target_properties(CrossDaysProvider PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(CrossDaysProvider PUBLIC
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
)
target_include_directories(CrossDaysProvider PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(CrossDaysProvider PUBLIC
    KotonohaEngine
    ZLIB::ZLIB
)

add_library(CrossDaysM2 STATIC
    src/CrossDaysOrsParser.cpp
    src/CrossDaysSpeakerRegistry.cpp
    src/CrossDaysLocalization.cpp
    src/CrossDaysSubtitleController.cpp
    src/CrossDaysCmap.cpp
)

target_compile_features(CrossDaysM2 PUBLIC cxx_std_17)
set_target_properties(CrossDaysM2 PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(CrossDaysM2 PUBLIC
    CrossDaysProvider
    KotonohaEngine
)

add_library(CrossDaysM3A STATIC
    src/CrossDaysAbcMouth.cpp
    src/CrossDaysScenePlayer.cpp
)

target_compile_features(CrossDaysM3A PUBLIC cxx_std_17)
set_target_properties(CrossDaysM3A PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(CrossDaysM3A PUBLIC
    CrossDaysM2
    KotonohaEngine
)

add_library(CrossDaysM3B STATIC
    src/CrossDaysUiCatalog.cpp
    src/CrossDaysEnglishUiPrototype.cpp
)

target_compile_features(CrossDaysM3B PUBLIC cxx_std_17)
set_target_properties(CrossDaysM3B PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(CrossDaysM3B PUBLIC
    CrossDaysM3A
    KotonohaEngine
    SDL3_ttf::SDL3_ttf
)

add_library(CrossDaysM4B STATIC
    src/CrossDaysKtrfProfile.cpp
    src/CrossDaysStateStore.cpp
    src/CrossDaysBackRules.cpp
    src/CrossDaysKtrfSession.cpp
    src/CrossDaysGameplayBridge.cpp
)

target_compile_features(CrossDaysM4B PUBLIC cxx_std_17)
set_target_properties(CrossDaysM4B PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(CrossDaysM4B PUBLIC
    CrossDaysM3A
    KotonohaEngine
)

add_library(CrossDaysM4C STATIC
    src/CrossDaysPersistenceCodec.cpp
    src/CrossDaysPersistence.cpp
    src/CrossDaysUiModels.cpp
)

target_compile_features(CrossDaysM4C PUBLIC cxx_std_17)
set_target_properties(CrossDaysM4C PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(CrossDaysM4C PUBLIC
    CrossDaysM4B
    CrossDaysM3B
    KotonohaEngine
    ZLIB::ZLIB
)

add_executable(CrossDaysDifferentialCheck
    tools/CrossDaysDifferentialCheck.cpp
)
target_link_libraries(CrossDaysDifferentialCheck PRIVATE CrossDaysProvider)

add_executable(CrossDaysM2RetailCheck
    tools/CrossDaysM2RetailCheck.cpp
)
target_link_libraries(CrossDaysM2RetailCheck PRIVATE CrossDaysM2)

add_executable(CrossDaysScenePrototype
    tools/CrossDaysScenePrototype.cpp
)
target_link_libraries(CrossDaysScenePrototype PRIVATE CrossDaysM3B)

if(BUILD_TESTING)
    add_executable(CrossDaysProviderTests
        tests/CrossDaysProviderTests.cpp
    )
    target_link_libraries(CrossDaysProviderTests PRIVATE CrossDaysProvider)

    add_test(NAME CrossDays.ProviderSynthetic COMMAND CrossDaysProviderTests)
    set_tests_properties(CrossDays.ProviderSynthetic PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM2Tests
        tests/CrossDaysM2Tests.cpp
    )
    target_link_libraries(CrossDaysM2Tests PRIVATE CrossDaysM2)
    target_compile_definitions(CrossDaysM2Tests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M2Synthetic COMMAND CrossDaysM2Tests)
    set_tests_properties(CrossDays.M2Synthetic PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM3ATests
        tests/CrossDaysM3ATests.cpp
    )
    target_link_libraries(CrossDaysM3ATests PRIVATE CrossDaysM3A)
    target_compile_definitions(CrossDaysM3ATests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M3ASynthetic COMMAND CrossDaysM3ATests)
    set_tests_properties(CrossDays.M3ASynthetic PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM3BTests
        tests/CrossDaysM3BTests.cpp
    )
    target_link_libraries(CrossDaysM3BTests PRIVATE CrossDaysM3B)
    target_compile_definitions(CrossDaysM3BTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M3BSynthetic COMMAND CrossDaysM3BTests)
    set_tests_properties(CrossDays.M3BSynthetic PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM4BTests
        tests/CrossDaysM4BTests.cpp
    )
    target_link_libraries(CrossDaysM4BTests PRIVATE CrossDaysM4B)
    target_compile_definitions(CrossDaysM4BTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M4BKtrfTests COMMAND CrossDaysM4BTests)
    set_tests_properties(CrossDays.M4BKtrfTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM4CTests
        tests/CrossDaysM4CTests.cpp
    )
    target_link_libraries(CrossDaysM4CTests PRIVATE CrossDaysM4C)
    target_compile_definitions(CrossDaysM4CTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M4CPersistenceTests COMMAND CrossDaysM4CTests)
    set_tests_properties(CrossDays.M4CPersistenceTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM5ATests
        tests/CrossDaysM5ATests.cpp
    )
    target_link_libraries(CrossDaysM5ATests PRIVATE CrossDaysM4C json-c::json-c)
    target_compile_definitions(CrossDaysM5ATests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M5AKtrfExhaustiveTests COMMAND CrossDaysM5ATests)
    set_tests_properties(CrossDays.M5AKtrfExhaustiveTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_library(CrossDaysM5App STATIC
        src/CrossDaysUiSurfaceResolver.cpp
        src/CrossDaysUiRenderPlans.cpp
        src/CrossDaysGameRuntime.cpp
        src/CrossDaysDebugContent.cpp
        src/CrossDaysDebugRouting.cpp
    )
    target_compile_features(CrossDaysM5App PUBLIC cxx_std_17)
    set_target_properties(CrossDaysM5App PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(CrossDaysM5App PUBLIC
        CrossDaysM4C
        KotonohaEngine
        SDL3_ttf::SDL3_ttf
    )
    target_compile_definitions(CrossDaysM5App PUBLIC
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_library(CrossDaysLauncherLib STATIC
        src/CrossDaysLauncher.cpp
    )
    target_compile_features(CrossDaysLauncherLib PUBLIC cxx_std_17)
    set_target_properties(CrossDaysLauncherLib PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(CrossDaysLauncherLib PUBLIC
        CrossDaysM5App
        imgui::imgui
    )

    add_executable(CrossDays
        src/main.cpp
    )
    target_link_libraries(CrossDays PRIVATE CrossDaysLauncherLib)

    add_executable(CrossDaysLauncherTests
        tests/CrossDaysLauncherTests.cpp
    )
    target_link_libraries(CrossDaysLauncherTests PRIVATE CrossDaysLauncherLib)
    target_compile_definitions(CrossDaysLauncherTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME CrossDays.LauncherAndPortableLayoutTests
        COMMAND CrossDaysLauncherTests)
    set_tests_properties(CrossDays.LauncherAndPortableLayoutTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysM5ETests
        tests/CrossDaysM5ETests.cpp
    )
    target_link_libraries(CrossDaysM5ETests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysM5ETests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.M5EIntegratedE2ETests COMMAND CrossDaysM5ETests)
    set_tests_properties(CrossDays.M5EIntegratedE2ETests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA5AudioTests
        tests/CrossDaysA5AudioTests.cpp
    )
    target_link_libraries(CrossDaysA5AudioTests PRIVATE CrossDaysM4C)
    target_compile_definitions(CrossDaysA5AudioTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A5AudioContinuityTests COMMAND CrossDaysA5AudioTests)
    set_tests_properties(CrossDays.A5AudioContinuityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA5UiTests
        tests/CrossDaysA5UiTests.cpp
    )
    target_link_libraries(CrossDaysA5UiTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA5UiTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A5UiFidelityTests COMMAND CrossDaysA5UiTests)
    set_tests_properties(CrossDays.A5UiFidelityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA5LayeredAndUiAudioTests
        tests/CrossDaysA5LayeredAndUiAudioTests.cpp
    )
    target_link_libraries(CrossDaysA5LayeredAndUiAudioTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA5LayeredAndUiAudioTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A5LayeredAndUiAudioTests
        COMMAND CrossDaysA5LayeredAndUiAudioTests)
    set_tests_properties(CrossDays.A5LayeredAndUiAudioTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA5FullParityTests
        tests/CrossDaysA5FullParityTests.cpp
    )
    target_link_libraries(CrossDaysA5FullParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA5FullParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A5FullParityTests
        COMMAND CrossDaysA5FullParityTests)
    set_tests_properties(CrossDays.A5FullParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6OriginalChoiceParityTests
        tests/CrossDaysA6OriginalChoiceParityTests.cpp
    )
    target_link_libraries(CrossDaysA6OriginalChoiceParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6OriginalChoiceParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6OriginalChoiceParityTests
        COMMAND CrossDaysA6OriginalChoiceParityTests)
    set_tests_properties(CrossDays.A6OriginalChoiceParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R3CoreParityTests
        tests/CrossDaysA6R3CoreParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R3CoreParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R3CoreParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R3CoreParityTests
        COMMAND CrossDaysA6R3CoreParityTests)
    set_tests_properties(CrossDays.A6R3CoreParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R4FilmEngineParityTests
        tests/CrossDaysA6R4FilmEngineParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R4FilmEngineParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R4FilmEngineParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R4FilmEngineParityTests
        COMMAND CrossDaysA6R4FilmEngineParityTests)
    set_tests_properties(CrossDays.A6R4FilmEngineParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R5PersistenceParityTests
        tests/CrossDaysA6R5PersistenceParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R5PersistenceParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R5PersistenceParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R5PersistenceParityTests
        COMMAND CrossDaysA6R5PersistenceParityTests)
    set_tests_properties(CrossDays.A6R5PersistenceParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R6MenuBarMusicParityTests
        tests/CrossDaysA6R6MenuBarMusicParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R6MenuBarMusicParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R6MenuBarMusicParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R6MenuBarMusicParityTests
        COMMAND CrossDaysA6R6MenuBarMusicParityTests)
    set_tests_properties(CrossDays.A6R6MenuBarMusicParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R6SceneContinuityTests
        tests/CrossDaysA6R6SceneContinuityTests.cpp
    )
    target_link_libraries(CrossDaysA6R6SceneContinuityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R6SceneContinuityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R6SceneContinuityTests
        COMMAND CrossDaysA6R6SceneContinuityTests)
    set_tests_properties(CrossDays.A6R6SceneContinuityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R6MouthSystemParityTests
        tests/CrossDaysA6R6MouthSystemParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R6MouthSystemParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R6MouthSystemParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R6MouthSystemParityTests
        COMMAND CrossDaysA6R6MouthSystemParityTests)
    set_tests_properties(CrossDays.A6R6MouthSystemParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R6RouteProcParityTests
        tests/CrossDaysA6R6RouteProcParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R6RouteProcParityTests PRIVATE CrossDaysM4C json-c::json-c)
    target_compile_definitions(CrossDaysA6R6RouteProcParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R6RouteProcParityTests
        COMMAND CrossDaysA6R6RouteProcParityTests)
    set_tests_properties(CrossDays.A6R6RouteProcParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R7SkipSpeedParityTests
        tests/CrossDaysA6R7SkipSpeedParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R7SkipSpeedParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R7SkipSpeedParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R7SkipSpeedParityTests
        COMMAND CrossDaysA6R7SkipSpeedParityTests)
    set_tests_properties(CrossDays.A6R7SkipSpeedParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R23BackArmedSkipDispatchTests
        tests/CrossDaysA6R23BackArmedSkipDispatchTests.cpp
    )
    target_link_libraries(CrossDaysA6R23BackArmedSkipDispatchTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R23BackArmedSkipDispatchTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME CrossDays.A6R23BackArmedSkipDispatchTests
        COMMAND CrossDaysA6R23BackArmedSkipDispatchTests)
    set_tests_properties(CrossDays.A6R23BackArmedSkipDispatchTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R7StartTransitionParityTests
        tests/CrossDaysA6R7StartTransitionParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R7StartTransitionParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R7StartTransitionParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R7StartTransitionParityTests
        COMMAND CrossDaysA6R7StartTransitionParityTests)
    set_tests_properties(CrossDays.A6R7StartTransitionParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R7MenuAnimationParityTests
        tests/CrossDaysA6R7MenuAnimationParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R7MenuAnimationParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R7MenuAnimationParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R7MenuAnimationParityTests
        COMMAND CrossDaysA6R7MenuAnimationParityTests)
    set_tests_properties(CrossDays.A6R7MenuAnimationParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R8ManualSceneTransitionParityTests
        tests/CrossDaysA6R8ManualSceneTransitionParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R8ManualSceneTransitionParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R8ManualSceneTransitionParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R8ManualSceneTransitionParityTests
        COMMAND CrossDaysA6R8ManualSceneTransitionParityTests)
    set_tests_properties(CrossDays.A6R8ManualSceneTransitionParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R8WindowCloseParityTests
        tests/CrossDaysA6R8WindowCloseParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R8WindowCloseParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R8WindowCloseParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R8WindowCloseParityTests
        COMMAND CrossDaysA6R8WindowCloseParityTests)
    set_tests_properties(CrossDays.A6R8WindowCloseParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R9SemanticParityTests
        tests/CrossDaysA6R9SemanticParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R9SemanticParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R9SemanticParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R9SemanticParityTests
        COMMAND CrossDaysA6R9SemanticParityTests)
    set_tests_properties(CrossDays.A6R9SemanticParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R10ArchitectureAndParityTests
        tests/CrossDaysA6R10ArchitectureAndParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R10ArchitectureAndParityTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R10ArchitectureAndParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R10ArchitectureAndParityTests
        COMMAND CrossDaysA6R10ArchitectureAndParityTests)
    set_tests_properties(CrossDays.A6R10ArchitectureAndParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R11DifferentialAndRoute30Tests
        tests/CrossDaysA6R11DifferentialAndRoute30Tests.cpp
    )
    target_link_libraries(CrossDaysA6R11DifferentialAndRoute30Tests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R11DifferentialAndRoute30Tests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R11DifferentialAndRoute30Tests
        COMMAND CrossDaysA6R11DifferentialAndRoute30Tests)
    set_tests_properties(CrossDays.A6R11DifferentialAndRoute30Tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R12DifferentialSubsystemsTests
        tests/CrossDaysA6R12DifferentialSubsystemsTests.cpp
    )
    target_link_libraries(CrossDaysA6R12DifferentialSubsystemsTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R12DifferentialSubsystemsTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R12DifferentialSubsystemsTests
        COMMAND CrossDaysA6R12DifferentialSubsystemsTests)
    set_tests_properties(CrossDays.A6R12DifferentialSubsystemsTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R13DifferentialValidationTests
        tests/CrossDaysA6R13DifferentialValidationTests.cpp
    )
    target_link_libraries(CrossDaysA6R13DifferentialValidationTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R13DifferentialValidationTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R13DifferentialValidationTests
        COMMAND CrossDaysA6R13DifferentialValidationTests)
    set_tests_properties(CrossDays.A6R13DifferentialValidationTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R14FirstWaveDifferentialTests
        tests/CrossDaysA6R14FirstWaveDifferentialTests.cpp
    )
    target_link_libraries(CrossDaysA6R14FirstWaveDifferentialTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R14FirstWaveDifferentialTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R14FirstWaveDifferentialTests
        COMMAND CrossDaysA6R14FirstWaveDifferentialTests)
    set_tests_properties(CrossDays.A6R14FirstWaveDifferentialTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R15DifferentialClosureTests
        tests/CrossDaysA6R15DifferentialClosureTests.cpp
    )
    target_link_libraries(CrossDaysA6R15DifferentialClosureTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R15DifferentialClosureTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R15DifferentialClosureTests
        COMMAND CrossDaysA6R15DifferentialClosureTests)
    set_tests_properties(CrossDays.A6R15DifferentialClosureTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R16SecondWaveClosureTests
        tests/CrossDaysA6R16SecondWaveClosureTests.cpp
    )
    target_link_libraries(CrossDaysA6R16SecondWaveClosureTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R16SecondWaveClosureTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R16SecondWaveClosureTests
        COMMAND CrossDaysA6R16SecondWaveClosureTests)
    set_tests_properties(CrossDays.A6R16SecondWaveClosureTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R17FinalWaveClosureTests
        tests/CrossDaysA6R17FinalWaveClosureTests.cpp
    )
    target_link_libraries(CrossDaysA6R17FinalWaveClosureTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R17FinalWaveClosureTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R17FinalWaveClosureTests
        COMMAND CrossDaysA6R17FinalWaveClosureTests)
    set_tests_properties(CrossDays.A6R17FinalWaveClosureTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R18EquivalenceAndStabilityTests
        tests/CrossDaysA6R18EquivalenceAndStabilityTests.cpp
    )
    target_link_libraries(CrossDaysA6R18EquivalenceAndStabilityTests PRIVATE CrossDaysM5App)
    if(WIN32)
        target_link_libraries(CrossDaysA6R18EquivalenceAndStabilityTests PRIVATE psapi)
    endif()
    target_compile_definitions(CrossDaysA6R18EquivalenceAndStabilityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R18EquivalenceAndStabilityTests
        COMMAND CrossDaysA6R18EquivalenceAndStabilityTests)
    set_tests_properties(CrossDays.A6R18EquivalenceAndStabilityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R19ProlongedStabilityTests
        tests/CrossDaysA6R19ProlongedStabilityTests.cpp
    )
    target_link_libraries(CrossDaysA6R19ProlongedStabilityTests PRIVATE CrossDaysM5App)
    if(WIN32)
        target_link_libraries(CrossDaysA6R19ProlongedStabilityTests PRIVATE psapi)
    endif()
    target_compile_definitions(CrossDaysA6R19ProlongedStabilityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R19ProlongedStabilityTests
        COMMAND CrossDaysA6R19ProlongedStabilityTests)
    set_tests_properties(CrossDays.A6R19ProlongedStabilityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R20SemanticAndVolumeParityTests
        tests/CrossDaysA6R20SemanticAndVolumeParityTests.cpp
    )
    target_link_libraries(CrossDaysA6R20SemanticAndVolumeParityTests PRIVATE CrossDaysM5App)
    if(WIN32)
        target_link_libraries(CrossDaysA6R20SemanticAndVolumeParityTests PRIVATE psapi)
    endif()
    target_compile_definitions(CrossDaysA6R20SemanticAndVolumeParityTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R20SemanticAndVolumeParityTests
        COMMAND CrossDaysA6R20SemanticAndVolumeParityTests)
    set_tests_properties(CrossDays.A6R20SemanticAndVolumeParityTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysA6R21PcmAndSub17Tests
        tests/CrossDaysA6R21PcmAndSub17Tests.cpp
    )
    target_link_libraries(CrossDaysA6R21PcmAndSub17Tests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R21PcmAndSub17Tests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R21PcmAndSub17Tests
        COMMAND CrossDaysA6R21PcmAndSub17Tests)
    set_tests_properties(CrossDays.A6R21PcmAndSub17Tests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )

    add_executable(CrossDaysDebugAppletsTests tests/CrossDaysDebugAppletsTests.cpp)
    target_link_libraries(CrossDaysDebugAppletsTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysDebugAppletsTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME CrossDays.DebugAppletsTests COMMAND CrossDaysDebugAppletsTests)
    set_tests_properties(CrossDays.DebugAppletsTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")

    add_executable(CrossDaysA6R21MenuBarAndIntegrationTests
        tests/CrossDaysA6R21MenuBarAndIntegrationTests.cpp
    )
    target_link_libraries(CrossDaysA6R21MenuBarAndIntegrationTests PRIVATE CrossDaysM5App)
    target_compile_definitions(CrossDaysA6R21MenuBarAndIntegrationTests PRIVATE
        CROSS_DAYS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME CrossDays.A6R21MenuBarAndIntegrationTests
        COMMAND CrossDaysA6R21MenuBarAndIntegrationTests)
    set_tests_properties(CrossDays.A6R21MenuBarAndIntegrationTests PROPERTIES
        ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy"
    )
endif()

if(_CROSS_DAYS_STANDALONE AND WIN32)
    # Locate runtime DLLs from the isolated Kotonoha baseline build so tests run
    # directly without touching global PATH or personal installations.
    if(EXISTS "${KOTONOHA_BUILD_DIR}/bin/Release")
        set(_kotonoha_runtime_dir "${KOTONOHA_BUILD_DIR}/bin/Release")
    elseif(EXISTS "${KOTONOHA_BUILD_DIR}/outputs/Release")
        set(_kotonoha_runtime_dir "${KOTONOHA_BUILD_DIR}/outputs/Release")
    endif()
    if(DEFINED _kotonoha_runtime_dir)
        file(GLOB _kotonoha_runtime_dlls "${_kotonoha_runtime_dir}/*.dll")
        foreach(_target IN ITEMS
            CrossDays
            CrossDaysDifferentialCheck
            CrossDaysM2RetailCheck
            CrossDaysScenePrototype
            CrossDaysProviderTests
            CrossDaysM2Tests
            CrossDaysM3ATests
            CrossDaysM3BTests
            CrossDaysM4BTests
            CrossDaysM4CTests
            CrossDaysM5ATests
            CrossDaysM5ETests
            CrossDaysA5AudioTests
            CrossDaysA5UiTests
            CrossDaysA5LayeredAndUiAudioTests
            CrossDaysA5FullParityTests
            CrossDaysA6OriginalChoiceParityTests
            CrossDaysA6R3CoreParityTests
            CrossDaysA6R4FilmEngineParityTests
            CrossDaysA6R5PersistenceParityTests
            CrossDaysA6R6MenuBarMusicParityTests
            CrossDaysA6R6SceneContinuityTests
            CrossDaysA6R6MouthSystemParityTests
            CrossDaysA6R6RouteProcParityTests
            CrossDaysA6R7SkipSpeedParityTests
            CrossDaysA6R23BackArmedSkipDispatchTests
            CrossDaysA6R7StartTransitionParityTests
            CrossDaysA6R7MenuAnimationParityTests
            CrossDaysA6R8ManualSceneTransitionParityTests
            CrossDaysA6R8WindowCloseParityTests
            CrossDaysA6R9SemanticParityTests
            CrossDaysA6R10ArchitectureAndParityTests
            CrossDaysA6R11DifferentialAndRoute30Tests
            CrossDaysA6R12DifferentialSubsystemsTests
            CrossDaysA6R13DifferentialValidationTests
            CrossDaysA6R14FirstWaveDifferentialTests
            CrossDaysA6R15DifferentialClosureTests
            CrossDaysA6R16SecondWaveClosureTests
            CrossDaysA6R17FinalWaveClosureTests
            CrossDaysA6R18EquivalenceAndStabilityTests
            CrossDaysA6R19ProlongedStabilityTests
            CrossDaysA6R20SemanticAndVolumeParityTests
            CrossDaysA6R21PcmAndSub17Tests
            CrossDaysDebugAppletsTests
            CrossDaysA6R21MenuBarAndIntegrationTests
            CrossDaysLauncherTests
        )
            if(TARGET ${_target})
                foreach(_dll IN LISTS _kotonoha_runtime_dlls)
                    add_custom_command(TARGET ${_target} POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_dll}"
                            "$<TARGET_FILE_DIR:${_target}>"
                    )
                endforeach()
            endif()
        endforeach()
        set(_kotonoha_fonts_dir "")
        if(EXISTS "${KOTONOHA_ROOT}/assets/fonts")
            set(_kotonoha_fonts_dir "${KOTONOHA_ROOT}/assets/fonts")
        elseif(EXISTS "${_kotonoha_runtime_dir}/assets/fonts")
            set(_kotonoha_fonts_dir "${_kotonoha_runtime_dir}/assets/fonts")
        endif()
        if(_kotonoha_fonts_dir)
            foreach(_font_target IN ITEMS
                CrossDays
                CrossDaysM2Tests
                CrossDaysM3ATests
                CrossDaysM3BTests
                CrossDaysM4BTests
                CrossDaysM5ATests
                CrossDaysM5ETests
                CrossDaysA5AudioTests
                CrossDaysA5UiTests
                CrossDaysA5LayeredAndUiAudioTests
                CrossDaysA5FullParityTests
                CrossDaysA6OriginalChoiceParityTests
                CrossDaysA6R3CoreParityTests
                CrossDaysA6R4FilmEngineParityTests
                CrossDaysA6R5PersistenceParityTests
                CrossDaysA6R6MenuBarMusicParityTests
                CrossDaysA6R6SceneContinuityTests
                CrossDaysA6R6MouthSystemParityTests
                CrossDaysA6R6RouteProcParityTests
                CrossDaysA6R7SkipSpeedParityTests
                CrossDaysA6R23BackArmedSkipDispatchTests
                CrossDaysA6R7StartTransitionParityTests
                CrossDaysA6R7MenuAnimationParityTests
                CrossDaysA6R8ManualSceneTransitionParityTests
                CrossDaysA6R8WindowCloseParityTests
                CrossDaysA6R9SemanticParityTests
                CrossDaysA6R10ArchitectureAndParityTests
                CrossDaysA6R11DifferentialAndRoute30Tests
                CrossDaysA6R12DifferentialSubsystemsTests
                CrossDaysA6R13DifferentialValidationTests
                CrossDaysA6R14FirstWaveDifferentialTests
                CrossDaysA6R15DifferentialClosureTests
                CrossDaysA6R16SecondWaveClosureTests
                CrossDaysA6R17FinalWaveClosureTests
                CrossDaysA6R18EquivalenceAndStabilityTests
                CrossDaysA6R19ProlongedStabilityTests
                CrossDaysA6R20SemanticAndVolumeParityTests
                CrossDaysA6R21PcmAndSub17Tests
                CrossDaysDebugAppletsTests
            CrossDaysA6R21MenuBarAndIntegrationTests
                CrossDaysLauncherTests
                CrossDaysScenePrototype
            )
                if(TARGET ${_font_target})
                    add_custom_command(TARGET ${_font_target} POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_directory
                            "${_kotonoha_fonts_dir}"
                            "$<TARGET_FILE_DIR:${_font_target}>/assets/fonts"
                    )
                endif()
            endforeach()
        endif()
    endif()
endif()

# Standalone DEV must carry the same MPV-compatible GLSL assets as the engine.
if(_CROSS_DAYS_STANDALONE AND _ENGINE_KOTONOHA_ENABLE_UPSCALER)
    foreach(_shader_target IN ITEMS CrossDays CrossDaysDebugAppletsTests)
        if(TARGET ${_shader_target})
            foreach(_shader_dir IN ITEMS Anime4K ArtCNN)
                add_custom_command(TARGET ${_shader_target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_directory
                        "${KOTONOHA_ROOT}/assets/${_shader_dir}"
                        "$<TARGET_FILE_DIR:${_shader_target}>/assets/${_shader_dir}"
                )
            endforeach()
        endif()
    endforeach()
endif()

# Display Options uses private derivatives of Cross Days SomCon assets. Stage
# under game-assets/display-options/ in the shared CMake test output dir (so
# unit tests in the same folder do not auto-mount an unexpected overlay/);
# standalone portable builds stage this tree under canonical overlay/.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/display-options")
    foreach(_display_options_target IN ITEMS CrossDays CrossDaysDebugAppletsTests)
        if(TARGET ${_display_options_target})
            add_custom_command(TARGET ${_display_options_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/display-options"
                    "$<TARGET_FILE_DIR:${_display_options_target}>/game-assets/display-options"
            )
        endif()
    endforeach()
endif()

# Stage Cross Days route and subtitle styles beside CrossDays.exe for portable runs.
if(TARGET CrossDays)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/cross-days.ktnroute")
        add_custom_command(TARGET CrossDays POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:CrossDays>/game-assets"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/cross-days.ktnroute"
                "$<TARGET_FILE_DIR:CrossDays>/game-assets/cross-days.ktnroute"
        )
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/styles.ass")
        add_custom_command(TARGET CrossDays POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:CrossDays>/game-assets"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/game-assets/styles.ass"
                "$<TARGET_FILE_DIR:CrossDays>/game-assets/styles.ass"
        )
    endif()
endif()
