add_executable(soundquilt
	main.cpp
)

target_link_libraries(soundquilt PRIVATE soundquilt_core)

if(MINGW)
    target_link_options(soundquilt PRIVATE -municode)
endif()
