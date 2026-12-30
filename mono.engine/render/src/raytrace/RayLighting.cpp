#include "RayLighting.hpp"

#include "RayDoors.hpp"
#include "RayWater.hpp"
#include "RendererState.hpp"
#include "TraceInputs.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/ext/scalar_constants.hpp>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>

namespace engine::render {
	namespace {
		constexpr SDL_GPUTextureFormat LIGHT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		// What is seen in glass and mirrors without noise, with three numbers more in its alpha.
		constexpr SDL_GPUTextureFormat PLAIN = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		// What `ray-signal.glsl` keeps a shadow in.
		constexpr SDL_GPUTextureFormat SHADE = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		constexpr SDL_GPUTextureFormat DISTANCE = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		constexpr uint32_t RAY_GROUP = 8;

		// `ray-lighting.glsl`'s jobs, and the program that does each.
		enum class RayJob : uint32_t {
			Shadow = 0,
			Occlusion = 1,
			Bounce = 2,
			Reflect = 3,
			Path = 4,
			Glass = 5
		};
		constexpr std::array<const char *, 6> JOB_SHADERS{
			"ray-lighting-shadow.comp",
			"ray-lighting-occlusion.comp",
			"ray-lighting-bounce.comp",
			"ray-lighting-reflect.comp",
			"ray-lighting-path.comp",
			"ray-lighting-glass.comp"
		};

		struct GuideUniforms {
			glm::ivec4 Size{0};
			glm::vec4 Values{0.0f};
		};
		struct RayLightingUniforms {
			glm::uvec4 Job{0u};
			glm::vec4 Jitter{0.0f}, Limits{0.0f}, Surface{0.0f};
		};
		struct AccumulateUniforms {
			glm::mat4 PreviousViewProjection{1.0f};
			glm::vec4 Eye{0.0f}, Right{0.0f}, Up{0.0f}, Forward{0.0f}, PreviousDepth{0.0f}, PreviousEye{0.0f};
			glm::ivec4 Size{0};
			glm::vec4 Values{0.0f}, Kind{0.0f}, Trend{0.0f};
		};
		struct FilterUniforms {
			glm::vec4 Eye{0.0f}, Right{0.0f}, Up{0.0f}, Forward{0.0f};
			glm::ivec4 Size{0};
			glm::vec4 Values{0.0f};
		};
		struct ResolveUniforms {
			glm::ivec4 Size{0}, Scales{0};
			glm::vec4 Values{0.0f}, Eye{0.0f}, Up{0.0f};
		};
		struct GlassUniforms {
			glm::ivec4 Size{0};
		};
		struct ComposeUniforms {
			glm::vec4 Right{0.0f}, Up{0.0f}, Forward{0.0f}, Background{0.0f}, Fog{0.0f};
			glm::vec4 ToSun{0.0f}, Sun{0.0f};
			glm::ivec4 Size{0};
			glm::mat4 SunProjection{1.0f};
			glm::vec4 Eye{0.0f}, Shadow{0.0f}, Viewer{0.0f}, Ambient{0.0f}, Outdoor{0.0f};
		};

		// How each answer is treated on its way out of the noise.
		struct Treatment {
			// How many deviations of the pixels around history may stray.
			float Strays = 1.5f;
			// How many deviations a neighbour's light may differ by and still count.
			float Noise = 4.0f;
			bool Reflects = false;
			// Frames averaged at most while a pixel moves over the image, of light
			// with sharp edges.
			uint32_t Moving = 32;
			// Rare bright rays bring most of the light.
			bool Rare = true;
			// The velocity is of what lies behind, so nothing says how these surfaces moved.
			bool Unfollowed = false;
		};
		// The signal of glass, past those of the drawn surfaces.
		constexpr size_t GLASS = 3;

		uint32_t SideOf(uint32_t scene, uint32_t scale) {
			return (scene + scale - 1) / scale;
		}
		size_t SizeOf(uint32_t scale) {
			return std::min<size_t>(std::countr_zero(scale), 2);
		}

