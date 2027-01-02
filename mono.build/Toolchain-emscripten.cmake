# Compiling the client to WebAssembly, for the page in mono.browserclient.
#
#   just browser-setup     fetches the tools this file looks for
#   just browser           builds the native tools and content, then the page
#
# The emsdk release is pinned in scripts/toolchain/browser-setup.sh, and lives in .cache/vendor/emsdk
# unless EMSDK names another.
#
# Flags that every object has to agree on are here, vendored code included: one object
# without atomics cannot be linked into a program with shared memory.

set(MONO_EMSDK "$ENV{EMSDK}")
if(NOT MONO_EMSDK)
	set(MONO_EMSDK "${CMAKE_CURRENT_LIST_DIR}/../.cache/vendor/emsdk")
endif()
get_filename_component(MONO_EMSDK "${MONO_EMSDK}" ABSOLUTE)
set(mono_emscripten "${MONO_EMSDK}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake")
if(NOT EXISTS "${mono_emscripten}")
	message(FATAL_ERROR "Emscripten is missing from ${MONO_EMSDK}. Run just browser-setup.")
endif()

# Threads, because the client is one: the page's own thread may not wait for anything.
# Exceptions and longjmp in WebAssembly itself: the JavaScript ones stop a suspended call.
# SSE is what core/math/Four.hpp and the ray and physics loops are written for, and
# Emscripten gives it in terms of WebAssembly's own vectors.
set(mono_web_flags "-pthread -fwasm-exceptions -sSUPPORT_LONGJMP=wasm -msimd128 -msse4.1")
get_filename_component(mono_web_prelude "${CMAKE_CURRENT_LIST_DIR}/web/Prelude.h" ABSOLUTE)
set(CMAKE_C_FLAGS_INIT "${mono_web_flags} -include ${mono_web_prelude}")
set(CMAKE_CXX_FLAGS_INIT "${mono_web_flags} -include ${mono_web_prelude}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${mono_web_flags}")

include("${mono_emscripten}")
