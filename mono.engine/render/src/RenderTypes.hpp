#pragma once

#include "weather/WeatherShadows.hpp"

// The device-side layouts and the frame-wide constants every part of the
// renderer shares.
//
// **A private header rather than an anonymous namespace, and that is the whole
// reason it exists.** These structs are what the pipelines bind, so every file
// that records a pass needs them - and while they lived inside `Renderer.cpp`
// every pass had to live there too. `render/AGENTS.md` states the rule they
// still obey: the device layout is private and stays private, so nothing here
// reaches a public header.

#include "SceneDepth.hpp"
#include "foliage/CrownFrame.hpp"
#include "pipeline/RenderNodeExecutor.hpp"
#include "presentation/InstancePacking.hpp"

#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <vector>

namespace engine::render {

	struct FrameUniforms {
		PassClip ViewProjection;

		// Matches the matrix used by the shadow pass.
		glm::mat4 LightViewProjection;

		// Surface-camera projection, or identity for ordinary geometry.
		glm::mat4 SurfaceViewProjection;

		// Of `ViewProjection`. Last, so a vertex program compiled before there was one reads
		// the rest where it was.
		PassAnchor Anchor;

		// For a pass that draws into the depth of a scene.
		static FrameUniforms OfScene(
			const glm::mat4 &viewProjection,
			const glm::mat4 &light = glm::mat4{1.0f},
			const glm::mat4 &surface = glm::mat4{1.0f}
		) {
			return {PassClip::OfScene(viewProjection), light, surface, PassAnchor::OfScene(viewProjection)};
		}

		// For a pass with a depth image of its own.
		static FrameUniforms OfOwnDepth(const glm::mat4 &viewProjection) {
			return {
				PassClip::OfOwnDepth(viewProjection),
				glm::mat4{1.0f},
				glm::mat4{1.0f},
				PassAnchor::OfMatrix(viewProjection)
			};
		}
	};

	// The local light set, pushed once per pass rather than per draw.
	//
	// **Separate from `LightingUniforms` because the two change at different
	// rates.** That one carries the submesh's base colour and the surface
	// flags, so it is re-pushed on every draw call; this does not change
	// within a pass. Folding them would re-upload nearly a kilobyte of light
	// data on every draw of a scene to say the same thing.
	struct LightUniforms {
		// xyz: position. w: range.
		glm::vec4 Position[MAX_SCENE_LIGHTS]{};

		// rgb: colour times brightness. w: the lamp's radius in metres, below zero when
		// its highlight is left to the pass that draws its shadow.
		glm::vec4 Colour[MAX_SCENE_LIGHTS]{};

		// xyz: spot direction. w: cone cosine, or -1 for a point light.
		glm::vec4 Direction[MAX_SCENE_LIGHTS]{};

		// x: how many are in use.
		glm::vec4 Count{0.0f, 0.0f, 0.0f, 0.0f};
	};

	// The vertex block every caster depth pass pushes; see `shadow-caster.glsl`.
	struct ShadowCasterUniforms {
		PassClip ViewProjection;
		// The centre of a lamp's own part, left out of the map, and how near an
		// instance's centre must be to it. Zero reach leaves nothing out.
		glm::vec4 Housing{};
		PassAnchor Anchor;

		// For a shadow map.
		static ShadowCasterUniforms OfMap(const glm::mat4 &light, const glm::vec4 &housing = {}) {
			return {PassClip::OfOwnDepth(light), housing, PassAnchor::AtOrigin(light)};
		}

		// For a mask that is compared with the depth of a scene.
		static ShadowCasterUniforms OfScene(const glm::mat4 &viewProjection) {
			return {PassClip::OfScene(viewProjection), {}, PassAnchor::OfScene(viewProjection)};
		}
	};

	// The local shadow atlas: one 256-texel tile per cube face (columns)
	// and light row (rows), so fog and camera-facing particles can test every
	// shadow-casting local light. `medium-lighting.glsl` rebuilds each face's
	// projection from the light row and `Near`, so no matrices are uploaded.
	inline constexpr uint32_t LOCAL_SHADOW_TILE = 256;
	struct LocalShadowUniforms {
		// x: the shadow map's near plane. y: 1 when this row has tiles.
		glm::vec4 Near[MAX_SCENE_LIGHTS]{};

		// x: 1 when the atlas holds this frame's maps. y: one texel in atlas UV
		// across, z: down.
		glm::vec4 Atlas{};
	};

	// Packs a caller's lights into the buffer the shader reads.
	inline LightUniforms ToGpu(std::span<const SceneLight> lights) {
		LightUniforms out;
		const size_t count = std::min(lights.size(), MAX_SCENE_LIGHTS);

		for (size_t index = 0; index < count; index++) {
			const SceneLight &light = lights[index];
			out.Position[index] =
				glm::vec4{light.Position.X, light.Position.Y, light.Position.Z, light.Range};
			out.Colour[index] = glm::vec4{light.Colour.R, light.Colour.G, light.Colour.B, light.Radius};
			out.Direction[index] =
				glm::vec4{light.Direction.X, light.Direction.Y, light.Direction.Z, light.ConeCosine};
		}

		out.Count = glm::vec4{static_cast<float>(count), 0.0f, 0.0f, 0.0f};
		return out;
	}

