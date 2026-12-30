// Batches of rays and swept balls at device bodies and the world's colliders
// (X5), answered frames later.

#include "BodyField.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/bodies/GpuCasts.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::render {
	namespace {
		// Rows of `body-cast.comp`.
		struct CastRow {
			glm::vec4 Origin, Along;
		};
		struct CastAnswerRow {
			std::array<uint32_t, 4> Where;
			glm::vec4 Normal;
		};
		constexpr uint32_t CAST_BODY = 1, CAST_COLLIDER = 2, CAST_UNFINISHED = 4;
		constexpr uint32_t CAST_GROUP = 64;

		bool SoundCasts(std::span<const GpuCast> casts) {
			if (casts.empty() || casts.size() > MAXIMUM_GPU_CASTS) return false;
			return std::ranges::all_of(casts, [](const GpuCast &cast) {
				const float square = cast.Motion.Dot(cast.Motion);
				return std::isfinite(cast.From.Dot(cast.From)) && std::isfinite(square) && square > 0.0f &&
					   cast.Radius >= 0.0f && cast.Radius <= MAXIMUM_GPU_CAST_RADIUS;
			});
		}
	}

	void BodyDevice::CastBatch::Release(SDL_GPUDevice *device) {
		if (Fence != nullptr) SDL_ReleaseGPUFence(device, Fence);
		if (Requests != nullptr) gpu::ReleaseBuffer(device, Requests);
		if (Answers != nullptr) gpu::ReleaseBuffer(device, Answers);
		if (Readback != nullptr) gpu::ReleaseTransferBuffer(device, Readback);
		Fence = nullptr;
		Requests = Answers = nullptr;
		Readback = nullptr;
	}

	bool BodyField::Cast(
		RendererAccess::Impl &state,
		std::span<SDL_GPUComputePipeline *const> kernels,
		SDL_GPUCommandBuffer *command,
		const BodyWorld *world,
		SDL_GPUBuffer *requests,
		SDL_GPUBuffer *answers,
		uint32_t count,
		uint32_t layers,
		uint32_t wanted
	) {
		if (Buffers[CastBounds] == nullptr && !CreateBuffers(state, CastBounds, NoWorld + 1)) return false;
		// A field no step has run in holds no bodies, and its buffers nothing yet.
		if (Fresh) wanted &= ~CAST_BODY;
		if (world == nullptr) wanted &= ~CAST_COLLIDER;
		std::array<SDL_GPUBuffer *, 6> trees{};
		trees.fill(Buffers[NoWorld]);
		if (world != nullptr) trees = world->Buffers;
		for (uint32_t at = 0; at < trees.size(); ++at)
			Buffers[BORROWED_BUFFERS + at] = trees[at];
		Buffers[CastRequests] = requests;
		Buffers[CastAnswers] = answers;

		Recording recording{command, kernels, {}};
		BodyUniforms &uniforms = recording.Uniforms;
		uniforms.Limits = {Capacity, MostActive, MostContacts, MostPairs};
		uniforms.Step = {uint32_t(Steps), 0, TableSize - 1, Full ? BODY_FULL_STATE : 0};
		uniforms.Half = glm::vec4(HalfExtent.X, HalfExtent.Y, HalfExtent.Z, GPU_BODY_STEP_SECONDS);
		uniforms.Tuning.w = LargestCell;
		uniforms.Origin = glm::vec4(Frame.Position.X, Frame.Position.Y, Frame.Position.Z, 0.0f);
		const glm::quat turn = Frame.Rotation();
		uniforms.Turn = {turn.x, turn.y, turn.z, turn.w};
		if ((wanted & CAST_BODY) != 0 && FiledSteps != Steps) {
			const uint32_t slots = (Capacity + CAST_GROUP - 1) / CAST_GROUP;
			Clear(recording, Cells, TableSize);
			Clear(recording, CastBounds, BufferBytes(CastBounds) / 4);
			Run(recording, BodyKernel::File, {Shapes, States}, {Cells, CellsOf, CastBounds}, slots);
			Scan(recording, Cells, TableSize);
			Run(recording,
				BodyKernel::Sort,
				{Shapes, States, Now(ActiveOf), CellsOf, Bodies},
				{Cells, Sorted},
				slots);
			FiledSteps = Steps;
		}
		uniforms.Extra[0] = {
			std::bit_cast<float>(count), std::bit_cast<float>(layers), std::bit_cast<float>(wanted), 0.0f
		};
		Run(recording,
			BodyKernel::Cast,
			{WorldNodes,
			 WorldInstances,
			 WorldMeshNodes,
			 WorldTriangles,
			 WorldColliders,
			 WorldShapes,
			 Shapes,
			 CastRequests},
			{CastAnswers, Cells, Sorted, States, CastBounds},
			(count + CAST_GROUP - 1) / CAST_GROUP);
		Buffers[CastRequests] = Buffers[CastAnswers] = nullptr;
		return true;
	}

	GpuCastTicket QueueGpuCasts(
		Renderer &renderer,
		const GpuBodyWorld &world,
		ecs::Entity field,
		std::span<const GpuCast> casts,
		const GpuCastOptions &options
	) {
		RendererAccess::RequireOwningThread(renderer, "QueueGpuCasts");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr || State->Bodies == nullptr || !SoundCasts(casts))
			return {};
		RendererAccess::Impl &state = *State;
		BodyDevice &device = *state.Bodies;
		BodyDevice::Held *const held = device.Find(world, field);
		if (held == nullptr || device.Casts.size() >= MAXIMUM_GPU_CAST_BATCHES ||
			!LoadBodyKernels(state, device))
			return {};
		ENGINE_PROFILE_CAT("device body casts", core::ProfileCategory::Render);
		ENGINE_DELTA("render.bodies.casts.queue");

		BodyDevice::CastBatch batch;
		batch.Asked.assign(casts.begin(), casts.end());
		const uint32_t count = uint32_t(casts.size());
		const uint32_t asked = count * uint32_t(sizeof(CastRow)),
					   answered = count * uint32_t(sizeof(CastAnswerRow));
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
		batch.Requests = buffer(asked, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ);
		batch.Answers = buffer(answered, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE);
		batch.Readback = transfer(answered, SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD);
		SDL_GPUTransferBuffer *const sent = transfer(asked, SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD);
		auto *const mapped = sent != nullptr
								 ? static_cast<CastRow *>(SDL_MapGPUTransferBuffer(state.Device, sent, false))
								 : nullptr;
		SDL_GPUCommandBuffer *command = nullptr;
		if (mapped != nullptr) {
			for (uint32_t index = 0; index < count; ++index) {
				const GpuCast &cast = casts[index];
				const float length = cast.Motion.Magnitude();
				const core::Vector3 way = cast.Motion / length;
				mapped[index] = {
					{cast.From.X, cast.From.Y, cast.From.Z, cast.Radius}, {way.X, way.Y, way.Z, length}
				};
			}
			SDL_UnmapGPUTransferBuffer(state.Device, sent);
			if (batch.Requests != nullptr && batch.Answers != nullptr && batch.Readback != nullptr)
				command = SDL_AcquireGPUCommandBuffer(state.Device);
		}
		bool recorded = false;
		if (command != nullptr) {
			SubmissionRange timing(state.Device, command, "gpu body casts");
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{sent, 0};
			const SDL_GPUBufferRegion to{batch.Requests, 0, asked};
			gpu::UploadBuffer(copy, &from, &to, false, "device body casts");
			SDL_EndGPUCopyPass(copy);

			BodyWorld *colliders = nullptr;
			if (options.Colliders)
				for (const BodyDevice::HeldWorld &candidate : device.Worlds)
					if (candidate.World == world && candidate.Colliders->Lend(state, command))
						colliders = candidate.Colliders.get();
			if (colliders != nullptr) batch.Sources = colliders->Sources;
			recorded = held->Field->Cast(
				state,
				device.Kernels,
				command,
				colliders,
				batch.Requests,
				batch.Answers,
				count,
				options.Layers,
				(options.Bodies ? CAST_BODY : 0) | (options.Colliders ? CAST_COLLIDER : 0)
			);
			copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion source{batch.Answers, 0, answered};
			const SDL_GPUTransferBufferLocation into{batch.Readback, 0};
			gpu::DownloadBuffer(copy, &source, &into, "device body casts");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			batch.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		}
		if (sent != nullptr) gpu::ReleaseTransferBuffer(state.Device, sent);
		if (!recorded || batch.Fence == nullptr) {
			ENGINE_WARN("device bodies: the device refused a batch of {} casts", count);
			batch.Release(state.Device);
			return {};
		}
		batch.Steps = held->Field->StepsTaken();
		batch.Ticket = ++device.LastCast;
		device.Casts.push_back(std::move(batch));
		return {device.LastCast};
	}

	GpuCastStatus CollectGpuCasts(Renderer &renderer, GpuCastTicket ticket, GpuCastBatch &batch) {
		RendererAccess::RequireOwningThread(renderer, "CollectGpuCasts");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Bodies == nullptr) return GpuCastStatus::Unknown;
		auto &waiting = State->Bodies->Casts;
		const auto held = std::ranges::find(waiting, ticket.Id, &BodyDevice::CastBatch::Ticket);
		if (held == waiting.end()) return GpuCastStatus::Unknown;
		if (!SDL_QueryGPUFence(State->Device, held->Fence)) return GpuCastStatus::Pending;
		const auto *rows = static_cast<const CastAnswerRow *>(
			SDL_MapGPUTransferBuffer(State->Device, held->Readback, false)
		);
		const bool arrived = rows != nullptr;
		if (arrived) {
			batch.Steps = held->Steps;
			batch.Hits.assign(held->Asked.size(), {});
			for (size_t index = 0; index < batch.Hits.size(); ++index) {
				const CastAnswerRow &row = rows[index];
				GpuCastHit &hit = batch.Hits[index];
				hit.Complete = (row.Where[0] & CAST_UNFINISHED) == 0;
				if ((row.Where[0] & (CAST_BODY | CAST_COLLIDER)) == 0) continue;
				hit.Found = true;
				if ((row.Where[0] & CAST_BODY) != 0) {
					hit.Body = row.Where[1];
					hit.Shape = uint8_t(row.Where[2]);
				} else {
					hit.Partner = GpuBodyPartner::Collider;
					if (held->Sources != nullptr && row.Where[1] < held->Sources->size())
						hit.Collider = (*held->Sources)[row.Where[1]];
				}
				const GpuCast &cast = held->Asked[index];
				hit.Distance = row.Normal.w;
				hit.Normal = {row.Normal.x, row.Normal.y, row.Normal.z};
				hit.Position = cast.From + cast.Motion * (hit.Distance / cast.Motion.Magnitude()) -
							   hit.Normal * cast.Radius;
			}
			SDL_UnmapGPUTransferBuffer(State->Device, held->Readback);
		}
		held->Release(State->Device);
		waiting.erase(held);
		return arrived ? GpuCastStatus::Ready : GpuCastStatus::Unknown;
	}

	void DropGpuCasts(Renderer &renderer, GpuCastTicket ticket) {
		RendererAccess::RequireOwningThread(renderer, "DropGpuCasts");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Bodies == nullptr) return;
		std::erase_if(State->Bodies->Casts, [&](BodyDevice::CastBatch &batch) {
			if (batch.Ticket != ticket.Id) return false;
			batch.Release(State->Device);
			return true;
		});
	}
}
