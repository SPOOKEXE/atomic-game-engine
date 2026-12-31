#pragma once

// What one view's passes write while the graph runs: the command they record
// into, the state of its targets, and what each pass did.
//
// Everything decided before the first pass is `PreparedView`'s and everything
// asked for is `ViewInput`'s.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "portal/WormholeLens.hpp"

#include <engine/core/Name.hpp>
#include <engine/render/Renderer.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	struct RecordingState {
		using Impl = RendererAccess::Impl;

		// The buffer every pass records into, and the image it presents to.
		SDL_GPUCommandBuffer *Command = nullptr;
		SDL_GPUTexture *Swapchain = nullptr;

		// Which optional passes have work this frame. `Finish` decides it and a
		// node that finds nothing to draw clears its own.
		PassActivity Activity;
		// The sun in clip space, which the god-ray pass marches towards.
		glm::vec4 GodRayClip{};
		// How much of the shafts a sun outside the frame still throws: 1 inside it.
		float GodRayShare = 0.0f;

		// By resource, the image a node handed on instead of copying.
		std::span<Impl::NamedTexture> ForwardedTextures;

		// Successful empty G-buffer clears prove every normal has zero alpha.
		bool EmptyGBufferNormals = false;

		// The textures known to hold one background value, until a pass draws over them.
		SDL_GPUTexture *EmptyHardwareDepth = nullptr;
		SDL_GPUTexture *FarLinearDepth = nullptr;
		SDL_GPUTexture *OpaqueSkyTexture = nullptr;
		SDL_GPUTexture *BlackSkyLit = nullptr;
		SDL_GPUTexture *ClearedInterfaceTexture = nullptr;

		// The lights a data capture asked depth of, and what each one got.
		std::array<core::Name, 4> LocalLightCaptureIds{};
		std::array<bool, 4> LocalLightCaptureMatched{};
		std::array<bool, 4> LocalLightShadowCaptureAvailable{};

		// These describe products recorded for this view, not canonical world state.
		bool WeatherFallbackApplied = false;
		bool WeatherIntegrationRecorded = false;
		// Marches this view's weather again up to another depth image of the given size, into the
		// two images after it. Returns the share of them it filled, or 0. Empty without weather.
		std::function<
			glm::vec2(SDL_GPUTexture *depth, glm::uvec2 size, SDL_GPUTexture *light, SDL_GPUTexture *depths)>
			WeatherBefore;

		// What the world, the window and the depth are drawn onto: the first pass
		// to reach a target clears it and everything after loads.
		SDL_GPUColorTargetInfo ColourTarget{};
		SDL_GPUColorTargetInfo WindowTarget{};
		SDL_GPUDepthStencilTargetInfo DepthTarget{};
		SDL_GPUTextureFormat DepthFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
		// The shared linear sampler, created by whichever pass first needs it.
		SDL_GPUSampler *Sampler = nullptr;

		// The spatial snapshot's outcomes.
		SpatialDepthFrameKey SpatialDepth;
		SpatialDepthFrameInfo SpatialDepthProjection;
		bool SpatialDepthRecorded = false;
		OverlayRecordStatus SpatialWorldStatus = OverlayRecordStatus::Unknown;
		OverlayRecordStatus SnapshotScreenStatus = OverlayRecordStatus::Unknown;
		bool SnapshotNodePerformed = false;
		bool SnapshotNodeComposited = false;
		bool SnapshotOutputValid = false;
		SDL_GPUTexture *SnapshotNodeOutput = nullptr;

		// What the `capture` node claimed, served after the graph has run.
		Impl::NamedTexture AuthoredCapture;
		std::filesystem::path AuthoredCapturePath;
		core::Name AuthoredCaptureNode;
		bool AuthoredCaptureOnce = false;

		// The per-node timing record. `TimingSlot` moves when a dispatch takes
		// its own command buffer.
		uint32_t TimingSlot = 0;
		core::Name TimedName;
		uint32_t OpenedMark = 0;
		SDL_GPUCommandBuffer *TimedCommand = nullptr;
		bool MainGpuWorkRecorded = false;
		bool DedicatedComputeSubmitted = false;
		bool NodeProfileActive = false;
		size_t DroppedNodeMarks = 0;
		// Microseconds each CPU node took before the graph ran, while recording.
		std::unordered_map<uint32_t, double> CpuNodeWall;

		// Whether the frame's uploads, which run once from the first node that needs
		// them, have recorded.
		bool UploadsRecorded = false;
		// Whether rays lit this view's picture, which leaves some noise in it.
		bool LightTraced = false;
		// Whether rays have found what is seen at this view's glass.
		bool GlassTraced = false;
		// For each part the `transparent` pass draws, the turn of the water that is drawn over it,
		// see `InTurns`, or `NO_WATER`. Empty where water covers none. Those with a turn are in the
		// picture that water is seen through, and the pass leaves them out.
		//@{
		static constexpr uint8_t NO_WATER = 0xFF;
		std::vector<uint8_t> UnderWater;
		//@}
		// The signs of a view that shows mouths, see `ViewRecording::SignsBeforeMouths`.
		struct MouthSigns {
			// Those on screen, in the order they are drawn in.
			std::vector<MouthInWay> Mouths;
			// For each of them and once more, whether a sign waits to be drawn before it.
			std::vector<uint8_t> Waiting;
			// Where the parts of the bodies in a throat are.
			std::vector<core::Vector3> Riders;
		};
		std::optional<MouthSigns> SignsAtMouths;
		// Whether the mouths of this view are drawn, after which none of its signs waits for them.
		bool MouthsDrawn = false;
		// Whether an authored pass of this view has drawn, which empties the images
		// the passes name before the first one does.
		bool PassImagesCleared = false;
		// An authored pass that is about to draw.
		struct AuthoredPass {
			const scene::ResolvedPass *Pass;
			const Impl::PassVariant *Variant;
		};
		// Those that wait for the upscaler, in order; see `RenderPass::ScreenFixed`.
		std::vector<AuthoredPass> LatePasses;
	};
}
