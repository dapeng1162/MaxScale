set(MEM0_PYTHON_ARCHIVE "${CMAKE_SOURCE_DIR}/3rd/mem0-2.0.1.tar.gz")
set(MEM0_PYTHON_SHA256_FILE "${CMAKE_SOURCE_DIR}/3rd/mem0-2.0.1.tar.gz.sha256")
set(MEM0_PYTHON_PATCH "${CMAKE_SOURCE_DIR}/3rd/mem0-2.0.1-maxscale.patch")
set(MEM0_PYTHON_SOURCE_DIR "${CMAKE_BINARY_DIR}/mem0-python/mem0-2.0.1")
set(MEM0_PYTHON_STAMP "${CMAKE_BINARY_DIR}/mem0-python/mem0-2.0.1.stamp")
file(MAKE_DIRECTORY "${MEM0_PYTHON_SOURCE_DIR}")

if (NOT EXISTS "${MEM0_PYTHON_ARCHIVE}")
  message(FATAL_ERROR "mem0 Python archive not found: ${MEM0_PYTHON_ARCHIVE}")
endif()

if (NOT EXISTS "${MEM0_PYTHON_SHA256_FILE}")
  message(FATAL_ERROR "mem0 Python SHA256 file not found: ${MEM0_PYTHON_SHA256_FILE}")
endif()

if (NOT EXISTS "${MEM0_PYTHON_PATCH}")
  message(FATAL_ERROR "mem0 Python patch not found: ${MEM0_PYTHON_PATCH}")
endif()

find_program(PATCH_EXECUTABLE patch REQUIRED)

file(READ "${MEM0_PYTHON_SHA256_FILE}" MEM0_PYTHON_EXPECTED_SHA256_LINE)
string(REGEX MATCH "^[0-9a-fA-F]+" MEM0_PYTHON_EXPECTED_SHA256 "${MEM0_PYTHON_EXPECTED_SHA256_LINE}")

if (NOT MEM0_PYTHON_EXPECTED_SHA256)
  message(FATAL_ERROR "mem0 Python SHA256 file is invalid: ${MEM0_PYTHON_SHA256_FILE}")
endif()

file(SHA256 "${MEM0_PYTHON_ARCHIVE}" MEM0_PYTHON_ACTUAL_SHA256)

if (NOT MEM0_PYTHON_ACTUAL_SHA256 STREQUAL MEM0_PYTHON_EXPECTED_SHA256)
  message(FATAL_ERROR
    "mem0 Python archive checksum mismatch: expected ${MEM0_PYTHON_EXPECTED_SHA256}, "
    "got ${MEM0_PYTHON_ACTUAL_SHA256}")
endif()

add_custom_command(
  OUTPUT "${MEM0_PYTHON_STAMP}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CMAKE_BINARY_DIR}/mem0-python"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/mem0-python"
  COMMAND "${CMAKE_COMMAND}" -E chdir "${CMAKE_BINARY_DIR}/mem0-python"
          "${CMAKE_COMMAND}" -E tar xzf "${MEM0_PYTHON_ARCHIVE}"
  COMMAND "${CMAKE_COMMAND}" -E chdir "${MEM0_PYTHON_SOURCE_DIR}"
          "${PATCH_EXECUTABLE}" -p1 --forward --input "${MEM0_PYTHON_PATCH}"
  COMMAND "${CMAKE_COMMAND}" -E touch "${MEM0_PYTHON_STAMP}"
  DEPENDS "${MEM0_PYTHON_ARCHIVE}" "${MEM0_PYTHON_SHA256_FILE}" "${MEM0_PYTHON_PATCH}"
  COMMENT "Extracting and patching vendored mem0 Python source"
  VERBATIM
)

add_custom_target(mem0_python_source DEPENDS "${MEM0_PYTHON_STAMP}")
