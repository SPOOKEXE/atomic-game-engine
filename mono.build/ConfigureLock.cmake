# One configure at a time per build tree, and no answers kept from a disturbed one.
#
# CMake empties `CMakeFiles/CMakeScratch` when it starts, before it reads any
# file of the project. A second configure of a tree so deletes the compiler check
# that the first is running. That check fails without output and is cached as
# "no". On 2026-12-31 SDL was told that way that Linux has no recursive mutexes,
# and every later build stopped in SDL_sysmutex.c.
#
# The lock makes the second configure wait before its own checks. It cannot stop
# the deletion, so a mark in the scratch directory shows whether one happened. A
# second mark beside the lock stays behind when a configure was disturbed, failed
# or was stopped. The next one then drops every "no" in the cache and all that is
# known of the compilers, and asks again.
#
# The lock ends with the configure and not with the process: generating waits for
# the Ninja lock (see NinjaLock.cmake), whose holder may be waiting to configure.
#
# Include before `project()`, which runs the first checks.

include_guard(GLOBAL)

set(_mono_configure_lock "${CMAKE_BINARY_DIR}/.configure.lock")
set(_mono_configure_unfinished "${CMAKE_BINARY_DIR}/.configure.unfinished")
set(_mono_configure_scratch "${CMAKE_BINARY_DIR}/CMakeFiles/CMakeScratch/configure-running")

file(LOCK "${_mono_configure_lock}" GUARD PROCESS TIMEOUT 0 RESULT_VARIABLE _mono_configure_locked)
if(NOT _mono_configure_locked STREQUAL "0")
	message(NOTICE "cmake: waiting for another configure of ${CMAKE_BINARY_DIR}")
	file(LOCK "${_mono_configure_lock}" GUARD PROCESS)
endif()

if(EXISTS "${_mono_configure_unfinished}")
	message(STATUS "The last configure did not finish undisturbed: asking its failed checks again")
	get_cmake_property(_mono_cached CACHE_VARIABLES)
	foreach(_mono_name IN LISTS _mono_cached)
		get_property(_mono_type CACHE "${_mono_name}" PROPERTY TYPE)
		get_property(_mono_value CACHE "${_mono_name}" PROPERTY VALUE)
		if(_mono_type STREQUAL "INTERNAL" AND NOT _mono_value AND NOT _mono_name MATCHES "^CMAKE_")
			unset("${_mono_name}" CACHE)
		endif()
	endforeach()
	file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/CMakeFiles/${CMAKE_VERSION}")
endif()
file(WRITE "${_mono_configure_unfinished}" "")
file(WRITE "${_mono_configure_scratch}" "")

# Runs last in the configure. A disturbed one stops here, before it can write a
# build tree from answers nobody gave.
function(mono_finish_configure)
	if(NOT EXISTS "${_mono_configure_scratch}")
		message(FATAL_ERROR
			"Another configure of ${CMAKE_BINARY_DIR} started during this one and deleted its compiler checks.\n"
			"  Run the same command again: it asks them anew.")
	endif()
	file(REMOVE "${_mono_configure_scratch}" "${_mono_configure_unfinished}")
	file(LOCK "${_mono_configure_lock}" RELEASE)
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL mono_finish_configure)
