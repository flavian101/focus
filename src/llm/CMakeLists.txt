# The bridge between the app and a real language model. ModelFactory is always built (without llama.cpp it hands back NullModel);
# LlamaModel exists only with -DFOCUS_WITH_LLAMA=ON. Nothing outside this folder includes llama.h.
add_library(focus_llm STATIC ModelFactory.cpp)
target_link_libraries(focus_llm PUBLIC focus_core)
focus_enable_warnings(focus_llm)

if(FOCUS_WITH_LLAMA)
  target_sources(focus_llm PRIVATE LlamaModel.cpp)
  target_link_libraries(focus_llm PRIVATE llama)
  target_compile_definitions(focus_llm PUBLIC FOCUS_WITH_LLAMA=1)
endif()
