# mono.browserclient - the page the client runs in.
#
# The client itself is `Mono::client`, compiled to WebAssembly by the `browser` preset. Here are
# its link options, the files it opens, packed for the page to fetch, and the page.
#
# What only a program of this machine can make comes out of a native build: the SPIR-V of the
# engine's shaders and the baked assets of the demos. Those are hundreds of megabytes, so they lie
# beside the page and the client fetches each as it is asked for. It is packed with their names.
set(MONO_BROWSER_NATIVE "${CMAKE_SOURCE_DIR}/.cache/build/dev" CACHE PATH
	"The native build whose shaders and demo assets the page is packed from")
set(MONO_BROWSER_DEMOS "" CACHE STRING
	"The folders of builtin_demos the page offers. Empty stands for all of them")
set(MONO_BROWSER_LINK_LEVEL "2" CACHE STRING
	"How much Emscripten optimises the whole program after linking it. 1 links in seconds, for work on the page")

# The client's `main` is a thread of its own, because the page's may not wait. That thread owns
# the canvas and the device, and JSPI lets it wait for the browser in the middle of a frame.
target_link_options(client PRIVATE
	"-O${MONO_BROWSER_LINK_LEVEL}"
	# Names in stack traces and in the browser's profiler, which the page's visitors do without.
	$<$<STREQUAL:${MONO_BROWSER_LINK_LEVEL},1>:--profiling-funcs>
	--use-port=emdawnwebgpu
	-sJSPI
	-sPROXY_TO_PTHREAD
	-sOFFSCREENCANVAS_SUPPORT
	"-sOFFSCREENCANVASES_TO_PTHREAD=#canvas"
	-sALLOW_MEMORY_GROWTH
	-sINITIAL_MEMORY=512MB
	-sMAXIMUM_MEMORY=4GB
	-sSTACK_SIZE=4MB
	-sDEFAULT_PTHREAD_STACK_SIZE=2MB
	# A thread that is not in the pool starts only once the page's own thread is free, so the
	# pool holds the job workers and the threads that live as long as the program.
	"-sPTHREAD_POOL_SIZE=navigator.hardwareConcurrency+8"
	-sEXIT_RUNTIME=1
	# The page says there which address a server has.
	-sEXPORTED_RUNTIME_METHODS=ENV
	-sFORCE_FILESYSTEM
	# Growing shared memory is slow only for JavaScript that touches it, which is little.
	-Wno-pthreads-mem-growth)

set(page "${CMAKE_BINARY_DIR}/page")
set(packer "${EMSCRIPTEN_ROOT_PATH}/tools/file_packager.py")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(MAKE_DIRECTORY "${page}")

