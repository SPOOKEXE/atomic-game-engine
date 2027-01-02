// The subgraphs the engine ships and the frames built from them, as the text an
// author would write. A resource line appears only where the output port that
// writes it does not already say the same thing, or where a boundary input needs
// a kind of its own.

#include <engine/core/Assert.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace engine::graph {

	namespace {
		struct LibraryEntry {
			const char *Name;
			const char *Text;
		};

		// Sorted by name, which is the order `BuiltinSubgraphs` promises.
		constexpr LibraryEntry LIBRARY[] = {
			// Colour in at `colour` and out at `result`, so a replacement says which
			// end is which without knowing the frame around it.
			{"engine.atmosphere", R"(renderpipeline 4
resource "colour" colour RGBA16F
resource "depth" depth D24S8
resource "environment-clouds" texture RGBA16F
resource "weather-field" buffer R8
resource "weather-summary" buffer R8
resource "weather-pages" buffer R8
resource "weather-previous-pages" buffer R8
resource "local-shadows" depth D32F
input "colour"
input "depth"
input "environment-clouds" optional
input "weather-field"
input "weather-summary"
input "weather-pages"
input "weather-previous-pages"
input "local-shadows" optional
output "result"
node "sky" view
reads "colour" "colour"
reads "depth" "depth"
reads "environment-clouds" "environment"
writes "sky-lit" "colour"
resource "weather-clouds" storage RGBA16F divisor=2
resource "weather-cloud-depth" storage RGBA16F divisor=2
node "weather-integrate" view
reads "sky-lit" "colour"
reads "depth" "depth"
reads "weather-field" "field"
reads "weather-summary" "summary"
reads "weather-pages" "pages"
reads "weather-previous-pages" "previous-pages"
reads "local-shadows" "local-shadows"
writes "weather-clouds" "clouds"
writes "weather-cloud-depth" "cloud-depth"
resource "weather-cloud-history" texture RGBA16F divisor=2 external=yes lifetime=external
resource "weather-depth-history" texture RGBA16F divisor=2 external=yes lifetime=external
node "weather-history" view
writes "weather-cloud-history" "history"
writes "weather-depth-history" "history-depth"
resource "weather-resolved" storage RGBA16F divisor=2
node "weather-reconstruct" view
reads "sky-lit" "colour"
reads "depth" "depth"
reads "weather-clouds" "clouds"
reads "weather-cloud-depth" "cloud-depth"
reads "weather-cloud-history" "history"
reads "weather-depth-history" "history-depth"
writes "weather-resolved" "resolved"
writes "weather-lit" "colour"
node "fog" view
reads "weather-lit" "colour"
reads "depth" "depth"
reads "local-shadows" "local-shadows"
writes "result" "colour"
)"},

			{"engine.environment", R"(renderpipeline 4
output "environment-sky"
output "environment-clouds"
resource "environment-sky" storage RGBA16F size=1024x512 lifetime=history
resource "environment-clouds" storage RGBA16F size=1024x512 lifetime=history
node "skybox-compute" world
writes "environment-sky" "sky"
node "clouds-compute" world
reads "environment-sky" "sky"
writes "environment-clouds" "clouds"
)"},

			{"engine.geometry", R"(renderpipeline 4
resource "shadow" depth D32F
resource "rain-exposure" buffer R8
resource "surface-wetness" buffer R8
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
input "shadow" optional
input "rain-exposure" optional
input "surface-wetness" optional
input "ordered-entities"
input "lod-instances"
output "albedo"
output "normal"
output "material"
output "emissive"
output "mesh-uv"
output "object-ids"
output "semantic-ids"
output "part-ids"
output "depth"
output "linear-depth"
resource "albedo" colour RGBA8_SRGB
node "gbuffer" view
reads "shadow" "shadow"
reads "rain-exposure" "rain"
reads "surface-wetness" "wetness"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
writes "mesh-uv" "mesh-uv"
writes "object-ids" "object-ids"
writes "semantic-ids" "semantic-ids"
writes "part-ids" "part-ids"
writes "depth" "depth"
node "foliage" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "depth" "depth"
reads "mesh-uv" "mesh-uv"
reads "object-ids" "object-ids"
reads "semantic-ids" "semantic-ids"
reads "part-ids" "part-ids"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
writes "mesh-uv" "mesh-uv"
writes "object-ids" "object-ids"
writes "semantic-ids" "semantic-ids"
writes "part-ids" "part-ids"
writes "depth" "depth"
node "impostors" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "depth" "depth"
reads "mesh-uv" "mesh-uv"
reads "object-ids" "object-ids"
reads "semantic-ids" "semantic-ids"
reads "part-ids" "part-ids"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
writes "mesh-uv" "mesh-uv"
writes "object-ids" "object-ids"
writes "semantic-ids" "semantic-ids"
writes "part-ids" "part-ids"
writes "depth" "depth"
node "terrain" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "depth" "depth"
reads "mesh-uv" "mesh-uv"
reads "object-ids" "object-ids"
reads "semantic-ids" "semantic-ids"
reads "part-ids" "part-ids"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
writes "mesh-uv" "mesh-uv"
writes "object-ids" "object-ids"
writes "semantic-ids" "semantic-ids"
writes "part-ids" "part-ids"
writes "depth" "depth"
node "particle-meshes" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "depth" "depth"
reads "mesh-uv" "mesh-uv"
reads "object-ids" "object-ids"
reads "semantic-ids" "semantic-ids"
reads "part-ids" "part-ids"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
writes "mesh-uv" "mesh-uv"
writes "object-ids" "object-ids"
writes "semantic-ids" "semantic-ids"
writes "part-ids" "part-ids"
writes "depth" "depth"
node "depth-peel" view
reads "depth" "first-depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "second-surface-z" "z"
writes "second-surface-depth" "depth"
writes "second-surface-validity" "validity"
enable "depth-peel" no
node "depth-linearise" view
reads "depth" "depth"
writes "linear-depth" "linear"
node "decals" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "linear-depth"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "albedo" "albedo"
writes "normal" "normal"
writes "material" "material"
writes "emissive" "emissive"
parameter "camera-budget" "gbuffer" "recursion.camera.budget"
parameter "camera-scale" "gbuffer" "recursion.camera.scale"
parameter "camera-graph" "gbuffer" "recursion.camera.graph"
)"},

			{"engine.image", R"(renderpipeline 4
resource "colour" colour RGBA16F
resource "linear-depth" colour R32F
input "colour"
input "linear-depth"
output "result"
node "shader-lenses" view
reads "colour" "colour"
reads "linear-depth" "depth"
writes "lens-b" "colour"
writes "lens-scratch" "scratch"
node "dof" view
reads "lens-b" "colour"
reads "linear-depth" "depth"
writes "dof" "colour"
node "god-rays" view
reads "dof" "colour"
reads "linear-depth" "depth"
writes "god-rays" "colour"
node "bloom" view
reads "god-rays" "source"
writes "bloom" "bloom"
resource "result" colour RGBA8_SRGB
node "tonemap" view
reads "god-rays" "colour"
reads "bloom" "bloom"
writes "result" "colour"
)"},

			{"engine.lighting", R"(renderpipeline 4
resource "albedo" colour RGBA8_SRGB
resource "normal" colour RGB10A2
resource "material" colour RGBA8
resource "emissive" colour RGBA16F
resource "linear-depth" colour R32F
resource "shadow" depth D32F
resource "weather-shadow" texture RGBA16F
resource "environment-clouds" texture RGBA16F
resource "rain-exposure" buffer R8
input "albedo"
input "normal"
input "material"
input "emissive"
input "linear-depth"
input "shadow" optional
input "weather-shadow" optional
input "environment-clouds" optional
input "rain-exposure" optional
output "lit"
output "occlusion"
resource "occlusion-trace" colour R8 divisor=2 external=yes
resource "occlusion" colour R8 divisor=2 external=yes
node "ssao" view
reads "linear-depth" "depth"
reads "normal" "normal"
writes "occlusion-trace" "occlusion"
node "ssao-upsample" view
reads "occlusion-trace" "occlusion"
reads "linear-depth" "depth"
writes "occlusion" "occlusion"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
reads "occlusion" "occlusion"
reads "shadow" "shadow"
reads "weather-shadow" "weather-shadow"
writes "lit" "colour"
node "bounced-light" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "occlusion" "occlusion"
writes "lit" "colour"
node "screen-space-reflections" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "environment-clouds" "environment"
reads "rain-exposure" "rain"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
)"},

			// The same pass with the planes a data capture reads back. Directional
			// response keeps the source radiance and shadow factor before later scene
			// passes alter the lit image.
			{"engine.lighting.capture", R"(renderpipeline 4
resource "albedo" colour RGBA8_SRGB
resource "normal" colour RGB10A2
resource "material" colour RGBA8
resource "emissive" colour RGBA16F
resource "linear-depth" colour R32F
resource "shadow" depth D32F
resource "weather-shadow" texture RGBA16F
resource "environment-clouds" texture RGBA16F
resource "rain-exposure" buffer R8
input "albedo"
input "normal"
input "material"
input "emissive"
input "linear-depth"
input "shadow" optional
input "weather-shadow" optional
input "environment-clouds" optional
input "rain-exposure" optional
output "lit"
output "occlusion"
output "lighting-baseline"
output "directional-response"
output "local-light-response-0"
output "local-light-shadow-visibility-0"
output "local-light-response-1"
output "local-light-shadow-visibility-1"
output "local-light-response-2"
output "local-light-shadow-visibility-2"
output "local-light-response-3"
output "local-light-shadow-visibility-3"
resource "occlusion-trace" colour R8 divisor=2 external=yes
resource "occlusion" colour R8 divisor=2 external=yes
resource "local-light-response-0" colour RGBA32F
resource "local-light-shadow-visibility-0" colour R8
resource "local-light-response-1" colour RGBA32F
resource "local-light-shadow-visibility-1" colour R8
resource "local-light-response-2" colour RGBA32F
resource "local-light-shadow-visibility-2" colour R8
resource "local-light-response-3" colour RGBA32F
resource "local-light-shadow-visibility-3" colour R8
node "ssao" view
reads "linear-depth" "depth"
reads "normal" "normal"
writes "occlusion-trace" "occlusion"
node "ssao-upsample" view
reads "occlusion-trace" "occlusion"
reads "linear-depth" "depth"
writes "occlusion" "occlusion"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
reads "occlusion" "occlusion"
reads "shadow" "shadow"
reads "weather-shadow" "weather-shadow"
writes "lit" "colour"
writes "lighting-baseline" "lighting-baseline"
writes "directional-response" "directional-response"
writes "local-light-response-0" "local-light-response-0"
writes "local-light-shadow-visibility-0" "local-light-shadow-visibility-0"
writes "local-light-response-1" "local-light-response-1"
writes "local-light-shadow-visibility-1" "local-light-shadow-visibility-1"
writes "local-light-response-2" "local-light-response-2"
writes "local-light-shadow-visibility-2" "local-light-shadow-visibility-2"
writes "local-light-response-3" "local-light-response-3"
writes "local-light-shadow-visibility-3" "local-light-shadow-visibility-3"
node "bounced-light" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "occlusion" "occlusion"
writes "lit" "colour"
node "screen-space-reflections" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "environment-clouds" "environment"
reads "rain-exposure" "rain"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
)"},

			// The whole picture from paths. Its screen motion goes out as well, for the
			// upscaler to use again.
			{"engine.lighting.paths", R"(renderpipeline 4
resource "albedo" colour RGBA8_SRGB
resource "normal" colour RGB10A2
resource "material" colour RGBA8
resource "emissive" colour RGBA16F
resource "linear-depth" colour R32F
resource "depth" depth D24S8
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
resource "shadow" depth D32F
resource "environment-clouds" texture RGBA16F
input "albedo"
input "normal"
input "material"
input "emissive"
input "linear-depth"
input "depth"
input "ordered-entities"
input "lod-instances"
input "shadow" optional
input "environment-clouds" optional
output "lit"
output "velocity"
output "traced-glass"
node "velocity" view
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "velocity" "velocity"
node "path-trace" view
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "emissive" "emissive"
reads "velocity" "velocity"
reads "environment-clouds" "environment"
reads "shadow" "shadow"
writes "lit" "colour"
writes "traced-glass" "glass"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
)"},

			// The same surfaces as `engine.lighting`, with rays for the sun's shadow, the
			// light between surfaces and the reflections. The shadow map is what a
			// device that cannot trace falls back on.
			{"engine.lighting.rays", R"(renderpipeline 4
resource "albedo" colour RGBA8_SRGB
resource "normal" colour RGB10A2
resource "material" colour RGBA8
resource "emissive" colour RGBA16F
resource "linear-depth" colour R32F
resource "depth" depth D24S8
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
resource "shadow" depth D32F
resource "weather-shadow" texture RGBA16F
resource "environment-clouds" texture RGBA16F
input "albedo"
input "normal"
input "material"
input "emissive"
input "linear-depth"
input "depth"
input "ordered-entities"
input "lod-instances"
input "shadow" optional
input "weather-shadow" optional
input "environment-clouds" optional
output "lit"
output "velocity"
output "traced-glass"
node "velocity" view
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "velocity" "velocity"
node "ray-trace" view
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "velocity" "velocity"
reads "environment-clouds" "environment"
writes "ray-visibility" "visibility"
writes "ray-bounce" "bounce"
writes "ray-reflections" "reflections"
writes "traced-glass" "glass"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
reads "shadow" "shadow"
reads "weather-shadow" "weather-shadow"
reads "ray-visibility" "ray-visibility"
reads "ray-bounce" "ray-bounce"
reads "ray-reflections" "ray-reflections"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
)"},

			{"engine.output", R"(renderpipeline 4
resource "colour" colour RGBA8_SRGB
input "colour"
output "composed-image"
resource "scene-image" colour RGBA8_SRGB
node "present" frame
reads "colour" "image"
writes "scene-image" "image"
resource "interface-image" colour RGBA8_SRGB external=yes
node "interface" frame
writes "interface-image" "image"
resource "composed-image" colour RGBA8_SRGB
node "overlay" frame
reads "scene-image" "scene"
reads "interface-image" "interface"
writes "composed-image" "image"
node "output-image" frame
reads "composed-image" "image"
)"},

			// Adornments draw in place on the display image, so no tone or temporal pass
			// sees them.
			// `engine.image` with the adornments over it, as frames wired it before the two
			// were layers of their own.
			{"engine.post", R"(renderpipeline 4
resource "colour" colour RGBA16F
resource "linear-depth" colour R32F
resource "depth" depth D24S8
input "colour"
input "linear-depth"
input "depth" optional
output "result"
node "image" "composite" view
set "graph" "engine.image"
reads "colour"
reads "linear-depth"
writes "result"
node "adornments" view
reads "result" "colour"
reads "depth" "depth"
writes "result" "colour"
)"},

			{"engine.reflections", R"(renderpipeline 4
resource "world-entities" entities R8
resource "shadow" depth D32F
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
resource "local-shadows" depth D32F
resource "environment-clouds" texture RGBA16F
input "world-entities"
input "shadow" optional
input "ordered-entities"
input "lod-instances"
input "local-shadows" optional
input "environment-clouds" optional
output "mirror-views"
resource "mirror-views" colour RGBA16F external=yes
node "surface-capture" view
reads "world-entities" "world-state"
reads "shadow" "shadow"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
reads "local-shadows" "local-shadows"
reads "environment-clouds" "environment"
writes "mirror-views" "surface"
parameter "mirror-depth" "surface-capture" "recursion.mirror.depth"
parameter "mirror-budget" "surface-capture" "recursion.mirror.budget"
parameter "mirror-scale" "surface-capture" "recursion.mirror.scale"
parameter "portal-depth" "surface-capture" "recursion.portal.depth"
parameter "portal-budget" "surface-capture" "recursion.portal.budget"
parameter "portal-scale" "surface-capture" "recursion.portal.scale"
)"},

			{"engine.scene", R"(renderpipeline 4
output "world-entities"
output "resident-meshes"
node "world" world
writes "world-entities" "entities"
node "mesh-residency" world
writes "resident-meshes" "meshes"
)"},

			{"engine.shadows", R"(renderpipeline 4
resource "world-entities" entities R8
resource "resident-meshes" buffer R8
input "world-entities"
input "resident-meshes"
output "shadow"
resource "shadow" depth D32F external=yes
node "shadow" world
reads "world-entities" "entities"
reads "resident-meshes" "meshes"
writes "shadow" "shadow"
)"},

			{"engine.translucency", R"(renderpipeline 4
resource "colour" colour RGBA16F
resource "depth" depth D24S8
resource "linear-depth" colour R32F
resource "mirror-views" colour RGBA16F
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
resource "environment-clouds" texture RGBA16F
resource "local-shadows" depth D32F
resource "normal" colour RGB10A2
resource "albedo" colour RGBA8_SRGB
resource "emissive" colour RGBA16F
resource "traced-glass" colour RGBA16F
input "colour"
input "depth"
input "linear-depth"
input "mirror-views" optional
input "ordered-entities"
input "lod-instances"
input "environment-clouds" optional
input "local-shadows" optional
input "normal" optional
input "albedo" optional
input "emissive" optional
input "traced-glass" optional
output "result"
node "mirror-overlay" view
reads "colour" "colour"
reads "depth" "depth"
reads "mirror-views" "surface"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "mirrored" "colour"
node "transparent" view
reads "mirrored" "colour"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
reads "local-shadows" "local-shadows"
reads "linear-depth" "linear-depth"
reads "traced-glass" "traced-glass"
writes "display" "colour"
node "highlights" view
reads "display" "colour"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "display" "colour"
node "water-underwater" view
reads "display" "colour"
reads "linear-depth" "linear-depth"
writes "display" "colour"
node "transparent-passes" "authored-passes" view
reads "display" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "display" "colour"
set "stage" "transparent"
node "wormholes" view
reads "display" "colour"
reads "linear-depth" "depth"
reads "environment-clouds" "environment"
writes "result" "colour"
parameter "doorway-depth" "wormholes" "recursion.doorway.depth"
parameter "doorway-budget" "wormholes" "recursion.doorway.budget"
parameter "doorway-scale" "wormholes" "recursion.doorway.scale"
parameter "doorway-graph" "wormholes" "recursion.doorway.graph"
)"},

			// A scene drawn small, built back up to the view's size. `opaque` is the
			// scene before anything translucent went over it, which is how the
			// upscaler tells a smoke trail from a surface.
			{"engine.upscale", R"(renderpipeline 4
resource "colour" colour RGBA16F
resource "opaque" colour RGBA16F
resource "depth" depth D24S8
resource "mark" colour R8
resource "traced-glass" colour RGBA16F
resource "ordered-entities" entities R8
resource "lod-instances" buffer R8
input "colour"
input "opaque" optional
input "mark" optional
input "traced-glass" optional
input "depth"
input "ordered-entities"
input "lod-instances"
output "result"
node "velocity" view
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "velocity" "velocity"
node "upscale" view
reads "colour" "source"
reads "depth" "depth"
reads "velocity" "velocity"
reads "opaque" "opaque"
reads "mark" "mark"
reads "traced-glass" "glass"
writes "result" "colour"
)"},

			{"engine.visibility", R"(renderpipeline 4
resource "resident-meshes" buffer R8
input "resident-meshes"
output "view-camera"
output "last-frame"
output "ordered-entities"
output "view-instances"
output "lod-instances"
node "camera" view
writes "view-camera" "camera"
resource "last-frame" colour RGBA8_SRGB external=yes
node "last-frame" view
writes "last-frame" "image"
node "entities" view
writes "view-entities" "entities"
node "cull-frustum" view
reads "view-entities" "entities"
reads "view-camera" "camera"
writes "visible-entities" "entities"
node "order-draw" view
reads "visible-entities" "entities"
reads "view-camera" "camera"
writes "ordered-entities" "entities"
node "delta-upload" view
reads "resident-meshes" "meshes"
reads "ordered-entities" "entities"
writes "view-instances" "instances"
node "select-lod" view
reads "view-instances" "instances"
reads "view-camera" "camera"
writes "lod-instances" "instances"
parameter "snap" "camera" "snap"
parameter "sort" "order-draw" "sort"
)"},

			// Draws over the lit scene, its depth and its linear depth in place, so
			// sky, fog, particles and lenses after it see the surface as a solid.
			{"engine.water", R"(renderpipeline 4
resource "lit" colour RGBA16F
resource "depth" depth D24S8
resource "linear-depth" colour R32F
resource "environment-clouds" texture RGBA16F
resource "shadow" depth D32F
resource "normal" colour RGB10A2
resource "albedo" colour RGBA8_SRGB
resource "material" colour RGBA8
resource "emissive" colour RGBA16F
resource "water-cells" buffer R8
input "lit"
input "depth"
input "linear-depth"
input "environment-clouds" optional
input "shadow" optional
input "normal" optional
input "albedo" optional
input "material" optional
input "emissive" optional
output "lit"
output "depth"
output "linear-depth"
node "water-simulate" view
writes "water-cells" "cells"
node "water-surface" view
reads "lit" "colour"
reads "depth" "depth"
reads "linear-depth" "linear-depth"
reads "environment-clouds" "environment"
reads "shadow" "shadow"
reads "water-cells" "cells"
reads "normal" "normal"
reads "albedo" "albedo"
reads "material" "material"
reads "emissive" "emissive"
writes "lit" "colour"
writes "depth" "depth"
writes "linear-depth" "linear-depth"
)"},

			{"engine.weather", R"(renderpipeline 4
output "weather-pages"
output "weather-previous-pages"
output "weather-field"
output "weather-summary"
output "weather-shadow"
resource "weather-pages" buffer R8 size=512x1 stride=16 lifetime=history
resource "weather-previous-pages" buffer R8 size=512x1 stride=16 lifetime=history
node "weather-residency" world
writes "weather-pages" "pages"
writes "weather-previous-pages" "previous-pages"
resource "weather-field" buffer R8 size=262144x1 stride=8 lifetime=history
node "weather-field" world
reads "weather-pages" "pages"
writes "weather-field" "field"
resource "weather-summary" buffer R8 size=512x1 stride=16 lifetime=history
node "weather-summary" world
reads "weather-field" "field"
reads "weather-pages" "pages"
writes "weather-summary" "summary"
resource "weather-shadow" storage RGBA16F size=256x256 lifetime=history
node "weather-shadow-map" world
reads "weather-field" "field"
reads "weather-pages" "pages"
writes "weather-shadow" "shadow"
)"},

			// The rain exposure map and the SurfaceWetness states are the renderer's
			// own images, so these resources only order their writers before the
			// G-buffer.
			{"engine.wetness", R"(renderpipeline 4
resource "world-entities" entities R8
resource "resident-meshes" buffer R8
input "world-entities"
input "resident-meshes"
output "rain-exposure"
output "surface-wetness"
node "rain-exposure" world
reads "world-entities" "entities"
reads "resident-meshes" "meshes"
writes "rain-exposure" "rain"
node "surface-wetness" world
reads "rain-exposure" "rain"
reads "resident-meshes" "meshes"
writes "surface-wetness" "wetness"
)"},
		};

		PipelineDocument Parsed(const std::string &text) {
			PipelineDocument document;
			PipelineDocumentError error;
			const PipelineDocumentStatus read = Read(text, document, error);
			ENGINE_ASSERT(read == PipelineDocumentStatus::Ok);
			static_cast<void>(read);
			return document;
		}

		struct BuiltinLibrary {
			std::vector<core::Name> Names;
			std::vector<PipelineDocument> Documents;
		};

		const BuiltinLibrary &Builtins() {
			static const BuiltinLibrary library = [] {
				BuiltinLibrary made;
				for (const LibraryEntry &entry : LIBRARY) {
					made.Names.emplace_back(entry.Name);
					made.Documents.push_back(Parsed(entry.Text));
				}
				return made;
			}();
			return library;
		}

		// The parts of a frame more than one of the documents below starts with.
		constexpr const char *WORLD_PARTS = R"(renderpipeline 4
node "scene" "composite" world
set "graph" "engine.scene"
writes "world-entities"
writes "resident-meshes"
node "shadows" "composite" world
set "graph" "engine.shadows"
reads "world-entities"
reads "resident-meshes"
writes "shadow"
node "wetness" "composite" world
set "graph" "engine.wetness"
reads "world-entities"
reads "resident-meshes"
writes "rain-exposure"
writes "surface-wetness"
)";

		constexpr const char *GEOMETRY_PARTS = R"(node "environment" "composite" world
