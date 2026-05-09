# Build test with the source files directly to access internal symbols
add_executable(test_pgrwsplit_rules test_pgrwsplit_rules.cc
    ../pgrwsplit_rules.cc
    ../pgqueryclassifier.cc
    ../pgtrxtracker.cc
)
target_link_libraries(test_pgrwsplit_rules maxscale-common postgresprotocol)
target_include_directories(test_pgrwsplit_rules PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Query Classifier tests
add_executable(test_pgqueryclassifier test_pgqueryclassifier.cc
    ../pgqueryclassifier.cc
    ../pgtrxtracker.cc
)
target_link_libraries(test_pgqueryclassifier maxscale-common postgresprotocol)
target_include_directories(test_pgqueryclassifier PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Transaction Tracker tests
add_executable(test_pgtrxtracker test_pgtrxtracker.cc
    ../pgtrxtracker.cc
)
target_link_libraries(test_pgtrxtracker maxscale-common postgresprotocol)
target_include_directories(test_pgtrxtracker PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Backend Selection tests
add_executable(test_backend_selection test_backend_selection.cc
    ../pgqueryclassifier.cc
    ../pgtrxtracker.cc
)
target_link_libraries(test_backend_selection maxscale-common postgresprotocol)
target_include_directories(test_backend_selection PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Token Parser tests
add_executable(test_tokenparser test_tokenparser.cc
    ../pgrwsplit_utils.cc
)
target_link_libraries(test_tokenparser maxscale-common postgresprotocol pgreadwritesplit)
target_include_directories(test_tokenparser PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Synthetic response tests
add_executable(test_synthetic_response test_synthetic_response.cc
    ../pgrwsplit_explain.cc
    ../pgrwsplit_utils.cc
    ../pgqueryclassifier.cc
    ../pgtrxtracker.cc
)
target_link_libraries(test_synthetic_response maxscale-common postgresprotocol pgreadwritesplit)
target_include_directories(test_synthetic_response PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# PS Cache Manager tests (now testing ExtQueryStateMachine facade)
add_executable(test_ps_cache_manager test_ps_cache_manager.cc
    ../pgrwsplit_ext_query_sm.cc
    ../pgrwsplit_backend_manager.cc
    ../pgrwsplit_utils.cc
    ../pgrwsplit_explain.cc
    ../pgqueryclassifier.cc
)
target_link_libraries(test_ps_cache_manager maxscale-common postgresprotocol pgreadwritesplit)
target_include_directories(test_ps_cache_manager PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
    ${CMAKE_SOURCE_DIR}/server/modules/routing/pgreadwritesplit
)

# Add tests to CTest
add_test(NAME pgreadwritesplit_rules COMMAND test_pgrwsplit_rules)
add_test(NAME pgqueryclassifier COMMAND test_pgqueryclassifier)
add_test(NAME pgtrxtracker COMMAND test_pgtrxtracker)
add_test(NAME backend_selection COMMAND test_backend_selection)
add_test(NAME tokenparser COMMAND test_tokenparser)
add_test(NAME synthetic_response COMMAND test_synthetic_response)
add_test(NAME ps_cache_manager COMMAND test_ps_cache_manager)
