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
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <vector>

namespace engine::render {

	struct FrameUniforms {
		glm::mat4 ViewProjection;

		// Matches the matrix used by the shadow pass.
		glm::mat4 LightViewProjection;

		// Surface-camera projection, or identity for ordinary geometry.
		glm::mat4 SurfaceViewProjection;
	};

	// How many portal mouths may project their light field into one view.
	//
	// **Two receiver fields, not one pair, and it is the prototype's budget.**
	// Each is a sampler binding and four vec4s in `PbrUniforms`, both spelled out
	// in `deferred-lighting.glsl`, and five vec4s in `LightUniforms`, spelled out
	// in `surface-shading.glsl` - the counts move together. Candidates rank by
	// receiver influence first, then projected coverage, so nearest mouths do not
	// automatically win.
	constexpr size_t MAX_SEAM_LIGHTS = 2;

	// How many fields one frame captures: the eye's own `MAX_SEAM_LIGHTS`, and as
	// many again for rooms only a portal or mirror picture shows. A lamp shining
	// into a hole lights the far room in the picture of it as well as when the
	// eye stands there, at the cost of at most two more small captures.
	constexpr size_t MAX_SEAM_LIGHT_CAPTURES = 2 * MAX_SEAM_LIGHTS;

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

		// rgb: colour times brightness.
		glm::vec4 Colour[MAX_SCENE_LIGHTS]{};

		// xyz: spot direction. w: cone cosine, or -1 for a point light.
		glm::vec4 Direction[MAX_SCENE_LIGHTS]{};

		// x: how many are in use.
		glm::vec4 Count{0.0f, 0.0f, 0.0f, 0.0f};

