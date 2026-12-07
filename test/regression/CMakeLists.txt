# Add object library for base regression test fixture class
add_library(regression-test-base OBJECT RegressionTest.cc RegressionTest.hh)

# Include and link to libsimeng
target_include_directories(regression-test-base
                           PUBLIC ${PROJECT_SOURCE_DIR}/src/lib)
target_link_libraries(regression-test-base libsimeng)

# Link to gtest
target_link_libraries(regression-test-base gtest_main)

# Add LLVM includes
target_include_directories(regression-test-base PUBLIC ${LLVM_INCLUDE_DIRS})

# Link to gmock
target_link_libraries(regression-test-base gmock_main)

# Link to LLVM libraries
llvm_map_components_to_libnames(LLVM_LIBS aarch64asmparser riscvasmparser object)
target_link_libraries(regression-test-base ${LLVM_LIBS})

# Add function to parallelise regression tests
function(simeng_add_sharded_test name target shards)
  math(EXPR last "${shards} - 1")
  foreach(i RANGE 0 ${last})
    add_test(NAME ${name}-shard${i} COMMAND ${target} --gtest_brief=1)
    set_tests_properties(${name}-shard${i} PROPERTIES 
      ENVIRONMENT "GTEST_TOTAL_SHARDS=${shards};GTEST_SHARD_INDEX=${i}"
      LABELS "regression")
  endforeach()
endfunction()

# Add regression test directories for each architecture
include_directories(${CMAKE_CURRENT_SOURCE_DIR})
add_subdirectory(aarch64) 
add_subdirectory(riscv)
