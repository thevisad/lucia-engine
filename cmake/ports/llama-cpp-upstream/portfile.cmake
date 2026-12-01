# llama.cpp pinned at build b8189: the commit the owner's PSDA fork and sovra build on, so a model that loads there
# loads here. libllama and ggml's CPU backend are built (shared or static as the triplet links), and on Linux and Windows
# ggml's Vulkan backend too, so a model can run on the GPU (any vendor's); of the tools libmtmd alone (pictures for a model
# that sees); no server, tests, CURL or OpenMP.
# x86-64 builds target AVX2/FMA/F16C (GGML_NATIVE off, so the library does not depend on the build machine's CPU).
# The Vulkan backend compiles its shaders while it builds, with the glslc of the shaderc port (a host tool), against the
# vulkan port's headers and loader. Other platforms keep ggml's own defaults, as before.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ggml-org/llama.cpp
    REF 4d828bd1ab52773ba9570cc008cf209eb4a8b2f5
    SHA512 c482e4967a830d327d6c2d8200325419aa026f29d08aa94c3cc087d5e7243ae944b2c24d589751549a7ea25f0e276b63b9aa962944a29ea42d35734ca76834a8
    HEAD_REF master
)

# libmtmd is a library of its own, built here without the rest of the tools, which need the common library.
vcpkg_replace_string("${SOURCE_PATH}/CMakeLists.txt" "add_subdirectory(src)\n" "add_subdirectory(src)\nadd_subdirectory(tools/mtmd)\n")
file(READ "${SOURCE_PATH}/tools/mtmd/CMakeLists.txt" MTMD_LISTS)
string(FIND "${MTMD_LISTS}" "add_executable(llama-llava-cli" MTMD_PROGRAMS)
if(MTMD_PROGRAMS EQUAL -1)
    message(FATAL_ERROR "tools/mtmd/CMakeLists.txt is not the one this port was made for")
endif()
string(SUBSTRING "${MTMD_LISTS}" 0 ${MTMD_PROGRAMS} MTMD_LISTS)
file(WRITE "${SOURCE_PATH}/tools/mtmd/CMakeLists.txt" "${MTMD_LISTS}")
# Its own copy of stb_image stays its own where libmtmd is a static library: the engine's Image module has one too.
vcpkg_replace_string("${SOURCE_PATH}/tools/mtmd/mtmd-helper.cpp" "#define STB_IMAGE_IMPLEMENTATION" "#define STB_IMAGE_STATIC\n#define STB_IMAGE_IMPLEMENTATION")

set(GPU_OPTIONS "")
if(VCPKG_TARGET_IS_LINUX OR VCPKG_TARGET_IS_WINDOWS)
    list(APPEND GPU_OPTIONS
        -DGGML_VULKAN=ON
        "-DVulkan_GLSLC_EXECUTABLE=${CURRENT_HOST_INSTALLED_DIR}/tools/shaderc/glslc${VCPKG_HOST_EXECUTABLE_SUFFIX}")
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        ${GPU_OPTIONS}
        -DLLAMA_BUILD_COMMON=OFF
        -DLLAMA_BUILD_TESTS=OFF
        -DLLAMA_BUILD_TOOLS=OFF
        -DLLAMA_BUILD_EXAMPLES=OFF
        -DLLAMA_BUILD_SERVER=OFF
        -DLLAMA_CURL=OFF
        -DLLAMA_OPENSSL=OFF
        -DGGML_NATIVE=OFF
        -DGGML_OPENMP=OFF
        -DGGML_BACKEND_DL=OFF
        -DGGML_CCACHE=OFF
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME llama CONFIG_PATH lib/cmake/llama DO_NOT_DELETE_PARENT_CONFIG_PATH)
vcpkg_cmake_config_fixup(PACKAGE_NAME ggml CONFIG_PATH lib/cmake/ggml)
vcpkg_fixup_pkgconfig()

# llama-config.cmake checks that a bin directory exists, which a Linux or macOS install never has (its shared
# libraries are in lib); the directory is not used for anything else.
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/llama/llama-config.cmake"
    [[set_and_check(LLAMA_BIN_DIR     "${PACKAGE_PREFIX_DIR}/bin")]]
    [[set(LLAMA_BIN_DIR     "${PACKAGE_PREFIX_DIR}/bin")]])

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/bin" "${CURRENT_PACKAGES_DIR}/debug/bin")
endif()
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
