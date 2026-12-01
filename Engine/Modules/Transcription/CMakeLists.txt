cmake_minimum_required(VERSION 3.20)
project(Transcription LANGUAGES CXX)

# Speech to text on the player's own computer, for the engine and its scripts (whisper.cpp):
# docs/scripting/transcription.mdx.
file(GLOB_RECURSE TRANSCRIPTION_PUBLIC_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/Include/Transcription/*.h)

# whisper.cpp comes from the whisper-cpp-upstream vcpkg port, on desktop platforms. Where it is not available the script
# API is built over a stand-in that opens no recognizer and says why.
find_package(whisper CONFIG QUIET)
if(whisper_FOUND)
    set(TRANSCRIPTION_SOURCES Source/Recognizer.cpp Source/TranscriptionScriptApi.cpp)
else()
    message(STATUS "Transcription: no whisper.cpp for this platform; the Transcription script API opens no recognizer")
    set(TRANSCRIPTION_SOURCES Source/TranscriptionUnavailable.cpp)
endif()

add_library(Transcription OBJECT ${TRANSCRIPTION_PUBLIC_HEADERS} ${TRANSCRIPTION_SOURCES})

set_target_properties(Transcription PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    FOLDER "Transcription"
)
target_compile_features(Transcription PUBLIC cxx_std_20)

target_include_directories(Transcription
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
    PRIVATE
        Source
)

target_link_libraries(Transcription PUBLIC Logger Types)

if(whisper_FOUND)
    find_package(nlohmann_json CONFIG REQUIRED)
    target_link_libraries(Transcription PRIVATE whisper nlohmann_json::nlohmann_json)
endif()
