// The `rain-exposure` and `surface-wetness` nodes. See `weather/RainGpu.hpp`.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "nodes/LampCasters.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "terrain/TerrainDevice.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		// What `wetness-uv.frag` reads.
		struct UnwrapInputs {
			std::array<glm::vec4, 3> RainMap{};
			glm::vec4 Rain{};
			glm::vec4 RainState{};
			std::array<glm::vec4, WETNESS_STROKES_PER_FRAME * 2> Strokes{};
			glm::uvec4 Count{};
		};

		// What `wetness-update.comp` reads.
		struct StepUniforms {
			glm::vec4 Rates{};
			glm::vec4 Timing{};
			glm::uvec4 Size{};
		};

		// What `wetness-drops.comp` reads.
		struct ResolveUniforms {
			glm::uvec4 Size{};
			glm::vec4 Layout{};
		};

		uint32_t Dispatches(uint32_t texels) {
			return (texels + 7u) / 8u;
		}

		// What `wetness-reduce.comp` reads.
		struct ReduceUniforms {
			glm::uvec4 Size{};
		};

		// Makes the node's pipelines, on any thread while nobody else has them.
		// `info` is the scene's opaque pipeline, for its vertex layout.
		void MakePipelines(
			RendererAccess::Impl &state, RainResources &rain, SDL_GPUGraphicsPipelineCreateInfo info
		) {
			SDL_GPUShader *vertex = state.LoadShader("wetness-uv.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
			SDL_GPUShader *fragment =
				state.LoadShader("wetness-uv.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1, 0);
			if (vertex != nullptr && fragment != nullptr) {
				// Where UV islands overlap (a box's faces, mirrored halves) the
				// strongest input wins, so a face the rain misses cannot dry the
				// texels a face it hits shares.
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				target.blend_state.enable_blend = true;
				target.blend_state.color_blend_op = SDL_GPU_BLENDOP_MAX;
				target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_MAX;
				target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.multisample_state = SDL_GPUMultisampleState{};
				info.depth_stencil_state = SDL_GPUDepthStencilState{};
				info.target_info.has_depth_stencil_target = false;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				rain.Unwrap = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
				if (rain.Unwrap == nullptr) ENGINE_ERROR("wetness unwrap pipeline: {}", SDL_GetError());
			}
			if (vertex != nullptr) SDL_ReleaseGPUShader(state.Device, vertex);
			if (fragment != nullptr) SDL_ReleaseGPUShader(state.Device, fragment);
			rain.Update = state.LoadComputePipeline("wetness-update.comp", 1, 0, 1, 0, 8, 8);
			rain.Resolve = state.LoadComputePipeline("wetness-drops.comp", 0, 2, 2, 0, 8, 8);
			rain.Reduce = state.LoadComputePipeline("wetness-reduce.comp", 1, 0, 0, 1, 8, 8);
		}

		// Whether the pipelines can be used. Waits for them only if `isDue`: a
		// dry world has time, and water that waits is late in the picture.
		bool EnsurePipelines(RendererAccess::Impl &state, RainResources &rain, bool isDue) {
			PrepareWetnessPipelines(state, rain);
			if (rain.Making) {
				if (!isDue && rain.Making->Outstanding() > 0) {
					rain.Making->Poll();
					return false;
				}
				ENGINE_PROFILE_CAT("surface wetness pipelines", core::ProfileCategory::Weather);
				rain.Making->Join();
				rain.Making.reset();
			}
			return rain.Unwrap != nullptr && rain.Update != nullptr;
		}

		SDL_GPUTexture *ScratchFor(RainResources &rain, uint32_t width, uint32_t height) {
			const uint64_t key = (uint64_t(width) << 32) | height;
			SDL_GPUTexture *&held = rain.Scratch[key];
			if (held != nullptr) return held;
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			held = gpu::CreateTexture(rain.Device, &info);
			return held;
		}

		// Gives an entry a state image of its authored size, with drop layers
		// once it has drops. Refuses past the budget line, and keeps layer 0
		// when only the layer count changes.
		bool EnsureState(RainResources &rain, WetnessEntry &entry, SDL_GPUCommandBuffer *command) {
			const uint32_t side = static_cast<uint32_t>(std::clamp(
				entry.Settings.Resolution, scene::MIN_WETNESS_RESOLUTION, scene::MAX_WETNESS_RESOLUTION
			));
			const uint32_t tiles =
				static_cast<uint32_t>(std::clamp(entry.Settings.Tiles, 1, scene::MAX_WETNESS_TILES));
			const uint32_t width = side * tiles, height = side;
			const uint32_t layers = entry.Drops.empty() && entry.Layers <= 1 ? 1u : 3u;
			if (entry.State != nullptr && entry.Width == width && entry.Height == height &&
				entry.Layers == layers)
				return true;
			const uint64_t bytes = uint64_t(width) * height * layers * 8u;
			const uint64_t freed =
				entry.State != nullptr ? uint64_t(entry.Width) * entry.Height * entry.Layers * 8u : 0;
			if (rain.Bytes - std::min(rain.Bytes, freed) + bytes > WETNESS_BUDGET_BYTES) {
				if (entry.State == nullptr) ++rain.Refused;
				return entry.State != nullptr;
			}
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
			info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			info.usage =
				SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = layers;
			info.num_levels = 1;
			SDL_GPUTexture *made = gpu::CreateTexture(rain.Device, &info);
			if (made == nullptr) {
				ENGINE_ERROR("wetness state {}x{}x{}: {}", width, height, layers, SDL_GetError());
				return entry.State != nullptr;
			}
			const bool keep = entry.State != nullptr && entry.Width == width && entry.Height == height;
			if (keep) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				const SDL_GPUTextureLocation from{entry.State, 0, 0, 0, 0, 0};
				const SDL_GPUTextureLocation to{made, 0, 0, 0, 0, 0};
				SDL_CopyGPUTextureToTexture(copy, &from, &to, width, height, 1, false);
				SDL_EndGPUCopyPass(copy);
			}
			if (entry.State != nullptr) gpu::ReleaseTexture(rain.Device, entry.State);
			rain.Bytes = rain.Bytes - std::min(rain.Bytes, freed) + bytes;
			entry.Bytes = entry.Bytes - std::min(entry.Bytes, freed) + bytes;
			entry.State = made;
			entry.Width = width;
			entry.Height = height;
			entry.Layers = layers;
			entry.Reset = !keep;
			entry.Uploaded = UINT64_MAX;
			return true;
		}

		// Lands a finished readback as the entry's reading, then starts the next
		// one on a command buffer of its own once `WETNESS_READBACK_SECONDS` have
		// passed and a step changed the image. Submitted ahead of the frame, it
		// reads the state the previous frame left. The GPU sums the image into
		// cells first, so the owner thread sees a few kilobytes and no texels.
		// `budget` counts the readbacks this frame may still land or start: a
		// world of many wet parts would otherwise read every image on one frame
		// each half second.
		void
		Readback(RainResources &rain, WetnessEntry &entry, float rate, double seconds, uint32_t &budget) {
			if (budget == 0) return;
			if (entry.Fence != nullptr) {
				if (!SDL_QueryGPUFence(rain.Device, entry.Fence)) return;
				ENGINE_PROFILE_CAT("surface wetness reading", core::ProfileCategory::Weather);
				--budget;
				SDL_ReleaseGPUFence(rain.Device, entry.Fence);
				entry.Fence = nullptr;
				const auto *mapped = static_cast<const WetnessCell *>(
					SDL_MapGPUTransferBuffer(rain.Device, entry.Download, false)
				);
				if (mapped != nullptr) {
					const std::span cells(mapped, entry.DownloadBytes / sizeof(WetnessCell));
					entry.Reading = WetnessReadingOf(
						cells,
						entry.DownloadWidth,
						entry.DownloadHeight,
						entry.DownloadWidth / std::max(entry.DownloadHeight, 1u)
					);
					NoteWetnessCells(entry, rate, cells);
					SDL_UnmapGPUTransferBuffer(rain.Device, entry.Download);
					entry.ReadingPublished = false;
					Count(RenderCounter::WetnessReadbacks, 1);
				}
			}
			if (budget == 0 || entry.State == nullptr || entry.Reset || !entry.Unread ||
				rain.Reduce == nullptr ||
				(entry.ReadSeconds >= 0.0 && seconds - entry.ReadSeconds < WETNESS_READBACK_SECONDS &&
				 seconds >= entry.ReadSeconds))
				return;
			--budget;
			ENGINE_PROFILE_CAT("surface wetness reduce", core::ProfileCategory::Weather);
			constexpr uint32_t ROWS = scene::WETNESS_READING_SIDE;
			const uint32_t columns = ROWS * (entry.Width / std::max(entry.Height, 1u));
			const auto bytes = static_cast<uint32_t>(columns * ROWS * sizeof(WetnessCell));
			if (rain.Cells == nullptr) {
				SDL_GPUBufferCreateInfo info{};
				info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
				info.size = static_cast<uint32_t>(
					size_t(ROWS) * ROWS * scene::MAX_WETNESS_TILES * sizeof(WetnessCell)
				);
				rain.Cells = gpu::CreateBuffer(rain.Device, &info);
				if (rain.Cells == nullptr) return;
			}
			if (entry.Download == nullptr || entry.DownloadBytes != bytes) {
				if (entry.Download != nullptr) gpu::ReleaseTransferBuffer(rain.Device, entry.Download);
				SDL_GPUTransferBufferCreateInfo info{};
				info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
				info.size = bytes;
				entry.Download = gpu::CreateTransferBuffer(rain.Device, &info);
				entry.DownloadBytes = entry.Download != nullptr ? bytes : 0;
				if (entry.Download == nullptr) return;
			}
			SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(rain.Device);
			if (command == nullptr) return;
			SubmissionRange timing(rain.Device, command, "gpu wetness readback");
			// Cycled, as an earlier readback may still copy out of it.
			const SDL_GPUStorageBufferReadWriteBinding cells{rain.Cells, true, 0, 0, 0};
			if (SDL_GPUComputePass *compute = SDL_BeginGPUComputePass(command, nullptr, 0, &cells, 1)) {
				SDL_BindGPUComputePipeline(compute, rain.Reduce);
				const SDL_GPUTextureSamplerBinding image{entry.State, rain.Sampler};
				SDL_BindGPUComputeSamplers(compute, 0, &image, 1);
				const ReduceUniforms uniforms{{entry.Width, entry.Height, columns, ROWS}};
				SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
				SDL_DispatchGPUCompute(compute, Dispatches(columns), Dispatches(ROWS), 1);
				SDL_EndGPUComputePass(compute);
			}
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion source{rain.Cells, 0, bytes};
			const SDL_GPUTransferBufferLocation destination{entry.Download, 0};
			gpu::DownloadBuffer(copy, &source, &destination, "rain wetness readback");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			entry.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			entry.DownloadWidth = entry.Width;
			entry.DownloadHeight = entry.Height;
			entry.ReadSeconds = seconds;
			entry.Unread = entry.Watered = false;
		}

		// Uploads a changed drop list and its bins. False when there is
		// nothing to resolve or the upload failed.
		bool UploadDrops(RainResources &rain, WetnessEntry &entry, SDL_GPUCommandBuffer *command) {
			const uint32_t tiles = entry.Width / std::max(entry.Height, 1u);
			std::vector<glm::vec4> rows;
			rows.reserve(std::max<size_t>(entry.Drops.size(), 1) * 2);
			for (const scene::WetnessDrop &drop : entry.Drops) {
				rows.emplace_back(drop.UV.X, drop.UV.Y, drop.Radius, 0.0f);
				rows.emplace_back(drop.Velocity.X, drop.Velocity.Y, 0.0f, 0.0f);
			}
			if (rows.empty()) rows.resize(2);
			const std::vector<uint32_t> bins = BinWetnessDrops(
				entry.Drops,
				tiles,
				WETNESS_DROP_CELLS * tiles,
				WETNESS_DROP_CELLS,
				1.0f / static_cast<float>(std::max(entry.Height, 1u))
			);
			const uint32_t rowBytes = static_cast<uint32_t>(rows.size() * sizeof(glm::vec4));
			const uint32_t binBytes = static_cast<uint32_t>(bins.size() * sizeof(uint32_t));
			const auto ensure = [&](SDL_GPUBuffer *&buffer, uint32_t &capacity, uint32_t wanted) {
				if (buffer != nullptr && capacity >= wanted) return buffer != nullptr;
				if (buffer != nullptr) {
					gpu::ReleaseBuffer(rain.Device, buffer);
					rain.Bytes -= std::min<uint64_t>(rain.Bytes, capacity);
					entry.Bytes -= std::min<uint64_t>(entry.Bytes, capacity);
				}
				const uint32_t size = std::max(wanted * 2u, 256u);
				SDL_GPUBufferCreateInfo info{};
				info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
				info.size = size;
				buffer = gpu::CreateBuffer(rain.Device, &info);
				capacity = buffer != nullptr ? size : 0;
				rain.Bytes += capacity;
				entry.Bytes += capacity;
				return buffer != nullptr;
			};
			if (!ensure(entry.DropRows, entry.DropRowBytes, rowBytes) ||
				!ensure(entry.DropBins, entry.DropBinBytes, binBytes))
				return false;
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = rowBytes + binBytes;
			SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(rain.Device, &transferInfo);
			if (transfer == nullptr) return false;
			auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(rain.Device, transfer, false));
			if (mapped == nullptr) {
				gpu::ReleaseTransferBuffer(rain.Device, transfer);
				return false;
			}
			std::memcpy(mapped, rows.data(), rowBytes);
			std::memcpy(mapped + rowBytes, bins.data(), binBytes);
			SDL_UnmapGPUTransferBuffer(rain.Device, transfer);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation rowSource{transfer, 0};
			const SDL_GPUBufferRegion rowTarget{entry.DropRows, 0, rowBytes};
			gpu::UploadBuffer(copy, &rowSource, &rowTarget, false, "rain drop rows");
			const SDL_GPUTransferBufferLocation binSource{transfer, rowBytes};
			const SDL_GPUBufferRegion binTarget{entry.DropBins, 0, binBytes};
			gpu::UploadBuffer(copy, &binSource, &binTarget, false, "rain drop bins");
			SDL_EndGPUCopyPass(copy);
			// SDL keeps a released transfer buffer until the copy has run.
			gpu::ReleaseTransferBuffer(rain.Device, transfer);
			Count(RenderCounter::WetnessDropUploadBytes, rowBytes + binBytes);
			return true;
		}
	}

	void PrepareWetnessPipelines(RendererAccess::Impl &state, RainResources &rain) {
		if (std::exchange(rain.PipelinesTried, true)) return;
		if (!state.Caps.HasCompute) return;
		if (parallel::Jobs::WorkerCount() == 0) {
			MakePipelines(state, rain, state.VariantOpaqueInfo);
			return;
		}
		rain.Making.emplace(
			"surface wetness", parallel::TaskLane::Background, core::ProfileCategory::Weather
		);
		(void)rain.Making->Start("render.wetness-pipelines", [&state, &rain, info = state.VariantOpaqueInfo] {
			MakePipelines(state, rain, info);
		});
	}

	void ViewRecording::RegisterRainNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("rain-exposure"), &ViewRecording::RecordNodeRainExposure);
		frameNodes.Set(core::Name("surface-wetness"), &ViewRecording::RecordNodeSurfaceWetness);
	}

	bool ViewRecording::RecordNodeRainExposure(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		if (Input.Source == nullptr) return true;
		const View &view = *Input.Source;
		RainResources &rain = State->RainState();
		RainWorld &world = rain.Worlds[Input.World];
		State->ActiveRain = &world;
		const float rate =
			std::max(view.RainMillimetresPerHour, 0.0f) / scene::RAIN_REFERENCE_MILLIMETRES_PER_HOUR;
		StepExposedSurface(world, rate, State->AnimationSeconds, State->FrameCounter);
		world.Rate = rate;
		world.Falling = view.RainDirection;
		// Rain near the eye lands on the map too. Without any the last map still says what is
		// sheltered while things dry.
		const bool rainsNearby = std::ranges::any_of(view.WeatherParticles, [](const auto &packet) {
			return packet.Precipitation.BoundMillimetresPerHour > 0;
		});
		if (!(rate > 0.0f) && !rainsNearby) return true;
		const float extent = std::clamp(view.RainExposureExtentMetres, 4.0f, 4096.0f);
		const core::Vector3 eye = Prepared.Focus;
		const bool due = !world.Valid || State->FrameCounter - world.DrawnFrame >= RAIN_MAP_INTERVAL_FRAMES ||
						 world.Extent != extent ||
						 (world.Direction - view.RainDirection).Magnitude() > 0.01f ||
						 (eye - world.Centre).Magnitude() > extent * 0.125f;
		if (!due) return true;
		ENGINE_PROFILE_CAT("rain exposure map", core::ProfileCategory::Weather);
		if (world.Depth == nullptr) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			// The caster pipeline's depth format.
			info.format = State->DepthFormat;
			info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = RAIN_MAP_RESOLUTION;
			info.height = RAIN_MAP_RESOLUTION;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			world.Depth = gpu::CreateTexture(State->Device, &info);
			if (world.Depth == nullptr) {
				ENGINE_ERROR("rain exposure map: {}", SDL_GetError());
				return true;
			}
		}
		const RainMapPlacement placement = PlaceRainMap(eye, view.RainDirection, extent, RAIN_MAP_RESOLUTION);
		// Rain comes from without end, so all casters are in its reach.
		constexpr float REACH = 1.0e9f;
		LampCasters casters = CastersOf({eye.X, eye.Y, eye.Z, REACH}, RAIN_MAP_RESOLUTION);
		if (!RecordCasterDepth(
				world.Depth, State->DepthFormat, placement.ViewProjection, nullptr, true, {}, true, &casters
			))
			return false;
		// Round a planet the ground is terrain, and rain has to splash on it and stay out of caves.
		if (std::ranges::any_of(view.WeatherParticles, [](const auto &packet) {
				return packet.Precipitation.Even;
			}))
			RecordRainTerrain(world.Depth, placement.ViewProjection);
		world.Rows = placement.Rows;
		world.ViewProjection = placement.ViewProjection;
		world.DepthUnitsPerMetre = placement.DepthUnitsPerMetre;
		if (!world.Valid || (eye - world.Centre).Magnitude() > extent * 0.5f)
			world.ArrivedFrame = State->FrameCounter;
		world.Valid = true;
		world.DrawnFrame = State->FrameCounter;
		world.Centre = eye;
		world.Direction = view.RainDirection;
		world.Extent = extent;
		Count(RenderCounter::RainMapDraws, 1);
		return true;
	}

	void ViewRecording::RecordRainTerrain(SDL_GPUTexture *map, const glm::mat4 &viewProjection) {
		if (State->Terrain == nullptr || !GraphEnabled(core::Name("terrain"))) return;
		const TerrainLook ground{true, viewProjection, false};
		State->Terrain->PreparePictures(
			*State, Live.Command, PictureOwner(core::Name("rain exposure")), std::span(&ground, 1)
		);
		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = map;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &target);
		if (pass == nullptr) return;
		Result.DrawCalls += State->Terrain->DrawPictureDepth(
			*State, Live.Command, pass, 0, PackDepthFormat(State->DepthFormat)
		);
		SDL_EndGPURenderPass(pass);
		State->ActivePipeline = {};
	}

	bool ViewRecording::RecordNodeSurfaceWetness(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		RainResources *rain = State->Rain.get();
		if (rain == nullptr || rain->Wetness.empty() || State->SlotWetness.empty() || !State->Caps.HasCompute)
			return true;
		ENGINE_PROFILE_CAT("surface wetness", core::ProfileCategory::Weather);
		RainWorld &world = rain->Worlds[Input.World];
		const double seconds = State->AnimationSeconds;

		// Every view of a world shares one step a frame.
		struct Job {
			uint32_t Slot = 0;
			WetnessEntry *Entry = nullptr;
			uint64_t Mesh = 0;
		};
		std::vector<Job> jobs;
		bool isDue = world.Rate > 0.0f;
		const uint32_t scene =
			std::min<uint32_t>(Prepared.SceneCount, static_cast<uint32_t>(State->SlotWetness.size()));
		for (uint32_t slot = 0; slot < scene; ++slot) {
			const uint64_t part = State->SlotWetness[slot];
			if (part == 0 || State->SlotMesh[slot] == nullptr || State->SlotMesh[slot]->Packed) continue;
			const auto found = rain->Wetness.find(WetnessKey{State->WetnessOwnerOf(slot).Id(), part});
			if (found == rain->Wetness.end() || found->second.SteppedFrame == State->FrameCounter) continue;
			WetnessEntry &entry = found->second;
			entry.SteppedFrame = State->FrameCounter;
			jobs.push_back({slot, &entry, State->SlotMesh[slot]->Revision});
			isDue = isDue || !entry.Pending.empty() || !entry.Drops.empty();
		}
		if (jobs.empty() || !EnsurePipelines(*State, *rain, isDue)) return true;
		rain->Sampler = State->Textures.PixelSampler();

		// The readback budget goes round the parts from a different one each frame.
		uint32_t readbacks = WETNESS_READBACKS_PER_FRAME;
		for (size_t index = 0; index < jobs.size(); ++index) {
			Job &job = jobs[(index + State->FrameCounter) % jobs.size()];
			WetnessEntry &entry = *job.Entry;
			Readback(*rain, entry, world.Rate, seconds, readbacks);
			if (!EnsureState(*rain, entry, Live.Command)) {
				job.Entry = nullptr;
			} else if (WetnessSleeps(entry, world.Rate, job.Mesh)) {
				entry.Pending.clear();
				entry.SteppedSeconds = seconds;
				job.Entry = nullptr;
			}
		}

		const SDL_GPUBufferBinding vertices{State->Meshes.Vertices(), 0};
		const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
		uint32_t stepped = 0;
		for (const Job &job : jobs) {
			if (job.Entry == nullptr) continue;
			WetnessEntry &entry = *job.Entry;
			const float elapsed =
				entry.SteppedSeconds < 0.0
					? 0.0f
					: static_cast<float>(std::clamp(seconds - entry.SteppedSeconds, 0.0, 0.25));
			SDL_GPUTexture *scratch = ScratchFor(*rain, entry.Width, entry.Height);
			if (scratch == nullptr) continue;

			// What each texel receives.
			UnwrapInputs inputs;
			inputs.RainMap = world.Rows;
			inputs.Rain = {world.Falling.X, world.Falling.Y, world.Falling.Z, world.Rate};
			inputs.RainState = {
				world.Exposed.Film,
				world.Exposed.Soak,
				world.Valid ? 1.0f / float(RAIN_MAP_RESOLUTION) : 0.0f,
				world.DepthUnitsPerMetre
			};
			const uint32_t strokes =
				std::min<uint32_t>(static_cast<uint32_t>(entry.Pending.size()), WETNESS_STROKES_PER_FRAME);
			for (uint32_t index = 0; index < strokes; ++index) {
				const scene::WetnessStroke &stroke = entry.Pending[index];
				inputs.Strokes[index * 2] = {stroke.Point.X, stroke.Point.Y, stroke.Point.Z, stroke.Radius};
				inputs.Strokes[index * 2 + 1] = {
					stroke.Amount, stroke.Kind == scene::WetnessStrokeKind::Wipe ? 1.0f : 0.0f, 0.0f, 0.0f
				};
			}
			inputs.Count.x = strokes;

			SDL_GPUColorTargetInfo target{};
			target.texture = scratch;
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
			if (pass == nullptr) return false;
			SDL_BindGPUGraphicsPipeline(pass, rain->Unwrap);
			State->BindInstanceBuffers(pass);
			SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			const glm::vec4 tiles{float(entry.Width / std::max(entry.Height, 1u)), 0.0f, 0.0f, 0.0f};
			SDL_PushGPUVertexUniformData(Live.Command, 0, &tiles, sizeof(tiles));
			const SDL_GPUTextureSamplerBinding map{
				world.Valid && world.Depth != nullptr ? world.Depth : State->FallbackTexture,
				State->ShadowSampler != nullptr ? State->ShadowSampler : State->Textures.Sampler()
			};
			SDL_BindGPUFragmentSamplers(pass, 0, &map, 1);
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &inputs, sizeof(inputs));
			const MeshEntry &mesh = *State->SlotMesh[job.Slot];
			const auto draw = [&](const MeshRange &range) {
				if (range.IndexCount > 0)
					SDL_DrawGPUIndexedPrimitives(
						pass, range.IndexCount, 1, range.FirstIndex, range.VertexOffset, job.Slot
					);
			};
			if (mesh.DrawnWhole())
				draw(mesh.Whole);
			else
				for (const MeshRange &range : mesh.Runs)
					draw(range);
			SDL_EndGPURenderPass(pass);
			++Result.DrawCalls;

			// The step, in place.
			StepUniforms step;
			const float bead = std::clamp(entry.Settings.Bead, 0.0f, 1.0f);
			step.Rates = {
				scene::WETNESS_FILL_PER_SECOND * world.Rate * (1.0f - 0.5f * bead),
				scene::WETNESS_TIME_CONSTANTS / std::max(entry.Settings.DryTime, 0.001f),
				scene::WETNESS_TIME_CONSTANTS / std::max(entry.Settings.SoakTime, 0.001f),
				std::max(entry.Settings.Absorb, 0.0f)
			};
			step.Timing = {
				elapsed, world.Rate, scene::WETNESS_DROP_RISE_PER_SECOND, entry.Reset ? 1.0f : 0.0f
			};
			step.Size = {entry.Width, entry.Height, static_cast<uint32_t>(State->FrameCounter), 0u};
			const SDL_GPUStorageTextureReadWriteBinding state{entry.State, 0, 0, false, 0, 0, 0};
			SDL_GPUComputePass *compute = SDL_BeginGPUComputePass(Live.Command, &state, 1, nullptr, 0);
			if (compute == nullptr) return false;
			SDL_BindGPUComputePipeline(compute, rain->Update);
			const SDL_GPUTextureSamplerBinding gathered{scratch, State->Textures.PixelSampler()};
			SDL_BindGPUComputeSamplers(compute, 0, &gathered, 1);
			SDL_PushGPUComputeUniformData(Live.Command, 0, &step, sizeof(step));
			SDL_DispatchGPUCompute(compute, Dispatches(entry.Width), Dispatches(entry.Height), 1);
			SDL_EndGPUComputePass(compute);
			++Result.ComputeDispatches;

			// Script drops, when they changed.
			if (entry.Layers >= 3 && entry.Uploaded != entry.DropsRevision && rain->Resolve != nullptr &&
				UploadDrops(*rain, entry, Live.Command)) {
				const std::array<SDL_GPUStorageTextureReadWriteBinding, 2> layers{
					SDL_GPUStorageTextureReadWriteBinding{entry.State, 0, 1, false, 0, 0, 0},
					SDL_GPUStorageTextureReadWriteBinding{entry.State, 0, 2, false, 0, 0, 0}
				};
				SDL_GPUComputePass *resolve =
					SDL_BeginGPUComputePass(Live.Command, layers.data(), 2, nullptr, 0);
				if (resolve == nullptr) return false;
				SDL_BindGPUComputePipeline(resolve, rain->Resolve);
				SDL_GPUBuffer *buffers[] = {entry.DropRows, entry.DropBins};
				SDL_BindGPUComputeStorageBuffers(resolve, 0, buffers, 2);
				const uint32_t tileCount = entry.Width / std::max(entry.Height, 1u);
				const ResolveUniforms uniforms{
					{entry.Width, entry.Height, WETNESS_DROP_CELLS * tileCount, WETNESS_DROP_CELLS},
					{float(tileCount), float(entry.Drops.size()), 0.0f, 0.0f}
				};
				SDL_PushGPUComputeUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
				SDL_DispatchGPUCompute(resolve, Dispatches(entry.Width), Dispatches(entry.Height), 1);
				SDL_EndGPUComputePass(resolve);
				entry.Uploaded = entry.DropsRevision;
				++Result.ComputeDispatches;
			}
			entry.SteppedSeconds = seconds;
			NoteWetnessStep(entry, world.Rate, job.Mesh, strokes);
			++stepped;
		}
		if (stepped > 0) Count(RenderCounter::WetnessUpdates, stepped);
		core::Metrics::SetGauge("render.wetness.bytes", static_cast<double>(rain->Bytes));
		return true;
	}
}
