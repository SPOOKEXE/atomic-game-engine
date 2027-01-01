#pragma once

// The per-view scene description handed to Renderer::Render, with its particle and target inputs.

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/render/GroundGrid.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/capture/DataCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/render/presentation/PresentationDamage.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/CloudDensity.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/VectorField.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::scene {
	struct Viewer;
	struct MeshDeformRow;
	struct ContactBrickRow;
}

namespace engine::render {
	class AdornmentGeometry;
	struct LampGlow;
	struct WrittenRows;

	// One emitter's worth of particles, and the state they share.
	//
	// **A batch rather than a per-particle description, and that is the whole of
	// why `effects::ParticleInstance` is twenty-eight bytes.** Texture, blend mode
	// and flipbook layout are the same for every particle of one emitter, so they
	// travel once per emitter and the particles carry nothing but what varies.
	// Half a million particles times the four bytes a texture name would have cost
	// is two megabytes a frame.
	//
	// **A pointer to the block and not a copy of the particles**, and since v0.17
	// not a span of them either. The device owns the pool: `particle-step.comp`
	// integrates and shades from the block's own parameters and writes the
	// finished instances straight into the sorted draw stream, so what has to
	// cross is the block - its frame, its drag, its curves, its run of the pool -
	// and not half a million particles. The block is the caller's and is read
	// during the call. Batch state is copied only so later cameras in that same
	// call can draw the already-prepared pool; its block pointer is never read
	// after `Render` returns.
	//
	// @since v0.10
	struct ParticleBatch {
		// This emitter's block: where its run of the pool is and what the step
		// should do to it.
		//
		// Null draws nothing. The renderer reads `First`, `Capacity`, `Frame`,
		// `Acceleration`, `Drag`, `Locked`, the flipbook fields and all four
		// curves out of it, and reads nothing else.
		const effects::EmitterBlock *Block = nullptr;

		// Spawn configuration and device-owned rate counters for this block.
		// These are separate from EmitterBlock so the host fallback can stream its
		// compact runtime row without pulling curves and transforms into cache.
		//@{
		const effects::EmitterSpawnState *Spawn = nullptr;
		const effects::EmitterRuntime *Runtime = nullptr;
		//@}

		// Which block this is, from `effects::EmitterSlot::Index`.
		//
		// **The index and not only the pointer**, because the renderer keeps two
		// device tables indexed by block and a note of what it last told each
		// row. A pointer says where
		// the block is in this frame's list; the index says which block it *is*,
		// which is what survives a frame.
		uint32_t Index = 0;

		// A number that is greater each time the three rows above may have become others, unique
		// in the process, or zero from a caller who does not know. The renderer then looks at
		// the rows of all.
		uint64_t Changed = 0;

		// Which texture, by name. Invalid draws an untextured quad, which is a
		// visible flat square rather than nothing.
		core::Name Texture;

		// Store namespace that owns generated images used by this emitter.
		// Missing local images fall back to the view's authored image namespace.
		core::Name SourceWorld;

		// How many cells the flipbook has on each side. One is not a flipbook.
		//
		// **A side rather than a layout enum**, because that is what the shader
		// divides by - converting an enum to a side in the renderer would be
		// doing per emitter what `effects::FlipbookSide` already does at compile
		// time on the other side of the boundary.
		float FlipbookSide = 1.0f;

		// How far towards the eye the quads are nudged, in metres.
		float ZOffset = 0.0f;

		// How blending moves from ordinary alpha to additive, and how much the
		// world's lighting modulates the particle colour.
		//@{
		float LightEmission = 0.0f;
		float LightInfluence = 0.0f;
		//@}

		// Whether the colour is added to the target rather than blended into it.
		//
		// **Selects a pipeline and not a uniform**, because blend state is baked
		// into a pipeline. Batches are drawn blended-first then additive, so the
		// pipeline is bound twice per frame rather than once per emitter.
		bool Additive = false;

		// How a quad or a mesh is turned.
		// arch-waiver ecs-copy: a batch is one frame's picture of an emitter, read while the store moves on.
		effects::ParticleOrientation Orientation = effects::ParticleOrientation::FacingCamera;

