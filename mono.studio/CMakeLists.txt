# mono.studio - the editor. A library plus a thin executable.
#
# **The second declared user of the tier escape D00008 reserved**, and the first
# one that is a product rather than a diagnostic. A `client`-tier target may not
# link `Mono::server`; this one must, because "Play" hosts a server and draws its
# world in one process - which is precisely the arrangement the rule exists to
# make deliberate rather than accidental.
#
# `mono.unified_tests` took the escape first and its CMakeLists explains
# why an escape with a user is different from one without. This is the second,
# and both are named rather than inferred.
#
# Configured only where both halves exist, for the same reason the unified
# harness is: under the `server` preset there is no renderer to link and this is
# absent rather than stubbed.

mono_add_library(studio
	TIER client
	NAMESPACE Mono
	DEPS
		Engine::core
		Engine::parallel
		Engine::ecs
		Engine::world
		Engine::datastore
		Engine::scene
		Engine::water
		Engine::weather
		Engine::vegetation
		# The focused Play viewport consumes listener-local weather thunder.
		Engine::audio
		Engine::effects
		Engine::script
		# The procedural editor authors recipes and compares canonical region keys.
		Engine::procedural

		# L11, `shared`. **Because script plugins and the command bar each open
		# their own VM.** `Plugins.cpp`, `CommandBar.cpp` and `ScriptEditor.cpp` each
		# call `MakeRuntime`; it was arriving through `Engine::game` and a
		# dependency a file includes is one its build file should say out loud.
		Engine::scripthost

		Engine::graph
		Engine::imagegraph

		# L6, `shared`. The simulation. **Named here rather than reached
		# through `Engine::script`**, which is where it was arriving from: since
		# v0.13 this editor prepares and ticks a `PhysicsWorld` on every world it
		# makes, so `Editor.cpp` includes `physics/Pipeline.hpp` directly and a
		# dependency a file includes is one its build file should say out loud.
		Engine::physics
		Engine::deform

		# L6, `shared`. Roblox place imports declare collision-group names
		# before writing them onto parts, and viewport picking uses the spatial
		# query types directly. Both are this program's own includes.
		Engine::spatial

		# L13, `shared`. The Model Context Protocol surface: the socket, the
		# handshake and the tools any program with worlds can answer. This
		# module adds the editor's own on top.
		Engine::control

		# L10, `shared`. What a game file is. The studio writes one and the
		# server and the client read one, which is why the format is a module
		# rather than something this program owns.
		Engine::game

		# The example tree, for `DemosLoader` to list and resolve script and world
		# demos. **Not `LoadScene`**: the editor installs a script example as a
		# `Script` instance and imports authored worlds, then lets Play run them.
		Engine::examples

		# L12, `client`. The renderer, and the interface layer that records into
		# its frames. `Engine::ui` is where Dear ImGui is public, with the
		# ImGui painter for `angview` node graph canvases.
		Engine::render
		Engine::ui

		# `shared`. The origin policy used when the editor publishes its
		# engine-owned local content workspace. Store paths, imports and listings
		# live in `Engine::assets`; this dependency remains for grouping,
		# compression and manifest publication through `cdn::PublishLocal`.
		Mono::cdn

		# The baker, so the asset picker can turn a raw file into something a
		# runtime reads without republishing a store. **The same composition
		# `contentimport` makes**, and for the same reason: baking cannot live in
		# `Mono::cdn` - its short link row is the point of that member and a
		# baker is exactly the interpretation an origin must not do - so it
		# happens in the programs that can link both.
		Tool::assetc

		# `shared`. Team create's networking half - this editor announcing
		# itself at `Purpose::Studio` and seeing the others. The same member the
		# client browses servers with and the origin offers a distribution
		# stream with, which is the reason discovery is one thing rather than
		# three features. `studio/TeamCreate.hpp` says at length what it is and
		# what it deliberately is not yet.
		Mono::network

		# `shared`. What a person's Discord profile says while this program is
		# running. Named here rather than reached through anything else: the
		# link is owned and pumped by `Editor`, and a dependency a file
		# includes is one its build file should say out loud.
		Mono::discord

		# L9, `shared`. Image decoding, for the asset previews.
		#
		# **A decoder in an editor is not the thing `assets::Texture` argues
		# against.** That argument is about a *runtime*: a shipped game must not
		# carry a Huffman tree to read a PNG, because publishing already turned
		# it into pixels. This is authoring software showing somebody a picture
		# of a file they have not published yet - the same reason `assetc` links
		# it - and the alternative is a store browser whose rows are all blank
		# until a publish has happened.
		Engine::bake

		# L7, `shared`. The engine's own widget tree, which the viewport panels
		# compile and paint over the world image. Named here rather than taken
		# transitively through `Engine::ui`, because this target includes
		# `engine/gui/Compile.hpp` in its own header - a dependency a file
		# includes is one its build file should say out loud.
		Engine::gui

		# Client host orchestration used for Play and replica worlds. Rendering
		# data, collection, upload and scheduling live in `Engine::render`; this
		# edge remains for the client runtime composition and replication helpers.
		Mono::client

		# L11, `shared`. The HTTP client the assets panel asks an origin's
		# `/catalogue` with - `src/OriginLister.cpp`. **Named here rather than
		# taken transitively through `Mono::cdn`**, which is where it was
		# arriving from: a dependency a file includes is one its build file
		# should say out loud. It adds nothing to this program's closure, which
		# already carries `net` under both content clients.
		Engine::net

		# L12, `shared`. The link team create's edit stream rides - one
		# waypoint at a time, over `Listener::SendTo` and `Broadcast`. Named
		# here rather than taken transitively through `Mono::server`, because
		# `src/EditStream.cpp` includes it directly.
		Engine::replication

		# Hosting a server in this process is what "Play" means. The escape
		# below.
		Mono::server

	# TOML, for the Rojo sync's `*.toml` row alone - `rojo.space` maps it to the
	# same `ModuleScript` a `*.json` produces, so `RojoSync.cpp` converts the
	# document and reuses that emitter. **Private, and it stays private**: this
	# is a parser for one file extension in an editor, and nothing in a public
	# header here names a `toml::` type.
	VENDOR Vendor::tomlplusplus Vendor::accesskit-c Vendor::json

	ALLOW_TIER_ESCAPE Mono::server
)

