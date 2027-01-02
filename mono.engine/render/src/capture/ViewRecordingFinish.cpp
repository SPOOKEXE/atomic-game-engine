// The built-in node table and dispatch of a view recording, and `Finish`,
// which runs the compiled graph and submits the view.

#include "DisplayColour.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "weather/DomeCloudShadows.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <sstream>
#include <vector>

namespace engine::render {
	namespace {
		// Runs a graph's final work for one view of a batch, without the nodes
		// that hand finished images out of the frame.
		class ViewOutputRunner final : public graph::NodeRunner {
		  public:
			explicit ViewOutputRunner(graph::NodeRunner &inner) : Inner(inner) {}

			bool Run(const graph::RunContext &context) override {
				static const core::Name CAPTURE("capture"), VIEWER("viewer");
				return context.Kind == CAPTURE || context.Kind == VIEWER || Inner.Run(context);
			}

		  private:
			graph::NodeRunner &Inner;
		};

		// Runs only the shadow maps out of a world's shared work, for a further view of
		// the world: that of the clouds, whose lighting may ask for another one, and those
		// of the sun if the ones drawn before are not what this view reads.
		class SharedShadowRunner final : public graph::NodeRunner {
		  public:
			SharedShadowRunner(graph::NodeRunner &inner, bool sun) : Inner(inner), Sun(sun) {}

			bool Run(const graph::RunContext &context) override {
				static const core::Name CLOUDS("weather-shadow-map"), SUN("shadow");
				return (context.Kind != CLOUDS && !(Sun && context.Kind == SUN)) || Inner.Run(context);
			}

		  private:
			graph::NodeRunner &Inner;
			bool Sun = false;
		};
	}

	const ContextNodeTable<ViewRecording> &ViewRecording::BuiltInNodes() {
		static const ContextNodeTable<ViewRecording> nodes = [] {
			ContextNodeTable<ViewRecording> table;
			table.SelectFamily(RetainedUpload);
			RegisterUploadNodes(table);
			table.SelectFamily(RetainedShadow);
			RegisterShadowNodes(table);
			table.SelectFamily(RetainedMirror);
			RegisterMirrorNodes(table);
			table.SelectFamily(RetainedSurface);
			RegisterSurfaceNodes(table);
			table.SelectFamily(RetainedAuthored);
			RegisterAuthoredNodes(table);
			table.SelectFamily(RetainedGeometry);
			RegisterGeometryNodes(table);
			RegisterFoliageNodes(table);
			RegisterTerrainNodes(table);
			RegisterImpostorNodes(table);
			RegisterParticleMeshNodes(table);
			table.SelectFamily(RetainedShading);
			RegisterShadingNodes(table);
			RegisterWormholeNodes(table);
			table.SelectFamily(0);
			RegisterOutputNodes(table);
			return table;
		}();
		return nodes;
	}

	NodeDispatch ViewRecording::Dispatch() {
		CustomHandlers.clear();
		CustomHandlers.reserve(Owner.CustomNodeHandlers.size());
		for (const auto &installed : Owner.CustomNodeHandlers)
			CustomHandlers.emplace_back(installed.Kind, installed.Handler);
		return {
			this,
			[](void *recording, core::Name kind) {
				return static_cast<ViewRecording *>(recording)->HasNode(kind);
			},
			[](void *recording, const graph::RunContext &context) {
				return static_cast<ViewRecording *>(recording)->RunNode(context);
			},
		};
	}

	bool ViewRecording::HasNode(core::Name kind) const {
		if (BuiltInNodes().Has(kind)) return true;
		for (const auto &[registered, handler] : CustomHandlers)
			if (registered == kind) return true;
		return false;
	}

	bool ViewRecording::RunNode(const graph::RunContext &context) {
		const auto &nodes = BuiltInNodes();
		const uint16_t families = Prepared.Damage.Scene ? UINT16_MAX : Prepared.Pipeline->RetainedFamilies;
		const auto resolved = nodes.Resolve(context.Kind, families);
		if (resolved.Run != nullptr) return (this->*resolved.Run)(context);
		for (const auto &[kind, handler] : CustomHandlers)
			if (kind == context.Kind) return handler(context);
		return resolved.Known;
	}

