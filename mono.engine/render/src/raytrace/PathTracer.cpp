#include "raytrace/PathTracer.hpp"

#include "RayScene.hpp"
#include "ReferencePicture.hpp"
#include "RendererState.hpp"
#include "TraceInputs.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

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
				rays.TracePipeline = state.LoadComputePipeline("path-trace.comp", 3, 8, 0, 1, 8, 8);
			if (rays.ResolvePipeline == nullptr)
				rays.ResolvePipeline = state.LoadComputePipeline("path-resolve.comp", 0, 1, 1, 1, 8, 8);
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
			const RayScene &scene,
			const ReferenceSettings &settings,
			uint64_t sky
		) {
			uint64_t signature = MixTrace(MixTrace(MixTrace(0, uniforms.Size.x), uniforms.Size.y), sky);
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
			signature = MixTrace(MixTrace(signature, scene.Serial), scene.Revision());
			signature = MixTrace(MixTrace(signature, settings.Bounces), settings.Seed) | 1;
			if (signature == picture.Signature) return;
			if (picture.Progress.Samples > 0) ++picture.Progress.Restarts;
			picture.Signature = signature;
			picture.Progress.Samples = picture.Progress.NoiseSamples = 0;
			picture.Progress.Noise = 1.0f;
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

		ReferenceSettings Bounded(ReferenceSettings settings) {
			settings.SamplesPerFrame =
				std::clamp(settings.SamplesPerFrame, 1u, MAXIMUM_REFERENCE_SAMPLES_PER_FRAME);
			settings.Bounces = std::min(settings.Bounces, MAXIMUM_REFERENCE_BOUNCES);
			settings.SampleTarget = std::clamp(settings.SampleTarget, 1u, MAXIMUM_REFERENCE_SAMPLES);
			if (!std::isfinite(settings.NoiseTarget) || settings.NoiseTarget < 0.0f)
				settings.NoiseTarget = 0.0f;
			return settings;
		}

		// Traces `uniforms.Counts.x` more samples into the sums.
		void RecordTrace(
			RendererAccess::Impl &state,
			RayTraceState &rays,
			const RayScene &scene,
			const ReferencePicture &picture,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *sky,
			const TraceUniforms &uniforms
		) {
			SDL_GPUStorageBufferReadWriteBinding write{};
			write.buffer = picture.Sums;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &write, 1);
			SDL_BindGPUComputePipeline(pass, rays.TracePipeline);
			const SDL_GPUTextureSamplerBinding images[] = {
				{scene.Colours.Texture, rays.Sampler},
				{scene.Data.Texture, rays.Sampler},
				{sky != nullptr ? sky : state.Textures.Default(), rays.Sampler},
			};
			SDL_BindGPUComputeSamplers(pass, 0, images, uint32_t(std::size(images)));
			scene.Bind(pass);
			SDL_GPUBuffer *const lights[] = {scene.LightRows.Handle, picture.Shares};
			SDL_BindGPUComputeStorageBuffers(pass, 6, lights, uint32_t(std::size(lights)));
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(pass, (uniforms.Size.x + 7) / 8, (uniforms.Size.y + 7) / 8, 1);
			SDL_EndGPUComputePass(pass);
		}

		// Takes a measurement that has arrived, or sends for one a past frame made.
		void CollectNoise(SDL_GPUDevice *device, ReferencePicture &picture) {
			if (!picture.Measuring) return;
			if (picture.Fence == nullptr) {
				SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
				if (command == nullptr) return;
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUBufferRegion source{picture.Noise, 0, 8};
				const SDL_GPUTransferBufferLocation into{picture.Readback, 0};
				gpu::DownloadBuffer(copy, &source, &into, "reference picture noise");
				SDL_EndGPUCopyPass(copy);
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
		picture.Progress.Phase = ReferencePhase::Unavailable;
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
		Match(picture, uniforms, scene, settings, sky);
		CollectNoise(state.Device, picture);
		if (frame.Environment != nullptr && picture.SkySignature != sky) {
			RecordSkyShares(rays, frame.Command, frame.Environment, picture.Shares);
			dispatches += 2;
		}
		picture.SkySignature = sky;

		ReferenceState &progress = picture.Progress;
		const uint32_t measure = NextMeasure(progress, settings.SampleTarget);
		uint32_t samples = 0;
		if (!Converged(progress, settings)) {
			samples = std::min(settings.SamplesPerFrame, settings.SampleTarget - progress.Samples);
			// Stops at each measurement, and stays there while its answer decides.
			if (progress.Samples < measure)
				samples = std::min(samples, measure - progress.Samples);
			else if (settings.NoiseTarget > 0.0f)
				samples = 0;
		}
		if (samples > 0) {
			CountTraceLights(uniforms, scene, settings.Bounces, settings.Seed);
			uniforms.Size.z = progress.Samples;
			uniforms.Counts.x = samples;
			RecordTrace(state, rays, scene, picture, frame.Command, frame.Environment, uniforms);
			progress.Samples += samples;
			++dispatches;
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
		SDL_DispatchGPUCompute(pass, (uniforms.Size.x + 7) / 8, (uniforms.Size.y + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		++dispatches;

		progress.Phase = scene.Working()				 ? ReferencePhase::Building
						 : Converged(progress, settings) ? ReferencePhase::Converged
														 : ReferencePhase::Accumulating;
		return true;
	}

	bool TraceReference(
		Renderer &renderer,
		const View &view,
		uint32_t samples,
		std::vector<float> &rgba,
		const ReferenceSettings &asked
	) {
		RendererAccess::RequireOwningThread(renderer, "TraceReference");
		auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr || view.Target == nullptr) return false;
		ENGINE_PROFILE_CAT("reference path trace", core::ProfileCategory::Render);
		const ReferenceSettings settings = Bounded(asked);
		SDL_GPUDevice *const device = State->Device;
		RayTraceState &rays = RaysOf(*State);
		ReferencePicture &picture = PictureFor(*State, view.Slot, {});
		rays.LastPicture = {view.Slot, core::Name().Id()};
		ReferenceState &progress = picture.Progress;
		progress.Phase = ReferencePhase::Unavailable;
		TraceUniforms uniforms;
		if (!DescribeTrace(view, view.Target->Width, view.Target->Height, uniforms) ||
			!LoadPipelines(*State, rays) || !SizePicture(device, picture, uniforms.Size.x, uniforms.Size.y))
			return false;
		RayScene &scene = SceneOf(*State, view);
		scene.Settle(*State, view);

		const uint32_t bytes = uniforms.Size.x * uniforms.Size.y * 16;
		SDL_GPUTransferBuffer *const readback = Transfer(device, bytes, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
		if (readback == nullptr) return false;
		const uint64_t pixels = uint64_t(uniforms.Size.x) * uniforms.Size.y;
		const uint32_t most = uint32_t(std::clamp<uint64_t>(MOST_PATHS / pixels, 1, 4096));
		SDL_GPUFence *fence = nullptr;
		bool sound = true;
		uint32_t left = 0;
		for (bool first = true; sound && (first || left > 0); first = false) {
			SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
			if (command == nullptr) {
				sound = false;
				break;
			}
			if (first) {
				// Textures are scaled into the scene here, which may start it again.
				sound = scene.Upload(*State, command);
				Match(picture, uniforms, scene, settings, 1);
				CountTraceLights(uniforms, scene, settings.Bounces, settings.Seed);
				left = std::min(samples, MAXIMUM_REFERENCE_SAMPLES - progress.Samples);
			}
			if (sound && left > 0) {
				uniforms.Size.z = progress.Samples;
				uniforms.Counts.x = std::min(left, most);
				RecordTrace(*State, rays, scene, picture, command, nullptr, uniforms);
				progress.Samples += uniforms.Counts.x;
				left -= uniforms.Counts.x;
			}
			if (sound && left == 0) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUBufferRegion source{picture.Sums, 0, bytes};
				const SDL_GPUTransferBufferLocation into{readback, 0};
				gpu::DownloadBuffer(copy, &source, &into, "path tracer readback");
				SDL_EndGPUCopyPass(copy);
			}
			fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			if (fence == nullptr) {
				sound = false;
				break;
			}
			// One at a time, so a long trace leaves the device room for others.
			gpu::WaitForFences(device, true, &fence, 1, "path tracer readback");
			SDL_ReleaseGPUFence(device, fence);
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
		if (picture.Fence != nullptr) SDL_ReleaseGPUFence(device, picture.Fence);
		for (SDL_GPUBuffer *buffer : {picture.Sums, picture.Shares, picture.Noise})
			if (buffer != nullptr) gpu::ReleaseBuffer(device, buffer);
		for (SDL_GPUTransferBuffer *buffer : {picture.Cleared, picture.Readback})
			if (buffer != nullptr) gpu::ReleaseTransferBuffer(device, buffer);
		picture = {};
	}
}
