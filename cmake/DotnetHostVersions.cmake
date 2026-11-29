# ge_dotnet_versions_newest_first(<list_var>)
#
# Orders a list of .NET version directories (host packs, host/fxr) newest
# first, comparing the version numbers as numbers: 10.0.12 precedes 9.0.20.
# A plain list(SORT) compares text, which puts every 9.x ahead of 10.x.
function(ge_dotnet_versions_newest_first list_var)
  set(_versions ${${list_var}})
  list(SORT _versions COMPARE NATURAL ORDER DESCENDING)
  set(${list_var} ${_versions} PARENT_SCOPE)
endfunction()

# ge_dotnet_install_location(<out_var> <file>)
#
# The global .NET install location a Linux or macOS machine records for the .NET host (the first
# line of <file>, normally /etc/dotnet/install_location), or empty when there is none. Distribution
# packages that install outside the standard root write it: Ubuntu's put .NET in /usr/lib/dotnet.
function(ge_dotnet_install_location out_var file)
  set(_location "")
  if(EXISTS "${file}")
    file(STRINGS "${file}" _lines LIMIT_COUNT 1)
    if(_lines)
      list(GET _lines 0 _location)
      string(STRIP "${_location}" _location)
    endif()
  endif()
  set(${out_var} "${_location}" PARENT_SCOPE)
endfunction()

# ge_dotnet_install_roots(<out_var> <standard_root>)
#
# The .NET install roots to search for the hosting pack, first match wins: DOTNET_ROOT, the
# folder of the dotnet an earlier configure found (DOTNET_EXECUTABLE, cached), the folder of the
# dotnet on PATH (a fresh configure has no cached one yet), the install location the .NET host
# reads (/etc/dotnet/install_location), the per-user install that dotnet-install.sh makes
# (~/.dotnet), then <standard_root>. The cached dotnet and ~/.dotnet keep the result the same when
# a reconfigure runs from a shell without DOTNET_ROOT.
function(ge_dotnet_install_roots out_var standard_root)
  set(_roots "")
  if(NOT "$ENV{DOTNET_ROOT}" STREQUAL "")
    list(APPEND _roots "$ENV{DOTNET_ROOT}")
  endif()
  if(DOTNET_EXECUTABLE AND EXISTS "${DOTNET_EXECUTABLE}")
    get_filename_component(_dotnet "${DOTNET_EXECUTABLE}" REALPATH)
    get_filename_component(_dotnet_dir "${_dotnet}" DIRECTORY)
    list(APPEND _roots "${_dotnet_dir}")
  endif()
  find_program(_ge_dotnet_on_path NAMES dotnet NO_CACHE)
  if(_ge_dotnet_on_path)
    get_filename_component(_dotnet "${_ge_dotnet_on_path}" REALPATH)
    get_filename_component(_dotnet_dir "${_dotnet}" DIRECTORY)
    list(APPEND _roots "${_dotnet_dir}")
  endif()
  ge_dotnet_install_location(_install_location "/etc/dotnet/install_location")
  if(_install_location)
    list(APPEND _roots "${_install_location}")
  endif()
  if(NOT "$ENV{HOME}" STREQUAL "")
    list(APPEND _roots "$ENV{HOME}/.dotnet")
  endif()
  list(APPEND _roots "${standard_root}")
  list(REMOVE_DUPLICATES _roots)
  set(${out_var} ${_roots} PARENT_SCOPE)
endfunction()

# ge_dotnet_linux_host_packs(<out_var> <root> <portable_rid>)
#
# The host pack folders under <root>/packs to search for libnethost.so, in order: Microsoft's pack,
# named by the portable RID (Microsoft.NETCore.App.Host.linux-x64), when present; then the packs a
# distribution that builds .NET from source names by its own RID for the same architecture (Ubuntu's
# dotnet-sdk-10.0 ships only Microsoft.NETCore.App.Host.ubuntu.24.04-x64). musl packs are left out.
# Each pack keeps its natives under runtimes/<the RID in its name>/native.
function(ge_dotnet_linux_host_packs out_var root portable_rid)
  string(REGEX REPLACE "^linux-" "" _arch "${portable_rid}")
  set(_portable "${root}/packs/Microsoft.NETCore.App.Host.${portable_rid}")
  file(GLOB _packs LIST_DIRECTORIES true "${root}/packs/Microsoft.NETCore.App.Host.*-${_arch}")
  list(FILTER _packs EXCLUDE REGEX "musl")
  list(REMOVE_ITEM _packs "${_portable}")
  list(SORT _packs)
  if(IS_DIRECTORY "${_portable}")
    list(PREPEND _packs "${_portable}")
  endif()
  set(${out_var} ${_packs} PARENT_SCOPE)
endfunction()