	struct LightingUniforms {
		glm::vec4 Direction;
		glm::vec4 Ambient;
		glm::vec4 Direct;

		// x: whether a shadow map was rendered. y: one shadow texel.
		// z: whether this draw samples the surface texture. w: projected-image
		// opacity.
		glm::vec4 Flags;

		// The submesh's own colour, white for a draw with no material.
		glm::vec4 BaseColour{1.0f, 1.0f, 1.0f, 1.0f};

		// x: whether `colourMap` holds this draw's texture. y: the alpha
		// cutoff. z: whether height is present. w: parallax UV scale.
		glm::vec4 Surface{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 Material{0.0f, 0.0f, 0.0f, 0.0f};

		// Where the current animation cell sits: x the scale, yz the offset.
		// w is the UDIM tile `DrawSlots` is drawing (1001 and up), zero for an
		// ordinary draw; written per draw like the cell, see udim.glsl.
		//
		// **A transform rather than a cell index**, so a still image is the
		// identity and the shader needs no branch per fragment -
		// `render::FlipbookCell` carries the argument. A GIF is an ordinary
		// texture in every other respect, which is what makes one usable on
		// a part at all.
		glm::vec4 Flipbook{1.0f, 0.0f, 0.0f, 0.0f};

		// x: which `scene::SurfaceEffect` the projected image goes through.
		// y: the animation clock, for the effects that move.
		// z: encode radiance for a display attachment. w: the corner of the
		// capture atlas cell being drawn into, as x + y * 4096, which
		// `CapturePixel` takes off the fragment's position; zero elsewhere.
		//
		// **A field of its own rather than the spare lanes in `Surface` or
		// `Flipbook`.** Both of those are rewritten wholesale per submesh by
		// `DrawSlots`, so anything parked in their unused components would
		// be silently zeroed by the next draw - a bug that presents as "the
		// effect only works on some parts".
		glm::vec4 Mirror{0.0f, 0.0f, 0.0f, 0.0f};

		// The face normal of the pane this draw is, for a portal, and a zero
		// vector for everything else.
		//
		// **Because a pane is a box and a hole is a rectangle.** The image is
		// chosen per draw and a draw is a whole instance, so a pane's four
		// edge faces read the sub-render as well - a hole comes out as wide
		// as the slab it is cut in, with a band of the far room running round
		// its rim at a parallax nothing else in the frame has. A thin pane
		// hides that in a fraction of a stud; a portal set in a wall does not.
		//
		// So the rim falls through to the pane's own material, which is what
		// a frame is, and the front and back faces show the picture - both of
		// them, because a hole is a hole from either side and the warp already
		// answers which.
		glm::vec4 PaneNormal{0.0f, 0.0f, 0.0f, 0.0f};

		// The sky term, fog colour and eye-relative fog interval. Appended so
		// built-in and user shaders that copy the established prefix keep every
		// earlier field at the same offset.
		glm::vec4 OutdoorAmbient{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 FogColour{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 Fog{100000.0f, 100001.0f, 0.0f, 0.0f};
		glm::vec4 Eye{0.0f, 0.0f, 0.0f, 0.0f};

		// x: whether a metalness map is present.
		glm::vec4 MaterialExtra{0.0f, 0.0f, 0.0f, 0.0f};

		// x: device-supported bits. y: world defaults after policy. z/w: camera
		// enable and disable masks. The resident instance supplies the final layer
		// in the vertex shader, so material feature choice never needs CPU readback.
		glm::uvec4 RenderFeatures{};

		// Appended so authored shaders that already declare `RenderFeatures` keep
		// its layout. Channel selectors are roughness, occlusion, height,
		// metalness, with R=0 through A=3.
		glm::vec4 PackedPbrChannels{0.0f, 0.0f, 0.0f, 0.0f};
		// x: dielectric IOR, y: surface thickness in metres. z: what the guard image holds.
		// w: 1 without an image to bend. With one, what colours it: -1 what clear things take, 0 the
		// surface alone, and 0.25 that without the sheet a part without a picture wears.
		glm::vec4 Transmission{1.5f, 0.0f, 0.0f, 0.0f};
		// Appended after the established material prefix for native forward sunlight.
		WeatherShadowLightingUniforms CloudShadow;
		// What an authored shader declared (`scene::MaterialLayout`): sixteen
		// floats, then x the mask of those set, y and z whether texture 0 and 1
		// are bound.
		glm::vec4 Parameters[4]{};
		glm::vec4 ParameterState{0.0f};
		// The rain map's affine rows, world to clip x, y and depth; see
		// `engine-rain.glsl`.
		glm::vec4 RainMapX{0.0f};
		glm::vec4 RainMapY{0.0f};
		glm::vec4 RainMapZ{0.0f};
		// xyz the fall direction, w the liquid rate over 10 mm/h.
		glm::vec4 Rain{0.0f, -1.0f, 0.0f, 0.0f};
		// x the film and y the standing water of an exposed surface with no
		// state of its own, z one map texel (0 without a map), w map depth
		// units per metre.
		glm::vec4 RainState{0.0f};
		// The draw's `SurfaceWetness`: porosity, bead, 0 without a state image and
		// else 1 more than its `AgeTime`, UDIM tiles.
		glm::vec4 Wetness{-1.0f, 0.5f, 0.0f, 1.0f};
		// Where a mirror's picture sits in the texture bound as its surface
		// map, in UV: x, y the top-left corner, z, w the size. The whole
		// texture unless the picture is a cell of a capture atlas page.
		glm::vec4 SurfaceRect{0.0f, 0.0f, 1.0f, 1.0f};
		// x: how far light bleeds. y: how much the grains flash. z: grains across one
		// copy of the maps. w: whether a scatter map is bound at 11. See `light-scatter.glsl`.
		glm::vec4 Scatter{0.0f, 0.0f, 512.0f, 0.0f};
		// The fluid of its `SurfaceWetness`, fresh and aged: rgb what shows through it, a
		// how smooth it is.
		//@{
		glm::vec4 FreshFluid{1.0f};
		glm::vec4 AgedFluid{1.0f};
		//@}
	};
	static_assert(offsetof(LightingUniforms, Scatter) == 592, "the offset `gbuffer.frag` states");

	// What a surface's own `Vertex` reads, as `engine-vertex.glsl` declares it: its
	// material's values, the clock and the wind.
	struct VertexValues {
		glm::vec4 Parameters[4]{};
		// x: which of the values were set.
		glm::vec4 ParameterState{0.0f};
		// x: seconds. y, z: the wind along x and z, in metres a second. w: the layer of a
		// shelled surface, or what `RaiseFin` in fin-corner.glsl reads of its fins.
		glm::vec4 View{0.0f};
		bool operator==(const VertexValues &) const = default;
	};
	static_assert(sizeof(VertexValues) == 96, "twenty-four words in motion-rows.glsl");

	// The same for the stages of fins, which draw the pieces of a scattered surface too.
	struct PieceValues {
		VertexValues Values;
		// x: the first point of the kind drawn. y: how many there are. z: how many quads the draw has
		// for each, `ScatterShapes::SLICES` slices in one, or 0 for a coat without pieces. w: how far round
		// from the silhouette the quads that stand up reach, 0 to 1.
		glm::vec4 Pieces{0.0f};
		// x: slices of a piece as tall as the coat, a metre away. y: the most such a piece gets. z: how
		// far off a piece is told apart, metres. w: the power that spaces the slices.
		glm::vec4 Sight{0.0f};
		// x: how tall the coat is, metres. yzw: `ScatterStack::Surface` of the kind drawn.
		glm::vec4 Coat{0.0f};
	};
	static_assert(sizeof(PieceValues) == 144, "the block of a fin in engine-vertex.glsl");

	struct ShadowUniforms {
		glm::vec4 Material{1.0f, 0.0f, 0.0f, 0.0f};
		// xyz the flipbook cell, w the UDIM tile as in `LightingUniforms`.
		glm::vec4 Flipbook{1.0f, 0.0f, 0.0f, 0.0f};
	};

	// Shared by the default graph's fullscreen passes. One block keeps the
	// camera and authored Lighting state identical from depth reconstruction
	// through ambient occlusion and deferred shading.
	// What `grid.frag` reads. Its own block rather than a corner of
	// `PbrUniforms`, because the grid is an editor's furniture and the PBR
	// block is the lighting contract every authored post shader compiles
	// against - widening that to carry a grid colour would put a studio
	// preference in a file a game ships.
	struct GridUniforms {
		PassClip ViewProjection;
		PassUnclip InverseViewProjection;
		glm::vec4 Eye{};

		// x: studs between thin lines. y: cells to a heavy one. z: the
		// studs at which it has faded out. w: overall strength.
		glm::vec4 Params{};
		glm::vec4 Offset{};

		glm::vec4 Colour{};
		glm::vec4 AxisX{};
		glm::vec4 AxisZ{};
	};

	// The bodies of water that grains lie quiet in, `ScatterAt` in deferred-lighting.glsl: those that
	// look largest from the eye. A row without depth ends them.
	struct QuietWater {
		static constexpr size_t MOST = 8;
		struct Body {
			// The middle of the surface at rest, and metres to the bed.
			glm::vec4 Place{0.0f};
			// Its X axis over X and Z and then its Z axis, each over half the size that way. A
			// round body has a negative depth.
			glm::vec4 Axes{0.0f};
		};
		Body Bodies[MOST]{};
	};

	struct PbrUniforms {
		PassUnclip InverseViewProjection;
		glm::mat4 LightViewProjection{1.0f};
		glm::vec4 Planes{};
		glm::vec4 Target{};
		glm::vec4 Direction{};
		// w: `Lighting.MicroShadows`.
		glm::vec4 Ambient{};
		// w: `SeaHeight`.
		glm::vec4 OutdoorAmbient{};
		// w: `Lighting.ContactShadowLength`.
		glm::vec4 Direct{};
		glm::vec4 Eye{};
		// Dot with a homogeneous world point gives its axial camera depth.
		glm::vec4 CameraDepth{};
		glm::vec4 FogColour{};
		// xy: where the fog starts and ends. zw: `LensMiddle`.
		glm::vec4 Fog{};
		glm::vec4 Shadow{};
		CrownFrame Crowns;

		// The local participating media selected from the scene. Each entry is
		// eight vec4 values so the CPU and GLSL layouts remain explicit and the
		// volume node can sample an oriented box without reading scene state.
		struct VolumeUniform {
			glm::vec4 Origin{};
			glm::vec4 AxisX{};
			glm::vec4 AxisY{};
			glm::vec4 AxisZ{};
			glm::vec4 ColourDensity{};
			glm::vec4 ExtinctionNoise{};
			glm::vec4 Steps{};
			// x: how far light spreads, 0 to 1.
			glm::vec4 Scatter{};
		};
		VolumeUniform Volumes[scene::MAX_SCENE_VOLUMES]{};
		glm::vec4 VolumeCount{};
		glm::vec4 CloudMinimumNodeCount{};
		glm::vec4 CloudSizeDepth{};
		glm::vec4 CloudCentreEnabled{};
		// `LampGlow`: the corner of its first cell and how wide a cell is, zero without one, and
		// then the cells along each axis.
		//@{
		glm::vec4 GlowMinimum{};
		glm::vec4 GlowCells{};
		//@}
		QuietWater Quiet{};
	};
	static_assert(sizeof(PbrUniforms) <= 4096);
	// `Unused` in deferred-lighting.glsl.
	static_assert(offsetof(PbrUniforms, Quiet) - offsetof(PbrUniforms, Volumes) == 134 * sizeof(glm::vec4));

	// `LensMiddle` of `projection.glsl`: where in clip coordinates straight ahead is seen. The
	// matrix holds it exactly, while the inverse loses it beside the eye's place.
	glm::vec2 LensMiddle(const glm::mat4 &viewProjection);

	// Where the pixels of a picture look, for a pass that a script wrote. The ray of a pixel starts
	// at `Start` and runs along `Direction`, each of them [0] + u * [1] + v * [2] for a UV from the
	// top left. A lens has one start for all pixels, and parallel rays have one direction.
	struct PassRays {
		glm::vec4 Start[3]{};
		glm::vec4 Direction[3]{};
		// The camera's own place, also where parallel rays do not start.
		glm::vec4 Eye{};
	};

	// The rays of a camera's matrix. `eye` is the camera's place, which the matrix alone tells too
	// coarsely far from the origin.
	PassRays PassRaysOf(const glm::mat4 &viewProjection, const glm::vec3 &eye);

	// The sky and weather fallback pass block: `ClipToEye`, `ClipToScene`, the
	// PbrUniforms members from Planes through Crowns, then the resolved StarsEffect
	// and AuroraEffect.
	//
	// The two matrices differ only for a view with parallel rays. Its scene has no
	// vanishing point, and its sky is seen through the camera's field of view.
	struct SkyUniforms {
		PassUnclip ClipToEye;
		PassUnclip ClipToScene;
		glm::vec4 Planes{};
		glm::vec4 Target{};
		glm::vec4 Direction{};
		glm::vec4 Ambient{};
		glm::vec4 OutdoorAmbient{};
		glm::vec4 Direct{};
		glm::vec4 Eye{};
		glm::vec4 CameraDepth{};
		glm::vec4 FogColour{};
		glm::vec4 Fog{};
		glm::vec4 Shadow{};
		CrownFrame Crowns;

		// x: density, y: radius in screen pixels, z: brightness, w: seed bits.
		glm::vec4 StarShape{};
		// rgb: base tint, w: colour variation.
		glm::vec4 StarColour{};
		// x: twinkle, y: horizon fade (sine of elevation), z: seconds, w: enabled.
		glm::vec4 StarMotion{};
		// rgb: light of the aurora's lower edge, w: brightness, zero for none.
		glm::vec4 AuroraFoot{};
		// rgb: light of its top, w: how much of the sky it covers.
		glm::vec4 AuroraCrown{};
		// x: seconds at the aurora's own speed, y: where its layout starts.
		glm::vec4 AuroraMotion{};
	};
	static_assert(offsetof(SkyUniforms, StarShape) == offsetof(PbrUniforms, Volumes));
	static_assert(offsetof(SkyUniforms, Crowns) == offsetof(PbrUniforms, Crowns));

	// The sky pass uniforms for one view: `pass` supplies the shared members and
	// `lighting` the stars and the aurora. One that is off leaves its switch at zero,
	// and the shader then skips its loop entirely.
	SkyUniforms SkyUniformsOf(
		const PbrUniforms &pass,
		const PassUnclip &clipToEye,
		const scene::StarsEffect &stars,
		const scene::AuroraEffect &aurora,
		double seconds
	);

	// The built-in bloom and tone-map passes share these controls. This stays
	// separate from PbrUniforms because authored post-process shaders have a
	// stable one-sampler, no-uniform contract.
	struct BloomUniforms {
		// x: bloom intensity, y: HDR threshold, z: filter radius in pixels.
		glm::vec4 Settings{};
		// xy: target size, zw: one target pixel in UV space.
		glm::vec4 Target{};
	};

	// Built-in post-process controls. Both passes use their own vec4 slots so
	// shader layouts remain explicit and the two effects can evolve separately.
	struct LightingEffectsUniforms {
		// x: depth-of-field intensity, y: focus distance, z: focus range, w: radius in pixels.
		glm::vec4 DepthOfField{};
		// x: god-ray intensity, y: HDR threshold, z: ray radius in pixels, w: projected-sun visibility.
		glm::vec4 GodRays{};
		// xy: projected sun UV, zw: one target pixel in UV space.
		glm::vec4 Target{};
	};

	// The two camera transforms that define the bounded reprojection capture.
	// Object transforms are deliberately absent: this pass reports camera motion
	// over the current visible opaque or masked depth only.
	struct CameraMotionUniforms {
		PassUnclip InverseViewProjection;
		glm::mat4 PreviousViewProjection{1.0f};
		glm::vec4 Target{};
	};

	// Fixed fragment data for one bounded group of world-space image lenses.
	// Scene colour and linear depth are always the first two sampler slots; a
	// lens program gets no route to any other resource or render target.
	struct LensPassUniforms {
		PassClip ViewProjection;
		PassUnclip InverseViewProjection;
		glm::vec4 Target{};
		glm::vec4 Eye{};
		// x: seconds, y: lens count.
		glm::vec4 TimeCount{};

		struct LensUniform {
			glm::vec4 CentreRadius{};
			glm::vec4 AxisXInner{};
			glm::vec4 AxisYFalloff{};
			glm::vec4 AxisZStrength{};
			// x: spin, y: priority, z: `PackLensColour` tint, w: unused.
			glm::vec4 SpinPriority{};
		};
		LensUniform Lenses[scene::MAX_SCENE_SHADER_LENSES]{};
		// Appended after the fixed lens array so existing lens programs retain
		// their six-member prefix and their lens-array offset.
		glm::vec4 CameraDepth{};
	};

	// A lens tint as the exact integer 0xRRGGBB held in one float. 24 bits fit a
	// float's mantissa, so the shader's `LensColour` recovers every channel.
	inline float PackLensColour(const core::Color3 &colour) {
		const auto channel = [](float value) {
			return static_cast<uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
		};
		return static_cast<float>(channel(colour.R) << 16 | channel(colour.G) << 8 | channel(colour.B));
	}

	// Slot zero for an authored raster shader or an authored compute node whose
	// `uniforms` parameter is `view`. Target is width, height and reciprocals.
	// View is animation seconds, field of view, aspect and resident instance
	// count. Inputs remain sampler slots in the order the node declares them.
	struct GraphPassUniforms {
		glm::mat4 ViewProjection{1.0f};
		glm::mat4 InverseViewProjection{1.0f};
		glm::vec4 Target{};
		glm::vec4 View{};
		glm::vec4 Eye{};
		glm::vec4 CameraDepth{};

		// x: device-supported bits. y: defaults after world policy.
		// z/w: camera enable and disable masks. A shader applies the instance
		// masks last, preserving authored instance precedence entirely on GPU.
		glm::uvec4 RenderFeatures{};

		// Built-in compositor settings. Custom authored shaders may use these as
		// three generic vec4 values after the stable view prefix.
		glm::vec4 Parameters[3]{};
	};

	// The authored `Beams` block's array length.
	constexpr uint32_t MAX_PORTAL_BEAMS = 6;

	// The sun's wide maps, side by side in one atlas bound at the authored `beamMap`
	// slot. Each is a square of `SUN_CASCADE_TILES` tiles of `SUN_CASCADE_RESOLUTION`
	// texels a side.
	constexpr uint32_t SUN_CASCADE_TILES = 2;
	constexpr uint32_t SUN_CASCADE_RESOLUTION = 1024;

	// How far around the eye the middle map of the sun reaches, in metres. A texel of it
	// is then about one, so a tree or a house still has a shape. A world that is not
	// wider than twice this has texels as fine in its far map, and no middle one.
	constexpr float SUN_MIDDLE_REACH = 1000.0f;
	// Woods that cast further than that have a map of their own, the outer one, where the
	// texels of the far map are this many times as wide as its own would be.
	constexpr float SUN_OUTER_GAIN = 1.5f;
	// The steps in which what those maps show follows the eye, in metres, so that they can
	// be kept while it walks about. Far less than the band in which the middle map gives
	// way to the far one.
	constexpr float SUN_WIDE_STEP = 8.0f;
	inline core::Vector3 SunWideStand(const core::Vector3 &eye) {
		const auto step = [](float metres) { return std::round(metres / SUN_WIDE_STEP) * SUN_WIDE_STEP; };
		return {step(eye.X), step(eye.Y), step(eye.Z)};
	}
	// The steps in which a map of plants that cast as far as `distance` follows the eye. The more
	// there is to draw into it, the longer it is kept.
	inline float SunPlantStep(float distance) {
		return SUN_WIDE_STEP * std::max(std::floor(distance / 512.0f), 1.0f);
	}
	// Where such a map stands. Longer steps are taken elsewhere than those of `SunWideStand`, so
	// that somebody who walks seldom has two maps drawn in one frame.
	inline core::Vector3 SunPlantStand(const core::Vector3 &eye, float distance) {
		const float length = SunPlantStep(distance);
		const float aside = length > SUN_WIDE_STEP ? 0.25f * SUN_WIDE_STEP : 0.0f;
		const auto step = [&](float metres) {
			return std::round((metres - aside) / length) * length + aside;
		};
		return {step(eye.X), step(eye.Y), step(eye.Z)};
	}

	// The side of a texel of one of the sun's maps, in metres.
	inline float SunTexel(const glm::mat4 &light, uint32_t texels) {
		return 2.0f / (glm::length(glm::vec3(light[0][0], light[1][0], light[2][0])) * float(texels));
	}

	// What the sun's maps of a view are fitted around.
	struct SunPlace {
		// `PreparedView::Focus`, the eye that measures detail, and the camera.
		core::Vector3 Focus, Eye, Camera;

		// Whether a wide map around the one is another than around the other.
		bool StepsFrom(const SunPlace &other) const {
			return SunWideStand(Focus) != SunWideStand(other.Focus) ||
				   SunWideStand(Eye) != SunWideStand(other.Eye);
		}
		// Whether the two are no more than one step apart on every axis.
		bool IsBeside(const SunPlace &other) const {
			const auto beside = [](const core::Vector3 &a, const core::Vector3 &b) {
				const core::Vector3 apart = SunWideStand(a) - SunWideStand(b);
				return std::max({std::abs(apart.X), std::abs(apart.Y), std::abs(apart.Z)}) <= SUN_WIDE_STEP;
			};
			return beside(Focus, other.Focus) && beside(Eye, other.Eye) && beside(Camera, other.Camera);
		}
	};

	// The shadow atlas block every lit pass binds. Authored shaders declare this
	// layout, so the portal fields remain: `Light`, `Back`, `Plane` and `Region` hold the
	// rows of `engine-place.glsl` and `engine-air.glsl`, see `PutPlace`, and `Count` is
	// always zero.
	struct BeamUniforms {
		glm::mat4 Light[MAX_PORTAL_BEAMS];
		glm::mat4 Back[MAX_PORTAL_BEAMS];
		glm::vec4 Plane[MAX_PORTAL_BEAMS];
		glm::vec4 Region[MAX_PORTAL_BEAMS];
		glm::vec4 Count{0.0f, 0.0f, 0.0f, 0.0f};

		// The far sun cascade's view-projection. See `SunCascade`.
		glm::mat4 SunFar{1.0f};

		// Where the far cascade sits in the atlas: xy the scale, zw the offset.
		glm::vec4 SunFarRegion{0.0f, 0.0f, 0.0f, 0.0f};

		// x: 1 while the main map is the near cascade and `SunFar` covers the
		// rest of the world. y: one texel of a wide map in its own 0..1 coordinates.
		// z: 1 while `SunMiddle` is live.
		glm::vec4 SunCascade{0.0f, 0.0f, 0.0f, 0.0f};

		// The middle map, between the near one and the far one, and where it sits.
		glm::mat4 SunMiddle{1.0f};
		glm::vec4 SunMiddleRegion{0.0f, 0.0f, 0.0f, 0.0f};

		// The map of far woods, between that and the far one, and where it sits: a scale of
		// zero while there is none.
		glm::mat4 SunOuter{1.0f};
		glm::vec4 SunOuterRegion{0.0f, 0.0f, 0.0f, 0.0f};

		// The map with small texels close round the eye, which is read before all others, and
		// where it sits: a scale of zero while there is none.
		glm::mat4 SunFine{1.0f};
		glm::vec4 SunFineRegion{0.0f, 0.0f, 0.0f, 0.0f};
	};

	// How many indirect draw arguments one slot-run emits: one per non-empty
	// material range, or one for a mesh drawn whole. `DrawSlots`' emit skips an
	// empty range without advancing its argument index, so anything walking
	// the arguments has to count the same way or drift one entry per empty
	// range and draw with a neighbour's geometry.
	inline uint32_t DrawArgumentCount(const MeshEntry &mesh) {
		if (mesh.DrawnWhole()) {
			return mesh.Whole.IndexCount > 0 ? 1u : 0u;
		}
		uint32_t entries = 0;
		for (const MeshRange &range : mesh.Runs) {
			entries += range.IndexCount > 0 ? 1u : 0u;
		}
		return entries;
	}

	// Mix renderer-owned view data into the scene signature.
	inline uint64_t MixFloat(uint64_t hash, float value) {
		uint32_t bits = 0;
		std::memcpy(&bits, &value, sizeof(bits));
		return scene::MixSignature(hash, bits);
	}

	// Whether a surface's rate cap has elapsed.
	//
	// **Three ways to be uncapped, and all three are "yes" rather than
	// "no".** A rate of zero is the documented way to ask for every frame; a
	// negative one is a script that computed something silly, and answering
	// "never draw again" to that would be a surface that goes black for a
	// mistake nothing reports; and a clock that has not advanced - a host
	// that never calls `SetAnimationTime`, or a paused one - would otherwise
	// freeze every capped surface in the world after its first frame.
	//
	// The bias is the same one culling takes: when the answer is not
	// certain, do the work. A surface drawn too often costs a pass, and one
	// skipped wrongly is a frozen picture nobody can explain.
	//
	// @param drawn When the slot last drew, or negative for never.
	// @param fps   The cap, or zero for none.
	// @param now   The frame clock.
	inline bool DueToDraw(double drawn, float fps, double now) {
		if (!(fps > 0.0f) || drawn < 0.0 || !(now > drawn)) {
			return true;
		}
		return now - drawn >= 1.0 / static_cast<double>(fps);
	}

	inline uint64_t MixMatrix(uint64_t hash, const glm::mat4 &matrix) {
		for (int column = 0; column < 4; column++) {
			for (int row = 0; row < 4; row++) {
				hash = MixFloat(hash, matrix[column][row]);
			}
		}
		return hash;
	}

	// The one directional light this pipeline has.
	//
	// One directional light; shadow fitting and shading share its direction.
	// **`scene::SUN_DIRECTION`, converted rather than repeated**, so there is
	// one spelling of the default sun.
	//
	// **The default, and no longer the answer.** `Renderer::SetSun` is what a
	// host calls with the world's `scene::Sun`, and a host that never calls it
	// draws with exactly what this engine has always drawn with.
	constexpr glm::vec3 SUN_DIRECTION{scene::SUN_DIRECTION.X, scene::SUN_DIRECTION.Y, scene::SUN_DIRECTION.Z};
	constexpr glm::vec4 SUN_AMBIENT{scene::SUN_AMBIENT.R, scene::SUN_AMBIENT.G, scene::SUN_AMBIENT.B, 1.0f};

	// Measured shadow-map resolution for the current scene scale.
	constexpr uint32_t SHADOW_RESOLUTION = 2048;

	// Measured resize threshold; keeps targets stable during viewport drags.
	constexpr uint32_t SCENE_TARGET_BLOCK = 64;

	// Frames a scene target may stay bigger than one unchanged wanted size
	// before it is replaced by one that fits. A panel being dragged changes the
	// size every frame and keeps its texture; a layout that has settled, such
	// as Studio's first frames at window size before its panels open, stops
	// paying for the pixels it no longer draws, and for every per-view target
	// sized from it.
	constexpr uint32_t SCENE_TARGET_SETTLE_FRAMES = 30;

	// Rounds up to the next whole block, saturating rather than wrapping.
	//
	// @param block `Impl::TargetBlock`.
	inline uint32_t BlockUp(uint32_t value, uint32_t block) {
		if (value > UINT32_MAX - (block - 1)) {
			return value;
		}
		return ((value + block - 1) / block) * block;
	}

	// The one depth format every depth texture and every pipeline depth target
	// uses, chosen once at startup. Stored in `Impl::DepthFormat`.
	//
	// Most precision first. The shadow pass compares depths across a whole
	// scene, so the extra bits are worth asking for, and D16_UNORM is the
	// fallback rather than the preference because a sixteen-bit shadow map
	// stair-steps on a large world. No pass reads or tests stencil, so no
	// stencil format is asked for: AMD Vulkan drivers expose no
	// D24_UNORM_S8_UINT, and the depth formats below exist everywhere.
	//
	// @param supports Whether the device accepts a format as a sampled depth
	// target.
	// @return D32_FLOAT, else D24_UNORM, else D16_UNORM, which SDL guarantees.
	template <typename Supports> SDL_GPUTextureFormat ChooseDepthFormat(Supports &&supports) {
		if (supports(SDL_GPU_TEXTUREFORMAT_D32_FLOAT)) {
			return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		}
		if (supports(SDL_GPU_TEXTUREFORMAT_D24_UNORM)) {
			return SDL_GPU_TEXTUREFORMAT_D24_UNORM;
		}
		return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
	}

	// The device format the renderer allocates a graph format in.
	//
	// `D24S8` is the scene depth a graph declares, so it allocates in
	// `sceneDepth`, the renderer's `ChooseDepthFormat` result, and matches the
	// pipelines that draw into it on every device.
	//
	// @param format The graph format.
	// @param sceneDepth The renderer's chosen depth format.
	// @return The SDL format, or `SDL_GPU_TEXTUREFORMAT_INVALID` for none.
	inline SDL_GPUTextureFormat DeviceFormat(graph::ResourceFormat format, SDL_GPUTextureFormat sceneDepth) {
		switch (format) {
		case graph::ResourceFormat::R8:
			return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		case graph::ResourceFormat::RG8:
			return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
		case graph::ResourceFormat::RGBA8:
			return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		case graph::ResourceFormat::RGBA8_SRGB:
			return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
		case graph::ResourceFormat::RGB10A2:
			return SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;
		case graph::ResourceFormat::RG11B10F:
			return SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
		case graph::ResourceFormat::R16F:
			return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
		case graph::ResourceFormat::RG16F:
			return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
		case graph::ResourceFormat::RGBA32F:
			return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		case graph::ResourceFormat::RGBA16F:
			return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		case graph::ResourceFormat::R32F:
			return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		case graph::ResourceFormat::R32U:
			return SDL_GPU_TEXTUREFORMAT_R32_UINT;
		case graph::ResourceFormat::RG32F:
			return SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
		case graph::ResourceFormat::D24S8:
			return sceneDepth;
		case graph::ResourceFormat::D32F:
			return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
		case graph::ResourceFormat::BC1_SRGB:
			return SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB;
		case graph::ResourceFormat::BC3:
			return SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
		case graph::ResourceFormat::BC5:
			return SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM;
		case graph::ResourceFormat::BC7_SRGB:
			return SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB;
		case graph::ResourceFormat::R16:
			return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
		case graph::ResourceFormat::RG16:
			return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
		case graph::ResourceFormat::RGBA16:
			return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
		case graph::ResourceFormat::R8_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R8_SNORM;
		case graph::ResourceFormat::RG8_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R8G8_SNORM;
		case graph::ResourceFormat::RGBA8_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM;
		case graph::ResourceFormat::R16_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R16_SNORM;
		case graph::ResourceFormat::RG16_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R16G16_SNORM;
		case graph::ResourceFormat::RGBA16_SNORM:
			return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_SNORM;
		case graph::ResourceFormat::R8U:
			return SDL_GPU_TEXTUREFORMAT_R8_UINT;
		case graph::ResourceFormat::RG8U:
			return SDL_GPU_TEXTUREFORMAT_R8G8_UINT;
		case graph::ResourceFormat::RGBA8U:
			return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT;
		case graph::ResourceFormat::R16U:
			return SDL_GPU_TEXTUREFORMAT_R16_UINT;
		case graph::ResourceFormat::RG16U:
			return SDL_GPU_TEXTUREFORMAT_R16G16_UINT;
		case graph::ResourceFormat::RGBA16U:
			return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UINT;
		case graph::ResourceFormat::RG32U:
			return SDL_GPU_TEXTUREFORMAT_R32G32_UINT;
		case graph::ResourceFormat::RGBA32U:
			return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_UINT;
		case graph::ResourceFormat::R8I:
			return SDL_GPU_TEXTUREFORMAT_R8_INT;
		case graph::ResourceFormat::RG8I:
			return SDL_GPU_TEXTUREFORMAT_R8G8_INT;
		case graph::ResourceFormat::RGBA8I:
			return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_INT;
		case graph::ResourceFormat::R16I:
			return SDL_GPU_TEXTUREFORMAT_R16_INT;
		case graph::ResourceFormat::RG16I:
			return SDL_GPU_TEXTUREFORMAT_R16G16_INT;
		case graph::ResourceFormat::RGBA16I:
			return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_INT;
		case graph::ResourceFormat::R32I:
			return SDL_GPU_TEXTUREFORMAT_R32_INT;
		case graph::ResourceFormat::RG32I:
			return SDL_GPU_TEXTUREFORMAT_R32G32_INT;
		case graph::ResourceFormat::RGBA32I:
			return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_INT;
		case graph::ResourceFormat::D16:
			return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
		}
		return SDL_GPU_TEXTUREFORMAT_INVALID;
	}
}
