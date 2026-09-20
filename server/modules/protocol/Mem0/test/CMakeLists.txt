mxs_add_catch2_test(mem0protocol_info
  SOURCES
    test_mem0_protocol_info.cc
    ../mem0_protocol_info.cc
  LIBS
    maxscale-common
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
  LABELS mem0protocol
)

mxs_add_catch2_test(mem0protocol_parser
  SOURCES
    test_mem0_http_parser.cc
    ../mem0_error.cc
    ../mem0_http_parser.cc
    ../mem0_protocol_info.cc
  LIBS
    maxscale-common
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
    ${CMAKE_SOURCE_DIR}/server/core
  LABELS mem0protocol
)

mxs_add_catch2_test(mem0protocol_response
  SOURCES
    test_mem0_http_response.cc
    ../mem0_http_response.cc
    ../mem0_protocol_info.cc
  LIBS
    maxscale-common
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
  LABELS mem0protocol
)

add_test(NAME mem0protocol_mock_router
  COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/mem0protocol_mock_router_integration.py
)
set_tests_properties(mem0protocol_mock_router PROPERTIES LABELS "mem0protocol;mem0wrap")