set "graph" "engine.environment"
writes "environment-clouds"
node "weather" "composite" world
set "graph" "engine.weather"
writes "weather-pages"
writes "weather-previous-pages"
writes "weather-field"
writes "weather-summary"
writes "weather-shadow"
node "visibility" "composite" view
set "graph" "engine.visibility"
reads "resident-meshes"
writes "ordered-entities"
writes "view-instances"
writes "lod-instances"
resource "local-shadows" depth D32F external=yes
node "local-shadows" view
reads "world-entities" "entities"
reads "view-instances" "instances"
writes "local-shadows" "atlas"
node "reflections" "composite" view
set "graph" "engine.reflections"
reads "world-entities"
reads "shadow"
reads "ordered-entities"
reads "lod-instances"
reads "local-shadows"
reads "environment-clouds"
writes "mirror-views"
node "geometry" "composite" view
set "graph" "engine.geometry"
reads "shadow"
reads "rain-exposure"
reads "surface-wetness"
reads "ordered-entities"
reads "lod-instances"
writes "albedo"
writes "normal"
writes "material"
writes "emissive"
writes "mesh-uv"
writes "object-ids"
writes "semantic-ids"
writes "part-ids"
writes "depth"
writes "linear-depth"
)";

		constexpr const char *LIGHTING_PART = R"(node "lighting" "composite" view
