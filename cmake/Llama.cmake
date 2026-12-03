# llama.cpp: the engine behind the local model. OFF by default: nothing here is fetched or built unless asked for
#   cmake --preset vs2026 -DFOCUS_WITH_LLAMA=ON
# Pinned to one commit (release b5659) so a build today and a build next year are the same code. llama.cpp changes its C API
# often; moving the pin means re-reading llama.h and re-running tests/test_llama_model.cpp with a real model (see README).
#
# GPU: llama.cpp reads its own options from the cache, so add them to the same command, e.g.
#   -DGGML_VULKAN=ON   (any GPU, needs the Vulkan SDK)      -DGGML_CUDA=ON   (NVIDIA, needs the CUDA toolkit)
# and then set "GPU layers" in Focus settings. Without a GPU backend compiled in, that setting is ignored and the CPU is used.
option(FOCUS_WITH_LLAMA "Build the llama.cpp local model (downloads and compiles llama.cpp)" OFF)

if(FOCUS_WITH_LLAMA)
  set(FOCUS_LLAMA_COMMIT "80709b70a2f87c13ccaf1480b799393109996789" CACHE STRING "llama.cpp commit to build (release b5659)")

  # Only the library: no tools, examples, server, tests, curl or "common" helpers. Static, so nothing extra to ship.
  set(LLAMA_BUILD_COMMON   OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TOOLS    OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_SERVER   OFF CACHE BOOL "" FORCE)
  set(LLAMA_CURL           OFF CACHE BOOL "" FORCE)  # the app never downloads a model: that is the user's choice
  set(BUILD_SHARED_LIBS    OFF CACHE BOOL "" FORCE)

  FetchContent_Declare(
    llama_cpp
    GIT_REPOSITORY https://github.com/ggml-org/llama.cpp.git
    GIT_TAG        ${FOCUS_LLAMA_COMMIT}
    GIT_SHALLOW    FALSE  # a shallow clone cannot fetch an arbitrary commit from every server
  )
  FetchContent_MakeAvailable(llama_cpp)
endif()
