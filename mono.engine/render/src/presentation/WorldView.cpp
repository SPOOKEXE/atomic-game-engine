#include "EnvironmentModes.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/gui/Components.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Runtime.hpp>
#include <engine/weather/StatefulRuntime.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <typeinfo>

namespace engine::render {
	namespace {
		void RetireWeatherCheckpoint(WorldViewFrame &frame) {
			if (!frame.WeatherCheckpoint.empty()) {
				std::vector<std::byte>{}.swap(frame.WeatherCheckpoint);
				frame.WeatherCheckpointVersion =
					frame.WeatherCheckpointVersion == UINT64_MAX ? 1 : frame.WeatherCheckpointVersion + 1;
			}
			frame.WeatherCheckpointTick = 0;
			frame.WeatherCheckpointEpoch = 0;
			frame.WeatherCheckpointRevision = 0;
			frame.WeatherCheckpointSource = ecs::NULL_ENTITY;
		}

		void CollectWeatherSimulationLayer(ecs::Store &store, WorldViewFrame &frame, bool newWorld) {
			const auto &environment = frame.Lighting.EnvironmentState;
			frame.WeatherTerrainRevision = environment.HasWeatherCompute && environment.Weather.Enabled
											   ? environment.Weather.TerrainRevision
											   : 0;
			if (!environment.HasWeatherCompute || !environment.Weather.Enabled ||
				environment.CloudProvider == ecs::NULL_ENTITY) {
				frame.WeatherSimulationLayer = {};
				frame.WeatherSimulationLayerSource = ecs::NULL_ENTITY;
				return;
			}
			store.Observe<ecs::InstanceName>();
			store.Observe<ecs::Hierarchy>();
			store.Observe<scene::WeatherCompute>();
			store.Observe<scene::WeatherAcceptedDefinition>();
			const auto nameWrites = store.ComponentChangeVersion<ecs::InstanceName>();
			const auto hierarchyWrites = store.ComponentChangeVersion<ecs::Hierarchy>();
			const auto definitionWrites = store.ComponentChangeVersion<scene::WeatherCompute>();
			const auto acceptedWrites = store.ComponentChangeVersion<scene::WeatherAcceptedDefinition>();
			const auto acceptedMembership =
				store.ComponentMembershipVersion<scene::WeatherAcceptedDefinition>();
			const bool changed = newWorld ||
								 frame.WeatherSimulationLayerSource != environment.CloudProvider ||
								 frame.WeatherLayerNameWrites != nameWrites ||
								 frame.WeatherLayerHierarchyWrites != hierarchyWrites ||
								 frame.WeatherLayerDefinitionWrites != definitionWrites ||
								 frame.WeatherLayerAcceptedWrites != acceptedWrites ||
								 frame.WeatherLayerAcceptedMembership != acceptedMembership;
			// Accepted identity survives pending renames. Prefer the existing ECS-owned
			// string so even a changed world need not allocate another temporary path.
			std::string_view canonical;
			if (const auto *accepted = store.Get<scene::WeatherAcceptedDefinition>(environment.CloudProvider))
				canonical = accepted->Layer;
			if (canonical.empty()) {
				if (const auto *cache = store.Resource<weather::WeatherRuntimeCache>())
					for (const auto &layer : cache->Layers)
						if (layer.Provider == environment.CloudProvider && !layer.AmbiguousIdentity) {
							canonical = layer.Layer;
							break;
						}
			}
			if (!canonical.empty()) {
				if (canonical.size() > scene::MAX_WEATHER_STREAM_LAYER_BYTES)
					frame.WeatherSimulationLayer = {};
				else if (frame.WeatherSimulationLayer.Text() != canonical)
					frame.WeatherSimulationLayer = core::Name(canonical);
			} else if (changed) {
				const auto layer = weather::WeatherLayerName(store, environment.CloudProvider);
				frame.WeatherSimulationLayer = layer.empty() ? core::Name{} : core::Name(layer);
			}
			frame.WeatherSimulationLayerSource = environment.CloudProvider;
			frame.WeatherLayerNameWrites = nameWrites;
			frame.WeatherLayerHierarchyWrites = hierarchyWrites;
			frame.WeatherLayerDefinitionWrites = definitionWrites;
			frame.WeatherLayerAcceptedWrites = acceptedWrites;
			frame.WeatherLayerAcceptedMembership = acceptedMembership;
		}

