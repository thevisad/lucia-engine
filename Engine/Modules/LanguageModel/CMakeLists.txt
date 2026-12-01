cmake_minimum_required(VERSION 3.20)
project(LanguageModel LANGUAGES CXX)

# On-device language models (llama.cpp, GGUF) for the engine and its scripts: docs/scripting/language-models.mdx.
file(GLOB_RECURSE LANGUAGE_MODEL_PUBLIC_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/Include/LanguageModel/*.h)

# llama.cpp comes from the llama-cpp-upstream vcpkg port, on desktop platforms. Where it is not available (the web and
# mobile Players for now) the script API is built over a stand-in that opens no model and says why.
find_package(llama CONFIG QUIET)
if(llama_FOUND)
    set(LANGUAGE_MODEL_SOURCES Source/LanguageModel.cpp Source/LanguageModelsScriptApi.cpp)
else()
    message(STATUS "LanguageModel: no llama.cpp for this platform; the LanguageModels script API opens no model")
    set(LANGUAGE_MODEL_SOURCES Source/LanguageModelsUnavailable.cpp)
endif()

add_library(LanguageModel OBJECT ${LANGUAGE_MODEL_PUBLIC_HEADERS} ${LANGUAGE_MODEL_SOURCES})

set_target_properties(LanguageModel PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    FOLDER "LanguageModel"
)
target_compile_features(LanguageModel PUBLIC cxx_std_20)

target_include_directories(LanguageModel
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
    PRIVATE
        Source
)

target_link_libraries(LanguageModel PUBLIC Logger Types)

if(llama_FOUND)
    find_package(nlohmann_json CONFIG REQUIRED)
    # libmtmd: pictures for a model that sees. It comes with the same port, and has no package of its own.
    find_library(MTMD_LIBRARY NAMES mtmd HINTS ${LLAMA_LIB_DIR} REQUIRED)
    target_link_libraries(LanguageModel PRIVATE ${MTMD_LIBRARY} llama nlohmann_json::nlohmann_json)
endif()
