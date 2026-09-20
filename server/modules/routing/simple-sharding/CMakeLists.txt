add_library(simple-sharding SHARED
  simple_sharding.cc
  simple_sharding_select.cc
)

target_link_libraries(simple-sharding maxscale-common postgresprotocol shardtopology)
target_include_directories(simple-sharding PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
  ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
  ${CMAKE_SOURCE_DIR}/server/core
)
set_target_properties(simple-sharding PROPERTIES VERSION "1.0.0" LINK_FLAGS -Wl,-z,defs CXX_VISIBILITY_PRESET hidden)
install_module(simple-sharding core)

if(BUILD_TESTS)
  add_subdirectory(test)
endif()