		// Whether an untextured quad receives the analytic soft-disc mask.
		bool SoftParticles = false;

		// Metres in front of a surface over which a quad fades away, or 0.
		float DepthFade = 0.0f;

		// How many widths of its particle the glow about it is, 1 or less for none, and how
		// bright it is beside the particle.
		//@{
		float HaloSize = 0.0f;
		float HaloStrength = 0.0f;
		//@}

		// The emitter's `scene::ContentEffect` grade.
		scene::SurfaceEffect Effect = scene::SurfaceEffect::None;

		// The emitter's `Content` hook shader, or invalid for the engine's.
		core::Name Shader;

		// The emitter's mesh settings, and how brightly its colour glows, which is
		// `LightEmission` times `Brightness`. Without a mesh both are left alone.
		//@{
		// arch-waiver ecs-copy: a batch is one frame's picture of an emitter, read while the store moves on.
		effects::ParticleMesh Mesh;
		float Glow = 0.0f;
		//@}

		// Whether the particles are meshes in the G-buffer rather than quads over
		// the lit scene.
		bool Solid() const {
			return Mesh.Mesh.IsValid();
		}
	};

	// Render-local binding from an authored world to its admitted content session.
	struct WorldContentOwner {
		// Stable name of the world that authored the content references.
		core::Name World;
		// Content residency namespace admitted for that world.
		core::Name Owner;
	};

	// Makes a weather packet follow the precipitation round it. The renderer samples the weather's own
	// field on the device, so a particle shows only where its phase falls, in the wind that blows there.
	struct LocalPrecipitation {
		// Rate in mm/h the whole population stands for; heavier local rain shows no more particles.
		// Zero leaves the packet to its spawn samples alone.
		float BoundMillimetresPerHour = 0;
		// How many of the population the bound is drawn with, or zero for as many as may be drawn.
		uint32_t Particles = 0;
		// Multiplies local rates before they are compared with the bound.
		float Scale = 1;
		// Wind the spawn samples were cleared of geometry along. Their own velocities exclude it.
		core::Vector3 PathWindMetresPerSecond;
		// Whether the samples are authored, so they keep their velocity and lifetime rather than
		// falling a cleared distance at the speed the weather gives them.
		bool AuthoredSamples = false;
		// Whether hail is drawn at its local size rather than its style's alone, which then stands
		// for a 25 mm stone.
		bool SizedStones = false;
		// Whether `Rates` and `PathWindMetresPerSecond` hold everywhere round the packet, as they do
		// under the clouds of a planet, so that no weather is sampled on the device.
		bool Even = false;
		// Liquid, snow and hail in mm/h.
		core::Vector3 Rates{};
		bool operator==(const LocalPrecipitation &) const = default;
	};

	// Whether a field belongs to a tornado, which makes its sample velocities relative to the air.
	enum class VortexParticles : uint8_t {
		None = 0,
		// The field's own samples.
		Authored = 1,
		// Samples made for the vortex, which any turn about its axis leaves as likely.
		Generated = 2,
	};

	// An owned copy of authored initial conditions and the generic force field.
	// No renderer path retains or dereferences a world row.
	struct GpuParticleFieldView {
		// The authored enable, layer, count and seed request.
		scene::GpuParticleField Field;
		// Transform mapping authored local samples into world coordinates.
		core::CFrame Frame;
		// Generic nearest-ancestor vector field retained without an ECS pointer.
		scene::VectorFieldSample ForceField;
		// Source identity and observed definition epoch, including sample/style writes.
		ecs::Entity Source = ecs::NULL_ENTITY;
		// Component version used to invalidate retained particle images.
		uint64_t DefinitionRevision = 0;
		// Source-world time keeps retained images current while device positions advance.
		double Seconds = 0;
		// The origin `Frame` and the particles are relative to. They move with it.
		world::WorldOrigin Origin;
		// The source's `scene::ContentEffect` grade.
		scene::SurfaceEffect Effect = scene::SurfaceEffect::None;
		// The source's `Content` hook shader, or invalid for the engine's.
		core::Name Shader{};
		// Weather packets only. With a bound, `Field.SpawnSamples` are sorted by layer.
		LocalPrecipitation Precipitation{};
		// Tornadoes whose wind carries the particles, in place of the air round them as far as each
		// one's influence goes.
		//@{
		std::array<scene::VortexField, scene::MAX_WEATHER_VORTICES> Vortices{};
		uint32_t VortexCount = 0;
		// Multiplies their wind.
		float VortexScale = 1;
		//@}
		// What the vortex a field is sourced from did to its samples.
		VortexParticles Vortex = VortexParticles::None;
	};

