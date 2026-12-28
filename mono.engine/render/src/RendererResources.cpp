// Renderer content and settings: meshes, textures, shaders, portal lens
// programs, post process shaders, and the lighting and surface settings.

#include "DisplayColour.hpp"
#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "bodies/BodyField.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "presentation/FrameBatch.hpp"
#include "resources/BakeShader.hpp"
#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ResourcePreview.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderBinary.hpp"
#include "resources/StartupCompilation.hpp"
#include "resources/TextureBand.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/assets/TextureSequence.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/gui/Video.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/render/portal/PortalExchange.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>

#include <algorithm>

// `scene::ReflectCamera` and `scene::SurfacePane`: where a mirror's camera goes
// for a viewer that is not the eye, which is what makes the levels below the
// first a recursion rather than a repeat.
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_video.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <spirv_cross.hpp>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace engine::render {
	core::Name Renderer::Impl::MeshContentOwner(core::Name name, core::Name owner) {
		if (!owner.IsValid()) return {};
		static const auto builtins = [] {
			std::array<core::Name, assets::BUILTIN_MESH_COUNT> names;
			for (uint8_t index = 0; index < names.size(); ++index) {
				names[index] = core::Name(assets::BuiltinName(static_cast<assets::BuiltinMesh>(index)));
			}
			return names;
		}();
		return std::find(builtins.begin(), builtins.end(), name) != builtins.end() ? core::Name{} : owner;
	}

	core::Name Renderer::Impl::TextureContentOwner(core::Name name, core::Name owner, core::Name world) {
		static const auto builtins = [] {
			std::array<core::Name, assets::BUILTIN_TEXTURE_COUNT> names;
			for (uint8_t index = 0; index < assets::BUILTIN_TEXTURE_COUNT; index++)
				names[index] = core::Name(assets::BuiltinName(static_cast<assets::BuiltinTexture>(index)));
			return names;
		}();
		// Generated images belong to their world; Studio keeps imported assets shared.
		const auto text = name.Text();
		if (world.IsValid() &&
			(text.starts_with("imagegraph-instance://") || text.starts_with("editable-image://") ||
			 scene::IsRenderCameraContent(text) || text.starts_with(gui::VIDEO_TEXTURE_PREFIX)))
			return world;
		return std::find(builtins.begin(), builtins.end(), name) != builtins.end() ? core::Name{} : owner;
	}

	bool Renderer::MeshExtentOf(const core::Name &name, core::Vector3 &out, core::Name owner) const {
		if (State == nullptr || !State->Meshes.Has(name, Impl::MeshContentOwner(name, owner))) {
			return false;
		}
		out = State->Meshes.Resolve(name, Impl::MeshContentOwner(name, owner)).Extent;
		return true;
	}

	bool Renderer::AddMesh(const core::Name &name, const assets::MeshData &mesh, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) {
			return false;
		}

		// **Accumulated here and uploaded by `Render`**, which is what makes a
		// burst of arrivals cost one transfer. It used to upload on the spot,
		// and because a copy pass cannot write part of a cycled buffer that
		// meant re-sending the whole table per mesh: admitting N meshes moved
		// O(N^2) bytes over the bus and froze the frame that a game finished
		// loading in. The entry is registered immediately either way, so
		// `MeshExtentOf` and the parts waiting to be sized by it are unaffected.
		//
		if (!State->Meshes.Add(name, mesh, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::PatchMesh(const core::Name &name, const MeshVertexPatch &patch, core::Name owner) {
		if (State == nullptr || !State->Meshes.Patch(name, patch, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	uint64_t Renderer::MeshRevision(const core::Name &name, core::Name owner) const {
		return State == nullptr ? 0 : State->Meshes.RevisionOf(name, Impl::MeshContentOwner(name, owner));
	}

	bool Renderer::DropMesh(const core::Name &name, core::Name owner) {
		if (State == nullptr || !State->Meshes.Drop(name, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	MeshCopyStatus Renderer::CopyMesh(
		const core::Name &name, assets::MeshData &out, size_t vertexLimit, size_t indexLimit, core::Name owner
	) const {
		return State != nullptr ? State->Meshes.Copy(name, out, vertexLimit, indexLimit, owner)
								: MeshCopyStatus::Missing;
	}

	TextureCopyStatus Renderer::CopyTexture(
		const core::Name &name, assets::TextureData &out, size_t byteLimit, core::Name owner
	) const {
		return State != nullptr ? State->Textures.Copy(name, out, byteLimit, owner)
								: TextureCopyStatus::Missing;
	}

	bool Renderer::AddPackedMesh(const core::Name &name, const PackedMeshData &mesh, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) return false;
		if (!State->Meshes.AddPacked(name, mesh, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	void Renderer::DropContentOwner(core::Name owner) {
		if (State == nullptr || !owner.IsValid()) return;
		for (auto graph = State->ImageGraphs.Documents.begin();
			 graph != State->ImageGraphs.Documents.end();) {
			if (graph->second.Owner != owner) {
				++graph;
				continue;
			}
			State->ImageGraphs.ReleaseDocument(State->Device, State->Textures, graph->second);
			graph = State->ImageGraphs.Documents.erase(graph);
			++State->ResourceEpoch;
		}
		for (auto &refusals : State->ShaderRefusals)
			std::erase_if(refusals, [&](const auto &entry) {
				return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
			});
		for (auto *edits : {&State->SurfaceEdits, &State->PassEdits})
			std::erase_if(*edits, [&](const auto &entry) {
				return static_cast<uint32_t>(entry.first >> 32) == owner.Id();
			});
		bool shaders = false;
		for (auto entry = State->ShaderVariants.begin(); entry != State->ShaderVariants.end();) {
			const uint64_t key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			if (!shaders) (void)WaitForFrame();
			State->DropShaderVariant(core::Name::FromId(static_cast<uint32_t>(key)), owner);
			shaders = true;
		}
		for (auto entry = State->LensPipelines.begin(); entry != State->LensPipelines.end();) {
			if (static_cast<uint32_t>(entry->first >> 32) != owner.Id()) {
				++entry;
				continue;
			}
			if (!shaders) (void)WaitForFrame();
			State->Graphics.Release(entry->second.Pipeline);
			entry = State->LensPipelines.erase(entry);
			shaders = true;
		}
		for (auto entry = State->PassPipelines.begin(); entry != State->PassPipelines.end();) {
			if (static_cast<uint32_t>(entry->first >> 32) != owner.Id()) {
				++entry;
				continue;
			}
			if (!shaders) (void)WaitForFrame();
			State->ReleasePass(entry->second);
			entry = State->PassPipelines.erase(entry);
			shaders = true;
		}
		if (const auto found = State->PostProcessPipelines.find(owner.Id());
			found != State->PostProcessPipelines.end()) {
			if (!shaders) (void)WaitForFrame();
			State->Graphics.Release(found->second.Pipeline);
			State->PostProcessPipelines.erase(found);
			shaders = true;
		}
		const size_t awaited = State->Textures.Awaited();
		const size_t textures = State->Textures.DropOwner(owner);
		const size_t meshes = State->Meshes.DropOwner(owner);
		if (shaders || textures != 0 || meshes != 0 || awaited != State->Textures.Awaited()) {
			++State->ResourceEpoch;
		}
	}

	bool Renderer::AddTexture(const core::Name &name, const assets::TextureData &image, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) {
			return false;
		}
		// Every image a file, the network or a script supplies passes here or through
		// `AddTextureBand`, so the side cap is applied whatever the caller did.
		if (!assets::FitsGameImage(image)) {
			assets::TextureData fitted;
			if (!assets::FitGameImage(image, fitted) || !State->Textures.Add(name, fitted, owner))
				return false;
		} else if (!State->Textures.Add(name, image, owner)) {
			return false;
		}
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::RefillTexture(
		const core::Name &name,
		const assets::TextureData &shape,
		std::span<const std::byte> pixels,
		core::Name owner
	) {
		if (State == nullptr || State->Device == nullptr) return false;
		if (!State->Textures.Refill(name, shape, pixels, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	TextureBandStatus AddTextureBand(
		Renderer &renderer,
		const core::Name &name,
		const assets::TextureData &image,
		size_t bandBytes,
		core::Name owner,
		const core::ChannelLayout &layout
	) {
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return TextureBandStatus::Refused;
		// The cap of `AddTexture`. An upload in parts has no smaller copy to fall back on.
		if (!assets::FitsGameImage(image)) return TextureBandStatus::Refused;
		const TextureBandStatus status = State->Textures.AddBand(name, image, bandBytes, owner, layout);
		if (status == TextureBandStatus::Added) ++State->ResourceEpoch;
		return status;
	}

	void Renderer::ExpectTexture(const core::Name &name, core::Name owner) {
		if (State != nullptr && name.IsValid() && !State->Textures.Expecting(name, owner)) {
			State->Textures.Expect(name, owner);
			++State->ResourceEpoch;
		}
	}

	void Renderer::StopExpectingTexture(const core::Name &name, core::Name owner) {
		if (State != nullptr && State->Textures.Expecting(name, owner)) {
			State->Textures.StopExpecting(name, owner);
			++State->ResourceEpoch;
		}
	}

	bool Renderer::ExpectingTexture(const core::Name &name, core::Name owner) const {
		return State != nullptr && State->Textures.Expecting(name, owner);
	}

	bool Renderer::AddTextureSequence(
		core::Name name, assets::TextureSequenceData sequence, core::Name owner
	) try {
		RequireOwningThread("AddTextureSequence");
		if (!State || !State->Device || !sequence.IsValid() || sequence.FrameDurations.size() <= 256)
			return false;
		ENGINE_PROFILE_CAT("sequence atlas upload", core::ProfileCategory::Assets);
		assets::TextureData image;
		if (!assets::PackTextureSequence(sequence, image)) return false;
		if (!State->Textures.Add(name, image, owner)) return false;
		++State->ResourceEpoch;
		core::Metrics::Count("render.sequence.upload_bytes", static_cast<double>(image.Pixels.size()));
		return true;
	} catch (const std::bad_alloc &) {
		return false;
	}

	void Renderer::SetAnimationTime(double seconds) {
		if (State != nullptr) {
			State->AnimationSeconds = seconds;
		}
	}

	void Renderer::SetSurfaceBounces(uint32_t bounces) {
		if (State != nullptr) {
			// **Zero is kept rather than floored, and that is the change.** It
			// used to mean "no surface pass at all", which nobody wanted and
			// which has a clearer spelling; it is
			// `scene::AUTOMATIC_SURFACE_BOUNCES` now, and it is the default. A
			// stated number still floors at one for the original reason.
			//
			// **Capped**, which it did not need to be while this counted
			// iterations of one pass. It counts levels of a recursion - see
			// `MAX_SURFACE_DEPTH` for why that turns a large number from
			// wasteful into unfinishable.
			State->SurfaceBounces = bounces == 0 ? 0u : std::clamp<uint32_t>(bounces, 1u, MAX_SURFACE_DEPTH);
		}
	}

	uint32_t Renderer::SurfaceBounces() const {
		return State == nullptr ? 0u : State->SurfaceBounces;
	}

	void Renderer::SetSurfaceLimit(uint32_t panes) {
		if (State != nullptr) {
			// **Clamped here rather than at every use.** `scene::MAX_SURFACES`
			// is how far the per-viewport slot arrays reach, and a world may
			// state a larger number - `scene::SurfaceLimit` says in as many
			// words that the ceiling belongs to whoever draws. Zero is kept: a
			// world that wants its mirrors off has to be able to say so.
			State->SurfaceLimit = std::min<uint32_t>(panes, scene::MAX_SURFACES);
		}
	}

	uint32_t Renderer::SurfaceLimit() const {
		return State == nullptr ? static_cast<uint32_t>(scene::DEFAULT_SURFACE_LIMIT) : State->SurfaceLimit;
	}

	void Renderer::SetWireframe(bool enabled) {
		if (State != nullptr) {
			State->WireframeMode = enabled;
		}
	}

	bool Renderer::Wireframe() const {
		return State != nullptr && State->WireframeMode;
	}

	void Renderer::SetShaderOwnersFollowWorlds(bool follow) {
		if (State != nullptr) State->ShaderOwnersFollowWorlds = follow;
	}

	void Renderer::SetUntextured(bool enabled) {
		if (State != nullptr) {
			State->UntexturedMode = enabled;
		}
	}

	void Renderer::SetImpostorView(bool tinted, bool everywhere) {
		if (State == nullptr ||
			(State->ImpostorsTinted == tinted && State->ImpostorsEverywhere == everywhere))
			return;
		State->ImpostorsTinted = tinted;
		State->ImpostorsEverywhere = everywhere;
		++State->ResourceEpoch;
	}

	void Renderer::SetMeshLodDefaults(std::array<float, 3> minimumDistances, bool cullOffscreen) {
		if (State == nullptr) return;
		Impl::LodState &lod = State->Lod;
		if (lod.DefaultDistances == minimumDistances && lod.CullOffscreen == cullOffscreen) return;
		lod.DefaultDistances = minimumDistances;
		lod.CullOffscreen = cullOffscreen;
		++State->ResourceEpoch;
	}

	void Renderer::SetSun(
		const core::Vector3 &direction, const core::Color3 &ambient, const core::Color3 &direct
	) {
		if (State == nullptr) {
			return;
		}

		// **Normalised by the caller and checked here.** `scene::LightingOf` already
		// does it, and a direction of zero arriving from anywhere else would
		// shade every surface by `dot(n, 0)` - a world that goes flat grey with
		// nothing in the log to say why.
		const float length = direction.Magnitude();
		if (length > 0.0f) {
			State->Sun = glm::vec3{direction.X / length, direction.Y / length, direction.Z / length};
		}

		State->Ambient = glm::vec4{ambient.R, ambient.G, ambient.B, 1.0f};
		State->Direct = glm::vec4{direct.R, direct.G, direct.B, 1.0f};
	}

	void Renderer::SetLighting(const scene::WorldLighting &lighting) {
		if (State == nullptr) {
			return;
		}

		SetSun(lighting.Direction, lighting.Ambient, lighting.Direct);
		State->OutdoorAmbient = glm::vec4{
			lighting.OutdoorAmbient.R,
			lighting.OutdoorAmbient.G,
			lighting.OutdoorAmbient.B,
			1.0f,
		};
		State->FogColour = glm::vec4{lighting.FogColor.R, lighting.FogColor.G, lighting.FogColor.B, 1.0f};
		State->FogStart = std::max(lighting.FogStart, 0.0f);
		State->FogEnd = std::max(lighting.FogEnd, State->FogStart);
		State->HazeDistance = std::max(lighting.HazeDistance, 0.0f);
		State->BloomThreshold = std::max(lighting.BloomThreshold, 0.0f);
		State->BloomIntensity = std::max(lighting.BloomIntensity, 0.0f);
		State->BloomRadius = std::max(lighting.BloomRadius, 0.0f);
		State->DepthOfFieldIntensity = std::clamp(lighting.DepthOfFieldIntensity, 0.0f, 1.0f);
		State->DepthOfFieldFocusDistance = std::max(lighting.DepthOfFieldFocusDistance, 0.0f);
		State->DepthOfFieldFocusRange = std::max(lighting.DepthOfFieldFocusRange, 0.0f);
		State->DepthOfFieldRadius = std::max(lighting.DepthOfFieldRadius, 0.0f);
		State->GodRayIntensity = std::max(lighting.GodRayIntensity, 0.0f);
		State->GodRayThreshold = std::max(lighting.GodRayThreshold, 0.0f);
		State->GodRayRadius = std::max(lighting.GodRayRadius, 0.0f);
		State->Stars = lighting.Stars;
		State->EnvironmentState = lighting.EnvironmentState;
		State->Volumes = lighting.Volumes;
		State->VolumeCount = std::min(lighting.VolumeCount, State->Volumes.size());
		State->ShaderLenses = lighting.ShaderLenses;
		State->ShaderLensCount = std::min(lighting.ShaderLensCount, State->ShaderLenses.size());
		State->Wormholes = lighting.Wormholes;
		State->WormholeCount = std::min(lighting.WormholeCount, State->Wormholes.size());
		State->WormholeRiders = lighting.WormholeRiders;
		State->WormholeRiderCount = std::min(lighting.WormholeRiderCount, State->WormholeRiders.size());
		State->WormholeEye = lighting.WormholeEye;
		State->WorldRenderFeatures = lighting.RenderFeatures;
		State->HalfResolutionAmbientOcclusion = lighting.HalfResolutionAmbientOcclusion;
		State->ScreenSpaceReflections = lighting.ScreenSpaceReflections;
		State->Passes = lighting.Passes;
		State->PassCount = std::min(lighting.PassCount, State->Passes.size());
	}

	scene::WorldLighting Renderer::CurrentLighting() const {
		if (State == nullptr) {
			return {};
		}

		scene::WorldLighting lighting;
		lighting.Direction = core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z};
		lighting.Ambient = core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z};
		lighting.OutdoorAmbient = core::Color3{
			State->OutdoorAmbient.x,
			State->OutdoorAmbient.y,
			State->OutdoorAmbient.z,
		};
		lighting.Direct = core::Color3{State->Direct.x, State->Direct.y, State->Direct.z};
		lighting.FogColor = core::Color3{State->FogColour.x, State->FogColour.y, State->FogColour.z};
		lighting.FogStart = State->FogStart;
		lighting.FogEnd = State->FogEnd;
		lighting.HazeDistance = State->HazeDistance;
		lighting.BloomThreshold = State->BloomThreshold;
		lighting.BloomIntensity = State->BloomIntensity;
		lighting.BloomRadius = State->BloomRadius;
		lighting.DepthOfFieldIntensity = State->DepthOfFieldIntensity;
		lighting.DepthOfFieldFocusDistance = State->DepthOfFieldFocusDistance;
		lighting.DepthOfFieldFocusRange = State->DepthOfFieldFocusRange;
		lighting.DepthOfFieldRadius = State->DepthOfFieldRadius;
		lighting.GodRayIntensity = State->GodRayIntensity;
		lighting.GodRayThreshold = State->GodRayThreshold;
		lighting.GodRayRadius = State->GodRayRadius;
		lighting.Stars = State->Stars;
		lighting.EnvironmentState = State->EnvironmentState;
		lighting.Volumes = State->Volumes;
		lighting.VolumeCount = State->VolumeCount;
		lighting.ShaderLenses = State->ShaderLenses;
		lighting.ShaderLensCount = State->ShaderLensCount;
		lighting.Wormholes = State->Wormholes;
		lighting.WormholeCount = State->WormholeCount;
		lighting.WormholeRiders = State->WormholeRiders;
		lighting.WormholeRiderCount = State->WormholeRiderCount;
		lighting.WormholeEye = State->WormholeEye;
		lighting.RenderFeatures = State->WorldRenderFeatures;
		lighting.HalfResolutionAmbientOcclusion = State->HalfResolutionAmbientOcclusion;
		lighting.ScreenSpaceReflections = State->ScreenSpaceReflections;
		lighting.Passes = State->Passes;
		lighting.PassCount = State->PassCount;
		return lighting;
	}

	FlipbookCell Renderer::TextureCell(const core::Name &name, double seconds, core::Name owner) const {
		if (State == nullptr) {
			return {};
		}
		return State->Textures.CellOf(name, seconds, Impl::TextureContentOwner(name, owner));
	}

	namespace {
		uint64_t AnimationSignatureOf(const RendererAccess::Impl &state, double seconds, bool drawnOnly) {
			const uint64_t textures = state.Textures.AnimationSignature(seconds, drawnOnly);
			const uint64_t bodies = BodyMotionSignature(state, seconds);
			const uint64_t foliage = FoliageMotionSignature(state, seconds);
			const uint64_t impostors = ImpostorWorkSignature(state);
			const uint64_t terrain = TerrainMotionSignature(state, seconds);
			uint64_t moving = textures;
			for (const uint64_t part : {bodies, foliage, impostors, terrain})
				if (part != 0) moving = scene::MixSignature(moving, part);
			return moving;
		}
	}

	uint64_t Renderer::TextureAnimationSignature(double seconds) const {
		return State == nullptr ? 0 : AnimationSignatureOf(*State, seconds, false);
	}

	uint64_t Renderer::DrawnAnimationSignature(double seconds) const {
		return State == nullptr ? 0 : AnimationSignatureOf(*State, seconds, true);
	}

	uint64_t Renderer::ResourceRevision() const {
		return State == nullptr ? 0 : State->ResourceEpoch;
	}

	bool Renderer::HasPendingWeatherWork(uint64_t world) const {
		return State != nullptr && State->HasPendingWeatherWork(world);
	}

	void *Renderer::TextureHandle(const core::Name &name, core::Name owner) const {
		if (State == nullptr) {
			return nullptr;
		}
		return State->Textures.Find(name, Impl::TextureContentOwner(name, owner));
	}

	uint64_t Renderer::TextureRevision() const {
		return State == nullptr ? 1 : State->Textures.TimingRevision();
	}

	bool Renderer::TextureSamplesSRGB(const core::Name &name, core::Name owner) const {
		assets::TextureFormat format{};
		return State != nullptr &&
			   State->Textures.FormatOf(name, format, Impl::TextureContentOwner(name, owner)) &&
			   assets::IsSRGB(format);
	}

	bool
	Renderer::TextureSize(const core::Name &name, uint32_t &width, uint32_t &height, core::Name owner) const {
		if (State == nullptr) {
			return false;
		}
		return State->Textures.SizeOf(name, width, height, Impl::TextureContentOwner(name, owner));
	}

	bool Renderer::DropTexture(const core::Name &name, core::Name owner) {
		if (State == nullptr) {
			return false;
		}
		if (!State->Textures.Drop(name, owner)) return false;
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::AddShader(
		const core::Name &name,
		std::span<const uint32_t> spirv,
		core::Name owner,
		std::span<const uint32_t> gbuffer,
		std::span<const std::vector<uint32_t>> vertex
	) {
		if (State == nullptr || State->Device == nullptr || !name.IsValid() || spirv.empty()) {
			return false;
		}

		assets::Hasher hasher;
		hasher.Update(std::as_bytes(spirv));
		for (const auto &stage : vertex)
			hasher.Update(std::as_bytes(std::span(stage)));
		const auto hash = vertex.empty() ? assets::Hasher::Of(std::as_bytes(spirv)) : hasher.Finish();
		const auto held = State->ShaderVariants.find(Impl::ShaderVariantKey(name, owner));
		if (held != State->ShaderVariants.end() && held->second.CodeHash == hash) return true;

		// **Built on the spot rather than at the next frame's barrier**, which
		// is `AddMesh`'s rule and its reason: a caller has already arranged for
		// this to be a moment it controls - a content pump or a
		// `ShaderLibrary::Refresh` - so deferring would add a second
		// synchronisation point for a caller that already had one.
		Impl::ShaderVariant variant;
		variant.CodeHash = hash;
		auto build = State->DescribeVariant(variant, name, spirv, gbuffer, vertex, false);
		if (!build) return false;
		ShaderBuild::RunAll(std::array{&*build});
		return State->InstallVariant(*this, Impl::ShaderVariantKey(name, owner), variant, *build);
	}

	bool Renderer::AddMaterialShader(
		const core::Name &name,
		std::span<const uint32_t> spirv,
		core::Name owner,
		std::span<const uint32_t> gbuffer,
		std::span<const std::vector<uint32_t>> vertex
	) {
		for (const auto words : {spirv, gbuffer}) {
			if (words.empty() && !spirv.empty()) continue;
			if (const auto failure = AdmitMaterialSamplers(words)) {
				ENGINE_ERROR("material shader '{}': {}", name.Text(), *failure);
				return false;
			}
		}
		return AddShader(name, spirv, owner, gbuffer, vertex);
	}

	void SetTextureStreaming(Renderer &renderer, size_t budget, size_t uploadPerFrame, uint32_t baseSide) {
		auto &State = RendererAccess::State(renderer);
		if (State != nullptr) State->Textures.SetStreaming(budget, uploadPerFrame, baseSide);
	}

	void SetTextureAnisotropy(Renderer &renderer, uint32_t places) {
		auto &State = RendererAccess::State(renderer);
		if (State != nullptr) State->Textures.SetAnisotropy(places);
	}

	void PrewarmTexture(
		Renderer &renderer, const core::Name &name, uint32_t level, uint32_t frames, core::Name owner
	) {
		auto &State = RendererAccess::State(renderer);
		if (State != nullptr) State->Textures.Prewarm(name, owner, level, frames);
	}

	TextureTable::StreamState
	TextureStreaming(const Renderer &renderer, const core::Name &name, core::Name owner) {
		const auto &State = RendererAccess::State(renderer);
		return State == nullptr ? TextureTable::StreamState{} : State->Textures.StreamingState(name, owner);
	}

	TextureTable::StreamTotals TextureStreamingTotals(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		return State == nullptr ? TextureTable::StreamTotals{} : State->Textures.StreamingTotals();
	}

	size_t TextureBytes(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		return State == nullptr ? 0 : State->Textures.ResidentBytes();
	}

	bool AddBakeShader(
		Renderer &renderer, const core::Name &name, std::span<const uint32_t> spirv, core::Name owner
	) {
		auto &State = RendererAccess::State(renderer);
		return State != nullptr && State->Device != nullptr && State->AddBakeVariant(name, owner, spirv);
	}

	bool Renderer::DropShader(const core::Name &name, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) {
			return false;
		}
		if (!State->ShaderVariants.contains(Impl::ShaderVariantKey(name, owner))) {
			return false;
		}

		(void)WaitForFrame();
		State->DropShaderVariant(name, owner);
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::HasShader(const core::Name &name, core::Name owner) const {
		return State != nullptr && name.IsValid() &&
			   State->ShaderVariants.contains(Impl::ShaderVariantKey(name, owner));
	}

	namespace {
		std::atomic<uint64_t> NextPortalLensToken{1};

		uint64_t TakePortalLensToken() {
			auto token = NextPortalLensToken.load(std::memory_order_relaxed);
			while (token != 0) {
				if (NextPortalLensToken.compare_exchange_weak(token, token + 1, std::memory_order_relaxed))
					return token;
			}
			return 0;
		}

		bool ValidCapturedLensProgram(std::span<const uint32_t> words) {
			if (AdmitShaderModule(words, ShaderStage::Fragment)) return false;
			try {
				spirv_cross::Compiler module(words.data(), words.size());
				const auto resources = module.get_shader_resources();
				if (!resources.storage_buffers.empty() || !resources.storage_images.empty() ||
					!resources.subpass_inputs.empty() || !resources.atomic_counters.empty() ||
					!resources.acceleration_structures.empty() || !resources.gl_plain_uniforms.empty() ||
					!resources.tensors.empty() || !resources.push_constant_buffers.empty() ||
					!resources.shader_record_buffers.empty() || !resources.separate_images.empty() ||
					!resources.separate_samplers.empty() || !resources.builtin_outputs.empty() ||
					resources.sampled_images.size() > 2 || resources.uniform_buffers.size() > 1 ||
					resources.stage_inputs.size() > 1 || resources.stage_outputs.size() != 1)
					return false;
				const auto vector = [](const spirv_cross::SPIRType &type, uint32_t count) {
					return type.basetype == spirv_cross::SPIRType::Float && type.width == 32 &&
						   type.vecsize == count && type.columns == 1 && type.array.empty();
				};
				for (const auto &input : resources.stage_inputs)
					if (module.get_decoration(input.id, spv::DecorationLocation) != 0 ||
						!vector(module.get_type(input.type_id), 2))
						return false;
				const auto &output = resources.stage_outputs.front();
				if (module.get_decoration(output.id, spv::DecorationLocation) != 0 ||
					module.get_decoration(output.id, spv::DecorationIndex) != 0 ||
					!vector(module.get_type(output.type_id), 4))
					return false;
				uint32_t samplerBindings = 0;
				for (const auto &sampler : resources.sampled_images) {
					const auto binding = module.get_decoration(sampler.id, spv::DecorationBinding);
					const auto &type = module.get_type(sampler.type_id);
					if (module.get_decoration(sampler.id, spv::DecorationDescriptorSet) != 2 || binding > 1 ||
						(samplerBindings & (1u << binding)) != 0 || !type.array.empty() ||
						type.image.dim != spv::Dim2D || type.image.arrayed || type.image.ms ||
						type.image.depth ||
						module.get_type(type.image.type).basetype != spirv_cross::SPIRType::Float)
						return false;
					samplerBindings |= 1u << binding;
				}
				for (const auto &uniform : resources.uniform_buffers) {
					const auto &type = module.get_type(uniform.base_type_id);
					if (module.get_decoration(uniform.id, spv::DecorationDescriptorSet) != 3 ||
						module.get_decoration(uniform.id, spv::DecorationBinding) != 0 ||
						!module.get_type(uniform.type_id).array.empty() || type.member_types.size() > 7 ||
						module.get_declared_struct_size(type) > sizeof(LensPassUniforms))
						return false;
					constexpr std::array<uint32_t, 7> offsets{
						0,
						64,
						128,
						144,
						160,
						176,
						static_cast<uint32_t>(offsetof(LensPassUniforms, CameraDepth))
					};
					for (uint32_t member = 0; member < type.member_types.size(); ++member) {
						const auto &field = module.get_type(type.member_types[member]);
						if (module.type_struct_member_offset(type, member) != offsets[member]) return false;
						if (member < 2) {
							if (field.basetype != spirv_cross::SPIRType::Float || field.width != 32 ||
								field.vecsize != 4 || field.columns != 4 || !field.array.empty() ||
								module.type_struct_member_matrix_stride(type, member) != 16 ||
								module.has_member_decoration(type.self, member, spv::DecorationRowMajor))
								return false;
						} else if (member < 5) {
							if (!vector(field, 4)) return false;
						} else if (member == 5) {
							if (field.basetype != spirv_cross::SPIRType::Struct || field.array.size() != 1 ||
								!field.array_size_literal[0] ||
								field.array[0] != scene::MAX_SCENE_SHADER_LENSES ||
								field.member_types.size() != 5 ||
								module.type_struct_member_array_stride(type, member) !=
									sizeof(LensPassUniforms::LensUniform))
								return false;
							for (uint32_t component = 0; component < 5; ++component)
								if (!vector(module.get_type(field.member_types[component]), 4) ||
									module.type_struct_member_offset(field, component) != component * 16)
									return false;
						} else if (!vector(field, 4)) {
							return false;
						}
					}
				}
				return true;
			} catch (const spirv_cross::CompilerError &) {
				return false;
			}
		}
	}

	uint64_t RetainPortalLensPrograms(Renderer &renderer, const PortalCaptureLenses &lenses) {
		auto &State = RendererAccess::State(renderer);
		ENGINE_PROFILE_CAT("captured lens programs retain", core::ProfileCategory::Render);
		RendererAccess::RequireOwningThread(renderer, "RetainPortalLensPrograms");
		if (!State || !State->Device || lenses.Programs.empty() || !ValidPortalCaptureLenses(lenses))
			return 0;
		std::vector<RendererAccess::Impl::PortalLensProgramBinding> bindings;
		for (const auto &lens : lenses.Entries) {
			const core::Name name(lens.Shader);
			const auto held = std::find_if(bindings.begin(), bindings.end(), [&](const auto &binding) {
				return binding.Shader == name;
			});
			if (held != bindings.end()) {
				if (held->Hash != lens.ProgramHash) return 0;
				continue;
			}
			bindings.push_back({name, lens.ProgramHash});
		}
		std::sort(bindings.begin(), bindings.end(), [](const auto &left, const auto &right) {
			return left.Shader.Id() < right.Shader.Id();
		});
		for (auto &group : State->PortalLensPrograms) {
			if (group.Token != 0 && group.Bindings == bindings) {
				if (group.References == std::numeric_limits<size_t>::max()) return 0;
				++group.References;
				return group.Token;
			}
		}
		const auto free = std::find_if(
			State->PortalLensPrograms.begin(), State->PortalLensPrograms.end(), [](const auto &group) {
				return group.Token == 0;
			}
		);
		if (free == State->PortalLensPrograms.end()) return 0;
		for (const auto &binding : bindings) {
			const auto program =
				std::find_if(lenses.Programs.begin(), lenses.Programs.end(), [&](const auto &candidate) {
					return candidate.Hash == binding.Hash;
				});
			if (program == lenses.Programs.end() ||
				assets::Hasher::Of(std::as_bytes(std::span(program->SpirV))) != binding.Hash ||
				!ValidCapturedLensProgram(program->SpirV))
				return 0;
		}
		const auto token = TakePortalLensToken();
		if (token == 0) return 0;
		for (auto &binding : bindings) {
			const auto program =
				std::find_if(lenses.Programs.begin(), lenses.Programs.end(), [&](const auto &candidate) {
					return candidate.Hash == binding.Hash;
				});
			binding.Pipeline = State->CreateLensPipeline(binding.Shader, program->SpirV);
			if (!binding.Pipeline) {
				for (auto &installed : bindings)
					State->Graphics.Release(installed.Pipeline);
				return 0;
			}
		}
		State->WarmInstalled();
		*free = {.Token = token, .References = 1, .Bindings = std::move(bindings)};
		++State->ResourceEpoch;
		return free->Token;
	}

	void ReleasePortalLensPrograms(Renderer &renderer, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "ReleasePortalLensPrograms");
		if (!State || token == 0) return;
		for (auto &group : State->PortalLensPrograms) {
			if (group.Token != token) continue;
			if (--group.References != 0) return;
			(void)renderer.WaitForFrame();
			for (auto &binding : group.Bindings)
				State->Graphics.Release(binding.Pipeline);
			group = {};
			++State->ResourceEpoch;
			return;
		}
	}

	TargetPipeline Renderer::Impl::CreateLensPipeline(core::Name name, std::span<const uint32_t> spirv) {
		ENGINE_PROFILE_CAT("lens pipeline create", core::ProfileCategory::Render);
		constexpr ShaderSlots SLOTS{.Samplers = 2, .Uniforms = 1};
		if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Fragment, SLOTS)) {
			ENGINE_ERROR("lens shader '{}': {}", name.Text(), *refused);
			return {};
		}
		const bool toMsl = Binary.Form == resources::ShaderForm::Msl;
		std::string translated;
		if (toMsl) {
			msl::Translation result = msl::Translate(spirv);
			if (result.Failed) {
				ENGINE_ERROR("lens shader '{}' cannot be translated to MSL: {}", name.Text(), result.Error);
				return {};
			}
			translated = std::move(result.Source);
		}

		SDL_GPUShaderCreateInfo fragmentInfo{};
		fragmentInfo.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
								  : reinterpret_cast<const Uint8 *>(spirv.data());
		fragmentInfo.code_size = toMsl ? translated.size() : spirv.size() * sizeof(uint32_t);
		fragmentInfo.entrypoint = Binary.EntryPoint;
		fragmentInfo.format = Binary.Format;
		fragmentInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		fragmentInfo.num_samplers = SLOTS.Samplers;
		fragmentInfo.num_uniform_buffers = SLOTS.Uniforms;

		SDL_GPUShader *fragment = SDL_CreateGPUShader(Device, &fragmentInfo);
		if (fragment == nullptr) {
			ENGINE_ERROR("lens shader '{}': {}", name.Text(), SDL_GetError());
			return {};
		}
		SDL_GPUShader *vertex = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		if (vertex == nullptr) {
			Graphics.ReleaseShader(fragment);
			return {};
		}

		SDL_GPUColorTargetDescription target{};
		target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.target_info.color_target_descriptions = &target;
		info.target_info.num_color_targets = 1;
		const TargetPipeline pipeline = Graphics.Create(info);
		Graphics.ReleaseShader(vertex);
		Graphics.ReleaseShader(fragment);
		if (pipeline == nullptr) {
			ENGINE_ERROR("lens shader '{}' pipeline: {}", name.Text(), SDL_GetError());
		}
		return pipeline;
	}

	bool Renderer::AddLensShader(const core::Name &name, std::span<const uint32_t> spirv, core::Name owner) {
		if (State == nullptr || State->Device == nullptr || !name.IsValid() || spirv.empty()) {
			return false;
		}

		const auto hash = assets::Hasher::Of(std::as_bytes(spirv));
		const auto held = State->LensPipelines.find(Impl::ShaderVariantKey(name, owner));
		if (held != State->LensPipelines.end() && held->second.CodeHash == hash) return true;

		const TargetPipeline pipeline = State->CreateLensPipeline(name, spirv);
		if (!pipeline) return false;

		const auto previous = State->LensPipelines.find(Impl::ShaderVariantKey(name, owner));
		if (previous != State->LensPipelines.end()) {
			(void)WaitForFrame();
			State->Graphics.Release(previous->second.Pipeline);
			previous->second = {hash, pipeline};
		} else {
			State->LensPipelines.emplace(
				Impl::ShaderVariantKey(name, owner), Impl::LensVariant{hash, pipeline}
			);
		}
		State->WarmInstalled();
		++State->ResourceEpoch;
		return true;
	}

	namespace {
		// A fragment stage from SPIR-V, translated where the device takes MSL.
		SDL_GPUShader *ContentFragment(
			SDL_GPUDevice *device,
			const ShaderBinary &binary,
			core::Name name,
			std::span<const uint32_t> spirv,
			const ShaderSlots &slots
		) {
			if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Fragment, slots)) {
				ENGINE_ERROR("content shader '{}': {}", name.Text(), *refused);
				return nullptr;
			}
			std::string translated;
			const bool toMsl = binary.Form == resources::ShaderForm::Msl;
			if (toMsl) {
				msl::Translation result = msl::Translate(spirv);
				if (result.Failed) {
					ENGINE_ERROR(
						"content shader '{}' cannot be translated to MSL: {}", name.Text(), result.Error
					);
					return nullptr;
				}
				translated = std::move(result.Source);
			}
			SDL_GPUShaderCreateInfo info{};
			info.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
							  : reinterpret_cast<const Uint8 *>(spirv.data());
			info.code_size = toMsl ? translated.size() : spirv.size() * sizeof(uint32_t);
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			info.num_samplers = slots.Samplers;
			info.num_uniform_buffers = slots.Uniforms;
			SDL_GPUShader *shader = SDL_CreateGPUShader(device, &info);
			if (shader == nullptr) ENGINE_ERROR("content shader '{}': {}", name.Text(), SDL_GetError());
			return shader;
		}

		// A cloud compute stage from SPIR-V, shaped like the engine's own.
		//
		// A Metal device takes the same `msl::Translate` output the build stages
		// for the engine's own `.comp` files, so a hook reaches Metal clouds too.
		SDL_GPUComputePipeline *ContentCompute(
			SDL_GPUDevice *device,
			const ShaderBinary &binary,
			core::Name name,
			std::span<const uint32_t> spirv,
			uint32_t samplers
		) {
			if (spirv.empty()) return nullptr;
			const ShaderSlots slots{.Samplers = samplers, .Uniforms = 1, .WrittenImages = 1};
			if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Compute, slots)) {
				ENGINE_ERROR("content shader '{}': {}", name.Text(), *refused);
				return nullptr;
			}
			std::string translated;
			const bool toMsl = binary.Form == resources::ShaderForm::Msl;
			if (toMsl) {
				msl::Translation result = msl::Translate(spirv);
				if (result.Failed) {
					ENGINE_ERROR(
						"content shader '{}' cannot be translated to MSL: {}", name.Text(), result.Error
					);
					return nullptr;
				}
				translated = std::move(result.Source);
			}
			SDL_GPUComputePipelineCreateInfo info{};
			info.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
							  : reinterpret_cast<const Uint8 *>(spirv.data());
			info.code_size = toMsl ? translated.size() : spirv.size() * sizeof(uint32_t);
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.num_samplers = slots.Samplers;
			info.num_readwrite_storage_textures = slots.WrittenImages;
			info.num_uniform_buffers = slots.Uniforms;
			info.threadcount_x = 8;
			info.threadcount_y = 8;
			info.threadcount_z = 1;
			return SDL_CreateGPUComputePipeline(device, &info);
		}
	}

	void Renderer::Impl::ReleaseContentVariant(ContentVariant &variant) {
		for (auto &pipeline : variant.Particle)
			Graphics.Release(pipeline);
		for (auto &pipeline : variant.Field)
			Graphics.Release(pipeline);
		for (auto &pipeline : variant.Layer)
			Graphics.Release(pipeline);
		Graphics.Release(variant.WeatherFallback);
		if (variant.Clouds != nullptr) SDL_ReleaseGPUComputePipeline(Device, variant.Clouds);
		if (variant.WeatherClouds != nullptr) SDL_ReleaseGPUComputePipeline(Device, variant.WeatherClouds);
		variant = {};
	}

	const Renderer::Impl::ContentVariant *
	Renderer::Impl::ContentVariantFor(core::Name shader, core::Name owner) const {
		if (!shader.IsValid() || ContentVariants.empty()) return nullptr;
		const auto found = ContentVariants.find(ShaderVariantKey(shader, owner));
		return found == ContentVariants.end() ? nullptr : &found->second;
	}

	const Renderer::Impl::ContentVariant *Renderer::Impl::ContentLayerFor(core::Name shader) {
		if (!shader.IsValid() || ContentVariants.empty()) return nullptr;
		const auto found = ContentVariants.find(ShaderVariantKey(shader, ActiveShaderOwner));
		if (found == ContentVariants.end()) return nullptr;
		ContentVariant &variant = found->second;
		if (variant.Layer[0] == nullptr && !variant.LayerSpirV.empty() && ParticleVertexShader != nullptr) {
			// The layer program binds the particle texture, the shadow atlas and
			// the layer's two depth images, and pushes four blocks.
			SDL_GPUShader *fragment =
				ContentFragment(Device, Binary, shader, variant.LayerSpirV, {.Samplers = 4, .Uniforms = 4});
			if (fragment != nullptr) {
				variant.Layer = ParticleLayerPipelines(
					ParticleVertexShader,
					fragment,
					SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
					SDL_GPU_TEXTUREFORMAT_D32_FLOAT
				);
				Graphics.ReleaseShader(fragment);
			}
			// Tried once: a failed build keeps drawing the engine's program.
			variant.LayerSpirV.clear();
		}
		return &variant;
	}

	bool Renderer::AddContentShader(
		const core::Name &name, std::span<const std::span<const uint32_t>> spirv, core::Name owner
	) {
		if (State == nullptr || State->Device == nullptr || !name.IsValid() ||
			spirv.size() != CONTENT_PROGRAM_COUNT || spirv[0].empty() || spirv[1].empty() ||
			State->ParticleVertexShader == nullptr || State->FieldVertexShader == nullptr)
			return false;
		assets::Hasher hasher;
		for (const auto program : spirv)
			hasher.Update(std::as_bytes(program));
		const auto hash = hasher.Finish();
		const auto key = Impl::ShaderVariantKey(name, owner);
		const auto held = State->ContentVariants.find(key);
		if (held != State->ContentVariants.end() && held->second.CodeHash == hash) return true;

		Impl::ContentVariant variant{.CodeHash = hash};
		// Both particle programs bind a texture and the shadow atlas, and push the material,
		// lights and local shadows. An emitter's reads the depth behind it as well.
		SDL_GPUShader *particle =
			ContentFragment(State->Device, State->Binary, name, spirv[0], {.Samplers = 3, .Uniforms = 3});
		SDL_GPUShader *field =
			ContentFragment(State->Device, State->Binary, name, spirv[1], {.Samplers = 2, .Uniforms = 3});
		if (particle != nullptr && field != nullptr) {
			// Blended and additive, each for the display target and then HDR.
			for (size_t index = 0; index < variant.Particle.size(); ++index) {
				SDL_GPUColorTargetDescription target = State->ContentParticleTargets[index % 2];
				if (index >= 2) target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = State->ContentParticleInfo;
				info.vertex_shader = State->ParticleVertexShader;
				info.fragment_shader = particle;
				info.target_info.color_target_descriptions = &target;
				variant.Particle[index] = State->Graphics.Create(info);
			}
			for (size_t index = 0; index < variant.Field.size(); ++index) {
				SDL_GPUColorTargetDescription target = State->ContentFieldTarget;
				if (index == 1) target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = State->ContentFieldInfo;
				info.vertex_shader = State->FieldVertexShader;
				info.fragment_shader = field;
				info.target_info.color_target_descriptions = &target;
				variant.Field[index] = State->Graphics.Create(info);
			}
		}
		State->Graphics.ReleaseShader(particle);
		State->Graphics.ReleaseShader(field);
		// The same binding shapes `environment-clouds.comp` and
		// `weather-reconstruct.comp` are loaded with.
		variant.Clouds = ContentCompute(State->Device, State->Binary, name, spirv[2], 1);
		variant.WeatherClouds = ContentCompute(State->Device, State->Binary, name, spirv[3], 4);
		variant.LayerSpirV.assign(spirv[4].begin(), spirv[4].end());
		// The fallback is a full-screen pass over `overlay.vert`, like a lens.
		if (SDL_GPUShader *fallback = ContentFragment(
				State->Device, State->Binary, name, spirv[5], {.Samplers = 9, .Uniforms = 3}
			)) {
			if (SDL_GPUShader *vertex = State->LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0)) {
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fallback;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				variant.WeatherFallback = State->Graphics.Create(info);
				State->Graphics.ReleaseShader(vertex);
			}
			State->Graphics.ReleaseShader(fallback);
		}
		const bool built = std::ranges::all_of(variant.Particle, &TargetPipeline::Handle) &&
						   std::ranges::all_of(variant.Field, &TargetPipeline::Handle);
		if (!built) {
			ENGINE_ERROR("content shader '{}': {}", name.Text(), SDL_GetError());
			State->ReleaseContentVariant(variant);
			return false;
		}
		if (held != State->ContentVariants.end()) {
			(void)WaitForFrame();
			State->ReleaseContentVariant(held->second);
			held->second = variant;
		} else {
			State->ContentVariants.emplace(key, variant);
		}
		State->WarmInstalled();
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::DropContentShader(const core::Name &name, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) return false;
		const auto found = State->ContentVariants.find(Impl::ShaderVariantKey(name, owner));
		if (found == State->ContentVariants.end()) return false;
		(void)WaitForFrame();
		State->ReleaseContentVariant(found->second);
		State->ContentVariants.erase(found);
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::DropLensShader(const core::Name &name, core::Name owner) {
		if (State == nullptr || State->Device == nullptr) {
			return false;
		}
		const auto found = State->LensPipelines.find(Impl::ShaderVariantKey(name, owner));
		if (found == State->LensPipelines.end()) {
			return false;
		}
		(void)WaitForFrame();
		State->Graphics.Release(found->second.Pipeline);
		State->LensPipelines.erase(found);
		++State->ResourceEpoch;
		return true;
	}

	bool Renderer::HasPassShader(const core::Name &name, core::Name owner) const {
		return State != nullptr && name.IsValid() &&
			   State->PassPipelines.contains(Impl::ShaderVariantKey(name, owner));
	}

	bool Renderer::HasLensShader(const core::Name &name, core::Name owner) const {
		return State != nullptr && name.IsValid() &&
			   State->LensPipelines.contains(Impl::ShaderVariantKey(name, owner));
	}

	assets::ContentHash Renderer::LensShaderHash(const core::Name &name, core::Name owner) const {
		if (!State || !name.IsValid()) return {};
		const auto found = State->LensPipelines.find(Impl::ShaderVariantKey(name, owner));
		return found == State->LensPipelines.end() ? assets::ContentHash{} : found->second.CodeHash;
	}

	struct Renderer::Impl::ShaderEdit {
		// Its own copy, because the library's words go with the next edit.
		ShaderModule Module;
		ShaderVariant Surface;
		PassVariant Pass;
		std::optional<ShaderBuild> Build;
	};

	bool Renderer::PrepareShaders(
		const ShaderLibrary &library,
		std::span<const core::Name> materials,
		std::span<const core::Name> lenses,
		core::Name postProcess,
		core::Name owner,
		std::span<const core::Name> passes,
		ShaderEdits edits,
		std::span<const core::Name> idle
	) {
		if (State == nullptr || State->Device == nullptr) return false;
		const auto before = State->ResourceEpoch;
		// The Metal path builds on this thread alone.
		const bool behind = edits == ShaderEdits::Behind && State->Binary.Form != resources::ShaderForm::Msl;
		if (behind) State->ReadyAhead();
		// Without workers this is where they are made.
		if (State->ShaderTasks) State->ShaderTasks->Poll();
		const auto wanted = [](std::span<const core::Name> names, core::Name name) {
			return std::find(names.begin(), names.end(), name) != names.end();
		};
		const auto accepted = [](const ShaderModule *module) {
			return module != nullptr && !module->CodeHash.IsZero();
		};
		for (auto entry = State->ShaderVariants.begin(); entry != State->ShaderVariants.end();) {
			const auto key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			const auto name = core::Name::FromId(static_cast<uint32_t>(key));
			if (!wanted(materials, name) || !accepted(library.Find(name, owner))) DropShader(name, owner);
		}
		for (auto entry = State->ContentVariants.begin(); entry != State->ContentVariants.end();) {
			const auto key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			const auto name = core::Name::FromId(static_cast<uint32_t>(key));
			const auto *module = library.Find(name, owner);
			if (!wanted(materials, name) || !accepted(module) || !module->Content)
				DropContentShader(name, owner);
		}
		for (auto entry = State->LensPipelines.begin(); entry != State->LensPipelines.end();) {
			const auto key = (entry++)->first;
			if (static_cast<uint32_t>(key >> 32) != owner.Id()) continue;
			const auto name = core::Name::FromId(static_cast<uint32_t>(key));
			if (!wanted(lenses, name) || !accepted(library.FindLens(name, owner)))
				DropLensShader(name, owner);
		}
		// An edit goes with the shader it would replace, and a caller that waits begins anew.
		// So does one whose text became `another` kind, which has pipelines of its own. The
		// first pipelines of a name replace nothing and go with what `asks` for it.
		const auto forget = [&](Impl::ShaderEditTable &table,
								const auto &drawn,
								std::span<const core::Name> asks,
								bool ShaderModule::*another) {
			std::erase_if(table, [&](const auto &entry) {
				if (static_cast<uint32_t>(entry.first >> 32) != owner.Id()) return false;
				const auto name = core::Name::FromId(static_cast<uint32_t>(entry.first));
				const auto *module = library.Find(name, owner);
				const bool stays = drawn.contains(entry.first) || (accepted(module) && wanted(asks, name));
				return !behind || !stays || module == nullptr || module->*another;
			});
		};
		forget(State->SurfaceEdits, State->ShaderVariants, materials, &ShaderModule::Content);
		forget(State->PassEdits, State->PassPipelines, passes, &ShaderModule::Compute);
		// First pipelines that are drawn with before they were ready: only what is left of
		// them is waited for, all together.
		std::vector<std::shared_ptr<ShaderBuild>> due;
		const auto late = [&](const Impl::ShaderEditTable &table, const auto &drawn) {
			for (const auto &[key, edit] : table)
				if (static_cast<uint32_t>(key >> 32) == owner.Id() && !drawn.contains(key) &&
					!wanted(idle, core::Name::FromId(static_cast<uint32_t>(key))))
					due.emplace_back(edit, &*edit->Build);
		};
		late(State->SurfaceEdits, State->ShaderVariants);
		late(State->PassEdits, State->PassPipelines);
		const bool waits = !due.empty();
		if (waits) State->HoldAhead();
		ShaderBuild::Finish(due);
		due.clear();
		// Whether the pipelines of a name are made behind.
		const auto aside = [&](
							   const Impl::ShaderEditTable &table, uint64_t key, core::Name name, bool drawn
						   ) { return behind && (drawn || wanted(idle, name) || table.contains(key)); };
		// **Every new material and pass of the frame in one batch.** They are installed
		// below, where each would have been built, so the order and the refusals are the
		// same as one after the other. Nothing else runs on this thread meanwhile, so no
		// module or owner goes away under a build.
		std::unordered_map<uint64_t, std::pair<Impl::ShaderVariant, std::optional<ShaderBuild>>> surfaces;
		std::unordered_map<uint64_t, std::pair<Impl::PassVariant, std::optional<ShaderBuild>>> overlays;
		std::vector<ShaderBuild *> builds;
		for (const auto name : materials) {
			const auto key = Impl::ShaderVariantKey(name, owner);
			const auto *module = library.Find(name, owner);
			if (!accepted(module) || module->Content || surfaces.contains(key)) continue;
			const auto held = State->ShaderVariants.find(key);
			const auto refused = State->ShaderRefusals[0].find(key);
			if ((held != State->ShaderVariants.end() && held->second.CodeHash == module->CodeHash) ||
				(refused != State->ShaderRefusals[0].end() && refused->second == module->CodeHash)) {
				State->SurfaceEdits.erase(key);
				continue;
			}
			// A bake is drawn once, with the pipeline it finds.
			if (module->BakeSpirV.empty() &&
				aside(State->SurfaceEdits, key, name, held != State->ShaderVariants.end())) {
				State->MakeBehind(*this, State->SurfaceEdits, State->ShaderRefusals[0], name, owner, *module);
				continue;
			}
			std::span<const std::vector<uint32_t>> vertex;
			if (!module->VertexSpirV[0].empty()) vertex = module->VertexSpirV;
			auto &[variant, build] = surfaces[key];
			variant.CodeHash = module->CodeHash;
			build = State->DescribeVariant(variant, name, module->SpirV, module->GBufferSpirV, vertex, true);
			if (build) builds.push_back(&*build);
		}
		for (const auto name : passes) {
			const auto key = Impl::ShaderVariantKey(name, owner);
			const auto *module = library.Find(name, owner);
			if (!accepted(module) || !module->Pass || module->Compute || overlays.contains(key) ||
				module->Images.size() > scene::MAX_PASS_IMAGES)
				continue;
			const auto held = State->PassPipelines.find(key);
			const auto refused = State->PassRefusals.find(key);
			if ((held != State->PassPipelines.end() && held->second.CodeHash == module->CodeHash &&
				 held->second.Compute == nullptr && held->second.Images == module->Images) ||
				(refused != State->PassRefusals.end() && refused->second == module->CodeHash)) {
				State->PassEdits.erase(key);
				continue;
			}
			if (aside(State->PassEdits, key, name, held != State->PassPipelines.end())) {
				State->MakeBehind(*this, State->PassEdits, State->PassRefusals, name, owner, *module);
				continue;
			}
			auto &[variant, build] = overlays[key];
			variant.CodeHash = module->CodeHash;
			variant.Images = module->Images;
			build = State->DescribePass(variant, name, module->SpirV);
			if (build) builds.push_back(&*build);
		}
		if (!builds.empty()) State->HoldAhead();
		ShaderBuild::RunAll(builds);
		if (waits || !builds.empty()) State->HoldAhead();
		const std::array gradeDemand{postProcess};
		const std::array<std::span<const core::Name>, 3> demands{materials, lenses, gradeDemand};
		for (size_t family = 0; family < demands.size(); ++family) {
			auto &refusals = State->ShaderRefusals[family];
			std::erase_if(refusals, [&](const auto &entry) {
				return static_cast<uint32_t>(entry.first >> 32) == owner.Id() &&
					   !wanted(demands[family], core::Name::FromId(static_cast<uint32_t>(entry.first)));
			});
			for (const auto name : demands[family]) {
				const auto key = Impl::ShaderVariantKey(name, owner);
				const auto *module = family == 1 ? library.FindLens(name, owner) : library.Find(name, owner);
				if (family == 0 && State->SurfaceEdits.contains(key)) continue;
				if (!accepted(module)) {
					refusals.erase(key);
					if (family == 2) ClearPostProcessShader(owner);
					continue;
				}
				assets::ContentHash held;
				if (family == 0 && module->Content) {
					const auto found = State->ContentVariants.find(key);
					if (found != State->ContentVariants.end()) held = found->second.CodeHash;
				} else if (family == 0) {
					const auto found = State->ShaderVariants.find(key);
					if (found != State->ShaderVariants.end()) held = found->second.CodeHash;
				} else if (family == 1) {
					const auto found = State->LensPipelines.find(key);
					if (found != State->LensPipelines.end()) held = found->second.CodeHash;
				} else {
					const auto found = State->PostProcessPipelines.find(owner.Id());
					if (found != State->PostProcessPipelines.end() && found->second.Shader == name)
						held = found->second.CodeHash;
				}
				if (held == module->CodeHash) {
					refusals.erase(key);
					continue;
				}
				const auto refused = refusals.find(key);
				if (refused != refusals.end() && refused->second == module->CodeHash) continue;
				std::array<std::span<const uint32_t>, CONTENT_PROGRAM_COUNT> content{module->SpirV};
				for (size_t index = 1; index < content.size(); ++index)
					content[index] = module->ContentSpirV[index - 1];
				const auto install = [&] {
					auto &[variant, build] = surfaces.at(key);
					return build && State->InstallVariant(*this, key, variant, *build);
				};
				const bool installed = family == 0 && module->Content ? AddContentShader(name, content, owner)
									   : family == 0				  ? install()
									   : family == 1 ? AddLensShader(name, module->SpirV, owner)
													 : SetPostProcessShader(name, module->SpirV, owner);
				// A generated layer prefix also gets its UV-space draw.
				if (installed && family == 0 && !module->BakeSpirV.empty())
					(void)AddBakeShader(*this, name, module->BakeSpirV, owner);
				if (installed)
					refusals.erase(key);
				else
					refusals[key] = module->CodeHash;
			}
		}
		for (auto entry = State->PassPipelines.begin(); entry != State->PassPipelines.end();) {
			const auto name = core::Name::FromId(static_cast<uint32_t>(entry->first));
			const auto *module = library.Find(name, owner);
			if (static_cast<uint32_t>(entry->first >> 32) != owner.Id() ||
				(wanted(passes, name) && accepted(module) && module->Pass)) {
				++entry;
				continue;
			}
			(void)WaitForFrame();
			State->ReleasePass(entry->second);
			entry = State->PassPipelines.erase(entry);
			++State->ResourceEpoch;
		}
		for (const auto name : passes) {
			const auto *module = library.Find(name, owner);
			if (!accepted(module) || !module->Pass) continue;
			const auto key = Impl::ShaderVariantKey(name, owner);
			if (State->PassEdits.contains(key)) continue;
			const auto refused = State->PassRefusals.find(key);
			if (refused != State->PassRefusals.end() && refused->second == module->CodeHash) continue;
			const auto built = overlays.find(key);
			bool installed = false;
			if (built == overlays.end())
				installed = AddPassShader(name, module->SpirV, owner, module->Images, module->Compute);
			else if (auto &[variant, build] = built->second; build)
				installed = State->InstallPass(*this, key, variant, *build);
			if (built != overlays.end()) overlays.erase(built);
			if (installed)
				State->PassRefusals.erase(key);
			else
				State->PassRefusals[key] = module->CodeHash;
		}
		return State->ResourceEpoch != before;
	}

	void Renderer::Impl::MakeBehind(
		Renderer &renderer,
		ShaderEditTable &edits,
		std::unordered_map<uint64_t, assets::ContentHash> &refusals,
		core::Name name,
		core::Name owner,
		const ShaderModule &module
	) {
		const uint64_t key = ShaderVariantKey(name, owner);
		const bool pass = &edits == &PassEdits;
		std::shared_ptr<ShaderEdit> &edit = edits[key];
		if (edit != nullptr) {
			if (!edit->Build->Tried()) return;
			const std::shared_ptr<ShaderEdit> done = std::move(edit);
			// One the text has moved on from is drawn all the same: whoever drags a value makes
			// a text every frame, and would see none of them until they stop.
			if (pass ? InstallPass(renderer, key, done->Pass, *done->Build)
					 : InstallVariant(renderer, key, done->Surface, *done->Build))
				refusals.erase(key);
			else
				refusals[key] = done->Module.CodeHash;
			if (done->Module.CodeHash == module.CodeHash && done->Module.Images == module.Images) {
				edits.erase(key);
				return;
			}
		}
		edit = std::make_shared<ShaderEdit>();
		edit->Module = module;
		const ShaderModule &own = edit->Module;
		if (pass) {
			edit->Pass.CodeHash = own.CodeHash;
			edit->Pass.Images = own.Images;
			edit->Build = DescribePass(edit->Pass, name, own.SpirV);
		} else {
			edit->Surface.CodeHash = own.CodeHash;
			std::span<const std::vector<uint32_t>> vertex;
			if (!own.VertexSpirV[0].empty()) vertex = own.VertexSpirV;
			edit->Build = DescribeVariant(edit->Surface, name, own.SpirV, own.GBufferSpirV, vertex, true);
		}
		if (!edit->Build) {
			refusals[key] = own.CodeHash;
			edits.erase(key);
			return;
		}
		if (!ShaderTasks)
			ShaderTasks = std::make_unique<parallel::TaskScope>(
				"render.shader-pipelines", parallel::TaskLane::Background, core::ProfileCategory::Render
			);
		ShaderBuild::RunBehind(*ShaderTasks, {edit, &*edit->Build});
	}

	void Renderer::Impl::ReleasePass(PassVariant &variant) {
		Graphics.Release(variant.Scratch);
		Graphics.Release(variant.Composite);
		if (variant.Compute != nullptr) SDL_ReleaseGPUComputePipeline(Device, variant.Compute);
		variant = {};
	}

	namespace {
		// What an authored pass reads: the lit image, the G-buffer and its named images.
		constexpr ShaderSlots PASS_SLOTS{.Samplers = 10, .Uniforms = 1};
	}

	bool Renderer::AddPassShader(
		const core::Name &name,
		std::span<const uint32_t> spirv,
		core::Name owner,
		std::span<const core::Name> images,
		bool compute
	) {
		if (State == nullptr || State->Device == nullptr || !name.IsValid() || spirv.empty()) return false;
		const auto hash = assets::Hasher::Of(std::as_bytes(spirv));
		const auto key = Impl::ShaderVariantKey(name, owner);
		const auto held = State->PassPipelines.find(key);
		if (held != State->PassPipelines.end() && held->second.CodeHash == hash &&
			std::ranges::equal(held->second.Images, images) && (held->second.Compute != nullptr) == compute)
			return true;
		if (images.size() > scene::MAX_PASS_IMAGES) return false;
		Impl::PassVariant variant{.CodeHash = hash, .Images = {images.begin(), images.end()}};
		if (!compute) {
			auto build = State->DescribePass(variant, name, spirv);
			if (!build) return false;
			ShaderBuild::RunAll(std::array{&*build});
			return State->InstallPass(*this, key, variant, *build);
		}
		ShaderSlots slots = PASS_SLOTS;
		slots.WrittenImages = 1;
		if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Compute, slots)) {
			ENGINE_ERROR("pass '{}': {}", name.Text(), *refused);
			return false;
		}
		if (State->Binary.Form == resources::ShaderForm::Msl) {
			ENGINE_ERROR("pass '{}': compute passes need SPIR-V", name.Text());
			return false;
		}
		SDL_GPUComputePipelineCreateInfo info{};
		info.code = reinterpret_cast<const Uint8 *>(spirv.data());
		info.code_size = spirv.size() * sizeof(uint32_t);
		info.entrypoint = State->Binary.EntryPoint;
		info.format = State->Binary.Format;
		info.num_samplers = slots.Samplers;
		info.num_readwrite_storage_textures = slots.WrittenImages;
		info.num_uniform_buffers = slots.Uniforms;
		info.threadcount_x = 8;
		info.threadcount_y = 8;
		info.threadcount_z = 1;
		variant.Compute = SDL_CreateGPUComputePipeline(State->Device, &info);
		if (variant.Compute == nullptr) {
			ENGINE_ERROR("pass '{}': {}", name.Text(), SDL_GetError());
			return false;
		}
		if (held != State->PassPipelines.end()) {
			(void)WaitForFrame();
			State->ReleasePass(held->second);
		}
		State->PassPipelines[key] = std::move(variant);
		++State->ResourceEpoch;
		return true;
	}

	std::optional<ShaderBuild> Renderer::Impl::DescribePass(
		PassVariant &variant, const core::Name &name, std::span<const uint32_t> spirv
	) {
		SDL_GPUShader *overlay = LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		if (overlay == nullptr) return {};
		ShaderBuild made(Device, Binary, "pass '" + std::string(name.Text()) + "'");
		const size_t fragment = made.AddProgram({.Words = spirv, .Slots = PASS_SLOTS});
		const size_t vertex = made.AddProgram({.Shader = overlay});
		SDL_GPUColorTargetDescription target{};
		target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo pipeline{};
		pipeline.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		pipeline.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		pipeline.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		pipeline.target_info.color_target_descriptions = &target;
		pipeline.target_info.num_color_targets = 1;
		made.AddPipeline(variant.Scratch, pipeline, vertex, fragment);
		// Over lit by the returned alpha, leaving lit's own alpha.
		target.blend_state.enable_blend = true;
		target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
		target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
		target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		made.AddPipeline(variant.Composite, pipeline, vertex, fragment);
		AddTwins(made);
		return made;
	}

	bool
	Renderer::Impl::InstallPass(Renderer &renderer, uint64_t key, PassVariant &variant, ShaderBuild &build) {
		if (!build.Take(Graphics)) return false;
		if (const auto held = PassPipelines.find(key); held != PassPipelines.end()) {
			(void)renderer.WaitForFrame();
			ReleasePass(held->second);
		}
		PassPipelines[key] = std::move(variant);
		WarmInstalled();
		++ResourceEpoch;
		return true;
	}

	bool Renderer::SetPostProcessShader(
		const core::Name &name, std::span<const uint32_t> spirv, core::Name owner
	) {
		if (State == nullptr || State->Device == nullptr || spirv.empty()) {
			return false;
		}

		const auto hash = assets::Hasher::Of(std::as_bytes(spirv));
		const auto held = State->PostProcessPipelines.find(owner.Id());
		if (held != State->PostProcessPipelines.end() && held->second.Shader == name &&
			held->second.CodeHash == hash)
			return true;

		// **One sampler and no bound uniform buffer - `tonemap.frag`'s own
		// shape**, matching what `CreatePipelines` declares for it. See
		// `SetPostProcessShader`'s own header for the contract a
		// `ShaderScript` used here is written against.
		constexpr ShaderSlots SLOTS{.Samplers = 1};
		if (const auto refused = AdmitShaderSlots(spirv, ShaderStage::Fragment, SLOTS)) {
			ENGINE_ERROR("postprocess shader '{}': {}", name.Text(), *refused);
			return false;
		}

		const bool toMsl = State->Binary.Form == resources::ShaderForm::Msl;
		std::string translated;
		if (toMsl) {
			msl::Translation result = msl::Translate(spirv);
			if (result.Failed) {
				ENGINE_ERROR(
					"postprocess shader '{}' cannot be translated to MSL: {}", name.Text(), result.Error
				);
				return false;
			}
			translated = std::move(result.Source);
		}

		SDL_GPUShaderCreateInfo fragmentInfo{};
		fragmentInfo.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
								  : reinterpret_cast<const Uint8 *>(spirv.data());
		fragmentInfo.code_size = toMsl ? translated.size() : spirv.size() * sizeof(uint32_t);
		fragmentInfo.entrypoint = State->Binary.EntryPoint;
		fragmentInfo.format = State->Binary.Format;
		fragmentInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;

		fragmentInfo.num_samplers = SLOTS.Samplers;
		fragmentInfo.num_uniform_buffers = SLOTS.Uniforms;

		SDL_GPUShader *fragment = SDL_CreateGPUShader(State->Device, &fragmentInfo);
		if (fragment == nullptr) {
			ENGINE_ERROR("postprocess shader '{}': {}", name.Text(), SDL_GetError());
			return false;
		}

		// Reloaded rather than kept - SDL_GPU pipelines own what they need
		// from the shader objects that built them, `InterfacePass::
		// AddShaderVariant`'s own reason.
		SDL_GPUShader *vertex = State->LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		if (vertex == nullptr) {
			State->Graphics.ReleaseShader(fragment);
			return false;
		}

		SDL_GPUColorTargetDescription target{};
		target.format = State->ColourFormat();

		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.target_info.color_target_descriptions = &target;
		info.target_info.num_color_targets = 1;

		const TargetPipeline pipeline = State->Graphics.Create(info);

		State->Graphics.ReleaseShader(vertex);
		State->Graphics.ReleaseShader(fragment);

		if (pipeline == nullptr) {
			ENGINE_ERROR("postprocess shader '{}' pipeline: {}", name.Text(), SDL_GetError());
			return false;
		}

		// **Waited for before replacing**, `AddShader`'s own reason: the
		// frame in flight may still be reading through whatever pipeline
		// this is about to release.
		const auto previous = State->PostProcessPipelines.find(owner.Id());
		if (previous != State->PostProcessPipelines.end()) {
			(void)WaitForFrame();
			State->Graphics.Release(previous->second.Pipeline);
			previous->second = {name, hash, pipeline};
		} else {
			State->PostProcessPipelines.emplace(owner.Id(), Impl::PostProcessVariant{name, hash, pipeline});
		}
		State->WarmInstalled();
		++State->ResourceEpoch;
		return true;
	}

	void Renderer::ClearPostProcessShader(core::Name owner) {
		if (State == nullptr) return;
		const auto found = State->PostProcessPipelines.find(owner.Id());
		if (found == State->PostProcessPipelines.end()) return;
		if (State->Device != nullptr) {
			(void)WaitForFrame();
			State->Graphics.Release(found->second.Pipeline);
		}
		State->PostProcessPipelines.erase(found);
		++State->ResourceEpoch;
	}

	core::Name Renderer::PostProcessShaderName(core::Name owner) const {
		if (State == nullptr) return {};
		const auto found = State->PostProcessPipelines.find(owner.Id());
		return found == State->PostProcessPipelines.end() ? core::Name{} : found->second.Shader;
	}
}