		void CollectWeatherCheckpoint(ecs::Store &store, WorldViewFrame &frame, bool newWorld) {
			const auto &environment = frame.Lighting.EnvironmentState;
			store.Observe<weather::StatefulWeatherCheckpoint>();
			const auto changeVersion = store.ComponentChangeVersion<weather::StatefulWeatherCheckpoint>();
			const bool medium =
				environment.CloudLayer.Cover > 0 && environment.CloudLayer.Density > 0 &&
				(environment.CloudLayer.Enabled ||
				 (environment.Weather.ShadowsEnabled && environment.Weather.ShadowStrength > 0 &&
				  environment.Weather.ShadowDistanceMetres > 0));
			const auto *checkpoint =
				environment.HasWeatherCompute && environment.Weather.Enabled && environment.HasClouds &&
						medium && scene::ValidWeatherCompute(environment.Weather) &&
						environment.Weather.Mode == scene::WeatherMode::Stateful
					? store.Get<weather::StatefulWeatherCheckpoint>(environment.CloudProvider)
					: nullptr;
			if (!checkpoint || checkpoint->Bytes.empty() ||
				checkpoint->Bytes.size() > weather::CheckpointLimits{}.MaximumBytes ||
				checkpoint->Epoch == 0 || checkpoint->Revision != environment.Weather.DefinitionRevision ||
				(environment.HasWeatherClock && checkpoint->Epoch != environment.Clock.Epoch)) {
				RetireWeatherCheckpoint(frame);
				frame.WeatherCheckpointChangeVersion = changeVersion;
				return;
			}
			const bool replaced = newWorld || frame.WeatherCheckpointSource != environment.CloudProvider ||
								  frame.WeatherCheckpointTick != checkpoint->Tick ||
								  frame.WeatherCheckpointEpoch != checkpoint->Epoch ||
								  frame.WeatherCheckpointRevision != checkpoint->Revision;
			const bool changed = changeVersion != frame.WeatherCheckpointChangeVersion;
			// Dirty rows identify same-metadata edits until ClearChanges. Past that
			// watermark, a missed write requires a conservative refresh of this one provider.
			const bool selectedChanged =
				changed && (store.Changed<weather::StatefulWeatherCheckpoint>(environment.CloudProvider) ||
							frame.WeatherCheckpointChangeVersion <
								store.ComponentClearedChangeVersion<weather::StatefulWeatherCheckpoint>());
			if (replaced || frame.WeatherCheckpoint.empty() ||
				(selectedChanged && frame.WeatherCheckpoint != checkpoint->Bytes)) {
				ENGINE_PROFILE_CAT("weather checkpoint collect", core::ProfileCategory::Weather);
				frame.WeatherCheckpoint = checkpoint->Bytes;
				frame.WeatherCheckpointSource = environment.CloudProvider;
				frame.WeatherCheckpointTick = checkpoint->Tick;
				frame.WeatherCheckpointEpoch = checkpoint->Epoch;
				frame.WeatherCheckpointRevision = checkpoint->Revision;
				frame.WeatherCheckpointVersion =
					frame.WeatherCheckpointVersion == UINT64_MAX ? 1 : frame.WeatherCheckpointVersion + 1;
				frame.CopiedCheckpointBytes += checkpoint->Bytes.size();
				core::Metrics::Count("render.weather.checkpoint_collect_bytes", checkpoint->Bytes.size());
				core::Metrics::Count("render.weather.checkpoint_collect_copies", 1);
			}
			frame.WeatherCheckpointChangeVersion = changeVersion;
		}
	}

	bool PrepareWorldShaders(
		ecs::Store &store,
		core::Name owner,
		ShaderLibrary &library,
		Renderer &renderer,
		InterfacePass *interface,
		bool postProcessing,
		ShaderEdits edits
	) {
		ENGINE_PROFILE_CAT("world shaders prepare", core::ProfileCategory::Render);
		library.Refresh(store, owner, edits);
		library.RefreshLenses(store, owner, edits);
		for (const auto name : library.Changed()) {
			const auto *module = library.Find(name, owner);
			if (module != nullptr && !module->Error.empty())
				ENGINE_WARN("shader '{}': {}", name.Text(), module->Error);
		}
		for (const auto name : library.ChangedLenses()) {
			const auto *module = library.FindLens(name, owner);
			if (module != nullptr && !module->Error.empty())
				ENGINE_WARN("lens shader '{}': {}", name.Text(), module->Error);
		}
		std::vector<core::Name> materials, lenses, pictures, passes;
		(void)scene::DemandedPassShaders(store, passes);
		(void)scene::DemandedSurfaceShaders(store, materials);
		scene::DemandedLensShaders(store, lenses);
		const auto grade = postProcessing ? scene::PostProcessShaderOf(store) : core::Name{};
		// What something is drawn with is made first, as it has a stand-in until then. Asked
		// only while the device lacks one, as it walks every surface.
		const auto lacks = [&](bool (Renderer::*has)(const core::Name &, core::Name) const) {
			return [&, has](const core::Name &name) {
				const auto *module = library.Find(name, owner);
				return module != nullptr && !module->CodeHash.IsZero() && !module->Content &&
					   !(renderer.*has)(name, owner);
			};
		};
		if (edits == ShaderEdits::Behind && (std::ranges::any_of(materials, lacks(&Renderer::HasShader)) ||
											 std::ranges::any_of(passes, lacks(&Renderer::HasPassShader)))) {
			std::vector<core::Name> idle;
			(void)scene::IdleShaders(store, idle);
			for (auto *names : {&materials, &passes})
				std::ranges::stable_partition(*names, [&](const core::Name &name) {
					return std::ranges::find(idle, name) == idle.end();
				});
		}
		const bool deviceChanged =
			renderer.PrepareShaders(library, materials, lenses, grade, owner, passes, edits);
		if (interface == nullptr) return deviceChanged;
		gui::DemandedShaders(store, pictures);
		const bool ownerChanged = interface->SetContentOwner(owner);
		return interface->RefreshShaders(pictures, library, owner) > 0 || deviceChanged || ownerChanged;
	}

	WorldViewInterface::WorldViewInterface(FrameOverlayHook *spatial, FrameOverlayHook *screen)
		: Spatial(spatial), Screen(screen) {}

	OverlayRecordStatus WorldViewInterface::LayerAvailability(OverlayLayer layer) const {
		if (typeid(*this) != typeid(WorldViewInterface)) return OverlayRecordStatus::Unknown;
		const FrameOverlayHook *hook = layer == OverlayLayer::Spatial ? Spatial : Screen;
		return hook ? hook->LayerAvailability(layer) : OverlayRecordStatus::Failed;
	}

