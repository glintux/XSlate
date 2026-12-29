add_library(dessen_host_lib STATIC
  ${REPO_ROOT}/lib/dessen/vm/dessen_vm.c
  ${REPO_ROOT}/lib/dessen/freeink/DessenFreeInk.cpp
  ${REPO_ROOT}/freeink-sdk/libs/ui/FreeInkUI/src/FreeInkUI.cpp
)
target_compile_definitions(dessen_host_lib PUBLIC DVM_RVC=1)
target_include_directories(dessen_host_lib PUBLIC
  ${REPO_ROOT}/lib/dessen
  ${REPO_ROOT}/freeink-sdk/libs/ui/FreeInkUI/include
)
target_compile_options(dessen_host_lib PRIVATE -Wno-unused-parameter)

add_executable(DessenRuntimeTest
  DessenRuntimeTest.cpp
  ${REPO_ROOT}/src/apps_local/runtime/XAppManifest.cpp
)
target_include_directories(DessenRuntimeTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/src
)
target_compile_definitions(DessenRuntimeTest PRIVATE
  DESSEN_TEST_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/xsext_test.bin"
)
target_link_libraries(DessenRuntimeTest PRIVATE
  dessen_host_lib
  plugin_event_budget_arduinojson
  GTest::gtest_main
)
gtest_discover_tests(DessenRuntimeTest)