	// One camera invocation in a graph-owned frame.
	//
	// Spans are borrowed for the duration of `Renderer::Render`. A batch groups
	// views by `World` and `Pipeline`, runs world-scoped nodes once for each
	// group, records every view into one command buffer, then submits once.
	//
	// @since v0.17
	// A surface drawn into its mesh's UVs and kept as textures: the baked
	// prefix of a long material layer stack. The five layers are named
	// `Output` followed by `/0` to `/4` (see `SURFACE_BAKE` in
	// `engine-surface-main.glsl` for what each holds).
	struct SurfaceBake {
		// A `bake/` surface the shader library holds.
		core::Name Shader{};
		core::Name Mesh{};
		core::Name Output{};
		// The content namespace of the shader, mesh and textures.
		core::Name Owner{};
		uint32_t Size = 1024;
		core::Name MaterialTexture0{};
		core::Name MaterialTexture1{};
		std::array<float, 16> Parameters{};
		uint16_t ParameterMask = 0;
		// What it was baked from; a new value bakes again.
		uint64_t Revision = 0;
	};

	// Faces in a wormhole mouth's cube.
	inline constexpr uint8_t CUBE_FACE_COUNT = 6;

	// One face of a cross-world wormhole mouth's environment cube, produced by
	// the far world's renderer through the portal image runtime and imported
	// here. The wormholes node copies each landed face into the stand-in
	// mouth's cube strip.
	struct WormholeImportedFace {
		// Store-local id of the stand-in mouth whose cube this face fills.
		uint64_t Mouth = 0;
		// `render::CubeFace` order: +X, -X, +Y, -Y, +Z, -Z in the mouth's axes.
		uint8_t Face = 0;
		// Renderer-local import handle, zero while none has landed.
		uint64_t Image = 0;
		// Names the request, like a portal's image key.
		core::Name Key;
	};

	// What one flat cross-world doorway shows (`DoorwayPictures`): an image of
	// the world behind it, and the camera that image was taken with.
	struct DoorwayPicture {
		// Store-local id of the mouth, in the world of the view that shows it.
		uint64_t Mouth = 0;
		// Renderer-local doorway image.
		uint64_t Image = 0;
		// Changes whenever the image is drawn again.
		uint64_t Revision = 0;
		// A point of the mouth's own world to the image's clip space.
		glm::mat4 FromWorld{1.0f};
		// The scene slot whose view looks through the same eye this frame, or
		// `NO_EYE`. That view reads the image pixel for pixel, at `Offset` plus
		// `Scale` times its own UV; every other one sees it laid on the opening.
		static constexpr size_t NO_EYE = size_t(-1);
		size_t EyeSlot = NO_EYE;
		glm::vec2 Scale{1.0f};
		glm::vec2 Offset{0.0f};
	};

	// The camera frame of one cube face at a mouth: 90 degree square faces in
	// `WormholeImportedFace::Face` order, the same frames the renderer captures
	// a local cube with, so a far world's renderer can be asked for the same.
	core::CFrame WormholeCubeFaceFrame(const core::CFrame &mouth, uint8_t face);

