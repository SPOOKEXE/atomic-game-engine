# L12 [shared]. The profilers of a running program as a page in a browser, on 127.0.0.1.
#
# Below the programs and above `net`, whose HTTP listener it answers with. It does not link
# `render`: a server has the page too, and a client hands over what its renderer holds.
mono_add_library(dashboard
	TIER shared
	DEPS
		Engine::core
		Engine::parallel
		Engine::ecs
		Engine::world
		Engine::net
	VENDOR Vendor::json
)

# The page is built into the program, so it needs no folder beside it. See `src/Page.hpp`.
set(page_dir "${CMAKE_CURRENT_SOURCE_DIR}/web")
set(page_source "${CMAKE_CURRENT_BINARY_DIR}/PageFiles.cpp")
file(GLOB page_files RELATIVE "${page_dir}" CONFIGURE_DEPENDS "${page_dir}/*.html" "${page_dir}/*.css" "${page_dir}/*.js")
list(SORT page_files)
list(JOIN page_files "|" page_entries)
list(TRANSFORM page_files PREPEND "${page_dir}/" OUTPUT_VARIABLE page_inputs)
add_custom_command(
	OUTPUT "${page_source}"
	COMMAND "${CMAKE_COMMAND}"
		"-DSOURCE_DIR=${page_dir}"
		"-DOUTPUT=${page_source}"
		"-DHEADER=Page.hpp"
		"-DNAMESPACE=engine::dashboard"
		"-DFUNCTION=PageFiles"
		"-DROW=PageFile"
		"-DFILES=${page_entries}"
		-P "${CMAKE_SOURCE_DIR}/mono.build/EmbedScripts.cmake"
	DEPENDS ${page_inputs} "${CMAKE_SOURCE_DIR}/mono.build/EmbedScripts.cmake"
	COMMENT "Embedding the dashboard's page"
	VERBATIM
)
target_sources(engine_dashboard PRIVATE "${page_source}")

# The tests read the answers back.
if(TARGET test_dashboard)
	target_link_libraries(test_dashboard PRIVATE Vendor::json)
endif()
