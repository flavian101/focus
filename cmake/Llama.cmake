# llama.cpp: the engine behind the local model. OFF by default: nothing is fetched or built unless asked for
#   cmake --preset vs2026 -DFOCUS_WITH_LLAMA=ON
#
# llama.cpp is a git submodule at extern/llama.cpp, and the version we build is the commit the submodule points at
# (`git submodule status` shows it; it is release b5659). Configure fetches it for you the first time, so there is nothing to
# remember. By hand, the equivalent is
#   git submodule update --init --depth 1
# llama.cpp changes its C API often, so moving the submodule means re-reading its llama.h and re-running
# tests/test_llama_model.cpp with a real model (see README).
#
# GPU: llama.cpp reads its own options from the cache, so add them to the same command, e.g.
#   -DGGML_VULKAN=ON   (any GPU, needs the Vulkan SDK)      -DGGML_CUDA=ON   (NVIDIA, needs the CUDA toolkit)
# and then set "GPU layers" in Focus settings. Without a GPU backend compiled in, that setting is ignored and the CPU is used.
option(FOCUS_WITH_LLAMA "Build the llama.cpp local model (compiles the llama.cpp submodule)" OFF)

if(FOCUS_WITH_LLAMA)
  # Point this at your own llama.cpp checkout to build that instead of the submodule.
  set(FOCUS_LLAMA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/llama.cpp" CACHE PATH "llama.cpp source directory")

  if(NOT EXISTS "${FOCUS_LLAMA_DIR}/CMakeLists.txt" AND FOCUS_LLAMA_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/extern/llama.cpp")
    find_package(Git QUIET)
    if(Git_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.gitmodules")
      message(STATUS "Fetching the llama.cpp submodule (first time only)...")
      execute_process(
        COMMAND "${GIT_EXECUTABLE}" submodule update --init --depth 1 -- extern/llama.cpp
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RESULT_VARIABLE focus_llama_fetch)
      if(NOT focus_llama_fetch EQUAL 0)
        message(WARNING "git could not fetch the llama.cpp submodule (exit code ${focus_llama_fetch}).")
      endif()
    endif()
  endif()

  if(NOT EXISTS "${FOCUS_LLAMA_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
      "FOCUS_WITH_LLAMA is ON but llama.cpp is missing at ${FOCUS_LLAMA_DIR}.\n"
      "Run:  git submodule update --init --depth 1\n"
      "or set -DFOCUS_LLAMA_DIR=<path to a llama.cpp checkout>.")
  endif()

  # Only the library: no tools, examples, server, tests, curl or "common" helpers. Static, so nothing extra to ship.
  set(LLAMA_BUILD_COMMON   OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
  set(LLAMA_CURL           OFF CACHE BOOL "" FORCE)  # the app never downloads a model: that is the user's choice
  set(BUILD_SHARED_LIBS    OFF CACHE BOOL "" FORCE)

  # llama.cpp is written for C++17 ("don't bump", says its own CMake) and does not build as the C++20 the rest of Focus uses:
  # its u8"..." literals become char8_t, and its guard for that tests __cplusplus, which MSVC reports as 199711 unless
  # /Zc:__cplusplus is on. So it is built as C++17, and our setting is put back for everything after it. Only llama's C API
  # (llama.h) crosses over to our C++20 code, which is fine.
  set(focus_saved_cxx_standard "${CMAKE_CXX_STANDARD}")
  set(CMAKE_CXX_STANDARD 17)
  add_subdirectory("${FOCUS_LLAMA_DIR}" llama.cpp EXCLUDE_FROM_ALL)  # built because focus_llm needs it
  set(CMAKE_CXX_STANDARD "${focus_saved_cxx_standard}")
endif()