	// Everything one Renderer::Render call draws: the camera, the drawn instances,
	// lights, particles, weather and the target it draws into. Spans are borrowed.
	struct View {
		// Borrowed immutable solver checkpoint bytes, owned by the collected world packet.
		std::span<const std::byte> WeatherCheckpoint;
		// Trusted canonical full stream name copied from the accepted source definition.
		core::Name WeatherSimulationLayer;
		// Accepted terrain snapshot identity, checked before adopting physical checkpoint resources.
		uint32_t WeatherTerrainRevision = 1;
		// Changes only when that packet publishes or retires a checkpoint.
		uint64_t WeatherCheckpointVersion = 0;
		// Copied checkpoint identity; decoder validates these against the encoded payload.
		//@{
		uint64_t WeatherCheckpointTick = 0;
		uint64_t WeatherCheckpointEpoch = 0;
		uint32_t WeatherCheckpointRevision = 0;
		//@}
		// Immutable packed cloud density copied from the source world.
		std::optional<scene::CloudDensitySnapshot> CloudDensity;
		// The light in fog of the lamps that `Lights` has no room for, or null. `LampGlowField`
		// makes it.
		std::shared_ptr<const LampGlow> Glow;
		// Borrowed camera-packet precipitation preserves the authored particle field.
		// The owning WorldCameraFrame outlives this render invocation.
		std::span<const GpuParticleFieldView> WeatherParticles;
		// An HDR image owned by this world and viewport. The eye-image node defaults
		// to whole-eye projection; seam intermediates require its explicit projection option.
		// Zero denotes an unavailable image.
		uint64_t EyeImage = 0;
		// Nearest first, sharing EyeImageKey and the base image's capture identity.
		std::array<uint64_t, 2> EyeTransparentImages{};
		// Premultiplied world-space interface layer over the eye image.
		uint64_t EyeSpatialOverlayImage = 0;
		// Stable portal key shared by every eye-image layer.
		core::Name EyeImageKey;

		// Primary-eye body selection. Rig is a local root handle; Player is the
		// stable account identity used to resolve that root in another world.
		// Secondary views and shadow casters retain these rows.
		uint64_t EyeRig = 0;
		// Stable account identity of the first-person player, when known.
		std::optional<int64_t> EyePlayer;
		// Sorted indices into Instances. Import selection has no local ECS handle.
		std::span<const uint32_t> EyeHiddenRows;
		// The lines an upscaling frame builds the picture up to before it is fitted to the
		// view's own size, or 0 for that size. Only the views a player looks through set it.
		uint32_t UpscaledLines = 0;

		// Which retained parts of this view differ from the last completed
		// presentation. The conservative default preserves callers that do not
		// yet provide independent signatures.
		PresentationDamage Damage{
			.Scene = true,
			.GameInterface = true,
			.HostInterface = true,
			.Viewport = true,
			.Overlay = true,
			.Objects = true,
			.Particles = true,
			.Environment = true,
			.Portals = true,
		};

		// The eye transform and lens for this invocation.
		//@{
		core::CFrame CameraFrame;
		// The pose used for culling and camera-dependent collection. Empty keeps
		// ordinary views on CameraFrame. The free CameraFrame still supplies raster
		// projection, so callers can inspect from a different position while these
		// camera-dependent decisions stay anchored to VisibilityFrame.
		std::optional<core::CFrame> VisibilityFrame;
		// arch-waiver ecs-copy: each View is one render invocation, not retained world state.
		scene::Camera Camera;
		// Set by the product's completed world snapshot barrier. A queued data
		// capture only becomes Ready when this exact identity reaches its graph
		// capture node; an empty value is intentionally not a data-factory frame.
		std::string SnapshotId;
		// Identity and ordering supplied by the completed render-sample producer.
		// Motion capture refuses history when this is empty, a sequence is skipped,
		// or CameraCut marks a restore, a rebinding, another kind of projection or another
		// size. The renderer adds a lens that jumps, and keeps the history of one that zooms.
		std::string CameraTemporalId;
		uint64_t CameraTemporalSequence = 0;
		bool CameraCut = false;
		//@}

		// Returns the frame used for culling and camera-dependent collection.
		const core::CFrame &VisibilityCameraFrame() const {
			return VisibilityFrame.has_value() ? *VisibilityFrame : CameraFrame;
		}

		// Where the picture is seen from: the frame above, or far behind it for a
		// projection without a vanishing point.
		scene::Viewer SeenFrom() const;

		// Explicit clip-space projection for a fitted or portal capture. Uses
		// right-handed, Y-up, 0..1 depth coordinates for both culling and drawing.
		// Camera still supplies image limits and the background depth distance.
		std::optional<glm::mat4> Projection = {};