set "graph" "engine.lighting"
reads "albedo"
reads "normal"
reads "material"
reads "emissive"
reads "linear-depth"
reads "shadow"
reads "weather-shadow"
reads "environment-clouds"
reads "rain-exposure"
writes "lit"
writes "occlusion"
)";

		constexpr const char *WATER_PART = R"(node "water" "composite" view
set "graph" "engine.water"
reads "lit"
reads "depth"
reads "linear-depth"
reads "environment-clouds"
reads "shadow"
reads "normal"
reads "albedo"
reads "material"
reads "emissive"
writes "lit"
writes "depth"
writes "linear-depth"
)";

		// What an upscaler is told of the water, over the motion drawn before.
		constexpr const char *WATER_MOTION_PART = R"(node "water-motion" view
reads "linear-depth" "linear-depth"
reads "velocity" "velocity"
writes "water-mark" "mark"
writes "velocity" "velocity"
)";

		// For a document that has no compute pass to draw the sky image with.
		constexpr const char *WATER_PART_WITHOUT_SKY = R"(node "water" "composite" view
set "graph" "engine.water"
reads "lit"
reads "depth"
reads "linear-depth"
reads "shadow"
reads "normal"
reads "albedo"
reads "material"
reads "emissive"
writes "lit"
writes "depth"
writes "linear-depth"
)";

		constexpr const char *FINISHING_PARTS = R"(node "atmosphere" "composite" view