	OverlayLayerContent WorldViewInterface::LayerContent(OverlayLayer layer) const {
		if (typeid(*this) != typeid(WorldViewInterface)) return OverlayLayerContent::Unknown;
		const FrameOverlayHook *hook = layer == OverlayLayer::Spatial ? Spatial : Screen;
		return hook ? hook->LayerContent(layer) : OverlayLayerContent::Empty;
	}

	bool WorldViewInterface::Prepare(void *commandBuffer) {
		SpatialReady = Spatial && Spatial->Prepare(commandBuffer);
		ScreenReady = Screen == Spatial ? SpatialReady : Screen && Screen->Prepare(commandBuffer);
		return SpatialReady || ScreenReady;
	}

	OverlayRecordStatus WorldViewInterface::PreparationStatus() const {
		if (typeid(*this) != typeid(WorldViewInterface)) return OverlayRecordStatus::Unknown;
		const auto spatial = Spatial ? Spatial->PreparationStatus() : OverlayRecordStatus::Complete;
		const auto screen = Screen ? Screen->PreparationStatus() : OverlayRecordStatus::Complete;
		if (spatial == OverlayRecordStatus::Failed || screen == OverlayRecordStatus::Failed)
			return OverlayRecordStatus::Failed;
		if (spatial == OverlayRecordStatus::Unknown || screen == OverlayRecordStatus::Unknown)
			return OverlayRecordStatus::Unknown;
		return OverlayRecordStatus::Complete;
	}

	bool WorldViewInterface::PreparedEmpty() const {
		return typeid(*this) == typeid(WorldViewInterface) && !SpatialReady && !ScreenReady &&
			   (!Spatial || Spatial->PreparedEmpty()) && (!Screen || Screen->PreparedEmpty());
	}

	bool WorldViewInterface::SupportsWorldLayers() const {
		return !Spatial || Spatial->SupportsWorldLayers();
	}
	bool WorldViewInterface::HasWorldOverlay() const {
		return Spatial && Spatial->HasWorldOverlay();
	}

	size_t WorldViewInterface::WorldBatchCount() const {
		return SpatialReady ? Spatial->WorldBatchCount() : 0;
	}

	uint32_t WorldViewInterface::RecordWorldBatch(const WorldInterfaceCapture &capture, size_t batch) {
		return SpatialReady ? Spatial->RecordWorldBatch(capture, batch) : 0;
	}

	uint32_t WorldViewInterface::RecordWorld(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target
	) {
		return SpatialReady ? Spatial->RecordWorld(capture, alwaysOnTop, target) : 0;
	}

	OverlayRecordStatus WorldViewInterface::RecordWorldChecked(
		const WorldInterfaceCapture &capture, bool alwaysOnTop, WorldColourTarget target, uint32_t &draws
	) {
		if (typeid(*this) != typeid(WorldViewInterface)) {
			return FrameOverlayHook::RecordWorldChecked(capture, alwaysOnTop, target, draws);
		}
		if (!SpatialReady) {
			draws = 0;
			return (!Spatial || Spatial->PreparedEmpty()) ? OverlayRecordStatus::Complete
														  : OverlayRecordStatus::Failed;
		}
		return Spatial->RecordWorldChecked(capture, alwaysOnTop, target, draws);
	}

	bool WorldViewInterface::AffectsScene() const {
		return Spatial && Spatial->AffectsScene();
	}

	std::optional<uint64_t> WorldViewInterface::WorldContent(const InterfaceSight *sight) {
		if (typeid(*this) != typeid(WorldViewInterface)) return std::nullopt;
		return SpatialReady ? Spatial->WorldContent(sight) : 0;
	}

	uint64_t WorldViewInterface::CameraPictures(const InterfaceSight *sight) {
		if (typeid(*this) != typeid(WorldViewInterface)) return FrameOverlayHook::CameraPictures(sight);
		return SpatialReady ? Spatial->CameraPictures(sight) : 0;
	}

	void WorldViewInterface::Record(void *commandBuffer, void *pass) {
		if (ScreenReady) Screen->Record(commandBuffer, pass);
	}

	bool WorldViewInterface::DrawScreenInto(uint32_t format) {
		return Screen == nullptr || Screen->DrawScreenInto(format);
	}

	OverlayRecordStatus WorldViewInterface::RecordChecked(void *commandBuffer, void *pass) {
		if (typeid(*this) != typeid(WorldViewInterface)) {
			return FrameOverlayHook::RecordChecked(commandBuffer, pass);
		}
		if (ScreenReady) return Screen->RecordChecked(commandBuffer, pass);
		return (!Screen || Screen->PreparedEmpty()) ? OverlayRecordStatus::Complete
													: OverlayRecordStatus::Failed;
	}

	namespace {
		// The bakes a world's long layer stacks ask for, with each part's values.
		void CollectSurfaceBakes(const ecs::Store &store, std::vector<SurfaceBake> &out) {
			out.clear();
			std::vector<scene::LayerBake> bakes;
			scene::LayerBakesOf(store, bakes);
			for (const scene::LayerBake &bake : bakes) {
				const auto *visual = store.Get<scene::Visual>(bake.Part);
				const auto *appearance = store.Get<scene::SurfaceAppearance>(bake.Part);
				if (visual == nullptr || appearance == nullptr || !visual->Mesh.IsValid()) continue;
				SurfaceBake row;
				row.Shader = bake.Shader;
				row.Mesh = visual->Mesh;
				row.Output = bake.Output;
				row.Size = scene::LAYER_BAKE_SIZE;
				row.Revision = bake.Revision;
				// The part's values as it draws them, without the bake's own slot.
				const auto texture = [&](const core::Name &own, const core::Name &shared, uint8_t slot) {
					if (appearance->BakedTexture.IsValid() && appearance->BakedSlot == slot)
						return core::Name{};
					return own.IsValid() ? own : shared;
				};
				row.MaterialTexture0 = texture(appearance->MaterialTexture0, appearance->SharedTexture0, 0);
				row.MaterialTexture1 = texture(appearance->MaterialTexture1, appearance->SharedTexture1, 1);
				for (size_t index = 0; index < row.Parameters.size(); ++index)
					row.Parameters[index] = (appearance->MaterialParameterMask >> index & 1u) != 0
												? appearance->MaterialParameters[index]
												: appearance->SharedParameters[index];
				row.ParameterMask = static_cast<uint16_t>(
					(appearance->MaterialParameterMask | appearance->SharedParameterMask) & bake.ValueMask
				);
				out.push_back(row);
			}
		}
	}

