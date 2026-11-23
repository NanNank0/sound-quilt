add_executable(soundquilt
	main.cpp
)

target_link_libraries(soundquilt PRIVATE soundquilt_core)