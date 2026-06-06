if(RDKAFKA_INCLUDE_DIR AND EXISTS "${RDKAFKA_INCLUDE_DIR}/librdkafka/rdkafkacpp.h")
    set(MAXTEST_KAFKA_SRC kafka.cc)
    set(MAXTEST_KAFKA_LIBS ${RDKAFKA_LIBRARIES})
else()
    message(STATUS "librdkafka not found, excluding kafka.cc from maxtest")
    set(MAXTEST_KAFKA_SRC "")
    set(MAXTEST_KAFKA_LIBS "")
endif()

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
        ${MAXTEST_KAFKA_SRC}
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
        ${CMAKE_CURRENT_BINARY_DIR}/test_info.cc)

target_include_directories(maxtest PUBLIC
  ${CMAKE_SOURCE_DIR}/system-test/maxtest/include
  ${CMAKE_SOURCE_DIR}/maxutils/maxpgsql/include
  ${PostgreSQL_INCLUDE_DIRS})

target_link_libraries(maxtest
  ${MAXTEST_KAFKA_LIBS}
  cdc_connector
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