# The engine API dump, embedded so script completion resolves members, services
# and signatures without reading the repository at run time. Configure watches
# the file, so `just bindings` reaches the editor on the next build. Chunked
# because MSVC refuses one raw string literal over 65,535 bytes.
set(studio_api_dump "${CMAKE_SOURCE_DIR}/mono.engine/script/bindings/api-dump.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${studio_api_dump}")
file(READ "${studio_api_dump}" studio_api_dump_contents)
string(LENGTH "${studio_api_dump_contents}" studio_api_dump_total)
set(STUDIO_API_DUMP_LITERALS "")
set(studio_api_dump_index 0)
set(studio_api_dump_offset 0)
while(studio_api_dump_offset LESS studio_api_dump_total)
	string(SUBSTRING "${studio_api_dump_contents}" ${studio_api_dump_offset} 16384 studio_api_dump_chunk)
	string(APPEND STUDIO_API_DUMP_LITERALS
		"\tR\"API_DUMP_${studio_api_dump_index}(${studio_api_dump_chunk})API_DUMP_${studio_api_dump_index}\"\n")
	math(EXPR studio_api_dump_offset "${studio_api_dump_offset} + 16384")
	math(EXPR studio_api_dump_index "${studio_api_dump_index} + 1")
endwhile()
configure_file(
	"${CMAKE_CURRENT_SOURCE_DIR}/cmake/EngineApiDump.hpp.in"
	"${CMAKE_CURRENT_BINARY_DIR}/generated/EngineApiDump.hpp"
	@ONLY)
