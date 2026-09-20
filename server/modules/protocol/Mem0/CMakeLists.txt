add_library(mem0protocol SHARED
  mem0_error.cc
  mem0_http_parser.cc
  mem0_http_response.cc
  mem0_protocol_info.cc
  mem0clientconnection.cc
  mem0protocol.cc
)

target_link_libraries(mem0protocol maxscale-common)
target_include_directories(mem0protocol PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/server/core
)
set_target_properties(mem0protocol PROPERTIES VERSION "1.0.0" LINK_FLAGS -Wl,-z,defs)
install_module(mem0protocol core)

if(BUILD_TESTS)
  add_subdirectory(test)
endif()
