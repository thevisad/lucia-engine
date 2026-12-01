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

if(VCPKG_TARGET_IS_WINDOWS)
    set(BAZEL_PLATFORM "windows-x86_64.exe")
    set(BAZEL_SHA512 08f5ec76579b7a6f168df12f7f11ec7c2da3abf7cd2cc0e0e4f06d0e1f1f5736950b2595aed245b80b1e087f10fbfb4399e78d3a481051a2cb0788bc5796ad1e)
    set(LIBRARY "mediapipe_vision.dll")
    set(PLATFORM_OPTIONS --compiler=clang-cl)
elseif(VCPKG_TARGET_IS_OSX)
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
set(BAZEL_COMMAND "${CURRENT_BUILDTREES_DIR}/bazel${VCPKG_HOST_EXECUTABLE_SUFFIX}")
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

if(VCPKG_TARGET_IS_WINDOWS)
    # Bazel's paths below its root are long: a short root.
    set(BAZEL_ROOT "${BUILDTREES_DIR}/mp")

    # Google builds it with Clang on Windows; Microsoft's compiler does not take all of its C++. A portable one, for this build.
    set(LLVM_VERSION "22.1.8")
    set(LLVM_COMMIT "ca7933e47d3a3451d81e72ac174dcb5aa28b59d1")
    vcpkg_download_distfile(LLVM_ARCHIVE
        URLS "https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/clang%2Bllvm-${LLVM_VERSION}-x86_64-pc-windows-msvc.tar.xz"
        FILENAME "clang-llvm-${LLVM_VERSION}-x86_64-pc-windows-msvc.tar.xz"
        SHA512 821d83cb6011b3dc6d3aec7b8d699bfc88ab81b99733a93ee4c0180191f78504f4248dd88b774ffd976df0a9a36dd39140f17542d3f9b61ddc843f8c568ed65d
    )
    set(LLVM_PATH "${CURRENT_BUILDTREES_DIR}/llvm")
    file(MAKE_DIRECTORY "${LLVM_PATH}")
    vcpkg_execute_required_process(
        COMMAND ${CMAKE_COMMAND} -E tar xf "${LLVM_ARCHIVE}"
        WORKING_DIRECTORY "${LLVM_PATH}"
        LOGNAME "llvm-${TARGET_TRIPLET}"
    )
    file(GLOB LLVM_PATH LIST_DIRECTORIES true "${LLVM_PATH}/clang*")

    # OpenCV's basic modules as one static library, with MediaPipe's own rule for an OpenCV that is there already.
    vcpkg_from_github(
        OUT_SOURCE_PATH OPENCV_SOURCE
        REPO opencv/opencv
        REF 4.10.0
        SHA512 b4f7248f89f1cd146dbbae7860a17131cd29bd3cb81db1e678abfcfbf2d8fa4a7633bfd0edbf50afae7b838c8700e8c0d0bb05828139d5cb5662df6bbf3eb92c
    )
    vcpkg_find_acquire_program(NINJA)
    set(OPENCV_PATH "${CURRENT_BUILDTREES_DIR}/opencv")
    vcpkg_execute_required_process(
        COMMAND ${CMAKE_COMMAND} -S "${OPENCV_SOURCE}" -B "${CURRENT_BUILDTREES_DIR}/opencv-build" -G Ninja
            "-DCMAKE_MAKE_PROGRAM=${NINJA}" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=${OPENCV_PATH}"
            -DBUILD_SHARED_LIBS=OFF -DBUILD_opencv_world=ON -DBUILD_WITH_STATIC_CRT=OFF
            -DBUILD_LIST=core,imgproc,calib3d,features2d,flann,imgcodecs,highgui,video,videoio
            -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF
            -DBUILD_opencv_python3=OFF -DBUILD_ZLIB=ON
            -DWITH_IPP=OFF -DWITH_FFMPEG=OFF -DWITH_MSMF=OFF -DWITH_DSHOW=OFF -DWITH_GSTREAMER=OFF -DWITH_OPENCL=OFF
            -DWITH_DIRECTX=OFF -DWITH_WIN32UI=OFF -DWITH_JPEG=OFF -DWITH_PNG=OFF -DWITH_TIFF=OFF -DWITH_WEBP=OFF
            -DWITH_OPENEXR=OFF -DWITH_JASPER=OFF -DWITH_OPENJPEG=OFF -DWITH_PROTOBUF=OFF -DWITH_QUIRC=OFF -DWITH_ITT=OFF
            -DWITH_LAPACK=OFF -DWITH_EIGEN=OFF
        WORKING_DIRECTORY "${CURRENT_BUILDTREES_DIR}"
        LOGNAME "opencv-configure-${TARGET_TRIPLET}"
    )
    vcpkg_execute_required_process(
        COMMAND ${CMAKE_COMMAND} --build "${CURRENT_BUILDTREES_DIR}/opencv-build" --target install --parallel ${VCPKG_CONCURRENCY}
        WORKING_DIRECTORY "${CURRENT_BUILDTREES_DIR}"
        LOGNAME "opencv-build-${TARGET_TRIPLET}"
    )
    file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/opencv_windows.BUILD" "${SOURCE_PATH}/third_party/opencv_windows.BUILD")
    vcpkg_replace_string("${SOURCE_PATH}/WORKSPACE" [[path = "C:\\opencv\\build"]] "path = \"${OPENCV_PATH}\"")

    # What Bazel's rules look for: the compilers, a shell with the usual tools, a Python.
    vcpkg_acquire_msys(MSYS_ROOT PACKAGES bash coreutils unzip patch grep sed perl)
    vcpkg_find_acquire_program(PYTHON3)
    get_filename_component(PYTHON3_PATH "${PYTHON3}" DIRECTORY)
    set(ENV{BAZEL_VC} "$ENV{VCINSTALLDIR}")
    set(ENV{BAZEL_LLVM} "${LLVM_PATH}")
    set(ENV{BAZEL_SH} "${MSYS_ROOT}/usr/bin/bash.exe")
    set(ENV{HERMETIC_PYTHON_VERSION} "3.12")
    vcpkg_add_to_path(PREPEND "${PYTHON3_PATH}")
    vcpkg_add_to_path("${MSYS_ROOT}/usr/bin")
    set(PLATFORM_OPTIONS --compiler=clang-cl "--repo_env=BAZEL_LLVM=${LLVM_PATH}" "--repo_env=HERMETIC_PYTHON_VERSION=3.12"
        "--action_env=PYTHON_BIN_PATH=${PYTHON3}")

    # Bazel takes the compiler's commit for its version, and so a folder for the compiler's own headers that is not there:
    # its rules are made first, and told.
    vcpkg_execute_required_process(
        COMMAND "${BAZEL_COMMAND}" "--output_user_root=${BAZEL_ROOT}" build --nobuild -c opt ${PLATFORM_OPTIONS}
            --define=MEDIAPIPE_DISABLE_GPU=1 --define=BUILD_FOR_3P=1 //mediapipe/tasks/c/engine_vision:${LIBRARY}
        WORKING_DIRECTORY "${SOURCE_PATH}"
        LOGNAME "bazel-rules-${TARGET_TRIPLET}"
    )
    file(GLOB RULES "${BAZEL_ROOT}/*/external/local_config_cc/BUILD")
    string(REGEX MATCH "^[0-9]+" LLVM_MAJOR "${LLVM_VERSION}")
    vcpkg_replace_string("${RULES}" "${LLVM_COMMIT})" "${LLVM_MAJOR}")
