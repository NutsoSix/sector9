cmake_minimum_required(VERSION 3.22)
project(SECTOR9 VERSION 0.3.0)      # the one version number: plugin info in hosts, PREFS > ABOUT, the footer

set(CMAKE_CXX_STANDARD 20)
# The C/C++ runtime is linked in (/MT), for JUCE and everything else built here: the plugin and the app need
# no Visual C++ Redistributable. tools/package.ps1 checks that no packed binary imports it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

# CLAP: JUCE 8 has no CLAP target of its own; clap-juce-extensions wraps the JUCE plugin.
FetchContent_Declare(clap_juce_extensions
    GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
    GIT_TAG 1a1f724153f7fe9960804b045d8d708f3eb29ac3      # main as of 2026-12-06
    GIT_SUBMODULES_RECURSE TRUE)
FetchContent_MakeAvailable(clap_juce_extensions)

set(SECTOR9_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND SECTOR9_FORMATS AU)
endif()

juce_add_plugin(Sector9
    COMPANY_NAME "Sector9"
    PRODUCT_NAME "SECTOR-9"
    PLUGIN_MANUFACTURER_CODE S9ld
    PLUGIN_CODE S9sm
    FORMATS ${SECTOR9_FORMATS}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    ICON_BIG Resources/icon.png              # drawn by Sector9Tests --icon (Tests/EngineTests.cpp)
    VST3_CATEGORIES Instrument Sampler)

juce_add_binary_data(Sector9Data SOURCES
    Resources/fonts/ChakraPetch-Bold.ttf
    Resources/fonts/ChakraPetch-SemiBold.ttf
    Resources/fonts/VT323-Regular.ttf)

# BuildInfo.h (version, git commit, local changes), written at every build: see cmake/BuildInfo.cmake.
set(SECTOR9_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_target(Sector9BuildInfo
    COMMAND ${CMAKE_COMMAND} -DOUT=${SECTOR9_GENERATED}/BuildInfo.h -DREPO=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DVERSION=${PROJECT_VERSION} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildInfo.cmake
    BYPRODUCTS ${SECTOR9_GENERATED}/BuildInfo.h
    COMMENT "SECTOR-9 build stamp")
add_dependencies(Sector9 Sector9BuildInfo)
target_include_directories(Sector9 PRIVATE ${SECTOR9_GENERATED})

target_sources(Sector9 PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/Machines.cpp
    Source/Chop.cpp
    Source/Stretch.cpp
    Source/Disk/DiskImage.cpp)

# JUCE_ASIO: ASIO drivers in the standalone's audio settings (plugins use the host's audio). The ASIO SDK
# headers come with JUCE 8.0.11+ under GPLv3 (Steinberg's dual licence): a build given to others must follow
# GPLv3, or use the SDK under a proprietary licence from Steinberg instead. Chosen by the owner, 2026-12-08.
target_compile_definitions(Sector9 PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_ASIO=1)

target_link_libraries(Sector9
    PRIVATE juce::juce_audio_utils juce::juce_dsp Sector9Data
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

clap_juce_extensions_plugin(TARGET Sector9
    CLAP_ID "com.sector9.sampler"
    CLAP_FEATURES instrument sampler stereo)

# Engine tests: run the processor offline and measure its output (build/Release/Sector9Tests.exe).
juce_add_console_app(Sector9Tests PRODUCT_NAME "Sector9Tests")
target_sources(Sector9Tests PRIVATE Tests/EngineTests.cpp Tests/TestHelpers.cpp
    Tests/AudioTests.cpp Tests/ToolTests.cpp Tests/ProgramTests.cpp Tests/ModMidiTests.cpp Tests/SessionTests.cpp Tests/InterfaceTests.cpp
    Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/Machines.cpp Source/Chop.cpp Source/Stretch.cpp Source/Disk/DiskImage.cpp)
target_compile_definitions(Sector9Tests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1    # tests wait for background mounting with runDispatchLoopUntil
    JUCE_ASIO=1)                    # as the standalone: the device types it offers are checked
# The test program keeps many engines alive in one main(); an 8 MB stack leaves room for JUCE's FFT scratch.
if(MSVC)
    target_link_options(Sector9Tests PRIVATE /STACK:8388608)
endif()
add_dependencies(Sector9Tests Sector9BuildInfo)
target_include_directories(Sector9Tests PRIVATE ${SECTOR9_GENERATED})
target_link_libraries(Sector9Tests PRIVATE juce::juce_audio_utils juce::juce_dsp Sector9Data
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Host test: loads the built SECTOR-9.vst3 as a DAW does and checks sound, state, editor, automation,
# bypass and unloading (Tests/HostTest.cpp). Build the plugin first; it doesn't build it.
juce_add_console_app(Sector9HostTest PRODUCT_NAME "Sector9HostTest")
target_sources(Sector9HostTest PRIVATE Tests/HostTest.cpp)
target_compile_definitions(Sector9HostTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1
    JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(Sector9HostTest PRIVATE juce::juce_audio_processors juce::juce_gui_basics
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Disk reader tests against the Python readers (fixtures from tools/make_fixtures.py).
juce_add_console_app(Sector9DiskTests PRODUCT_NAME "Sector9DiskTests")
target_sources(Sector9DiskTests PRIVATE Tests/DiskTests.cpp Source/Disk/DiskImage.cpp)
target_compile_definitions(Sector9DiskTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(Sector9DiskTests PRIVATE juce::juce_audio_basics juce::juce_core
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Fuzzer for the disk readers. Build the Debug config: checked iterators catch out-of-range reads.
juce_add_console_app(Sector9Fuzz PRODUCT_NAME "Sector9Fuzz")
target_sources(Sector9Fuzz PRIVATE Tests/Fuzz.cpp Source/Disk/DiskImage.cpp)
target_compile_definitions(Sector9Fuzz PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(Sector9Fuzz PRIVATE juce::juce_audio_basics juce::juce_core
    juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
# -DSECTOR9_ASAN=ON: build the fuzzer (Release config) with AddressSanitizer, so raw-pointer reads
# outside the image are caught too, not only checked-iterator ones.
option(SECTOR9_ASAN "Build Sector9Fuzz with AddressSanitizer" OFF)
if(SECTOR9_ASAN AND MSVC)
    target_compile_options(Sector9Fuzz PRIVATE /fsanitize=address /Zi)
    target_link_options(Sector9Fuzz PRIVATE /INCREMENTAL:NO /DEBUG)
endif()