set "graph" "engine.atmosphere"
reads "lit" "colour"
reads "depth"
reads "environment-clouds"
reads "weather-field"
reads "weather-summary"
reads "weather-pages"
reads "weather-previous-pages"
reads "local-shadows"
writes "volume-lit" "result"
node "translucency" "composite" view
set "graph" "engine.translucency"
reads "volume-lit" "colour"
reads "depth"
reads "linear-depth"
reads "mirror-views"
reads "ordered-entities"
reads "lod-instances"
reads "environment-clouds"
reads "local-shadows"
reads "normal"
reads "albedo"
reads "emissive"
writes "wormholed" "result"
)";

		// After the solid world and its water.
		constexpr const char *VELOCITY_PART = R"(node "velocity" view
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "velocity" "velocity"
)";

		constexpr const char *POST_AND_OUTPUT = R"(node "post" "composite" view
set "graph" "engine.image"
reads "wormholed" "colour"
reads "linear-depth"
writes "tonemapped" "result"
node "adornments" view
reads "tonemapped" "colour"
reads "depth" "depth"
writes "tonemapped" "colour"
node "output" "composite" frame
set "graph" "engine.output"
reads "tonemapped" "colour"
writes "composed-image"
)";

		constexpr const char *UPSCALED_POST_AND_OUTPUT = R"(node "post" "composite" view
set "graph" "engine.image"
reads "upscaled" "colour"
reads "linear-depth"
writes "tonemapped" "result"
node "adornments" view
reads "tonemapped" "colour"
reads "depth" "depth"
writes "tonemapped" "colour"
node "output" "composite" frame
set "graph" "engine.output"
reads "tonemapped" "colour"
writes "composed-image"
)";

		constexpr const char *TRACED_LIGHTING_READS = R"(reads "albedo"
reads "normal"
reads "material"
reads "emissive"
reads "linear-depth"
reads "depth"
reads "ordered-entities"
reads "lod-instances"
reads "environment-clouds"
)";

		constexpr const char *RAY_LIGHTING_PART = R"(reads "shadow"
