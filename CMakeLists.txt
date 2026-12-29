cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET 10.13 CACHE STRING "")
project(BachataGuitarPro VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(BachataGuitarPro
    COMPANY_NAME "chogemanrd" PRODUCT_NAME "BACHATA GUITAR PRO"
    PLUGIN_MANUFACTURER_CODE Chog PLUGIN_CODE Bgpr
    IS_SYNTH TRUE NEEDS_MIDI_INPUT TRUE
    VST3_CATEGORIES Instrument Sampler
    FORMATS VST3 Standalone)
juce_generate_juce_header(BachataGuitarPro)
juce_add_binary_data(UIData SOURCES Resources/ui.png)
target_sources(BachataGuitarPro PRIVATE Source/Plugin.cpp)
target_compile_definitions(BachataGuitarPro PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
if(MSVC)
  target_compile_options(BachataGuitarPro PUBLIC /utf-8)
endif()
target_link_libraries(BachataGuitarPro PRIVATE UIData juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags)
