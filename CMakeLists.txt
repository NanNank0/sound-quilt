cmake_minimum_required(VERSION 3.20)
project(SoundQuilt VERSION 0.1.0 LANGUAGES CXX)
add_executable(soundquilt
	apps/cli/main.cpp
)
target_compile_features(soundquilt PRIVATE cxx_std_20)