reads "weather-shadow"
writes "lit"
writes "velocity"
writes "traced-glass"
)";

		// What the paths light is a storage image, so it is kept apart from the lit
		// target the raster passes share.
		constexpr const char *PATH_LIGHTING_PART = R"(reads "shadow"
writes "path-lit" "lit"
writes "velocity"
writes "traced-glass"
)";

		// The scene so far is `wormholed`, drawn small, and `upscaled` at full size.
		constexpr const char *UPSCALE_PART = R"(node "upscale" view
reads "wormholed" "source"
reads "depth" "depth"
reads "velocity" "velocity"
reads "volume-lit" "opaque"
reads "water-mark" "mark"
writes "upscaled" "colour"
set "method" "fsr2"
)";

		std::string Line(const char *word, std::string_view name, std::string_view port) {
			return std::string(word) + " \"" + std::string(name) + "\" \"" + std::string(port) + "\"\n";
		}
	}

	std::span<const core::Name> BuiltinSubgraphs() {
		return Builtins().Names;
	}

	const PipelineDocument *BuiltinSubgraph(core::Name name) {
		const BuiltinLibrary &library = Builtins();
		const auto found = std::find(library.Names.begin(), library.Names.end(), name);
		return found == library.Names.end() ? nullptr : &library.Documents[found - library.Names.begin()];
	}

	PipelineDocument DefaultPbrDocument() {
		static const PipelineDocument document = [] {
			PipelineDocument frame = Parsed(
				std::string(WORLD_PARTS) + GEOMETRY_PARTS + LIGHTING_PART + WATER_PART + FINISHING_PARTS +
				POST_AND_OUTPUT
			);
			const bool layered = StateDefaultLayers(frame);
			ENGINE_ASSERT(layered);
			static_cast<void>(layered);
			return frame;
		}();
		return document;
	}

	namespace {
		// The opaque world of a flat picture: one level of light, with no shadow maps,
		// ambient occlusion, reflections, fog or weather to pay for. A mirror is a plain
		// pane there, which `mirror-overlay` draws. From the sky on, every pass draws into
		// one image, because nothing here needs the picture from before it.
		constexpr const char *FLAT_FRAME = R"(renderpipeline 4
layer "prepare"
node "scene" "composite" world
set "graph" "engine.scene"
writes "world-entities"
writes "resident-meshes"
node "visibility" "composite" view
set "graph" "engine.visibility"
set "snap" "yes"
reads "resident-meshes"
writes "ordered-entities"
writes "lod-instances"
layer "world-opaque" "" "lit"
node "geometry" "composite" view
set "graph" "engine.geometry"
reads "ordered-entities"
reads "lod-instances"
writes "albedo"
writes "normal"
writes "material"
writes "emissive"
writes "depth"
writes "linear-depth"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
node "water" "composite" view
set "graph" "engine.water"
reads "lit"
reads "depth"
reads "linear-depth"
reads "normal"
reads "albedo"
reads "material"
reads "emissive"
writes "lit"
writes "depth"
writes "linear-depth"
layer "background" "lit" "display"
node "sky" view
reads "lit" "colour"
reads "depth" "depth"
writes "display" "colour"
layer "world-transparent" "display" "display"
node "mirror-overlay" view
reads "display" "colour"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "display" "colour"
node "transparent" view
reads "display" "colour"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
reads "linear-depth" "linear-depth"
writes "display" "colour"
node "highlights" view
reads "display" "colour"
reads "depth" "depth"
reads "ordered-entities" "entities"
reads "lod-instances" "instances"
writes "display" "colour"
node "transparent-passes" "authored-passes" view
reads "display" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "display" "colour"
set "stage" "transparent"
layer "post" "display" "tonemapped"
node "bloom" view
reads "display" "source"
writes "bloom" "bloom"
resource "tonemapped" colour RGBA8_SRGB
node "tonemap" view
reads "display" "colour"
reads "bloom" "bloom"
writes "tonemapped" "colour"
layer "world-overlay" "tonemapped" "tonemapped"
node "adornments" view
reads "tonemapped" "colour"
reads "depth" "depth"
writes "tonemapped" "colour"
layer "interface" "tonemapped" "composed-image"
node "output" "composite" frame
set "graph" "engine.output"
reads "tonemapped" "colour"
writes "composed-image"
)";

		// The frame of a world seen with parallel rays, from any side.
		//
		// The default frame without the passes that follow rays out from one eye: cloud
		// volumes, and with them their shadow map, depth of field and shafts of light.
		PipelineDocument ParallelFrame(bool snap) {
			std::string text = std::string(WORLD_PARTS) + R"(node "environment" "composite" world
set "graph" "engine.environment"
writes "environment-clouds"
node "visibility" "composite" view
set "graph" "engine.visibility"
)" + (snap ? "set \"snap\" \"yes\"\n" : "") +
							   R"(reads "resident-meshes"