		bool LoadPipelines(RendererAccess::Impl &state, RayTraceState &rays, bool paths) {
			const auto load = [&](SDL_GPUComputePipeline *&pipeline,
								  const char *name,
								  uint32_t samplers,
								  uint32_t buffers,
								  uint32_t images,
								  uint32_t uniforms) {
				if (pipeline == nullptr)
					pipeline = state.LoadComputePipeline(
						name, samplers, buffers, images, 0, RAY_GROUP, RAY_GROUP, uniforms
					);
				return pipeline != nullptr;
			};
			return LoadSkyShares(state, rays) && load(rays.GuidePipeline, "ray-guide.comp", 3, 0, 1, 1) &&
				   load(rays.AccumulatePipeline, "ray-accumulate.comp", 7, 0, 3, 1) &&
				   load(rays.FilterPipeline, "ray-filter.comp", 3, 0, 1, 1) &&
				   load(rays.AccumulateShadowPipeline, "ray-accumulate-shadow.comp", 6, 0, 2, 1) &&
				   load(rays.FilterShadowPipeline, "ray-filter-shadow.comp", 3, 0, 1, 1) &&
				   (paths ? load(rays.ComposePipeline, "path-compose.comp", 12, 0, 1, 2)
						  : load(rays.AnswerPipeline, "ray-resolve.comp", 10, 0, 3, 1));
		}

		// `ray-lighting.glsl`'s images, by their binding.
		enum RayImage : size_t {
			SUN,
			AROUND,
			MIRROR,
			SEEN,
			GUIDE,
			GLASS_LIGHT,
			GLASS_SEEN,
			GLASS_GUIDE,
			RAY_IMAGES
		};
		static_assert(RAY_IMAGES <= 8, "SDL binds no more to one compute pass");

		SDL_GPUTextureFormat FormatOf(size_t image) {
			return image == SEEN || image == GLASS_SEEN ? PLAIN : LIGHT;
		}

		// Where a job leaves its light; a path leaves some in the next one too.
		size_t ImageOf(RayJob job) {
			return job == RayJob::Shadow	? SUN
				   : job == RayJob::Reflect ? MIRROR
				   : job == RayJob::Glass	? GLASS_LIGHT
											: AROUND;
		}
		// Whether a job among those of the drawn surfaces tells what is seen in them, and so
		// writes the guide of its scale by itself.
		bool FollowsMirrors(RayJob job) {
			return job == RayJob::Reflect || job == RayJob::Path;
		}

		// Whether a job's rays go on past the first thing they meet, so that light kept by
		// place can end them.
		bool Follows(RayJob job) {
			return job != RayJob::Shadow && job != RayJob::Occlusion;
		}

		// The program that does a job, made on first use, or null.
		SDL_GPUComputePipeline *PipelineOf(RendererAccess::Impl &state, RayTraceState &rays, RayJob job) {
			SDL_GPUComputePipeline *&pipeline = rays.LightingPipelines[size_t(job)];
			if (pipeline == nullptr)
				pipeline = state.LoadComputePipeline(
					JOB_SHADERS[size_t(job)], 8, 8, RAY_IMAGES, Follows(job) ? 1 : 0, RAY_GROUP, RAY_GROUP, 4
				);
			return pipeline;
		}

		// Whether `PipelineOf` answers without a long wait.
		bool PipelineReady(const RendererAccess::Impl &state, const RayTraceState &rays, RayJob job) {
			return rays.LightingPipelines[size_t(job)] != nullptr || state.ComputeReady(
																		 {JOB_SHADERS[size_t(job)],
																		  8,
																		  8,
																		  RAY_IMAGES,
																		  Follows(job) ? 1u : 0u,
																		  RAY_GROUP,
																		  RAY_GROUP,
																		  4}
																	 );
		}

		// One compute pass over an image. Nothing is cycled: the device runs these
		// in order, and a fresh copy a pass would be a lot of memory.
		struct Pass {
			SDL_GPUCommandBuffer *Command = nullptr;
			SDL_GPUSampler *Sampler = nullptr;
			uint32_t *Dispatches = nullptr;

			template <typename Uniforms>
			bool operator()(
				SDL_GPUComputePipeline *pipeline,
				std::span<SDL_GPUTexture *const> reads,
				std::span<SDL_GPUTexture *const> writes,
				const Uniforms &uniforms,
				uint32_t width,
				uint32_t height
			) const {
				std::array<SDL_GPUStorageTextureReadWriteBinding, 3> targets{};
				for (size_t index = 0; index < writes.size(); ++index) {
					targets[index].texture = writes[index];
				}
				SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(
					Command, targets.data(), static_cast<uint32_t>(writes.size()), nullptr, 0
				);
				if (pass == nullptr) return false;
				SDL_BindGPUComputePipeline(pass, pipeline);
				std::array<SDL_GPUTextureSamplerBinding, 12> images{};
				for (size_t index = 0; index < reads.size(); ++index)
					images[index] = {reads[index], Sampler};
				SDL_BindGPUComputeSamplers(pass, 0, images.data(), static_cast<uint32_t>(reads.size()));
				SDL_PushGPUComputeUniformData(Command, 0, &uniforms, sizeof(uniforms));
				SDL_DispatchGPUCompute(
					pass, (width + RAY_GROUP - 1) / RAY_GROUP, (height + RAY_GROUP - 1) / RAY_GROUP, 1
				);
				SDL_EndGPUComputePass(pass);
				++*Dispatches;
				return true;
			}
		};

