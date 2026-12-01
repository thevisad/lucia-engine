# ONNX Runtime and its WebGPU provider, as their makers publish them (MIT), from their Python packages: the library that
# runs models on the processor, and the plugin that runs them on any vendor's GPU (Vulkan on Linux).
#
# These versions on purpose: later builds (the runtime's from 1.29, the plugin's from 0.3) report their use to their maker
# over the network, and these hold no network code (no socket functions among their imports). Check that before moving.
#
# The engine loads the libraries at run time (Engine/Modules/Speech) and compiles against the C header it carries
# (ThirdParty/OnnxRuntime).
set(VCPKG_BUILD_TYPE release)

vcpkg_download_distfile(RUNTIME
    URLS "https://files.pythonhosted.org/packages/95/df/5486ab03e9be288d5268867054c8b04bebcf95bfd12e801c05cc67703dab/onnxruntime-1.28.0-cp312-cp312-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl"
    FILENAME "onnxruntime-1.28.0-linux-x64.whl.zip"
    SHA512 1e6da75fd7c8a06d80370755791a66f607a0b96246461680998434381bdb9aa13f02799be257171f7bc45edc1be87b7338a7e3163ae90eb4abe460418f51beba
)
vcpkg_download_distfile(WEBGPU
    URLS "https://files.pythonhosted.org/packages/f4/c4/f7de789c43f8a25468c0e5d4a69c28cfb3c29c84c2556c1e6e7dd4c4cee4/onnxruntime_ep_webgpu-0.2.1-py3-none-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl"
    FILENAME "onnxruntime-ep-webgpu-0.2.1-linux-x64.whl.zip"
    SHA512 ec05b7f04caa57b5f49d93982b3a9b7b45c5eaf9c5c00dd435ee6b548cd7141e0d8e0ea7cea5f0ffb43736a2c423a8750600d482e0c1ac034454a16c572727fc
)
vcpkg_extract_source_archive(RUNTIME_PATH ARCHIVE "${RUNTIME}" NO_REMOVE_ONE_LEVEL BASE_DIRECTORY runtime)
vcpkg_extract_source_archive(WEBGPU_PATH ARCHIVE "${WEBGPU}" NO_REMOVE_ONE_LEVEL BASE_DIRECTORY webgpu)

file(INSTALL "${RUNTIME_PATH}/onnxruntime/capi/libonnxruntime.so.1.28.0" DESTINATION "${CURRENT_PACKAGES_DIR}/lib" RENAME "libonnxruntime.so.1")
file(INSTALL "${WEBGPU_PATH}/onnxruntime_ep_webgpu/libonnxruntime_providers_webgpu.so" DESTINATION "${CURRENT_PACKAGES_DIR}/lib")

file(WRITE "${CURRENT_PACKAGES_DIR}/share/${PORT}/${PORT}-config.cmake" [[
get_filename_component(_onnxruntime_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(ONNXRUNTIME_LIBRARIES "${_onnxruntime_root}/lib/libonnxruntime.so.1" "${_onnxruntime_root}/lib/libonnxruntime_providers_webgpu.so")
unset(_onnxruntime_root)
]])

set(VCPKG_POLICY_EMPTY_INCLUDE_FOLDER enabled)
set(VCPKG_POLICY_SKIP_COPYRIGHT_CHECK disabled)
vcpkg_install_copyright(FILE_LIST "${RUNTIME_PATH}/onnxruntime/LICENSE" "${RUNTIME_PATH}/onnxruntime/ThirdPartyNotices.txt")
