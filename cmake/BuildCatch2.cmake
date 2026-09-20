if (TARGET Catch2::Catch2WithMain)
  return()
endif()

set(CATCH2_ARCHIVE "${CMAKE_SOURCE_DIR}/3rd/Catch2-3.13.0.tar.gz")

if (NOT EXISTS "${CATCH2_ARCHIVE}")
  message(FATAL_ERROR "Catch2 archive not found: ${CATCH2_ARCHIVE}")
endif()

set(CATCH_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CATCH_BUILD_EXTRA_TESTS OFF CACHE BOOL "" FORCE)
set(CATCH_BUILD_STATIC_LIBRARY OFF CACHE BOOL "" FORCE)
set(CATCH_ENABLE_COVERAGE OFF CACHE BOOL "" FORCE)
set(CATCH_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CATCH_INSTALL_EXTRAS ON CACHE BOOL "" FORCE)
set(CATCH_INSTALL_HELPERS ON CACHE BOOL "" FORCE)

FetchContent_Declare(
  catch2
  URL "${CATCH2_ARCHIVE}"
)

FetchContent_MakeAvailable(catch2)
include("${catch2_SOURCE_DIR}/extras/Catch.cmake")

function(mxs_add_catch2_test name)
  set(options)
  set(one_value_args)
  set(multi_value_args SOURCES LIBS INCLUDES LABELS)
  cmake_parse_arguments(MXS "${options}" "${one_value_args}" "${multi_value_args}" ${ARGN})

  if (NOT MXS_SOURCES)
    message(FATAL_ERROR "mxs_add_catch2_test(${name}) requires SOURCES")
  endif()

  add_executable(${name} ${MXS_SOURCES})
  target_link_libraries(${name} PRIVATE Catch2::Catch2WithMain ${MXS_LIBS})
  set_target_properties(${name} PROPERTIES
    BUILD_RPATH
      "${CMAKE_BINARY_DIR}/server/modules/protocol/HTTP;${CMAKE_BINARY_DIR}/server/modules/protocol/Postgres;${CMAKE_BINARY_DIR}/server/modules/routing/mem0"
  )

  if (MXS_INCLUDES)
    target_include_directories(${name} PRIVATE ${MXS_INCLUDES})
  endif()

  catch_discover_tests(${name}
    TEST_PREFIX "${name}/"
    PROPERTIES LABELS "mem0;${MXS_LABELS}")
endfunction()