# SPIR-V to WGSL, a module of its own.
find_program(MONO_CARGO cargo REQUIRED)
set(wgsl_target "${CMAKE_SOURCE_DIR}/.cache/cargo/wgsl")
set(wgsl "${wgsl_target}/wasm32-unknown-unknown/release/atomic_wgsl.wasm")
file(GLOB wgsl_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/wgsl/src/*.rs")
add_custom_command(
	OUTPUT "${wgsl}"
	COMMAND "${CMAKE_COMMAND}" -E env "CARGO_TARGET_DIR=${wgsl_target}"
		"${MONO_CARGO}" build --release --lib --locked --target wasm32-unknown-unknown
	COMMAND "${CMAKE_COMMAND}" -E touch "${wgsl}"
	WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/wgsl"
	DEPENDS ${wgsl_sources} wgsl/Cargo.toml wgsl/Cargo.lock
	COMMENT "The shader translator of the page"
	VERBATIM)

# Every pack is `<name>.data` and the `<name>.js` that puts it into the program's file system.
# The packer is told of files by folder, so the command runs again for a file that changed and
# the configure for one that is new.
function(mono_browser_pack name)
	cmake_parse_arguments(ARG "" "" "FILES;DEPENDS" ${ARGN})
	add_custom_command(
		OUTPUT "${page}/${name}.js"
		BYPRODUCTS "${page}/${name}.data"
		COMMAND Python3::Interpreter "${packer}" "${page}/${name}.data"
			--quiet --no-node "--js-output=${page}/${name}.js" --preload ${ARG_FILES}
		DEPENDS ${ARG_DEPENDS}
		COMMENT "Packing ${name} for the page"
		VERBATIM)
	set_property(GLOBAL APPEND PROPERTY MONO_BROWSER_PACKS "${page}/${name}.js")
endfunction()

set(shader_words "${MONO_BROWSER_NATIVE}/shaderstage/resources")
file(GLOB words CONFIGURE_DEPENDS "${shader_words}/*.spv")
if(NOT words)
	message(WARNING "No compiled shaders in ${shader_words}. The page compiles them when it starts.")
endif()
get_target_property(client_folder client RUNTIME_OUTPUT_DIRECTORY)
set(stage "/atomic/client")
set(engine_files
	"${client_folder}/shaders@${stage}/shaders"
	"${client_folder}/fonts@${stage}/fonts"
	"${client_folder}/icon.png@${stage}/icon.png"
	"${wgsl}@${stage}/wgsl.wasm")
foreach(word IN LISTS words)
	get_filename_component(file "${word}" NAME)
	list(APPEND engine_files "${word}@${stage}/shaders/resources/${file}")
endforeach()
set(demo_assets "${MONO_BROWSER_NATIVE}/assets")
file(GLOB_RECURSE baked CONFIGURE_DEPENDS FOLLOW_SYMLINKS RELATIVE "${demo_assets}" "${demo_assets}/demoassets/*")
list(JOIN baked "\n" baked)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/demoassets.txt" CONTENT "${baked}\n" @ONLY)
file(CREATE_LINK "${demo_assets}/demoassets" "${page}/demoassets" SYMBOLIC)
list(APPEND engine_files "${CMAKE_CURRENT_BINARY_DIR}/demoassets.txt@${stage}/demoassets.txt")
mono_browser_pack(engine FILES ${engine_files}
	DEPENDS client "${wgsl}" "${CMAKE_CURRENT_BINARY_DIR}/demoassets.txt" ${words})

set(demos ${MONO_BROWSER_DEMOS})
if(NOT demos)
	file(GLOB mains CONFIGURE_DEPENDS RELATIVE "${CMAKE_SOURCE_DIR}/builtin_demos" "${CMAKE_SOURCE_DIR}/builtin_demos/*/*.luau")
	foreach(main IN LISTS mains)
		get_filename_component(demo "${main}" DIRECTORY)
		if(main STREQUAL "${demo}/${demo}.luau")
			list(APPEND demos "${demo}")
		endif()
	endforeach()
endif()
set(entries "")
foreach(demo IN LISTS demos)
	set(scripts "${CMAKE_SOURCE_DIR}/builtin_demos/${demo}")
	set(files "${CMAKE_BINARY_DIR}/assets/examples/${demo}@/atomic/assets/examples/${demo}")
	file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${scripts}/*.luau")
	mono_browser_pack("demo-${demo}" FILES ${files} DEPENDS client ${sources})
	list(APPEND entries "\"${demo}\"")
endforeach()
list(JOIN entries ", " entries)
file(CONFIGURE OUTPUT "${page}/demos.json" CONTENT "[${entries}]\n")

set(shell index.html client-page.js)
set(shell_staged "")
foreach(file IN LISTS shell)
	add_custom_command(
		OUTPUT "${page}/${file}"
		COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${file}" "${page}/${file}"
		DEPENDS "${file}"
		VERBATIM)
	list(APPEND shell_staged "${page}/${file}")
endforeach()

get_property(packs GLOBAL PROPERTY MONO_BROWSER_PACKS)
add_custom_target(browser_page ALL
	COMMAND "${CMAKE_COMMAND}" -E copy_if_different
		"${client_folder}/client.js" "${client_folder}/client.wasm" "${page}"
	DEPENDS client ${packs} ${shell_staged}
	COMMENT "The page is in ${page}"
	VERBATIM)
