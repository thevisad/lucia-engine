# whisper.cpp, on the ggml of the llama-cpp-upstream port (the last release made for its ggml), so a recognizer runs where
# a language model does: on the GPU through Vulkan, or on the processor. The library alone: no examples, tools or server.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ggml-org/whisper.cpp
    REF v1.8.4
    SHA512 3b41035f9aaad31f0360b2d54d01c9c238628dec7b24a2a012afa6c5f82be998e002c8d3a98d6d4187198ac1fba6dea894b2e9307e2aa07cd5f28d8da17b27be
    HEAD_REF master
)
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DWHISPER_USE_SYSTEM_GGML=ON
        -DWHISPER_BUILD_TESTS=OFF
        -DWHISPER_BUILD_EXAMPLES=OFF
        -DWHISPER_BUILD_SERVER=OFF
        -DWHISPER_CURL=OFF
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME whisper CONFIG_PATH lib/cmake/whisper DO_NOT_DELETE_PARENT_CONFIG_PATH)
vcpkg_fixup_pkgconfig()
# The config checks that a bin directory exists, which a Linux or macOS install never has.
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/share/whisper/whisper-config.cmake"
    [[set_and_check(WHISPER_BIN_DIR     "${PACKAGE_PREFIX_DIR}/bin")]]
    [[set(WHISPER_BIN_DIR     "${PACKAGE_PREFIX_DIR}/bin")]]
    IGNORE_UNCHANGED)
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/bin" "${CURRENT_PACKAGES_DIR}/debug/bin")
endif()
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
