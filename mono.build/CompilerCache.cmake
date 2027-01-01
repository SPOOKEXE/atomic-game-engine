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
# Hash `<header>.gch.sum`, written below, instead of the bytes of a GCC .gch.
set(ENV{CCACHE_PCH_EXTSUM} "true")

# Emscripten's compilers are short scripts that start the real one, so ccache, which looks
# at the compiler's own file, would not see an update behind them.
get_filename_component(compilerName "${CMAKE_ARGV${compilerIndex}}" NAME_WE)
if(compilerName MATCHES "^(emcc|em\\+\\+)$")
	get_filename_component(compilerFolder "${CMAKE_ARGV${compilerIndex}}" DIRECTORY)
	set(ENV{CCACHE_EXTRAFILES} "${compilerFolder}/emscripten-version.txt")
endif()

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
set(depfile "")
set(pchRecipe "")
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
		elseif(previousArgument STREQUAL "-MF")
			set(depfile "${argument}")
		endif()
		if(NOT previousArgument MATCHES "^-(o|MF|MT)$")
			string(APPEND pchRecipe "${argument}\n")
		endif()
		set(previousArgument "${argument}")
		append_argument("${argument}")
	endforeach()
endif()

# Two GCC compiles of one .gch differ in bytes, so ccache could neither share the
# file nor the objects built from it. The .gch is compiled without the cache and
# described by a digest that is the same in every checkout. The old pair goes
# first: GCC's -include would find the previous .gch while rebuilding it, and a
# digest must never outlive the .gch it describes.
set(createsGch FALSE)
if(createsPch AND output MATCHES "\\.gch$")
	set(createsGch TRUE)
	file(REMOVE "${output}" "${output}.sum")
	set(ENV{CCACHE_DISABLE} "true")
	file(TOUCH "${output}.start")
endif()

# Digest the recipe and the content of every header the compiler read. GCC names
# none of those headers in the dependency file of an object that uses the .gch,
# so this digest is all that tells ccache about an edit to one. Checkout and
# build paths are taken out of names and out of CMake's generated cmake_pch.hxx.
# Without a digest ccache hashes the .gch, which is only slower. So there is none
# without a dependency file, or when a header is newer than the compile's start:
# the .gch may hold the old text, and its objects would be stored as the new one's.
function(relocate variable)
	string(REPLACE "${CMAKE_BINARY_DIR}/" "<build>/" text "${${variable}}")
	string(REPLACE "${CMAKE_ARGV4}" "<source>" text "${text}")
	set(${variable} "${text}" PARENT_SCOPE)
endfunction()
function(write_pch_digest)
	if(NOT depfile OR NOT EXISTS "${depfile}")
		return()
	endif()
	# Make syntax: `target: header header \` with `\ `, `\#` and `$$` escaped.
	file(READ "${depfile}" text)
	string(REGEX REPLACE "^[^:]*:" "" text "${text}")
	string(REPLACE "\\\n" " " text "${text}")
	string(REPLACE "\\ " "<space>" text "${text}")
	string(REPLACE "\\#" "#" text "${text}")
	string(REPLACE "$$" "$" text "${text}")
	string(REGEX REPLACE "[ \n]+" ";" headers "${text}")
	set(digest "${pchRecipe}")
	relocate(digest)
	foreach(header IN LISTS headers)
		if(header STREQUAL "")
			continue()
		endif()
		string(REPLACE "<space>" " " header "${header}")
		get_filename_component(path "${header}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
		if(NOT EXISTS "${path}")
			message(FATAL_ERROR "Cannot digest the precompiled header: '${path}' does not exist.")
		endif()
		if("${path}" IS_NEWER_THAN "${output}.start")
			return()
		endif()
		string(FIND "${path}" "${CMAKE_BINARY_DIR}/" generated)
		if(generated EQUAL 0)
			file(READ "${path}" content)
			relocate(content)
			string(SHA256 hash "${content}")
		else()
			file(SHA256 "${path}" hash)
		endif()
		relocate(path)
		string(APPEND digest "${path} ${hash}\n")
	endforeach()
	string(SHA256 hash "${digest}")
	file(WRITE "${output}.sum" "${hash}\n")
endfunction()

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
if(output AND NOT createsGch AND "$ENV{CCACHE_LOGFILE}" STREQUAL "")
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
if(createsGch)
	write_pch_digest()
	file(REMOVE "${output}.start")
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
