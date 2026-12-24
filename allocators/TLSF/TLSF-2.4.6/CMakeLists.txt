# Builds libtlsf, which replaces the system allocator with TLSF:
#   cmake -S . -B build && cmake --build build
#   Linux: LD_PRELOAD=build/libtlsf.so program
#   macOS: DYLD_INSERT_LIBRARIES=build/libtlsf.dylib program

cmake_minimum_required(VERSION 3.15)
project(tlsf LANGUAGES C CXX)

if(WIN32)
  message(FATAL_ERROR "This TLSF port needs mmap and pthreads.")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(FetchContent)
FetchContent_Declare(
  alloc8
  GIT_REPOSITORY https://github.com/emeryberger/alloc8.git
  GIT_TAG        a6cb24baaa565c1d4bd6476154223d593ba2aa21
)
FetchContent_MakeAvailable(alloc8)

add_library(tlsf SHARED
  src/tlsf.c
  src/tlsf-shim.cpp
  ${ALLOC8_INTERPOSE_SOURCES}
  ${ALLOC8_COMMON_SOURCES}
)
target_compile_definitions(tlsf PRIVATE TLSF_USE_LOCKS=1 USE_MMAP=1)
set_target_properties(tlsf PROPERTIES C_VISIBILITY_PRESET hidden)
target_link_libraries(tlsf PRIVATE alloc8::interpose)

enable_testing()
find_package(Threads REQUIRED)
add_executable(test-interpose examples/test-interpose.cpp)
target_link_libraries(test-interpose PRIVATE Threads::Threads)
target_compile_features(test-interpose PRIVATE cxx_std_11)
add_test(NAME interpose COMMAND test-interpose)
if(APPLE)
  set(PRELOAD DYLD_INSERT_LIBRARIES)
else()
  set(PRELOAD LD_PRELOAD)
endif()
set_tests_properties(interpose PROPERTIES
  ENVIRONMENT "${PRELOAD}=$<TARGET_FILE:tlsf>" TIMEOUT 60)
