add_library(pgreadwritesplit SHARED
    pgreadwritesplit.cc
    pgrwsplitsession.cc
    pgrwsplit_utils.cc
    pgrwsplit_explain.cc
    pgrwsplit_route_stmt.cc
    pgrwsplit_select_backends.cc
    pgrwsplit_rules.cc
    pgrwsplit_backend_manager.cc
    pgrwsplit_ext_query_sm.cc
    pgrwsplit_ps_cache_manager.cc
    pgqueryclassifier.cc
    pgtrxtracker.cc
)
target_link_libraries(pgreadwritesplit maxscale-common postgresprotocol)
target_include_directories(pgreadwritesplit PRIVATE
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
)
set_target_properties(pgreadwritesplit PROPERTIES VERSION "1.0.0" LINK_FLAGS -Wl,-z,defs CXX_VISIBILITY_PRESET hidden)
install_module(pgreadwritesplit core)

if(BUILD_TESTS)
    add_subdirectory(test)
endif()
