// Renderer output: scene captures, view and resource textures, spatial depth
// readback, and the `Render` and `RenderView` frame entry points.

#include "DisplayColour.hpp"
#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "capture/SpatialDepth.hpp"
#include "capture/ViewPreparation.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "interface/InterfaceKit.hpp"
#include "presentation/FrameBatch.hpp"
#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ResourcePreview.hpp"
#include "resources/ShaderBinary.hpp"
#include "resources/StartupCompilation.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/render/portal/PortalExchange.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Sunlight.hpp>

// `scene::ReflectCamera` and `scene::SurfacePane`: where a mirror's camera goes
// for a viewer that is not the eye, which is what makes the levels below the
// first a recursion rather than a repeat.
#include <engine/scene/Tagging.hpp>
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
#include <memory>
#include <optional>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross.hpp>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace engine::render {
	scene::Viewer View::SeenFrom() const {
		return Projection ? scene::ViewerOf(VisibilityCameraFrame(), *Projection)
						  : scene::ViewerOf(VisibilityCameraFrame(), Camera);
	}

	bool Renderer::Impl::ReadCapture(
		SDL_GPUTransferBuffer *from,
		uint32_t width,
		uint32_t height,
		SDL_GPUTextureFormat format,
		SceneCaptureResult &result
	) const {
		const bool bgra = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
						  format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
		const bool rgba = format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM ||
						  format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
		if (!bgra && !rgba) {
			ENGINE_ERROR("capture: texture format {} has no RGBA8 mapping", static_cast<int>(format));
			return false;
		}
		const void *mapped = SDL_MapGPUTransferBuffer(Device, from, false);
		if (mapped == nullptr) {
			ENGINE_ERROR("capture: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
			return false;
		}
		struct Unmap {
			SDL_GPUDevice *Device;
			SDL_GPUTransferBuffer *Transfer;
			~Unmap() {
				SDL_UnmapGPUTransferBuffer(Device, Transfer);
			}
		} unmap{Device, from};
		result.Width = width;
		result.Height = height;
		result.RowStride = static_cast<size_t>(width) * 4;
		result.Format = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB ||
								format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
							? ResourceImageFormat::RGBA8_SRGB
							: ResourceImageFormat::RGBA8_UNorm;
		result.Pixels.resize(result.RowStride * height);
		std::memcpy(result.Pixels.data(), mapped, result.Pixels.size());
		if (bgra) {
			for (size_t offset = 0; offset < result.Pixels.size(); offset += 4)
				std::swap(result.Pixels[offset], result.Pixels[offset + 2]);
		}
		result.Status = SceneCaptureStatus::Ready;
		return true;
	}

	bool
	Renderer::Impl::WriteCapture(const SceneCaptureResult &image, const std::filesystem::path &path) const {
		SDL_Surface *surface = SDL_CreateSurfaceFrom(
			static_cast<int>(image.Width),
			static_cast<int>(image.Height),
			SDL_PIXELFORMAT_RGBA32,
			const_cast<uint8_t *>(image.Pixels.data()),
			static_cast<int>(image.RowStride)
		);
		if (surface == nullptr) {
			ENGINE_ERROR("capture: SDL_CreateSurfaceFrom: {}", SDL_GetError());
			return false;
		}
		const bool wrote = SDL_SaveBMP(surface, path.string().c_str());
		if (!wrote) ENGINE_ERROR("capture: SDL_SaveBMP: {}", SDL_GetError());
		SDL_DestroySurface(surface);
		return wrote;
	}

	bool Renderer::Impl::WriteCapture(
		SDL_GPUTransferBuffer *from,
		uint32_t width,
		uint32_t height,
		SDL_GPUTextureFormat format,
		const std::filesystem::path &path
	) const {
		SceneCaptureResult image;
		return ReadCapture(from, width, height, format, image) && WriteCapture(image, path);
	}

	bool Renderer::Impl::HasSceneCaptureTransfers() const {
		return std::any_of(SceneCaptures.begin(), SceneCaptures.end(), [](const auto &capture) {
			return capture.Transfer != nullptr;
		});
	}

	void Renderer::Impl::CompleteSceneCaptures(bool succeeded) {
		for (auto &capture : SceneCaptures) {
			if (capture.Result.Token == 0 || capture.Complete) continue;
			if (succeeded && capture.Transfer != nullptr) {
				ReadCapture(
					capture.Transfer,
					capture.Result.Width,
					capture.Result.Height,
					capture.Format,
					capture.Result
				);
			}
			if (capture.Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, capture.Transfer);
			capture.Transfer = nullptr;
			capture.Complete = true;
		}
	}

	uint64_t RequestSceneCapture(Renderer &renderer, const SceneCaptureRequest &request) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "RequestSceneCapture");
		if (!State->Device || State->BatchActive || request.MaxBytes == 0 ||
			(request.ExpectedSnapshotId && request.ExpectedSnapshotId->size() > 4096))
			return 0;
		static std::atomic<uint64_t> nextToken{1};
		for (auto &capture : State->SceneCaptures) {
			if (capture.Result.Token != 0) continue;
			uint64_t token = nextToken.load(std::memory_order_relaxed);
			while (token != 0 && !nextToken.compare_exchange_weak(
									 token, token == UINT64_MAX ? 0 : token + 1, std::memory_order_relaxed
								 )) {}
			if (token == 0) return 0;
			capture.Request = request;
			capture.Result.Token = token;
			capture.Result.ViewSlot = request.ViewSlot;
			return token;
		}
		return 0;
	}

	std::optional<SceneCaptureResult> TakeSceneCapture(Renderer &renderer, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "TakeSceneCapture");
		for (auto &capture : State->SceneCaptures) {
			if (token == 0 || capture.Result.Token != token || !capture.Complete) continue;
			SceneCaptureResult result = std::move(capture.Result);
			capture = {};
			return result;
		}
		return std::nullopt;
	}

	bool CancelSceneCapture(Renderer &renderer, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "CancelSceneCapture");
		for (auto &capture : State->SceneCaptures) {
			if (token == 0 || capture.Result.Token != token || capture.Transfer != nullptr) continue;
			capture = {};
			return true;
		}
		return false;
	}

	void RequestSceneCapture(Renderer &renderer, std::filesystem::path path, size_t slot) {
		auto &State = RendererAccess::State(renderer);
		State->CapturePath = std::move(path);
		State->CaptureSlot = slot;
	}

	void RequestWindowCapture(Renderer &renderer, std::filesystem::path path) {
		auto &State = RendererAccess::State(renderer);
		State->WindowCapturePath = std::move(path);
	}

	bool CapturePending(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		return State != nullptr && (!State->CapturePath.empty() || !State->WindowCapturePath.empty());
	}

	bool Renderer::IsHeadless() const {
		return State->Headless();
	}

	VisibilitySnapshot Renderer::Visibility() const {
		return State == nullptr ? VisibilitySnapshot{} : State->VisibilityCompleted;
	}

	PassActivity Renderer::ViewPassActivity(size_t slot) const {
		if (!State || slot >= State->SceneSlots.size()) return {};
		const auto &scene = State->SceneSlots[slot];
		const auto *pipeline = State->Installed(scene.ForwardPipeline);
		if (!pipeline || pipeline->Revision != scene.ForwardRevision) return {};
		return scene.Activity;
	}

	void *Renderer::SceneTexture(size_t slot) const {
		if (slot >= State->SceneSlots.size()) {
			return nullptr;
		}
		const Impl::SceneSlot &scene = State->SceneSlots[slot];
		if (scene.PublishedFrame == Impl::SceneSlot::NO_RETAINED_FRAME) {
			return nullptr;
		}
		return scene.Retained[scene.PublishedFrame].Texture;
	}

	uint64_t Renderer::SceneTextureGeneration(size_t slot) const {
		if (slot >= State->SceneSlots.size()) return 0;
		const Impl::SceneSlot &scene = State->SceneSlots[slot];
		return scene.PublishedFrame == Impl::SceneSlot::NO_RETAINED_FRAME
				   ? 0
				   : scene.Retained[scene.PublishedFrame].Generation;
	}

	FrameResult Renderer::SceneFrameResult(size_t slot) const {
		if (slot >= State->SceneSlots.size()) {
			return {};
		}
		const Impl::SceneSlot &scene = State->SceneSlots[slot];
		if (scene.PublishedFrame == Impl::SceneSlot::NO_RETAINED_FRAME) {
			return {};
		}
		return scene.Retained[scene.PublishedFrame].Result;
	}

	SpatialDepthFrameStatus SpatialDepthStatus(Renderer &renderer, SpatialDepthFrameKey frame) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "SpatialDepthStatus");
		if (!State || !State->Device || !frame.Frame || frame.Renderer != State->SpatialRendererIdentity ||
			frame.Viewport >= State->SceneSlots.size())
			return SpatialDepthFrameStatus::Unknown;
		State->PollSceneFrames();
		auto &owner = State->SceneSlots[frame.Viewport].SpatialDepth;
		if (!owner) return SpatialDepthFrameStatus::Unknown;
		owner->Reap(State->Device);
		return owner->Status(frame);
	}

	std::optional<SpatialDepthFrameInfo> SpatialDepthInfo(Renderer &renderer, SpatialDepthFrameKey frame) {
		auto &State = RendererAccess::State(renderer);
		if (SpatialDepthStatus(renderer, frame) != SpatialDepthFrameStatus::Ready) return {};
		auto &owner = State->SceneSlots[frame.Viewport].SpatialDepth;
		return owner ? owner->Info(frame) : std::optional<SpatialDepthFrameInfo>{};
	}

	uint64_t QueueSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint32_t x, uint32_t y) {
		auto &State = RendererAccess::State(renderer);
		if (SpatialDepthStatus(renderer, frame) != SpatialDepthFrameStatus::Ready) return 0;
		auto &owner = State->SceneSlots[frame.Viewport].SpatialDepth;
		return owner ? owner->Queue(State->Device, frame, x, y) : 0;
	}

	SpatialDepthReadbackResult
	TakeSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "TakeSpatialDepth");
		if (!State || !State->Device || !frame.Frame || frame.Renderer != State->SpatialRendererIdentity ||
			frame.Viewport >= State->SceneSlots.size())
			return {};
		auto &owner = State->SceneSlots[frame.Viewport].SpatialDepth;
		return owner ? owner->Take(State->Device, frame, token) : SpatialDepthReadbackResult{};
	}

	bool CancelSpatialDepth(Renderer &renderer, SpatialDepthFrameKey frame, uint64_t token) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "CancelSpatialDepth");
		if (!State || !State->Device || !frame.Frame || frame.Renderer != State->SpatialRendererIdentity ||
			frame.Viewport >= State->SceneSlots.size())
			return false;
		auto &owner = State->SceneSlots[frame.Viewport].SpatialDepth;
		return owner && owner->Cancel(frame, token);
	}

	uint64_t Renderer::RenderGeneration() const {
		return State ? State->RenderGeneration : 0;
	}

	void *Renderer::ResourceTexture(core::Name resource, size_t slot) const {
		if (State == nullptr || !resource.IsValid()) {
			return nullptr;
		}
		const Impl::InstalledPipeline *pipeline = State->PipelineFor(State->ActiveGraph);
		if (pipeline != nullptr) {
			if (slot < State->SceneSlots.size()) {
				const auto &scene = State->SceneSlots[slot];
				if (scene.ForwardUnavailable && scene.ForwardPipeline == pipeline->Name &&
					scene.ForwardRevision == pipeline->Revision)
					return nullptr;
			}
			const auto forwarded = State->ForwardedTexture(*pipeline, resource, slot);
			if (forwarded.IsValid()) return forwarded.Texture;
			const core::Name physical = State->GraphTargetName(*pipeline, resource);
			for (const Impl::GraphTarget &target : State->GraphResources.Targets) {
				if (target.Pipeline != pipeline->Name || target.Resource != physical ||
					target.Texture == nullptr) {
					continue;
				}
				if (target.Scope != graph::NodeScope::View || target.Owner == slot) {
					return target.Texture;
				}
			}
		}
		const Impl::ResourceRole role = State->RoleFor(resource);
		if (role == Impl::ResourceRole::PreviousFrame) {
			if (slot >= State->SceneSlots.size()) {
				return nullptr;
			}
			const Impl::SceneSlot &history = State->SceneSlots[slot];
			// A graph that never reads it keeps none, and the picture is the scene's own.
			return history.HistoryReady ? history.History : SceneTexture(slot);
		}
		if (role == Impl::ResourceRole::Scene) {
			return SceneTexture(slot);
		}
		if (role == Impl::ResourceRole::Depth) {
			return slot < State->SceneSlots.size() ? State->SceneSlots[slot].Depth.Texture : nullptr;
		}
		if (role == Impl::ResourceRole::Shadow) {
			return State->ShadowTexture;
		}
		if (role == Impl::ResourceRole::LocalShadows) {
			return State->LocalShadowAtlas.Texture;
		}
		if (const Impl::SurfaceBank *bank = State->FindSurfaces(slot);
			role == Impl::ResourceRole::Surface && bank != nullptr) {
			const Impl::SurfaceSlotState &surface = bank->Surfaces[0];
			return surface.Ready ? surface.Texture : nullptr;
		}
		if (slot >= State->PbrSlots.size()) {
			return nullptr;
		}

		const Impl::NamedTexture *const image = State->PbrSlots[slot].Image(role);
		return image != nullptr ? image->Texture : nullptr;
	}

	void RefreshResourcePreview(
		Renderer &renderer, core::Name pipeline, core::Name resource, size_t slot, bool reverseSpectrum
	) {
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || !pipeline.IsValid() || !resource.IsValid()) {
			return;
		}
		const ResourcePreviewRoute route{pipeline, resource, slot};
		for (RendererAccess::Impl::ResourcePreviewTarget &preview : State->GraphResources.Previews) {
			if (preview.Route == route) {
				preview.ReverseSpectrum = reverseSpectrum;
				preview.Refresh = true;
				return;
			}
		}
		RendererAccess::Impl::ResourcePreviewTarget preview;
		preview.Route = route;
		preview.ReverseSpectrum = reverseSpectrum;
		State->GraphResources.Previews.push_back(std::move(preview));
	}

	void *Renderer::ResourcePreviewTexture(core::Name pipeline, core::Name resource, size_t slot) const {
		if (State == nullptr || !pipeline.IsValid() || !resource.IsValid()) {
			return nullptr;
		}
		const ResourcePreviewRoute route{pipeline, resource, slot};
		for (const Impl::ResourcePreviewTarget &preview : State->GraphResources.Previews) {
			if (preview.Route == route) {
				return preview.Slots.Ready ? preview.Textures[preview.Slots.Visible] : nullptr;
			}
		}
		return nullptr;
	}

	float
	ResourcePreviewAspect(const Renderer &renderer, core::Name pipeline, core::Name resource, size_t slot) {
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || !pipeline.IsValid() || !resource.IsValid()) {
			return 0.0f;
		}
		const ResourcePreviewRoute route{pipeline, resource, slot};
		for (const RendererAccess::Impl::ResourcePreviewTarget &preview : State->GraphResources.Previews) {
			if (preview.Route == route) {
				return preview.Slots.VisibleAspect();
			}
		}
		return 0.0f;
	}

	bool CaptureSceneTexture(Renderer &renderer, size_t slot, const core::Name &name) {
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr || !name.IsValid()) {
			return false;
		}
		if (slot >= State->SceneSlots.size()) {
			return false;
		}

		const RendererAccess::Impl::SceneSlot &source = State->SceneSlots[slot];
		if (source.Texture == nullptr || source.DrawnWidth == 0 || source.DrawnHeight == 0) {
			return false;
		}

		// **The drawn rectangle and not the whole target.** A scene target is
		// allocated in 64-pixel blocks with hysteresis, so most of it is border
		// the pass never wrote - `SceneTextureExtent` exists because of exactly
		// that. Copying the allocation would keep a picture with an unwritten
		// margin down two edges, and every consumer would then need the extent
		// as well as the handle, which is the coupling this call is meant to end.
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;

		// The source's format, for `EnsureSceneTarget`'s reason one level up: a
		// blit between mismatched formats is a validation error on the backends
		// that check and a corrupt image on the ones that do not.
		info.format = State->ColourFormat();

		// Sampled, and a colour target because `SDL_BlitGPUTexture` renders into
		// its destination rather than copying into it.
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = source.DrawnWidth;
		info.height = source.DrawnHeight;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;

		SDL_GPUTexture *copy = gpu::CreateTexture(State->Device, &info);
		if (copy == nullptr) {
			ENGINE_ERROR("SDL_CreateGPUTexture (scene capture): {}", SDL_GetError());
			return false;
		}

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(State->Device);
		if (command == nullptr) {
			ENGINE_ERROR("SDL_AcquireGPUCommandBuffer (scene capture): {}", SDL_GetError());
			gpu::ReleaseTexture(State->Device, copy);
			return false;
		}

		SubmissionRange timing(State->Device, command, "gpu scene snapshot");
		// **A blit rather than a copy pass, because the source region is a
		// sub-rectangle.** `SDL_CopyGPUTextureToTexture` would work only if the
		// two agreed on size, which they deliberately do not.
		SDL_GPUBlitInfo blit{};
		blit.source.texture = source.Texture;
		blit.source.w = source.DrawnWidth;
		blit.source.h = source.DrawnHeight;
		blit.destination.texture = copy;
		blit.destination.w = source.DrawnWidth;
		blit.destination.h = source.DrawnHeight;

		// Nothing is preserved, because every texel of the destination is
		// written - saying so lets a tiler skip loading it.
		blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
		blit.filter = SDL_GPU_FILTER_NEAREST;

		SDL_BlitGPUTexture(command, &blit);
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);

		// **Four bytes a texel, which is the honest figure for every format this
		// swapchain uses.** Guessing low here would let the table's ceiling be
		// walked past by whoever captures the most.
		const size_t bytes = static_cast<size_t>(source.DrawnWidth) * source.DrawnHeight * 4;

		const bool sampledSRGB = info.format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB ||
								 info.format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
		const auto capturedFormat =
			sampledSRGB ? assets::TextureFormat::RGBA8 : assets::TextureFormat::RGBA8_LINEAR;
		if (!State->Textures.Adopt(
				name, copy, source.DrawnWidth, source.DrawnHeight, bytes, {}, capturedFormat
			)) {
			// Refused, so the texture is still ours to release - `Adopt` says so.
			gpu::ReleaseTexture(State->Device, copy);
			return false;
		}

		++State->ResourceEpoch;
		return true;
	}

	bool PublishSceneTexture(
		Renderer &renderer, size_t slot, const core::Name &name, core::Name owner, bool opaque
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "PublishSceneTexture");
		if (State == nullptr || State->Device == nullptr || !name.IsValid() ||
			slot >= State->SceneSlots.size() || !State->EnsureImageGraphPublication(0))
			return false;
		const RendererAccess::Impl::SceneSlot &source = State->SceneSlots[slot];
		const uint32_t width = source.DrawnWidth;
		const uint32_t height = source.DrawnHeight;
		if (source.Texture == nullptr || width == 0 || height == 0) return false;

		uint32_t heldWidth = 0;
		uint32_t heldHeight = 0;
		SDL_GPUTexture *target = nullptr;
		if (State->Textures.SizeOf(name, heldWidth, heldHeight, owner) && heldWidth == width &&
			heldHeight == height)
			target = State->Textures.Find(name, owner);
		const bool created = target == nullptr;
		if (created) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			target = gpu::CreateTexture(State->Device, &info);
			if (target == nullptr) {
				ENGINE_ERROR("SDL_CreateGPUTexture (scene publication): {}", SDL_GetError());
				return false;
			}
		}

		// The slot holds display-encoded values. An sRGB target decodes on
		// sampling, so a source that does not is decoded before it is written.
		const SDL_GPUTextureFormat format = State->ColourFormat();
		const bool sampledSRGB = format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB ||
								 format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(State->Device);
		SubmissionRange timing(State->Device, command, "gpu scene publication");
		const bool recorded = command != nullptr && RecordImageGraphPublication(
														command,
														State->ImageGraphs.Publish[0],
														State->Textures.PixelSampler(),
														source.Texture,
														target,
														!sampledSRGB,
														{width, height, opaque},
														!created
													);
		if (!recorded) {
			ENGINE_ERROR("scene publication: {}", SDL_GetError());
			if (command != nullptr) SDL_CancelGPUCommandBuffer(command);
			if (created) gpu::ReleaseTexture(State->Device, target);
			return false;
		}
		if (created) {
			SDL_GPUTexture *retired = nullptr;
			const size_t bytes = static_cast<size_t>(width) * height * 4;
			if (!State->Textures.ReplaceAdopt(
					name, target, width, height, bytes, owner, retired, assets::TextureFormat::RGBA8
				)) {
				SDL_CancelGPUCommandBuffer(command);
				gpu::ReleaseTexture(State->Device, target);
				return false;
			}
			if (retired != nullptr) State->GraphResources.RetiredTextures.push_back(retired);
			State->Textures.WatchReads(name, owner, CameraPictureMark(name));
		} else {
			++State->CameraPictureEpoch;
			++State->CameraPictureEpochs[std::countr_zero(CameraPictureMark(name))];
		}
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);
		++State->ResourceEpoch;
		return true;
	}

	SceneExtent SceneTextureExtent(const Renderer &renderer, size_t slot) {
		const auto &State = RendererAccess::State(renderer);
		if (slot >= State->SceneSlots.size()) {
			return {};
		}

		const RendererAccess::Impl::SceneSlot &target = State->SceneSlots[slot];
		if (target.PublishedFrame == RendererAccess::Impl::SceneSlot::NO_RETAINED_FRAME) {
			return {};
		}
		const RendererAccess::Impl::SceneSlot::RetainedFrame &frame = target.Retained[target.PublishedFrame];

		// **The whole texture when nothing has been drawn yet**, which is the
		// honest answer rather than a safe one: a caller sampling a texture no
		// pass has written is showing uninitialised memory whatever the
		// coordinates say, and a fraction of it is not better than all of it.
		if (frame.Width == 0 || frame.Height == 0) {
			return {};
		}

		return SceneExtent{
			static_cast<float>(frame.DrawnWidth) / static_cast<float>(frame.Width),
			static_cast<float>(frame.DrawnHeight) / static_cast<float>(frame.Height),
			frame.DrawnWidth,
			frame.DrawnHeight,
		};
	}

	bool ReleaseSceneImages(Renderer &renderer, size_t slot) {
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return true;
		RendererAccess::RequireOwningThread(renderer, "ReleaseSceneImages");
		if (slot < State->SceneSlots.size()) {
			RendererAccess::Impl::SceneSlot &scene = State->SceneSlots[slot];
			for (const auto &frame : scene.Retained)
				if (frame.Pending) return false;
			// Retired, as the interface may have recorded a bind of them this frame.
			std::vector<SDL_GPUTexture *> &retired = State->GraphResources.RetiredTextures;
			const auto retire = [&](SDL_GPUTexture *texture) {
				if (texture != nullptr) retired.push_back(texture);
			};
			for (auto &frame : scene.Retained) {
				retire(frame.Texture);
				frame = {};
			}
			scene.PublishedFrame = RendererAccess::Impl::SceneSlot::NO_RETAINED_FRAME;
			scene.NextRetainedFrame = 0;
			scene.RetainedTargetSequence = 0;
			retire(scene.Texture);
			retire(scene.Depth.Texture);
			retire(scene.History);
			scene.Texture = scene.History = nullptr;
			scene.Depth = {};
			scene.Width = scene.Height = scene.DrawnWidth = scene.DrawnHeight = 0;
			scene.SettlingFrames = 0;
			scene.HistoryWidth = scene.HistoryHeight = 0;
			scene.HistoryReady = false;
			// These name images of the graph's, which go below.
			scene.ForwardedTextures.clear();
			scene.ForwardWorking = {};
			scene.ForwardPipeline = {};
			scene.Activity = {};
			// What the slot remembers of its rows, which its next view finds anew.
			scene.InstanceIndices = {};
			scene.InstanceSources = {};
			scene.InstanceSourceOrder = {};
			State->SceneOrderTarget = std::numeric_limits<size_t>::max();
			scene.InstanceSourcesReady = false;
			scene.InstanceCoverage = 0;
			scene.Rows = {};
			scene.Bounds = {};
			scene.SourceOrdering = {};
			scene.SkinOffsets = {};
			scene.JointWords = {};
			scene.SkinOffsetsReady = scene.JointWordsReady = false;
			if (State->PackedMetadataTarget == slot)
				State->PackedMetadataTarget = std::numeric_limits<size_t>::max();
		}
		const auto ofSlot = [slot](const auto &resource) {
			return resource.Scope == graph::NodeScope::View && resource.Owner == slot;
		};
		std::erase_if(State->GraphResources.PendingHistoryWrites, ofSlot);
		std::erase_if(State->GraphResources.Targets, [&](const auto &target) {
			if (!ofSlot(target)) return false;
			State->ForgetEnvironmentTexture(target.Texture);
			if (target.Texture != nullptr) State->GraphResources.RetiredTextures.push_back(target.Texture);
			return true;
		});
		if (slot < State->PbrSlots.size()) State->ReleasePbr(State->PbrSlots[slot]);
		return true;
	}

	SceneExtent ResourceTextureExtent(const Renderer &renderer, core::Name resource, size_t slot) {
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr) {
			return {};
		}
		const RendererAccess::Impl::InstalledPipeline *pipeline = State->PipelineFor(State->ActiveGraph);
		if (pipeline != nullptr) {
			if (slot < State->SceneSlots.size()) {
				const auto &scene = State->SceneSlots[slot];
				if (scene.ForwardUnavailable && scene.ForwardPipeline == pipeline->Name &&
					scene.ForwardRevision == pipeline->Revision)
					return {};
			}
			const auto forwarded = State->ForwardedTexture(*pipeline, resource, slot);
			if (forwarded.IsValid()) return SceneExtent{1.0f, 1.0f, forwarded.Width, forwarded.Height};
			const core::Name physical = State->GraphTargetName(*pipeline, resource);
			for (const RendererAccess::Impl::GraphTarget &target : State->GraphResources.Targets) {
				if (target.Pipeline != pipeline->Name || target.Resource != physical ||
					target.Texture == nullptr ||
					(target.Scope == graph::NodeScope::View && target.Owner != slot)) {
					continue;
				}
				return SceneExtent{1.0f, 1.0f, target.Width, target.Height};
			}
		}
		const RendererAccess::Impl::ResourceRole role = State->RoleFor(resource);
		if (role == RendererAccess::Impl::ResourceRole::PreviousFrame ||
			role == RendererAccess::Impl::ResourceRole::Shadow ||
			role == RendererAccess::Impl::ResourceRole::LocalShadows ||
			role == RendererAccess::Impl::ResourceRole::Surface) {
			return SceneExtent{1.0f, 1.0f};
		}
		if (role == RendererAccess::Impl::ResourceRole::Scene ||
			role == RendererAccess::Impl::ResourceRole::Depth) {
			return SceneTextureExtent(renderer, slot);
		}
		if (slot >= State->PbrSlots.size()) {
			return {};
		}

		const RendererAccess::Impl::PbrSlot &pbr = State->PbrSlots[slot];
		const RendererAccess::Impl::PbrDimensions &dimensions = pbr.Dimensions;
		if (dimensions.TargetWidth == 0 || dimensions.TargetHeight == 0 || dimensions.ViewWidth == 0 ||
			dimensions.ViewHeight == 0) {
			return {};
		}

		if (role == RendererAccess::Impl::ResourceRole::Albedo ||
			role == RendererAccess::Impl::ResourceRole::Normal ||
			role == RendererAccess::Impl::ResourceRole::Material ||
			role == RendererAccess::Impl::ResourceRole::Emissive) {
			return SceneExtent{
				static_cast<float>(dimensions.ViewWidth) / static_cast<float>(dimensions.TargetWidth),
				static_cast<float>(dimensions.ViewHeight) / static_cast<float>(dimensions.TargetHeight),
			};
		}
		return SceneExtent{1.0f, 1.0f};
	}

	BackendHandles Renderer::Backend() const {
		BackendHandles handles;
		if (State->Device != nullptr) {
			handles.Device = State->Device;
			handles.ColourFormat = static_cast<uint32_t>(State->ColourFormat());
		}
		return handles;
	}

	bool Renderer::OpenInterface(InterfacePass &pass, float pixelSize) {
		RequireOwningThread("OpenInterface");
		if (State->Device == nullptr) return false;
		const SDL_GPUTextureFormat format = State->ColourFormat();
		auto &kits = State->InterfaceKits;
		auto found = std::ranges::find_if(kits, [&](const Impl::LentInterface &lent) {
			return lent.Kit->Format == format && lent.PixelSize == pixelSize;
		});
		if (found == kits.end()) {
			auto kit = InterfaceKit::Create(
				State->Device, format, pixelSize, kits.empty() ? nullptr : kits.front().Kit->Fonts
			);
			if (kit == nullptr) return false;
			// Of a scale or a window format that was left behind.
			std::erase_if(kits, [](const Impl::LentInterface &lent) { return lent.Kit.use_count() == 1; });
			found = kits.insert(kits.end(), {pixelSize, std::move(kit)});
		}
		return pass.Initialise(found->Kit);
	}

	FrameResult Renderer::Render(
		std::span<const View> views,
		OverlayImage &overlay,
		FrameOverlayHook *gameInterfaceHook,
		bool present,
		FrameOverlayHook *hostOverlayHook
	) {
		ENGINE_PROFILE_CAT("Renderer::Render views", core::ProfileCategory::Render);
		RequireOwningThread("Render views");
		State->LookAhead();
		for (const Impl::LentInterface &lent : State->InterfaceKits)
			++lent.Kit->Frame;
		struct CompleteCapturesOnExit {
			Impl &State;
			~CompleteCapturesOnExit() {
				State.CompleteSceneCaptures(false);
			}
		} completeCaptures{*State};
		return FrameBatch(*this).Run(views, overlay, gameInterfaceHook, present, hostOverlayHook).Frame;
	}

	void Renderer::Impl::ThrottleHeadlessFrames() {
		ENGINE_PROFILE_CAT("wait for the device", core::ProfileCategory::Idle);
		SDL_GPUCommandBuffer *marker = SDL_AcquireGPUCommandBuffer(Device);
		if (marker == nullptr) return;
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(marker);
		if (fence == nullptr) return;
		HeadlessFrames.push_back(fence);
		const auto waitFor = [this](size_t left) {
			while (HeadlessFrames.size() > left) {
				SDL_GPUFence *oldest = HeadlessFrames.front();
				HeadlessFrames.pop_front();
				(void)gpu::WaitForFences(Device, true, &oldest, 1, "headless frames in flight");
				SDL_ReleaseGPUFence(Device, oldest);
			}
		};
		const auto from = PresentationSchedule::Clock::now();
		waitFor(AllowedFramesInFlight);
		if (!Pace.Active()) return;
		// A rest is one only when nothing is still on the device.
		if (Pace.Long(PresentationSchedule::Clock::now() - from)) waitFor(0);
		Pace.Rest(PresentationSchedule::Clock::now() - from);
	}

	void Renderer::Impl::ReleaseHeadlessFrames() {
		for (SDL_GPUFence *fence : HeadlessFrames)
			SDL_ReleaseGPUFence(Device, fence);
		HeadlessFrames.clear();
	}

	FrameResult Renderer::RenderView(
		const core::CFrame &cameraFrame,
		const scene::Camera &camera,
		std::span<const scene::DrawInstance> instances,
		OverlayImage &overlay,
		std::span<const SurfaceView> surfaces,
		FrameOverlayHook *gameInterfaceHook,
		FrameOverlayHook *hostOverlayHook,
		const SceneTarget *sceneTarget,
		size_t targetSlot,
		const View &source,
		std::span<const ParticleBatch> particles,
		std::span<const effects::RibbonVertex> ribbonVertices,
		std::span<const effects::RibbonRun> ribbonRuns,
		std::span<const SceneLight> lights,
		bool present,
		core::Name pipeline,
		uint64_t world
	) {
		ENGINE_PROFILE_CAT("Renderer::RenderView", core::ProfileCategory::Render);

		// **The single-threaded recording contract, checked rather than
		// described.** A studio draws one viewport after another; a second one
		// recording from another thread is the failure this refuses. See
		// `IsOnOwningThread` for why that is the design and not a limitation.
		RequireOwningThread("RenderView");

		FrameResult result;
		struct CloseViewRecord {
			PipelineRecorder &Recorder;
			~CloseViewRecord() {
				Recorder.EndView();
			}
		} closeViewRecord{State->Recorder};
		const Impl::InstalledPipeline *const recorded = State->PipelineFor(pipeline);
		State->Recorder.BeginView(source, recorded != nullptr ? recorded->Name : pipeline, result);

		// Named rather than positional, so two neighbouring arguments of one type
		// cannot trade places unnoticed.
		PresentationDamage damage = source.Damage;
		damage.Scene = damage.Scene || (damage.GameInterface && gameInterfaceHook != nullptr &&
										gameInterfaceHook->AffectsScene());
		ViewInput input{
			.CameraFrame = cameraFrame,
			.VisibilityCameraFrame = source.VisibilityCameraFrame(),
			.Camera = camera,
			.Viewer = source.Projection ? scene::ViewerOf(cameraFrame, *source.Projection)
										: scene::ViewerOf(cameraFrame, camera),
			.VisibilityViewer = source.SeenFrom(),
			.Instances = instances,
			.JointFrames = source.JointFrames,
			.Overlay = &overlay,
			.Surfaces = surfaces,
			.GameInterfaceHook = gameInterfaceHook,
			.HostOverlayHook = hostOverlayHook,
			.Target = sceneTarget,
			.TargetSlot = targetSlot,
			.Source = &source,
			.Particles = particles,
			.RibbonVertices = ribbonVertices,
			.RibbonRuns = ribbonRuns,
			.Lights = lights,
			.Present = present,
			.Pipeline = pipeline,
			.World = world,
			.Damage = damage,
		};
		// One view's prepared values and the recording that reads them. On the
		// heap: the per-surface tables run to hundreds of kilobytes, which would
		// crowd a 1 MB main-thread stack.
		struct RecordedView {
			PreparedView Prepared;
			ViewRecording Recording;

			RecordedView(Renderer &owner, Impl &state, FrameResult &result, const ViewInput &input)
				: Recording(owner, state, result, input, Prepared) {}
		};
		const auto view = [&] {
			ENGINE_PROFILE_CAT("make view record", core::ProfileCategory::Render);
			return std::make_unique<RecordedView>(*this, *State, result, input);
		}();
		ViewRecording &recording = view->Recording;
		struct ReleaseViewBinding {
			GpuQueueBatch &Queues;
			SDL_GPUCommandBuffer **Command;
			~ReleaseViewBinding() {
				Queues.UnbindView(Command);
			}
		} releaseViewBinding{State->GpuQueues, &recording.Live.Command};
		// The scene rows may borrow this view's input, which ends with the call.
		struct ReleaseSceneRows {
			std::span<const scene::DrawInstance> &Rows;
			~ReleaseSceneRows() {
				Rows = {};
			}
		} releaseSceneRows{State->SceneInstances};

		if (ViewPreparation(recording, view->Prepared, input).Begin() != ViewStart::Recording) {
			return result;
		}
		const ViewMutationIdentity captureIdentity{
			.WorldName = std::string(source.WorldName.Text()),
			.SnapshotId = source.SnapshotId,
			.Pipeline = pipeline,
			.PipelineRevision = recording.Prepared.Pipeline->Revision,
			.ViewSlot = targetSlot,
		};
		if (Hooks().ApplyLocalLightCapture(captureIdentity, recording)) view->Prepared.Damage.Scene = true;

		recording.Finish();
		Hooks().CompleteLocalLightCapture(captureIdentity, recording);
		return result;
	}
}
