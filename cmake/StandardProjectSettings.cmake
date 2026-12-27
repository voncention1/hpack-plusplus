# Set a default build type if none was specified
if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  message(
    STATUS
    "Setting build type to 'Debug' as none was specified.")
  set(
    CMAKE_BUILD_TYPE Debug
    CACHE STRING "Choose the type of build." FORCE)

  # Set possible build type values for cmake-gui and ccmake
  set_property(
    CACHE CMAKE_BUILD_TYPE
    PROPERTY STRINGS "Debug" "Release")
endif ()

# Use cache for faster rebuilds
if(WIN32)
  find_program(SCCACHE sccache) # sccache is stable on Windows compared to ccache.
  if (SCCACHE)
    message(STATUS "Using sccache")
    set(CMAKE_CXX_COMPILER_LAUNCHER ${SCCACHE})
  else ()
    message(STATUS "Sccache not found")
  endif ()
else()
  find_program(CCACHE ccache)
  if (CCACHE)
    message(STATUS "Using ccache")
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE})
  else ()
    message(STATUS "Ccache not found, trying sccache...")
  endif ()
  find_program(SCCACHE sccache)
  if (SCCACHE)
    message(STATUS "Using sccache")
    set(CMAKE_CXX_COMPILER_LAUNCHER ${SCCACHE})
  else ()
    message(STATUS "Sccache not found")
  endif ()
endif()

# Debug option that also enables asserts and profiling
option(DEBUG "Enable debug statements" OFF)
if (DEBUG OR CMAKE_BUILD_TYPE STREQUAL "Debug")
  add_compile_definitions(
    APP_DEBUG APP_ENABLE_ASSERTS APP_PROFILE)
endif ()