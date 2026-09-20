mxs_add_catch2_test(mem0wrap_mock
  SOURCES
    test_mem0wrap_mock.cc
    ../mem0wrap_mock.cc
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0/mem0_protocol_info.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/mem0wrap
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
    ${CMAKE_SOURCE_DIR}/server/core
  LABELS mem0wrap
)

mxs_add_catch2_test(mem0wrap_backend_pool
  SOURCES
    test_mem0wrap_backend_pool.cc
    ../mem0wrap_backend.cc
    ../mem0wrap_backend_pool.cc
    ../mem0wrap_worker_protocol.cc
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0/mem0_protocol_info.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/mem0wrap
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
    ${CMAKE_SOURCE_DIR}/server/core
  LABELS mem0wrap
)

mxs_add_catch2_test(mem0wrap_topology
  SOURCES
    test_mem0wrap_topology.cc
    ../mem0wrap_backend.cc
    ../mem0wrap_backend_pool.cc
    ../mem0wrap_mock.cc
    ../mem0wrap_router.cc
    ../mem0wrap_session.cc
    ../mem0wrap_stats.cc
    ../mem0wrap_worker_protocol.cc
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0/mem0_protocol_info.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/mem0wrap
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
    ${CMAKE_SOURCE_DIR}/server/core
  LABELS mem0wrap
)

mxs_add_catch2_test(mem0wrap_stats
  SOURCES
    test_mem0wrap_stats.cc
    ../mem0wrap_stats.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/mem0wrap
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
  LABELS mem0wrap
)

mxs_add_catch2_test(mem0wrap_worker_protocol
  SOURCES
    test_mem0wrap_worker_protocol.cc
    ../mem0wrap_worker_protocol.cc
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0/mem0_protocol_info.cc
  LIBS
    maxscale-common
    shardtopology
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/routing/mem0wrap
    ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
  LABELS mem0wrap
)

add_test(NAME mem0wrap_python_tracing
  COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/test_mem0wrap_python_tracing.py
)
set_tests_properties(mem0wrap_python_tracing PROPERTIES LABELS "mem0wrap")
