add_library(shardtopology STATIC
  shard_topology.cc
)

target_link_libraries(shardtopology maxscale-common)
target_include_directories(shardtopology PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  PRIVATE
  ${CMAKE_SOURCE_DIR}/server/core
)
set_target_properties(shardtopology PROPERTIES POSITION_INDEPENDENT_CODE ON)
