cmake_minimum_required(VERSION 3.22)

project(Fantom0Editor VERSION 0.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FANTOM0_BUILD_PLUGIN "Build the JUCE VST3 and Standalone targets" ON)
option(FANTOM0_BUILD_TESTS "Build protocol unit tests" ON)

add_library(fantom0_protocol STATIC
    Source/Core/RolandFantomProtocol.cpp
    Source/Core/RolandFantomProtocol.h
    Source/Core/FantomAddresses.h
    Source/Core/FantomParameterTable.h
    Source/Core/FantomSceneBlocks.h
    Source/Core/FantomToneCatalog.cpp
    Source/Core/FantomToneCatalog.h)

target_include_directories(fantom0_protocol PUBLIC Source)
target_compile_features(fantom0_protocol PUBLIC cxx_std_20)

# The VST3 target links this static library into a shared object. MSVC does not
# care, but ELF platforms need position-independent code to do that.
set_target_properties(fantom0_protocol PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    target_compile_options(fantom0_protocol PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fantom0_protocol PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(FANTOM0_BUILD_TESTS)
    enable_testing()

    add_executable(fantom0_protocol_tests Tests/ProtocolTests.cpp)
    target_link_libraries(fantom0_protocol_tests PRIVATE fantom0_protocol)
    target_compile_features(fantom0_protocol_tests PRIVATE cxx_std_20)

    if(MSVC)
        target_compile_options(fantom0_protocol_tests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(fantom0_protocol_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_test(NAME fantom0_protocol_tests COMMAND fantom0_protocol_tests)
endif()

if(FANTOM0_BUILD_PLUGIN)
    include(FetchContent)

    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.13
        GIT_SHALLOW TRUE)

    FetchContent_MakeAvailable(JUCE)

    juce_add_plugin(Fantom0Editor
        VERSION ${PROJECT_VERSION}
        BUILD_VERSION ${PROJECT_VERSION}
        COMPANY_NAME "maarthome"
        COMPANY_WEBSITE "https://github.com/maarthome/fa-series-editor"
        COMPANY_COPYRIGHT "Copyright (c) 2026 vvintt and contributors"
        BUNDLE_ID "io.github.maarthome.fantom0editor"
        PLUGIN_MANUFACTURER_CODE VbCd
        PLUGIN_CODE Fz08
        FORMATS VST3 Standalone
        PRODUCT_NAME "FANTOM-0 Editor"
        DESCRIPTION "Unofficial hardware editor and 16-zone MIDI bridge for Roland FANTOM-06/07/08"
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument)

    target_sources(Fantom0Editor PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginProcessor.h
        Source/PluginEditor.cpp
        Source/PluginEditor.h
        Source/ParameterPage.cpp
        Source/EnvelopePage.cpp
        Source/LfoPage.cpp
        Source/LfoPage.h
        Source/EnvelopePage.h
        Source/EngineNotice.h
        Source/ZoneGridPage.cpp
        Source/ZoneGridPage.h
        Source/ParameterPage.h
        Source/Midi/FantomMidiTransport.cpp
        Source/Midi/FantomMidiTransport.h)

    target_include_directories(Fantom0Editor PRIVATE Source)

    target_compile_definitions(Fantom0Editor PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    if(MSVC)
        # FantomMidiTransport deliberately cache-line aligns its SPSC queues; the
        # resulting tail padding is intentional and not an ABI issue here.
        target_compile_options(Fantom0Editor PRIVATE /utf-8 /wd4324)
    endif()

    target_link_libraries(Fantom0Editor PRIVATE
        fantom0_protocol
        juce::juce_audio_utils
        juce::juce_audio_devices
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

    juce_add_console_app(Fantom0Probe PRODUCT_NAME "FANTOM-0 Probe")
    target_sources(Fantom0Probe PRIVATE
        Tools/Fantom0Probe.cpp
        Source/Midi/FantomMidiTransport.cpp
        Source/Midi/FantomMidiTransport.h)
    target_include_directories(Fantom0Probe PRIVATE Source)
    # Match the plug-in target: the probe needs no HTTP client, and requiring
    # libcurl would otherwise break non-Windows builds of this tool.
    target_compile_definitions(Fantom0Probe PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0)
    target_link_libraries(Fantom0Probe PRIVATE
        fantom0_protocol
        juce::juce_audio_devices
        juce::juce_events
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    if(MSVC)
        target_compile_options(Fantom0Probe PRIVATE /utf-8 /wd4324)
    endif()
endif()
