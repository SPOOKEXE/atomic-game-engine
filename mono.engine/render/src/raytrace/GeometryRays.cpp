#include "raytrace/GeometryRays.hpp"

#include "RayScene.hpp"
#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace engine::render {
	namespace {
		// Matches `geometry-rays.comp`.
		struct Request {
			glm::vec4 Origin, Direction;
		};
		struct Answer {
			glm::uvec4 Where;
			glm::vec4 At;
			glm::vec4 Normal;
		};
		constexpr uint32_t GROUP = 64;
		// Stands for no limit, where a device's arithmetic still has room.
		constexpr float FARTHEST = 1e30f;

		bool Sound(std::span<const Ray> rays) {
			if (rays.empty() || rays.size() > MAXIMUM_GEOMETRY_RAYS) return false;
			return std::all_of(rays.begin(), rays.end(), [](const Ray &ray) {
				const float length = glm::dot(ray.Direction, ray.Direction);
				return std::isfinite(glm::dot(ray.Origin, ray.Origin)) && std::isfinite(length) &&
					   length > 0.0f && std::isfinite(ray.Minimum) && ray.Minimum <= ray.Maximum;
			});
		}

		uint32_t MaskOf(const GeometryRayOptions &options) {
			const uint32_t solid = options.ShadowCasters ? ray_mask::SHADOW : ray_mask::CAMERA;
			return options.Blended ? solid | solid << 3 : solid;
		}

		// Brings the view's world up to date, or as far as one frame's work goes.
		RayScene &Prepare(RendererAccess::Impl &state, const View &view, const GeometryRayOptions &options) {
			RayScene &scene = RaySceneFor(state, view);
			if (options.Whole)
				scene.Settle(state, view);
			else
				scene.Sync(state, view, {});
			return scene;
		}

		GeometryRayResult Describe(
			const Ray &ray,
			const RayScene::Identity &row,
			float distance,
			uint32_t triangle,
			uint32_t material,
			glm::vec2 weights,
			const glm::vec3 &normal
		) {
			GeometryRayResult result;
			result.Found = true;
			result.Distance = distance;
			result.Source = row.Source;
			result.Variant = row.Variant;
			result.SourceWorld = row.World;
			result.Mesh = row.Mesh;
			result.Triangle = triangle;
			result.MaterialRun = material - row.FirstMaterial;
			result.U = weights.x;
			result.V = weights.y;
			result.Normal = normal;
			result.BackFace = glm::dot(normal, ray.Direction) > 0.0f;
			return result;
		}
	}

	RayCapability RayCapabilityOf(const Renderer &renderer, RayBackend backend) {
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return {false, "the renderer has no device"};
		if (backend == RayBackend::Hardware)
			return {false, "SDL_GPU has no acceleration structures or ray tracing shaders"};
		return {true, {}};
	}

	GeometryRayTicket QueueGeometryRays(
		Renderer &renderer, const View &view, std::span<const Ray> rays, const GeometryRayOptions &options
	) {
		RendererAccess::RequireOwningThread(renderer, "QueueGeometryRays");
		if (!RayCapabilityOf(renderer, RayBackend::Software).Available || !Sound(rays)) return {};
		RendererAccess::Impl &state = *RendererAccess::State(renderer);
		ENGINE_PROFILE_CAT("geometry rays queue", core::ProfileCategory::Render);
		RayTraceState &held = RaysOf(state);
		if (held.Batches.size() >= MAXIMUM_GEOMETRY_RAY_BATCHES) return {};
		if (held.RayPipeline == nullptr)
			held.RayPipeline = state.LoadComputePipeline("geometry-rays.comp", 1, 7, 0, 1, GROUP, 1);
		if (held.RayPipeline == nullptr || held.Sampler == nullptr) return {};
		ENGINE_DELTA("render.raytrace.rays.queue");
		RayScene &scene = Prepare(state, view, options);

		RayBatch batch;
		batch.Count = uint32_t(rays.size());
		batch.Asked.assign(rays.begin(), rays.end());
		const auto buffer = [&](uint32_t size, SDL_GPUBufferUsageFlags usage) {
			SDL_GPUBufferCreateInfo info{};
			info.size = size;
			info.usage = usage;
			return gpu::CreateBuffer(state.Device, &info);
		};
		const auto transfer = [&](uint32_t size, SDL_GPUTransferBufferUsage usage) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.size = size;
			info.usage = usage;
			return gpu::CreateTransferBuffer(state.Device, &info);
		};
		const uint32_t asked = batch.Count * uint32_t(sizeof(Request));
		const uint32_t answered = batch.Count * uint32_t(sizeof(Answer));
		batch.Requests = buffer(asked, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
		batch.Answers = buffer(answered, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
		batch.Readback = transfer(answered, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
		SDL_GPUTransferBuffer *const sent = transfer(asked, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
		auto *const mapped = sent != nullptr
								 ? static_cast<Request *>(SDL_MapGPUTransferBuffer(state.Device, sent, false))
								 : nullptr;
		SDL_GPUCommandBuffer *command = nullptr;
		if (mapped != nullptr) {
			for (size_t index = 0; index < rays.size(); ++index)
				mapped[index] = {
					glm::vec4(rays[index].Origin, rays[index].Minimum),
					glm::vec4(rays[index].Direction, std::min(rays[index].Maximum, FARTHEST))
				};
			SDL_UnmapGPUTransferBuffer(state.Device, sent);
			if (batch.Requests != nullptr && batch.Answers != nullptr && batch.Readback != nullptr)
				command = SDL_AcquireGPUCommandBuffer(state.Device);
		}
		// What the scene sends is recorded before it can refuse, so this command
		// buffer is submitted either way.
		SubmissionRange timing(state.Device, command, "gpu geometry rays");
		const bool ready = command != nullptr && scene.Upload(state, command);
		if (ready) {
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{sent, 0};
			const SDL_GPUBufferRegion to{batch.Requests, 0, asked};
			gpu::UploadBuffer(copy, &from, &to, false, "geometry rays");
			SDL_EndGPUCopyPass(copy);

			SDL_GPUStorageBufferReadWriteBinding write{};
			write.buffer = batch.Answers;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &write, 1);
			SDL_BindGPUComputePipeline(pass, held.RayPipeline);
			const SDL_GPUTextureSamplerBinding colours{scene.Colours.Texture, held.Sampler};
			SDL_BindGPUComputeSamplers(pass, 0, &colours, 1);
			scene.Bind(pass);
			SDL_BindGPUComputeStorageBuffers(pass, 6, &batch.Requests, 1);
			const glm::uvec4 values(batch.Count, MaskOf(options), options.AnyHit ? 1u : 0u, 0u);
			SDL_PushGPUComputeUniformData(command, 0, &values, sizeof(values));
			SDL_DispatchGPUCompute(pass, (batch.Count + GROUP - 1) / GROUP, 1, 1);
			SDL_EndGPUComputePass(pass);

			copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion source{batch.Answers, 0, answered};
			const SDL_GPUTransferBufferLocation into{batch.Readback, 0};
			gpu::DownloadBuffer(copy, &source, &into, "geometry rays");
			SDL_EndGPUCopyPass(copy);
		}
		timing.End();
		if (command != nullptr) batch.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		if (sent != nullptr) gpu::ReleaseTransferBuffer(state.Device, sent);
		if (!ready || batch.Fence == nullptr) {
			ENGINE_WARN("geometry rays: the device refused a batch of {}", batch.Count);
			ReleaseBatch(state.Device, batch);
			return {};
		}
		batch.Complete = scene.Placed();
		batch.Rows = scene.Identities();
		batch.Ticket = ++held.LastTicket;
		held.Batches.push_back(std::move(batch));
		return {held.LastTicket};
	}

	GeometryRayStatus
	CollectGeometryRays(Renderer &renderer, GeometryRayTicket ticket, GeometryRayBatch &batch) {
		RendererAccess::RequireOwningThread(renderer, "CollectGeometryRays");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Rays == nullptr) return GeometryRayStatus::Unknown;
		std::vector<RayBatch> &batches = State->Rays->Batches;
		const auto held = std::find_if(batches.begin(), batches.end(), [&](const RayBatch &waiting) {
			return waiting.Ticket == ticket.Id;
		});
		if (held == batches.end()) return GeometryRayStatus::Unknown;
		if (!SDL_QueryGPUFence(State->Device, held->Fence)) return GeometryRayStatus::Pending;

		const auto *answers =
			static_cast<const Answer *>(SDL_MapGPUTransferBuffer(State->Device, held->Readback, false));
		if (answers != nullptr) {
			batch.Complete = held->Complete;
			batch.Results.assign(held->Count, {});
			for (uint32_t index = 0; index < held->Count; ++index) {
				const Answer &answer = answers[index];
				const uint32_t steps = std::bit_cast<uint32_t>(answer.At.w);
				batch.Results[index].Steps = steps;
				if (answer.Where.x == 0 || answer.Where.y >= held->Rows->size()) continue;
				batch.Results[index] = Describe(
					held->Asked[index],
					(*held->Rows)[answer.Where.y],
					answer.At.x,
					answer.Where.z,
					answer.Where.w,
					{answer.At.y, answer.At.z},
					glm::vec3(answer.Normal)
				);
				batch.Results[index].Steps = steps;
			}
			SDL_UnmapGPUTransferBuffer(State->Device, held->Readback);
		}
		ReleaseBatch(State->Device, *held);
		batches.erase(held);
		return answers != nullptr ? GeometryRayStatus::Ready : GeometryRayStatus::Unknown;
	}

	void DropGeometryRays(Renderer &renderer, GeometryRayTicket ticket) {
		RendererAccess::RequireOwningThread(renderer, "DropGeometryRays");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Rays == nullptr) return;
		std::erase_if(State->Rays->Batches, [&](RayBatch &batch) {
			if (batch.Ticket != ticket.Id) return false;
			ReleaseBatch(State->Device, batch);
			return true;
		});
	}

	GeometryRayBatch TraceGeometryRays(
		Renderer &renderer, const View &view, std::span<const Ray> rays, const GeometryRayOptions &options
	) {
		RendererAccess::RequireOwningThread(renderer, "TraceGeometryRays");
		GeometryRayBatch batch;
		if (!RayCapabilityOf(renderer, RayBackend::Software).Available || !Sound(rays)) return batch;
		RendererAccess::Impl &state = *RendererAccess::State(renderer);
		ENGINE_PROFILE_CAT("geometry rays trace", core::ProfileCategory::Render);
		RayScene &scene = Prepare(state, view, options);
		scene.ReadCutouts(state);
		const auto rows = scene.Identities();
		batch.Complete = scene.Placed();
		batch.Results.resize(rays.size());
		for (size_t index = 0; index < rays.size(); ++index) {
			const GeometryHit hit = scene.Geometry.Closest(rays[index], MaskOf(options));
			if (!hit.Found) continue;
			const TracedTriangle &triangle = scene.Geometry.Triangles()[hit.Row];
			const TracedInstance &placed = scene.Geometry.Instances()[hit.Instance];
			const glm::vec3 flat = glm::cross(triangle.B - triangle.A, triangle.C - triangle.A);
			const glm::vec3 normal = glm::normalize(
				glm::vec3(placed.Rows[0]) * flat.x + glm::vec3(placed.Rows[1]) * flat.y +
				glm::vec3(placed.Rows[2]) * flat.z
			);
			batch.Results[index] = Describe(
				rays[index],
				(*rows)[hit.Instance],
				hit.Distance,
				hit.Triangle,
				hit.Material,
				{hit.U, hit.V},
				normal
			);
		}
		return batch;
	}

	void ReleaseBatch(SDL_GPUDevice *device, RayBatch &batch) {
		if (batch.Fence != nullptr) SDL_ReleaseGPUFence(device, batch.Fence);
		if (batch.Requests != nullptr) gpu::ReleaseBuffer(device, batch.Requests);
		if (batch.Answers != nullptr) gpu::ReleaseBuffer(device, batch.Answers);
		if (batch.Readback != nullptr) gpu::ReleaseTransferBuffer(device, batch.Readback);
		batch = {};
	}
}