writes "ordered-entities"
writes "view-instances"
writes "lod-instances"
resource "local-shadows" depth D32F external=yes
node "local-shadows" view
reads "world-entities" "entities"
reads "view-instances" "instances"
writes "local-shadows" "atlas"
node "reflections" "composite" view
set "graph" "engine.reflections"
reads "world-entities"
reads "shadow"
reads "ordered-entities"
reads "lod-instances"
reads "local-shadows"
reads "environment-clouds"
writes "mirror-views"
layer "world-opaque" "" "lit"
node "geometry" "composite" view
set "graph" "engine.geometry"
reads "shadow"
reads "rain-exposure"
reads "surface-wetness"
reads "ordered-entities"
reads "lod-instances"
writes "albedo"
writes "normal"
writes "material"
writes "emissive"
writes "depth"
writes "linear-depth"
node "lighting" "composite" view
set "graph" "engine.lighting"
reads "albedo"
reads "normal"
reads "material"
reads "emissive"
reads "linear-depth"
reads "shadow"
reads "environment-clouds"
reads "rain-exposure"
writes "lit"
writes "occlusion"
)" + WATER_PART + R"(layer "background" "lit" "volume-lit"
node "sky" view
reads "lit" "colour"
reads "depth" "depth"
reads "environment-clouds" "environment"
writes "sky-lit" "colour"
node "fog" view
reads "sky-lit" "colour"
reads "depth" "depth"
reads "local-shadows" "local-shadows"
writes "volume-lit" "colour"
layer "world-transparent" "volume-lit" "wormholed"
node "translucency" "composite" view
set "graph" "engine.translucency"
reads "volume-lit" "colour"
reads "depth"
reads "linear-depth"
reads "mirror-views"
reads "ordered-entities"
reads "lod-instances"
reads "environment-clouds"
reads "local-shadows"
reads "normal"
reads "albedo"
reads "emissive"
writes "wormholed" "result"
layer "post" "wormholed" "tonemapped"
node "shader-lenses" view
reads "wormholed" "colour"
reads "linear-depth" "depth"
writes "lens-b" "colour"
writes "lens-scratch" "scratch"
node "bloom" view
reads "lens-b" "source"
writes "bloom" "bloom"
resource "tonemapped" colour RGBA8_SRGB
node "tonemap" view
reads "lens-b" "colour"
reads "bloom" "bloom"
writes "tonemapped" "colour"
layer "world-overlay" "tonemapped" "tonemapped"
node "adornments" view
reads "tonemapped" "colour"
reads "depth" "depth"
writes "tonemapped" "colour"
layer "interface" "tonemapped" "composed-image"
node "output" "composite" frame
set "graph" "engine.output"
reads "tonemapped" "colour"
writes "composed-image"
)";
			text.insert(text.find('\n') + 1, "layer \"prepare\"\n");
			return Parsed(text);
		}

		// A frame that draws its world small, with the layers the other frames have and one
		// of its own, `upscale`, where the picture gets the view's size.
		//
		// @param lit The image its light makes.
		PipelineDocument ScaledFrame(std::string text, std::string_view lit) {
			const auto open = [&text](std::string_view before, const std::string &layer) {
				const size_t at = text.find(before);
				ENGINE_ASSERT(at != std::string::npos);
				text.insert(at, "layer " + layer + "\n");
			};
			const std::string quoted = "\"" + std::string(lit) + "\"";
			open("node \"scene\" ", "\"prepare\"");
			open("node \"geometry\" ", "\"world-opaque\" \"\" " + quoted);
			open("node \"atmosphere\" ", "\"background\" " + quoted + " \"volume-lit\"");
			open("node \"translucency\" ", "\"world-transparent\" \"volume-lit\" \"wormholed\"");
			// The raster frame draws its motion there, and the others have theirs from the light.
			const bool raster = text.find("node \"velocity\" ") != std::string::npos;
			open(
				raster ? "node \"velocity\" " : "node \"upscale\" ", "\"upscale\" \"wormholed\" \"upscaled\""
			);
			open("node \"post\" ", "\"post\" \"upscaled\" \"tonemapped\"");
			open("node \"adornments\" ", "\"world-overlay\" \"tonemapped\" \"tonemapped\"");
			open("node \"output\" ", "\"interface\" \"tonemapped\" \"composed-image\"");
			return Parsed(text);
		}

		// The default frame's passes at a part of the size, brought up to the whole.
		PipelineDocument UpscaledFrame() {
			return ScaledFrame(
				std::string(WORLD_PARTS) + GEOMETRY_PARTS + LIGHTING_PART + WATER_PART + FINISHING_PARTS +
					VELOCITY_PART + WATER_MOTION_PART + UPSCALE_PART + UPSCALED_POST_AND_OUTPUT,
				"lit"
			);
		}

		// `parts` for a frame whose rays found what is seen at its glass, which the node that
		// writes `result` then reads.
		std::string WithTracedGlass(std::string parts, std::string_view result, const char *reads) {
			const size_t at = parts.find(result);
			ENGINE_ASSERT(at != std::string::npos);
			parts.insert(at, reads);
			return parts;
		}
		std::string TracedFinishingParts() {
			return WithTracedGlass(
				FINISHING_PARTS, "writes \"wormholed\" \"result\"\n", "reads \"traced-glass\"\n"
			);
		}
		std::string TracedUpscalePart() {
			return WithTracedGlass(
				UPSCALE_PART, "writes \"upscaled\" \"colour\"\n", "reads \"traced-glass\" \"glass\"\n"
			);
		}

		// The same with rays for part of the light.
		//
		// @param geometry What draws the surfaces, `GEOMETRY_PARTS` or `LighterCameras`.
		// @param rays     Lines that set the `ray-trace` node.
		// @param upscale  And the upscaler.
		PipelineDocument RayTracedFrame(const std::string &geometry, const char *rays, const char *upscale) {
			return ScaledFrame(
				std::string(WORLD_PARTS) + geometry +
					"node \"lighting\" \"composite\" view\nset \"graph\" \"engine.lighting.rays\"\n" + rays +
					TRACED_LIGHTING_READS + RAY_LIGHTING_PART + WATER_PART + WATER_MOTION_PART +
					TracedFinishingParts() + TracedUpscalePart() + upscale + UPSCALED_POST_AND_OUTPUT,
				"lit"
			);
		}

		// A camera whose picture hangs in the world gets the lighter frame, in time and in
		// memory: each keeps a history of its own.
		std::string LighterCameras() {
			std::string parts = GEOMETRY_PARTS;
			constexpr std::string_view GEOMETRY = "set \"graph\" \"engine.geometry\"\n";
			parts.insert(
				parts.find(GEOMETRY) + GEOMETRY.size(), "set \"camera-graph\" \"RayTracedPerformance\"\n"
			);
			return parts;
		}

		// And with paths for all of it.
		PipelineDocument PathTracedFrame() {
			// What the paths lit goes where the raster frames have `lit`.
			std::string finishing = std::string(WATER_PART) + WATER_MOTION_PART + TracedFinishingParts();
			for (const auto &[raster, paths] : {
					 std::pair<std::string_view, std::string_view>{
						 "reads \"lit\"\n", "reads \"path-lit\" \"lit\"\n"
					 },
					 {"writes \"lit\"\n", "writes \"path-lit\" \"lit\"\n"},
					 {"reads \"lit\" \"colour\"\n", "reads \"path-lit\" \"colour\"\n"},
				 }) {
				const size_t at = finishing.find(raster);
				ENGINE_ASSERT(at != std::string::npos);
				finishing.replace(at, raster.size(), paths);
			}
			return ScaledFrame(
				std::string(WORLD_PARTS) + LighterCameras() +
					"node \"lighting\" \"composite\" view\nset \"graph\" \"engine.lighting.paths\"\n"
					"set \"bounces\" \"5\" \"path-trace\"\n" +
					TRACED_LIGHTING_READS + PATH_LIGHTING_PART + finishing + TracedUpscalePart() +
					UPSCALED_POST_AND_OUTPUT,
				"path-lit"
			);
		}

		// Sorted by name, which is the order `BuiltinFrames` promises.
		const BuiltinLibrary &Frames() {
			static const BuiltinLibrary library{
				{world::FrameName(world::RenderingProfile::Default2D),
				 world::FrameName(world::RenderingProfile::DefaultOrthographic),
				 world::FrameName(world::RenderingProfile::DefaultPBR),
				 world::FrameName(world::RenderingProfile::DefaultPseudo3D),
				 world::FrameName(world::RenderingProfile::PathTraced),
				 world::FrameName(world::RenderingProfile::RasterUpscaled),
				 world::FrameName(world::RenderingProfile::RayTracedPerformance),
				 world::FrameName(world::RenderingProfile::RayTracedQuality)},
				{Parsed(FLAT_FRAME),
				 ParallelFrame(false),
				 DefaultPbrDocument(),
				 ParallelFrame(true),
				 PathTracedFrame(),
				 UpscaledFrame(),
				 RayTracedFrame(
					 GEOMETRY_PARTS,
					 "set \"shadows\" \"full\" \"ray-trace\"\n"
					 "set \"indirect\" \"quarter\" \"ray-trace\"\n"
					 "set \"bounces\" \"2\" \"ray-trace\"\n"
					 "set \"bounce-steps\" \"384\" \"ray-trace\"\n"
					 "set \"reflections\" \"half\" \"ray-trace\"\n",
					 "set \"scale\" \"0.5\"\n"
				 ),
				 RayTracedFrame(
					 LighterCameras(),
					 "set \"shadows\" \"full\" \"ray-trace\"\n"
					 "set \"indirect\" \"half\" \"ray-trace\"\n"
					 "set \"reflections\" \"full\" \"ray-trace\"\n"
					 "set \"bounces\" \"4\" \"ray-trace\"\n",
					 "set \"scale\" \"0.75\"\n"
				 )},
			};
			return library;
		}
	}

	std::span<const core::Name> BuiltinFrames() {
		return Frames().Names;
	}

	const PipelineDocument *BuiltinFrame(core::Name name) {
		const BuiltinLibrary &library = Frames();
		const auto found = std::find(library.Names.begin(), library.Names.end(), name);
		return found == library.Names.end() ? nullptr : &library.Documents[found - library.Names.begin()];
	}

	const PipelineDocument *BuiltinDocument(core::Name name) {
		const PipelineDocument *subgraph = BuiltinSubgraph(name);
		return subgraph != nullptr ? subgraph : BuiltinFrame(name);
	}

	const PipelineDocument *FindFrame(const PipelineSet &set, core::Name name) {
		const PipelineDocument *held = name.IsValid() ? set.Find(name) : nullptr;
		if (held == nullptr) held = BuiltinFrame(name);
		return held == nullptr || IsSubgraph(*held) ? nullptr : held;
	}

	void OfferFrames(const PipelineSet &set) {
		for (const core::Name name : FrameNames(set))
			world::OfferFrame(name);
	}

	PipelineDocument DefaultWorldHdrDocument() {
		// Native and captured worlds share the spatial chain before display encoding.
		return DefaultPbrDocument();
	}

	PipelineDocument DefaultPbrDataCaptureDocument() {
		static const PipelineDocument document = [] {
			std::string text = std::string(WORLD_PARTS) + GEOMETRY_PARTS;
			// The G-buffer already uses all eight portable colour attachments, so
			// coverage and camera reprojection are passes of their own.
			text += R"(enable "depth-peel" yes
node "depth-validity" view
reads "depth" "depth"
writes "first-surface-validity" "validity"
node "camera-motion" view
reads "depth" "depth"
writes "camera-motion-vectors" "velocity"
node "lighting" "composite" view
set "graph" "engine.lighting.capture"
reads "albedo"
reads "normal"
reads "material"
reads "emissive"
reads "linear-depth"
reads "shadow"
reads "weather-shadow"
reads "environment-clouds"
reads "rain-exposure"
writes "lit"
writes "occlusion"
writes "lighting-baseline"
writes "directional-response"
writes "local-light-response-0"
writes "local-light-shadow-visibility-0"
writes "local-light-response-1"
writes "local-light-shadow-visibility-1"
writes "local-light-response-2"
writes "local-light-shadow-visibility-2"
writes "local-light-response-3"
writes "local-light-shadow-visibility-3"
)";
			text += WATER_PART;
			text += FINISHING_PARTS;
			text += POST_AND_OUTPUT;

			// RGB reads `display`, the HDR scene after transparent composition and
			// before lenses and tone mapping.
			text += R"(node "data-capture" "capture" frame
reads "display" "source"
reads "linear-depth" "depth"
reads "normal" "normal"
)";
			const auto capture = [&text](std::string_view name, std::string_view resource) {
				text += "node \"data-capture-" + std::string(name) + "\" \"capture\" frame\n" +
						Line("reads", resource, "source");
			};
			capture("albedo", "albedo");
			capture("material", "material");
			capture("emissive", "emissive");
			capture("specular", "material");
			capture("transmission", "emissive");
			capture("mesh-uv", "mesh-uv");
			capture("motion-vectors", "camera-motion-vectors");
			// SSAO is a half-size R8 screen-space estimate, so it has its own source-only
			// capture rather than pretending it shares the full-size lit attachment.
			capture("ambient-occlusion", "occlusion");
			// RGB includes fog and cloud transmission, while alpha is solid directional
			// shadow and portal-beam visibility. ShadowVisibility derives its display plane
			// from alpha.
			capture("directional-response", "directional-response");
			// Each requested local light has a dedicated capture node. The response resources
			// are populated by the shading pass only when their selected light is visible.
			for (const char *plane : {"local-light-response-", "local-light-shadow-visibility-"})
				for (const char *light : {"0", "1", "2", "3"})
					capture(std::string(plane) + light, std::string(plane) + light);
			// The packed target is capture-only: native depth and material facts stay available
			// independently, while this resource provides an opt-in GPU RGBA32F readback.
			text += R"(node "data-capture-pack-channels" "pack-channels" frame
