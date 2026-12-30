// Every texture this module allocates, and when it lets one go.
//
// **The sizes are decided elsewhere and the allocation is decided here.**
// `ViewPreparation::Begin` works out how big each image has to be; these
// functions turn that into device memory, keep it while it is the right size,
// and retire it at a frame boundary rather than under a draw list that may
// still name it. `render/AGENTS.md` carries what each pass may assume of them.
// The shadow map needs both the sampler and the depth target usage: the shadow
// pass writes it and every pass that shades reads it.

#include "DisplayColour.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "pipeline/GraphBufferRoles.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <tuple>
#include <vector>

namespace engine::render {

	bool Renderer::Impl::EnsureScene(uint32_t width, uint32_t height) {
		SceneSlot &target = SlotAt(ActiveSlot);

		// **Recorded before anything decides whether to allocate.** This is the
		// rectangle the pass draws and the rectangle `SceneTextureExtent`
		// reports, and it is the panel's size whether or not the texture under
		// it changed - which is the whole point of keeping the two apart.
		target.DrawnWidth = width;
		target.DrawnHeight = height;

		if (width == 0 || height == 0) {
			// Nobody wants a picture. Retired rather than released for the
			// reason below: an interface hook may already have recorded a bind
			// of it for the frame in progress.
			if (target.Texture) {
				GraphResources.RetiredTextures.push_back(target.Texture);
				target.Texture = nullptr;
			}

			// **Released outright rather than retired.** Nothing samples a depth
			// buffer - no interface hook can have recorded a bind of it - so the
			// grace period the colour target needs does not apply, and a closed
			// panel should not go on holding a megabyte of it.
			if (target.Depth.Texture != nullptr) gpu::ParkTarget(Device, target.Depth.Texture);
			target.Depth = {};

			target.Width = 0;
			target.Height = 0;
			return false;
		}

		const uint32_t wantWidth = BlockUp(width, TargetBlock);
		const uint32_t wantHeight = BlockUp(height, TargetBlock);

		// **Kept when it is big enough, and only replaced when it is far too
		// big.** Growing is forced - a texture smaller than the rectangle would
		// clip the world - but shrinking is not, and refusing to shrink for a
		// factor of two is what stops a drag from reallocating on the way back
		// down as well as on the way up. See `SCENE_TARGET_BLOCK`.
		//
		// A smaller size that holds for `SCENE_TARGET_SETTLE_FRAMES` frames is
		// fitted too, so a target is not left oversized for good by a layout
		// that started big and settled smaller.
		if (target.Texture && wantWidth <= target.Width && wantHeight <= target.Height) {
			const bool wasteful = target.Width >= wantWidth * 2 || target.Height >= wantHeight * 2;
			bool settled = false;
			if (wantWidth == target.Width && wantHeight == target.Height) {
				target.SettlingFrames = 0;
			} else if (wantWidth == target.SettlingWidth && wantHeight == target.SettlingHeight) {
				settled = ++target.SettlingFrames >= SCENE_TARGET_SETTLE_FRAMES;
			} else {
				target.SettlingWidth = wantWidth;
				target.SettlingHeight = wantHeight;
				target.SettlingFrames = 1;
			}
			const bool fits = wantWidth == target.Width && wantHeight == target.Height;
			if (fits || (TargetBlock > 1 && !wasteful && !settled)) {
				return true;
			}
		}
		target.SettlingFrames = 0;

		if (target.Texture) {
			// **Retired rather than released.** An interface hook has already
			// recorded a bind of this texture for the frame in progress - that
			// is what "the image is last frame's texture" means - so freeing it
			// here is a use-after-free that lands inside SDL's Vulkan backend.
			// `DrainRetiredScenes` frees it at the top of the next frame.
			GraphResources.RetiredTextures.push_back(target.Texture);
			target.Texture = nullptr;
		}

		target.Width = wantWidth;
		target.Height = wantHeight;

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;

		// **The swapchain's format, and that is a requirement rather than a
		// convenience.** The opaque and transparent pipelines were built with
		// the swapchain's colour format; a target in another format is a
		// validation error at bind time on the backends that check and a
		// corrupt image on the ones that do not.
		info.format = ColourFormat();

		// Sampled as well as drawn into, because the whole point is that
		// something shows it afterwards.
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

		info.width = wantWidth;
		info.height = wantHeight;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;

		target.Texture = gpu::TakeTarget(Device, &info);
		if (!target.Texture) {
			ENGINE_ERROR("SDL_CreateGPUTexture (scene target): {}", SDL_GetError());
			target.Width = 0;
			target.Height = 0;

			// The drawn rectangle goes with it. Leaving it set would have
			// `SceneTextureExtent` divide by a texture that does not exist.
			target.DrawnWidth = 0;
			target.DrawnHeight = 0;
			return false;
		}
		return true;
	}

