cmake_minimum_required(VERSION 3.20)
project(Speech LANGUAGES CXX)

# A voice on the player's own computer, for the engine and its scripts (Kokoro on ONNX Runtime): docs/scripting/speech.mdx.
# A word it listens for (openWakeWord's design on ONNX Runtime): docs/scripting/wake-word.mdx.
file(GLOB_RECURSE SPEECH_PUBLIC_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/Include/Speech/*.h)

# ONNX Runtime comes from the onnxruntime-upstream vcpkg port. Where it is not available the script APIs are built over
# stand-ins that open nothing and say why.
find_package(onnxruntime-upstream CONFIG QUIET)
if(onnxruntime-upstream_FOUND)
    set(SPEECH_SOURCES
        Source/ChineseNumbers.cpp
        Source/ChineseNumbers.h
        Source/ChineseWords.cpp
        Source/ChineseWords.h
        Source/EnglishNumbers.cpp
        Source/EnglishNumbers.h
        Source/EnglishPhonemes.cpp
        Source/EnglishPhonemes.h
        Source/JapaneseNumbers.cpp
        Source/JapaneseNumbers.h
        Source/JapanesePhonemes.cpp
        Source/JapanesePhonemes.h
        Source/JapaneseTokenizer.cpp
        Source/JapaneseTokenizer.h
        Source/KokoroModel.cpp
        Source/KokoroModel.h
        Source/LetterSounds.cpp
        Source/LetterSounds.h
        Source/MandarinPhonemes.cpp
        Source/MandarinPhonemes.h
        Source/OnnxRuntime.cpp
        Source/OnnxRuntime.h
        Source/PartFile.cpp
        Source/PartFile.h
        Source/PhonemeText.cpp
        Source/PhonemeText.h
        Source/SpeechPieces.cpp
        Source/SpeechPieces.h
        Source/SpeechScriptApi.cpp
        Source/Voice.cpp
        Source/WakeWord.cpp
        Source/WakeWordModel.cpp
        Source/WakeWordModel.h
        Source/WakeWordScriptApi.cpp
    )
else()
    message(STATUS "Speech: no ONNX Runtime for this platform; the Speech and WakeWord script APIs open no voice and no wake word")
    set(SPEECH_SOURCES Source/SpeechUnavailable.cpp Source/WakeWordUnavailable.cpp)
endif()

add_library(Speech OBJECT ${SPEECH_PUBLIC_HEADERS} ${SPEECH_SOURCES})

set_target_properties(Speech PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    FOLDER "Speech"
)
target_compile_features(Speech PUBLIC cxx_std_20)

target_include_directories(Speech
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
    PRIVATE
        Source
        # The C interface only: the library is loaded when a voice first opens.
        ${CMAKE_SOURCE_DIR}/ThirdParty/OnnxRuntime/include
)

target_link_libraries(Speech PUBLIC Logger Types)

if(onnxruntime-upstream_FOUND)
    find_package(nlohmann_json CONFIG REQUIRED)
    # ICU's NFKC, which misaki's Japanese reads text in.
    find_package(ICU REQUIRED COMPONENTS uc data)
    target_link_libraries(Speech PRIVATE nlohmann_json::nlohmann_json ICU::uc ICU::data ${CMAKE_DL_LIBS})
endif()