		// Copied lens captures keep their accepted time without changing world clocks.
		std::optional<float> LensTimeSeconds;
		// Residency namespace for copied lens shaders and textures.
		std::optional<core::Name> LensContentOwner;
		// A retained captured program group, independent of authored world content.
		uint64_t LensPrograms = 0;

		// Borrowed world data consumed by view-scoped nodes.
		//@{
		std::span<const scene::DrawInstance> Instances;
		// Caller-owned revision of the rows behind Instances. Nonzero promises
		// that the same span with the same revision holds the same rows, so
		// presentation signing hashes a list once and every camera sharing it
		// reuses that value until the revision moves. Zero hashes every call.
		uint64_t InstanceRevision = 0;
		// What was written since an earlier `InstanceRevision`, or null. Borrowed as the rows are.
		const WrittenRows *Written = nullptr;
		std::span<const DataCaptureObjectLabel> ObjectLabels;
		std::span<const DataCaptureSemanticLabel> SemanticLabels;
		std::span<const DataCapturePartLabel> PartLabels;
		bool ObjectLabelsValid = true;
		bool SemanticLabelsValid = true;
		bool PartLabelsValid = true;
		std::span<const core::CFrame> JointFrames;
		std::span<const SurfaceView> Surfaces;
		//@}

		// The offscreen destination, or null for the presenting view.
		const SceneTarget *Target = nullptr;
		// Draws the screen interface into this view too. Without it only a batch's
		// last view has one, as the cameras before it do not show it.
		bool ScreenInterface = false;

		// Which persistent renderer target bank this view owns.
		size_t Slot = 0;
		// Nonzero only for one bridge-coordinated capture group. It keeps a
		// generated physical slot from admitting an unrelated logical-slot ticket.
		uint64_t CaptureGroup = 0;

		// A stable key shared only by views of the same logical world.
		uint64_t World = 0;

		// Store incarnation paired with the retained spatial input frame.
		uint64_t SpatialStoreIdentity = 0;
		// Host-owned GUI snapshot sequence paired with this view.
		uint64_t SpatialSnapshotSequence = 0;
		// Whether to retain scene depth for this snapshot's input routing.
		bool CaptureSpatialDepth = false;
		// Whether the following requirements came from the exact staged GUI frame.
		bool SnapshotLayersKnown = false;
		// Whether the frozen frame contains screen-space drawing commands.
		bool SnapshotScreenCommands = false;
		// Whether the frozen frame contains world-space drawing commands.
		bool SnapshotSpatialCommands = false;

		// The persistent identity of that world for resident visual state. Entity
		// handles and particle block indices collide between stores, so both the
		// instance rows and particle pool use this with `World`.
		core::Name WorldName;
		// World-local generated image lookup context. Studio may draw authority
		// geometry with lighting and generated images from the displayed replica.
		core::Name ImageGraphWorldName;

		// Native rows use ContentOwner; copied rows select by SourceWorld.
		// Unbound worlds retain the shared namespace for callers without scoped content.
		// Built-in assets always use shared residency.
		core::Name ContentOwner;
		// Borrowed owner mappings for draw rows copied from other worlds.
		std::span<const WorldContentOwner> ForeignContentOwners;

		// Resolves a copied row's source world to its content residency owner.
		core::Name ContentOwnerOf(core::Name sourceWorld) const {
			if (!sourceWorld.IsValid() || sourceWorld == WorldName) return ContentOwner;
			for (const WorldContentOwner &binding : ForeignContentOwners) {
				if (binding.World == sourceWorld) return binding.Owner;
			}
			return {};
		}

		// A graph installed through `Renderer::SetPipeline`, or invalid for the default.
		core::Name Pipeline;

		// Optional request-owned limits for recursive image work. Pixels excludes
		// the primary view and is shared by portal and mirror captures.
		struct SurfaceCaptureBudget {
			// Remaining nested capture depth.
			uint32_t Depth = 0;
			// Remaining offscreen pixel allowance.
			uint64_t Pixels = 0;
		};
		// Limits shared by recursive portal and surface captures, if set.
		std::optional<SurfaceCaptureBudget> SurfaceBudget;

		// Borrowed transparent and lighting work for this view.
		//@{
		std::span<const ParticleBatch> Particles;

