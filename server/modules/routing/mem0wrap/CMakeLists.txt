include(${CMAKE_SOURCE_DIR}/cmake/BuildMem0Python.cmake)

add_library(mem0wrap SHARED
  mem0wrap_backend.cc
  mem0wrap_backend_pool.cc
  mem0wrap_mock.cc
  mem0wrap_router.cc
  mem0wrap_session.cc
  mem0wrap_stats.cc
  mem0wrap_worker_protocol.cc
)

add_dependencies(mem0wrap mem0_python_source)
target_link_libraries(mem0wrap maxscale-common mem0protocol shardtopology)
target_include_directories(mem0wrap PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/server/modules/protocol/Mem0
  ${CMAKE_SOURCE_DIR}/server/modules/routing/shardtopology
  ${CMAKE_SOURCE_DIR}/server/core
)
target_compile_definitions(mem0wrap PRIVATE
  MEM0WRAP_DEFAULT_WORKER_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale-mem0wrap-worker"
  MEM0WRAP_MEM0_SOURCE_DIR="${MEM0_PYTHON_SOURCE_DIR}"
)
set_target_properties(mem0wrap PROPERTIES VERSION "1.0.0" LINK_FLAGS -Wl,-z,defs)
install_module(mem0wrap core)
install_script(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale-mem0wrap-worker core)
install_custom_file(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale_mem0wrap_backend_context.py ${MAXSCALE_BINDIR} core)
install_custom_file(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale_mem0wrap_ipc.py ${MAXSCALE_BINDIR} core)
install_custom_file(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale_mem0wrap_routes.py ${MAXSCALE_BINDIR} core)
install_custom_file(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale_mem0wrap_stores.py ${MAXSCALE_BINDIR} core)
install_custom_file(${CMAKE_CURRENT_SOURCE_DIR}/script/maxscale_mem0wrap_tracing.py ${MAXSCALE_BINDIR} core)
install_directory(${MEM0_PYTHON_SOURCE_DIR}/mem0 ${MAXSCALE_SHAREDIR}/mem0wrap/mem0-2.0.1 core)
install_custom_file(${MEM0_PYTHON_SOURCE_DIR}/pyproject.toml ${MAXSCALE_SHAREDIR}/mem0wrap/mem0-2.0.1 core)
install_custom_file(${MEM0_PYTHON_SOURCE_DIR}/LICENSE ${MAXSCALE_SHAREDIR}/mem0wrap/mem0-2.0.1 core)

if(BUILD_TESTS)
  add_subdirectory(test)
endif()