	void ViewRecording::Finish() {
		SDL_GPUTexture *const swapchain = Live.Swapchain;

		auto &sceneSlot = State->SlotAt(Input.TargetSlot);
		const bool retainedBindings =
			!Prepared.Damage.Scene && !sceneSlot.ForwardUnavailable &&
			sceneSlot.ForwardPipeline == Prepared.Pipeline->Name &&
			sceneSlot.ForwardRevision == Prepared.Pipeline->Revision &&
			sceneSlot.ForwardWorld == Input.World &&
			sceneSlot.ForwardedTextures.size() == Prepared.Pipeline->Graph.ResourceCount();
		auto &working = sceneSlot.ForwardWorking;
		working.Textures.resize(Prepared.Pipeline->Graph.ResourceCount());
		if (retainedBindings)
			std::copy(
				sceneSlot.ForwardedTextures.begin(),
				sceneSlot.ForwardedTextures.end(),
				working.Textures.begin()
			);
		else
			std::fill(working.Textures.begin(), working.Textures.end(), Impl::NamedTexture{});
		Live.ForwardedTextures = working.Textures;
		working.Pipeline = Prepared.Pipeline->Name;
		working.Revision = Prepared.Pipeline->Revision;
		working.World = Input.World;
		working.Ready = false;
		working.Command = GpuCommandIdentity(Live.Command);
		Live.Activity = retainedBindings ? sceneSlot.Activity : PassActivity{};
		if (!retainedBindings) {
			Live.Activity.Valid = true;
			Live.Activity.Sky =
				GraphEnabled(core::Name("sky")) && State->Caps.HasCompute &&
				(Prepared.CurrentLighting.EnvironmentState.Skybox != scene::SkyboxSource::None ||
				 Prepared.CurrentLighting.EnvironmentState.HasAtmosphere);
			Live.Activity.Fog = GraphEnabled(core::Name("fog")) && FogDraws();
			Live.Activity.ShaderLenses =
				GraphEnabled(core::Name("shader-lenses")) && Prepared.LensGroupCount != 0;
			Live.Activity.Wormholes =
				GraphEnabled(core::Name("wormholes")) && Prepared.CurrentLighting.WormholeCount != 0;
			Live.Activity.DepthOfField = GraphEnabled(core::Name("dof")) &&
										 State->DepthOfFieldIntensity > 0.0f &&
										 State->DepthOfFieldRadius > 0.0f;
			Live.Activity.Bloom = GraphEnabled(core::Name("bloom")) && BloomStrength() > 0.0f;
			for (size_t index = 0; index < scene::MAX_SURFACES; ++index) {
				const auto &run = Prepared.CameraRuns[index];
				if (!Prepared.HaveInstances || (run.OpaqueCount == 0 && run.BlendedCount == 0)) continue;
				if (GraphEnabled(core::Name("mirror-overlay"))) Live.Activity.MirrorOverlay = true;
			}
			Live.Activity.Grid = Input.Source->Grid.Enabled && Input.Source->Grid.Strength != 0.0f;
			Live.Activity.Particles = Prepared.ParticleCount != 0;
			Live.Activity.Ribbons = Prepared.RibbonCount != 0;
			Live.Activity.Highlights = GraphEnabled(core::Name("highlights")) && Prepared.HaveInstances &&
									   !Input.Source->Highlights.empty() &&
									   !Input.Source->HighlightSources.empty();
			Live.Activity.Decals = ShowsDecals();
			const bool worldInterface = Prepared.DrawInterface && Input.GameInterfaceHook != nullptr &&
										Input.GameInterfaceHook->AffectsScene();
			Live.Activity.Transparent =
				GraphEnabled(core::Name("transparent")) &&
				(Live.Activity.Grid || Prepared.PlainTransparent != 0 || worldInterface ||
				 Live.Activity.Particles || Live.Activity.Ribbons || Live.Activity.Highlights ||
				 (Input.Source->SpatialSnapshotSequence != 0 && Input.Source->SnapshotLayersKnown &&
				  Input.Source->CaptureSpatialDepth));
		}
		Live.Activity.GodRays = false;
		if (GraphEnabled(core::Name("god-rays")) && State->GodRayIntensity > 0.0f &&
			State->GodRayRadius > 0.0f) {
			const auto eye = Input.VisibilityCameraFrame.Position;
			// Project at the view's far distance so an ordinary short camera still sees its sun.
			const float distance =
				std::max(Prepared.DrawCamera.NearPlane * 2.0f, Prepared.DrawCamera.FarPlane * 0.99f);
			const glm::mat4 &sky = Input.Viewer.Back > 0.0f ? Prepared.SkyViewProjection
															: Prepared.OutputMatrices.ViewProjection;
			Live.GodRayClip = sky * glm::vec4{
										eye.X - State->Sun.x * distance,
										eye.Y - State->Sun.y * distance,
										eye.Z - State->Sun.z * distance,
										1.0f
									};
			// The sky beside a sun just outside the frame still throws shafts into it. They fade out
			// over the next quarter of the picture, so a turning eye never sees them go at once.
			const float outside = std::max(std::abs(Live.GodRayClip.x), std::abs(Live.GodRayClip.y)) /
									  std::max(Live.GodRayClip.w, 1e-6f) -
								  1.0f;
			Live.GodRayShare = 1.0f - glm::smoothstep(0.0f, 0.5f, outside);
			Live.Activity.GodRays = Live.GodRayClip.w > 0.0f && Live.GodRayShare > 0.0f &&
									Live.GodRayClip.z >= 0.0f && Live.GodRayClip.z <= Live.GodRayClip.w;
		}

		// **The whole of the frame's recording.** `ExecuteRenderStage` walks the
		// compiled graph and dispatches into this recording. `GraphRunner::Run`
		// names each node; this is the bar they sit under.
		ENGINE_PROFILE_CAT("execute graph", core::ProfileCategory::Render);

		NodeProfileHooks profile;
		profile.Enabled = [this](const graph::RunContext &context) { return ProfileEnabled(context); };
		profile.Begin = [this](const graph::RunContext &context) { BeginNodeProfile(context); };
		profile.End = [this](const graph::RunContext &context) { return EndNodeProfile(context); };

		GraphRunner frameRunner(Dispatch(), State->ProfileTier, std::move(profile));

		struct RetainedRunner final : graph::NodeRunner {
			GraphRunner &Inner;
			std::function<bool(const graph::RunContext &)> Enabled;
			RetainedRunner(GraphRunner &inner, decltype(Enabled) enabled)
				: Inner(inner), Enabled(std::move(enabled)) {}
			bool Run(const graph::RunContext &context) override {
				return !Enabled || Enabled(context) ? Inner.Run(context) : true;
			}
		};
		RetainedRunner retained(frameRunner, [this](const graph::RunContext &context) {
			const bool enabled =
				Prepared.Damage.Scene ||
				(context.Node.Value != 0 && context.Node.Value <= Prepared.Pipeline->RetainedNodes.size() &&
				 Prepared.Pipeline->RetainedNodes[context.Node.Value - 1] != 0);
			const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
			const bool writes = enabled && !(node != nullptr && OverpaintIdle(*node));
			if (writes && (Live.EmptyGBufferNormals || Live.EmptyHardwareDepth != nullptr ||
						   Live.FarLinearDepth != nullptr || Live.OpaqueSkyTexture != nullptr ||
						   Live.ClearedInterfaceTexture != nullptr || !this->State->Environments.empty())) {
				// Authored handlers can write attachments without calling GraphTexture.
				for (const auto resource : context.Writes) {
					const auto target = ResourceTexture(resource, GraphTextureSlot(context), false);
					InvalidateBackgroundTexture(target.Texture, node != nullptr ? node->Kind : core::Name{});
				}
			}
			return enabled;
		});

		State->StageProbe.ActivateView(
			State->FrameCounter, Input.Source->WorldName.Text(), Input.TargetSlot, State->BatchFinal
		);
		struct ProbedRunner final : graph::NodeRunner {
			graph::NodeRunner &Inner;
			std::function<void(const graph::RunContext &, bool, bool)> Probe;
			ProbedRunner(graph::NodeRunner &inner, decltype(Probe) probe)
				: Inner(inner), Probe(std::move(probe)) {}
			bool Run(const graph::RunContext &context) override {
				Probe(context, true, true);
				const bool accepted = Inner.Run(context);
				Probe(context, false, accepted);
				return accepted;
			}
		};
		struct SnapshotTextureTag {
			SDL_GPUTexture *Texture = nullptr;
			uint8_t Bits = 0;
		};
		std::array<SnapshotTextureTag, graph::RenderGraph::MAXIMUM_RESOURCES> snapshotTextures{};
		size_t snapshotTextureCount = 0;
		std::array<uint8_t, graph::RenderGraph::MAXIMUM_RESOURCE_USES> snapshotInputs{};
		std::array<Impl::NamedTexture, graph::RenderGraph::MAXIMUM_RESOURCE_USES> snapshotInputTextures{};
		bool snapshotOverflow = false, snapshotDepthBefore = false, snapshotProven = false;
		bool snapshotSawTransparent = false, snapshotSawInterface = false, snapshotSawOutput = false;
		bool snapshotScreenFailed = false, snapshotOutputFailed = false;
		const auto lookupSnapshot = [&](SDL_GPUTexture *texture) -> uint8_t {
			if (!texture) return 0;
			for (size_t i = 0; i < snapshotTextureCount; ++i)
				if (snapshotTextures[i].Texture == texture) return snapshotTextures[i].Bits;
			return 0;
		};
		const auto markSnapshot = [&](SDL_GPUTexture *texture, uint8_t bits) {
			if (!texture) return;
			for (size_t i = 0; i < snapshotTextureCount; ++i) {
				if (snapshotTextures[i].Texture == texture) {
					snapshotTextures[i].Bits = bits;
					return;
				}
			}
			if (snapshotTextureCount == snapshotTextures.size()) {
				snapshotOverflow = true;
				return;
			}
			snapshotTextures[snapshotTextureCount++] = {texture, bits};
		};
		ProbedRunner probed(
			retained,
			[this,
			 &snapshotInputs,
			 &snapshotInputTextures,
			 &snapshotOverflow,
			 &snapshotDepthBefore,
			 &snapshotProven,
			 &snapshotSawTransparent,
			 &snapshotSawInterface,
			 &snapshotSawOutput,
			 &snapshotScreenFailed,
			 &snapshotOutputFailed,
			 &lookupSnapshot,
			 &markSnapshot](const graph::RunContext &context, bool before, bool accepted) {
				if (Input.Source->SpatialSnapshotSequence != 0 && Prepared.Damage.SceneImage()) {
					if (before) {
						Live.SnapshotNodePerformed = false;
						Live.SnapshotScreenStatus = OverlayRecordStatus::Unknown;
						Live.SnapshotNodeComposited = false;
						Live.SnapshotNodeOutput = nullptr;
						Live.SnapshotOutputValid = false;
						if (context.Kind == core::Name("output-image")) snapshotProven = false;
						snapshotDepthBefore = Live.SpatialDepthRecorded;
						if (context.Reads.size() > snapshotInputs.size())
							snapshotOverflow = true;
						else
							for (size_t i = 0; i < context.Reads.size(); ++i) {
								snapshotInputTextures[i] = GraphTexture(context.Reads[i], context, false);
								snapshotInputs[i] = lookupSnapshot(snapshotInputTextures[i].Texture);
							}
					} else if (accepted && !snapshotOverflow) {
						const bool executed =
							Prepared.Damage.Scene ||
							(context.Node.Value != 0 &&
							 context.Node.Value <= Prepared.Pipeline->RetainedNodes.size() &&
							 Prepared.Pipeline->RetainedNodes[context.Node.Value - 1] != 0);
						// An image drawn on in place still holds what it held.
						if (executed && !DrawsOverInput(context.Kind)) {
							const auto kind = context.Kind;
							if (kind == core::Name("transparent")) snapshotSawTransparent = true;
							if (kind == core::Name("interface")) {
								snapshotSawInterface = true;
							}
							if (kind == core::Name("output-image")) {
								snapshotSawOutput = true;
								snapshotOutputFailed = !Live.SnapshotOutputValid;
							}
							const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
							size_t primary = 0;
							if (kind == core::Name("present") || kind == core::Name("output-image")) {
								while (primary < context.Reads.size() &&
									   !snapshotInputTextures[primary].IsValid())
									++primary;
							} else if (kind == core::Name("shader-lenses")) {
								primary = node ? size_t(
													 std::find(
														 node->ReadPorts.begin(),
														 node->ReadPorts.end(),
														 core::Name("colour")
													 ) -
													 node->ReadPorts.begin()
												 )
											   : context.Reads.size();
							}
							const auto first =
								primary < context.Reads.size() ? snapshotInputs[primary] : uint8_t{0};
							uint8_t output = 0;
							if (kind == core::Name("transparent") && !snapshotDepthBefore &&
								Live.SpatialDepthRecorded &&
								(Input.Source->SnapshotSpatialCommands
									 ? Live.SpatialWorldStatus == OverlayRecordStatus::Complete
									 : Prepared.SnapshotLayerStatus == OverlayRecordStatus::Complete)) {
								output = 4;
								if (Live.SpatialWorldStatus == OverlayRecordStatus::Complete) output |= 1;
							} else if (kind == core::Name("interface") && Live.SnapshotNodePerformed)
								output = 2;
							else if (kind == core::Name("interface") &&
									 Live.SnapshotScreenStatus == OverlayRecordStatus::Failed)
								output = 8;
							else if (kind == core::Name("overlay") && Live.SnapshotNodeComposited &&
									 context.Reads.size() >= 2)
								output = (first & (1 | 4)) | (snapshotInputs[1] & (2 | 8));
							else if (kind == core::Name("present") && Live.SnapshotNodePerformed)
								output = first;
							else if (kind == core::Name("shader-lenses") && !Live.Activity.ShaderLenses)
								output = first;
							else if (kind == core::Name("wormholes") && !Live.Activity.Wormholes)
								output = first;
							else if (kind == core::Name("dof") && !Live.Activity.DepthOfField)
								output = first;
							else if (kind == core::Name("god-rays") && !Live.Activity.GodRays)
								output = first;
							else if (kind == core::Name("adornments"))
								output = first;
							else if (kind == core::Name("tonemap") && BloomStrength() == 0.0f &&
									 GradeOfWorld() == nullptr)
								output = first;
							if (kind == core::Name("output-image") && Live.SnapshotOutputValid) {
								const uint8_t wanted = (Input.Source->CaptureSpatialDepth ? 4 : 0) |
													   (Input.Source->SnapshotSpatialCommands ? 1 : 0) |
													   (Input.Source->SnapshotScreenCommands ? 2 : 0);
								snapshotProven = wanted != 0 && (first & wanted) == wanted;
								snapshotScreenFailed = (first & 8) != 0;
							}
							SDL_GPUTexture *written = Live.SnapshotNodeOutput;
							if (!written &&
								(kind == core::Name("shader-lenses") || kind == core::Name("wormholes") ||
								 kind == core::Name("dof") || kind == core::Name("god-rays"))) {
								for (size_t w = 0; w < context.Writes.size(); ++w) {
									if (kind == core::Name("shader-lenses") &&
										(!node || w >= node->WritePorts.size() ||
										 node->WritePorts[w] != core::Name("colour")))
										continue;
									const auto candidate = GraphTexture(context.Writes[w], context, false);
									if (candidate.IsValid()) {
										written = candidate.Texture;
										break;
									}
								}
							}
							for (size_t w = 0; w < context.Writes.size(); ++w) {
								const auto target = GraphTexture(context.Writes[w], context, false);
								uint8_t bits = target.Texture == written ? output : 0;
								if (kind == core::Name("shader-lenses") &&
									(!node || w >= node->WritePorts.size() ||
									 node->WritePorts[w] != core::Name("colour")))
									bits = 0;
								if (bits && !context.Reads.empty() && kind != core::Name("transparent") &&
									kind != core::Name("interface") &&
									(primary >= context.Reads.size() ||
									 !snapshotInputTextures[primary].IsValid() || !target.IsValid() ||
									 snapshotInputTextures[primary].Width != target.Width ||
									 snapshotInputTextures[primary].Height != target.Height))
									bits = 0;
								if (kind == core::Name("overlay") &&
									(context.Reads.size() < 2 || !snapshotInputTextures[1].IsValid() ||
									 snapshotInputTextures[1].Width != target.Width ||
									 snapshotInputTextures[1].Height != target.Height))
									bits = 0;
								markSnapshot(target.Texture, bits);
							}
						}
					}
				}
				if (!State->StageProbe.Enabled(State->FrameCounter, Input.TargetSlot)) return;
				ClosePass();
				const auto save = [&](const Impl::NamedTexture &texture, std::string_view resource) {
					if (!State->StageProbe.Wants(context.Name.Text(), resource)) return;
					std::ostringstream metadata;
					metadata << "\"pipeline\":" << RenderStageProbe::Quote(Prepared.Pipeline->Name.Text())
							 << ",\"stage\":" << RenderStageProbe::Quote(context.Name.Text())
							 << ",\"resource\":" << RenderStageProbe::Quote(resource)
							 << ",\"world\":" << RenderStageProbe::Quote(Input.Source->WorldName.Text())
							 << ",\"view_slot\":" << Input.TargetSlot
							 << ",\"eye_handle\":" << Input.Source->EyeImage
							 << ",\"stage_ran\":" << (Result.Ran(context.Name) ? "true" : "false")
							 << ",\"camera_position\":[" << Input.CameraFrame.Position.X << ","
							 << Input.CameraFrame.Position.Y << "," << Input.CameraFrame.Position.Z << "]"
							 << ",\"before\":" << (before ? "true" : "false")
							 << ",\"node_accepted\":" << (accepted ? "true" : "false");
					if (State->StageProbe.TransitionMode())
						metadata << ",\"transition_from\":"
								 << RenderStageProbe::Quote(State->StageProbe.TransitionFrom)
								 << ",\"transition_to\":"
								 << RenderStageProbe::Quote(State->StageProbe.TransitionTo);
					State->StageProbe.Record(
						State->Device,
						Live.Command,
						State->FrameCounter,
						metadata.str(),
						texture.Texture,
						texture.Width,
						texture.Height,
						texture.Format,
						std::string(context.Name.Text()) + " / " + std::string(resource)
					);
				};
				if (before) {
					if (context.Kind != core::Name("eye-image")) return;
					for (const auto &image : State->ImportedPortals)
						if (image.Handle != 0 && image.Handle == Input.Source->EyeImage)
							save(
								{image.Texture,
								 image.Width,
								 image.Height,
								 SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT},
								"imported-eye-input"
							);
					return;
				}
				if (context.Writes.empty()) save({}, "no-image-output");
				for (const auto resource : context.Writes) {
					const auto *description = Prepared.Pipeline->Graph.FindResourceDesc(resource);
					save(
						GraphTexture(resource, context, false),
						description ? description->Name.Text() : "unknown"
					);
				}
			}
		);
		graph::NodeRunner &unrecorded = (State->StageProbe.Enabled(State->FrameCounter, Input.TargetSlot) ||
										 Input.Source->SpatialSnapshotSequence != 0)
											? static_cast<graph::NodeRunner &>(probed)
											: retained;
		RecordingNodeRunner recorded(unrecorded, State->Recorder);
		graph::NodeRunner &runner =
			State->Recorder.Recording() ? static_cast<graph::NodeRunner &>(recorded) : unrecorded;
		bool dispatched = false;
		if (State->BatchActive) {
			const bool frameSetup =
				Prepared.Damage.Scene && State->PreparedScopes.NeedsFrame(Prepared.Pipeline);
			const bool worldSetup = Prepared.Damage.Scene
										? State->PreparedScopes.NeedsWorld(Prepared.Pipeline, Input.World)
										: State->BatchShared;
			const bool readsSun = !worldSetup && Prepared.Damage.Scene && Prepared.HaveShadow &&
								  !Prepared.Refuses(scene::RenderFeature::Shadows);
			const bool sunOwed = readsSun && State->BatchSun != SunMaps();
			if (readsSun && !sunOwed) {
				State->Beams = State->BatchSunBeams;
				State->UsePlace(Prepared.Place);
			}
			bool ownShadows = true;
			if (!worldSetup && Prepared.Damage.Scene &&
				(sunOwed || CloudCastsShadow(Prepared.CurrentLighting.EnvironmentState))) {
				// The world is ready, but another view's lighting may have planned its map.
				SharedShadowRunner shadows(runner, sunOwed);
				ownShadows = graph::ExecuteRenderView(
					Prepared.Pipeline->Graph,
					Prepared.Pipeline->Projection,
					shadows,
					graph::RunContext::WHOLE_FRAME,
					State->BatchWorldIndex,
					true,
					false
				);
			}
			dispatched = ownShadows && graph::ExecuteRenderView(
										   Prepared.Pipeline->Graph,
										   Prepared.Pipeline->Projection,
										   runner,
										   State->BatchViewIndex,
										   State->BatchWorldIndex,
										   worldSetup,
										   frameSetup
									   );
			State->PreparedScopes.Complete(
				Prepared.Pipeline, Input.World, dispatched && Prepared.Damage.Scene
			);
			// A view with its own target still needs that target's finished picture.
			// Captures and viewers serve the whole batch, so they wait for the last view.
			if (dispatched && !State->BatchFinal && Prepared.Offscreen) {
				ViewOutputRunner output(runner);
				dispatched = graph::ExecuteRenderFinal(
					Prepared.Pipeline->Graph, Prepared.Pipeline->Projection, output
				);
			}
			if (dispatched && State->BatchFinal) {
				if (State->BatchPresentationCommand != nullptr) {
					ClosePass();
					dispatched = State->GpuQueues.PreparePresentation(&Live.Command);
					if (dispatched) Live.TimedCommand = Live.Command;
				}
				if (dispatched)
					dispatched = graph::ExecuteRenderFinal(
						Prepared.Pipeline->Graph, Prepared.Pipeline->Projection, runner
					);
			}
		} else {
			const uint64_t worlds[] = {Input.World};
			dispatched = graph::ExecuteRenderStage(
				Prepared.Pipeline->Graph, Prepared.Pipeline->Projection, runner, worlds
			);
		}
		State->DroppedProfileMarks += frameRunner.DroppedProfileMarks();
		core::GpuFrameGraph::ReportDropped(frameRunner.DroppedProfileMarks());
		if (!dispatched) {
			const core::Name failed =
				frameRunner.Rejected().IsValid() ? frameRunner.Rejected() : frameRunner.Unhandled();
			ENGINE_ERROR(
				"render graph '{}' refused while executing '{}'",
				Prepared.Pipeline->Name.Text(),
				failed.Text()
			);
			ClosePass();
			State->BatchFailed = State->BatchActive;
			EndIncompleteView();
			return;
		}

		auto &pending = State->SlotAt(Input.TargetSlot).ForwardWorking;
		pending.Activity = Live.Activity;
		pending.Pipeline = Prepared.Pipeline->Name;
		pending.Revision = Prepared.Pipeline->Revision;
		pending.World = Input.World;
		pending.ContentSignature = Prepared.ContentSignature;
		pending.Ready = true;
		pending.Command = GpuCommandIdentity(Live.Command);

		ClosePass();

		// Byte and two-byte masks are expanded to RGBA by the readback path. Float
		// targets remain directly inspectable on the GPU without pretending their
		// bytes are display colour.
		if (Prepared.Offscreen && State->Inspected.IsValid() &&
			(State->InspectedSlot == Renderer::ANY_VIEWPORT || State->InspectedSlot == Input.TargetSlot)) {
			Impl::NamedTexture inspected;
			for (uint32_t value = 1; value <= Prepared.Pipeline->Graph.ResourceCount(); ++value) {
				const graph::ResourceId resource{value};
				const auto *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
				if (desc && desc->Name == State->Inspected) {
					inspected = ResourceTexture(resource, Input.TargetSlot, false);
					break;
				}
			}
			if (!inspected.IsValid()) inspected = FixedTexture(State->Inspected, Input.TargetSlot);
			if (!inspected.IsValid()) {
				for (const Impl::GraphTarget &target : State->GraphResources.Targets) {
					if (target.Pipeline == Prepared.Pipeline->Name && target.Resource == State->Inspected &&
						target.Texture != nullptr &&
						(target.Scope != graph::NodeScope::View || target.Owner == Input.TargetSlot)) {
						inspected = {target.Texture, target.Width, target.Height, target.Format};
						break;
					}
				}
			}
			if (inspected.IsValid()) {
				(void)State->RequestPreview(
					State->DownloadBuffer(),
					inspected.Texture,
					inspected.Width,
					inspected.Height,
					State->Inspected,
					Input.TargetSlot,
					inspected.Format
				);
			}
		}

		// A swapchain image is write-only. On a requested Studio screenshot
		// frame the host overlay is therefore recorded into a readable image of
		// the same size, then blitted to the swapchain below. Ordinary frames keep
		// the direct path and pay no extra image or blit.
		const bool windowCaptureRequested = Input.Present && swapchain != nullptr &&
											Prepared.DrawHostOverlay && !State->WindowCapturePath.empty();
		const bool windowCaptureReady =
			windowCaptureRequested && State->EnsureWindowCapture(Prepared.Width, Prepared.Height);
		if (windowCaptureReady) {
			Live.WindowTarget.texture = State->WindowCaptureTexture;
			Live.WindowTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		}

		// --- the capture ----------------------------------------------------
		//
		// After the world's passes and before the window's, because what is
		// wanted is the scene as it was drawn rather than the scene with the
		// editor's panels over it. A copy pass, so it cannot be inside one of
		// the render passes above.
		// Owned consumers use the same completed scene texture and download stream
		// as file captures. Earlier views retain their transfers until the final submit.
		Impl::OwnedSceneCapture *fileCapture = nullptr;
		for (auto &owned : State->SceneCaptures) {
			if (owned.Result.Token == 0 || owned.Complete || owned.Transfer != nullptr ||
				(owned.Request.ViewSlot != Renderer::ANY_VIEWPORT &&
				 owned.Request.ViewSlot != Input.TargetSlot))
				continue;
			owned.Complete = true;
			if (!Prepared.Offscreen || Input.Source->WorldName.Text().size() > 4096 ||
				Input.Source->SnapshotId.size() > 4096 ||
				(owned.Request.ExpectedSnapshotId &&
				 *owned.Request.ExpectedSnapshotId != Input.Source->SnapshotId))
				continue;
			const uint64_t bytes = static_cast<uint64_t>(Prepared.OutputWidth) * Prepared.OutputHeight * 4;
			size_t retainedBytes = 0;
			for (const auto &held : State->SceneCaptures) {
				retainedBytes += held.Transfer != nullptr
									 ? static_cast<size_t>(held.Result.Width) * held.Result.Height * 4
									 : held.Result.Pixels.size();
			}
			if (bytes > owned.Request.MaxBytes || bytes > Impl::SCENE_CAPTURE_BYTE_LIMIT - retainedBytes ||
				bytes > std::numeric_limits<uint32_t>::max()) {
				owned.Result.Status = SceneCaptureStatus::OverBudget;
				continue;
			}
			owned.Result.Frame = State->FrameCounter;
			owned.Result.World = Input.World;
			owned.Result.WorldName = Input.Source->WorldName.Text();
			owned.Result.SnapshotId = Input.Source->SnapshotId;
			owned.Result.ViewSlot = Input.TargetSlot;
			owned.Result.CameraFrame = Input.CameraFrame;
			owned.Result.Camera = Prepared.DrawCamera;
			owned.Result.Projection = Prepared.OutputMatrices.Projection;
			owned.Result.Pipeline = Prepared.Pipeline->Name;
			owned.Result.PipelineRevision = Prepared.Pipeline->Revision;
			owned.Result.Width = Prepared.OutputWidth;
			owned.Result.Height = Prepared.OutputHeight;
			owned.Format = State->ColourFormat();
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = static_cast<uint32_t>(bytes);
			owned.Transfer = gpu::CreateTransferBuffer(State->Device, &info);
			SDL_GPUCommandBuffer *downloads = owned.Transfer ? State->DownloadBuffer() : nullptr;
			SDL_GPUCopyPass *copy = downloads ? SDL_BeginGPUCopyPass(downloads) : nullptr;
			if (!copy) {
				if (owned.Transfer) gpu::ReleaseTransferBuffer(State->Device, owned.Transfer);
				owned.Transfer = nullptr;
				continue;
			}
			SDL_GPUTextureRegion source{};
			source.texture = State->SlotAt(Input.TargetSlot).Texture;
			source.w = Prepared.OutputWidth;
			source.h = Prepared.OutputHeight;
			source.d = 1;
			SDL_GPUTextureTransferInfo destination{};
			destination.transfer_buffer = owned.Transfer;
			destination.pixels_per_row = Prepared.OutputWidth;
			destination.rows_per_layer = Prepared.OutputHeight;
			gpu::DownloadTexture(copy, &source, &destination, bytes, "scene capture readback");
			SDL_EndGPUCopyPass(copy);
			Count(RenderCounter::SceneCaptureDownloadBytes, bytes);
			Count(RenderCounter::SceneCaptureDownloads, 1);
			owned.Complete = false;
			if (fileCapture == nullptr) fileCapture = &owned;
		}

		SDL_GPUTransferBuffer *capture = nullptr;
		// **And only this viewport's, when one was named.** A request for a
		// panel that is not drawing this call is left pending rather than
		// served with the wrong picture - its turn comes round within as many
		// frames as there are panels.
		const bool captureWantsThis =
			State->CaptureSlot == Renderer::ANY_VIEWPORT || State->CaptureSlot == Input.TargetSlot;
		const bool explicitSceneCapture =
			Input.Present && Prepared.Offscreen && !State->CapturePath.empty() && captureWantsThis;
		const bool capturingAuthored = Live.AuthoredCapture.IsValid();
		const bool explicitWindowCapture = !capturingAuthored && !explicitSceneCapture && windowCaptureReady;
		Impl::NamedTexture captureSource = Live.AuthoredCapture;
		std::filesystem::path capturePath = Live.AuthoredCapturePath;
		if (!captureSource.IsValid() && explicitSceneCapture) {
			const Impl::SceneSlot &scene = State->SlotAt(Input.TargetSlot);
			captureSource = {
				scene.Texture, Prepared.OutputWidth, Prepared.OutputHeight, State->ColourFormat()
			};
			capturePath = State->CapturePath;
		} else if (!captureSource.IsValid() && explicitWindowCapture) {
			captureSource = {
				State->WindowCaptureTexture,
				State->WindowCaptureWidth,
				State->WindowCaptureHeight,
				State->ColourFormat(),
			};
			capturePath = State->WindowCapturePath;
		}

		if (!explicitSceneCapture || capturingAuthored || fileCapture == nullptr) fileCapture = nullptr;
		if (fileCapture != nullptr) capture = fileCapture->Transfer;

		if (capture == nullptr && captureSource.IsValid() && !capturePath.empty()) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			const uint64_t captureBytes =
				static_cast<uint64_t>(captureSource.Width) * captureSource.Height * sizeof(uint32_t);
			if (captureBytes > std::numeric_limits<uint32_t>::max()) {
				ENGINE_ERROR("capture: {}x{} is too large", captureSource.Width, captureSource.Height);
			} else {
				info.size = static_cast<uint32_t>(captureBytes);
			}

			capture = info.size > 0 ? gpu::CreateTransferBuffer(State->Device, &info) : nullptr;
			if (capture == nullptr) {
				ENGINE_ERROR("capture: SDL_CreateGPUTransferBuffer: {}", SDL_GetError());
			}

			// The copy records on the later-transfer buffer, which is submitted
			// after the main buffer - so the picture is the frame as drawn, on
			// the same one-queue ordering the previews rely on.
			SDL_GPUCommandBuffer *downloads = capture != nullptr ? State->DownloadBuffer() : nullptr;
			if (capture != nullptr && downloads == nullptr) {
				gpu::ReleaseTransferBuffer(State->Device, capture);
				capture = nullptr;
			}
			if (capture != nullptr) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(downloads);

				SDL_GPUTextureRegion source{};
				source.texture = captureSource.Texture;
				source.w = captureSource.Width;
				source.h = captureSource.Height;
				source.d = 1;

				SDL_GPUTextureTransferInfo destination{};
				destination.transfer_buffer = capture;
				destination.pixels_per_row = captureSource.Width;
				destination.rows_per_layer = captureSource.Height;

				gpu::DownloadTexture(
					copy,
					&source,
					&destination,
					static_cast<uint64_t>(captureSource.Width) * captureSource.Height * sizeof(uint32_t),
					"screenshot readback"
				);
				SDL_EndGPUCopyPass(copy);
				Count(RenderCounter::SceneCaptureDownloadBytes, captureBytes);
				Count(RenderCounter::SceneCaptureDownloads, 1);
			}
		}

		// Keep the interface-facing image separate from the target being written.
		// Its fence is attached when the batch submits below, and the CPU publishes
		// it on a later frame only after that fence signals.
		if (Input.Source->SpatialSnapshotSequence != 0) {
			if (!Prepared.Damage.SceneImage())
				Result.SpatialSnapshot = Prepared.UploadOverlay ? SpatialSnapshotStatus::Unsupported
																: SpatialSnapshotStatus::Unchanged;
			else if (Prepared.SnapshotLayerStatus == OverlayRecordStatus::Failed ||
					 (snapshotSawInterface && snapshotScreenFailed) ||
					 (snapshotSawOutput && snapshotOutputFailed) ||
					 (Input.Source->CaptureSpatialDepth && snapshotSawTransparent &&
					  ((!Live.SpatialDepthRecorded &&
						(Prepared.DrawInterface ||
						 Prepared.SnapshotPreparationStatus != OverlayRecordStatus::Unknown)) ||
					   Live.SpatialWorldStatus == OverlayRecordStatus::Failed)))
				Result.SpatialSnapshot = SpatialSnapshotStatus::Unavailable;
			else if (Prepared.SnapshotLayerStatus == OverlayRecordStatus::Unknown || snapshotOverflow ||
					 !snapshotSawInterface || !snapshotSawOutput || !snapshotProven)
				Result.SpatialSnapshot = SpatialSnapshotStatus::Unsupported;
			else {
				Result.SpatialSnapshot = SpatialSnapshotStatus::Ready;
				Result.SpatialSnapshotSequence = Input.Source->SpatialSnapshotSequence;
				if (Live.SpatialDepthRecorded) {
					Result.SpatialDepth = Live.SpatialDepth;
					Result.SpatialDepthProjection = Live.SpatialDepthProjection;
				}
			}
		}

		// Only a target `output-image` wrote is copied. `SceneTexture` names the
		// newest copy, so copying an unchanged target would hand the host another
		// handle, which is a change to its draw list, which is another repaint: an
		// idle editor would redraw for ever on its own repaints.
		Impl::SceneSlot &target = State->SlotAt(Input.TargetSlot);
		if (Prepared.Damage.SceneImage() || Prepared.UploadOverlay) target.RetainedTargetSequence = 0;
		if (Prepared.Offscreen) {
			if (target.RetainedTargetSequence == 0 &&
				!State->RetainSceneFrame(Live.Command, Input.TargetSlot, Result, Live.TimingSlot)) {
				Result.SpatialDepth = {};
				Result.SpatialDepthProjection.reset();
				Result.SpatialSnapshotSequence = 0;
				if (Result.SpatialSnapshot == SpatialSnapshotStatus::Ready)
					Result.SpatialSnapshot = SpatialSnapshotStatus::Unavailable;
			}
		} else if (!Input.Present) {
			Result.SpatialDepth = {};
			Result.SpatialDepthProjection.reset();
			Result.SpatialSnapshotSequence = 0;
		}
		for (auto &staged : State->GraphResources.StagedSpatialDepths) {
			if (staged.Key == Live.SpatialDepth) staged.Publishable = Result.SpatialDepth.Frame != 0;
		}

		// Studio chrome is a host concern, not a universe render-graph stage. It
		// is recorded after `output-image`, so graph previews, authored captures,
		// and rendering profiles contain only the game image and game interface.
		if (Prepared.DrawHostOverlay) {
			ENGINE_PROFILE_CAT("host overlay pass", core::ProfileCategory::Render);
			State->TimeDeviceWork("host-overlay", Live.Command, Live.TimingSlot, [&] {
				SDL_GPURenderPass *pass =
					SDL_BeginGPURenderPass(Live.Command, &Live.WindowTarget, 1, nullptr);
				Input.HostOverlayHook->Record(Live.Command, pass);
				SDL_EndGPURenderPass(pass);
			});
			Live.WindowTarget.load_op = SDL_GPU_LOADOP_LOAD;
			Result.DrawCalls++;
		}

		if (windowCaptureReady) {
			SDL_GPUBlitInfo blit{};
			blit.source.texture = State->WindowCaptureTexture;
			blit.source.w = State->WindowCaptureWidth;
			blit.source.h = State->WindowCaptureHeight;
			blit.destination.texture = swapchain;
			blit.destination.w = Prepared.Width;
			blit.destination.h = Prepared.Height;
			blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
			blit.filter = SDL_GPU_FILTER_NEAREST;
			State->TimeDeviceWork("window-copy", Live.Command, Live.TimingSlot, [&] {
				SDL_BlitGPUTexture(Live.Command, &blit);
			});
		}

		// **The window, when nothing else touched it.** With the world drawn
		// offscreen and neither the overlay nor the interface open, no pass has
		// reached the swapchain - and presenting a texture the driver handed
		// back without writing to it shows last frame's image or uninitialised
		// memory. One clear costs nothing and removes the whole case.
		if (swapchain != nullptr && Live.WindowTarget.load_op == SDL_GPU_LOADOP_CLEAR) {
			State->TimeDeviceWork("final-clear", Live.Command, Live.TimingSlot, [&] {
				SDL_GPURenderPass *pass =
					SDL_BeginGPURenderPass(Live.Command, &Live.WindowTarget, 1, nullptr);
				SDL_EndGPURenderPass(pass);
			});
		}

		// Every earlier view leaves command ownership with FrameBatch. The last
		// view submits it, then hands the terminal result back for shared cleanup.
		if (State->BatchActive && !State->BatchFinal) {
			return;
		}

		// The coarse GPU frame graph's one range for the whole frame.
		if (Live.TimingSlot < VulkanTimestamps::SLOTS && State->FrameOpenedMark < VulkanTimestamps::MARKS) {
			const uint32_t closed = State->Timestamps.Mark(Live.Command);
			if (closed < VulkanTimestamps::MARKS) {
				State->PendingMarks[Live.TimingSlot].push_back(
					{core::Name("frame"), State->FrameOpenedMark, closed, State->Recorder.Source()}
				);
			}
			State->FrameOpenedMark = VulkanTimestamps::MARKS;
		}

		// Before the submit rather than after it, so a frame that fails to
		// submit still reports what it built.

		{
			// Hands the whole buffer over and queues the present. The passes
			// above only *record* commands, so almost nothing that happens in
			// them is measured by their spans - this is where the driver gets
			// the work, and where any cost of building it lands.
			ENGINE_PROFILE_CAT("submit", core::ProfileCategory::Render);

			// The main buffer goes first: its submit queues the present, and on
			// SDL's one unified queue it is what guarantees every pass has
			// executed before the later-transfer buffer's downloads read their
			// textures. The fences below therefore move to that second buffer.
			bool sceneSubmitted = false;
			{
				ENGINE_PROFILE_CAT("submit.scene", core::ProfileCategory::Render);
				sceneSubmitted = State->BatchActive ? State->SubmitFrameBatchCommand(Live.Command)
													: State->SubmitSceneCommand(Live.Command);
			}
			const bool batchOwned = State->BatchActive;
			if (batchOwned) {
				State->BatchSubmit = {
					Live.Command,
					sceneSubmitted ? Impl::BatchSubmitStatus::Submitted : Impl::BatchSubmitStatus::Failed,
				};
			}
			Result.Submitted = sceneSubmitted;
			if (!sceneSubmitted) {
				if (!batchOwned) {
					State->VisibilityWorking.Invalidate();
					State->VisibilityCompleted = {};
					State->StageProbe.Clear(State->Device);
					ENGINE_ERROR("SDL_SubmitGPUCommandBuffer: {}", SDL_GetError());
					State->CompleteResidentUploads(false);
					State->DiscardPendingGraphHistoryWrites(Live.Command);
					State->ClearSubmittedGraphHistoryWrites();
					State->Timestamps.Abandon(Live.TimingSlot);
					if (Live.TimingSlot < VulkanTimestamps::SLOTS) {
						State->PendingMarks[Live.TimingSlot].clear();
						State->AbandonCaptureTimings(Live.TimingSlot);
					}
				}
				if (capture != nullptr && fileCapture == nullptr) {
					gpu::ReleaseTransferBuffer(State->Device, capture);
				}
				if (!batchOwned) State->DropDownloads();
				return;
			}
			if (!batchOwned) {
				State->VisibilityCompleted = State->VisibilityWorking.Snapshot();
				ENGINE_PROFILE_CAT("submit.residency complete", core::ProfileCategory::Render);
				State->CompleteResidentUploads(true);
				State->CommitPendingGraphHistoryWrites(Live.Command);
				State->ClearSubmittedGraphHistoryWrites();
			}

			if (SDL_GPUCommandBuffer *downloads = State->DownloadCommand; downloads != nullptr) {
				ENGINE_PROFILE_CAT("submit.downloads", core::ProfileCategory::Render);
				State->DownloadCommand = nullptr;
				State->DownloadTiming->End();
				State->DownloadTiming.reset();
				Result.DownloadCommandBuffers++;
				if (capture != nullptr || State->HasSceneCaptureTransfers()) {
					// **A fence, and the stall is the point.** The pixels are
					// not there until the GPU has run the copy, so a capture has
					// to wait for it. That is a frame's worth of latency on the
					// frames a caller asked to capture and on no others. The
					// main buffer is already on the queue, so a failure here
					// loses this frame's downloads, never the frame itself.
					SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(downloads);
					if (fence == nullptr) {
						ENGINE_ERROR("SDL_SubmitGPUCommandBufferAndAcquireFence: {}", SDL_GetError());
						if (capture != nullptr && fileCapture == nullptr)
							gpu::ReleaseTransferBuffer(State->Device, capture);
						State->CompleteSceneCaptures(false);
						if (State->PreviewSubmitted) {
							State->Preview.Pending.Poll(true);
							State->Preview.Pixels.clear();
							State->Preview.Histogram = ImageHistogram{};
						}
					} else {
						const bool captureCompleted =
							gpu::WaitForFences(State->Device, true, &fence, 1, "scene capture completion");
						State->CompleteSceneCaptures(captureCompleted);
						SDL_ReleaseGPUFence(State->Device, fence);
						if (State->PreviewSubmitted) {
							State->Preview.Pending.Poll(true);
							State->CollectPreview();
						}

						const bool wroteCapture =
							captureCompleted && !capturePath.empty() &&
							(fileCapture != nullptr
								 ? fileCapture->Result.Status == SceneCaptureStatus::Ready &&
									   State->WriteCapture(fileCapture->Result, capturePath)
								 : capture != nullptr && State->WriteCapture(
															 capture,
															 captureSource.Width,
															 captureSource.Height,
															 captureSource.Format,
															 capturePath
														 ));
						if (wroteCapture) {
							ENGINE_INFO(
								"captured {} x {} to {}",
								captureSource.Width,
								captureSource.Height,
								capturePath.string()
							);
						}

						if (capture != nullptr && fileCapture == nullptr)
							gpu::ReleaseTransferBuffer(State->Device, capture);

						// Once. A request that repeated would write a file
						// every frame and stall every one of them.
						if (explicitSceneCapture && !capturingAuthored) {
							State->CapturePath.clear();
							State->CaptureSlot = Renderer::ANY_VIEWPORT;
						}
						if (explicitWindowCapture) {
							State->WindowCapturePath.clear();
							gpu::ReleaseTexture(State->Device, State->WindowCaptureTexture);
							State->WindowCaptureTexture = nullptr;
							State->WindowCaptureWidth = 0;
							State->WindowCaptureHeight = 0;
						}
					}
				} else if (State->PreviewSubmitted) {
					State->Preview.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(downloads);
					if (State->Preview.Fence == nullptr) {
						ENGINE_ERROR(
							"resource preview: SDL_SubmitGPUCommandBufferAndAcquireFence: {}", SDL_GetError()
						);
						State->Preview.Pending.Poll(true);
						State->Preview.Pixels.clear();
						State->Preview.Histogram = ImageHistogram{};
					}
				} else if (!SDL_SubmitGPUCommandBuffer(downloads)) {
					ENGINE_ERROR("SDL_SubmitGPUCommandBuffer (downloads): {}", SDL_GetError());
				}
			}
		}
		if (Live.TimingSlot < VulkanTimestamps::SLOTS) {
			State->Timestamps.Submitted(Live.TimingSlot);
		}

		// **Not presented, because there is nowhere to present to.** A caller
		// counting presented frames gets zero from a headless renderer, which is
		// the honest answer - what it should count instead is captures, or its
		// own loop.
		Result.Presented = swapchain != nullptr;
		return;
	}

}
