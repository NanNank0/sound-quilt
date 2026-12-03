add_library(soundquilt_core STATIC
	version.cpp
	audio/audio_buffer.cpp
	audio/wav_reader.cpp
	audio/time_offset.cpp
	audio/audio_quality.cpp
	audio/audio_stitch.cpp
	audio/ordered_stitch.cpp
	audio/wav_writer.cpp
)

target_include_directories(soundquilt_core PUBLIC
	${PROJECT_SOURCE_DIR}/include
)

target_compile_features(soundquilt_core PUBLIC cxx_std_20)
