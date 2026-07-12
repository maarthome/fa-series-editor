cmake_minimum_required(VERSION 3.22)

project(FA07Editor VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FA07_BUILD_PLUGIN "Build the JUCE VST3 and Standalone targets" ON)
option(FA07_BUILD_TESTS "Build protocol unit tests" ON)

add_library(fa07_protocol STATIC
    Source/Core/RolandFaProtocol.cpp
    Source/Core/RolandFaProtocol.h
    Source/Core/FaAddresses.h
    Source/Core/FaToneCatalog.cpp
    Source/Core/FaToneCatalog.h)

target_include_directories(fa07_protocol PUBLIC Source)
target_compile_features(fa07_protocol PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(fa07_protocol PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fa07_protocol PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(FA07_BUILD_TESTS)
    enable_testing()

    add_executable(fa07_protocol_tests Tests/ProtocolTests.cpp)
    target_link_libraries(fa07_protocol_tests PRIVATE fa07_protocol)
    target_compile_features(fa07_protocol_tests PRIVATE cxx_std_20)

    if(MSVC)
        target_compile_options(fa07_protocol_tests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(fa07_protocol_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_test(NAME fa07_protocol_tests COMMAND fa07_protocol_tests)
endif()

if(FA07_BUILD_PLUGIN)
    include(FetchContent)

    FetchContent_Declare(
        JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.13
        GIT_SHALLOW TRUE)

    FetchContent_MakeAvailable(JUCE)

    juce_add_plugin(FA07Editor
        VERSION ${PROJECT_VERSION}
        BUILD_VERSION ${PROJECT_VERSION}
        COMPANY_NAME "vvintt"
        COMPANY_WEBSITE "https://github.com/vvintt/fa-series-editor"
        COMPANY_COPYRIGHT "Copyright (c) 2026 vvintt"
        BUNDLE_ID "io.github.vvintt.faserieseditor"
        PLUGIN_MANUFACTURER_CODE VbCd
        PLUGIN_CODE Fa07
        FORMATS VST3 Standalone
        PRODUCT_NAME "FA Editor"
        DESCRIPTION "Unofficial hardware editor and 16-part MIDI bridge for Roland FA-06/07/08"
        IS_SYNTH TRUE
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT TRUE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS TRUE
        COPY_PLUGIN_AFTER_BUILD FALSE
        VST3_CATEGORIES Instrument)

    target_sources(FA07Editor PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginProcessor.h
        Source/PluginEditor.cpp
        Source/PluginEditor.h
        Source/Midi/FaMidiTransport.cpp
        Source/Midi/FaMidiTransport.h)

    target_include_directories(FA07Editor PRIVATE Source)

    target_compile_definitions(FA07Editor PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0)

    if(MSVC)
        # FaMidiTransport deliberately cache-line aligns its SPSC queues; the
        # resulting tail padding is intentional and not an ABI issue here.
        target_compile_options(FA07Editor PRIVATE /utf-8 /wd4324)
    endif()

    target_link_libraries(FA07Editor PRIVATE
        fa07_protocol
        juce::juce_audio_utils
        juce::juce_audio_devices
        juce::juce_gui_extra
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

    juce_add_console_app(FA07Probe PRODUCT_NAME "FA Series Probe")
    target_sources(FA07Probe PRIVATE
        Tools/FA07Probe.cpp
        Source/Midi/FaMidiTransport.cpp
        Source/Midi/FaMidiTransport.h)
    target_include_directories(FA07Probe PRIVATE Source)
    target_link_libraries(FA07Probe PRIVATE
        fa07_protocol
        juce::juce_audio_devices
        juce::juce_events
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
    if(MSVC)
        target_compile_options(FA07Probe PRIVATE /utf-8 /wd4324)
    endif()
endif()
