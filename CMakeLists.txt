cmake_minimum_required(VERSION 3.22)
project(PercussionMIDIMatrix VERSION 1.2.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()
add_executable(FilterCoreTests Tests/FilterCoreTests.cpp)
add_test(NAME FilterCoreTests COMMAND FilterCoreTests)
add_executable(MatrixCoreTests Tests/MatrixCoreTests.cpp)
add_test(NAME MatrixCoreTests COMMAND MatrixCoreTests)
add_executable(EditorSelectionTests Tests/EditorSelectionTests.cpp)
add_test(NAME EditorSelectionTests COMMAND EditorSelectionTests)
if(NOT APPLE)
    return()
endif()

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.9
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(PercussionMIDIMatrix
    COMPANY_NAME "Percussion Matrix"
    BUNDLE_ID "org.percussionmatrix.midimatrix"
    PLUGIN_MANUFACTURER_CODE PmMx
    PLUGIN_CODE Pm01
    PRODUCT_NAME "Percussion MIDI Matrix"
    FORMATS AU
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(PercussionMIDIMatrix PRIVATE Source/Plugin.cpp Source/MatrixCore.h)
target_compile_definitions(PercussionMIDIMatrix PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(PercussionMIDIMatrix PRIVATE
    juce::juce_audio_processors
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# Exercise the actual processor/editor state path on the macOS runner.
add_executable(PresetStateTests Tests/PresetStateTests.cpp)
target_link_libraries(PresetStateTests PRIVATE PercussionMIDIMatrix juce::juce_audio_processors)
add_test(NAME PresetStateTests COMMAND PresetStateTests)