endif()

set(OPENCV_OPTIONS "")
if(NOT VCPKG_TARGET_IS_WINDOWS)
    set(OPENCV_OPTIONS --define=OPENCV=source)
endif()
vcpkg_execute_required_process(
    COMMAND "${BAZEL_COMMAND}" "--output_user_root=${BAZEL_ROOT}" build
        -c opt --strip=always --copt=-DNDEBUG ${PLATFORM_OPTIONS}
        --define=MEDIAPIPE_DISABLE_GPU=1 ${OPENCV_OPTIONS} --define=BUILD_FOR_3P=1
        "--jobs=${VCPKG_CONCURRENCY}"
        //mediapipe/tasks/c/engine_vision:${LIBRARY}
    WORKING_DIRECTORY "${SOURCE_PATH}"
    LOGNAME "bazel-${TARGET_TRIPLET}"
)
# Loaded by name and staged beside a program, so on Windows too it has no import library and is not among the libraries
# vcpkg checks.
file(INSTALL "${SOURCE_PATH}/bazel-bin/mediapipe/tasks/c/engine_vision/${LIBRARY}"
     DESTINATION "${CURRENT_PACKAGES_DIR}/share/mediapipe-vision/libraries" FOLLOW_SYMLINK_CHAIN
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
file(GLOB MEDIAPIPE_VISION_LIBRARY "${CMAKE_CURRENT_LIST_DIR}/libraries/*")
if(NOT TARGET mediapipe::vision-headers)
    add_library(mediapipe::vision-headers INTERFACE IMPORTED)
    target_include_directories(mediapipe::vision-headers INTERFACE "${_mediapipe_vision_root}/include")
endif()
unset(_mediapipe_vision_root)
]])

# Bazel's tree is several gigabytes, with read-only folders.
if(VCPKG_TARGET_IS_WINDOWS)
    execute_process(COMMAND attrib -R "${BAZEL_ROOT}/*" /S /D)
    file(REMOVE_RECURSE "${CURRENT_BUILDTREES_DIR}/llvm" "${CURRENT_BUILDTREES_DIR}/opencv" "${CURRENT_BUILDTREES_DIR}/opencv-build")
else()
    execute_process(COMMAND chmod -R u+w "${BAZEL_ROOT}")
endif()
file(REMOVE_RECURSE "${BAZEL_ROOT}")
file(REMOVE "${BAZEL_COMMAND}")

# One library, built with optimizations, for every configuration.
set(VCPKG_POLICY_MISMATCHED_NUMBER_OF_BINARIES enabled)
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
