# Contract test for cmake/DotnetHostVersions.cmake, run by ctest as
#   cmake -DSCRIPT=<version script> -P <this file>
# Covered: installed host pack directories are ordered by version number, so a
# machine with .NET 8, 9 and 10 resolves nethost and hostfxr from 10.x, and two
# patches of one major order by patch number. On Linux, Microsoft's host pack
# (named by the portable RID) is searched first, then a distribution's own pack
# for the same architecture (Ubuntu's dotnet-sdk-10.0 ships only
# Microsoft.NETCore.App.Host.ubuntu.24.04-x64), never a musl or another
# architecture's pack; and the install location the .NET host reads is the first
# line of its file, or empty without one.
if(NOT DEFINED SCRIPT)
    message(FATAL_ERROR "DotnetHostVersionsTest.cmake: SCRIPT is required")
endif()
include("${SCRIPT}")

set(_root "C:/Program Files/dotnet/packs/Microsoft.NETCore.App.Host.win-x64")
set(_versions "${_root}/9.0.20" "${_root}/10.0.2" "${_root}/8.0.23" "${_root}/10.0.12" "${_root}/9.0.12")
ge_dotnet_versions_newest_first(_versions)

set(_expected "${_root}/10.0.12" "${_root}/10.0.2" "${_root}/9.0.20" "${_root}/9.0.12" "${_root}/8.0.23")
if(NOT _versions STREQUAL _expected)
    message(FATAL_ERROR
        "DotnetHostVersionsTest: expected newest-first by version number\n  ${_expected}\n"
        "got\n  ${_versions}")
endif()
# Linux host packs, in a scratch tree beside the test's working directory.
string(RANDOM LENGTH 8 _tag)
set(_tmp "${CMAKE_CURRENT_BINARY_DIR}/dotnet-host-packs-${_tag}")
foreach(_pack ubuntu.24.04-x64 linux-musl-x64 ubuntu.24.04-arm64)
    file(MAKE_DIRECTORY "${_tmp}/packs/Microsoft.NETCore.App.Host.${_pack}")
endforeach()
ge_dotnet_linux_host_packs(_packs "${_tmp}" linux-x64)
set(_expected "${_tmp}/packs/Microsoft.NETCore.App.Host.ubuntu.24.04-x64")
if(NOT _packs STREQUAL _expected)
    file(REMOVE_RECURSE "${_tmp}")
    message(FATAL_ERROR "DotnetHostVersionsTest: a distribution's x64 pack alone\n  ${_expected}\ngot\n  ${_packs}")
endif()
file(MAKE_DIRECTORY "${_tmp}/packs/Microsoft.NETCore.App.Host.linux-x64")
ge_dotnet_linux_host_packs(_packs "${_tmp}" linux-x64)
set(_expected "${_tmp}/packs/Microsoft.NETCore.App.Host.linux-x64" "${_tmp}/packs/Microsoft.NETCore.App.Host.ubuntu.24.04-x64")
if(NOT _packs STREQUAL _expected)
    file(REMOVE_RECURSE "${_tmp}")
    message(FATAL_ERROR "DotnetHostVersionsTest: Microsoft's pack first\n  ${_expected}\ngot\n  ${_packs}")
endif()

file(WRITE "${_tmp}/install_location" "/usr/lib/dotnet\n")
ge_dotnet_install_location(_location "${_tmp}/install_location")
ge_dotnet_install_location(_missing "${_tmp}/no_install_location")
file(REMOVE_RECURSE "${_tmp}")
if(NOT _location STREQUAL "/usr/lib/dotnet" OR NOT _missing STREQUAL "")
    message(FATAL_ERROR "DotnetHostVersionsTest: install location '${_location}', missing '${_missing}'")
endif()
message(STATUS "DotnetHostVersionsTest: passed")
