mxs_add_catch2_test(simple_sharding_select
  SOURCES
    test_simple_sharding_select.cc
    ../simple_sharding_select.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/simple-sharding
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
    ${CMAKE_SOURCE_DIR}/server/core
  LABELS simple-sharding
)
