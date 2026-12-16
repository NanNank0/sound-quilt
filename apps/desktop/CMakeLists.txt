find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Concurrent Multimedia)

add_library(soundquilt_desktop_ui STATIC
    desktop_audio.cpp
    main_window.cpp
    waveform_widget.cpp
)
target_include_directories(soundquilt_desktop_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(soundquilt_desktop_ui PUBLIC
    soundquilt_core Qt6::Widgets Qt6::Concurrent Qt6::Multimedia)

qt_add_executable(soundquilt_desktop WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(soundquilt_desktop PRIVATE soundquilt_desktop_ui)

install(TARGETS soundquilt_desktop
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    BUNDLE DESTINATION "."
)
qt_generate_deploy_app_script(
    TARGET soundquilt_desktop
    OUTPUT_SCRIPT desktop_deployment
    NO_UNSUPPORTED_PLATFORM_ERROR
    NO_COMPILER_RUNTIME
)
install(SCRIPT "${desktop_deployment}")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/packaging/licenses/"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}/third-party")
install(FILES "${PROJECT_SOURCE_DIR}/docs/desktop.md" DESTINATION "${CMAKE_INSTALL_DOCDIR}")

if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    qt_add_executable(soundquilt_desktop_test "${PROJECT_SOURCE_DIR}/tests/desktop_test.cpp")
    qt_add_executable(soundquilt_desktop_edits_test session_edit_test.cpp)
    foreach(test_name IN ITEMS soundquilt_desktop soundquilt_desktop_edits)
        set_target_properties(${test_name}_test PROPERTIES AUTOMOC ON WIN32_EXECUTABLE OFF)
        target_link_libraries(${test_name}_test PRIVATE soundquilt_desktop_ui Qt6::Test)
        add_test(NAME ${test_name} COMMAND ${test_name}_test)
        set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(WIN32)
            set_tests_properties(${test_name} PROPERTIES
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
        endif()
    endforeach()
endif()