	bool BindWorldView(
		const WorldViewFrame &frame,
		const WorldCameraFrame &camera,
		const WorldViewBinding &binding,
		View &view
	) {
		if (!binding.Name.IsValid() || frame.Name != binding.Name || binding.Identity == 0 ||
			frame.Identity != binding.Identity)
			return false;
		view.World = binding.World;
		view.WorldName = frame.Name;
		view.ContentOwner = binding.ContentOwner;
		view.ForeignContentOwners = binding.ForeignContentOwners;
		view.Pipeline = binding.Pipeline;
		view.Instances = frame.Rows.data() != nullptr ? frame.Rows : std::span(frame.Instances);
		view.InstanceRevision = frame.InstanceRevision;
		view.Written = &frame.Written;
		view.ObjectLabels = frame.ObjectLabels;
		view.SemanticLabels = frame.SemanticLabels;
		view.PartLabels = frame.PartLabels;
		view.ObjectLabelsValid = frame.ObjectLabelsValid;
		view.SemanticLabelsValid = frame.SemanticLabelsValid;
		view.PartLabelsValid = frame.PartLabelsValid;
		view.JointFrames = frame.Joints;
		view.Lighting = frame.Lighting;
		view.CloudDensity = frame.CloudDensity;
		view.WeatherCheckpoint = frame.WeatherCheckpoint;
		view.WeatherSimulationLayer = frame.WeatherSimulationLayer;
		view.WeatherTerrainRevision = frame.WeatherTerrainRevision;
		view.WeatherCheckpointVersion = frame.WeatherCheckpointVersion;
		view.WeatherCheckpointTick = frame.WeatherCheckpointTick;
		view.WeatherCheckpointEpoch = frame.WeatherCheckpointEpoch;
		view.WeatherCheckpointRevision = frame.WeatherCheckpointRevision;
		view.Particles = frame.Particles.Batches;
		view.ParticleWorld = binding.World;
		view.ParticleWorldName = frame.Name;
		view.ParticleRevision = frame.Particles.Revision;
		view.ParticleLayoutRevision = frame.Particles.LayoutRevision;
		view.ParticleResidentRevision = frame.Particles.ResidentRevision;
		view.ParticlePool = frame.Particles.Pool;
		view.ParticleDelta = frame.ParticleDelta;
		view.ParticleOrigin = frame.Particles.Origin;
		view.ParticleBirths = frame.Particles.Births;
		view.ParticleBlocks = frame.Particles.BlockCount;
		view.Decals = &frame.Decals;
		view.GpuParticles = frame.GpuParticles;
		if (view.GpuParticles)
			core::Metrics::Count(
				"render.gpu_particle_field.sample_bind_bytes",
				view.GpuParticles->Field.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample)
			);
		view.Bodies = frame.Bodies;
		view.Groups = frame.Groups;
		view.Foliage = frame.Foliage;
		view.FoliageBenders = frame.FoliageBenders;
		view.Trampled = &frame.Trampled;
		view.Terrain = frame.Terrain ? &*frame.Terrain : nullptr;
		view.BodyObstacles = &frame.BodyObstacles;
		view.Bakes = frame.Bakes;
		view.RainExposureExtentMetres = frame.RainExposureExtentMetres;
		view.RainSeconds = frame.HasSurfaceWetness ? frame.Seconds : 0.0;
		BindWorldCameraScene(camera, frame.Seconds, view);
		view.MeshDeformers = frame.MeshDeformers.Rows;
		view.ContactBricks = frame.MeshDeformers.Bricks;
		view.DeformSeconds = frame.Seconds;
		view.EyeImage = 0;
		view.EyeTransparentImages = {};
		view.EyeSpatialOverlayImage = 0;
		view.EyeImageKey = {};
		view.LensPrograms = 0;
		view.LensContentOwner.reset();
		view.LensTimeSeconds = static_cast<float>(frame.Seconds);
		return true;
	}

	// What `ApplyMeshDeformers` answers when nothing deforms.
	static constexpr uint64_t UNDEFORMED = 1;

	uint64_t ApplyMeshDeformers(std::span<scene::DrawInstance> instances, const scene::MeshDeformRows &rows) {
		uint64_t revision = UNDEFORMED;
		if (rows.Rows.empty()) return revision;
		for (scene::DrawInstance &instance : instances) {
			const auto row = std::lower_bound(
				rows.Rows.begin(),
				rows.Rows.end(),
				instance.Source,
				[](const scene::MeshDeformRow &r, uint64_t part) { return r.Part < part; }
			);
			if (row == rows.Rows.end() || row->Part != instance.Source) continue;
			// The stage replaces the drawn vertices, so no lower level may stand in.
			instance.LodStrategyMode = scene::LodStrategy::None;
			instance.LodLevels = 1;
			revision = scene::MixSignature(revision, instance.Source);
			// Idempotent: a host may apply this to rows a collect already marked.
			if (row->Wrinkle && row->Wrinkle->Subdivision > 0 && instance.Mesh.IsValid() &&
				instance.Mesh.Text().find("#wrinkle") == std::string_view::npos) {
				instance.Mesh = WrinkleMeshName(instance.Mesh, row->Wrinkle->Subdivision);
				revision = scene::MixSignature(revision, instance.Mesh.Id());
			}
		}
		return revision;
	}

	core::Name WrinkleMeshName(core::Name source, int32_t subdivision) {
		return core::Name(
			std::string(source.Text()) + "#wrinkle" + std::to_string(std::clamp(subdivision, 1, 3))
		);
	}

	namespace {
		// Rows per job when a draw list is copied over the pool. The copy is
		// memory bound, so more threads means more loads in flight.
		constexpr size_t DRAW_ROW_COPY_GRAIN = 2048;

		// Copies a draw list into a frame's rows. Sized once, so a steady list
		// neither reallocates nor value-initialises rows about to be overwritten.
		void
		CopyDrawRows(std::span<const scene::DrawInstance> source, std::vector<scene::DrawInstance> &rows) {
			ENGINE_DELTA("render.world.rows.copy");
			rows.resize(source.size());
			scene::DrawInstance *const out = rows.data();
			parallel::Jobs::For(source.size(), DRAW_ROW_COPY_GRAIN, [&](size_t begin, size_t end) {
				std::memcpy(out + begin, source.data() + begin, (end - begin) * sizeof(scene::DrawInstance));
			});
		}

		// Rows copied per batch when a sink's rows are stamped, small enough
		// that a batch is still in cache when it is stamped.
		constexpr size_t STAMP_BATCH = 64;

		// Stamps a copied row as `client::Compositor::Publish` does: one that names no
		// world takes `world`, and a skin range past `joints` is dropped.
		void StampDrawRow(scene::DrawInstance &row, core::Name world, size_t joints) {
			if (!row.SourceWorld.IsValid()) row.SourceWorld = world;
			if (row.SkinCount != 0 && static_cast<uint64_t>(row.SkinFirst) + row.SkinCount > joints) {
				row.SkinFirst = 0;
				row.SkinCount = 0;
			}
		}

		// Copies a draw list into a sink's rows and stamps each.
		void StampDrawRows(
			std::span<const scene::DrawInstance> source,
			std::span<scene::DrawInstance> rows,
			core::Name world,
			size_t joints
		) {
			ENGINE_DELTA("render.world.rows.stamp");
			parallel::Jobs::For(source.size(), DRAW_ROW_COPY_GRAIN, [&](size_t begin, size_t end) {
				for (size_t first = begin; first < end; first += STAMP_BATCH) {
					const size_t count = std::min(STAMP_BATCH, end - first);
					std::memcpy(
						rows.data() + first, source.data() + first, count * sizeof(scene::DrawInstance)
					);
					for (size_t at = first; at < first + count; at++) {
						StampDrawRow(rows[at], world, joints);
					}
				}
			});
		}

		// Makes `rows`, which hold an earlier state of `source`, what `StampDrawRows` would
		// make them. `missed` and `written` tell what was written since, and what they do not
		// list has another `Frame` at most.
		void RenewDrawRows(
			std::span<const scene::DrawInstance> source,
			std::span<scene::DrawInstance> rows,
			core::Name world,
			size_t joints,
			const WrittenRows &missed,
			const WrittenRows &written
		) {
			if (missed.Moved || written.Moved) {
				ENGINE_DELTA("render.world.rows.move");
				parallel::Jobs::For(source.size(), DRAW_ROW_COPY_GRAIN, [&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++)
						rows[at].Frame = source[at].Frame;
				});
			}
			for (const WrittenRows *report : {&missed, &written})
				for (const uint32_t row : report->Listed()) {
					if (row >= rows.size()) continue;
					std::memcpy(&rows[row], &source[row], sizeof(scene::DrawInstance));
					StampDrawRow(rows[row], world, joints);
				}
		}
	}

	// Both `CollectWorldView`s; `sink` may be null.
	static void Collect(ecs::Store &store, core::Name owner, WorldViewFrame &frame, const DrawRowSink *sink);

	void CollectWorldView(ecs::Store &store, core::Name owner, WorldViewFrame &frame) {
		Collect(store, owner, frame, nullptr);
	}

	void
	CollectWorldView(ecs::Store &store, core::Name owner, WorldViewFrame &frame, const DrawRowSink &sink) {
		Collect(store, owner, frame, &sink);
	}

	static void Collect(ecs::Store &store, core::Name owner, WorldViewFrame &frame, const DrawRowSink *sink) {
		ENGINE_PROFILE_CAT("world view collect", core::ProfileCategory::Render);
		const ecs::WorldTime time = store.Time();
		// A collected packet can be rebound for another camera while its source
		// world is paused. Only a new source or world tick carries time to the device pool.
		const bool newWorld = frame.Name != owner || frame.Identity != store.Identity();
		const bool advanced = newWorld || time.Tick != frame.Tick;
		frame.Name = owner;
		frame.Identity = store.Identity();
		frame.Tick = time.Tick;
		frame.Seconds = time.Elapsed;
		frame.ParticleDelta = advanced ? time.Delta : 0.0f;
		effects::CollectDecals(store, frame.Decals);
		bool fieldCollected = false;
		store.Observe<scene::GpuParticleField>();
		store.Observe<scene::GpuParticleSource>();
		store.Observe<scene::WeatherVortex>();
		// Each count only grows, so the sum changes whenever a field, its source or a vortex does.
		const uint64_t fieldDefinitionRevision = store.ComponentChangeVersion<scene::GpuParticleField>() +
												 store.ComponentChangeVersion<scene::GpuParticleSource>() +
												 store.ComponentChangeVersion<scene::WeatherVortex>() + 1;
		store.Query<const scene::GpuParticleField, const scene::Transform>()
			.Without<scene::OutsideWorld>()
			.Each([&](ecs::Entity instance,
					  const scene::GpuParticleField &field,
					  const scene::Transform &transform) {
				const auto *link = store.Get<scene::GpuParticleSource>(instance);
				const ecs::Entity source = link ? link->Source : ecs::NULL_ENTITY;
				const bool sourced = store.Alive(source) && store.Has<scene::WeatherVortex>(source);
				const auto vortex = sourced ? scene::VortexFieldOf(store, source) : std::nullopt;
				if (sourced && !vortex) return;
				if (!fieldCollected && field.Enabled && (vortex || !field.SpawnSamples.empty()) &&
					scene::ValidGpuParticleField(field)) {
					// Refresh the owned packet in place so its sample capacity survives each tick.
					if (!frame.GpuParticles) frame.GpuParticles.emplace();
					auto &packet = *frame.GpuParticles;
					if (newWorld || packet.Source != instance ||
						packet.DefinitionRevision != fieldDefinitionRevision) {
						packet.Field = field;
						packet.Vortex = !vortex						 ? VortexParticles::None
										: field.SpawnSamples.empty() ? VortexParticles::Generated
																	 : VortexParticles::Authored;
						if (packet.Vortex == VortexParticles::Generated)
							packet.Field.SpawnSamples = scene::VortexParticleSamples(*vortex, field.Seed);
						const size_t bytes =
							field.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample);
						frame.CopiedParticleSampleBytes += bytes;
						core::Metrics::Count("render.gpu_particle_field.sample_collect_bytes", bytes);
					}
					packet.Frame = transform.Frame;
					packet.VortexCount = vortex ? 1 : 0;
					if (vortex) {
						packet.Vortices[0] = *vortex;
						packet.VortexScale = std::max(link->Scale, 0.0f);
						packet.Frame.Position = packet.Frame.Position + vortex->CentreMetres;
					}
					packet.ForceField = scene::ResolveVectorField(store, instance);
					packet.Source = instance;
					packet.Effect = scene::ContentEffectOf(store, instance);
					packet.Shader = scene::ContentShaderOf(store, instance);
					packet.DefinitionRevision = fieldDefinitionRevision;
					packet.Seconds = time.Elapsed;
					packet.Origin = world::WorldOriginOf(store);
					fieldCollected = true;
				}
			});
		if (!fieldCollected) frame.GpuParticles.reset();
		CollectGpuBodyFields(store, frame.Bodies);
		CollectGpuBodyObstacles(store, frame.Bodies, frame.BodyObstacles);
		CollectInstanceGroups(store, frame.Groups);
		CollectFoliage(store, frame.Foliage);
		frame.FoliageBenders.clear();
		if (!frame.Foliage.empty()) CollectFoliageBenders(store, frame.FoliageBenders);
		CollectTrampleTrail(store, frame.Trampled);
		CollectTerrain(store, frame.Terrain);

		frame.Lighting = scene::LightingOf(store);
		CollectWeatherSimulationLayer(store, frame, newWorld);
		CollectWeatherCheckpoint(store, frame, newWorld);
		if (newWorld) frame.CloudDensity.reset();

		// An inactive cloud clock cannot change the captured pixels.
		// The weather of a planet goes on without wind.
		const EnvironmentUniformModes modes = EnvironmentModesOf(frame.Lighting.EnvironmentState);
		if (!modes.PlanetClouds &&
			(modes.Clouds == 0 || frame.Lighting.EnvironmentState.CloudLayer.WindSpeed <= 0))
			frame.Lighting.EnvironmentState.CloudTime = 0;
		frame.Joints.clear();
		const uint64_t collected = std::exchange(frame.InstanceRevision, 0);
		scene::GatherSurfaceSlots(store, frame.Slots);
		scene::CollectMeshDeformers(store, frame.MeshDeformers);
		// The copy's rows are the source rows plus the slots assigned to them and what deforms
		// them, so all of that joins the revision.
		const auto revisionOf = [&](uint64_t rows, uint64_t deformed) -> uint64_t {
			if (rows == 0) return 0;
			uint64_t revision = scene::MixSignature(rows, owner.Id());
			for (const auto &slot : frame.Slots) {
				revision = scene::MixSignature(revision, slot.Part.Id);
				revision = scene::MixSignature(revision, slot.Camera.Id);
				revision = scene::MixSignature(revision, static_cast<uint16_t>(slot.Index));
			}
			return scene::NonzeroSignature(scene::MixSignature(revision, deformed));
		};
		const auto *draw = store.Resource<DrawList>();
		// Whether `Rows` are what this would copy and assign, from the collect before.
		bool held = false;
		// Whether every row has the surface slot assigned to it.
		bool assigned = false;
		if (draw == nullptr) {
			frame.Instances.clear();
			frame.Rows = frame.Instances;
		} else {
			const size_t count = draw->Instances.size(), joints = draw->JointFrames.size();
			// A sink takes the rows in the one copy they need. The packet keeps
			// its own copy only without one, or when the sink has no room.
			const bool sinks = sink != nullptr && sink->Open && sink->SourceWorld == owner;
			// What deforms rows is known once it has met them. Without such parts the
			// revision is known before, and rows at rest are not copied again.
			if (count != 0 && frame.MeshDeformers.Rows.empty())
				frame.InstanceRevision = revisionOf(draw->RowsRevision, UNDEFORMED);
			if (frame.InstanceRevision != 0 && sinks && sink->Held) {
				const std::span<scene::DrawInstance> last = sink->Held(frame.InstanceRevision, count, joints);
				held = last.size() == count;
				if (held) frame.Rows = last;
			} else if (frame.InstanceRevision != 0 && !sinks) {
				held = frame.InstanceRevision == collected && frame.Instances.size() == count &&
					   frame.Rows.data() == frame.Instances.data();
			}
			if (!held) {
				const std::span<scene::DrawInstance> sunk =
					sinks ? sink->Open(count, joints) : std::span<scene::DrawInstance>{};
				if (!sunk.empty() && sunk.size() == count) {
					// A frame's revision is known by now only without deformers, and those
					// write to rows that nobody lists.
					const WrittenRows *const missed =
						frame.InstanceRevision != 0 && sink->Missed ? sink->Missed() : nullptr;
					if (missed != nullptr && draw->Written.TellsPlaces(draw->RowsRevision) &&
						missed->TellsPlaces(revisionOf(draw->Written.From, UNDEFORMED)) &&
						(missed->Replaced || draw->Written.Replaced || missed->Had == count)) {
						RenewDrawRows(
							draw->Instances, sunk, sink->SourceWorld, joints, *missed, draw->Written
						);
						// The rows that stood have the slots of this revision already.
						assigned = missed->Count == 0 && draw->Written.Count == 0;
					} else {
						StampDrawRows(draw->Instances, sunk, sink->SourceWorld, joints);
					}
					// Emptied but not freed: a later collect without room refills it.
					frame.Instances.clear();
					frame.Rows = sunk;
				} else {
					CopyDrawRows(draw->Instances, frame.Instances);
					frame.Rows = frame.Instances;
				}
			}
			frame.ObjectLabels = draw->ObjectLabels;
			frame.SemanticLabels = draw->SemanticLabels;
			frame.PartLabels = draw->PartLabels;
			frame.ObjectLabelsValid = draw->ObjectLabelsValid;
			frame.SemanticLabelsValid = draw->SemanticLabelsValid;
			frame.PartLabelsValid = draw->PartLabelsValid;
			frame.Joints = draw->JointFrames;
		}
		core::Metrics::Count(
			"render.world_view.rows_held", held ? static_cast<double>(frame.Rows.size()) : 0
		);
		if (!held) {
			if (!assigned) ApplySurfaceSlots(frame.Rows, frame.Slots, owner);
			const uint64_t deformed = ApplyMeshDeformers(frame.Rows, frame.MeshDeformers);
			frame.InstanceRevision = draw != nullptr ? revisionOf(draw->RowsRevision, deformed) : 0;
			frame.Written = {};
			if (draw != nullptr && draw->Written.TellsPlaces(draw->RowsRevision)) {
				frame.Written = draw->Written;
				frame.Written.From = revisionOf(draw->Written.From, deformed);
				frame.Written.To = frame.InstanceRevision;
			}
		}
		{
			std::vector<scene::WormholeRoute> routes;
			scene::GatherWormholeRoutes(store, routes);
			frame.CrossWorld = !routes.empty();
		}
		CollectSurfaceBakes(store, frame.Bakes);
		const auto *rain = store.Resource<scene::RainSettings>();
		frame.RainExposureExtentMetres =
			rain != nullptr ? rain->ExposureExtentMetres : scene::RainSettings{}.ExposureExtentMetres;
		frame.HasSurfaceWetness = false;
		store.Each<const scene::SurfaceWetness>([&](ecs::Entity, const scene::SurfaceWetness &wetness) {
			frame.HasSurfaceWetness = frame.HasSurfaceWetness || wetness.Enabled;
		});
		CollectParticleBatches(store, frame.Particles);
		frame.Particles.Detach();
	}

	void CollectWorldCameraScene(
		ecs::Store &store, const View &view, const core::Vector2 &extent, WorldCameraFrame &frame
	) {
		ENGINE_PROFILE_CAT("world camera scene", core::ProfileCategory::Render);
		const core::CFrame &visibilityFrame = view.VisibilityCameraFrame();
		std::span<const core::AABB> receivers;
		std::optional<graph::Frustum> frustum;
		if (extent.X > 0.0f && extent.Y > 0.0f) {
			const scene::CameraMatrices matrices =
				view.Projection ? scene::ResolveSurfaceCamera(visibilityFrame, *view.Projection)
								: scene::ResolveCamera(visibilityFrame, view.Camera, extent.X / extent.Y);
			frustum = graph::Frustum::FromViewProjection(matrices.ViewProjection);
			receivers = frame.Receivers.Collect(
				store,
				view.Instances,
				*frustum,
				view.InstanceRevision,
				graph::SmallestSeen::Of(matrices.ViewProjection, extent.Y, graph::SMALLEST_PIXELS),
				view.Written
			);
		}
		const core::Vector3 eye = view.SeenFrom().Position;
		static thread_local std::vector<SceneLight> rest;
		CollectLights(store, eye, receivers, frame.Lights, &rest, frustum ? &frame.Receivers : nullptr);
		frame.VolumeCount = scene::ResolveVolumes(
			store, frustum ? VolumeSightOf(eye, *frustum) : scene::VolumeSight{.Eye = eye}, frame.Volumes
		);
		View visibilityView = view;
		visibilityView.CameraFrame = visibilityFrame;
		visibilityView.VisibilityFrame.reset();
		CollectSurfaceViews(store, frame.Surfaces, &visibilityView);
		effects::BuildRibbons(store, eye, float(store.Time().Elapsed), frame.Ribbons);
		View weatherView = view;
		weatherView.Lighting.Volumes = frame.Volumes;
		weatherView.Lighting.VolumeCount = frame.VolumeCount;
		CollectWeatherEffects(store, weatherView, frame.WeatherEffects, frame.Ribbons, frame.Lights);
		// The weather adds its own fog to the volumes.
		const auto &drawn =
			frame.WeatherEffects.HasLighting ? frame.WeatherEffects.Lighting : weatherView.Lighting;
		frame.Glow = frame.GlowField.Update(rest, std::span(drawn.Volumes).first(drawn.VolumeCount), eye);
	}

	void BindWorldCameraScene(const WorldCameraFrame &frame, double seconds, View &view) {
		view.Lighting.Volumes = frame.Volumes;
		view.Lighting.VolumeCount = frame.VolumeCount;
		if (frame.WeatherEffects.HasLighting) view.Lighting = frame.WeatherEffects.Lighting;
		view.WeatherParticles =
			frame.WeatherEffects.Precipitation
				? std::span<const GpuParticleFieldView>(&*frame.WeatherEffects.Precipitation, 1)
				: std::span<const GpuParticleFieldView>{};
		view.OverrideLighting = true;
		view.Lights = frame.Lights;
		view.Glow = frame.Glow;
		view.Surfaces = frame.Surfaces;
		view.RibbonVertices = frame.Ribbons.Vertices;
		view.RibbonRuns = frame.Ribbons.Runs;
		view.RibbonFaces = &frame.Ribbons.Faces;
		view.RainMillimetresPerHour = 0.0f;
		view.RainDirection = {0.0f, -1.0f, 0.0f};
		view.Wind.reset();
		if (const auto &sample = frame.WeatherEffects.Sample; sample && frame.WeatherEffects.HasLighting) {
			view.RainMillimetresPerHour = sample->Precipitation.LiquidMillimetresPerHour;
			view.RainDirection = weather::RainDirection(*sample);
			view.Wind = sample->Air.WindMetresPerSecond;
		}
		if (const PlanetFall &fall = frame.WeatherEffects.Fall; fall.Falls()) {
			view.RainMillimetresPerHour = fall.Rain;
			view.RainDirection = fall.Along;
		}
		if (view.RainMillimetresPerHour > 0.0f) view.RainSeconds = seconds;
	}

	void CollectWorldCamera(
		ecs::Store &store,
		const View &view,
		const core::Vector2 &extent,
		WorldCameraFrame &frame,
		bool frozen,
		const gui::FontPackage *fonts
	) {
		ENGINE_PROFILE_CAT("world camera collect", core::ProfileCategory::Render);
		CollectWorldCameraScene(store, view, extent, frame);
		const core::CFrame &visibilityFrame = view.VisibilityCameraFrame();
		// A world with no surface, billboard or resolved spatial collector has no
		// spatial command to draw, so it skips the whole-store compile and its
		// layout. A fresh `Compiled` carries signature zero, which moves the
		// spatial pass off any list it last drew.
		if (store.CountMatching<gui::Surface>() == 0 && store.CountMatching<gui::Billboard>() == 0 &&
			store.CountMatching<gui::SpatialCanvas>() == 0) {
			if (frame.Compiled.Rebuilds() != 0) frame.Compiled = {};
			frame.SpatialCommands = {};
			frame.SpatialCollectors.clear();
			frame.InterfaceParticles = {};
			return;
		}
		gui::Screen screen;
		screen.Width = extent.X;
		screen.Height = extent.Y;
		std::optional<ecs::Store> frozenGui;
		ecs::Store *guiStore = &store;
		if (frozen) {
			frozenGui.emplace("capture-spatial-gui");
			if (!store.CloneTo(*frozenGui)) {
				frame.SpatialCommands = {};
				frame.SpatialCollectors.clear();
				frame.InterfaceParticles = {};
				return;
			}
			guiStore = &*frozenGui;
		}
		ResolveSpatialCanvases(*guiStore, screen, &view.Camera, &visibilityFrame);
		gui::CompileRequest compile;
		compile.Display = screen;
		compile.Seconds = store.Time().Elapsed;
		compile.Fonts = fonts;
		// The commands own their text and glyphs, so they are taken once for each list.
		if (frame.Compiled.Rebuild(*guiStore, compile)) {
			frame.SpatialCommands = frame.Compiled.Commands();
			std::erase_if(frame.SpatialCommands.Commands, [&](const gui::DrawCommand &command) {
				return guiStore->Get<gui::SpatialCanvas>(command.Collector) == nullptr;
			});
		}
		frame.SpatialCollectors.clear();
		guiStore->Each<const gui::SpatialCanvas>([&](ecs::Entity collector,
													 const gui::SpatialCanvas &canvas) {
			frame.SpatialCollectors.push_back({collector, canvas});
		});
		// Without the screens this is another list than the one it was compiled as, which
		// the host may have compiled too.
		const uint64_t signature = scene::MixSignature(frame.Compiled.Signature(), 1);
		if (!frozen) {
			effects::StepInterfaceParticles(store, frame.SpatialCommands, signature, core::Clock::Seconds());
		}
		effects::CollectInterfaceParticles(store, frame.SpatialCommands, signature, frame.InterfaceParticles);
	}
}
