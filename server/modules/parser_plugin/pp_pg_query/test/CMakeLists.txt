include_directories(..)

add_executable(test_pg_sys_catalog test_pg_sys_catalog.cc ../pg_sys_catalog.cc)
target_link_libraries(test_pg_sys_catalog maxscale-common)
add_test(test_pg_sys_catalog test_pg_sys_catalog)
