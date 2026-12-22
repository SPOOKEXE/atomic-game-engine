# complexsims: a standalone lab for the engine's complex simulations, cloth
# first. Its own project, built out of tree and never by the root build:
#
#   cmake -S mono.complexsims -B .cache/build/complexsims -G Ninja
#   cmake --build .cache/build/complexsims -j 4
#
# It takes glm, SDL3, Dear ImGui and Catch2 from mono.vendor and nothing from
# mono.engine: the solver sources here are copies (see AGENTS.md).
cmake_minimum_required(VERSION 3.24)
project(complexsims LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

option(COMPLEXSIMS_VIEWER "Build the SDL viewer into complexsims_lab" ON)
option(COMPLEXSIMS_TESTS "Build the Catch2 scenario suite" ON)

get_filename_component(COMPLEXSIMS_VENDOR "${CMAKE_CURRENT_SOURCE_DIR}/../mono.vendor" ABSOLUTE)
if(NOT EXISTS "${COMPLEXSIMS_VENDOR}/glm/glm/glm.hpp")
	message(FATAL_ERROR "mono.vendor is empty. Run `git submodule update --init --recursive --depth 1`.")
endif()

# glm is header only; the engine builds it with C++20 on, so this does too.
add_library(complexsims_glm INTERFACE)
target_include_directories(complexsims_glm SYSTEM INTERFACE "${COMPLEXSIMS_VENDOR}/glm")
target_compile_definitions(complexsims_glm INTERFACE GLM_ENABLE_EXPERIMENTAL)

# The copied solver and core math, with the lab's shims for Assert and Jobs,
# and the lab's scene: bodies, the toy rigid world, the coupling and the
# scenarios. No window: the tests and headless runs link only this.
add_library(complexsims_sim STATIC
	core/src/CFrame.cpp
	deform/src/Lattice.cpp
	deform/src/LinkBatches.cpp
	deform/src/NearLists.cpp
	deform/src/OffsetContact.cpp
	deform/src/ParticleSystem.cpp
	deform/src/SelfGrid.cpp
	deform/src/ShapeCodes.cpp
	deform/src/StepEnergy.cpp
	deform/src/VertexBlockDescent.cpp
	lab/Bricks.cpp
	lab/Cloth.cpp
	lab/Ladder.cpp
	lab/Pieces.cpp
	lab/RigidWorld.cpp
	lab/Scenarios.cpp
)
target_include_directories(complexsims_sim PUBLIC
	core/include
	parallel/include
	deform/include
	lab
	PRIVATE deform/src
)
target_link_libraries(complexsims_sim PUBLIC complexsims_glm)
if(NOT MSVC)
	target_compile_options(complexsims_sim PRIVATE -Wall -Wextra)
endif()

set(lab_sources lab/main.cpp)
if(COMPLEXSIMS_VIEWER)
	# SDL3 static, with its 2D renderer on: the engine turns SDL_RENDER off,
	# and this lab draws with nothing else.
	set(SDL_SHARED OFF CACHE BOOL "" FORCE)
	set(SDL_STATIC ON CACHE BOOL "" FORCE)
	set(SDL_RENDER ON CACHE BOOL "" FORCE)
	set(SDL_TESTS OFF CACHE BOOL "" FORCE)
	set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
	set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
	set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
	add_subdirectory("${COMPLEXSIMS_VENDOR}/sdl" "${CMAKE_BINARY_DIR}/vendor/sdl" EXCLUDE_FROM_ALL SYSTEM)

	set(imgui "${COMPLEXSIMS_VENDOR}/imgui")
	add_library(complexsims_imgui STATIC
		${imgui}/imgui.cpp
		${imgui}/imgui_draw.cpp
		${imgui}/imgui_tables.cpp
		${imgui}/imgui_widgets.cpp
		${imgui}/backends/imgui_impl_sdl3.cpp
		${imgui}/backends/imgui_impl_sdlrenderer3.cpp
	)
	target_include_directories(complexsims_imgui SYSTEM PUBLIC ${imgui} ${imgui}/backends)
	target_link_libraries(complexsims_imgui PUBLIC SDL3::SDL3-static)

	list(APPEND lab_sources lab/Viewer.cpp)
endif()

add_executable(complexsims_lab ${lab_sources})
target_link_libraries(complexsims_lab PRIVATE complexsims_sim)
if(COMPLEXSIMS_VIEWER)
	target_link_libraries(complexsims_lab PRIVATE complexsims_imgui)
	target_compile_definitions(complexsims_lab PRIVATE COMPLEXSIMS_VIEWER=1)
endif()
if(NOT MSVC)
	target_compile_options(complexsims_lab PRIVATE -Wall -Wextra)
endif()

# The Spring trampoline firing probe (cloth-remake.md S19).
add_executable(complexsims_bricks lab/BricksMain.cpp)
target_link_libraries(complexsims_bricks PRIVATE complexsims_sim)
if(NOT MSVC)
	target_compile_options(complexsims_bricks PRIVATE -Wall -Wextra)
endif()

if(COMPLEXSIMS_TESTS)
	set(CATCH_INSTALL_DOCS OFF CACHE BOOL "" FORCE)
	set(CATCH_INSTALL_EXTRAS OFF CACHE BOOL "" FORCE)
	set(CATCH_BUILD_TESTING OFF CACHE BOOL "" FORCE)
	add_subdirectory("${COMPLEXSIMS_VENDOR}/catch2" "${CMAKE_BINARY_DIR}/vendor/catch2" EXCLUDE_FROM_ALL SYSTEM)
	add_executable(complexsims_tests tests/Scenarios.cpp tests/Pieces.cpp tests/Ladder.cpp tests/Bricks.cpp)
	target_link_libraries(complexsims_tests PRIVATE complexsims_sim Catch2::Catch2WithMain)
	enable_testing()
	add_test(NAME complexsims_tests COMMAND complexsims_tests)
endif()
