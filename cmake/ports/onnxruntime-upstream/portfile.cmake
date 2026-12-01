# ONNX Runtime and its WebGPU provider, as their makers publish them (MIT), from their Python packages: the library that
# runs models on the processor, and the plugin that runs them on any vendor's GPU (Vulkan on Linux, Direct3D 12 on Windows,
# Metal on macOS).
#
# These versions on purpose: later builds (the runtime's from 1.29, the plugin's from 0.3) report their use to their maker
# over the network, and these hold no network code (no socket functions among their imports). Check that before moving.
#
# The engine loads the libraries at run time (Engine/Modules/Speech) and compiles against the C header it carries
# (ThirdParty/OnnxRuntime).
set(VCPKG_BUILD_TYPE release)

set(PACKAGES "https://files.pythonhosted.org/packages")
if(VCPKG_TARGET_IS_WINDOWS)
    set(PLATFORM "windows-x64")
    set(RUNTIME_URL "${PACKAGES}/3e/3b/986ca67c274932ba9ac5332fb10de56f643dfd433c74e33f8ae8f847cf24/onnxruntime-1.28.0-cp312-cp312-win_amd64.whl")
    set(RUNTIME_SHA512 cf17d8747692c18b9165d615251adf33a4732cda1bd3433a42f8bbacfef6d2249a09dc98395731a955432f90e8fce106e87530df0d1fe54d74357ed4fa93d2aa)
    set(WEBGPU_URL "${PACKAGES}/91/7b/f3b4f44aa2cd1de598bae93ea0bc6232150b0d2f0c758a53c881ca618d07/onnxruntime_ep_webgpu-0.2.1-py3-none-win_amd64.whl")
    set(WEBGPU_SHA512 3b48b180c158531b7b8f1334bb1cf6e7785984a5bd87d35b9a271c5a9489fc0e786738f2037f0dbabf09ee29eb2cba27b1051a07cd999633f4693593ca6a00ce)
elseif(VCPKG_TARGET_IS_OSX)
    set(PLATFORM "macos-arm64")
    set(RUNTIME_URL "${PACKAGES}/98/f8/dcbe7700dca82fa540035abd3c868fe5ad0f86af00b9a3db7c2e27d15c7d/onnxruntime-1.28.0-cp312-cp312-macosx_14_0_arm64.whl")
    set(RUNTIME_SHA512 51482165e3f1108864461e86d56ef33b99fbbafc1a6fe4f1f69abaabffc36a76e533c30d64cf44d051d38d5a5644b4a9604dca11e8099f85e469b6a38c4d610c)
    set(WEBGPU_URL "${PACKAGES}/f2/b4/39a4acdadbad0e7a57af006b2e7c12e365f8163679f3337f21bfc2aecb61/onnxruntime_ep_webgpu-0.2.1-py3-none-macosx_14_0_universal2.whl")
    set(WEBGPU_SHA512 5b6f7a41268859789353290cf19bf6bbf3434ae9bc0c395620de50ba6b116572f5101e344831b66cc5539376d235f37b95569b9122ab3d717a04b474a3c69b17)
else()
    set(PLATFORM "linux-x64")
    set(RUNTIME_URL "${PACKAGES}/95/df/5486ab03e9be288d5268867054c8b04bebcf95bfd12e801c05cc67703dab/onnxruntime-1.28.0-cp312-cp312-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl")
    set(RUNTIME_SHA512 1e6da75fd7c8a06d80370755791a66f607a0b96246461680998434381bdb9aa13f02799be257171f7bc45edc1be87b7338a7e3163ae90eb4abe460418f51beba)
    set(WEBGPU_URL "${PACKAGES}/f4/c4/f7de789c43f8a25468c0e5d4a69c28cfb3c29c84c2556c1e6e7dd4c4cee4/onnxruntime_ep_webgpu-0.2.1-py3-none-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl")
    set(WEBGPU_SHA512 ec05b7f04caa57b5f49d93982b3a9b7b45c5eaf9c5c00dd435ee6b548cd7141e0d8e0ea7cea5f0ffb43736a2c423a8750600d482e0c1ac034454a16c572727fc)
endif()

vcpkg_download_distfile(RUNTIME
    URLS "${RUNTIME_URL}"
    FILENAME "onnxruntime-1.28.0-${PLATFORM}.whl.zip"
    SHA512 ${RUNTIME_SHA512}
)
vcpkg_download_distfile(WEBGPU
    URLS "${WEBGPU_URL}"
    FILENAME "onnxruntime-ep-webgpu-0.2.1-${PLATFORM}.whl.zip"
    SHA512 ${WEBGPU_SHA512}
)
vcpkg_extract_source_archive(RUNTIME_PATH ARCHIVE "${RUNTIME}" NO_REMOVE_ONE_LEVEL BASE_DIRECTORY runtime)
vcpkg_extract_source_archive(WEBGPU_PATH ARCHIVE "${WEBGPU}" NO_REMOVE_ONE_LEVEL BASE_DIRECTORY webgpu)

# The libraries are only staged beside a program and loaded by name, so they are not among the libraries vcpkg links or checks.
if(VCPKG_TARGET_IS_WINDOWS)
    file(INSTALL "${RUNTIME_PATH}/onnxruntime/capi/onnxruntime.dll" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries")
    # The WebGPU provider draws on Direct3D 12, through Microsoft's shader compiler.
    file(INSTALL "${WEBGPU_PATH}/onnxruntime_ep_webgpu/" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries" FILES_MATCHING PATTERN "*.dll")
    set(LIBRARIES onnxruntime.dll onnxruntime_providers_webgpu.dll dxcompiler.dll dxil.dll)
elseif(VCPKG_TARGET_IS_OSX)
    file(INSTALL "${RUNTIME_PATH}/onnxruntime/capi/libonnxruntime.1.28.0.dylib" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries" RENAME "libonnxruntime.1.dylib")
    file(INSTALL "${WEBGPU_PATH}/onnxruntime_ep_webgpu/libonnxruntime_providers_webgpu.dylib" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries")
    set(LIBRARIES libonnxruntime.1.dylib libonnxruntime_providers_webgpu.dylib)
else()
    file(INSTALL "${RUNTIME_PATH}/onnxruntime/capi/libonnxruntime.so.1.28.0" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries" RENAME "libonnxruntime.so.1")
    file(INSTALL "${WEBGPU_PATH}/onnxruntime_ep_webgpu/libonnxruntime_providers_webgpu.so" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}/libraries")
    set(LIBRARIES libonnxruntime.so.1 libonnxruntime_providers_webgpu.so)
endif()

list(TRANSFORM LIBRARIES PREPEND "\${CMAKE_CURRENT_LIST_DIR}/libraries/")
list(JOIN LIBRARIES "\" \"" LIBRARIES)
file(WRITE "${CURRENT_PACKAGES_DIR}/share/${PORT}/${PORT}-config.cmake" "set(ONNXRUNTIME_LIBRARIES \"${LIBRARIES}\")\n")

set(VCPKG_POLICY_EMPTY_INCLUDE_FOLDER enabled)
set(VCPKG_POLICY_SKIP_COPYRIGHT_CHECK disabled)
vcpkg_install_copyright(FILE_LIST "${RUNTIME_PATH}/onnxruntime/LICENSE" "${RUNTIME_PATH}/onnxruntime/ThirdPartyNotices.txt")
