cmake_minimum_required(VERSION 3.20)
project(Vision LANGUAGES CXX)

# What a camera shows, for the engine and its scripts (MediaPipe): docs/scripting/vision.mdx.
file(GLOB_RECURSE VISION_PUBLIC_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/Include/Vision/*.h)

# MediaPipe's vision library comes from the mediapipe-vision-upstream vcpkg port. Where it is not available the script API
# is built over a stand-in that opens no watcher and says why.
find_package(mediapipe-vision CONFIG QUIET)
if(mediapipe-vision_FOUND)
    set(VISION_SOURCES
        Source/CameraCapture.h
        Source/MediaPipe.cpp
        Source/MediaPipe.h
        Source/SightTask.cpp
        Source/SightTask.h
        Source/VisionScriptApi.cpp
        Source/Watcher.cpp
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND VISION_SOURCES Source/CameraCaptureLinux.cpp)
    elseif(WIN32)
        list(APPEND VISION_SOURCES Source/CameraCaptureWindows.cpp)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        list(APPEND VISION_SOURCES Source/CameraCaptureMac.mm)
        set_source_files_properties(Source/CameraCaptureMac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    else()
        list(APPEND VISION_SOURCES Source/CameraCaptureUnavailable.cpp)
    endif()
else()
    message(STATUS "Vision: no MediaPipe for this platform; the Vision script API opens no watcher")
    set(VISION_SOURCES Source/VisionUnavailable.cpp)
endif()

add_library(Vision OBJECT ${VISION_PUBLIC_HEADERS} ${VISION_SOURCES})

set_target_properties(Vision PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    FOLDER "Vision"
)
target_compile_features(Vision PUBLIC cxx_std_20)

target_include_directories(Vision
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
    PRIVATE
        Source
)

target_link_libraries(Vision PUBLIC Logger Types Mathematics Image)

if(mediapipe-vision_FOUND)
    find_package(nlohmann_json CONFIG REQUIRED)
    # The headers only: the library is loaded when a watcher first looks for something.
    target_link_libraries(Vision PRIVATE mediapipe::vision-headers nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})
endif()

if(mediapipe-vision_FOUND AND WIN32)
    target_link_libraries(Vision PRIVATE mf mfplat mfreadwrite mfuuid ole32)
elseif(mediapipe-vision_FOUND AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set_target_properties(Vision PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    target_link_libraries(Vision PRIVATE "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework Foundation")
endif()
