cmake_minimum_required(VERSION 3.22)
project(DRAWNFX VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static MSVC runtime: no Visual C++ redistributable needed on the target machine.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(DRAWNFX_BUILD_TESTS "Build the DSP and plugin tests" OFF)
set(JUCE_PATH "" CACHE PATH "Optional local JUCE checkout; otherwise it is downloaded")

if(JUCE_PATH)
    add_subdirectory("${JUCE_PATH}" JUCE EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 9.0.7
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

juce_add_plugin(DRAWNFX
    COMPANY_NAME "DRAWNFX"
    PLUGIN_MANUFACTURER_CODE Drwn
    PLUGIN_CODE Dfx1
    FORMATS VST3
    PRODUCT_NAME "DRAWNFX"
    VST3_CATEGORIES Fx
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(DRAWNFX PRIVATE
    src/core/Vocoder.cpp
    src/core/Renderer.cpp
    src/plugin/Processor.cpp
    src/plugin/Editor.cpp
    src/plugin/WaveformView.cpp)

target_compile_definitions(DRAWNFX PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(UNIX AND NOT APPLE) # Linux builds are only used for automated tests
    target_compile_definitions(DRAWNFX PUBLIC JUCE_USE_XRANDR=0 JUCE_USE_XINERAMA=0 JUCE_USE_XCURSOR=0 JUCE_USE_XINPUT=0 JUCE_USE_XRENDER=0)
endif()

target_link_libraries(DRAWNFX
    PRIVATE
        juce::juce_audio_formats
        juce::juce_audio_processors
        juce::juce_gui_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

if(DRAWNFX_BUILD_TESTS)
    enable_testing()
    add_executable(core_tests tests/core_tests.cpp src/core/Vocoder.cpp src/core/Renderer.cpp)
    target_include_directories(core_tests PRIVATE src/core)
    add_test(NAME core COMMAND core_tests)

    add_executable(plugin_tests tests/plugin_tests.cpp)
    target_include_directories(plugin_tests PRIVATE src/plugin
        $<TARGET_PROPERTY:DRAWNFX,INCLUDE_DIRECTORIES>)
    target_compile_definitions(plugin_tests PRIVATE $<TARGET_PROPERTY:DRAWNFX,COMPILE_DEFINITIONS>)
    target_link_libraries(plugin_tests PRIVATE DRAWNFX)
    add_test(NAME plugin COMMAND plugin_tests)
endif()