reads "linear-depth" "r"
reads "occlusion" "g"
reads "material" "b"
reads "material" "a"
writes "packed-gpu" "packed"
set "r-component" "0"
set "g-component" "0"
set "b-component" "0"
set "a-component" "2"
)";
			capture("packed-gpu", "packed-gpu");
			// The G-buffer writes depth only for visible opaque or masked geometry. This
			// R8 pass keeps background separate from a far-depth surface.
			capture("first-surface-validity", "first-surface-validity");
			// Validity is the primary R8 source and depth is its aligned optional R32F plane.
			// One capture node therefore publishes both without a second render or readback epoch.
			capture("second-surface", "second-surface-validity");
			text += Line("reads", "second-surface-depth", "depth");
			capture("object-ids", "object-ids");
			capture("semantic-ids", "semantic-ids");
			capture("part-ids", "part-ids");
			return Parsed(text);
		}();
		return document;
	}

	PipelineDocument DefaultPortalBodyDocument(
		bool seamProjection,
		bool orderedLayers,
		bool spatialOverlay,
		bool shaderLenses,
		size_t transparentLayerCount,
		bool retainedAmbient,
		bool retainedDirectional
	) {
		retainedAmbient = retainedAmbient || retainedDirectional;
		const char *projection = seamProjection ? "seam" : "eye";
		std::string text = std::string(WORLD_PARTS) + GEOMETRY_PARTS;

		const auto node = [&text](std::string_view name, std::string_view kind, const char *scope = "view") {
			text += "node \"" + std::string(name) + "\" \"" + std::string(kind) + "\" " + scope + '\n';
		};
		const auto reads = [&text](std::string_view name, std::string_view port) {
			text += Line("reads", name, port);
		};
		const auto writes = [&text](std::string_view name, std::string_view port) {
			text += Line("writes", name, port);
		};
		const auto set = [&text](std::string_view key, std::string_view value) {
			text += Line("set", key, value);
		};
		const auto eyeImage = [&](std::string_view name, std::string_view layer = {}) {
			node(name, "eye-image");
			set("scope", "opaque-lighting");
			set("projection", projection);
			if (!layer.empty()) set("layer", layer);
		};
		const auto opaqueDepth = [&] {
			node("opaque-depth-export", "depth-linearise");
			reads("depth", "depth");
			writes("opaque-depth", "linear");
			set("background", "zero");
		};

		if (!retainedAmbient) {
			text += LIGHTING_PART;
			opaqueDepth();
		}
		eyeImage("room-image");
		writes("room-depth", "depth");
		writes("room-colour", "colour");
		if (retainedAmbient) {
			writes("room-normal", "normal");
			writes("room-ambient-response", "ambient-response");
			writes("room-lighting-baseline", "lighting-baseline");
			if (retainedDirectional) writes("room-directional-response", "directional-response");
			// Room and body geometry merge before occlusion is measured, so the two
			// lighting passes stand here on their own instead of in `engine.lighting`.
			text += R"(node "ambient-merge" view
reads "linear-depth" "body-depth"
reads "normal" "body-normal"
reads "room-depth" "room-depth"
reads "room-normal" "room-normal"
writes "ambient-depth" "depth"
writes "ambient-normal" "normal"
resource "occlusion-trace" colour R8 divisor=2 external=yes
resource "occlusion" colour R8 divisor=2 external=yes
node "ssao" view
reads "ambient-depth" "depth"
reads "ambient-normal" "normal"
writes "occlusion-trace" "occlusion"
node "ssao-upsample" view
reads "occlusion-trace" "occlusion"
reads "ambient-depth" "depth"
writes "occlusion" "occlusion"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
reads "occlusion" "occlusion"
reads "shadow" "shadow"
reads "weather-shadow" "weather-shadow"
writes "lit" "colour"
node "bounced-light" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "occlusion" "occlusion"
writes "lit" "colour"
node "screen-space-reflections" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "material" "material"
reads "albedo" "albedo"
reads "environment-clouds" "environment"
reads "rain-exposure" "rain"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
node "ambient-correct" view
reads "room-lighting-baseline" "lighting-baseline"
reads "room-ambient-response" "response"
reads "occlusion" "occlusion"
)";
			if (retainedDirectional) {
				reads("room-directional-response", "directional-response");
				reads("room-depth", "room-depth");
				reads("room-normal", "room-normal");
				reads("shadow", "shadow");
			}
			writes("room-ambient-colour", "colour");
			opaqueDepth();
		}

		node("body-compose", "depth-compose");
		reads("room-depth", "background-depth");
		reads("lit", "foreground");
		reads(retainedAmbient ? "room-ambient-colour" : "room-colour", "background");
		reads("opaque-depth", "foreground-depth");
		writes("composed-depth", "depth");
		writes("composed-colour", "colour");
		std::string composedColour = "composed-colour";
		std::string composedDepth = "composed-depth";
		if (orderedLayers) {
			for (size_t layer = std::min(transparentLayerCount, size_t{2}); layer-- > 0;) {
				const std::string name = "transparent-" + std::to_string(layer);
				eyeImage(name + "-image", name);
				writes(name + "-colour", "colour");
				writes(name + "-depth", "depth");
				node(name + "-compose", "depth-compose");
				set("mode", "premultiplied");
				reads(name + "-colour", "foreground");
				reads(name + "-depth", "foreground-depth");
				reads(composedColour, "background");
				reads(composedDepth, "background-depth");
				composedColour = name + "-composed-colour";
				composedDepth = name + "-composed-depth";
				writes(composedColour, "colour");
				writes(composedDepth, "depth");
			}
		}
		if (spatialOverlay) {
			eyeImage("spatial-overlay-image", "spatial-overlay");
			writes("spatial-overlay-colour", "colour");
			node("spatial-overlay-compose", "colour-compose");
			reads("spatial-overlay-colour", "foreground");
			reads(composedColour, "background");
			composedColour = "overlay-composed-colour";
			writes(composedColour, "colour");
		}
		if (shaderLenses) {
			node("shader-lenses", "shader-lenses");
			reads(composedColour, "colour");
			reads(composedDepth, "depth");
			composedColour = "body-lens-colour";
			writes(composedColour, "colour");
			writes("body-lens-scratch", "scratch");
		}

		node("export", "capture", "frame");
		reads(composedColour, "source");
		reads(composedDepth, "depth");
		return Parsed(text);
	}

	PipelineDocument DefaultEyeDocument() {
		static const PipelineDocument document = Parsed(R"(renderpipeline 4
node "eye-image" view
writes "eye-hdr" "colour"
node "bloom" view
reads "eye-hdr" "source"
writes "bloom" "bloom"
resource "tonemapped" colour RGBA8_SRGB
node "tonemap" view
reads "eye-hdr" "colour"
reads "bloom" "bloom"
writes "tonemapped" "colour"
node "output" "composite" frame
set "graph" "engine.output"
reads "tonemapped" "colour"
writes "composed-image"
)");
		return document;
	}

	PipelineDocument DefaultPbrTierBDocument() {
		// No compute pass: no level selection, occlusion, environment image or
		// weather, so the passes that read those are wired past them.
		static const PipelineDocument document = Parsed(std::string(WORLD_PARTS) + R"(node "camera" view
writes "view-camera" "camera"
resource "last-frame" colour RGBA8_SRGB external=yes
node "last-frame" view
writes "last-frame" "image"
node "entities" view
writes "view-entities" "entities"
node "cull-frustum" view
reads "view-entities" "entities"
reads "view-camera" "camera"
writes "visible-entities" "entities"
node "order-draw" view
reads "visible-entities" "entities"
reads "view-camera" "camera"
writes "ordered-entities" "entities"
node "delta-upload" view
reads "resident-meshes" "meshes"
reads "ordered-entities" "entities"
writes "view-instances" "instances"
resource "local-shadows" depth D32F external=yes
node "local-shadows" view
reads "world-entities" "entities"
reads "view-instances" "instances"
writes "local-shadows" "atlas"
node "reflections" "composite" view
set "graph" "engine.reflections"
reads "world-entities"
reads "shadow"
reads "ordered-entities"
reads "view-instances" "lod-instances"
reads "local-shadows"
writes "mirror-views"
node "geometry" "composite" view
set "graph" "engine.geometry"
reads "shadow"
reads "rain-exposure"
reads "surface-wetness"
reads "ordered-entities"
reads "view-instances" "lod-instances"
writes "albedo"
writes "normal"
writes "material"
writes "emissive"
writes "depth"
writes "linear-depth"
node "deferred-lighting" view
reads "albedo" "albedo"
reads "normal" "normal"
reads "material" "material"
reads "emissive" "emissive"
reads "linear-depth" "depth"
reads "shadow" "shadow"
writes "lit" "colour"
node "lighting-passes" "authored-passes" view
reads "lit" "colour"
reads "linear-depth" "depth"
reads "normal" "normal"
reads "albedo" "albedo"
reads "emissive" "emissive"
writes "lit" "colour"
set "stage" "lighting"
)" + WATER_PART_WITHOUT_SKY + R"(node "sky" view
reads "lit" "colour"
reads "depth" "depth"
writes "sky-lit" "colour"
node "fog" view
reads "sky-lit" "colour"
reads "depth" "depth"
reads "local-shadows" "local-shadows"
writes "volume-lit" "colour"
node "translucency" "composite" view
set "graph" "engine.translucency"
reads "volume-lit" "colour"
reads "depth"
reads "linear-depth"
reads "mirror-views"
reads "ordered-entities"
reads "view-instances" "lod-instances"
reads "local-shadows"
reads "normal"
reads "albedo"
reads "emissive"
writes "wormholed" "result"
)" + POST_AND_OUTPUT);
		return document;
	}

	PipelineDocument DefaultForwardTierCDocument() {
		static const PipelineDocument document = Parsed(R"(renderpipeline 4
node "scene" "composite" world
set "graph" "engine.scene"
writes "world-entities"
writes "resident-meshes"
node "camera" view
writes "view-camera" "camera"
node "entities" view
writes "view-entities" "entities"
node "cull-frustum" view
reads "view-entities" "entities"
reads "view-camera" "camera"
writes "visible-entities" "entities"
node "order-draw" view
reads "visible-entities" "entities"
reads "view-camera" "camera"
writes "ordered-entities" "entities"
node "delta-upload" view
reads "resident-meshes" "meshes"
reads "ordered-entities" "entities"
writes "view-instances" "instances"
node "forward" view
reads "ordered-entities" "entities"
reads "view-instances" "instances"
writes "forward-colour" "colour"
writes "depth" "depth"
node "adornments" view
reads "forward-colour" "colour"
reads "depth" "depth"
writes "forward-colour" "colour"
node "output" "composite" frame
set "graph" "engine.output"
reads "forward-colour" "colour"
writes "composed-image"
)");
		return document;
	}
}