		SDL_GPUBuffer *SharesOf(RendererAccess::Impl &state, RayLightingImages &images) {
			if (images.Shares != nullptr) return images.Shares;
			SDL_GPUBufferCreateInfo info{};
			info.size = SKY_SHARE_BYTES;
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			images.SkySignature = 0;
			return images.Shares = gpu::CreateBuffer(state.Device, &info);
		}
	}

	namespace {
		// Traces and denoises every question into `images`.
		//
		// @param scales Filled with each signal's scale, zero for one not asked.
		bool Trace(
			RendererAccess::Impl &state,
			const View &view,
			TemporalView &temporal,
			const RayLightingSettings &settings,
			const RayLightingFrame &frame,
			RayLightingImages &images,
			TraceUniforms trace,
			std::array<uint32_t, 4> &scales,
			uint32_t &dispatches
		) {
			RayTraceState &rays = RaysOf(state);
			RayScene &scene = RaySceneFor(state, view, RayUse::Light);
			const scene::Viewer viewer = view.SeenFrom();
			scene.Thin(
				settings.Thinning,
				view.Slot,
				{viewer.Position.X, viewer.Position.Y, viewer.Position.Z},
				float(frame.Height) * 0.5f * viewer.Zoom
			);
			scene.MeetGround({});
			// Rays rest by how small a pixel's surface is, which with parallel rays is the
			// same all over the picture.
			float resting = settings.Rests;
			if (viewer.Back > 0.0f && resting > 0.0f)
				resting = viewer.Back * viewer.DetailScale() > resting ? 1e-6f : 0.0f;
			scene.Sync(state, view, {});
			if (!scene.Upload(state, frame.Command)) return false;
			scene.AskMeans(state, frame.Command);
			// A world still on its way in is worth drawing again for.
			if (scene.Working()) temporal.Settle = std::max(temporal.Settle, 8u);
			TemporalResources &pool = *state.Temporal;
			SDL_GPUBuffer *const shares = SharesOf(state, images);
			if (shares == nullptr) return false;
			const uint64_t sky = SkySignatureOf(state, frame.Command, frame.Environment);
			if (frame.Environment != nullptr && images.SkySignature != sky) {
				RecordSkyShares(rays, frame.Command, frame.Environment, shares);
				dispatches += 2;
			}
			images.SkySignature = sky;

			// What is asked, and into which signal.
			struct Question {
				RayJob Job;
				RayEffect Effect;
				Treatment Treated;
				size_t Signal;
				// The traced image's size.
				uint32_t Width = 0, Height = 0;
			};
			std::array<Question, 4> questions{};
			size_t asked = 0;
			// At night, or in a hall without one, nobody sees what the sun's shadow would be.
			const bool sunlit = std::max({trace.Sun.r, trace.Sun.g, trace.Sun.b}) > 0.0f;
			if (settings.Paths) {
				questions[asked++] = {RayJob::Path, settings.Indirect, {3.0f, 4.0f, false, 64}, 0};
				questions[asked++] = {RayJob::Path, settings.Indirect, {2.0f, 4.0f, true, 8}, 1};
				if (sunlit) questions[asked++] = {RayJob::Shadow, {1, 1}, {1.25f, 4.0f, false, 6, false}, 2};
			} else {
				if (settings.Shadows.Scale > 0 && sunlit)
					questions[asked++] = {
						RayJob::Shadow, settings.Shadows, {1.25f, 4.0f, false, 6, false}, 0
					};
				if (settings.Indirect.Scale > 0)
					questions[asked++] = {
						settings.Gathers == RayIndirect::Bounce ? RayJob::Bounce : RayJob::Occlusion,
						settings.Indirect,
						{3.0f, 4.0f, false, 64},
						1
					};
				if (settings.Reflections.Scale > 0)
					questions[asked++] = {RayJob::Reflect, settings.Reflections, {2.0f, 4.0f, true, 8}, 2};
			}

			if (settings.Refraction.Scale > 0 && (frame.Glass != nullptr || frame.Doorways))
				questions[asked++] = {
					RayJob::Glass, settings.Refraction, {2.0f, 4.0f, true, 8, true, true}, GLASS
				};

			const bool goesOn =
				std::ranges::any_of(std::span(questions).first(asked), [](const Question &one) {
					return Follows(one.Job);
				});
			const bool caches = settings.Caches && goesOn;

			// Their programs take seconds to compile with a cold cache. Until all are there the
			// rasteriser lights the frames, or `path-compose.comp` by itself, and none is asked for
			// only once another has come.
			bool ready = !caches || RayCacheReady(state);
			for (const Question &question : std::span(questions).first(asked))
				ready = PipelineReady(state, rays, question.Job) && ready;
			if (!ready) return false;

			for (const Question &question : std::span(questions).first(asked))
				scales[question.Signal] = question.Effect.Scale;
			// Each signal goes on by itself, so that glass coming into view or a sun that rises
			// takes nothing from what is known of the rest.
			std::array<bool, 4> follows{};
			for (size_t signal = 0; signal < follows.size(); ++signal)
				follows[signal] = temporal.Ready && images.KeptPhase + 1 == temporal.Phase &&
								  scales[signal] > 0 && images.Scales[signal] == scales[signal];
			images.Scales = scales;
			images.KeptPhase = temporal.Phase;
			images.Newest ^= 1;
			const size_t now = images.Newest, before = 1 - now;

			SDL_GPUSampler *const nearest = state.Textures.PixelSampler();
			const Pass run{frame.Command, nearest, &dispatches};
			std::array<bool, 3> guided{};
			SDL_GPUTexture *const nothing = state.FallbackTexture;

			// The rows the shaders share, before the traced size replaces the scene's.
			CountTraceLights(trace, scene, settings.Bounces, settings.Seed);
			trace.Values.y = 1.0f;
			trace.Size.z = temporal.Phase;
			trace.Outdoor.w = frame.Environment != nullptr ? 1.0f : 0.0f;
			const float radius = glm::radians(std::clamp(settings.SunSize, 0.0f, 90.0f) * 0.5f);
			trace.ToSun.w = std::tan(radius);
			const RayWaters waters = RayWatersOf(state, view);
			scene.WaterBodies = waters.Counts.x;
			const RayDoors doors = RayDoorsOf(state, view);
			scene.Doors = doors.Counts.x;
			// Light that is bounced comes through a mouth by itself.
			if (settings.Paths || (settings.Indirect.Scale > 0 && settings.Gathers == RayIndirect::Bounce))
				temporal.DoorsLit = doors.Counts.y;
			temporal.Doorways.Pairs = doors.Counts.y;

			if (goesOn) {
				frame.Enter(RayPart::Cache);
				if (!PrepareRayCache(state, scene, frame.Command, trace, images.Cache, caches, dispatches))
					return false;
			}

			// Where the rays leave what they found, by `ImageOf`. Light goes where its blur will
			// put this frame's: nothing else is there until its rays are averaged.
			std::array<SDL_GPUTexture *, RAY_IMAGES> found{};
			const auto guidesOf = [&images](const Question &question) -> std::array<TemporalImage, 2> & {
				return question.Job == RayJob::Glass ? images.GlassGuides
													 : images.Sizes[SizeOf(question.Effect.Scale)].Guides;
			};
			frame.Enter(RayPart::Trace);
			for (Question &question : std::span(questions).first(asked)) {
				const uint32_t scale = question.Effect.Scale;
				const uint32_t width = question.Width = SideOf(frame.Width, scale);
				const uint32_t height = question.Height = SideOf(frame.Height, scale);
				RayLightingImages::Signal &signal = images.Signals[question.Signal];
				RayLightingImages::Size &shared = images.Sizes[SizeOf(scale)];
				auto &guide = guidesOf(question);
				const bool shade = question.Job == RayJob::Shadow, paths = question.Job == RayJob::Path;
				for (TemporalImage *image : {&guide[0], &guide[1]})
					if (!pool.Ensure(*image, width, height, LIGHT)) return false;
				for (TemporalImage *image :
					 {&shared.Work[shade],
					  &signal.Light[0],
					  &signal.Light[1],
					  &signal.Moments[0],
					  &signal.Moments[1]})
					if (!pool.Ensure(*image, width, height, shade ? SHADE : LIGHT)) return false;
				if (!shade && !question.Treated.Reflects)
					for (TemporalImage &image : signal.Trends)
						if (!pool.Ensure(image, width, height, LIGHT)) return false;
				// A shadow is kept in less than its rays bring.
				if (shade && !pool.Ensure(images.Shade, width, height, LIGHT)) return false;
				if (question.Job == RayJob::Glass) {
					if (!pool.Ensure(images.GlassPlain, width, height, PLAIN)) return false;
					found[GLASS_LIGHT] = signal.Light[now].Texture;
					found[GLASS_SEEN] = images.GlassPlain.Texture;
					found[GLASS_GUIDE] = guide[now].Texture;
					continue;
				}
				found[ImageOf(question.Job) + (paths ? question.Signal : 0)] =
					shade ? images.Shade.Texture : signal.Light[now].Texture;

				if (FollowsMirrors(question.Job)) {
					if (!pool.Ensure(images.MirrorPlain, width, height, PLAIN)) return false;
					found[SEEN] = images.MirrorPlain.Texture;
					found[GUIDE] = guide[now].Texture;
					guided[SizeOf(scale)] = true;
				}
			}
			for (const Question &question : std::span(questions).first(asked)) {
				const uint32_t scale = question.Effect.Scale, width = question.Width,
							   height = question.Height;
				if (question.Job != RayJob::Glass && !guided[SizeOf(scale)]) {
					guided[SizeOf(scale)] = true;
					const std::array reads{frame.Depth, frame.Normal, frame.Material};
					if (!run(
							rays.GuidePipeline,
							reads,
							std::array{guidesOf(question)[now].Texture},
							GuideUniforms{
								{int(width), int(height), int(frame.Width), int(frame.Height)},
								{float(scale), frame.Far, 0.0f, 0.0f}
							},
							width,
							height
						))
						return false;
				}
			}
			for (size_t image = 0; image < images.Unused.size() && asked > 0; ++image)
				if (!pool.Ensure(images.Unused[image], RAY_GROUP, RAY_GROUP, FormatOf(image))) return false;
			// The rays of all questions, in one pass. Each job writes images of its own
			// and reads none of them, so nothing waits: a job's last slow rays run beside the
			// next job's.
			const auto traceAll = [&](std::span<const Question> traced) {
				std::array<SDL_GPUStorageTextureReadWriteBinding, RAY_IMAGES> writes{};
				static_assert(std::tuple_size_v<decltype(images.Unused)> == RAY_IMAGES);
				for (size_t image = 0; image < writes.size(); ++image)
					writes[image].texture = found[image] ? found[image] : images.Unused[image].Texture;
				std::array<SDL_GPUComputePipeline *, 4> programs{};
				for (size_t index = 0; index < traced.size(); ++index)
					if ((programs[index] = PipelineOf(state, rays, traced[index].Job)) == nullptr)
						return false;
				const SDL_GPUTextureSamplerBinding beyond{
					RayDoorPicture(state, view, doors), state.Textures.Sampler()
				};
				const std::array<SDL_GPUTextureSamplerBinding, 8> reads{
					SDL_GPUTextureSamplerBinding{scene.Colours.Texture, rays.Sampler},
					SDL_GPUTextureSamplerBinding{scene.Data.Texture, rays.Sampler},
					SDL_GPUTextureSamplerBinding{
						frame.Environment != nullptr ? frame.Environment : state.Textures.Default(),
						rays.Sampler
					},
					SDL_GPUTextureSamplerBinding{frame.Depth, nearest},
					SDL_GPUTextureSamplerBinding{frame.Normal, nearest},
					SDL_GPUTextureSamplerBinding{frame.Material, nearest},
					SDL_GPUTextureSamplerBinding{frame.Albedo, nearest},
					beyond,
				};
				SDL_GPUBuffer *const lights[] = {scene.LightRows.Handle, shares};
				SDL_GPUStorageBufferReadWriteBinding cells{};
				cells.buffer = images.Cache.Cells;
				SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(
					frame.Command, writes.data(), uint32_t(writes.size()), &cells, goesOn ? 1 : 0
				);
				if (pass == nullptr) return false;
				const auto bind = [&](std::span<const SDL_GPUTextureSamplerBinding> samplers) {
					SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), uint32_t(samplers.size()));
					scene.Bind(pass);
					SDL_BindGPUComputeStorageBuffers(pass, 6, lights, uint32_t(std::size(lights)));
				};
				SDL_PushGPUComputeUniformData(frame.Command, RAY_WATER_BLOCK, &waters, sizeof(waters));
				SDL_PushGPUComputeUniformData(frame.Command, RAY_DOOR_BLOCK, &doors, sizeof(doors));
				if (caches) {
					// The surfaces' colours are the one image it has no use for.
					std::array<SDL_GPUTextureSamplerBinding, 7> fewer;
					std::copy_n(reads.begin(), 6, fewer.begin());
					fewer[6] = beyond;
					bind(fewer);
					FillRayCache(
						rays,
						frame.Command,
						pass,
						{frame.Width, frame.Height, frame.Far, {temporal.Jitter.x, temporal.Jitter.y}},
						trace,
						images.Cache,
						dispatches
					);
				}
				// Glass, mirrors and bounced light first: their paths are the longest, and the
				// sun's short rays fill the device beside the last of them.
				for (size_t index = traced.size(); index-- > 0;) {
					const Question &question = traced[index];
					// A path writes both of its signals in one go.
					if (question.Job == RayJob::Path && question.Signal != 0) continue;
					const uint32_t scale = question.Effect.Scale;
					const uint32_t width = question.Width, height = question.Height;
					// A shadow keeps its edges, and a quarter's rays are few already.
					const bool rests = question.Job != RayJob::Shadow && scale < 4;
					SDL_BindGPUComputePipeline(pass, programs[index]);
					bind(reads);
					TraceUniforms sized = trace;
					sized.Size.x = width;
					sized.Size.y = height;
					sized.Counts.x = question.Effect.Rays;
					SDL_PushGPUComputeUniformData(frame.Command, 0, &sized, sizeof(sized));
					const RayLightingUniforms job{
						{(caches ? 2u : 0u) | (frame.Doorways ? 4u : 0u), scale, frame.Width, frame.Height},
						{temporal.Jitter.x,
						 temporal.Jitter.y,
						 frame.Far,
						 2.0f * glm::length(glm::vec3(trace.Up)) / float(frame.Height)},
						{settings.OcclusionReach,
						 settings.BrightestRay,
						 question.Job == RayJob::Bounce ? float(settings.Steps) : 0.0f,
						 settings.Reach},
						{settings.RoughestReflection, rests ? resting : 0.0f, frame.PlantsMapped}
					};
					SDL_PushGPUComputeUniformData(frame.Command, 1, &job, sizeof(job));
					SDL_DispatchGPUCompute(
						pass, (width + RAY_GROUP - 1) / RAY_GROUP, (height + RAY_GROUP - 1) / RAY_GROUP, 1
					);
					++dispatches;
				}
				SDL_EndGPUComputePass(pass);
				return true;
			};
			if (asked > 0 && !traceAll(std::span(questions).first(asked))) return false;

