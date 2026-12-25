cmake_minimum_required(VERSION 3.27)
project(Rittmeister VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF) # Objektdateien bleiben pruefbar (ISA)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # /MT
endif()

# froeblcore ist privat und liegt hier nur als Verweis (Submodul), nie als Kopie.
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/external/froeblcore CACHE PATH "Pfad zu froeblcore")
if(NOT EXISTS ${CORE}/core/ride/VocalRide.h)
    message(FATAL_ERROR "froeblcore fehlt: git submodule update --init (privates Repo, Zugang noetig)")
endif()
include(${CORE}/cmake/FroeblIsa.cmake)
froebl_check_no_arch_flags()
froebl_isa_options(RM_ISA) # nur SSE2 fuer ALLES (Ziel: AMD Phenom II)
add_compile_options(${RM_ISA})

set(FROEBLCORE_WITH_NAM OFF CACHE BOOL "" FORCE)
set(FROEBLCORE_BUILD_TESTS ON CACHE BOOL "" FORCE)
add_subdirectory(${CORE} froeblcore)

include(FetchContent)
FetchContent_Declare(ara_sdk GIT_REPOSITORY https://github.com/Celemony/ARA_SDK.git GIT_TAG releases/2.3.0
    GIT_SUBMODULES "ARA_API" "ARA_Library" SOURCE_SUBDIR nicht-automatisch-einbinden)
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(ara_sdk juce)
juce_set_ara_sdk_path(${ara_sdk_SOURCE_DIR})

add_library(rm_plugin INTERFACE)
target_sources(rm_plugin INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/source/Engine.cpp ${CMAKE_CURRENT_SOURCE_DIR}/source/Model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/source/Plugin.cpp ${CMAKE_CURRENT_SOURCE_DIR}/source/Editor.cpp)
target_include_directories(rm_plugin INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/source)
target_compile_definitions(rm_plugin INTERFACE
    JUCE_USE_WEBP=0 JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0 JUCE_USE_OPUS=0
    JUCE_USE_WINDOWS_MEDIA_FORMAT=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    $<$<PLATFORM_ID:Linux>:JUCE_USE_XRANDR=0> $<$<PLATFORM_ID:Linux>:JUCE_USE_XINERAMA=0>
    $<$<PLATFORM_ID:Linux>:JUCE_USE_XCURSOR=0> $<$<PLATFORM_ID:Linux>:JUCE_USE_XINPUT=0>) # Linux nur zum Pruefen
target_link_libraries(rm_plugin INTERFACE froeblton_core juce::juce_audio_processors juce::juce_audio_formats)

# Codes und ARA-IDs NICHT aendern: daran erkennt Reaper das Plugin und seine Daten in Projekten wieder.
set(RM_ARA_FACTORY "com.froeblton.rittmeister.arafactory.1")
set(RM_ARA_ARCHIVE "com.froeblton.rittmeister.aradocumentarchive.1")
juce_add_plugin(Rittmeister
    PRODUCT_NAME "Rittmeister"
    PLUGIN_NAME "Rittmeister"
    COMPANY_NAME "froeblton"
    BUNDLE_ID "com.froeblton.rittmeister"
    PLUGIN_MANUFACTURER_CODE Frbl
    PLUGIN_CODE Rtmr
    FORMATS VST3
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    IS_ARA_EFFECT TRUE
    ARA_FACTORY_ID "\"${RM_ARA_FACTORY}\""
    ARA_DOCUMENT_ARCHIVE_ID "\"${RM_ARA_ARCHIVE}\""
    VST3_CATEGORIES Fx Dynamics)
target_link_libraries(Rittmeister PRIVATE rm_plugin PUBLIC juce::juce_recommended_config_flags)

# Kleiner ARA-Host: prueft das Plugin von innen (alle Funktionen) und das fertige VST3 von aussen.
juce_add_console_app(rm_check PRODUCT_NAME "rm_check")
target_sources(rm_check PRIVATE tools/check.cpp 
    ${ara_sdk_SOURCE_DIR}/ARA_Library/PlugIn/ARAPlug.cpp ${ara_sdk_SOURCE_DIR}/ARA_Library/Dispatch/ARAPlugInDispatch.cpp
    ${ara_sdk_SOURCE_DIR}/ARA_Library/Utilities/ARAChannelFormat.cpp)
target_compile_definitions(rm_check PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_ARA=1 JucePlugin_Enable_ARA=1
    JucePlugin_Name="Rittmeister" JucePlugin_Manufacturer="froeblton" JucePlugin_ManufacturerWebsite=""
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_ARAFactoryID="${RM_ARA_FACTORY}"
    JucePlugin_ARADocumentArchiveID="${RM_ARA_ARCHIVE}" JucePlugin_ARACompatibleArchiveIDs=""
    JucePlugin_ARAContentTypes=0 JucePlugin_ARATransformationFlags=0)
if(MSVC) # Namen in Fehlermeldungen
    target_compile_options(rm_check PRIVATE /Z7)
    target_link_options(rm_check PRIVATE /DEBUG /OPT:REF)
endif()
target_link_libraries(rm_check PRIVATE rm_plugin juce::juce_recommended_config_flags)
