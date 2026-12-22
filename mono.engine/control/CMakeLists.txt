# L13. Being asked what this program is doing, and told what to do about it.
#
# **The Model Context Protocol surface, shared by every program that has one.**
# The editor, the server, the client, the unified harness and the content origin
# all answer the same handshake; what differs is which tools each registers.
# Before this was a module the protocol lived in `mono.studio`, and adding it to
# a second program would have meant a second copy of a JSON-RPC implementation -
# which is the duplication the root `AGENTS.md` calls the most expensive kind.
#
# `shared`, and it has to be: a headless server exposes its worlds through this
# and links no client code at all.
#
# L13 because tools may coordinate lower layers, while each optional hook
# carries the includes for the state it exposes. The transport itself stays
# dependency-light enough for a content origin with no worlds.
#
# Each product links the registry, installs an explicit hook manifest, and opens
# its port only when told to. `SECURITY.md` carries why listening is a decision
# rather than a default.
mono_add_library(control
	TIER shared
	DEPS
		Engine::core
		Engine::parallel
		Engine::script
	VENDOR
		# The socket. Private: `Server.hpp` keeps asio behind a pimpl, so nothing
		# that links this module compiles a networking library.
		Vendor::asio
	VENDOR_PUBLIC
		# **Public, and it is the narrowest widening available.** `Surface.hpp`
		# declares a tool as a function returning `nlohmann::json`, so the name
		# has to be visible to every program that registers one. What it costs is
		# `json_fwd.hpp` - a forward declaration and no parser; only this
		# module's own sources include the real header.
		Vendor::json
)

# The surface suite exercises the optional universe feature. Those dependencies
# belong to the test executable rather than to every control consumer.
if(TARGET test_control)
	target_link_libraries(test_control
		PRIVATE Engine::ecs Engine::replication Engine::script Engine::world Vendor::asio)
endif()

if(TARGET bench_control)
	target_link_libraries(bench_control PRIVATE Engine::world)
endif()

# The checked-in target graph, compiled in.
#
# **The `resources` module's trade, applied to a different file.** A constant
# that lives in one place and is needed in another is read at configure time
# rather than typed again, so the second copy cannot drift. Here the constant is
# the whole of `expected_graph.json` - the modules, their tiers, their layers and
# their exact link sets - and the second place is a tool a model asks "may render
# link script".
#
# **Compiled in rather than opened at run time**, because the program answering
# is a dedicated server or an editor started from wherever somebody was standing.
# A tool that only worked when the current directory was the repository would
# fail exactly when a model most needs it.
set(control_graph "${CMAKE_SOURCE_DIR}/mono.tools/architecture/expected_graph.json")
if(NOT EXISTS "${control_graph}")
	message(FATAL_ERROR
		"control: ${control_graph} is missing.\n"
		"  The module graph tools answer out of that file. If it moved, update "
		"this path and mono.tools/architecture/CheckTargetGraph.cmake's caller "
		"in the same commit.")
endif()

file(READ "${control_graph}" MONO_CONTROL_GRAPH)

# Without this, editing the expectation would leave the compiled copy holding
# whatever the last configure read - the drift this exists to prevent, arriving
# by a different door.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${control_graph}")

# The graph goes in as several raw string literals rather than one. MSVC fails
# any single literal over 65,535 bytes with C2026, and the graph has been
# growing toward that cap since v0.19 - one added module cluster was all it
# took. Adjacent literals concatenate in translation phase 6, so `json::parse`
# still sees exactly the bytes of the file.
#
# Chunking is by byte offset rather than by line, deliberately: the JSON's own
# comment strings carry semicolons, and anything that routes the content
# through a CMake list splits on them and corrupts the document.
# `string(SUBSTRING)` never touches the bytes it copies. The per-chunk suffix
# on the raw-string delimiter keeps one chunk's closer from matching another's
# content.
set(control_chunk_bytes 16384)
string(LENGTH "${MONO_CONTROL_GRAPH}" control_total)
set(MONO_CONTROL_GRAPH_LITERALS "")
set(control_index 0)
set(control_offset 0)
while(control_offset LESS control_total)
	string(SUBSTRING "${MONO_CONTROL_GRAPH}" ${control_offset} ${control_chunk_bytes} control_chunk)
	string(APPEND MONO_CONTROL_GRAPH_LITERALS
		"\tR\"GRAPH_${control_index}(${control_chunk})GRAPH_${control_index}\"\n")
	math(EXPR control_offset "${control_offset} + ${control_chunk_bytes}")
	math(EXPR control_index "${control_index} + 1")
endwhile()

configure_file(
	"${CMAKE_CURRENT_SOURCE_DIR}/cmake/GraphData.cpp.in"
	"${CMAKE_CURRENT_BINARY_DIR}/generated/GraphData.cpp"
	@ONLY)

target_sources(engine_control PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/GraphData.cpp")