	bool Renderer::Impl::EnsureWindowCapture(uint32_t width, uint32_t height) {
		if (width == 0 || height == 0) {
			return false;
		}
		if (WindowCaptureTexture != nullptr && WindowCaptureWidth == width && WindowCaptureHeight == height) {
			return true;
		}

		if (WindowCaptureTexture != nullptr) {
			GraphResources.RetiredTextures.push_back(WindowCaptureTexture);
			WindowCaptureTexture = nullptr;
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = ColourFormat();
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;

		WindowCaptureTexture = gpu::TakeTarget(Device, &info);
		if (WindowCaptureTexture == nullptr) {
			ENGINE_ERROR("SDL_CreateGPUTexture (window capture): {}", SDL_GetError());
			WindowCaptureWidth = 0;
			WindowCaptureHeight = 0;
			return false;
		}

		WindowCaptureWidth = width;
		WindowCaptureHeight = height;
		return true;
	}

	bool
	Renderer::Impl::RetainSceneFrame(
		SDL_GPUCommandBuffer *command, size_t slot, const FrameResult &result, uint32_t timingSlot
	) {
		if (command == nullptr || slot >= SceneSlots.size()) {
			return false;
		}

		SceneSlot &scene = SceneSlots[slot];
		if (scene.Texture == nullptr || scene.DrawnWidth == 0 || scene.DrawnHeight == 0) {
			return false;
		}

		uint32_t selected = SceneSlot::NO_RETAINED_FRAME;
		for (uint32_t offset = 0; offset < SceneSlot::RETAINED_FRAMES; offset++) {
			const uint32_t candidate = (scene.NextRetainedFrame + offset) % SceneSlot::RETAINED_FRAMES;
			const SceneSlot::RetainedFrame &frame = scene.Retained[candidate];
			if (candidate != scene.PublishedFrame && !frame.Pending) {
				selected = candidate;
				break;
			}
		}

		// Rendering may outrun completion. The scene still renders, but the
		// interface keeps its last completed image until a retained slot is free.
		if (selected == SceneSlot::NO_RETAINED_FRAME) {
			Count(RenderCounter::SceneFrameRetentionSkipped, 1.0);
			return false;
		}

		SceneSlot::RetainedFrame &frame = scene.Retained[selected];
		if (frame.Texture == nullptr || frame.Width != scene.Width || frame.Height != scene.Height) {
			if (frame.Texture != nullptr) {
				// `PollSceneFrames` can publish this image after Studio recorded its
				// draw list and before this resize selects the retained frame again.
				// Keep that already-bound image alive through the host pass.
				GraphResources.RetiredTextures.push_back(frame.Texture);
				frame.Texture = nullptr;
			}

			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = ColourFormat();
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = scene.Width;
			info.height = scene.Height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			frame.Texture = gpu::TakeTarget(Device, &info);
			if (frame.Texture == nullptr) {
				ENGINE_ERROR("SDL_CreateGPUTexture (retained scene frame): {}", SDL_GetError());
				frame = {};
				return false;
			}
			frame.Width = scene.Width;
			frame.Height = scene.Height;
		}

		SDL_GPUBlitInfo blit{};
		blit.source.texture = scene.Texture;
		blit.source.w = scene.DrawnWidth;
		blit.source.h = scene.DrawnHeight;
		blit.destination.texture = frame.Texture;
		blit.destination.w = scene.DrawnWidth;
		blit.destination.h = scene.DrawnHeight;
		blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
		blit.filter = SDL_GPU_FILTER_NEAREST;
		TimeDeviceWork("scene-copy", command, timingSlot, [&] { SDL_BlitGPUTexture(command, &blit); });

		frame.DrawnWidth = scene.DrawnWidth;
		frame.DrawnHeight = scene.DrawnHeight;
		frame.Result = result;
		frame.Sequence = NextSceneSequence++;
		frame.Generation = RenderGeneration;
		frame.Pending = true;
		GraphResources.StagedSceneFrames.push_back({slot, selected, frame.Sequence});
		scene.NextRetainedFrame = (selected + 1) % SceneSlot::RETAINED_FRAMES;
		scene.RetainedTargetSequence = frame.Sequence;
		return true;
	}

	void Renderer::Impl::QuarantineSpatialDepths() {
		for (const StagedSpatialDepth &staged : GraphResources.StagedSpatialDepths) {
			if (staged.Slot >= SceneSlots.size()) continue;
			auto &owner = SceneSlots[staged.Slot].SpatialDepth;
			if (owner) (void)owner->Abandon(staged.Key);
		}
		GraphResources.StagedSpatialDepths.clear();
	}

	void Renderer::Impl::DropStagedSceneFrames() {
		FinishPortalImports(nullptr, false);
		RibbonsHeld.Forget();
		RibbonIndicesSent = false;
		for (ResourceImageSlot &slot : GraphResources.Images) {
			if (slot.Phase == ResourceImagePhase::Recorded) {
				ReleaseResidentImage(slot);
				slot.Image.Status = ResourceImageStatus::Failed;
				slot.Image.Width = slot.Image.Height = slot.Image.RowStride = 0;
				slot.Phase = slot.Cancelled ? ResourceImagePhase::Free : ResourceImagePhase::Ready;
			}
		}
		for (const StagedSceneFrame &staged : GraphResources.StagedSceneFrames) {
			if (staged.Slot >= SceneSlots.size() || staged.Frame >= SceneSlot::RETAINED_FRAMES) {
				continue;
			}
			SceneSlot &scene = SceneSlots[staged.Slot];
			SceneSlot::RetainedFrame &frame = scene.Retained[staged.Frame];
			if (frame.Sequence == staged.Sequence) {
				frame.Pending = false;
			}
			if (scene.RetainedTargetSequence == staged.Sequence) scene.RetainedTargetSequence = 0;
		}
		GraphResources.StagedSceneFrames.clear();
		// Failed command retirement may be uncertain. Keep depth reservations
		// charged and untouched until the device is idle at shutdown.
		QuarantineSpatialDepths();
	}

	bool Renderer::Impl::SubmitSceneCommand(SDL_GPUCommandBuffer *command) {
		PendingSceneSubmission submission;
		{
			ENGINE_PROFILE_CAT("submit.scene gather staged images", core::ProfileCategory::Render);
			for (uint32_t index = 0; index < GraphResources.Images.size(); index++) {
				if (GraphResources.Images[index].Phase == ResourceImagePhase::Recorded) {
					submission.Images[submission.ImageCount++] = index;
				}
			}
		}
		if (GraphResources.StagedSceneFrames.empty() && GraphResources.StagedSpatialDepths.empty() &&
			submission.ImageCount == 0) {
			bool submitted = false;
			{
				ENGINE_PROFILE_CAT("submit.scene SDL handoff", core::ProfileCategory::Render);
				submitted = SDL_SubmitGPUCommandBuffer(command);
				if (!submitted) NoteRefusal(SDL_GetError());
			}
			{
				ENGINE_PROFILE_CAT("submit.scene publish state", core::ProfileCategory::Render);
				FinishPortalImports(command, submitted);
			}
			return submitted;
		}

		SDL_GPUFence *fence = nullptr;
		{
			ENGINE_PROFILE_CAT("submit.scene SDL handoff", core::ProfileCategory::Render);
			fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		}
		if (fence == nullptr) {
			ENGINE_PROFILE_CAT("submit.scene publish state", core::ProfileCategory::Render);
			NoteRefusal(SDL_GetError());
			DropStagedSceneFrames();
			return false;
		}

		{
			ENGINE_PROFILE_CAT("submit.scene publish state", core::ProfileCategory::Render);
			FinishPortalImports(command, true);
			submission.Fence = fence;
			submission.Frames = std::move(GraphResources.StagedSceneFrames);
			submission.SpatialDepths = std::move(GraphResources.StagedSpatialDepths);
			for (uint32_t index = 0; index < submission.ImageCount; index++) {
				GraphResources.Images[submission.Images[index]].Phase = ResourceImagePhase::Submitted;
			}
			GraphResources.PendingSceneSubmissions.push_back(std::move(submission));
			GraphResources.StagedSceneFrames.clear();
			GraphResources.StagedSpatialDepths.clear();
		}
		return true;
	}

	void Renderer::Impl::PollSceneFrames() {
		for (size_t index = 0; index < GraphResources.PendingSceneSubmissions.size();) {
			PendingSceneSubmission &submission = GraphResources.PendingSceneSubmissions[index];
			if (submission.Fence == nullptr || !SDL_QueryGPUFence(Device, submission.Fence)) {
				index++;
				continue;
			}

			// Querying only reports the Vulkan fence. SDL retires the submitted
			// command buffer, its descriptor cache, and its uniform buffers from
			// WaitForGPUFences. Releasing the queried fence first lets SDL recycle
			// and reset it while the old command buffer still names it, so that
			// command buffer can never become clean and device memory grows every
			// frame. The query above makes this wait nonblocking.
			SDL_GPUFence *completed = submission.Fence;
			if (!SDL_WaitForGPUFences(Device, true, &completed, 1)) {
				ENGINE_ERROR("SDL_WaitForGPUFences (completed scene frame): {}", SDL_GetError());
				index++;
				continue;
			}

			for (const StagedSceneFrame &staged : submission.Frames) {
				if (staged.Slot >= SceneSlots.size() || staged.Frame >= SceneSlot::RETAINED_FRAMES) {
					continue;
				}
				SceneSlot &scene = SceneSlots[staged.Slot];
				SceneSlot::RetainedFrame &frame = scene.Retained[staged.Frame];
				if (frame.Sequence != staged.Sequence) {
					continue;
				}
				frame.Pending = false;
				if (scene.PublishedFrame == SceneSlot::NO_RETAINED_FRAME ||
					frame.Sequence > scene.Retained[scene.PublishedFrame].Sequence) {
					scene.PublishedFrame = staged.Frame;
				}
			}

			bool depthPending = false;
			for (StagedSpatialDepth &staged : submission.SpatialDepths) {
				if (!staged.Key.Frame) continue;
				if (staged.Slot >= SceneSlots.size() || !SceneSlots[staged.Slot].SpatialDepth) {
					staged.Key = {};
					continue;
				}
				auto &owner = SceneSlots[staged.Slot].SpatialDepth;
				if (owner->Status(staged.Key) == SpatialDepthFrameStatus::Unknown) {
					staged.Key = {};
					continue;
				}
				const bool retired =
					staged.Publishable ? owner->Publish(staged.Key) : owner->Abort(Device, staged.Key);
				if (retired)
					staged.Key = {};
				else
					depthPending = true;
			}
			if (depthPending) {
				++index;
				continue;
			}
			SDL_ReleaseGPUFence(Device, submission.Fence);
			for (uint32_t image = 0; image < submission.ImageCount; image++) {
				CollectResourceImage(submission.Images[image]);
			}
			submission = std::move(GraphResources.PendingSceneSubmissions.back());
			GraphResources.PendingSceneSubmissions.pop_back();
		}
	}

	bool Renderer::Impl::EnsureHistory(size_t slot, uint32_t width, uint32_t height) {
		SceneSlot &history = SlotAt(slot);
		if (history.History != nullptr && history.HistoryWidth == width && history.HistoryHeight == height) {
			return true;
		}

		if (history.History != nullptr) {
			// The texture may still be sampled by work submitted for the previous
			// frame. Retiring it follows the same frame-boundary ownership rule as
			// a resized viewport target.
			GraphResources.RetiredTextures.push_back(history.History);
			history.History = nullptr;
		}
		history.HistoryWidth = 0;
		history.HistoryHeight = 0;
		history.HistoryReady = false;
		if (width == 0 || height == 0) {
			return false;
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = ColourFormat();
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		history.History = gpu::TakeTarget(Device, &info);
		if (history.History == nullptr) {
			ENGINE_ERROR("SDL_CreateGPUTexture (frame history): {}", SDL_GetError());
			return false;
		}
		history.HistoryWidth = width;
		history.HistoryHeight = height;
		return true;
	}

	bool Renderer::Impl::EnsureDepth(
		NamedTexture &image, uint32_t width, uint32_t height, SDL_GPUTextureFormat format
	) {
		if (image.Texture != nullptr && image.Width == width && image.Height == height &&
			image.Format == format)
			return true;
		if (image.Texture != nullptr) gpu::ParkTarget(Device, image.Texture);
		image = {};

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = format;
		// Deferred depth-linearisation samples the same depth the geometry pass
		// writes. Both usages were probed for the format when the device opened.
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;

		SDL_GPUTexture *texture = gpu::TakeTarget(Device, &info);
		if (texture == nullptr) {
			ENGINE_ERROR("depth texture {}x{}: {}", width, height, SDL_GetError());
			return false;
		}
		image = {texture, width, height, format};
		return true;
	}

	void Renderer::Impl::ReleasePbr(PbrSlot &slot) {
		for (NamedTexture *image : slot.Images())
			if (image->Texture != nullptr) gpu::ParkTarget(Device, image->Texture);
		for (SDL_GPUTexture *texture :
			 {slot.PassColour,
			  slot.PassScratch[0],
			  slot.PassScratch[1],
			  slot.RefractionGuard,
			  slot.RefractionGuardDepth,
			  slot.FogMedium.Texture,
			  slot.BloomImages[0].Texture,
			  slot.BloomImages[1].Texture})
			if (texture != nullptr) gpu::ParkTarget(Device, texture);
		for (const NamedTexture &image : slot.HazeImages)
			if (image.Texture != nullptr) gpu::ParkTarget(Device, image.Texture);
		for (const NamedTexture &image : slot.AuthorDepths)
			if (image.Texture != nullptr) gpu::ParkTarget(Device, image.Texture);
		for (auto &[name, image] : slot.PassImages)
			if (image.Texture != nullptr) gpu::ParkTarget(Device, image.Texture);
		// A resized or released target must not lend its old producer frame to
		// the next allocation.
		slot.OcclusionProvenance = {};
		slot = {};
	}

	bool Renderer::Impl::EnsureRefractionGuard(PbrSlot &slot, uint32_t width, uint32_t height) {
		if (slot.RefractionGuard != nullptr && slot.RefractionGuardWidth == width &&
			slot.RefractionGuardHeight == height)
			return true;
		if (slot.RefractionGuard != nullptr) gpu::ParkTarget(Device, slot.RefractionGuard);
		if (slot.RefractionGuardDepth != nullptr) gpu::ParkTarget(Device, slot.RefractionGuardDepth);
		slot.RefractionGuard = nullptr;
		slot.RefractionGuardDepth = nullptr;
		slot.RefractionGuardWidth = slot.RefractionGuardHeight = 0;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		slot.RefractionGuard = gpu::TakeTarget(Device, &info);
		info.format = DepthFormat;
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
		slot.RefractionGuardDepth = gpu::TakeTarget(Device, &info);
		if (slot.RefractionGuard == nullptr || slot.RefractionGuardDepth == nullptr) {
			if (slot.RefractionGuard != nullptr) gpu::ParkTarget(Device, slot.RefractionGuard);
			if (slot.RefractionGuardDepth != nullptr) gpu::ParkTarget(Device, slot.RefractionGuardDepth);
			slot.RefractionGuard = nullptr;
			slot.RefractionGuardDepth = nullptr;
			return false;
		}
		slot.RefractionGuardWidth = width;
		slot.RefractionGuardHeight = height;
		return true;
	}

	bool Renderer::Impl::EnsureNodeImage(
		NamedTexture &image,
		uint32_t width,
		uint32_t height,
		SDL_GPUTextureFormat format,
		SDL_GPUTextureUsageFlags also
	) {
		if (image.IsValid() && image.Width == width && image.Height == height) return true;
		if (image.Texture != nullptr) gpu::ParkTarget(Device, image.Texture);
		image = {};
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER | also;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		SDL_GPUTexture *texture = gpu::TakeTarget(Device, &info);
		if (texture == nullptr) return false;
		image = {texture, width, height, info.format};
		return true;
	}

	SDL_GPUTexture *Renderer::Impl::EnsureInterfaceImage(uint32_t width, uint32_t height) {
		if (InterfaceImage.IsValid() && InterfaceImage.Width == width && InterfaceImage.Height == height)
			return InterfaceImage.Texture;
		if (InterfaceImage.Texture != nullptr) gpu::ParkTarget(Device, InterfaceImage.Texture);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = ColourFormat();
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		InterfaceImage = {gpu::TakeTarget(Device, &info), width, height, info.format};
		if (InterfaceImage.Texture == nullptr)
			ENGINE_ERROR("interface image {}x{}: {}", width, height, SDL_GetError());
		return InterfaceImage.Texture;
	}

	uint64_t Renderer::Impl::GraphImageBytes() const {
		uint64_t total = 0;
		for (const GraphTarget &target : GraphResources.Targets)
			total += NamedTexture{target.Texture, target.Width, target.Height, target.Format}.Bytes();
		for (const PbrSlot &slot : PbrSlots)
			for (const NamedTexture *image :
				 {&slot.LinearDepth, &slot.Occlusion, &slot.HalfOcclusion, &slot.Lit, &slot.SkyLit})
				total += image->Bytes();
		return total;
	}

	bool Renderer::Impl::AdmitsGraphImage(
		core::Name name, SDL_GPUTextureFormat format, uint32_t width, uint32_t height, uint64_t held
	) {
		constexpr uint32_t LONGEST = graph::RenderGraph::MAXIMUM_IMAGE_EXTENT;
		const uint64_t bytes =
			static_cast<uint64_t>(width) * height * SDL_GPUTextureFormatTexelBlockSize(format);
		if (std::max(width, height) <= LONGEST && bytes <= MAX_GRAPH_IMAGE_BYTES &&
			held + bytes <= MAX_GRAPH_IMAGE_TOTAL_BYTES)
			return true;
		ENGINE_WARN_EVERY(
			5.0,
			"graph image '{}' of {}x{} is refused: a side is at most {}, one image {} MiB and all of them "
			"{} MiB, {} of which are in use",
			name.Text(),
			width,
			height,
			LONGEST,
			MAX_GRAPH_IMAGE_BYTES >> 20,
			MAX_GRAPH_IMAGE_TOTAL_BYTES >> 20,
			held >> 20
		);
		return false;
	}

	bool Renderer::Impl::EnsurePbr(size_t index, const PbrDimensions &dimensions) {
		PbrSlot &slot = PbrAt(index);
		if (slot.Albedo.IsValid() && slot.Dimensions == dimensions) {
			return true;
		}
		if (dimensions.TargetWidth == 0 || dimensions.TargetHeight == 0 || dimensions.ViewWidth == 0 ||
			dimensions.ViewHeight == 0 || dimensions.LinearWidth == 0 || dimensions.LinearHeight == 0 ||
			dimensions.OcclusionWidth == 0 || dimensions.OcclusionHeight == 0 || dimensions.LitWidth == 0 ||
			dimensions.LitHeight == 0 || !EnsureSurfaceSampler()) {
			return false;
		}

		PbrSlot made;
		made.Dimensions = dimensions;
		bool complete = true;
		// Images that keep their size and format go over to the new set. Most do
		// when a view changes by less than a block.
		const auto make = [&](NamedTexture PbrSlot::*const member,
							  SDL_GPUTextureFormat format,
							  uint32_t width,
							  uint32_t height,
							  SDL_GPUTextureUsageFlags usage =
								  SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER) {
			NamedTexture &image = made.*member;
			if (const NamedTexture &old = slot.*member;
				old.IsValid() && old.Width == width && old.Height == height && old.Format == format) {
				image = old;
				return;
			}
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = usage;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			image = {gpu::TakeTarget(Device, &info), width, height, format};
			complete = complete && image.Texture != nullptr;
		};
		// Leaves what both sets hold to the other one.
		const auto release = [&](PbrSlot &gone, PbrSlot &stays) {
			const auto old = gone.Images(), kept = stays.Images();
			for (size_t image = 0; image < old.size(); ++image)
				if (old[image]->Texture == kept[image]->Texture) *old[image] = {};
			ReleasePbr(gone);
		};

		const ViewImageFormats &formats = dimensions.Formats;
		const uint32_t targetWidth = dimensions.TargetWidth, targetHeight = dimensions.TargetHeight;
		const uint32_t viewWidth = dimensions.ViewWidth, viewHeight = dimensions.ViewHeight;
		const uint32_t occlusionWidth = dimensions.OcclusionWidth;
		const uint32_t occlusionHeight = dimensions.OcclusionHeight;
		// A graph decides the size of these three. The others follow the view.
		uint64_t held = GraphImageBytes();
		for (const auto &[name, format, width, height] :
			 {std::tuple{
				  "linear-depth", formats.LinearDepth, dimensions.LinearWidth, dimensions.LinearHeight
			  },
			  std::tuple{"ssao", formats.Occlusion, occlusionWidth, occlusionHeight},
			  std::tuple{"lit", formats.Lit, dimensions.LitWidth, dimensions.LitHeight}}) {
			if (!AdmitsGraphImage(core::Name(name), format, width, height, held))
				return slot.Albedo.IsValid();
			held += static_cast<uint64_t>(width) * height * SDL_GPUTextureFormatTexelBlockSize(format);
		}
		make(&PbrSlot::Albedo, formats.Albedo, targetWidth, targetHeight);
		make(&PbrSlot::Normal, formats.Normal, targetWidth, targetHeight);
		make(&PbrSlot::Material, formats.Material, targetWidth, targetHeight);
		make(&PbrSlot::Emissive, formats.Emissive, targetWidth, targetHeight);
		make(&PbrSlot::MeshUv, formats.MeshUv, targetWidth, targetHeight);
		make(&PbrSlot::ObjectIds, formats.ObjectIds, targetWidth, targetHeight);
		make(&PbrSlot::SemanticIds, formats.SemanticIds, targetWidth, targetHeight);
		make(&PbrSlot::PartIds, formats.PartIds, targetWidth, targetHeight);
		make(&PbrSlot::LinearDepth, formats.LinearDepth, dimensions.LinearWidth, dimensions.LinearHeight);
		if (dimensions.FirstSurfaceValidity)
			make(&PbrSlot::FirstSurfaceValidity, formats.FirstSurfaceValidity, viewWidth, viewHeight);
		if (dimensions.CameraMotion)
			make(&PbrSlot::CameraMotionVectors, formats.CameraMotion, viewWidth, viewHeight);
		if (dimensions.SecondSurface) {
			make(
				&PbrSlot::SecondSurfaceZ,
				DepthFormat,
				viewWidth,
				viewHeight,
				SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET
			);
			make(&PbrSlot::SecondSurfaceDepth, formats.SecondSurfaceDepth, viewWidth, viewHeight);
			make(&PbrSlot::SecondSurfaceValidity, formats.SecondSurfaceValidity, viewWidth, viewHeight);
		}
		make(&PbrSlot::Occlusion, formats.Occlusion, occlusionWidth, occlusionHeight);
		if (dimensions.HalfOcclusion)
			make(
				&PbrSlot::HalfOcclusion,
				formats.OcclusionTrace,
				(occlusionWidth + 1) / 2,
				(occlusionHeight + 1) / 2
			);
		make(&PbrSlot::Lit, formats.Lit, dimensions.LitWidth, dimensions.LitHeight);
		make(&PbrSlot::SkyLit, formats.SkyLit, dimensions.LitWidth, dimensions.LitHeight);

		if (!complete) {
			ENGINE_ERROR("render graph targets for {}x{} view: {}", viewWidth, viewHeight, SDL_GetError());
			release(made, slot);
			return slot.Albedo.IsValid();
		}

		release(slot, made);
		slot = made;
		return true;
	}

	graph::NodeScope
	Renderer::Impl::ResourceScope(const InstalledPipeline &pipeline, graph::ResourceId resource) const {
		if (resource.IsValid() && resource.Value <= pipeline.ResourceScopes.size())
			return pipeline.ResourceScopes[resource.Value - 1];
		return WriterScope(pipeline.Graph, resource);
	}

	Renderer::Impl::NamedTexture Renderer::Impl::FindGraphTarget(
		const InstalledPipeline &pipeline, core::Name resource, graph::NodeScope scope, uint64_t owner
	) const {
		resource = GraphTargetName(pipeline, resource);
		for (const GraphTarget &target : GraphResources.Targets) {
			if (target.Pipeline == pipeline.Name && target.Resource == resource && target.Scope == scope &&
				target.Owner == owner) {
				return NamedTexture{target.Texture, target.Width, target.Height, target.Format};
			}
		}
		return {};
	}

	Renderer::Impl::NamedTexture Renderer::Impl::FindGraphHistoryForRead(
		const InstalledPipeline &pipeline,
		core::Name resource,
		graph::NodeScope scope,
		uint64_t owner,
		uint64_t signature
	) const {
		resource = GraphTargetName(pipeline, resource);
		for (const GraphTarget &target : GraphResources.Targets) {
			if (target.Pipeline == pipeline.Name && target.Resource == resource && target.Scope == scope &&
				target.Owner == owner && target.HistoryReady && target.HistorySignature == signature) {
				return NamedTexture{target.Texture, target.Width, target.Height, target.Format};
			}
		}
		return {};
	}

	Renderer::Impl::NamedTexture Renderer::Impl::FindCurrentGraphHistoryWrite(
		const InstalledPipeline &pipeline,
		SDL_GPUCommandBuffer *readCommand,
		core::Name resource,
		graph::NodeScope scope,
		uint64_t owner
	) const {
		for (auto write = GraphResources.PendingHistoryWrites.rbegin();
			 write != GraphResources.PendingHistoryWrites.rend();
			 ++write) {
			if (write->Pipeline == &pipeline && write->Resource == resource && write->Scope == scope &&
				write->Owner == owner &&
				GraphHistoryCurrentProducer(
					!write->Submitted, write->Command == GpuCommandIdentity(readCommand), write->Submitted
				)) {
				return FindGraphTarget(pipeline, resource, scope, owner);
			}
		}
		return {};
	}

	void Renderer::Impl::CommitGraphHistoryWrite(
		const InstalledPipeline &pipeline,
		core::Name resource,
		graph::NodeScope scope,
		uint64_t owner,
		uint64_t signature
	) {
		resource = GraphTargetName(pipeline, resource);
		for (GraphTarget &target : GraphResources.Targets) {
			if (target.Pipeline == pipeline.Name && target.Resource == resource && target.Scope == scope &&
				target.Owner == owner) {
				target.HistorySignature = signature;
				target.HistoryReady = true;
				return;
			}
		}
	}

	void Renderer::Impl::StageGraphHistoryWrite(
		const InstalledPipeline &pipeline,
		SDL_GPUCommandBuffer *command,
		core::Name resource,
		graph::NodeScope scope,
		uint64_t owner,
		uint64_t signature
	) {
		for (PendingGraphHistoryWrite &write : GraphResources.PendingHistoryWrites) {
			if (write.Pipeline == &pipeline && write.Command == GpuCommandIdentity(command) &&
				write.Resource == resource && write.Scope == scope && write.Owner == owner) {
				write.Signature = signature;
				write.Submitted = false;
				return;
			}
		}
		GraphResources.PendingHistoryWrites.push_back(
			{&pipeline, GpuCommandIdentity(command), resource, scope, owner, signature, false}
		);
	}

	void Renderer::Impl::CommitPendingGraphHistoryWrites(SDL_GPUCommandBuffer *command) {
		if (Temporal) Temporal->Submitted(GpuCommandIdentity(command), true);
		if (Impostors) Impostors->Submitted(GpuCommandIdentity(command), true);
		for (auto &slot : SceneSlots) {
			auto &working = slot.ForwardWorking;
			if (working.Command != GpuCommandIdentity(command) || command == nullptr) continue;
			slot.ForwardPipeline = working.Pipeline;
			slot.ForwardRevision = working.Revision;
			slot.ForwardWorld = working.World;
			slot.ForwardUnavailable = !working.Ready;
			if (working.Ready) {
				slot.ForwardedTextures.swap(working.Textures);
				slot.Activity = working.Activity;
				slot.ContentSignature = working.ContentSignature;
			} else {
				slot.ForwardedTextures.clear();
				slot.Activity = {};
				slot.ContentSignature = 0;
			}
			working.Command = nullptr;
		}
		for (PendingGraphHistoryWrite &write : GraphResources.PendingHistoryWrites) {
			if (write.Command != GpuCommandIdentity(command) || write.Submitted) continue;
			if (write.Pipeline != nullptr) {
				CommitGraphHistoryWrite(
					*write.Pipeline, write.Resource, write.Scope, write.Owner, write.Signature
				);
			}
			write.Submitted = true;
		}
		CommitEnvironmentWrites(command);
	}

	void Renderer::Impl::DiscardPendingGraphHistoryWrites(SDL_GPUCommandBuffer *command) {
		if (Temporal) Temporal->Submitted(command != nullptr ? GpuCommandIdentity(command) : nullptr, false);
		if (Impostors)
			Impostors->Submitted(command != nullptr ? GpuCommandIdentity(command) : nullptr, false);
		// A failed batch can still submit a partial image. Its intermediate targets
		// cannot promise old pixels, so invalidate bindings and retry the scene.
		for (auto &slot : SceneSlots) {
			auto &working = slot.ForwardWorking;
			if (working.Command == nullptr ||
				(command != nullptr && working.Command != GpuCommandIdentity(command)))
				continue;
			slot.ForwardPipeline = working.Pipeline;
			slot.ForwardRevision = working.Revision;
			slot.ForwardWorld = working.World;
			slot.ForwardUnavailable = true;
			slot.ForwardedTextures.clear();
			slot.Activity = {};
			slot.ContentSignature = 0;
			working.Command = nullptr;
		}
		if (command == nullptr) {
			GraphResources.PendingHistoryWrites.clear();
		} else {
			auto firstRetained = std::remove_if(
				GraphResources.PendingHistoryWrites.begin(),
				GraphResources.PendingHistoryWrites.end(),
				[command](const PendingGraphHistoryWrite &write) {
					return write.Command == GpuCommandIdentity(command);
				}
			);
			GraphResources.PendingHistoryWrites.erase(
				firstRetained, GraphResources.PendingHistoryWrites.end()
			);
		}
		DiscardEnvironmentWrites(command);
	}

	void Renderer::Impl::ClearSubmittedGraphHistoryWrites() {
		std::erase_if(GraphResources.PendingHistoryWrites, [](const PendingGraphHistoryWrite &write) {
			return write.Submitted;
		});
	}

	core::Name Renderer::Impl::GraphTargetName(const InstalledPipeline &pipeline, core::Name resource) const {
		if (pipeline.TargetNamesByName.empty())
			return AllocationName(pipeline.Graph, pipeline.Aliases, resource);
		const auto found = std::lower_bound(
			pipeline.TargetNamesByName.begin(),
			pipeline.TargetNamesByName.end(),
			resource.Id(),
			[](const auto &entry, uint32_t id) { return entry.first < id; }
		);
		return found != pipeline.TargetNamesByName.end() && found->first == resource.Id() ? found->second
																						  : resource;
	}

	bool Renderer::Impl::RetainFrameTargetExtent(
		GraphTarget &current, SDL_GPUTextureFormat format, uint32_t width, uint32_t height
	) {
		// Enough for a few panels of different shapes. A window being dragged
		// asks for a new extent every frame, and those must not accumulate.
		constexpr size_t MAXIMUM_RETAINED_EXTENTS = 4;

		const size_t currentIndex = static_cast<size_t>(&current - GraphResources.Targets.data());
		const auto sameKey = [&](const GraphTarget &other) {
			return other.Pipeline == GraphResources.Targets[currentIndex].Pipeline &&
				   other.Resource == GraphResources.Targets[currentIndex].Resource &&
				   other.Scope == GraphResources.Targets[currentIndex].Scope &&
				   other.Owner == GraphResources.Targets[currentIndex].Owner;
		};

		size_t retained = 0;
		size_t oldest = currentIndex;
		for (size_t index = currentIndex + 1; index < GraphResources.Targets.size(); index++) {
			GraphTarget &other = GraphResources.Targets[index];
			if (!sameKey(other)) {
				continue;
			}
			if (other.Texture != nullptr && other.Format == format && other.Width == width &&
				other.Height == height) {
				std::swap(GraphResources.Targets[currentIndex], other);
				return true;
			}
			retained++;
			// Rows behind the front are in the order they were set aside, so
			// the first one found has waited longest.
			if (oldest == currentIndex) {
				oldest = index;
			}
		}

		if (retained + 1 >= MAXIMUM_RETAINED_EXTENTS && oldest != currentIndex) {
			GraphTarget &evicted = GraphResources.Targets[oldest];
			if (evicted.Texture != nullptr) {
				ForgetEnvironmentTexture(evicted.Texture);
				gpu::ParkTarget(Device, evicted.Texture);
			}
			GraphResources.Targets.erase(GraphResources.Targets.begin() + static_cast<ptrdiff_t>(oldest));
		}

		// Set the extent in use aside and leave the front row empty for the
		// caller to fill. Appended, so the reference the caller holds is only
		// invalid if the vector grew, and it is rebound by index there.
		GraphTarget aside = GraphResources.Targets[currentIndex];
		GraphTarget &front = GraphResources.Targets[currentIndex];
		front.Texture = nullptr;
		front.HistorySignature = 0;
		front.HistoryReady = false;
		GraphResources.Targets.push_back(aside);
		return false;
	}

	void Renderer::Impl::ShowGraphTarget(
		const InstalledPipeline &pipeline,
		core::Name resource,
		graph::NodeScope scope,
		uint64_t owner,
		SDL_GPUTexture *texture
	) {
		resource = GraphTargetName(pipeline, resource);
		auto &targets = GraphResources.Targets;
		const auto keyed = [&](const GraphTarget &target) {
			return target.Pipeline == pipeline.Name && target.Resource == resource && target.Scope == scope &&
				   target.Owner == owner;
		};
		const auto front = std::ranges::find_if(targets, keyed);
		if (front == targets.end() || front->Texture == texture) return;
		const auto wanted = std::find_if(front, targets.end(), [&](const GraphTarget &target) {
			return keyed(target) && target.Texture == texture;
		});
		if (wanted != targets.end()) {
			std::swap(*front, *wanted);
			return;
		}
		const GraphTarget aside = *front;
		front->Texture = nullptr;
		front->HistorySignature = 0;
		front->HistoryReady = false;
		targets.push_back(aside);
	}

	void Renderer::Impl::ReleaseGraphTarget(SDL_GPUTexture *texture) {
		auto &targets = GraphResources.Targets;
		const auto found = std::ranges::find(targets, texture, &GraphTarget::Texture);
		if (texture == nullptr || found == targets.end()) return;
		ForgetEnvironmentTexture(texture);
		gpu::ParkTarget(Device, texture);
		targets.erase(found);
	}

	Renderer::Impl::NamedTexture Renderer::Impl::EnsureGraphTarget(
		const InstalledPipeline &pipeline,
		graph::ResourceId resource,
		uint64_t owner,
		uint32_t viewWidth,
		uint32_t viewHeight,
		bool authoredExtent
	) {
		const graph::ResourceDesc *desc = pipeline.Graph.FindResourceDesc(resource);
		if (desc == nullptr || desc->Kind == graph::ResourceKind::Texture ||
			desc->Kind == graph::ResourceKind::Buffer || desc->Kind == graph::ResourceKind::Camera ||
			desc->Kind == graph::ResourceKind::Entities) {
			return {};
		}

		const ImageUse &use = pipeline.Images[resource.Value - 1];
		if (desc->External && desc->Lifetime == graph::ResourceLifetime::External && !use.Presented) {
			return {};
		}
		const SDL_GPUTextureFormat format = StoredFormat(pipeline, resource);
		if (format == SDL_GPU_TEXTUREFORMAT_INVALID) {
			ENGINE_WARN("graph resource '{}' uses a format the renderer cannot allocate", desc->Name.Text());
			return {};
		}

		uint32_t width = 0;
		uint32_t height = 0;
		if (authoredExtent) {
			width = viewWidth;
			height = viewHeight;
		} else {
			desc->Resolve(viewWidth, viewHeight, width, height);
		}
		const graph::NodeScope scope = ResourceScope(pipeline, resource);
		const core::Name targetName = GraphTargetName(pipeline, desc->Name);
		for (GraphTarget &target : GraphResources.Targets) {
			if (target.Pipeline != pipeline.Name || target.Resource != targetName || target.Scope != scope ||
				target.Owner != owner) {
				continue;
			}
			if (target.Texture != nullptr && target.Format == format && target.Width == width &&
				target.Height == height) {
				target.UsedFrame = FrameCounter;
				return NamedTexture{target.Texture, width, height, format};
			}
			if (target.Texture != nullptr && scope == graph::NodeScope::Frame &&
				desc->Lifetime != graph::ResourceLifetime::History) {
				// **A frame-wide image is shared by every view, and views differ
				// in size.** Two editor viewports of different shapes each asked
				// for this image at their own extent, so it was released and
				// created again for every view on every frame. The other extents
				// are kept as later rows with the same key. Every lookup takes
				// the first row that matches a key, so the extent in use is
				// swapped to the front and nothing else has to know.
				if (RetainFrameTargetExtent(target, format, width, height)) {
					target.UsedFrame = FrameCounter;
					return NamedTexture{target.Texture, width, height, format};
				}
				// The list may have grown, so `target` is not safe to keep. The
				// front row is empty now and the second pass fills it.
				return EnsureGraphTarget(pipeline, resource, owner, viewWidth, viewHeight, authoredExtent);
			} else if (target.Texture != nullptr) {
				ForgetEnvironmentTexture(target.Texture);
				gpu::ParkTarget(Device, target.Texture);
				target.Texture = nullptr;
			}

			if (!AdmitsGraphImage(desc->Name, format, width, height, GraphImageBytes())) return {};

			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			if (desc->Kind == graph::ResourceKind::Storage) {
				info.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				if (use.Drawn) info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			} else if (desc->Kind == graph::ResourceKind::Depth) {
				info.usage |= SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
			} else {
				info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			}
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			target.Texture = gpu::TakeTarget(Device, &info);
			target.Format = format;
			target.Width = width;
			target.Height = height;
			target.UsedFrame = FrameCounter;
			if (target.Texture == nullptr) {
				ENGINE_ERROR("graph target '{}': {}", desc->Name.Text(), SDL_GetError());
				return {};
			}
			return NamedTexture{target.Texture, width, height, format};
		}

		GraphResources.Targets.push_back(GraphTarget{pipeline.Name, targetName, scope, owner});
		return EnsureGraphTarget(pipeline, resource, owner, viewWidth, viewHeight, authoredExtent);
	}

	SDL_GPUBuffer *Renderer::Impl::FindGraphBuffer(
		const InstalledPipeline &pipeline, core::Name resource, graph::NodeScope scope, uint64_t owner
	) const {
		resource = GraphTargetName(pipeline, resource);
		for (const GraphBuffer &buffer : GraphResources.Buffers) {
			if (buffer.Pipeline == pipeline.Name && buffer.Resource == resource && buffer.Scope == scope &&
				buffer.Owner == owner) {
				return buffer.Buffer;
			}
		}
		return nullptr;
	}

	SDL_GPUBuffer *Renderer::Impl::EnsureGraphBuffer(
		const InstalledPipeline &pipeline,
		graph::ResourceId resource,
		uint64_t owner,
		uint32_t viewWidth,
		uint32_t viewHeight,
		uint64_t actualBytes
	) {
		const graph::ResourceDesc *desc = pipeline.Graph.FindResourceDesc(resource);
		// History is graph-owned; its External flag also excludes it from transient aliasing.
		if (desc == nullptr || desc->Kind != graph::ResourceKind::Buffer ||
			(desc->External && desc->Lifetime != graph::ResourceLifetime::History) ||
			desc->BufferStride == 0) {
			return nullptr;
		}
		const uint64_t declaredBytes = desc->Bytes(viewWidth, viewHeight);
		if (actualBytes != 0 && (actualBytes > declaredBytes || actualBytes % desc->BufferStride != 0))
			return nullptr;
		const uint64_t bytes = actualBytes != 0 ? actualBytes : declaredBytes;
		if (bytes == 0 || bytes > MAX_GRAPH_BUFFER_BYTES || bytes > UINT32_MAX) {
			ENGINE_WARN(
				"graph buffer '{}' requests {} bytes, over the {} byte limit",
				desc->Name.Text(),
				bytes,
				MAX_GRAPH_BUFFER_BYTES
			);
			return nullptr;
		}
		SDL_GPUBufferUsageFlags usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		const auto roles = detail::GraphBufferRoles(pipeline.Graph, resource);
		if (roles & detail::VertexBuffer) usage |= SDL_GPU_BUFFERUSAGE_VERTEX;
		if (roles & detail::IndexBuffer) usage |= SDL_GPU_BUFFERUSAGE_INDEX;
		if (roles & detail::IndirectBuffer) usage |= SDL_GPU_BUFFERUSAGE_INDIRECT;
		if (desc->Access == graph::ResourceAccess::Write ||
			desc->Access == graph::ResourceAccess::ReadWrite ||
			desc->Access == graph::ResourceAccess::Automatic) {
			usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		}
		if (desc->Access == graph::ResourceAccess::Read || desc->Access == graph::ResourceAccess::ReadWrite ||
			desc->Access == graph::ResourceAccess::Automatic) {
			usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		}
		const graph::NodeScope scope = ResourceScope(pipeline, resource);
		const core::Name name = GraphTargetName(pipeline, desc->Name);
		// Count the whole table before replacing an entry. Stopping at the match
		// misses later buffers and lets repeated graph edits exceed the budget.
		uint64_t total = 0;
		GraphBuffer *entry = nullptr;
		for (GraphBuffer &buffer : GraphResources.Buffers) {
			if (buffer.Pipeline == pipeline.Name && buffer.Resource == name && buffer.Scope == scope &&
				buffer.Owner == owner) {
				entry = &buffer;
			} else {
				total += buffer.Bytes;
			}
		}
		if (entry != nullptr && entry->Buffer != nullptr && entry->Bytes == bytes && entry->Usage == usage)
			return entry->Buffer;
		const uint64_t computeBytes = ComputeBufferBytes();
		if (computeBytes > MAX_GRAPH_BUFFER_TOTAL_BYTES ||
			total + bytes > MAX_GRAPH_BUFFER_TOTAL_BYTES - computeBytes) {
			ENGINE_WARN(
				"graph buffers for '{}' exceed the {} byte budget",
				pipeline.Name.Text(),
				MAX_GRAPH_BUFFER_TOTAL_BYTES
			);
			return nullptr;
		}
		if (entry != nullptr) {
			if (entry->Buffer != nullptr) gpu::ReleaseBuffer(Device, entry->Buffer);
			entry->Buffer = nullptr;
			entry->Bytes = 0;
			entry->Usage = usage;
		}
		if (entry == nullptr) {
			GraphResources.Buffers.push_back(GraphBuffer{pipeline.Name, name, scope, owner});
			entry = &GraphResources.Buffers.back();
		}
		SDL_GPUBufferCreateInfo info{};
		info.usage = usage;
		info.size = static_cast<uint32_t>(bytes);
		entry->Buffer = gpu::CreateBuffer(Device, &info);
		entry->Bytes = entry->Buffer != nullptr ? static_cast<uint32_t>(bytes) : 0;
		entry->Usage = usage;
		if (entry->Buffer == nullptr)
			ENGINE_ERROR("graph buffer '{}': {}", desc->Name.Text(), SDL_GetError());
		return entry->Buffer;
	}

	bool Renderer::Impl::EnsureBeams(uint32_t maps) {
		if (BeamTexture != nullptr && BeamMaps >= maps) {
			return true;
		}

		// The shadow map's own sampler, so the two are read the same way.
		if (!EnsureShadowSampler()) {
			return false;
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = DepthFormat;
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

		info.width = maps * SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION;
		info.height = SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;

		SDL_GPUTexture *const grown = gpu::CreateTexture(Device, &info);
		if (grown == nullptr) {
			ENGINE_ERROR("sun cascade texture: {}", SDL_GetError());
			return false;
		}
		if (BeamTexture != nullptr) gpu::ReleaseTexture(Device, BeamTexture);
		BeamTexture = grown;
		BeamMaps = maps;
		ForgetSunMaps();
		return true;
	}

	void Renderer::Impl::ForgetSunMaps() {
		BeamContent = {};
		if (Foliage != nullptr) Foliage->ForgetSent();
	}

	Renderer::Impl::NamedTexture Renderer::Impl::ShadowMaps::Ensure(
		SDL_GPUDevice *device, SDL_GPUTextureFormat format, uint32_t width, uint32_t height, uint64_t frame
	) {
		constexpr uint64_t IDLE_FRAMES = 120;
		Map *chosen = nullptr;
		for (Map &map : Maps) {
			if (map.Image.Format == format) {
				chosen = &map;
			} else if (map.Image.Texture != nullptr && map.UsedFrame + IDLE_FRAMES < frame) {
				gpu::ReleaseTexture(device, map.Image.Texture);
				map = {};
			}
		}
		for (Map &map : Maps)
			if (chosen == nullptr && map.Image.Texture == nullptr) chosen = &map;
		if (chosen == nullptr) return {};
		chosen->UsedFrame = frame;
		if (chosen->Image.Texture != nullptr) return chosen->Image;

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = format;

		// **Both usages, and the sampler one is the point.** A depth attachment
		// that is only a target cannot be read, and a shadow map that cannot be
		// read is a pass that costs a draw and changes nothing.
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		SDL_GPUTexture *const texture = gpu::CreateTexture(device, &info);
		if (texture == nullptr) {
			ENGINE_ERROR("shadow texture: {}", SDL_GetError());
			return {};
		}
		chosen->Image = {texture, width, height, format};
		return chosen->Image;
	}

	void Renderer::Impl::ShadowMaps::Release(SDL_GPUDevice *device) {
		for (Map &map : Maps)
			if (map.Image.Texture != nullptr) gpu::ReleaseTexture(device, map.Image.Texture);
		Maps = {};
	}

	bool Renderer::Impl::EnsureLocalShadowAtlas(SDL_GPUTextureFormat format) {
		LocalShadowAtlas = LocalShadowAtlases.Ensure(
			Device,
			format,
			LOCAL_SHADOW_TILE * 6,
			LOCAL_SHADOW_TILE * static_cast<uint32_t>(MAX_SCENE_LIGHTS),
			FrameCounter
		);
		return LocalShadowAtlas.IsValid() && EnsureShadowSampler();
	}

	bool Renderer::Impl::EnsureShadow(SDL_GPUTextureFormat format) {
		const NamedTexture map =
			SunShadows.Ensure(Device, format, SHADOW_RESOLUTION, SHADOW_RESOLUTION, FrameCounter);
		ShadowTexture = map.Texture;
		ShadowFormat = format;
		return map.IsValid() && EnsureShadowSampler();
	}

	bool Renderer::Impl::EnsureShadowSampler() {
		if (ShadowSampler != nullptr) return true;
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;

		// **Clamped to the edge, and the fragment shader also range-checks.**
		// Either alone would do; both, because a wrap mode would tile the map
		// across the world and the range check is what makes "outside the map is
		// lit" a stated rule rather than a property of a sampler setting.
		sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

		ShadowSampler = SDL_CreateGPUSampler(Device, &sampler);
		if (!ShadowSampler) {
			ENGINE_ERROR("shadow sampler: {}", SDL_GetError());
			return false;
		}
		return true;
	}

	bool Renderer::Impl::EnsureSurfaceSampler() {
		if (SurfaceSampler != nullptr) {
			return true;
		}

		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;

		SurfaceSampler = SDL_CreateGPUSampler(Device, &sampler);
		if (SurfaceSampler == nullptr) {
			ENGINE_ERROR("surface sampler: {}", SDL_GetError());
			return false;
		}
		return true;
	}

	uint32_t Renderer::Impl::SurfaceAllocationsThisFrame() {
		if (SurfaceAllocationFrame != FrameCounter) {
			SurfaceAllocationFrame = FrameCounter;
			SurfaceAllocations = 0;
		}
		return SurfaceAllocations;
	}

	bool Renderer::Impl::EnsureSurface(
		size_t viewport, size_t index, uint32_t width, uint32_t height, bool atlas
	) {
		if (index >= scene::MAX_SURFACES) {
			return false;
		}

		SurfaceBank &bank = SurfacesAt(viewport);
		SurfaceSlotState &state = bank.Surfaces[index];

		const bool held = atlas ? state.Atlas.has_value() : state.Texture != nullptr;
		if (held && width == state.Width && height == state.Height) {
			return true;
		}

		if (SurfaceAllocationsThisFrame() >= MAX_SURFACE_ALLOCATIONS_PER_FRAME) {
			return false;
		}
		++SurfaceAllocations;

		if (!EnsureSurfaceSampler()) {
			return false;
		}

		// The slot's textures go to the spares rather than the device, since
		// another slot is likely to ask for this size soon.
		const auto parkHeld = [&]() {
			if (state.Atlas) {
				bank.RootCells.Free(*state.Atlas);
				state.Atlas.reset();
			}
			if (state.Texture != nullptr) {
				bank.SpareTargets.push_back(
					{state.Texture, state.Depth, state.Width, state.Height, bank.SpareFrame}
				);
			}
		};
		// Resized, so whatever it held is gone. A mirror that showed the last
		// frame at the old resolution stretched across the new one would be a
		// visible artefact on exactly the frame a window was dragged.
		//
		// And it owes a draw immediately rather than at the end of its next
		// interval, which is what a resized slot with a live stamp would do:
		// hold an empty texture for up to a frame's worth of cap while the pane
		// showed its own tint.
		const auto install = [&](SDL_GPUTexture *colour, SDL_GPUTexture *depth) {
			state.Texture = colour;
			state.Depth = depth;
			state.Ready = false;
			state.Drawn = -1.0;
			state.Width = width;
			state.Height = height;
		};

		if (atlas) {
			const auto cell = bank.RootCells.Allocate(width, height, CAPTURE_ATLAS_MAX_ROOT_PAGES);
			if (cell && EnsureAtlasPage(bank, cell->Page) != nullptr) {
				parkHeld();
				install(nullptr, nullptr);
				state.Atlas = cell;
				return true;
			}
			// No room or no page: the slot keeps textures of its own instead.
			if (cell) {
				bank.RootCells.Free(*cell);
			}
			if (state.Texture != nullptr && width == state.Width && height == state.Height) {
				return true;
			}
		}

		// **Built beside what the slot already holds, and swapped in only once
		// both exist.** Releasing first is what turned a device that could not
		// honour the new size into a pane with no texture at all: the slot kept
		// its old `Width`, so every later frame asked for the same size, failed
		// the same way, and the pane drew its own flat tint for the rest of the
		// run. A resize that cannot be made is a resize that does not happen,
		// and the picture the slot has is still a picture.
		const CaptureTarget made = TakeCaptureTarget(bank, width, height);
		if (made.Colour == nullptr) {
			ENGINE_ERROR("viewport {} surface {} {}x{}: no capture target", viewport, index, width, height);
			// **True when the slot still has its old texture**, because the
			// caller's question is "may this surface be rendered", not "was it
			// resized".
			return state.Texture != nullptr;
		}
		parkHeld();
		install(made.Colour, made.Depth);
		return true;
	}

	void Renderer::Impl::ReleaseSurfaces(SurfaceBank &bank) {
		ReleaseWeatherCapture(Device, bank.WeatherCapture);
		for (SurfaceSlotState &surface : bank.Surfaces) {
			if (surface.Texture) {
				gpu::ReleaseTexture(Device, surface.Texture);
			}
			if (surface.Depth) {
				gpu::ReleaseTexture(Device, surface.Depth);
			}
		}

		for (MirrorLevel &level : bank.Mirrors) {
			for (CaptureTarget &target : level.Targets) {
				if (target.Colour) {
					gpu::ReleaseTexture(Device, target.Colour);
				}
				if (target.Depth) {
					gpu::ReleaseTexture(Device, target.Depth);
				}
			}
		}
		for (const CaptureTarget &spare : bank.SpareTargets) {
			gpu::ReleaseTexture(Device, spare.Colour);
			gpu::ReleaseTexture(Device, spare.Depth);
		}
		for (SDL_GPUTexture *page : bank.RootPages) {
			if (page) {
				gpu::ReleaseTexture(Device, page);
			}
		}
		if (bank.AtlasDepth) {
			gpu::ReleaseTexture(Device, bank.AtlasDepth);
		}
		bank = SurfaceBank{};
	}

	Renderer::Impl::CaptureTarget
	Renderer::Impl::TakeCaptureTarget(SurfaceBank &bank, uint32_t width, uint32_t height) {
		// The most recently parked spare first: it is the likeliest to be asked
		// for again by the next capture of the same slot.
		for (size_t at = bank.SpareTargets.size(); at-- > 0;) {
			const CaptureTarget spare = bank.SpareTargets[at];
			if (spare.Width != width || spare.Height != height) {
				continue;
			}
			bank.SpareTargets[at] = bank.SpareTargets.back();
			bank.SpareTargets.pop_back();
			return spare;
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = bank.Format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;

		CaptureTarget made{.Width = width, .Height = height};
		made.Colour = gpu::CreateTexture(Device, &info);
		if (made.Colour == nullptr) {
			ENGINE_ERROR("capture colour {}x{}: {}", width, height, SDL_GetError());
			return {};
		}
		info.format = DepthFormat;
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		made.Depth = gpu::CreateTexture(Device, &info);
		if (made.Depth == nullptr) {
			ENGINE_ERROR("capture depth {}x{}: {}", width, height, SDL_GetError());
			gpu::ReleaseTexture(Device, made.Colour);
			return {};
		}
		return made;
	}

	Renderer::Impl::SurfaceImageView
	Renderer::Impl::SurfaceImage(const SurfaceBank &bank, const SurfaceSlotState &surface) const {
		if (!surface.Atlas) {
			return {surface.Texture};
		}
		const auto page = static_cast<float>(CAPTURE_ATLAS_PAGE);
		return {
			bank.RootPages[surface.Atlas->Page],
			glm::vec4{
				static_cast<float>(surface.Atlas->X) / page,
				static_cast<float>(surface.Atlas->Y) / page,
				static_cast<float>(surface.Width) / page,
				static_cast<float>(surface.Height) / page,
			},
		};
	}

	SDL_GPUTexture *Renderer::Impl::EnsureAtlasPage(SurfaceBank &bank, size_t index) {
		std::vector<SDL_GPUTexture *> &pages = bank.RootPages;
		if (pages.size() <= index) {
			pages.resize(index + 1, nullptr);
		}
		if (pages[index] != nullptr) {
			return pages[index];
		}
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = bank.Format;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = CAPTURE_ATLAS_PAGE;
		info.height = CAPTURE_ATLAS_PAGE;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		pages[index] = gpu::CreateTexture(Device, &info);
		if (pages[index] == nullptr) {
			ENGINE_ERROR("capture atlas page {}: {}", index, SDL_GetError());
		}
		return pages[index];
	}

	bool Renderer::Impl::EnsureAtlasDepth(SurfaceBank &bank) {
		if (bank.AtlasDepth != nullptr) {
			return true;
		}
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = DepthFormat;
		info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = CAPTURE_ATLAS_PAGE;
		info.height = CAPTURE_ATLAS_PAGE;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		bank.AtlasDepth = gpu::CreateTexture(Device, &info);
		if (bank.AtlasDepth == nullptr) {
			ENGINE_ERROR("capture atlas depth: {}", SDL_GetError());
		}
		return bank.AtlasDepth != nullptr;
	}

	bool Renderer::Impl::EnsureCaptureTriangle(
		TargetPipeline &pipeline,
		const char *vertexName,
		const char *fragmentName,
		uint32_t samplers,
		bool behind,
		uint32_t uniforms
	) {
		if (pipeline != nullptr) {
			return true;
		}
		SDL_GPUShader *vertex = LoadShader(vertexName, SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		SDL_GPUShader *fragment = LoadShader(fragmentName, SDL_GPU_SHADERSTAGE_FRAGMENT, samplers, uniforms);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription target{};
			target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			// The pass has a depth attachment, which this never writes.
			info.depth_stencil_state.enable_depth_test = behind;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
			info.depth_stencil_state.enable_depth_write = false;
			info.target_info.color_target_descriptions = &target;
			info.target_info.num_color_targets = 1;
			info.target_info.depth_stencil_format = DepthFormat;
			info.target_info.has_depth_stencil_target = true;
			pipeline = Graphics.Create(info);
			if (pipeline == nullptr) {
				ENGINE_ERROR("{} pipeline: {}", fragmentName, SDL_GetError());
			}
		}
		Graphics.ReleaseShader(vertex);
		Graphics.ReleaseShader(fragment);
		return pipeline != nullptr;
	}

	bool Renderer::Impl::EnsureCaptureClearPipeline() {
		return EnsureCaptureTriangle(CaptureClearPipeline, "overlay.vert", "capture-clear.frag", 0, false);
	}

	bool Renderer::Impl::EnsureCaptureSkyPipeline() {
		return EnsureCaptureTriangle(CaptureSkyPipeline, "capture-sky.vert", "capture-sky.frag", 1, true);
	}

	Renderer::Impl::CaptureTarget *Renderer::Impl::EnsureMirror(
		size_t viewport, uint32_t level, size_t index, uint32_t width, uint32_t height
	) {
		if (index >= scene::MAX_SURFACES || level >= MAX_SURFACE_DEPTH || width == 0 || height == 0) {
			return nullptr;
		}

		SurfaceBank &bank = SurfacesAt(viewport);
		if (bank.Mirrors.size() <= level) {
			bank.Mirrors.resize(level + 1);
		}

		CaptureTarget &target = bank.Mirrors[level].Targets[index];
		if (target.Colour != nullptr && width == target.Width && height == target.Height) {
			return &target;
		}
		if (target.Colour != nullptr) {
			bank.SpareTargets.push_back(target);
			bank.SpareTargets.back().Parked = bank.SpareFrame;
		}
		target = TakeCaptureTarget(bank, width, height);
		return target.Colour != nullptr ? &target : nullptr;
	}

	void Renderer::Impl::ReleaseStaleSpares(SurfaceBank &bank) {
		++bank.SpareFrame;
		std::erase_if(bank.SpareTargets, [&](const CaptureTarget &spare) {
			if (spare.Parked + SPARE_TARGET_FRAMES >= bank.SpareFrame) {
				return false;
			}
			gpu::ReleaseTexture(Device, spare.Colour);
			gpu::ReleaseTexture(Device, spare.Depth);
			return true;
		});
	}

	bool Renderer::Impl::EnsureOverlay(int width, int height) {
		if (OverlayTexture && width == OverlayWidth && height == OverlayHeight) {
			return true;
		}

		if (OverlayTexture) {
			gpu::ReleaseTexture(Device, OverlayTexture);
			OverlayTexture = nullptr;
		}
		if (OverlayTransfer) {
			gpu::ReleaseTransferBuffer(Device, OverlayTransfer);
			OverlayTransfer = nullptr;
		}

		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = static_cast<uint32_t>(width);
		info.height = static_cast<uint32_t>(height);
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;

		OverlayTexture = gpu::CreateTexture(Device, &info);

		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size =
			static_cast<uint32_t>(width) * static_cast<uint32_t>(height) * OverlayImage::BYTES_PER_PIXEL;
		OverlayTransfer = gpu::CreateTransferBuffer(Device, &transferInfo);

		if (!OverlayTexture || !OverlayTransfer) {
			ENGINE_ERROR("overlay texture {}x{}: {}", width, height, SDL_GetError());
			return false;
		}

		OverlayWidth = width;
		OverlayHeight = height;

		// A new texture holds whatever the driver had lying around. That did not
		// matter while every frame uploaded the whole image; now that a frame
		// uploads only the panels, everything outside them would be garbage
		// until something happened to draw over it. The next upload covers the
		// whole texture once to settle it.
		OverlayUninitialised = true;
		return true;
	}
}
