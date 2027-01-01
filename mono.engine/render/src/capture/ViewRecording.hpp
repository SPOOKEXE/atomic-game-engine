#pragma once

// One view's recording: the operations its node families share, and the three
// records they work on.
//
// `Input` is what the caller asked for and `Prepared` what was worked out
// before the first pass. Both are const here, so a node cannot change what the
// nodes after it were promised; what a node does write is in `Live`.
//
// The handlers live in `src/nodes/`, one file per node family, and each opens
// its own render passes where the graph can see them. See
// `docs/retired/ARCH_REVIEW.md` C2 and `D00016`.
//
// Private, and it has to be: it names `SDL_GPURenderPass` and
// `Renderer::Impl`, and `render/AGENTS.md` keeps both out of `include/`.

#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "capture/ForwardPicture.hpp"
#include "capture/PictureLighting.hpp"
#include "capture/PreparedView.hpp"
#include "capture/RecordingState.hpp"
#include "capture/ViewInput.hpp"
#include "pipeline/ContextNodeTable.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace engine::render {
	struct WeatherShadowLightingUniforms;
	struct AtlasQuadrant;
	class SunCasters;
	class LampCasters;
	enum class SunMap : uint32_t;
	class DecalReceiverPlan;
	struct FoliageLook;
	struct WaterScratch;
	struct WaterSeen;
	struct WaterViewRow;
	// Copies of a picture the size of it, from before its water was drawn.
	struct PictureBefore {
		SDL_GPUTexture *Colour = nullptr;
		SDL_GPUTexture *Depth = nullptr;
		// The part that was copied, from the middle of its first texel to that of its last, in UV.
		glm::vec4 Part{0.0f, 0.0f, 1.0f, 1.0f};
	};
	struct PartPictureLook;
	struct TerrainLook;

	// The shadow map and the sampler that reads it, or the stand-ins bound where
	// the real ones do not exist. The pipelines declare both slots and a draw
	// must bind both - an unbound sampler is undefined behaviour on several
	// backends where a wrongly bound one is merely ignored.
	struct ShadowBinding {
		SDL_GPUTexture *Texture;
		SDL_GPUSampler *Sampler;
	};

	class ViewRecording {
	  public:
		// **The renderer's device state, nameable here because `Renderer` makes
		// this class a friend.** Everything the node families record against is
		// reached through it, and spelling it once here is what keeps the
		// definition in `src/RendererState.hpp` rather than in `include/`.
		using Impl = Renderer::Impl;

		// Binds a recording to the renderer it belongs to and the view it draws.
		//
		// @param owner    The renderer, for `CurrentLighting`.
		// @param state    Its device objects. Borrowed for the call.
		// @param result   What the view reports back. Written throughout.
		// @param input    What was asked for. Borrowed.
		// @param prepared What `ViewPreparation` fills in before `Finish`. Borrowed.
		ViewRecording(
			Renderer &owner,
			Impl &state,
			FrameResult &result,
			const ViewInput &input,
			const PreparedView &prepared
		)
			: Owner(owner), State(&state), Result(result), Input(input), Prepared(prepared) {}

		// Runs the compiled graph over the immutable handlers, then serves the
		// capture, the host chrome and the submit.
		//
		// @return The view's result, which is the same object `Result` names.
		void Finish();

		// Borrows this view for graph execution without rebuilding handler closures.
		NodeDispatch Dispatch();

		Renderer &Owner;
		Impl *State = nullptr;
		FrameResult &Result;

		// What was asked for, what was worked out, and what the passes have done.
		const ViewInput &Input;
		const PreparedView &Prepared;
		RecordingState Live;

		// --- what the passes call ------------------------------------------

		bool IdentityWriterInactive(core::Name kind) const;
		bool
		ForwardImage(const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target);
		bool
		PublishIdentity(const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target);

		// Forgets what background `texture` was known to hold, as a pass writes it.
		void InvalidateBackgroundTexture(SDL_GPUTexture *texture, core::Name writerKind = {});

		bool ReserveSpatialDepth();
		bool RecordSpatialDepth(SDL_GPUTexture *source);

		// The first enabled node of a kind in the selected graph.
		//
		// @param kind The node kind.
		// @return The node, or null when the graph has none enabled.
		const graph::Node *GraphNode(core::Name kind) const;

		// Whether the selected graph has an enabled node of a kind, and neither the world
		// nor the camera refuses what it is for.
		//
		// @param kind The node kind.
		// @return `true` when one is enabled.
		bool GraphEnabled(core::Name kind) const;
		bool WeatherVolumeAvailable() const;
		// Whether the view is in or looks through a volume the `fog` node draws.
		bool FogDraws() const;
		bool RecordWeatherFallback(
			const graph::RunContext &context,
			const Impl::NamedTexture &source,
			const Impl::NamedTexture &depth,
			const Impl::NamedTexture &target,
			const Impl::NamedTexture &environment,
			bool drawSky,
			bool drawClouds,
			bool linearDepth,
			const SkyUniforms *captureUniforms = nullptr,
			const scene::WorldLighting *captureLighting = nullptr
		);
		// Whether there is weather to draw over a capture under `lighting`.
		static bool CaptureWeatherVisible(const scene::WorldLighting &lighting);

		// Whether captures have a sky and no environment image to read it from: a frame
		// without compute work, or one saved before `surface-capture` read the image.
		bool CaptureSkyFallback(const scene::WorldLighting &lighting) const;

		// Lays the environment behind an open capture, where nothing is drawn yet.
		// `eye` and `viewProjection` are the capture's own.
		void DrawCaptureSky(
			SDL_GPURenderPass *pass,
			const Impl::NamedTexture &environment,
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye,
			uint32_t width,
			uint32_t height
		);

		// Applies the accepted world field to a completed local capture before its
		// parent samples it, and the sky where `CaptureSkyFallback` says so. Captures use
		// their own depth and no temporal history.
		bool RecordCaptureWeather(
			const graph::RunContext &context,
			SDL_GPUTexture *colour,
			SDL_GPUTexture *depth,
			const glm::mat4 &viewProjection,
			const core::CFrame &camera,
			uint32_t width,
			uint32_t height,
			const scene::WorldLighting &lighting,
			uint32_t backingWidth = 0,
			uint32_t backingHeight = 0
		);

		// Where the schedule placed a node.
		//
		// @param id The node.
		// @return Its scheduled entry, or null.
		const graph::ScheduledNode *ScheduledFor(graph::NodeId id) const;

		// Whether this authored node participates in the current profile.
		bool ProfileEnabled(const graph::RunContext &context) const;

		// Assigns GPU mark ownership to one GraphRunner invocation.
		void BeginNodeProfile(const graph::RunContext &context);

		// Closes that invocation and returns mark writes lost to the query budget.
		size_t EndNodeProfile(const graph::RunContext &context);

		// Closes the open timing span, recording its wall time and its GPU
		// marks. Safe to call when nothing is open.
		void ClosePass();

		// Opens a timing span for an authored node, closing whatever was open.
		//
		// @param name            The authored node name, which is what the
		//                        profiler and `FrameResult::Nodes` report.
		// @param recordedCommand The buffer this node records into, or null for
		//                        the frame's own.
		void EnterNamedPass(core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr);

		// Ends a node that did its work on the CPU before any pass opened, and
		// attributes the time the entity stage already measured for it.
		//
		// @param context What the graph decided this invocation is.
		// @return Always `true`; a CPU node cannot fail the frame here.
		bool FinishCpuNode(const graph::RunContext &context);

		// Records the frame's dynamic deltas, once. Every node that draws
		// instances, ribbons or the overlay calls it first.
		//
		// @return `false` when a map or copy pass failed, which
		//         fails the frame rather than drawing from a stale buffer.
		bool RecordUploads(bool allowInstancePrefixes);

		// Makes packed world rows, scene order, and skin data readable by the
		// shared shadow node. The delta node calls this too when another camera
		// reuses the world's shared work.
		bool RecordWorldResidency(bool allowInstancePrefixes);

		// Records pending mesh and world-row residency through the graph-owned
		// command buffer.
		bool RecordMeshResidency(bool allowInstancePrefixes);

		// Builds the per-draw lighting block from world lighting and the camera
		// a pass is drawing from.
		//
		// **Fog is eye-relative**, so a reflected or portal sub-view must not
		// reuse the screen eye even though every other authored term is shared.
		//
		// @param worldLighting Which world's lighting to read.
		// @param viewer        Where this pass sees its surfaces from.
		// @param surfaceMode   `Flags.z`: which branch `opaque.frag` takes.
		// @param imageOpacity  `Flags.w`: how far a projected image is faded in.
		// @return The block.
		LightingUniforms LightingFrom(
			const scene::WorldLighting &worldLighting,
			const scene::Viewer &viewer,
			float surfaceMode,
			float imageOpacity
		) const;

		// `LightingFrom` against this world's own lighting.
		//
		// @param viewer       Where this pass sees its surfaces from.
		// @param surfaceMode  `Flags.z`.
		// @param imageOpacity `Flags.w`.
		// @return The block.
		LightingUniforms LightingAt(const scene::Viewer &viewer, float surfaceMode, float imageOpacity) const;

		// The shadow map and its sampler, or the stand-ins.
		//
		// **Asked at each pass rather than resolved once for the frame**:
		// `State->SurfaceSampler` is made by whichever pass first needs it, and
		// a world of nothing but holes never reaches `EnsureSurface`.
		//
		// @return Both, never null.
		ShadowBinding ShadowBindings() const;
		// Where the near map of the sun lies for what a picture draws: the view's own, or
		// that of the far side which `wormholes` has bound in its place.
		const glm::mat4 &PictureSun() const {
			return FarSideSun != nullptr ? *FarSideSun : Prepared.LightViewProjection;
		}
		const glm::mat4 *FarSideSun = nullptr;

		// The map of crowns from above, or white where no crown shades this view.
		SDL_GPUTextureSamplerBinding CrownBinding() const;

		// The colour clear things give the sun, or the stand-in while none is drawn.
		SDL_GPUTextureSamplerBinding SunTintBinding() const;

		// Opens a scene pass onto a colour/depth pair and primes it with the
		// state every scene pass shares: the clear, the light set, the beams,
		// the opaque pipeline and the one buffer pair every mesh lives in.
		//
		// @param colour      What the world is drawn into.
		// @param depth       Its depth attachment.
		// @param cycle       Whether to ask for fresh backing storage. A surface
		//                    slot is written and sampled in the same frame so it
		//                    cycles; a portal target is not.
		// @param viewport    The rectangle of the target the world fills, or
		//                    null for the whole of it. The scissor follows it.
		// @param passLights  The light set, pushed once for the pass.
		// @param clearColour Overrides the fog clear. The seam light captures
		//                    clear to the world's ambient - the lit void.
		// @param storeDepth Retains local capture depth for subsequent weather sampling.
		// @param loadColour  Keeps the colour target's texels instead of
		//                    clearing it, for an atlas page whose other cells
		//                    hold pictures still in use.
		// @return The open pass.
		SDL_GPURenderPass *OpenScenePass(
			SDL_GPUTexture *colour,
			SDL_GPUTexture *depth,
			TargetFormats formats,
			bool cycle,
			const SDL_GPUViewport *viewport,
			const LightUniforms &passLights,
			const SDL_FColor *clearColour = nullptr,
			WorldColourTarget target = WorldColourTarget::Display,
			bool storeDepth = false,
			bool loadColour = false,
			bool loadDepth = false
		);

		// The state `OpenScenePass` primes a pass with, again: what a capture
		// sharing an atlas page pass needs before it draws, since the capture
		// before it left its own pipeline and uniforms bound.
		void PrimeScenePass(
			SDL_GPURenderPass *pass,
			const LightUniforms &passLights,
			WorldColourTarget target,
			TargetFormats formats
		);

		// Draws the requested editor grid over the opaque world, using this capture's camera and clip.
		void DrawGroundGrid(
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &cameraFrame,
			WorldColourTarget target,
			TargetFormats formats
		);

		// Composes a grid-only tail while preserving opaque colour and depth.
		// Unsupported inputs decline before recording so the caller can copy and draw.
		bool ComposeGroundGrid(
			core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target
		);

		// The world minus every pane, drawn into whatever pass is open.
		//
		// @param pass          The open pass.
		// @param plainLighting Its per-draw lighting.
		// @param filter        The tag filter this view draws through.
		void DrawWorldInto(SDL_GPURenderPass *pass, const LightingUniforms &plainLighting, uint32_t filter);

		// How a picture inside this view looks at the plants.
		//
		// @param viewProjection What it is drawn with, its near plane included.
		// @param eye Where it is seen from.
		// @param scale Its projection's vertical scale, `Projection[1][1]`.
		// @param height Its height in pixels, which decides the levels with `scale`.
		FoliageLook FoliagePictureLook(
			const glm::mat4 &viewProjection, const core::Vector3 &eye, float scale, uint32_t height
		) const;

		// How a picture inside this view looks at the parts, of which it draws the slots
		// that `drawn` marks. The rest as for the plants.
		PartPictureLook PartPictureLookOf(
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye,
			float scale,
			uint32_t height,
			std::span<const uint8_t> drawn = {}
		) const;

		// A number for what draws pictures inside this view, by its kind and which of them it is.
		uint64_t PictureOwner(core::Name kind, uint64_t which = 0) const;

		// Finds the parts that some pictures show as impostors, before the first of their
		// passes opens. `HidePartPicture` takes them out of the mask `DrawWorldInto` draws
		// a picture's meshes with, and `DrawPartPicture` draws them after the plants.
		//@{
		void PreparePartPictures(std::span<const PartPictureLook> looks);
		void HidePartPicture(size_t picture, std::vector<uint8_t> &mask) const;
		//
		// @param viewProjection The matrix `frame` was made of.
		void DrawPartPicture(
			SDL_GPURenderPass *pass,
			size_t picture,
			const LightingUniforms &lighting,
			const FrameUniforms &frame,
			const glm::mat4 &viewProjection
		);
		//@}

		// Finds the plants of some pictures, before the first of their passes opens.
		// They replace the ones asked for before. Pictures of the same `PictureOwner` keep
		// their lists on the device between frames.
		void PrepareFoliagePictures(uint64_t whose, std::span<const FoliageLook> looks);

		// Draws one of those pictures' plants into its open pass, after
		// `DrawWorldInto`, and leaves the pass as `PrimeScenePass` does with `frame`
		// pushed.
		//
		// @param viewProjection The matrix `frame` was made of.
		void DrawFoliagePicture(
			SDL_GPURenderPass *pass,
			size_t picture,
			const LightingUniforms &lighting,
			const FrameUniforms &frame,
			const glm::mat4 &viewProjection
		);

		// The same two steps for the smooth ground. See `nodes/TerrainNodes.cpp`.
		//@{
		void PrepareTerrainPictures(uint64_t whose, std::span<const TerrainLook> looks);
		// The ground as a picture shows it from `eye`, with the far grass its size has pixels for.
		//
		// @param scale  The vertical scale of its projection.
		// @param height Pixels it is high.
		static TerrainLook TerrainPictureLook(
			const glm::mat4 &viewProjection, const core::Vector3 &eye, float scale, uint32_t height
		);
		void DrawTerrainPicture(
			SDL_GPURenderPass *pass,
			size_t picture,
			const LightingUniforms &lighting,
			const FrameUniforms &frame,
			const glm::mat4 &viewProjection
		);
		//@}

		// One fullscreen triangle into a colour target, named as a graph node.
		//
		// @param name         The authored node name, for the timing span.
		// @param pipeline     What to draw with.
		// @param target       Where to draw.
		// @param passWidth    The viewport width.
		// @param passHeight   The viewport height.
		// @param bindings     The fragment samplers.
		// @param passUniforms Fragment set 0, or null.
		// @param passLights   Fragment set 1, or null.
		// @param clear        The clear colour.
		// @param depth        What the shader finds in `gl_FragCoord.z`.
		void Fullscreen(
			core::Name name,
			const TargetPipeline &pipeline,
			const Impl::NamedTexture &target,
			std::span<const SDL_GPUTextureSamplerBinding> bindings,
			const PbrUniforms *passUniforms,
			const LightUniforms *passLights,
			SDL_FColor clear,
			const void *rawUniforms = nullptr,
			size_t rawUniformBytes = 0,
			const BeamUniforms *passBeams = nullptr,
			SDL_GPUBuffer *fragmentStorage = nullptr,
			const WeatherShadowLightingUniforms *weatherShadows = nullptr,
			float depth = 0.0f
		);

		bool UploadCloudDensity();

		static void RegisterWeatherShadowNodes(ContextNodeTable<ViewRecording> &frameNodes);
		// `rain-exposure` and `surface-wetness`; see `nodes/RainNodes.cpp`.
		static void RegisterRainNodes(ContextNodeTable<ViewRecording> &frameNodes);
		bool RecordNodeRainExposure(const graph::RunContext &context);
		// Adds the terrain to a rain map that holds the parts already.
		void RecordRainTerrain(SDL_GPUTexture *map, const glm::mat4 &viewProjection);
		bool RecordNodeSurfaceWetness(const graph::RunContext &context);
		// Screen-space reflections over the lit image, when the world asks for
		// them. See `nodes/ReflectionNodes.cpp`.
		bool RecordNodeScreenSpaceReflections(const graph::RunContext &context);
		bool RecordNodeBouncedLight(const graph::RunContext &context);
		// Whether nothing asks for bounced light in this view: neither the picture's own, nor that
		// of a baked box whose picture is there, nor a reflection that takes flat light's place.
		bool BouncedLightIdle() const;
		// Whether neither the screen nor a baked probe has a reflection to give.
		bool ReflectionsIdle() const;
		// Whether a baked `ReflectionProbe` of the world has its picture and this view may reflect.
		bool ProbesReflect() const;
		// The water of the view's world over the lit scene, and what an eye under
		// it sees through. See `nodes/WaterNodes.cpp`.
		bool RecordNodeWaterSimulate(const graph::RunContext &context);
		bool RecordNodeWaterSurface(const graph::RunContext &context);
		bool RecordNodeWaterMotion(const graph::RunContext &context);
		bool RecordNodeWaterUnderwater(const graph::RunContext &context);
		// Makes the world's water ready for the pictures inside this view, before the
		// first of their passes opens. A pipeline without `water-surface` shows none.
		void PrepareWaterPictures();
		// Draws the water one of those pictures sees into its open pass, over what is
		// opaque there and before anything blended. It writes depth, and leaves the pass
		// as `PrimeScenePass` does with `frame` pushed.
		//
		// @param viewProjection The matrix `frame` was made of.
		// @param lighting The picture's, whose `Eye` is where it is seen from.
		// @param environment The sky to mirror, or an invalid image.
		// @param height The picture's height in pixels.
		// @param place  Its place among the looks `PrepareTerrainPictures` was given.
		// @param before What stands in the picture, for the water to mirror. Null mirrors only the sky.
		void DrawWaterPicture(
			SDL_GPURenderPass *pass,
			const FrameUniforms &frame,
			const glm::mat4 &viewProjection,
			const LightingUniforms &lighting,
			const Impl::NamedTexture &environment,
			uint32_t height,
			size_t place,
			const PictureBefore *before = nullptr
		);
		// Whether water in such a picture would mirror what stands there or show its bed, so it is worth a
		// copy.
		bool MirrorsInWaterPicture(const glm::mat4 &viewProjection, const core::Vector3 &eye);
		// Whether a picture may show the still water of a round body, and its bed: with `State->Place` that
		// of the picture's eye, below the height from which no shallows can be told and not all over the
		// horizon.
		bool SeesRoundWater(const glm::mat4 &viewProjection) const;
		// Where it does, leaves `pass` to copy the picture drawn so far for `DrawWaterPicture`, and opens it
		// again. The pass has to keep its depth.
		//
		// @param before Is given the copies, or left empty.
		// @return False with no pass open where that failed.
		bool KeepBeforeWater(
			const ForwardPicture &picture, SDL_GPURenderPass *&pass, std::optional<PictureBefore> &before
		);
		// Whether `PrepareWaterPictures` made water ready for this frame's pictures.
		bool ShowsWaterPictures() const;
		// The view's highlights over the image it reads: a mask of the covered
		// rows, then their fill and outline. See `nodes/HighlightNodes.cpp`.
		bool RecordNodeHighlights(const graph::RunContext &context);
		// Opens the surface images the geometry pass filled, and its depth, to draw more
		// into them. The caller ends the pass.
		//
		// @param formats What they are stored as.
		// @return Null when the device refused.
		SDL_GPURenderPass *OpenSurfacePass(TargetFormats &formats);
		// Particles that are meshes. See `nodes/ParticleMeshNodes.cpp`.
		bool RecordNodeParticleMeshes(const graph::RunContext &context);
		// The same particles in a forward picture's open pass, which is primed again
		// afterwards.
		void DrawPictureMeshParticles(
			const ForwardPicture &picture, const LightingUniforms &lighting, SDL_GPURenderPass *pass
		);
		// What lights something added to a forward picture. Its `Eye.w` is 0.
		//
		// @param lighting What the picture's surfaces were lit with.
		PictureLighting
		LightForwardPicture(const ForwardPicture &picture, const LightingUniforms &lighting) const;
		// The same for what is drawn into an open picture, seen from the lighting's own eye.
		PictureLighting
		LightForwardPicture(const glm::mat4 &viewProjection, const LightingUniforms &lighting) const;
		bool RecordNodeFoliage(const graph::RunContext &context);
		bool RecordNodeTerrain(const graph::RunContext &context);
		bool RecordNodeImpostors(const graph::RunContext &context);
		// Whether that node has nothing to draw and nothing to bake.
		bool ImpostorsIdle() const;
		// What one of the sun's wide maps would be drawn from, or zero while something in it
		// may change by itself, so that it is drawn in every frame.
		uint64_t WideSunContent(SunMap map, const SunCasters *casters) const;
		const glm::mat4 &WideSunLight(SunMap map) const;
		// The sun's far map and its middle one, if the view has it. One that holds what it
		// would be drawn from already is kept.
		bool RecordWideSunMaps(const graph::RunContext &context, SunCasters *casters);
		// One of the sun's wide maps, into its place in the atlas.
		// @param clear Whether to clear the atlas, all of it, first.
		// @param casters What it draws, or null for every caster as its mesh.
		bool RecordWideSunMap(SunMap map, const AtlasQuadrant &region, bool clear, SunCasters *casters);
		// The plants and the ground of a wide map and the parts that cast something simpler than their
		// mesh there, over what is already in it.
		// @param casters The parts, or null for plants and ground alone.
		bool RecordSimpleCasters(SunMap map, const AtlasQuadrant &region, SunCasters *casters);
		// The view's projected decals, painted on the surface images. See
		// `nodes/DecalNodes.cpp`.
		bool RecordNodeDecals(const graph::RunContext &context);
		// Whether this view's pipeline shows projected decals and it has some, so the
		// pictures it captures must keep their depth for `PaintCaptureDecals`.
		bool ShowsDecals() const;
		// Paints the decals a forward picture sees on its opaque surfaces, before
		// anything blended is drawn. Ends `pass` for it and opens another in its place
		// that keeps the colour and depth, or leaves it open when the picture sees none.
		//
		// @param lighting What the picture's surfaces were lit with.
		// @return `false` when the device refused; `pass` is then null.
		bool PaintCaptureDecals(
			const ForwardPicture &picture, const LightingUniforms &lighting, SDL_GPURenderPass *&pass
		);
		// Draws which receiver class covers each pixel of a picture.
		//
		// @param firstSlot The draw slot of the plan's first row.
		// @param image     The mask, or null when everything is plain scenery.
		// @return `false` when the device refused.
		bool MarkDecalReceivers(
			const DecalReceiverPlan &receivers,
			const MaskedPicture &picture,
			uint32_t firstSlot,
			SDL_GPUTexture *&image
		);

		// Readies the instance mask at a size, with every slot unmarked.
		//
		// @return The mask to fill `Marks` of, or null when the device refused.
		InstanceMask *PrepareInstanceMask(uint32_t width, uint32_t height);
		// Clears the mask and opens its pass over the scene depth. The caller ends it.
		SDL_GPURenderPass *BeginInstanceMask(InstanceMask &mask, const MaskedPicture &picture);
		// Marks the smooth ground in an open mask pass, at least what is inside a box.
		void DrawGroundMask(
			SDL_GPURenderPass *pass, const MaskedPicture &picture, uint8_t mark, const core::AABB &within
		);
		// This view as a mask sees it.
		MaskedPicture MaskedView(const Impl::NamedTexture &depth) const;
		// Draws the slots that carry one mark.
		//
		// @param tested Whether the scene hides them.
		void DrawInstanceMask(
			SDL_GPURenderPass *pass,
			InstanceMask &mask,
			const MaskedPicture &picture,
			bool tested,
			uint8_t mark
		);

		// What a port of the running node reads, or nothing when it is not wired.
		Impl::NamedTexture ReadPort(const graph::RunContext &context, core::Name port);

		// Whether a kind draws on the scene image it reads instead of into another.
		static bool DrawsOverInput(core::Name kind);
		// Whether a node that draws over the images it reads, plants among them, has
		// nothing to draw this frame, so they are as their last writer left them.
		bool OverpaintIdle(const graph::Node &node);

		// The water of the view's world, or null. `SyncWater` keyed it by the name
		// its rows came under.
		const WaterSet *WaterOf() const;
		// Whether any of it can be on screen, and whether the eye is in it.
		//@{
		bool WaterInSight() const;
		bool EyeInWater() const;
		//@}
		// Whether the view's first ground is still being made. Water without it would lie over
		// the land that is on its way.
		bool AwaitsGround() const;
		// Whether light goes through any of the parts the `transparent` pass draws, in a view
		// that lets it bend.
		bool GlassInView() const;
		// Adds up what those of a turn of `Live.UnderWater` take of what is seen through them. Null
		// where nothing is coloured or `depth`, metres to solid things, is no image.
		SDL_GPUTexture *RecordEyeTint(SDL_GPUTexture *depth, uint8_t turn = RecordingState::NO_WATER);
		// Colours what an open picture from `eye` has behind a clear thing with a colour, and gets
		// the pass ready for the blended parts again. One without a colour changes nothing.
		void TintBehind(
			SDL_GPURenderPass *pass,
			const CaptureBlendSlot &thing,
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye
		);
		// Marches the media of the view up to the nearest thing with a colour in `takes`, which
		// `RecordEyeTint` gave. Null where the view has no media.
		SDL_GPUTexture *RecordHazeBefore(SDL_GPUTexture *takes);
		// Marches fog volumes into `medium`, half the size of the view, up to `depth`.
		//
		// @param weather What `weatherImage` in volume.glsl holds, or null.
		bool MarchFog(
			const Impl::NamedTexture &medium,
			SDL_GPUTexture *depth,
			const PbrUniforms &uniforms,
			SDL_GPUTexture *weather = nullptr
		);
		// Draws those of a turn into an open pass over a lit picture. `takes` is what
		// `RecordEyeTint` gave for them. The last pass, without a turn, also draws the others where
		// the sky is behind them, and `RecordEyeTint` counts them there.
		void DrawBlended(
			SDL_GPURenderPass *pass,
			const TargetFormats &formats,
			bool hdr,
			SDL_GPUTexture *takes,
			uint8_t turn = RecordingState::NO_WATER
		);
		// Finds the blended parts that lie under or behind the water of `turns`.
		void FindUnderWater(const WaterSet &set, std::span<const WaterSeen> turns);
		// Draws where sight leaves the painted water that is `seen`, before anything of it is
		// drawn. Null where none is in sight or it cannot be drawn.
		SDL_GPUTexture *DrawPaintedBack(
			const WaterSet &set, const WaterSeen &seen, const WaterViewRow &view, WaterScratch &scratch
		);
		// Draws those of one turn into the lit picture before their water covers it. `copy` has room
		// for that picture, and `depth` is metres to solid things. Returns what `RecordEyeTint` did.
		SDL_GPUTexture *DrawUnderWater(
			uint8_t turn,
			const Impl::NamedTexture &lit,
			SDL_GPUTexture *copy,
			SDL_GPUTexture *depth,
			const SDL_GPUDepthStencilTargetInfo &hidden
		);
		// Whether the linear depth a node reads holds no surface at all.
		bool OverEmptyScene(const graph::Node &node);

		// Whether a pass writes linear light into its first output, and not values
		// a display shows as they are.
		//
		// @param writes The pass's outputs.
		// @param target The texture of the first one.
		bool WritesLight(std::span<const graph::ResourceId> writes, const Impl::NamedTexture &target) const;

		// The renderer-owned texture a named resource role resolves to.
		//
		// @param resource The authored resource name.
		// @param slot     Which viewport's copy of it.
		// @return The texture, or an invalid one when the role has none here.
		Impl::NamedTexture FixedTexture(core::Name resource, size_t slot) const;

		// The texture backing a graph resource, allocating it when asked.
		//
		// @param resource     The resource.
		// @param selectedSlot Which viewport's copy.
		// @param make         Whether to allocate one that does not exist.
		// @return The texture, or an invalid one.
		Impl::NamedTexture ResourceTexture(
			graph::ResourceId resource,
			size_t selectedSlot,
			bool make,
			SDL_GPUCommandBuffer *readCommand = nullptr
		);

		// The buffer backing a graph resource, allocating it when asked.
		SDL_GPUBuffer *
		ResourceBuffer(graph::ResourceId resource, size_t selectedSlot, bool make, uint64_t actualBytes = 0);

		// The selected slot has to be shared by graph target allocation and history writes.
		size_t GraphTextureSlot(const graph::RunContext &context) const;

		// `ResourceTexture` for the viewport this node names, or this view's.
		//
		// @param resource The resource.
		// @param context  What the graph decided this invocation is.
		// @param make     Whether to allocate one that does not exist.
		// @return The texture, or an invalid one.
		Impl::NamedTexture GraphTexture(
			graph::ResourceId resource,
			const graph::RunContext &context,
			bool make,
			SDL_GPUCommandBuffer *readCommand = nullptr
		);

		// Marks successful history writers as readable by later nodes in this command
		// buffer. Submission still decides when that generation becomes temporal history.
		void StageHistoryWrites(const graph::RunContext &context, SDL_GPUCommandBuffer *command);

		// `ResourceBuffer` for the viewport this node names, or this view's.
		SDL_GPUBuffer *GraphBuffer(
			graph::ResourceId resource, const graph::RunContext &context, bool make, uint64_t actualBytes = 0
		);

		// The samplers for everything a node with a game's own shader reads, in read order. An
		// absent image binds the fallback texel rather than nothing, and a depth of the scene
		// is an `AuthorDepth`. Between passes.
		//
		// @param context What the graph decided this invocation is.
		// @return The bindings.
		std::vector<SDL_GPUTextureSamplerBinding>
		TextureBindings(const graph::RunContext &context, SDL_GPUCommandBuffer *readCommand = nullptr);

		// Whether a resource holds a depth of the scene. Shadow maps are depth images as well and
		// run their own way.
		bool IsSceneDepth(const graph::ResourceDesc &desc, const Impl::NamedTexture &image) const;

		// Copies the depth of the scene to what a game's own shader reads: 0 at the near plane
		// and 1 at the far one, whichever way `SceneDepth` runs. The matrices such a shader is
		// given go with it. It is no finer than it ever was, so `linear-depth` is the better
		// one to read far off.
		//
		// @param index Which of the node's depths this is. Each has an image of its own.
		// @return The copy, or an invalid image where there is none to be had.
		Impl::NamedTexture
		AuthorDepth(const Impl::NamedTexture &depth, size_t index, SDL_GPUCommandBuffer *command);

		// Publishes an identical image without running a fullscreen shader.
		bool CopyImage(core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target);

		// Initializes a declared colour output without running a shader.
		bool ClearImage(core::Name name, const Impl::NamedTexture &target, SDL_FColor colour);

		// Copies one image into another through the image pipeline.
		//
		// @param source          What to read.
		// @param target          What to write.
		// @param load            Whether the target clears or loads first.
		// @param reverseSpectrum Whether a single-channel source is coloured the
		//                        other way round, for the resource previews.
		// @param depthShare      See `ImageMode`.
		// @return `false` when either image is absent, which the caller reports.
		bool DrawImage(
			const Impl::NamedTexture &source,
			const Impl::NamedTexture &target,
			SDL_GPULoadOp load,
			bool reverseSpectrum = false,
			float depthShare = 0.0f
		);

		// Composites a premultiplied overlay image onto a target.
		//
		// @param source What to read.
		// @param target What to write.
		// @param load   Whether the target clears or loads first.
		// @return `false` when either image is absent.
		bool DrawOverlayImage(SDL_GPUTexture *source, const Impl::NamedTexture &target, SDL_GPULoadOp load);

		// Fills the occlusion image with "nothing is occluded", for a graph that
		// lights without having authored an `ssao` node.
		void ClearOcclusion(AmbientOcclusionSourceState sourceState, bool enabled);

		// --- the node families ---------------------------------------------
		//
		// **One registration function per family, and each of them owns its
		// render passes.** A node whose pass is opened anywhere else is
		// invisible to the graph, which is the failure `render/AGENTS.md`
		// records and this layout exists to make impossible: there is nowhere
		// else to put one. Each is defined in its own file under `src/nodes/`,
		// which is what lets the module's passes compile in parallel.
		//
		// @param nodes The immutable descriptor table, built once for all views.

		// `mesh-residency`, `delta-upload`, and the CPU stages that resolve before them.
		static void RegisterUploadNodes(ContextNodeTable<ViewRecording> &nodes);

		// `shadow`, which is the sun's map and the portal beam atlas beside it.
		static void RegisterShadowNodes(ContextNodeTable<ViewRecording> &nodes);
		// Draws the shadow map of one face of a local light, leaving out `housing`.
		// @param casters What that light reaches.
		bool RecordLocalLightShadow(
			const glm::mat4 &viewProjection, const glm::vec4 &housing, LampCasters &casters
		);
		// What a local light reaches of this view's casters, for maps `texels` wide.
		LampCasters CastersOf(const glm::vec4 &positionAndRange, uint32_t texels) const;
		// Clears `target`, held in `format`, and draws every shadow caster into it with
		// `viewProjection`, confined to `region` when one is given.
		// @param clear Clears the whole target first; later tiles of one atlas load it.
		// @param housing `ShadowCasterUniforms::Housing`.
		// @param casters Whether there is more to the pass than its clear.
		// @param lamp The casters to choose from for a local light's face, or null for all.
		bool RecordCasterDepth(
			SDL_GPUTexture *target,
			SDL_GPUTextureFormat format,
			const glm::mat4 &viewProjection,
			const AtlasQuadrant *region = nullptr,
			bool clear = true,
			const glm::vec4 &housing = {},
			bool casters = true,
			LampCasters *lamp = nullptr
		);

		// Draws a map of the sun about a place away from the camera, as fine as the near
		// map and with all that casts in it, for a picture of that place. Between passes,
		// and before that picture's plants and ground are prepared.
		// @param map A texture in the near map's format and size, or the atlas of the wide maps.
		// @param light From `graph::FitDirectionalLight`.
		// @param seen How that picture looks at the plants.
		// @param region Its place in the atlas, or null for a texture of its own.
		// @param clear Whether to empty the texture first, all of it.
		bool RecordPlaceSunMap(
			SDL_GPUTexture *map,
			const glm::mat4 &light,
			const FoliageLook &seen,
			SunCasters &casters,
			const AtlasQuadrant *region = nullptr,
			bool clear = true
		);

		// Draws the fine map close round the eye into the place of the atlas after the wide ones.
		// @param place Which one that is.
		// @return `false` if there is none in this frame, and the near map answers there too.
		bool RecordFineSunMap(uint32_t place);

		// Renders every shadow-casting local light's faces into the local shadow
		// atlas that fog and particles read, and fills `LocalShadows`.
		bool RecordLocalShadowAtlas(core::Name node);
		bool RecordNodeLocalShadows(const graph::RunContext &context);

		// Points the draws of a node at the atlas its `local-shadows` port names, or
		// at no shadow when that port is not wired.
		void ReadLocalShadows(const graph::RunContext &context);

		// `mirror-overlay`: the panes composited back over the frame.
		static void RegisterMirrorNodes(ContextNodeTable<ViewRecording> &nodes);

		// `surface-capture`: the shared mirror capture tree.
		static void RegisterSurfaceNodes(ContextNodeTable<ViewRecording> &nodes);

		// `gbuffer` and `transparent`: the material head and the ordered tail.
		static void RegisterGeometryNodes(ContextNodeTable<ViewRecording> &nodes);
		static void RegisterFoliageNodes(ContextNodeTable<ViewRecording> &nodes);
		static void RegisterTerrainNodes(ContextNodeTable<ViewRecording> &nodes);
		static void RegisterImpostorNodes(ContextNodeTable<ViewRecording> &nodes);
		static void RegisterParticleMeshNodes(ContextNodeTable<ViewRecording> &nodes);

		// `last-frame`, `depth-linearise`, `hzb`, `ssao`, `deferred-lighting`,
		// `sky`, `dof`, `god-rays`, `bloom` and `tonemap`: the screen-space chain over the material head.
		static void RegisterShadingNodes(ContextNodeTable<ViewRecording> &nodes);
		// The `wormholes` node, in `nodes/WormholeNodes.cpp`.
		static void RegisterWormholeNodes(ContextNodeTable<ViewRecording> &nodes);

		// `raster` and `dispatch`: the two nodes a pipeline document can author
		// a shader into.
		static void RegisterAuthoredNodes(ContextNodeTable<ViewRecording> &nodes);

		// `interface`, `overlay`, `present`, `viewer`, `capture` and
		// `output-image`: everything that composes or hands out the finished
		// image.
		static void RegisterOutputNodes(ContextNodeTable<ViewRecording> &nodes);

	  private:
		friend class ViewPreparation;

		// Custom callables retain the per-view copy semantics of the mutable table.
		// The normal built-in path leaves this vector empty and unallocated.
		std::vector<std::pair<core::Name, NodeHandler>> CustomHandlers;
		static const ContextNodeTable<ViewRecording> &BuiltInNodes();
		bool HasNode(core::Name kind) const;
		bool RunNode(const graph::RunContext &context);
		bool RecordAuthoredRaster(const graph::RunContext &context);
		bool RecordAuthoredDispatch(const graph::RunContext &context);
		bool RecordReferenceTrace(const graph::RunContext &context);
		bool RecordNodeTessellate(const graph::RunContext &context);
		bool RecordNodeTessellatedDraw(const graph::RunContext &context);
		bool RecordNodeForward(const graph::RunContext &context);
		bool RecordNodeGbuffer(const graph::RunContext &context);
		bool RecordNodeDepthPeel(const graph::RunContext &context);
		bool RecordNodeTransparentLayer(const graph::RunContext &context);
		bool RecordNodeTransparent(const graph::RunContext &context);
		// Draws the world's `RenderPass`es of the node's stage over the image it reads.
		bool RecordNodeAuthoredPasses(const graph::RunContext &context);
		// The images of a frame that authored passes read, all but the one they draw on.
		struct PassSurfaces {
			Impl::NamedTexture Depth, Normal, Albedo, Emissive;
		};
		// Draws passes over `image`.
		//
		// @param late Whether the picture is already at the view's full size, and the
		//             surfaces are still those of the small one.
		bool DrawAuthoredPasses(
			const graph::RunContext &context,
			std::span<const RecordingState::AuthoredPass> passes,
			const Impl::NamedTexture &image,
			const PassSurfaces &surfaces,
			bool late
		);
		// Keeps the surfaces for `Live.LatePasses`, because the graph may give their
		// memory to another image before the upscaler runs.
		bool KeepPassSurfaces(const graph::RunContext &context, const PassSurfaces &surfaces);
		// Draws `Live.LatePasses` over the upscaled picture.
		bool DrawLatePasses(const graph::RunContext &context, const Impl::NamedTexture &image);
		static scene::PassStage StageOf(const graph::Node &node);
		bool RecordNodeMirrorOverlay(const graph::RunContext &context);
		bool RecordNodeSpatialOverlay(const graph::RunContext &context);
		bool RecordNodeEyeImage(const graph::RunContext &context);
		bool RecordNodeInterface(const graph::RunContext &context);
		bool RecordNodeOverlay(const graph::RunContext &context);
		bool RecordNodePresent(const graph::RunContext &context);
		bool RecordNodeViewer(const graph::RunContext &context);
		bool RecordNodeCapture(const graph::RunContext &context);
		bool RecordNodeOutputImage(const graph::RunContext &context);
		bool RecordNodeAmbientComposition(const graph::RunContext &context);
		bool RecordNodeColourCompose(const graph::RunContext &context);
		bool RecordNodeDepthCompose(const graph::RunContext &context);
		bool RecordNodeLastFrame(const graph::RunContext &context);
		bool RecordNodePackChannels(const graph::RunContext &context);
		bool RecordNodeBlit(const graph::RunContext &context);
		bool RecordNodeDepthLinearise(const graph::RunContext &context);
		bool RecordNodeDepthValidity(const graph::RunContext &context);
		bool RecordNodeCameraMotion(const graph::RunContext &context);
		bool RecordNodeHzb(const graph::RunContext &context);
		bool RecordNodeSsao(const graph::RunContext &context);
		bool RecordNodeSsaoUpsample(const graph::RunContext &context);
		bool RecordNodeDeferredLighting(const graph::RunContext &context);
		bool RecordNodeWeatherResidency(const graph::RunContext &context);
		bool RecordNodeWeatherField(const graph::RunContext &context);
		bool RecordNodeWeatherSummary(const graph::RunContext &context);
		bool RecordNodeWeatherIntegrate(const graph::RunContext &context);
		bool RecordNodeWeatherHistory(const graph::RunContext &context);
		bool RecordNodeWeatherReconstruct(const graph::RunContext &context);
		bool RecordNodeSkyboxCompute(const graph::RunContext &context);
		bool RecordNodeCloudsCompute(const graph::RunContext &context);
		bool RecordNodeSky(const graph::RunContext &context);
		// The sky and the air of a planet, from `sky`'s eye over all that is drawn.
		bool RecordPlanetSky(
			const graph::RunContext &context,
			const Impl::NamedTexture &lit,
			const Impl::NamedTexture &target,
			const Impl::NamedTexture &environment,
			const SkyUniforms &sky
		);
		bool RecordNodeFog(const graph::RunContext &context);
		bool RecordNodeShaderLenses(const graph::RunContext &context);
		bool RecordNodeWormholes(const graph::RunContext &context);
		// Which signs of the view itself `transparent` leaves to `wormholes`, by the middle of each
		// and its reach: those that stand before a mouth, which would be drawn over them, and those
		// over a body in a throat. Tells where among `MouthSigns::Mouths` each is drawn, see
		// `PlaceAmongMouths`, and none for one that does not wait. Empty when none can.
		std::function<std::optional<size_t>(const core::Vector3 &middle, float reach)> SignsBeforeMouths();
		// Where the parts of the bodies in a throat are.
		std::vector<core::Vector3> RiderParts() const;
		// The strength of bloom in this view, or 0 for one that draws none.
		float BloomStrength() const;
		// The world's own shader for the last step to the screen, or null for the engine's.
		const Impl::PostProcessVariant *GradeOfWorld() const;
		bool RecordNodeBloom(const graph::RunContext &context);
		bool RecordNodeDof(const graph::RunContext &context);
		bool RecordNodeGodRays(const graph::RunContext &context);
		bool RecordNodeTonemap(const graph::RunContext &context);
		// `adornments`; see `nodes/AdornmentNodes.cpp`.
		bool RecordNodeAdornments(const graph::RunContext &context);
		// `velocity` and `upscale`, in `nodes/UpscaleNodes.cpp`.
		bool RecordNodeVelocity(const graph::RunContext &context);
		bool RecordNodeUpscale(const graph::RunContext &context);
		bool RecordTemporalUpscale(
			const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
		);
		// What moved, and what came into sight since the last frame: `TemporalView::Hints`, and its
		// `Surface` of this frame. Both of the engine's own upscalers with a history go by them.
		bool
		RecordUpscaleHints(const graph::RunContext &context, const Impl::NamedTexture &source, bool history);
		// The engine's own network, in `upscale/Neural.cpp`. False when it cannot draw this view.
		bool RecordNeural(
			const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
		);
		// AMD FSR 2.2, in `upscale/Fsr2.cpp`.
		bool RecordFsr2(
			const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
		);
		// NVIDIA DLSS, in `upscale/Dlss.cpp`. False when it cannot draw this view, which says why
		// in the log once.
		bool RecordDlss(
			const graph::RunContext &context, const Impl::NamedTexture &source, SDL_GPUTexture *&result
		);
		// `ray-trace` and `path-trace`, in `nodes/RayLightingNodes.cpp`.
		bool RecordNodeRayTrace(const graph::RunContext &context);
		bool RecordNodePathTrace(const graph::RunContext &context);
		bool RecordRayNode(const graph::RunContext &context, bool paths);
		bool DepthServes(const Impl::NamedTexture &depth, const Impl::NamedTexture &target) const;
		bool RecordNodeShadow(const graph::RunContext &context);
		// The sun's maps as this view reads them.
		Impl::SunMapsDrawn SunMaps() const;
		bool RecordNodeSurfaceCapture(const graph::RunContext &context);
		bool RecordNodeCpuStage(const graph::RunContext &context);
		bool RecordNodeMeshResidency(const graph::RunContext &context);
		bool RecordNodeDeltaUpload(const graph::RunContext &context);
		bool RecordNodeSelectLod(const graph::RunContext &context);
		bool RecordNodeWeatherShadowMap(const graph::RunContext &context);
		// The clouds of a planet, in place of what the nodes of the weather do in a flat world.
		//@{
		struct PlanetCloudPicture {
			PlanetClouds::Bound Weather;
			PlanetCloudMarchRows Rows;
			SDL_GPUTexture *Shadow = nullptr;
		};
		// Whether the eye of this view sees a planet with clouds.
		bool PlanetCloudsHere() const;
		const scene::RoundGround *RoundGroundDrawn() const;
		// @param width, height Of the picture of the clouds.
		bool PlanPlanetClouds(
			PlanetCloudPicture &picture,
			const scene::WorldLighting &lighting,
			const core::Vector3 &eye,
			const glm::mat4 &viewProjection,
			uint32_t width,
			uint32_t height
		);
		bool RecordPlanetCloudShadow(const graph::RunContext &context);
		bool RecordPlanetClouds(const graph::RunContext &context);
		bool RecordPlanetCloudReconstruct(const graph::RunContext &context);
		// Into the scratch composite of the captures.
		bool RecordPlanetCaptureClouds(
			const scene::WorldLighting &lighting,
			const core::Vector3 &eye,
			const glm::mat4 &viewProjection,
			SDL_GPUTexture *colour,
			SDL_GPUTexture *depth,
			uint32_t width,
			uint32_t height
		);
		//@}
		bool RefuseWeather();
		std::optional<WeatherGpuInputs> WeatherInputs();
		// Ends a view that cannot draw: the batch owner drops its downloads, and
		// a lone view submits what it has so the buffer is not leaked.
		void EndIncompleteView();
	};

	// Copies the current recording into the render hook's owned observation
	// value. This is outside ViewRecording so asynchronous capture has one owner.
	RenderObservationContext DataFactoryObservation(
		const ViewRecording &recording,
		const graph::RunContext &context,
		core::Name pipeline,
		size_t viewSlot,
		const DataCaptureSource &captureSource
	);
}