		// Optional source-store identity for particle and instance residency.
		// A client can share authored image/program ownership with its authority
		// while its local emitter indices, device populations and resident
		// instance rows remain independent. An absent name uses World and WorldName.
		uint64_t ParticleWorld = 0;
		core::Name ParticleWorldName;

		// Which simulation revision produced the particle blocks and seams. An
		// unchanged value needs only another device step for the new
		// visual delta; ParticleLayoutRevision separately owns ordering.
		uint64_t ParticleRevision = 0;

		// Which emitter membership and material ordering `Particles` describes.
		// Unlike ParticleRevision, this stays constant while only simulation and
		// resident block values advance.
		uint64_t ParticleLayoutRevision = 0;

		// Which resident parameter and curve-table content `Particles` names.
		uint64_t ParticleResidentRevision = 0;

		// How far to advance the particle simulation, in seconds.
		//
		// **The frame's step and not the tick's.** The device steps once per
		// rendered frame, so this is time since the last one; spawning still
		// happens on the tick, and the two agree because both are rates per
		// second.
		//
		// **Consumed by the first view of this logical world in one `Render`
		// call.** A mirror, a surface camera and the room are several pictures of
		// the same particles, so the renderer prepares the pool once and later
		// cameras reuse it even when they repeat this value. Two different worlds
		// own different pools and each may advance once. Zero draws the last
		// prepared state, which is also what a paused view wants.
		float ParticleDelta = 0.0f;

		// The origin the blocks in `Particles` are relative to. The resident
		// particles move when it does.
		//
		// arch-waiver ecs-copy: a frame's value for the renderer, which reads no store.
		world::WorldOrigin ParticleOrigin;

		// Borrowed: the world's bursts that start somewhere else than their emitter.
		std::span<const effects::ParticleBirths> ParticleBirths;

		// How many blocks the world's pool has ever handed out, from
		// `effects::ParticleSystem::Blocks`.
		//
		// **The whole list and not this frame's batches**, because the tables the
		// renderer keeps are indexed by block: sizing them to the highest block
		// drawn would re-create them - and lose what every other row held - the
		// first time a further emitter claimed a later one.
		uint32_t ParticleBlocks = 0;

		// How many slots the device pool must hold, from
		// `effects::ParticleSystem::Capacity`.
		//
		// **Declared by the caller rather than inferred from the batches**,
		// because the pool is allocated once and the blocks index into it: a
		// buffer sized to this frame's highest block would be re-created the
		// first time a further emitter claimed a later one.
		uint32_t ParticlePool = 0;

		std::span<const effects::RibbonVertex> RibbonVertices;
		std::span<const effects::RibbonRun> RibbonRuns;
		// Borrowed: which of those are face images, from the `RibbonBuffer` both
		// spans are of. Null when nobody knows, and then every one of them is
		// signed, uploaded and looked at for every picture.
		const effects::FaceImageStretch *RibbonFaces = nullptr;
		// Borrowed: the world's projected decals, or none.
		const effects::DecalFrame *Decals = nullptr;
		std::optional<GpuParticleFieldView> GpuParticles;
		// Borrowed: the world's fields of device bodies, stepped by
		// `ParticleDelta` on the same terms.
		std::span<const GpuBodyFieldView> Bodies;
		// Borrowed: the world's groups of points, from `CollectInstanceGroups`.
		std::span<const InstanceGroupView> Groups;
		// Borrowed: the colliders those fields meet, or none.
		const GpuBodyObstacles *BodyObstacles = nullptr;
		// Borrowed: the world's plants, from `CollectFoliage`.
		std::span<const FoliageFieldView> Foliage;
		// Borrowed: who walks through them, from `CollectFoliageBenders`.
		std::span<const FoliageBender> FoliageBenders;
		// Borrowed: the ways that were trodden through them, from `CollectTrampleTrail`, or none.
		const scene::TrampleTrail *Trampled = nullptr;
		// Borrowed: the world's smooth ground, from `CollectTerrain`, or none.
		const TerrainView *Terrain = nullptr;
		// The weather's wind at the eye in metres a second, which bends plants and what an authored
		// `Vertex` lets it. Without one it is `scene::BreezeOf` the lighting's clouds. Of either
		// they feel what `scene::FeltWind` leaves.
		std::optional<core::Vector3> Wind;
		std::span<const SceneLight> Lights;
		//@}

