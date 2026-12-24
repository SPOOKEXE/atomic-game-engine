# Compiler launcher for ccache. Arguments follow `--` without shell expansion.
# Objects carry no absolute paths (see `-ffile-prefix-map` in CMakeLists.txt),
# so every checkout and preset shares one cache.
set(separatorIndex 5)
math(EXPR compilerIndex "${separatorIndex} + 1")
if(CMAKE_ARGC LESS_EQUAL compilerIndex OR NOT CMAKE_ARGV${separatorIndex} STREQUAL "--")
	message(FATAL_ERROR "CompilerCache.cmake expects: <ccache> <source directory> -- <compiler> [arguments]")
endif()

set(ENV{CCACHE_SLOPPINESS} "pch_defines,time_macros")
set(ENV{CCACHE_BASEDIR} "${CMAKE_ARGV4}")
unset(ENV{CCACHE_HASHDIR})
set(ENV{CCACHE_NOHASHDIR} "true")
set(ENV{CCACHE_DEPEND} "true")

# Lists can merge arguments containing unmatched brackets or trailing backslashes.
# Quote each argument in the CMake call itself, preserving its exact boundary.
function(append_argument argument)
	string(REPLACE "\\" "\\\\" quoted "${argument}")
	string(REPLACE "\"" "\\\"" quoted "${quoted}")
	string(REPLACE "$" "\\$" quoted "${quoted}")
	set(cacheCommand "${cacheCommand} \"${quoted}\"" PARENT_SCOPE)
endfunction()

set(cacheCommand "execute_process(COMMAND")
append_argument("${CMAKE_ARGV3}")
append_argument("${CMAKE_ARGV${compilerIndex}}")
set(previousArgument "")
set(createsPch FALSE)
set(output "")
math(EXPR firstArgument "${compilerIndex} + 1")
if(CMAKE_ARGC GREATER firstArgument)
	math(EXPR lastArgument "${CMAKE_ARGC} - 1")
	foreach(index RANGE ${firstArgument} ${lastArgument})
		set(argument "${CMAKE_ARGV${index}}")
		if(previousArgument STREQUAL "-x" AND
			(argument STREQUAL "c++-header" OR argument STREQUAL "c-header"))
			set(createsPch TRUE)
		elseif(previousArgument STREQUAL "-o")
			set(output "${argument}")
		endif()
		set(previousArgument "${argument}")
		append_argument("${argument}")
	endforeach()
endif()

# GCC's -include finds the previous .gch while rebuilding that same output.
# ccache then hashes its own output as an input and rejects every regeneration.
# Ninja has already selected this compile, so discard only its stale PCH output.
if(createsPch AND output MATCHES "\\.gch$")
	file(REMOVE "${output}")
endif()

# A superseded entry is deleted at once when it is private to this object. Ninja
# recompiles only what changed, so the previous entry can hit again only if the
# change is undone, and age-based eviction would carry it for two days.
# Every checkout reads the same cache, so "private" has to be shown, not assumed:
# `<object>.ccache-key` names the result this object stored on a miss, and a hit
# from anywhere refreshes the entry's timestamp. An entry newer than its key file
# has another reader and is left for CompilerCacheGuard.cmake to age out, as are
# manifests, which are small and list results of several checkouts.
# Off when CCACHE_LOGFILE is set already, so a debugging log is left alone.
set(trackKeys FALSE)
if(output AND "$ENV{CCACHE_LOGFILE}" STREQUAL "")
	set(trackKeys TRUE)
	set(logFile "${output}.ccache-log")
	file(REMOVE "${logFile}")
	set(ENV{CCACHE_LOGFILE} "${logFile}")
endif()

string(APPEND cacheCommand " RESULT_VARIABLE cacheStatus)")
cmake_language(EVAL CODE "${cacheCommand}")
if(NOT cacheStatus STREQUAL "0")
	if(trackKeys)
		file(REMOVE "${logFile}")
	endif()
	message(FATAL_ERROR "Compiler cache command failed (${cacheStatus}).")
endif()

if(trackKeys)
	unset(ENV{CCACHE_LOGFILE})
	set(key "")
	set(missed FALSE)
	if(EXISTS "${logFile}")
		file(STRINGS "${logFile}" lines REGEX "\\] Result( key: [0-9a-z]+|: cache_miss)$")
		foreach(line IN LISTS lines)
			if(line MATCHES "Result key: ([0-9a-z]+)$")
				set(key "${CMAKE_MATCH_1}")
			else()
				set(missed TRUE)
			endif()
		endforeach()
		file(REMOVE "${logFile}")
	endif()
	set(keyFile "${output}.ccache-key")
	set(previous "")
	if(EXISTS "${keyFile}")
		file(STRINGS "${keyFile}" previous)
	endif()
	if(key AND previous AND NOT previous STREQUAL key)
		execute_process(COMMAND "${CMAKE_ARGV3}" -k cache_dir
			OUTPUT_VARIABLE cacheDir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
		foreach(stale IN LISTS previous)
			string(SUBSTRING "${stale}" 0 1 first)
			string(SUBSTRING "${stale}" 1 1 second)
			string(SUBSTRING "${stale}" 2 -1 rest)
			set(entry "${cacheDir}/${first}/${second}/${rest}")
			# IS_NEWER_THAN is also true for equal times, which keeps the entry.
			if(EXISTS "${entry}" AND NOT "${entry}" IS_NEWER_THAN "${keyFile}")
				file(REMOVE "${entry}")
			endif()
		endforeach()
		file(REMOVE "${keyFile}")
	endif()
	# A hit records nothing: the entry belongs to whichever object stored it.
	if(key AND missed)
		file(WRITE "${keyFile}" "${key}\n")
	endif()
endif()