		// The seam light fields a capture pass projects, laid out as
		// `PbrUniforms` carries them, plus each field's cell in the atlas the
		// pass binds at the surface slot: xy the first texel centre, zw the
		// extent, in atlas UV. Zero outside capture passes, which leaves every
		// other pass unlit by them.
		glm::vec4 SeamCentre[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamOutward[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamFirst[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamSecond[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamAtlas[MAX_SEAM_LIGHTS]{};
	};

	// The particle shadow atlas: one 256-texel tile per cube face (columns)
	// and light row (rows), so camera-facing particles can test every
	// shadow-casting local light. `medium-lighting.glsl` rebuilds each face's
	// projection from the light row and `Near`, so no matrices are uploaded.
	inline constexpr uint32_t PARTICLE_SHADOW_TILE = 256;
	struct ParticleShadowUniforms {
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
			out.Colour[index] = glm::vec4{light.Colour.R, light.Colour.G, light.Colour.B, 0.0f};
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
		// z: encode radiance for a display attachment. w: unused.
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

		// The half-space this draw keeps: xyz a unit world normal, w the offset
		// along it. A zero normal keeps everything, which is every draw in a
		// world with no portal in it.
		//
		// **Written by `DrawSlots` from the slot's own plane**, like the flipbook
		// cell and unlike the fields the caller sets, because the run it belongs
		// to is chosen by that plane - a caller passing one here would be
		// overwritten by the slot's.
		glm::vec4 SeamPlane{0.0f, 0.0f, 0.0f, 0.0f};
		// Finite portal aperture axes and ownership mode. Mode zero preserves the
		// legacy plane cut; one is the source complement and two is the mapped
		// destination interior.
		glm::vec4 SeamFirst{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 SeamSecond{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 SeamCentre{0.0f, 0.0f, 0.0f, 0.0f};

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
		// x: dielectric IOR, y: surface thickness in metres.
		glm::vec4 Transmission{1.5f, 0.0f, 0.0f, 0.0f};
		// Appended after the established material prefix for native forward sunlight.
		WeatherShadowLightingUniforms CloudShadow;
		// What an authored shader declared (`scene::MaterialLayout`): sixteen
		// floats, then x the mask of those set, y and z whether texture 0 and 1
		// are bound.
		glm::vec4 Parameters[4]{};
		glm::vec4 ParameterState{0.0f};
	};

	struct ShadowUniforms {
		glm::vec4 Plane{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 SeamFirst{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 SeamSecond{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 SeamCentre{0.0f, 0.0f, 0.0f, 0.0f};
		glm::vec4 Material{1.0f, 0.0f, 0.0f, 0.0f};
		// xyz the flipbook cell, w the UDIM tile as in `LightingUniforms`.
		glm::vec4 Flipbook{1.0f, 0.0f, 0.0f, 0.0f};
	};

	// Each mouth needs a capture for both receiver half-spaces. The final pass
	// still binds only `MAX_SEAM_LIGHTS` fields, after choosing the side that can
	// reach the current view.
	constexpr size_t SEAM_LIGHT_SIDES = 2;
	constexpr size_t MAX_SEAM_LIGHT_TARGETS = scene::MAX_SURFACES * SEAM_LIGHT_SIDES;

	// The side of one seam light-field capture, in texels.
	//
	// Small on purpose: the capture is read back as a pool of light on the
	// floor, low-frequency by the time the spread and the falloff have been
	// applied, and 128 keeps a pair of captures cheaper than one shadow
	// cascade.
	constexpr uint32_t SEAM_LIGHT_RESOLUTION = 128;

	// Shared by the default graph's fullscreen passes. One block keeps the
	// camera and authored Lighting state identical from depth reconstruction
	// through ambient occlusion and deferred shading.
	// What `grid.frag` reads. Its own block rather than a corner of
	// `PbrUniforms`, because the grid is an editor's furniture and the PBR
	// block is the lighting contract every authored post shader compiles
	// against - widening that to carry a grid colour would put a studio
	// preference in a file a game ships.
	struct GridUniforms {
		glm::mat4 ViewProjection{1.0f};
		glm::mat4 InverseViewProjection{1.0f};
		glm::vec4 Eye{};

		// x: studs between thin lines. y: cells to a heavy one. z: the
		// studs at which it has faded out. w: overall strength.
		glm::vec4 Params{};
		glm::vec4 Offset{};

		glm::vec4 Colour{};
		glm::vec4 AxisX{};
		glm::vec4 AxisZ{};
	};

	struct PbrUniforms {
		glm::mat4 InverseViewProjection{1.0f};
		glm::mat4 LightViewProjection{1.0f};
		glm::vec4 Planes{};
		glm::vec4 Target{};
		glm::vec4 Direction{};
		glm::vec4 Ambient{};
		glm::vec4 OutdoorAmbient{};
		glm::vec4 Direct{};
		glm::vec4 Eye{};
		// Dot with a homogeneous world point gives its axial camera depth.
		glm::vec4 CameraDepth{};
		glm::vec4 FogColour{};
		glm::vec4 Fog{};
		glm::vec4 Shadow{};

		// The seam light projectors - see the matching `SeamCentre` block in
		// `deferred-lighting.frag`. `Centre.w` is the live flag, `Outward.w`
		// the spill range; zeroed slots project nothing, so a frame with no
		// portals pays two dot products per pixel and no texture taps.
		//@{
		glm::vec4 SeamCentre[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamOutward[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamFirst[MAX_SEAM_LIGHTS]{};
		glm::vec4 SeamSecond[MAX_SEAM_LIGHTS]{};
		//@}

		// The local participating media selected from the scene. Each entry is
		// seven vec4 values so the CPU and GLSL layouts remain explicit and the
		// volume node can sample an oriented box without reading scene state.
		struct VolumeUniform {
			glm::vec4 Origin{};
			glm::vec4 AxisX{};
			glm::vec4 AxisY{};
			glm::vec4 AxisZ{};
			glm::vec4 ColourDensity{};
			glm::vec4 ExtinctionNoise{};
			glm::vec4 Steps{};
		};
		VolumeUniform Volumes[scene::MAX_SCENE_VOLUMES]{};
		glm::vec4 VolumeCount{};
		glm::vec4 CloudMinimumNodeCount{};
		glm::vec4 CloudSizeDepth{};
		glm::vec4 CloudCentreEnabled{};
	};

	// The sky pass block: the leading PbrUniforms members through Shadow, then
	// the resolved StarsEffect. `SkyUniformsOf` copies the shared prefix.
	struct SkyUniforms {
		glm::mat4 InverseViewProjection{1.0f};
		glm::mat4 LightViewProjection{1.0f};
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

		// x: density, y: radius in screen pixels, z: brightness, w: seed bits.
		glm::vec4 StarShape{};
		// rgb: base tint, w: colour variation.
		glm::vec4 StarColour{};
		// x: twinkle, y: horizon fade (sine of elevation), z: seconds, w: enabled.
		glm::vec4 StarMotion{};
	};
	static_assert(offsetof(SkyUniforms, StarShape) == offsetof(PbrUniforms, SeamCentre));
	static_assert(offsetof(SkyUniforms, Shadow) == offsetof(PbrUniforms, Shadow));

	// The sky pass uniforms for one view: `pass` supplies the shared prefix and
	// `stars` the star field. A disabled field leaves StarMotion.w at zero, and
	// the shader then skips the star loop entirely.
	SkyUniforms SkyUniformsOf(const PbrUniforms &pass, const scene::StarsEffect &stars, double seconds);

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
		glm::mat4 InverseViewProjection{1.0f};
		glm::mat4 PreviousViewProjection{1.0f};
		glm::vec4 Target{};
	};

	// Fixed fragment data for one bounded group of world-space image lenses.
	// Scene colour and linear depth are always the first two sampler slots; a
	// lens program gets no route to any other resource or render target.
	struct LensPassUniforms {
		glm::mat4 ViewProjection{1.0f};
		glm::mat4 InverseViewProjection{1.0f};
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

	// Six Tunnels mouths fit in one 2x3 atlas. Every fragment tests every live
	// beam, so this remains a hard per-pixel budget; larger scenes choose the
	// beams whose volumes reach visible receivers.
	constexpr uint32_t MAX_PORTAL_BEAMS = 6;
	constexpr uint32_t PORTAL_BEAM_COLUMNS = 2;
	constexpr uint32_t PORTAL_BEAM_ROWS = 3;
	constexpr uint32_t PORTAL_BEAM_RESOLUTION = 1024;

	// The far sun cascade shares the beam atlas, as a two-by-two tile block below
	// the beams, so every pass that reads beams reads it with no new sampler.
	constexpr uint32_t SUN_CASCADE_TILES = 2;
	constexpr uint32_t BEAM_ATLAS_ROWS = PORTAL_BEAM_ROWS + SUN_CASCADE_TILES;
	static_assert(SUN_CASCADE_TILES == PORTAL_BEAM_COLUMNS);

	// What `opaque.frag` needs to look a fragment up in one hole's beam.
	//
	// **Two matrices and a plane per beam, and the second matrix is the
	// surprising one.** The casters are left in the near room and the
	// *receiver* is mapped back to it - see `docs/retired/NON-EUCLIDEAN.md` Part V.3 -
	// so a far-side fragment goes through `Back` before it goes through
	// `Light`, and the plane is what says it was on the far side to begin
	// with.
	struct BeamUniforms {
		// The beam's own view-projection, in the near room's coordinates.
		glm::mat4 Light[MAX_PORTAL_BEAMS];

		// The far side back to the near one: the partner pane's own warp,
		// which is this pane's exact inverse.
		glm::mat4 Back[MAX_PORTAL_BEAMS];

		// The near pane's plane, as xyz normal and w offset. A mapped
		// fragment on the wrong side of it is in the near room already and
		// is shadowed by the world map rather than by this.
		glm::vec4 Plane[MAX_PORTAL_BEAMS];

		// Where this beam sits in the atlas: xy the scale, zw the offset.
		glm::vec4 Region[MAX_PORTAL_BEAMS];

		// x: how many beam slots are in use.
		glm::vec4 Count{0.0f, 0.0f, 0.0f, 0.0f};

		// The far sun cascade's view-projection. See `SunCascade`.
		glm::mat4 SunFar{1.0f};

		// Where the far cascade sits in the atlas: xy the scale, zw the offset.
		glm::vec4 SunFarRegion{0.0f, 0.0f, 0.0f, 0.0f};

		// x: 1 while the main map is the near cascade and `SunFar` covers the
		// rest of the world. y: one far-map texel in its own 0..1 coordinates.
		glm::vec4 SunCascade{0.0f, 0.0f, 0.0f, 0.0f};
	};

	// How many indirect draw arguments one slot-run emits: one per non-empty
	// material range, or one for the whole mesh. `DrawSlots`' emit skips an
	// empty range without advancing its argument index, so anything walking
	// the arguments has to count the same way or drift one entry per empty
	// range and draw with a neighbour's geometry.
	inline uint32_t DrawArgumentCount(const MeshEntry &mesh) {
		if (mesh.Runs.empty()) {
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
	// **`scene::SUN_DIRECTION`, converted rather than repeated.** The number
	// moved to `scene` when `CutAndCloneSeams` had to map it through a seam -
	// the far half of a body in a hole is lit by `R · L` - and a second
	// spelling here would be two suns that agree until somebody edits one.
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
	inline uint32_t BlockUp(uint32_t value) {
		if (value > UINT32_MAX - (SCENE_TARGET_BLOCK - 1)) {
			return value;
		}
		return ((value + SCENE_TARGET_BLOCK - 1) / SCENE_TARGET_BLOCK) * SCENE_TARGET_BLOCK;
	}

	inline std::vector<uint8_t> ReadFile(const std::filesystem::path &path) {
		size_t size = 0;
		void *data = SDL_LoadFile(path.string().c_str(), &size);
		if (!data) {
			return {};
		}

		std::vector<uint8_t> bytes(
			static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size
		);
		SDL_free(data);
		return bytes;
	}

	inline SDL_GPUTextureFormat DeviceFormat(graph::ResourceFormat format) {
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
			return SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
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
		default:
			return SDL_GPU_TEXTUREFORMAT_INVALID;
		}
	}
}
