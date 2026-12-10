# QPDF's private codec build must use the archives selected by the owning SDK.
# A cross toolchain can force PKG_CONFIG_EXECUTABLE after command-line cache
# entries are read; override it after project(qpdf) so FindPkgConfig cannot
# substitute unrelated host or target-system JPEG/zlib headers and libraries.
# CMake itself supplies a portable command that deliberately fails its probe.
set(PKG_CONFIG_EXECUTABLE "${CMAKE_COMMAND}" CACHE FILEPATH "Disabled for pinned PDF codecs" FORCE)
set(PKG_CONFIG_ARGN "-E;false" CACHE STRING "Disabled for pinned PDF codecs" FORCE)
foreach(_module IN ITEMS pc_zlib pc_libjpeg)
  unset(${_module}_FOUND CACHE)
  unset(__pkg_config_checked_${_module} CACHE)
endforeach()