target_include_directories(studio_lib PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

mono_add_program(studio
	TIER client
	SOURCE app/main.cpp
	DEPS
		Mono::studio
		Engine::core
)

# The product MCP contract suite speaks the loopback wire directly.
if(TARGET test_studio)
	target_link_libraries(test_studio PRIVATE Vendor::asio Vendor::json)
	# The example plugins are loaded by `studio.plugins` straight from the tree.
	target_compile_definitions(test_studio PRIVATE STUDIO_EXAMPLE_PLUGINS="${CMAKE_CURRENT_SOURCE_DIR}/plugins")
endif()

# --- plugins that ship with Studio ---------------------------------------------
#
# Copied to `assets/plugins`, where `BundledPluginRoot` finds them. The other
# folders under `plugins/` are examples and test fixtures and stay unstaged.
set(studio_bundled_plugins collection-tags)
set(staged_bundled_plugins "")
foreach(bundled IN LISTS studio_bundled_plugins)
	file(GLOB_RECURSE bundled_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/plugins/${bundled}/*")
	foreach(source IN LISTS bundled_files)
		file(RELATIVE_PATH relative "${CMAKE_CURRENT_SOURCE_DIR}/plugins" "${source}")
		set(staged "${MONO_STAGE_ROOT}/assets/plugins/${relative}")
		get_filename_component(staged_directory "${staged}" DIRECTORY)
		add_custom_command(
			OUTPUT "${staged}"
			COMMAND ${CMAKE_COMMAND} -E make_directory "${staged_directory}"
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "${source}" "${staged}"
			DEPENDS "${source}"
			COMMENT "Staging bundled plugin ${relative}"
			VERBATIM)
		list(APPEND staged_bundled_plugins "${staged}")
	endforeach()
endforeach()
if(staged_bundled_plugins)
	add_custom_target(studio_bundled_plugins ALL DEPENDS ${staged_bundled_plugins})
	add_dependencies(studio studio_bundled_plugins)
endif()

# --- the studio's own panels, authored in TypeScript --------------------------
#
# **Staged as stripped JavaScript, exactly as the examples are**, and for the
# reason `script/Runtime.hpp` has always given: the engine loads what a toolchain
# emitted and does not compile TypeScript itself. `mono.engine/examples/assets/scripts`'s own
# staging carries the argument at length; this is the second caller of it.
#
# These are not yet the editor's panels. `mono.studio` keeps Dear ImGui until the
# engine's tree can draw a property grid, because an editor half on each is two
# widget sets - so what is staged here is the proof that the tree *can*, which is
# what has to be true before any of them move.
file(GLOB studio_panels CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/panels/*.ts")

set(_mono_panel_tsc "${CMAKE_SOURCE_DIR}/node_modules/.bin/tsc")
if(NOT EXISTS "${_mono_panel_tsc}")
	set(_mono_panel_tsc "")
	message(STATUS "studio: no node_modules/.bin/tsc - TypeScript panels will not be staged")
endif()

if(studio_panels AND _mono_panel_tsc)
	set(staged_panels "")
	foreach(panel IN LISTS studio_panels)
		get_filename_component(panel_stem "${panel}" NAME_WE)
		set(staged "${MONO_STAGE_ROOT}/assets/panels/${panel_stem}.js")

		add_custom_command(
			OUTPUT "${staged}"
			COMMAND ${CMAKE_COMMAND} -E make_directory "${MONO_STAGE_ROOT}/assets/panels"
			COMMAND "${_mono_panel_tsc}"
				--target ES2020
				--module ESNext
				--isolatedModules
				--skipLibCheck
				--ignoreConfig
				--noResolve
				--noCheck
				--outDir "${MONO_STAGE_ROOT}/assets/panels"
				"${panel}"
			DEPENDS "${panel}"
			COMMENT "Transpiling studio panel ${panel_stem}.ts"
			VERBATIM)

		list(APPEND staged_panels "${staged}")
	endforeach()

	add_custom_target(studio_typescript_panels ALL DEPENDS ${staged_panels})
	add_dependencies(studio studio_typescript_panels)
endif()
