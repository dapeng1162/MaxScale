add_library(maxtest SHARED
        big_load.cc
        blob_test.cc
        cdc_tools.cc
        config_operations.cc
        envv.cc
        execute_cmd.cc
        galera_cluster.cc
        generate_sql_mariadb.cc
        generate_sql_postgres.cc
        kafka.cc
        log.cc
        mariadb_func.cc
        mariadb_connector.cc
        mariadb_nodes.cc
        maxrest.cc
        maxscales.cc
        nodes.cc
        pg_testconnections.cc
        replication_cluster.cc
        sql_t1.cc
        tcp_connection.cc
        testconnections.cc
        cdc_connector.cc
        ${CMAKE_CURRENT_BINARY_DIR}/test_info.cc)

target_include_directories(maxtest PUBLIC
  ${CMAKE_SOURCE_DIR}/system-test/maxtest/include
  ${CMAKE_SOURCE_DIR}/maxutils/maxpgsql/include
  ${PostgreSQL_INCLUDE_DIRS})

target_link_libraries(maxtest
  ${RDKAFKA_LIBRARIES}
  maxsql
  maxpgsql
  maxbase
  pthread
  crypt
  crypto
  z
  rt
  m)
set_target_properties(maxtest PROPERTIES
    VERSION "1.0.0"
    LINK_FLAGS -Wl,-z,defs
    BUILD_RPATH "${CMAKE_CURRENT_BINARY_DIR}"
)
install(TARGETS maxtest DESTINATION system-test)

if (FORCE_BUNDLE)
  add_dependencies(maxtest librdkafka)
endif()
