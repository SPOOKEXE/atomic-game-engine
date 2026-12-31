#include "raytrace/PathTracer.hpp"

#include "RayDoors.hpp"
#include "RayScene.hpp"
#include "RayWater.hpp"
#include "ReferencePicture.hpp"
#include "RendererState.hpp"
#include "TraceInputs.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <SDL3/SDL_timer.h>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numeric>
#include <utility>

namespace engine::render {
	namespace {
		constexpr uint32_t FIRST_MEASURE = 16;
		// A pixel dimmer than this is measured as if it were this bright, so black
		// corners do not keep a picture from settling.
		constexpr float DARKEST = 0.01f;
		// Its rays see the ground first hand, so it is close to the drawn one.
		constexpr RayGroundRules REFERENCE_GROUND{2.0f, 4, 1u << 21};
		// Paths one submission traces, so no single one holds the device for long.
		constexpr uint64_t MOST_PATHS = uint64_t(1) << 22;
		// Tiles a frame traces where the device has no clock to learn from.
		constexpr uint32_t UNTIMED_TILES = 16;
		// Pictures kept; the one drawn longest ago gives way.
		constexpr size_t MOST_PICTURES = 8;

		SDL_GPUBuffer *Buffer(SDL_GPUDevice *device, uint32_t size, SDL_GPUBufferUsageFlags usage) {
			SDL_GPUBufferCreateInfo info{};
			info.size = size;
			info.usage = usage;
			return gpu::CreateBuffer(device, &info);
		}
		SDL_GPUTransferBuffer *
		Transfer(SDL_GPUDevice *device, uint32_t size, SDL_GPUTransferBufferUsage usage) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.size = size;
			info.usage = usage;
			return gpu::CreateTransferBuffer(device, &info);
		}

		// The running picture of a view slot and node, made on first use.
		ReferencePicture &PictureFor(RendererAccess::Impl &state, size_t slot, core::Name node) {
			RayTraceState &rays = RaysOf(state);
			const auto key = std::pair(slot, node.Id());
			const auto found = rays.Pictures.find(key);
			if (found == rays.Pictures.end() && rays.Pictures.size() >= MOST_PICTURES) {
				const auto oldest = std::min_element(
					rays.Pictures.begin(), rays.Pictures.end(), [](const auto &a, const auto &b) {
						return a.second->LastUsed < b.second->LastUsed;
					}
				);
				ReleasePicture(state.Device, *oldest->second);
				rays.Pictures.erase(oldest);
			}
			std::shared_ptr<ReferencePicture> &picture = rays.Pictures[key];
			if (picture == nullptr) picture = std::make_shared<ReferencePicture>();
			picture->LastUsed = ++rays.Uses;
			return *picture;
		}

		bool LoadPipelines(RendererAccess::Impl &state, RayTraceState &rays) {
			if (rays.TracePipeline == nullptr)
				rays.TracePipeline = state.LoadComputePipeline("path-trace.comp", 4, 8, 0, 1, 8, 8, 4);
			if (rays.ResolvePipeline == nullptr)
				rays.ResolvePipeline = state.LoadComputePipeline("path-resolve.comp", 0, 1, 1, 1, 8, 8, 2);
			return rays.TracePipeline != nullptr && rays.ResolvePipeline != nullptr &&
				   LoadSkyShares(state, rays);
		}

