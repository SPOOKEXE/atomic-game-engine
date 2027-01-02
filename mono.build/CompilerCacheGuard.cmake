# Evicts stale ccache entries, then fails the build when ccache is nearly full.
#
# A hit refreshes an entry's timestamp, so an entry no build has read for
# MAX_AGE belongs to a deleted file, an old branch or a dropped preset. Those are
# evicted at most once an hour (the walk touches every cache file), tracked by a
# stamp in the build directory, before the size check so they never count
# against it. Below ROOMY_PERCENT nothing is: a preset that is built once a week,
# such as `release`, then still finds its vendor objects. A cache still nearly full after that gives up progressively younger
# entries before the build is stopped, since the oldest are the cheapest to lose.
#
# A full ccache evicts entries to admit new ones, so builds slow down with no
# message: the cache that ran at 5 GiB here cleaned up 7011 times and hit 64% of
# compiles. Stopping the build makes the cause visible. Run as
# `cmake -P CompilerCacheGuard.cmake <ccache>` from the `mono_ccache_guard`
# target, which every compiled target depends on.
#
# Set MONO_CCACHE_FULL_OK=1 in the environment to build anyway.
if(CMAKE_ARGC LESS 4)
	message(FATAL_ERROR "CompilerCacheGuard.cmake expects: <ccache>")
endif()

# Sets `size` and `limit` in KiB and `percent`, or leaves `percent` empty when
# ccache cannot say.
function(measure_cache)
	set(percent "" PARENT_SCOPE)
	execute_process(COMMAND "${CMAKE_ARGV3}" --print-stats
		RESULT_VARIABLE status OUTPUT_VARIABLE stats ERROR_QUIET)
	if(NOT status STREQUAL "0")
		return()
	endif()
	string(REGEX MATCH "(^|\n)cache_size_kibibyte\t([0-9]+)" _ "${stats}")
	set(size "${CMAKE_MATCH_2}")
	string(REGEX MATCH "(^|\n)max_cache_size_kibibyte\t([0-9]+)" _ "${stats}")
	set(limit "${CMAKE_MATCH_2}")
	if(NOT size OR NOT limit OR limit EQUAL 0)
		return()
	endif()
	math(EXPR filled "${size} * 100 / ${limit}")
	set(size "${size}" PARENT_SCOPE)
	set(limit "${limit}" PARENT_SCOPE)
	set(percent "${filled}" PARENT_SCOPE)
endfunction()

set(MAX_AGE "48h")
set(ROOMY_PERCENT 70)
set(stamp "${CMAKE_BINARY_DIR}/ccache-evicted.stamp")
string(TIMESTAMP now "%s" UTC)
set(last 0)
if(EXISTS "${stamp}")
	file(READ "${stamp}" last)
	string(STRIP "${last}" last)
endif()
math(EXPR age "${now} - ${last}")
measure_cache()
if(age GREATER_EQUAL 3600 AND (percent STREQUAL "" OR percent GREATER_EQUAL ROOMY_PERCENT))
	execute_process(COMMAND "${CMAKE_ARGV3}" --evict-older-than ${MAX_AGE}
		OUTPUT_QUIET ERROR_QUIET)
	file(WRITE "${stamp}" "${now}\n")
endif()

if("$ENV{MONO_CCACHE_FULL_OK}" STREQUAL "1")
	return()
endif()

# ccache trims to about 90% when it passes the limit, so 95% means it is
# already evicting or about to.
measure_cache()
foreach(evictionAge IN ITEMS 24h 12h 6h)
	if(percent STREQUAL "" OR percent LESS 95)
		return()
	endif()
	execute_process(COMMAND "${CMAKE_ARGV3}" --evict-older-than ${evictionAge}
		OUTPUT_QUIET ERROR_QUIET)
	measure_cache()
endforeach()
if(percent STREQUAL "")
	return()
endif()
if(percent GREATER_EQUAL 95)
	math(EXPR sizeMiB "${size} / 1024")
	math(EXPR limitMiB "${limit} / 1024")
	message(FATAL_ERROR
		"ccache is ${percent}% full (${sizeMiB} of ${limitMiB} MiB) and evicting entries, "
		"which makes every build slower. Something is filling it. Look with `ccache -s`, then "
		"clear it with `ccache -C` or raise the limit with `ccache --max-size=<size>`. "
		"Set MONO_CCACHE_FULL_OK=1 to build anyway.")
endif()