			frame.Enter(RayPart::Denoise);
			for (const Question &question : std::span(questions).first(asked)) {
				const uint32_t scale = question.Effect.Scale;
				const uint32_t width = question.Width, height = question.Height;
				const bool shade = question.Job == RayJob::Shadow;
				const bool trends = !shade && !question.Treated.Reflects;
				const bool history = follows[question.Signal];
				RayLightingImages::Signal &signal = images.Signals[question.Signal];
				RayLightingImages::Size &shared = images.Sizes[SizeOf(scale)];
				auto &guide = guidesOf(question);
				TemporalImage &work = shared.Work[shade];
				const glm::ivec4 sizes(int(width), int(height), int(frame.Width), int(frame.Height));
				const core::Vector3 look = temporal.PreviousCamera.LookVector();
				const core::Vector3 stood = temporal.PreviousCamera.Position;
				const float reflects = question.Treated.Reflects ? 1.0f : 0.0f;
				const AccumulateUniforms accumulate{
					temporal.PreviousViewProjection,
					trace.Eye,
					trace.Right,
					trace.Up,
					trace.Forward,
					{look.X, look.Y, look.Z, -look.Dot(stood)},
					{stood.X, stood.Y, stood.Z, 0.0f},
					sizes,
					{float(scale), history ? 1.0f : 0.0f, float(settings.Frames), question.Treated.Strays},
					{reflects,
					 float(std::min(question.Treated.Moving, settings.Frames)),
					 // A thing that may have moved unseen is trusted for less.
					 question.Treated.Unfollowed ? float(std::min(settings.Frames, 16u))
												 : float(std::min(settings.Frames * 4, 256u)),
					 question.Treated.Rare ? 1.0f : 0.0f},
					{trends ? 1.0f : 0.0f, question.Treated.Unfollowed ? 1.0f : 0.0f, 0.0f, 0.0f}
				};
				const std::array reads{
					shade ? images.Shade.Texture : signal.Light[now].Texture,
					guide[now].Texture,
					history ? guide[before].Texture : nothing,
					frame.Velocity,
					history ? signal.Light[before].Texture : nothing,
					history ? signal.Moments[before].Texture : nothing,
					history && trends ? signal.Trends[before].Texture : nothing
				};
				const std::array writes{
					work.Texture,
					signal.Moments[now].Texture,
					trends ? signal.Trends[now].Texture : images.Unused[0].Texture
				};
				if (!run(
						shade ? rays.AccumulateShadowPipeline : rays.AccumulatePipeline,
						std::span(reads).first(shade ? 6 : 7),
						std::span(writes).first(shade ? 2 : 3),
						accumulate,
						width,
						height
					))
					return false;

				// The first pass's result is also what the next frame goes on from: a
				// little blur each frame spreads what little is known. The others take
				// turns so that the last ends in the half nothing goes on from any more.
				const uint32_t passes = std::max(settings.Passes, 1u);
				const auto targetOf = [&](uint32_t pass) {
					return pass == 0					  ? signal.Light[now].Texture
						   : (passes - 1 - pass) % 2 == 0 ? signal.Light[before].Texture
														  : work.Texture;
				};
				SDL_GPUTexture *source = work.Texture;
				// Half the blur of the sun's edge, in traced pixels.
				const float blurs =
					shade ? radius * float(height) / (2.0f * glm::length(glm::vec3(trace.Up))) : -1.0f;
				for (uint32_t pass = 0; pass < passes; ++pass) {
					const FilterUniforms filter{
						trace.Eye,
						trace.Right,
						trace.Up,
						trace.Forward,
						{int(width), int(height), 1 << pass, 0},
						{question.Treated.Noise, reflects, blurs, 0.0f}
					};
					if (!run(
							shade ? rays.FilterShadowPipeline : rays.FilterPipeline,
							std::array{source, guide[now].Texture, signal.Moments[now].Texture},
							std::array{targetOf(pass)},
							filter,
							width,
							height
						))
						return false;
					source = targetOf(pass);
				}
				signal.Result = source;
			}
			return true;
		}
	}

	bool RecordRayLighting(
		RendererAccess::Impl &state,
		const View &view,
		TemporalView &temporal,
		const RayLightingSettings &settings,
		const RayLightingFrame &frame,
		uint32_t &dispatches
	) {
		ENGINE_PROFILE_CAT("ray lighting", core::ProfileCategory::Render);
		RayTraceState &rays = RaysOf(state);
		if (!LoadPipelines(state, rays, settings.Paths)) return false;
		std::shared_ptr<RayLightingImages> &held = temporal.Rays[frame.Node.Id()];
		if (held == nullptr) held = std::make_shared<RayLightingImages>();
		RayLightingImages &images = *held;

		// The outputs are written whatever happens: with nothing traced they say
		// so, and the rasteriser's own light stands.
		TraceUniforms trace;
		std::array<uint32_t, 4> scales{};
		temporal.GlassDepth = nullptr;
		temporal.DoorsLit = 0;
		temporal.Doorways = {};
		const bool traced = DescribeTrace(view, frame.Width, frame.Height, trace) &&
							Trace(state, view, temporal, settings, frame, images, trace, scales, dispatches);
		if (!traced) scales = {};
		// Also while a dark sun sends no rays, so that its maps need not be drawn for one frame
		// when it rises.
		temporal.SunTraced =
			traced && (settings.Paths || settings.Shadows.Scale > 0) && settings.Reach == 0.0f;
		frame.Enter(RayPart::Resolve);
		const Pass run{frame.Command, state.Textures.PixelSampler(), &dispatches};
		SDL_GPUTexture *const nothing = state.FallbackTexture;
		const size_t now = images.Newest;
		const auto signalOf = [&](size_t index) {
			return scales[index] > 0 ? images.Signals[index].Result : nothing;
		};
		const auto guideOf = [&](size_t index) {
			return scales[index] > 0 ? images.Sizes[SizeOf(scales[index])].Guides[now].Texture : nothing;
		};
		if (frame.Doorways && scales[GLASS] > 0) {
			auto &doorways = temporal.Doorways;
			doorways.Light = images.Signals[GLASS].Result;
			doorways.Guide = images.GlassGuides[now].Texture;
			doorways.Plain = images.GlassPlain.Texture;
			doorways.Moments = images.Signals[GLASS].Moments[now].Texture;
			doorways.Scale = scales[GLASS];
		}
		if (frame.Glass != nullptr) {
			SDL_GPUComputePipeline *&pipeline = rays.GlassPipeline;
			if (pipeline == nullptr)
				pipeline =
					state.LoadComputePipeline("ray-glass-resolve.comp", 3, 0, 1, 0, RAY_GROUP, RAY_GROUP, 1);
			if (pipeline == nullptr ||
				!run(
					pipeline,
					std::array{
						signalOf(GLASS),
						scales[GLASS] > 0 ? images.GlassGuides[now].Texture : nothing,
						scales[GLASS] > 0 ? images.GlassPlain.Texture : nothing
					},
					std::array{frame.Glass},
					GlassUniforms{{int(frame.Width), int(frame.Height), int(scales[GLASS]), 0}},
					frame.Width,
					frame.Height
				))
				return false;
			if (scales[GLASS] > 0 && view.Lighting.WormholeCount > 0) {
				if (rays.GlassDepthPipeline == nullptr)
					rays.GlassDepthPipeline = state.LoadComputePipeline(
						"ray-glass-depth.comp", 2, 0, 1, 0, RAY_GROUP, RAY_GROUP, 1
					);
				if (rays.GlassDepthPipeline == nullptr ||
					!state.Temporal->Ensure(images.GlassDepth, frame.Width, frame.Height, DISTANCE) ||
					!run(
						rays.GlassDepthPipeline,
						std::array{frame.Depth, images.GlassGuides[now].Texture},
						std::array{images.GlassDepth.Texture},
						GlassUniforms{{int(frame.Width), int(frame.Height), int(scales[GLASS]), 0}},
						frame.Width,
						frame.Height
					))
					return false;
				temporal.GlassDepth = images.GlassDepth.Texture;
			}
		}
		if (settings.Paths) {
			const scene::Viewer viewer = view.SeenFrom();
			const ComposeUniforms compose{
				trace.Right,
				trace.Up,
				trace.Forward,
				{frame.Background.r, frame.Background.g, frame.Background.b, frame.Far},
				frame.Fog,
				trace.ToSun,
				!traced || scales[2] > 0 ? trace.Sun : glm::vec4(0.0f),
				{int(frame.Width), int(frame.Height), int(std::max(scales[0], 1u)), traced ? 1 : 0},
				frame.SunProjection,
				trace.Eye,
				{frame.SunNear != nullptr ? 1.0f : 0.0f,
				 frame.SunTexel,
				 frame.PlantsMapped.y,
				 frame.PlantsMapped.x},
				{viewer.Position.X, viewer.Position.Y, viewer.Position.Z, 1.0f},
				trace.Ambient,
				trace.Outdoor
			};
			SDL_PushGPUComputeUniformData(frame.Command, 1, &state.Beams, sizeof(state.Beams));
			return run(
				rays.ComposePipeline,
				std::array{
					frame.Depth,
					frame.Normal,
					frame.Material,
					frame.Albedo,
					frame.Emissive,
					signalOf(0),
					signalOf(1),
					guideOf(0),
					signalOf(2),
					frame.SunNear != nullptr ? frame.SunNear : nothing,
					frame.SunFar != nullptr ? frame.SunFar : nothing,
					scales[1] > 0 ? images.MirrorPlain.Texture : nothing
				},
				std::array{frame.Lit},
				compose,
				frame.Width,
				frame.Height
			);
		}
		const ResolveUniforms resolve{
			{int(frame.Width), int(frame.Height), int(settings.Gathers), 0},
			{int(scales[0]), int(scales[1]), int(scales[2]), 0},
			{frame.Far, settings.Reach * 0.8f, settings.Reach, settings.RoughestReflection},
			trace.Eye,
			trace.Up
		};
		return run(
			rays.AnswerPipeline,
			std::array{
				frame.Depth,
				frame.Normal,
				frame.Material,
				signalOf(0),
				guideOf(0),
				signalOf(1),
				guideOf(1),
				signalOf(2),
				guideOf(2),
				scales[2] > 0 ? images.MirrorPlain.Texture : nothing
			},
			std::array{frame.Visibility, frame.Bounce, frame.Reflections},
			resolve,
			frame.Width,
			frame.Height
		);
	}

	namespace {
		// Every image a node keeps, `Images` const or not.
		template <typename Images, typename Visit> void EachImage(Images &images, Visit &&visit) {
			for (auto &signal : images.Signals)
				for (auto *pair : {&signal.Light, &signal.Moments, &signal.Trends})
					for (auto &image : *pair)
						visit(image);
			for (auto &size : images.Sizes)
				for (auto *pair : {&size.Guides, &size.Work})
					for (auto &image : *pair)
						visit(image);
			for (auto &image : images.GlassGuides)
				visit(image);
			visit(images.GlassPlain);
			visit(images.MirrorPlain);
			visit(images.GlassDepth);
			visit(images.Shade);
			for (auto &image : images.Unused)
				visit(image);
		}
	}

	uint64_t RayLightingBytes(const RayLightingImages &images) {
		uint64_t bytes = 0;
		EachImage(images, [&bytes](const TemporalImage &image) {
			if (image.Texture != nullptr)
				bytes += uint64_t(image.Width) * image.Height *
						 (image.Format == SHADE || image.Format == DISTANCE ? 4
						  : image.Format == PLAIN							? 16
																			: 8);
		});
		return bytes;
	}

	void ReleaseRayLighting(SDL_GPUDevice *device, RayLightingImages &images) {
		EachImage(images, [device](TemporalImage &image) {
			if (image.Texture != nullptr) gpu::ReleaseTexture(device, image.Texture);
		});
		if (images.Shares != nullptr) gpu::ReleaseBuffer(device, images.Shares);
		ReleaseRayCache(device, images.Cache);
		images = {};
	}
}