		bool SizePicture(SDL_GPUDevice *device, ReferencePicture &picture, uint32_t width, uint32_t height) {
			if (picture.Shares == nullptr)
				picture.Shares = Buffer(
					device,
					SKY_SHARE_BYTES,
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE
				);
			if (picture.Noise == nullptr)
				picture.Noise = Buffer(device, 16, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
			if (picture.Readback == nullptr)
				picture.Readback = Transfer(device, 16, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
			if (picture.Cleared == nullptr) {
				picture.Cleared = Transfer(device, 16, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
				void *const mapped = picture.Cleared != nullptr
										 ? SDL_MapGPUTransferBuffer(device, picture.Cleared, false)
										 : nullptr;
				if (mapped == nullptr) return false;
				std::memset(mapped, 0, 16);
				SDL_UnmapGPUTransferBuffer(device, picture.Cleared);
			}
			if (picture.Sums == nullptr || picture.Width != width || picture.Height != height) {
				if (picture.Sums != nullptr) gpu::ReleaseBuffer(device, picture.Sums);
				picture.Sums = Buffer(
					device,
					width * height * 16,
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE
				);
				picture.Width = width;
				picture.Height = height;
				picture.Signature = 0;
			}
			return picture.Shares != nullptr && picture.Noise != nullptr && picture.Readback != nullptr &&
				   picture.Sums != nullptr;
		}

		// Starts the picture again when anything it shows changed.
		void Match(
			ReferencePicture &picture,
			const TraceUniforms &uniforms,
			const RayWaters &waters,
			const RayDoors &doors,
			RayScene &scene,
			const ReferenceSettings &settings,
			uint64_t sky
		) {
			uint64_t signature = MixTrace(MixTrace(MixTrace(0, uniforms.Size.x), uniforms.Size.y), sky);
			for (int part = 0; part < 4; ++part)
				signature = MixTrace(signature, uniforms.Probes[part]);
			for (const glm::vec4 &value :
				 {uniforms.Eye,
				  uniforms.Right,
				  uniforms.Up,
				  uniforms.Forward,
				  uniforms.ToSun,
				  uniforms.Sun,
				  uniforms.Ambient,
				  uniforms.Outdoor})
				signature = MixTrace(signature, value);
			for (const glm::vec4 &row : uniforms.Place.Head)
				signature = MixTrace(signature, row);
			signature = MixTrace(MixTrace(signature, scene.Serial), scene.Revision());
			signature = MixTrace(signature, uint64_t(uniforms.Values.w > 0.5f));
			signature = MixTrace(signature, StillWaterKey(waters));
			signature = MixTrace(signature, RayDoorKey(doors));
			signature = MixTrace(MixTrace(signature, settings.Bounces), settings.Seed) | 1;
			scene.WaterBodies = waters.Counts.x;
			scene.Doors = doors.Counts.x;
			if (signature == picture.Signature) return;
			if (picture.Progress.Samples > 0) ++picture.Progress.Restarts;
			picture.Signature = signature;
			picture.Waters = waters;
			picture.Doors = doors;
			picture.Progress.Samples = picture.Progress.NoiseSamples = picture.Progress.Tiles = 0;
			picture.Progress.Noise = 1.0f;
			picture.Spent = 0.0;
			picture.SpentTiles = 0;
		}

		// Takes what `traced` tiles cost the device.
		void LearnRate(ReferencePicture &picture, double milliseconds, uint32_t traced, double most) {
			picture.Rate.Learn(milliseconds, traced, most);
			ReferenceState &progress = picture.Progress;
			picture.Spent += milliseconds;
			picture.SpentTiles += traced;
			progress.SampleMilliseconds = float(
				picture.Spent / double(picture.SpentTiles) * PathTiles::Of(picture.Width, picture.Height).All
			);
			progress.LongestMilliseconds = std::max(progress.LongestMilliseconds, float(milliseconds));
		}

		// Whether the scene can be traced as it is. One on its way starts the picture again
		// with whatever comes next, and until its tree is built anew for what has come and
		// moved, a few rays alone may take a tenth of a second.
		bool Arriving(const RayScene &scene) {
			return scene.Working() || scene.Geometry.Rebuilding();
		}

		// Forgets how fast the picture went when it is about to show something else: many
		// more things, another place, or another way, or while it is not all there. A sky costs next to
		// nothing, and a frame of a wood traced at its rate would hold the device for seconds.
		void MatchRate(ReferencePicture &picture, const TraceUniforms &uniforms, const RayScene &scene) {
			constexpr float FAR_OFF = 4.0f, TURNED = 0.995f;
			const size_t instances = scene.Geometry.InstanceCount();
			const glm::vec3 eye(uniforms.Eye), forward = glm::normalize(glm::vec3(uniforms.Forward));
			const bool same = !Arriving(scene) &&
							  instances <= picture.RateInstances + picture.RateInstances / 4 &&
							  glm::distance(eye, glm::vec3(picture.RateEye)) < FAR_OFF &&
							  glm::dot(forward, glm::vec3(picture.RateForward)) > TURNED;
			if (!same) {
				picture.Rate.Restart();
				// What is still on its way was traced of the other thing.
				picture.Timed.fill(0);
				picture.RateInstances = instances;
			}
			// A slow turn is followed, and the rate with it.
			picture.RateEye = glm::vec4(eye, 0.0f);
			picture.RateForward = glm::vec4(forward, 0.0f);
		}

		uint32_t PiecesWaiting(const ReferencePicture &picture) {
			uint32_t waiting = 0;
			for (uint32_t slot = 0; slot < VulkanTimestamps::SLOTS; ++slot)
				waiting += picture.Clock->Pending(slot) ? 1 : 0;
			return waiting;
		}

		// Says once that a picture was given up.
		void TellStopped(const ReferencePicture &picture, const RayScene &scene, const View &view) {
			ENGINE_ERROR(
				"reference picture of '{}' stopped: one tile of {} x {} pixels held the device for {:.1f} "
				"ms, more "
				"than the {:.0f} allowed. The scene holds {} instances and {} triangles, and its tree costs "
				"{:.2f} "
				"times what it did when built",
				view.WorldName.IsValid() ? view.WorldName.Text() : "the world",
				PathTiles::SIZE,
				PathTiles::SIZE,
				picture.Progress.LongestMilliseconds,
				picture.Rate.Brake,
				scene.Geometry.InstanceCount(),
				scene.Geometry.TriangleCount(),
				scene.Geometry.InstanceTreeWear()
			);
		}

		// Gives a picture its clock, and the brake of the device that draws it.
		void StartClock(SDL_GPUDevice *device, ReferencePicture &picture) {
			if (picture.Clock != nullptr) return;
			picture.Clock = std::make_unique<VulkanTimestamps>();
			(void)picture.Clock->Probe(device);
			if (picture.Clock->OnProcessor()) picture.Rate.Brake = TraceRate::PROCESSOR_BRAKE;
		}

		// Reads what past frames' tiles took.
		void CollectRate(SDL_GPUDevice *device, ReferencePicture &picture, double most) {
			StartClock(device, picture);
			for (uint32_t slot = 0; slot < VulkanTimestamps::SLOTS; ++slot) {
				double times[VulkanTimestamps::MARKS];
				uint32_t count = 0;
				if (!picture.Clock->Collect(slot, times, count)) continue;
				const uint32_t traced = std::exchange(picture.Timed[slot], 0);
				if (count < 2 || traced == 0) continue;
				LearnRate(picture, VulkanTimestamps::Between(times, 0, 1) / 1e6, traced, most);
			}
		}

		// The scene the picture is traced in, told what to hold.
		RayScene &SceneOf(RendererAccess::Impl &state, const View &view) {
			RayScene &scene = RaySceneFor(state, view, RayUse::Reference);
			scene.MeetGround(REFERENCE_GROUND);
			const core::Vector3 eye = view.SeenFrom().Position;
			scene.GrowPlants({eye.X, eye.Y, eye.Z});
			return scene;
		}

		// The sample count at which the noise is measured next.
		uint32_t NextMeasure(const ReferenceState &progress, uint32_t target) {
			const uint32_t next = progress.NoiseSamples == 0
									  ? FIRST_MEASURE
									  : std::max(progress.NoiseSamples * 2, FIRST_MEASURE);
			return std::min(next, target);
		}

		bool Converged(const ReferenceState &progress, const ReferenceSettings &settings) {
			return progress.Samples >= settings.SampleTarget ||
				   (settings.NoiseTarget > 0.0f && progress.NoiseSamples > 0 &&
					progress.Noise <= settings.NoiseTarget);
		}

		// Says what a picture cost. A heavy one is told by its samples, a harmful one by its
		// longest piece.
		void Tell(const ReferencePicture &picture) {
			const ReferenceState &progress = picture.Progress;
			if (picture.SpentTiles == 0) return;
			ENGINE_INFO(
				"reference picture {} x {}: {} samples and {} tiles, {:.3f} ms a sample, longest piece "
				"{:.2f} ms",
				picture.Width,
				picture.Height,
				progress.Samples,
				progress.Tiles,
				progress.SampleMilliseconds,
				progress.LongestMilliseconds
			);
		}

		ReferenceSettings Bounded(ReferenceSettings settings) {
			settings.SamplesPerFrame =
				std::clamp(settings.SamplesPerFrame, 1u, MAXIMUM_REFERENCE_SAMPLES_PER_FRAME);
			settings.Bounces = std::min(settings.Bounces, MAXIMUM_REFERENCE_BOUNCES);
			settings.SampleTarget = std::clamp(settings.SampleTarget, 1u, MAXIMUM_REFERENCE_SAMPLES);
			if (!std::isfinite(settings.NoiseTarget) || settings.NoiseTarget < 0.0f)
				settings.NoiseTarget = 0.0f;
			settings.MostMilliseconds =
				std::isfinite(settings.MostMilliseconds)
					? std::clamp(settings.MostMilliseconds, 0.001f, float(TraceRate::BRAKE))
					: ReferenceSettings{}.MostMilliseconds;
			return settings;
		}

		void DispatchTiles(SDL_GPUCommandBuffer *command, SDL_GPUComputePass *pass, const PathTiles &tiles) {
			SDL_PushGPUComputeUniformData(command, 1, &tiles, sizeof(tiles));
			const uint32_t across = std::min(tiles.Count, PathTiles::ACROSS);
			SDL_DispatchGPUCompute(
				pass, across, (tiles.Count + PathTiles::ACROSS - 1) / PathTiles::ACROSS, 1
			);
		}

		// Traces `uniforms.Counts.x` more samples of the tiles in `tiles` into the sums.
		void RecordTrace(
			RendererAccess::Impl &state,
			RayTraceState &rays,
			const RayScene &scene,
			const ReferencePicture &picture,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *sky,
			const TraceUniforms &uniforms,
			const PathTiles &tiles
		) {
			SDL_GPUStorageBufferReadWriteBinding write{};
			write.buffer = picture.Sums;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &write, 1);
			SDL_BindGPUComputePipeline(pass, rays.TracePipeline);
			const SDL_GPUTextureSamplerBinding images[] = {
				{scene.Colours.Texture, rays.Sampler},
				{scene.Data.Texture, rays.Sampler},
				{sky != nullptr ? sky : state.Textures.Default(), rays.Sampler},
				{picture.Beyond, state.Textures.Sampler()},
			};
			SDL_BindGPUComputeSamplers(pass, 0, images, uint32_t(std::size(images)));
			scene.Bind(pass);
			SDL_GPUBuffer *const lights[] = {scene.LightRows.Handle, picture.Shares};
			SDL_BindGPUComputeStorageBuffers(pass, 6, lights, uint32_t(std::size(lights)));
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_PushGPUComputeUniformData(command, RAY_WATER_BLOCK, &picture.Waters, sizeof(picture.Waters));
			SDL_PushGPUComputeUniformData(command, RAY_DOOR_BLOCK, &picture.Doors, sizeof(picture.Doors));
			DispatchTiles(command, pass, tiles);
			SDL_EndGPUComputePass(pass);
		}

		// Traces `units` tiles, one sample each, in as few dispatches as that takes, and
		// stops at `target` whole samples. Returns how many there were left to trace.
		uint32_t RecordTiles(
			RendererAccess::Impl &state,
			RayTraceState &rays,
			const RayScene &scene,
			ReferencePicture &picture,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *sky,
			TraceUniforms &uniforms,
			uint64_t units,
			uint32_t target,
			uint32_t &dispatches
		) {
			ReferenceState &progress = picture.Progress;
			PathTiles tiles = PathTiles::Of(uniforms.Size.x, uniforms.Size.y);
			uint32_t traced = 0;
			while (units > 0 && progress.Samples < target) {
				uniforms.Counts.x = 1;
				tiles.First = progress.Tiles;
				tiles.Count = uint32_t(std::min<uint64_t>(units, tiles.All - progress.Tiles));
				if (tiles.Count == tiles.All)
					uniforms.Counts.x =
						uint32_t(std::min<uint64_t>(units / tiles.All, target - progress.Samples));
				uniforms.Size.z = progress.Samples;
				RecordTrace(state, rays, scene, picture, command, sky, uniforms, tiles);
				++dispatches;
				units -= uint64_t(tiles.Count) * uniforms.Counts.x;
				traced += tiles.Count * uniforms.Counts.x;
				progress.Tiles += tiles.Count;
				if (progress.Tiles < tiles.All) continue;
				progress.Tiles = 0;
				progress.Samples += uniforms.Counts.x;
			}
			return traced;
		}

		// Takes a measurement that has arrived, or sends for one a past frame made.
		void CollectNoise(SDL_GPUDevice *device, ReferencePicture &picture) {
			if (!picture.Measuring) return;
			if (picture.Fence == nullptr) {
				SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
				if (command == nullptr) return;
				SubmissionRange timing(device, command, "gpu reference noise readback");
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUBufferRegion source{picture.Noise, 0, 8};
				const SDL_GPUTransferBufferLocation into{picture.Readback, 0};
				gpu::DownloadBuffer(copy, &source, &into, "reference picture noise");
				SDL_EndGPUCopyPass(copy);
				timing.End();
				picture.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
				return;
			}
			if (!SDL_QueryGPUFence(device, picture.Fence)) return;
			SDL_ReleaseGPUFence(device, picture.Fence);
			picture.Fence = nullptr;
			picture.Measuring = false;
			const auto *values =
				static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, picture.Readback, false));
			if (values == nullptr) return;
			// No pixels means the frame that measured was never submitted.
			if (picture.MeasuredRestart == picture.Progress.Restarts && values[1] > 0) {
				picture.Progress.Noise = float(double(values[0]) / 64.0 / double(values[1]));
				picture.Progress.NoiseSamples = picture.MeasuredAt;
			}
			SDL_UnmapGPUTransferBuffer(device, picture.Readback);
		}
	}

	PathTiles PathTiles::Of(uint32_t width, uint32_t height) {
		PathTiles tiles;
		tiles.Across = (width + SIZE - 1) / SIZE;
		const uint32_t down = (height + SIZE - 1) / SIZE;
		tiles.All = tiles.Across * down;
		// About a third of the picture down and two thirds across each time, but no more
		// than the shader can multiply, and a step that meets every tile.
		const uint32_t most = UINT32_MAX / tiles.All;
		const uint64_t wanted =
			uint64_t(double(down) * 0.382) * tiles.Across + uint64_t(tiles.Across * 0.618);
		uint32_t step = uint32_t(std::clamp<uint64_t>(wanted, 1, std::min(tiles.All, most)));
		while (std::gcd(step, tiles.All) != 1)
			--step;
		tiles.Step = step;
		return tiles;
	}

	void TraceRate::Learn(double milliseconds, uint32_t traced, double most) {
		if (traced == 0) return;
		const double fit = most / std::max(milliseconds, 1e-4);
		if (milliseconds > Brake) {
			// Once a tile was quick here, another program may have had the device meanwhile.
			Stopped = Stopped || (traced == 1 && Proven == 0);
			Proven = 0;
			Tiles = std::max(uint32_t(double(traced) * std::min(fit, 0.5)), 1u);
			return;
		}
		Proven = std::max(Proven, traced);
		// Between seven tenths and all of the time is well.
		const double grown = fit < 1.0 ? fit : fit < 1.4 ? 1.0 : std::min(0.8 * fit, 4.0);
		Tiles = uint32_t(std::clamp(std::ceil(double(traced) * grown), 1.0, double(1u << 30)));
	}

	bool RecordReference(
		RendererAccess::Impl &state,
		const View &view,
		const ReferenceSettings &asked,
		const ReferenceFrame &frame,
		uint32_t &dispatches
	) {
		ENGINE_PROFILE_CAT("reference picture", core::ProfileCategory::Render);
		const ReferenceSettings settings = Bounded(asked);
		RayTraceState &rays = RaysOf(state);
		ReferencePicture &picture = PictureFor(state, view.Slot, frame.Node);
		const bool lifted = state.Pace.Lifted();
		const ReferencePhase was = std::exchange(picture.Progress.Phase, ReferencePhase::Unavailable);
		TraceUniforms uniforms;
		if (frame.Output == nullptr || !DescribeTrace(view, frame.Width, frame.Height, uniforms) ||
			!LoadPipelines(state, rays) ||
			!SizePicture(state.Device, picture, uniforms.Size.x, uniforms.Size.y))
			return false;
		RayScene &scene = SceneOf(state, view);
		scene.Sync(state, view, {});
		if (!scene.Upload(state, frame.Command)) return false;
		scene.AskMeans(state, frame.Command);

		const uint64_t sky = SkySignatureOf(state, frame.Command, frame.Environment);
		uniforms.Outdoor.w = frame.Environment != nullptr ? 1.0f : 0.0f;
		Match(picture, uniforms, RayWatersOf(state, view), RayDoorsOf(state, view), scene, settings, sky);
		picture.Beyond = RayDoorPicture(state, view, picture.Doors);
		MatchRate(picture, uniforms, scene);
		CollectRate(state.Device, picture, double(settings.MostMilliseconds));
		CollectNoise(state.Device, picture);
		if (frame.Environment != nullptr && picture.SkySignature != sky) {
			RecordSkyShares(rays, frame.Command, frame.Environment, picture.Shares);
			dispatches += 2;
		}
		picture.SkySignature = sky;

		ReferenceState &progress = picture.Progress;
		const uint32_t measure = NextMeasure(progress, settings.SampleTarget);
		uint32_t target = progress.Samples;
		const bool arriving = Arriving(scene);
		if (!arriving && !picture.Rate.Stopped && !Converged(progress, settings)) {
			// Stops at each measurement, and stays there while its answer decides.
			if (progress.Samples < measure)
				target = measure;
			else if (settings.NoiseTarget <= 0.0f)
				target = settings.SampleTarget;
		}
		const PathTiles order = PathTiles::Of(uniforms.Size.x, uniforms.Size.y);
		if (target > progress.Samples) {
			uint64_t units = uint64_t(order.All) * settings.SamplesPerFrame;
			const bool timed = picture.Clock->Ready();
			if (!lifted) units = std::min<uint64_t>(units, timed ? picture.Rate.Tiles : UNTIMED_TILES);
			if (!lifted && timed && !picture.Rate.Ready(PiecesWaiting(picture))) units = 0;
			const uint32_t slot =
				units > 0 ? picture.Clock->Begin(frame.Command) : uint32_t(VulkanTimestamps::NO_SLOT);
			if (slot != VulkanTimestamps::NO_SLOT)
				(void)picture.Clock->Mark(frame.Command);
			else if (!lifted && timed)
				// Nothing goes unmeasured.
				units = 0;
			CountTraceLights(uniforms, scene, settings.Bounces, settings.Seed);
			const uint32_t traced = RecordTiles(
				state,
				rays,
				scene,
				picture,
				frame.Command,
				frame.Environment,
				uniforms,
				units,
				target,
				dispatches
			);
			if (slot != VulkanTimestamps::NO_SLOT) {
				(void)picture.Clock->Mark(frame.Command);
				picture.Clock->Submitted(slot);
				picture.Timed[slot] = traced;
			}
		}

		const bool measuring =
			!picture.Measuring && progress.Samples >= measure && progress.NoiseSamples < progress.Samples;
		if (measuring) {
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(frame.Command);
			const SDL_GPUTransferBufferLocation source{picture.Cleared, 0};
			const SDL_GPUBufferRegion destination{picture.Noise, 0, 16};
			gpu::UploadBuffer(copy, &source, &destination, false, "reference picture noise");
			SDL_EndGPUCopyPass(copy);
			picture.Measuring = true;
			picture.MeasuredAt = progress.Samples;
			picture.MeasuredRestart = progress.Restarts;
		}
		SDL_GPUStorageTextureReadWriteBinding image{};
		image.texture = frame.Output;
		image.cycle = true;
		SDL_GPUStorageBufferReadWriteBinding noise{};
		noise.buffer = picture.Noise;
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(frame.Command, &image, 1, &noise, 1);
		SDL_BindGPUComputePipeline(pass, rays.ResolvePipeline);
		SDL_BindGPUComputeStorageBuffers(pass, 0, &picture.Sums, 1);
		const struct {
			glm::uvec4 Size;
			glm::vec4 Values;
		} resolve{
			{uniforms.Size.x, uniforms.Size.y, progress.Samples, measuring ? 1u : 0u}, glm::vec4(DARKEST)
		};
		SDL_PushGPUComputeUniformData(frame.Command, 0, &resolve, sizeof(resolve));
		PathTiles whole = order;
		whole.Count = whole.All;
		whole.Ahead = progress.Tiles;
		DispatchTiles(frame.Command, pass, whole);
		SDL_EndGPUComputePass(pass);
		++dispatches;

		progress.Phase = Converged(progress, settings) && !arriving ? ReferencePhase::Converged
						 : picture.Rate.Stopped						? ReferencePhase::Stopped
						 : arriving									? ReferencePhase::Building
																	: ReferencePhase::Accumulating;
		if (progress.Phase == ReferencePhase::Stopped && was != ReferencePhase::Stopped)
			TellStopped(picture, scene, view);
		if (was == ReferencePhase::Building && !arriving)
			ENGINE_INFO(
				"reference picture: the scene has arrived with {} instances and {} triangles, its tree at "
				"{:.2f} "
				"times its cost when built",
				scene.Geometry.InstanceCount(),
				scene.Geometry.TriangleCount(),
				scene.Geometry.InstanceTreeWear()
			);
		if (progress.Phase == ReferencePhase::Converged && was != ReferencePhase::Converged) Tell(picture);
		return true;
	}

	namespace {
		// Puts the rays of probes in the place of the camera's.
		bool DescribeProbes(const View &view, const ProbeRays &probes, TraceUniforms &out) {
			const auto &counts = probes.Counts;
			if (probes.Row == 0 || counts[0] == 0 || counts[1] == 0 || counts[2] == 0) return false;
			if (probes.Side == 0 || probes.Side % 8 != 0 || probes.Side > 4096) return false;
			const uint64_t all = uint64_t(counts[0]) * counts[1] * counts[2];
			if (all > (uint64_t(1) << 20) || probes.Row > all) return false;
			const uint32_t rows = uint32_t((all + probes.Row - 1) / probes.Row);
			if (!DescribeTrace(view, probes.Row * probes.Side, rows * probes.Side, out)) return false;
			const auto row = [](const core::Vector3 &value, float last) {
				return glm::vec4(value.X, value.Y, value.Z, last);
			};
			out.Eye = row(probes.First, 1.0f);
			out.Right = row(probes.Across, float(probes.Side));
			out.Up = row(probes.Up, std::max(probes.SkyBeyond, 0.0f));
			out.Forward = row(probes.Along, std::max(probes.Farthest, 0.0f));
			out.Probes = {counts[0], counts[1], counts[2], probes.Row};
			for (const glm::vec4 &value : {out.Eye, out.Right, out.Up, out.Forward})
				if (!std::isfinite(glm::dot(value, value))) return false;
			return true;
		}
	}

	// `TraceReference` and `TraceProbes`, whose `probes` is null for a camera.
	static bool TraceAndWait(
		Renderer &renderer,
		const View &view,
		const ProbeRays *probes,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &asked
	) {
		RendererAccess::RequireOwningThread(renderer, "TraceReference");
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr || (probes == nullptr && view.Target == nullptr))
			return false;
		ENGINE_PROFILE_CAT("reference path trace", core::ProfileCategory::Render);
		const ReferenceSettings settings = Bounded(asked);
		SDL_GPUDevice *const device = State->Device;
		RayTraceState &rays = RaysOf(*State);
		static const core::Name PROBE_LIGHT("light-probes"), PROBE_DISTANCES("light-probe-distances");
		const core::Name node = probes == nullptr		  ? core::Name()
								: probes->Farthest > 0.0f ? PROBE_DISTANCES
														  : PROBE_LIGHT;
		ReferencePicture &picture = PictureFor(*State, view.Slot, node);
		rays.LastPicture = {view.Slot, node.Id()};
		ReferenceState &progress = picture.Progress;
		progress.Phase = ReferencePhase::Unavailable;
		TraceUniforms uniforms;
		if (!(probes != nullptr ? DescribeProbes(view, *probes, uniforms)
								: DescribeTrace(view, view.Target->Width, view.Target->Height, uniforms)) ||
			!LoadPipelines(*State, rays) || !SizePicture(device, picture, uniforms.Size.x, uniforms.Size.y))
			return false;
		RayScene &scene = SceneOf(*State, view);
		scene.Settle(*State, view);

		const uint32_t bytes = uniforms.Size.x * uniforms.Size.y * 16;
		SDL_GPUTransferBuffer *const readback = Transfer(device, bytes, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
		if (readback == nullptr) return false;
		const uint64_t pixels = uint64_t(uniforms.Size.x) * uniforms.Size.y;
		const uint32_t tiles = PathTiles::Of(uniforms.Size.x, uniforms.Size.y).All;
		// Whole samples, or as many tiles as the last submissions show there is time for.
		const uint64_t most = uint64_t(tiles) * std::clamp<uint64_t>(MOST_PATHS / pixels, 1, 4096);
		const double budget = double(settings.MostMilliseconds);
		const bool lifted = State->Pace.Lifted();
		if (picture.Rate.Stopped && !lifted) return false;
		StartClock(device, picture);
		SDL_GPUFence *fence = nullptr;
		bool sound = true;
		uint32_t target = 0, dispatches = 0;
		for (bool first = true; sound && (first || progress.Samples < target); first = false) {
			SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
			if (command == nullptr) {
				sound = false;
				break;
			}
			SubmissionRange timing(device, command, "gpu reference picture");
			if (first) {
				// Textures are scaled into the scene here, which may start it again.
				sound = scene.Upload(*State, command);
				Match(
					picture, uniforms, RayWatersOf(*State, view), RayDoorsOf(*State, view), scene, settings, 1
				);
				picture.Beyond = RayDoorPicture(*State, view, picture.Doors);
				MatchRate(picture, uniforms, scene);
				CountTraceLights(uniforms, scene, settings.Bounces, settings.Seed);
				target = progress.Samples + std::min(samples, MAXIMUM_REFERENCE_SAMPLES - progress.Samples);
			}
			uint32_t traced = 0;
			const uint32_t slot = picture.Clock->Begin(command);
			if (slot != VulkanTimestamps::NO_SLOT) (void)picture.Clock->Mark(command);
			if (sound && progress.Samples < target)
				traced = RecordTiles(
					*State,
					rays,
					scene,
					picture,
					command,
					nullptr,
					uniforms,
					lifted ? most : std::min<uint64_t>(most, picture.Rate.Tiles),
					target,
					dispatches
				);
			if (slot != VulkanTimestamps::NO_SLOT) {
				(void)picture.Clock->Mark(command);
				picture.Clock->Submitted(slot);
				picture.Timed[slot] = traced;
			}
			if (sound && progress.Samples >= target) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUBufferRegion source{picture.Sums, 0, bytes};
				const SDL_GPUTransferBufferLocation into{readback, 0};
				gpu::DownloadBuffer(copy, &source, &into, "path tracer readback");
				SDL_EndGPUCopyPass(copy);
			}
			timing.End();
			fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			if (fence == nullptr) {
				sound = false;
				break;
			}
			// One at a time, so a long trace leaves the device room for others.
			const uint64_t from = SDL_GetTicksNS();
			gpu::WaitForFences(device, true, &fence, 1, "path tracer readback");
			SDL_ReleaseGPUFence(device, fence);
			if (traced == 0) continue;
			const uint64_t took = SDL_GetTicksNS() - from;
			if (slot != VulkanTimestamps::NO_SLOT)
				CollectRate(device, picture, budget);
			else
				LearnRate(picture, double(took) / 1e6, traced, budget);
			if (lifted) continue;
			if (picture.Rate.Stopped) {
				TellStopped(picture, scene, view);
				progress.Phase = ReferencePhase::Stopped;
				gpu::ReleaseTransferBuffer(device, readback);
				return false;
			}
			if (progress.Samples < target) SDL_DelayNS(took / 4);
		}
		const auto *sums =
			sound ? static_cast<const glm::vec4 *>(SDL_MapGPUTransferBuffer(device, readback, false))
				  : nullptr;
		if (sums == nullptr) {
			picture.Signature = 0;
			gpu::ReleaseTransferBuffer(device, readback);
			return false;
		}
		rgba.assign(size_t(pixels) * 4, 0.0f);
		const double count = std::max(progress.Samples, 1u);
		double error = 0.0;
		for (size_t index = 0; index < pixels && progress.Samples > 0; ++index) {
			const glm::dvec4 mean = glm::dvec4(sums[index]) / count;
			for (int channel = 0; channel < 3; ++channel)
				rgba[index * 4 + size_t(channel)] = float(mean[channel]);
			rgba[index * 4 + 3] = 1.0f;
			// As `path-resolve.comp` measures it.
			const double bright = mean.r * 0.2126 + mean.g * 0.7152 + mean.b * 0.0722;
			const double spread = std::max(mean.a - bright * bright, 0.0) / std::max(count - 1.0, 1.0);
			error += std::min(std::sqrt(spread) / std::max(bright, double(DARKEST)), 1.0);
		}
		SDL_UnmapGPUTransferBuffer(device, readback);
		gpu::ReleaseTransferBuffer(device, readback);
		if (progress.Samples > 1) {
			progress.Noise = float(error / double(pixels));
			progress.NoiseSamples = progress.Samples;
		}
		progress.Phase =
			Converged(progress, settings) ? ReferencePhase::Converged : ReferencePhase::Accumulating;
		return true;
	}

	bool TraceReference(
		Renderer &renderer,
		const View &view,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &settings
	) {
		return TraceAndWait(renderer, view, nullptr, samples, rgba, settings);
	}

	bool TraceProbes(
		Renderer &renderer,
		const View &view,
		const ProbeRays &probes,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &settings
	) {
		return TraceAndWait(renderer, view, &probes, samples, rgba, settings);
	}

	bool TraceReference(
		Renderer &renderer, const View &view, uint32_t samples, std::vector<float> &rgba, uint32_t bounces
	) {
		ReferenceSettings settings;
		settings.Bounces = bounces;
		return TraceReference(renderer, view, samples, rgba, settings);
	}

	uint32_t ReferenceSamples(const Renderer &renderer) {
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Rays == nullptr) return 0;
		const auto found = State->Rays->Pictures.find(State->Rays->LastPicture);
		return found == State->Rays->Pictures.end() ? 0 : found->second->Progress.Samples;
	}

	ReferenceState ReferenceStateOf(const Renderer &renderer, size_t slot, core::Name node) {
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Rays == nullptr) return {};
		const auto found = State->Rays->Pictures.find(std::pair(slot, node.Id()));
		return found == State->Rays->Pictures.end() ? ReferenceState{} : found->second->Progress;
	}

	void ReleasePicture(SDL_GPUDevice *device, ReferencePicture &picture) {
		if (picture.Progress.Phase != ReferencePhase::Converged) Tell(picture);
		if (picture.Fence != nullptr) SDL_ReleaseGPUFence(device, picture.Fence);
		for (SDL_GPUBuffer *buffer : {picture.Sums, picture.Shares, picture.Noise})
			if (buffer != nullptr) gpu::ReleaseBuffer(device, buffer);
		for (SDL_GPUTransferBuffer *buffer : {picture.Cleared, picture.Readback})
			if (buffer != nullptr) gpu::ReleaseTransferBuffer(device, buffer);
		if (picture.Clock != nullptr) picture.Clock->Shutdown();
		picture = {};
	}
}
