mxs_add_catch2_test(pg_resultset_output
  SOURCES
    test_pgresultsetoutput.cc
  LIBS
    maxscale-common
  INCLUDES
    ${CMAKE_SOURCE_DIR}/server/modules/protocol/Postgres
  LABELS protocol postgres
)
