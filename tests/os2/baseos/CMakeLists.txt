# Public domain. No rights reserved. Wholly AI-authored.
# DOSCALLS and the base OS DLLs that forward to it.
if(TARGET doscalls)
    add_executable(twoine_legacy_session_tests test_legacy_sessions.c)
    twoine_application_target(twoine_legacy_session_tests)
    target_link_libraries(twoine_legacy_session_tests PRIVATE 2ine ${CMAKE_DL_LIBS})
    add_test(NAME legacy_sessions COMMAND twoine_legacy_session_tests $<TARGET_FILE:doscalls>)
    set_tests_properties(legacy_sessions PROPERTIES TIMEOUT 20)
endif()

if(TARGET doscalls)
    add_executable(twoine_file_compat_tests test_file_compat.c)
    twoine_application_target(twoine_file_compat_tests)
    target_link_libraries(twoine_file_compat_tests PRIVATE 2ine ${CMAKE_DL_LIBS})
    add_test(NAME file_compat COMMAND twoine_file_compat_tests $<TARGET_FILE:doscalls>)
    set_tests_properties(file_compat PROPERTIES TIMEOUT 20)
    add_executable(twoine_legacy_core_tests test_legacy_core.c)
    twoine_application_target(twoine_legacy_core_tests)
    target_link_libraries(twoine_legacy_core_tests PRIVATE 2ine ${CMAKE_DL_LIBS})
    add_test(NAME legacy_core COMMAND twoine_legacy_core_tests $<TARGET_FILE:doscalls>)
    set_tests_properties(legacy_core PROPERTIES TIMEOUT 20)
endif()

if(TARGET doscalls)
    add_executable(twoine_console_compat_tests test_console_compat.c)
    twoine_application_target(twoine_console_compat_tests)
    target_link_libraries(
        twoine_console_compat_tests
        PRIVATE 2ine Threads::Threads ${CMAKE_DL_LIBS}
    )
    add_test(NAME console_compat COMMAND twoine_console_compat_tests $<TARGET_FILE:doscalls>)
    set_tests_properties(console_compat PROPERTIES TIMEOUT 20)
endif()
