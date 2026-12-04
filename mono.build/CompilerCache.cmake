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

# Superseded entries are deleted as soon as they are superseded. Ninja's graph
# recompiles exactly the objects whose source or headers changed; each of those
# gets a new key, and its previous entry can only hit again if the change is
# undone. `<object>.ccache-key` holds the keys of the object's last compile, so
# the old ones are removed here rather than waiting for the age-based eviction
# in CompilerCacheGuard.cmake, which still catches deleted files and presets.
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
	set(keys "")
	if(EXISTS "${logFile}")
		file(STRINGS "${logFile}" lines REGEX "\\] (Manifest|Result) key: [0-9a-z]+$")
		foreach(line IN LISTS lines)
			string(REGEX MATCH "[0-9a-z]+$" key "${line}")
			list(APPEND keys "${key}")
		endforeach()
		list(REMOVE_DUPLICATES keys)
		file(REMOVE "${logFile}")
	endif()
	set(keyFile "${output}.ccache-key")
	set(previous "")
	if(EXISTS "${keyFile}")
		file(STRINGS "${keyFile}" previous)
	endif()
	set(stale "${previous}")
	if(keys)
		list(REMOVE_ITEM stale ${keys})
	endif()
	if(stale)
		execute_process(COMMAND "${CMAKE_ARGV3}" -k cache_dir
			OUTPUT_VARIABLE cacheDir OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
		if(IS_DIRECTORY "${cacheDir}")
			foreach(key IN LISTS stale)
				string(SUBSTRING "${key}" 0 1 first)
				string(SUBSTRING "${key}" 1 1 second)
				string(SUBSTRING "${key}" 2 -1 rest)
				file(REMOVE "${cacheDir}/${first}/${second}/${rest}")
			endforeach()
		endif()
	endif()
	if(keys)
		list(JOIN keys "\n" text)
		file(WRITE "${keyFile}" "${text}\n")
	endif()
endif()
