add_executable(focus_tests
  test_main.cpp
  test_activity_classifier.cpp
  test_activity_tracker.cpp
  test_day_summary.cpp
  test_doom_scroll.cpp
  test_controller.cpp
  test_day_plan.cpp
  test_scheduler.cpp
  test_session_manager.cpp
  test_statistics.cpp
  test_storage.cpp
  test_task_storage.cpp
  test_wellness_storage.cpp
  test_activity_storage.cpp
  test_calendar.cpp
  test_ai_assessment.cpp
  test_local_model.cpp
  test_lazy_resource.cpp
  test_model_settings.cpp
  test_ai_storage.cpp
  test_app_rules.cpp
  test_timer.cpp
  test_qt_keywords.cpp
  test_title_normalizer.cpp
  test_title_rules.cpp
  test_suggestion_storage.cpp
  test_title_storage.cpp
  test_title_tracker.cpp
  test_tracking.cpp
  test_wellness.cpp
)
target_link_libraries(focus_tests PRIVATE focus_core focus_services focus_storage focus_controller focus_llm doctest::doctest)
if(FOCUS_WITH_LLAMA)
  target_sources(focus_tests PRIVATE test_llama_model.cpp)
endif()
focus_enable_warnings(focus_tests)
add_test(NAME focus_tests COMMAND focus_tests)