		// Borrowed faces of cross-world wormhole cubes; a stand-in's cube is
		// filled from these instead of being captured from this world.
		std::span<const WormholeImportedFace> WormholeFaces;

		// Borrowed pictures of the worlds behind this world's flat cross-world
		// doorways. A doorway with neither a picture nor a face above is closed.
		std::span<const DoorwayPicture> DoorwayPictures;

		// The doorway image this view's capture node writes, or zero.
		uint64_t DoorwayImage = 0;

		// The plane of the mouth this view looks out of, its normal pointing away
		// from the eye, or zero. A mouth that does not stand past it is not drawn.
		glm::vec4 DoorwayPlane{0.0f};

		// Distances from the eye where the scene starts to dissolve into its own
		// sky and where only sky is left, or zeroes. It hides the edge of a world
		// that is held only in part.
		glm::vec2 EdgeFade{0.0f};

		// Surfaces to bake before this view draws; each runs once per revision.
		std::span<const SurfaceBake> Bakes;

		// Rain at the eye, for the rain exposure map and `engine/rain`: the
		// liquid rate in mm/h (zero when dry), the unit direction it falls,
		// and the side in metres of the box round the eye the map covers.
		//@{
		float RainMillimetresPerHour = 0.0f;
		core::Vector3 RainDirection{0.0f, -1.0f, 0.0f};
		float RainExposureExtentMetres = 64.0f;
		//@}
		// The world's clock while rain falls or a `SurfaceWetness` exists, zero
		// otherwise; folded into the presentation signature, since wet surfaces
		// change with no other input changing.
		double RainSeconds = 0.0;
		// The world's post-skin deformers by part, and the contact-field bricks
		// their contactors name. Run once per part per frame before any pass.
		//@{
		std::span<const scene::MeshDeformRow> MeshDeformers;
		std::span<const scene::ContactBrickRow> ContactBricks;
		// World seconds the rows describe; their springs and filters advance by
		// the change, so a paused world holds still.
		double DeformSeconds = 0.0;
		// The world the rows came from, when the drawn rows are copies from
		// another world (Studio's Play client draws its replica's rows under the
		// authority's name); invalid means `WorldName`. Only rows from this world
		// are deformed.
		core::Name MeshDeformWorld;
		//@}

		// Per-world lighting used when `OverrideLighting` is true.
		scene::WorldLighting Lighting;

		// Whether to replace the renderer's current lighting for this view.
		bool OverrideLighting = false;

		// Leaves a pixel no object covers empty instead of drawing a sky there, so
		// the image can be laid over an interface.
		bool TransparentBackground = false;

		// Complete shadow domain in this world's coordinates.
		// Must be finite, ordered and contain every drawable row in this view.
		std::optional<core::AABB> DirectionalShadowBounds;

		// The editor's ground grid, which `render/GroundGrid.hpp` describes.
		using GroundGrid = render::GroundGrid;

		// This view's grid. Off unless the view says otherwise, so a client that
		// never mentions it draws none.
		GroundGrid Grid;

		// The highlights drawn over this view, as `gui::CollectHighlights` lists
		// them: up to `gui::MAX_HIGHLIGHTS` styles, and the instances each one
		// covers sorted by world then source. A source whose world is empty
		// names the view's own world. Empty draws none.
		std::span<const gui::HighlightStyle> Highlights;
		std::span<const gui::HighlightSource> HighlightSources;

		// The adornments drawn over this view by the `adornments` node, already
		// built, or null for none. Read during the `Render` call; its revision
		// decides whether they upload again.
		const AdornmentGeometry *Adornments = nullptr;

		// Boxes of probes to show with the adornments: a ball where each probe stands, lit by what is
		// baked for it, and a mirror ball for a reflection probe. One whose picture is not there is
		// grey, so a box without one belongs here too. Read during the `Render` call.
		std::span<const scene::LightProbeState> LightProbeOrbs;
		std::span<const scene::ReflectionProbeState> ReflectionProbeOrbs;
	};

}
