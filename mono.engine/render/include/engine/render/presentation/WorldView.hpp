#pragma once

// Owned presentation packets for cameras that do not own a world's active camera.
// Collect the world once after PreRender, then sample each ready camera's layers.
// These copies stay on the presentation thread and never change simulation state.
//
// @tier L12 · client

#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/presentation/Media.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/render/weather/WeatherEffects.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {
	class ShaderLibrary;
	class InterfacePass;
	enum class ShaderEdits : uint8_t;

	// Prepares one world's demanded programs on the render owner thread.
	// The library may be shared by every view using this renderer. Returns damage.
	// `edits` says whether shaders are waited for, as they are by default. Behind, the engine's
	// own stand in until they are there, so whoever draws goes on calling.
	bool PrepareWorldShaders(
		ecs::Store &store,
		core::Name owner,
		ShaderLibrary &library,
		Renderer &renderer,
		InterfacePass *interface = nullptr,
		bool postProcessing = true,
		ShaderEdits edits = {}
	);

	// Routes world-space UI to the displayed world and screen UI to the player.
	// Both hooks borrow their resources for the duration of one render call.
	class WorldViewInterface : public FrameOverlayHook {
	  public:
		// Combines borrowed spatial and screen overlay recorders.
		WorldViewInterface(FrameOverlayHook *spatial, FrameOverlayHook *screen);
		bool Prepare(void *commandBuffer) override;
		// Reports availability of the selected layer's hook.
		OverlayRecordStatus LayerAvailability(OverlayLayer layer) const override;
		// Reports command content of the selected layer's hook.
		OverlayLayerContent LayerContent(OverlayLayer layer) const override;
		// Reports the combined preparation outcome.
		OverlayRecordStatus PreparationStatus() const override;
		// Reports whether both layers prepared without drawable commands.
		bool PreparedEmpty() const override;
		bool SupportsWorldLayers() const override;
		// Reports whether the spatial hook has world-space content.
		bool HasWorldOverlay() const override;
		// Returns the number of spatial batches ready to record.
		size_t WorldBatchCount() const override;
		// Records one spatial interface batch into the active pass.
		uint32_t RecordWorldBatch(const WorldInterfaceCapture &capture, size_t batch) override;
		uint32_t RecordWorld(
			const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target
		) override;
		// Records world-space GUI and reports its completion.
		OverlayRecordStatus RecordWorldChecked(
			const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target, uint32_t &draws
		) override;
		bool AffectsScene() const override;
		std::optional<uint64_t> WorldContent(const InterfaceSight *sight) override;
		uint64_t CameraPictures(const InterfaceSight *sight) override;
		void Record(void *commandBuffer, void *pass) override;
		// Records screen-space GUI and reports its completion.
		OverlayRecordStatus RecordChecked(void *commandBuffer, void *pass) override;
		// Passes the format on to the screen layer.
		bool DrawScreenInto(uint32_t format) override;

	  private:
		FrameOverlayHook *Spatial = nullptr;
		FrameOverlayHook *Screen = nullptr;
		bool SpatialReady = false;
		bool ScreenReady = false;
	};

	// One world's published pose and camera-independent rendering inputs.
	// Noncopyable because particle batches point into the owned detached arrays.
	struct WorldViewFrame {
		WorldViewFrame() = default;
		WorldViewFrame(const WorldViewFrame &) = delete;
		WorldViewFrame &operator=(const WorldViewFrame &) = delete;

		// Published name of the source world.
		core::Name Name;
		// Live store identity that authorizes this packet.
		uint64_t Identity = 0;
		// Simulation tick represented by this packet.
		uint64_t Tick = 0;
		// Elapsed world time at Tick, in seconds.
		double Seconds = 0;
		// Fixed simulation duration represented by this packet. The particle
		// device step consumes it once when this revision reaches the renderer.
		float ParticleDelta = 0.0f;
		// Camera-independent lighting copied from the world.
		scene::WorldLighting Lighting;
		// Packed generic cloud-density snapshot supplied by the presentation host.
		std::optional<scene::CloudDensitySnapshot> CloudDensity;
		// Immutable copied checkpoint bytes; unchanged frames retain the same allocation.
		std::vector<std::byte> WeatherCheckpoint;
		// Trusted canonical stream name; source epochs avoid rebuilding paths on quiet frames.
		core::Name WeatherSimulationLayer;
		// Accepted terrain snapshot revision comes from authored controls, independently of checkpoint bytes.
		uint32_t WeatherTerrainRevision = 1;
		// Derived path cache metadata, local to this owned packet.
		//@{
		ecs::Entity WeatherSimulationLayerSource = ecs::NULL_ENTITY;
		uint64_t WeatherLayerNameWrites = 0;
		uint64_t WeatherLayerHierarchyWrites = 0;
		uint64_t WeatherLayerDefinitionWrites = 0;
		uint64_t WeatherLayerAcceptedWrites = 0;
		uint64_t WeatherLayerAcceptedMembership = 0;
		//@}
		// Local publication identity, stable across camera bindings and quiet collections.
		uint64_t WeatherCheckpointVersion = 0;
		// Semantic checkpoint metadata copied with its bytes.
		//@{
		uint64_t WeatherCheckpointTick = 0;
		uint64_t WeatherCheckpointEpoch = 0;
		uint32_t WeatherCheckpointRevision = 0;
		//@}
		// Source and observed ECS write watermark for bounded checkpoint copy decisions.
		//@{
		ecs::Entity WeatherCheckpointSource = ecs::NULL_ENTITY;
		uint64_t WeatherCheckpointChangeVersion = 0;
		//@}

		// Renderable instances in presentation order, when no sink took them.
		std::vector<scene::DrawInstance> Instances;
		// The rows this packet draws: `Instances`, or the storage a
		// `DrawRowSink` handed the collect. Read this, not `Instances`; a frame
		// filled by hand may leave it unset, and `BindWorldView` then reads
		// `Instances`.
		std::span<scene::DrawInstance> Rows;
		// The source list's `DrawList::RowsRevision` folded with the surface
		// slot assignment applied to this copy, for `View::InstanceRevision`.
		uint64_t InstanceRevision = 0;
		// `DrawList::Written` for this copy.
		WrittenRows Written;
		// Object labels for capture output.
		std::vector<DataCaptureObjectLabel> ObjectLabels;
		// Semantic labels for capture output.
		std::vector<DataCaptureSemanticLabel> SemanticLabels;
		// Part labels for capture output.
		std::vector<DataCapturePartLabel> PartLabels;
		// Whether ObjectLabels was produced without overflow.
		bool ObjectLabelsValid = true;
		// Whether SemanticLabels was produced without overflow.
		bool SemanticLabelsValid = true;
		// Whether PartLabels was produced without overflow.
		bool PartLabelsValid = true;
		// Skin joint frames referenced by skinned instances.
		std::vector<core::CFrame> Joints;
		// Surface slots requested by the world.
		std::vector<scene::SurfaceSlot> Slots;
		// Whether the world has a wormhole mouth that leads to another world.
		bool CrossWorld = false;
		// Long layer stacks' prefixes to bake into their parts' UVs.
		std::vector<SurfaceBake> Bakes;
		// `Workspace.RainExposureExtent`, and whether any `SurfaceWetness` is enabled.
		float RainExposureExtentMetres = 64.0f;
		bool HasSurfaceWetness = false;
		// Post-skin deformer rows, by part, and the bricks they name.
		scene::MeshDeformRows MeshDeformers;
		// Detached particle data owned by this packet.
		ParticleFrame Particles;
		// The world's projected decals.
		effects::DecalFrame Decals;
		// Device-local generic particles. This is a copied request and field,
		// never a borrowed ECS row.
		std::optional<GpuParticleFieldView> GpuParticles;
		// The world's fields of device bodies, copied the same way.
		std::vector<GpuBodyFieldView> Bodies;
		// The world's groups of points, as handles to blocks that never change.
		std::vector<InstanceGroupView> Groups;
		// The colliders those fields meet.
		GpuBodyObstacles BodyObstacles;
		// The world's plants, as handles to batches that never change.
		std::vector<FoliageFieldView> Foliage;
		std::vector<FoliageBender> FoliageBenders;
		scene::TrampleTrail Trampled;
		// The world's smooth ground, as handles to bricks that never change.
		std::optional<TerrainView> Terrain;
		// Bytes this packet has copied out of the store since it was made. A quiet
		// collection adds none.
		//@{
		uint64_t CopiedCheckpointBytes = 0;
		uint64_t CopiedParticleSampleBytes = 0;
		//@}
	};

	// One camera's light selection, surface demand, facing ribbons and spatial
	// interface commands.
	struct WorldCameraFrame {
		// Camera-local copied weather consumers and their reusable derived packet.
		WeatherEffectsFrame WeatherEffects;
		// Camera-local selection of the world's bounded participating-media set.
		std::array<scene::VolumeState, scene::MAX_SCENE_VOLUMES> Volumes{};
		// Number of selected volumes in `Volumes`.
		size_t VolumeCount = 0;
		// Lights selected for this camera.
		std::vector<SceneLight> Lights;
		// What they are ordered by.
		LightReceivers Receivers;
		// What the lights over that selection scatter in `Volumes`.
		//@{
		LampGlowField GlowField;
		std::shared_ptr<const LampGlow> Glow;
		//@}
		// Surface views demanded by this camera.
		std::vector<SurfaceView> Surfaces;
		// Camera-facing ribbon geometry.
		effects::RibbonBuffer Ribbons;
		// Compiled game interface for this camera.
		gui::Compiled Compiled;
		// World-space interface commands.
		gui::DrawList SpatialCommands;
		// Collectors that own spatial interface resources.
		std::vector<SpatialCollector> SpatialCollectors;
		// Particles of the emitters in `SpatialCommands`.
		effects::InterfaceParticleFrame InterfaceParticles;
	};

	// The live presentation owner authorizes a retained packet by name and store identity.
	struct WorldViewBinding {
		// Live store identity that authorizes the binding.
		uint64_t World = 0;
		// Published name of the bound world.
		core::Name Name;
		// Store incarnation expected by the binding.
		uint64_t Identity = 0;
		// Content namespace used for local asset resolution.
		core::Name ContentOwner;
		// Additional content namespaces visible to the view.
		std::span<const WorldContentOwner> ForeignContentOwners;
		// Render pipeline selected for this view.
		core::Name Pipeline;
	};

	// Borrows a complete world packet at the caller's current camera, target and slot.
	// Camera layers must be collected for that camera from the same live store.
	// Refusal leaves the view unchanged. Packets and owner bindings outlive the render.
	// Body selection, surface requests and presentation damage remain caller-owned.
	bool BindWorldView(
		const WorldViewFrame &frame,
		const WorldCameraFrame &camera,
		const WorldViewBinding &binding,
		View &view
	);

	// Copies the published pose and palette, preserving replica interpolation.
	// Does not run presentation or rebuild transforms. Missing DrawList yields an
	// empty geometry layer. All particle pointers are detached before returning.
	void CollectWorldView(ecs::Store &store, core::Name owner, WorldViewFrame &frame);

	// Storage a collect copies its rows into instead of the packet's own
	// `Instances`, such as a compositor's channel slot, so a large list is
	// copied once rather than into the packet and then again into the slot.
	// The rows stay the sink's; the packet only points at them.
	struct DrawRowSink {
		// Room for exactly `rows` rows beside `joints` joint frames, or an
		// empty span to keep the packet's own copy.
		std::function<std::span<scene::DrawInstance>(size_t rows, size_t joints)> Open{};
		// Copied rows that name no source world take this one, and a skin range
		// past the joints is dropped, as `client::Compositor::Publish` does. Must
		// be the collect's `owner`, or the sink is not used.
		core::Name SourceWorld;
		// The rows the sink took last, when those are `rows` rows beside `joints` joint
		// frames of this nonzero `WorldViewFrame::InstanceRevision`. Nothing is copied then.
		// Empty when it has others. Unset for a sink that keeps none.
		std::function<std::span<scene::DrawInstance>(uint64_t revision, size_t rows, size_t joints)> Held{};
		// What was written since the rows that still stand in what `Open` just gave, up to
		// the last `WorldViewFrame::InstanceRevision` the sink took. Only that and what the
		// list says it wrote since is copied then. Null when nobody knows what stands there,
		// and unset for a sink that never does.
		std::function<const WrittenRows *()> Missed{};
	};

	// `CollectWorldView` copying the rows into `sink` when it has room.
	void
	CollectWorldView(ecs::Store &store, core::Name owner, WorldViewFrame &frame, const DrawRowSink &sink);

	// Marks the drawn rows of deformed parts: no lower level of detail stands
	// in for them, and a part with a subdividing `WrinkleMesh` draws its split
	// mesh (`WrinkleMeshName`), which the post-skin stage registers. Returns a
	// signature of what it changed, for the rows' revision.
	uint64_t ApplyMeshDeformers(std::span<scene::DrawInstance> instances, const scene::MeshDeformRows &rows);

	// The name a part's mesh split `subdivision` times is drawn under.
	core::Name WrinkleMeshName(core::Name source, int32_t subdivision);

	// The part of `CollectWorldCamera` a scene needs: lights, volumes, surface
	// views, facing ribbons and weather for this camera. Leaves the interface
	// alone, so no layout in the store moves.
	void CollectWorldCameraScene(
		ecs::Store &store, const View &view, const core::Vector2 &extent, WorldCameraFrame &frame
	);

	// Points a view's camera-local layers at `frame`, which must outlive the
	// render. `seconds` is the world's clock, read while rain falls.
	void BindWorldCameraScene(const WorldCameraFrame &frame, double seconds, View &view);

	// Uses the supplied camera and target size without replacing ActiveCamera.
	// Only spatial collectors enter the packet; the player's screen UI has its
	// own owner. The world must already have completed its presentation phase.
	// A frozen capture compiles camera-dependent GUI in a copied store so its
	// retained source snapshot stays byte-identical. `fonts` is the package of the
	// pass that draws it, see `InterfacePass::FontPackageForCompile`; without one
	// text is drawn unshaped and in Latin letters only.
	void CollectWorldCamera(
		ecs::Store &store,
		const View &view,
		const core::Vector2 &extent,
		WorldCameraFrame &frame,
		bool frozen = false,
		const gui::FontPackage *fonts = nullptr
	);

}
