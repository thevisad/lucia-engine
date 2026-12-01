# MediaPipe's vision tasks as one library with their C interface, built from the public source. The prebuilt library in
# MediaPipe's own packages is not used: it reports its use to its maker over the network, which the public source does not
# (mediapipe/tasks/cc/core/logging/factory makes a logger that does nothing), and it needs OpenGL ES. This build is for
# the CPU only, and its OpenCV reads no files, cameras or windows.
#
# The engine loads the library at run time (Engine/Modules/Vision); only its headers are compiled against.
set(MEDIAPIPE_VERSION "0.10.35")
set(BAZEL_VERSION "7.4.1")

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO google-ai-edge/mediapipe
    REF "v${MEDIAPIPE_VERSION}"
    SHA512 84f8ab0c7acae17d661b4028def19b0d323baca4cc4e0bc92cace349fd83acb5a47486079f9f8a3d8ad1d64168fc44689cf935887ccadc00afc87a6fb1dd2c5b
    PATCHES
        opencv-core-only.patch
)

if(VCPKG_TARGET_IS_OSX)
    set(BAZEL_PLATFORM "darwin-arm64")
    set(BAZEL_SHA512 891e16510e0d781c49b2b703febb606bcdcb09c4b3a83a0e096f5842c8b73889229498db625c7b486c1c8559c6196353638c65423477cf523511b640f28e3670)
    set(LIBRARY "libmediapipe_vision.dylib")
    # zlib's copy takes every Mac for one without fdopen, unless it is a macro.
    set(PLATFORM_OPTIONS --cpu=darwin_arm64 "--macos_minimum_os=15.0" --noapple_generate_dsym
        "--per_file_copt=external/zlib/.*@-Dfdopen=fdopen" "--host_per_file_copt=external/zlib/.*@-Dfdopen=fdopen")
else()
    set(BAZEL_PLATFORM "linux-x86_64")
    set(BAZEL_SHA512 294189874c66521a4e6b40dc5cd761fbcbfda5a6a181acc1fcba51e66eacf94a684992d722f36a0a96fa0a6de0d37acee6c070aebc63d868ff24529db8ebb99d)
    set(LIBRARY "libmediapipe_vision.so")
    set(PLATFORM_OPTIONS --linkopt=-s)
endif()
vcpkg_download_distfile(BAZEL
    URLS "https://github.com/bazelbuild/bazel/releases/download/${BAZEL_VERSION}/bazel-${BAZEL_VERSION}-${BAZEL_PLATFORM}"
    FILENAME "bazel-${BAZEL_VERSION}-${BAZEL_PLATFORM}"
    SHA512 ${BAZEL_SHA512}
)
set(BAZEL_COMMAND "${CURRENT_BUILDTREES_DIR}/bazel")
file(COPY_FILE "${BAZEL}" "${BAZEL_COMMAND}")
file(CHMOD "${BAZEL_COMMAND}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

if(VCPKG_TARGET_IS_OSX)
    # macOS has no librt, its zlib is the system's (OpenCV's copy takes every Mac for one without fdopen), and OpenCV's
    # routines for Arm are a library of their own that the rule does not know.
    vcpkg_replace_string("${SOURCE_PATH}/third_party/BUILD" "\"BUILD_ZLIB\": \"ON\"" "\"BUILD_ZLIB\": \"OFF\"")
    vcpkg_replace_string("${SOURCE_PATH}/third_party/BUILD" "        \"-lrt\",\n" "        \"-lz\",\n")
    vcpkg_replace_string("${SOURCE_PATH}/third_party/BUILD" "\"WITH_OPENCL\": \"OFF\"," "\"WITH_OPENCL\": \"OFF\",\n        \"WITH_CAROTENE\": \"OFF\",")
endif()

set(TARGET_DIR "${SOURCE_PATH}/mediapipe/tasks/c/engine_vision")
file(MAKE_DIRECTORY "${TARGET_DIR}")
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/vision.BUILD" "${TARGET_DIR}/BUILD")

set(BAZEL_ROOT "${CURRENT_BUILDTREES_DIR}/bazel-root")
vcpkg_execute_required_process(
    COMMAND "${BAZEL_COMMAND}" "--output_user_root=${BAZEL_ROOT}" build
        -c opt --strip=always --copt=-DNDEBUG ${PLATFORM_OPTIONS}
        --define=MEDIAPIPE_DISABLE_GPU=1 --define=OPENCV=source --define=BUILD_FOR_3P=1
        "--jobs=${VCPKG_CONCURRENCY}"
        //mediapipe/tasks/c/engine_vision:${LIBRARY}
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "bazel-${TARGET_TRIPLET}"
)
file(INSTALL "${SOURCE_PATH}/bazel-bin/mediapipe/tasks/c/engine_vision/${LIBRARY}"
     DESTINATION "${CURRENT_PACKAGES_DIR}/lib" FOLLOW_SYMLINK_CHAIN
     FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
vcpkg_execute_required_process(
    COMMAND "${BAZEL_COMMAND}" "--output_user_root=${BAZEL_ROOT}" shutdown
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "bazel-shutdown-${TARGET_TRIPLET}"
)

foreach(FOLDER IN ITEMS
        components/containers components/processors core vision/core vision/face_landmarker vision/gesture_recognizer
        vision/hand_landmarker vision/object_detector vision/pose_landmarker)
    file(GLOB HEADERS "${SOURCE_PATH}/mediapipe/tasks/c/${FOLDER}/*.h")
    list(FILTER HEADERS EXCLUDE REGEX "_(converter|internal|test_utils)\\.h$")
    file(INSTALL ${HEADERS} DESTINATION "${CURRENT_PACKAGES_DIR}/include/mediapipe/tasks/c/${FOLDER}")
endforeach()

file(WRITE "${CURRENT_PACKAGES_DIR}/share/mediapipe-vision/mediapipe-vision-config.cmake" [[
get_filename_component(_mediapipe_vision_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(GLOB MEDIAPIPE_VISION_LIBRARY "${_mediapipe_vision_root}/lib/libmediapipe_vision.*")
if(NOT TARGET mediapipe::vision-headers)
    add_library(mediapipe::vision-headers INTERFACE IMPORTED)
    target_include_directories(mediapipe::vision-headers INTERFACE "${_mediapipe_vision_root}/include")
endif()
unset(_mediapipe_vision_root)
]])

# Bazel's tree is several gigabytes, with read-only folders.
execute_process(COMMAND chmod -R u+w "${BAZEL_ROOT}")
file(REMOVE_RECURSE "${BAZEL_ROOT}")
file(REMOVE "${BAZEL_COMMAND}")

# One library, built with optimizations, for every configuration.
set(VCPKG_POLICY_MISMATCHED_NUMBER_OF_BINARIES enabled)
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
