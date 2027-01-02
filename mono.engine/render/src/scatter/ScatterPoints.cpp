#include "scatter/ScatterPoints.hpp"

#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/PackedMeshDescriptor.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		constexpr uint32_t PIECES = uint32_t(scene::MAXIMUM_SCATTER_PIECES);
		constexpr uint32_t COUNT_BYTES = PIECES * sizeof(uint32_t);
		// `GROUPS_ACROSS` in scatter-points.glsl, below the most groups a device takes one way.
		constexpr uint32_t POINT_GROUPS = 32768;
		// A triangle and a piece take a workgroup, and a seat a step of one. Meshes over these
		// would hold up the frame that counts them.
		constexpr uint64_t MOST_GROUPS = 1u << 20;
		constexpr float MOST_SEATS = 4.0e6f;
		constexpr uint64_t IDLE_FRAMES = 600;

		// `Job` in scatter-points.glsl.
		struct PointJob {
			glm::vec4 Scale;
			glm::vec4 Up;
			glm::vec4 Place;
			glm::vec4 Turn;
			uint32_t FirstIndex, Triangles;
			int32_t VertexOffset;
			uint32_t Capacity;
		};
		static_assert(sizeof(PointJob) == 80);

		// The world's up in the space the stack lies in.
		glm::vec3 UpOf(const ScatterPoints::Ask &ask) {
			const glm::vec3 up{0.0f, 1.0f, 0.0f};
			return ask.World ? up : glm::inverse(ask.Turn) * up;
		}

		uint64_t PointKey(const ScatterPoints::Ask &ask) {
			uint64_t key = 0xcbf29ce484222325ull;
			const auto add = [&key](uint64_t value) {
				key = (key ^ value) * 0x9e3779b97f4a7c15ull;
				key ^= key >> 29;
			};
			const auto number = [&add](float value) { add(std::bit_cast<uint32_t>(value)); };
			add(ask.Text);
			number(ask.Size);
			for (int axis = 0; axis < 3; ++axis)
				number(ask.Scale[axis]);
			add(ask.World ? 1 : 0);
			if (ask.World) {
				for (int axis = 0; axis < 3; ++axis)
					number(ask.Place[axis]);
				for (int axis = 0; axis < 4; ++axis)
					number(ask.Turn[axis]);
			} else if (ask.Stack.Faces) {
				// A turn of a degree moves no edge that is seen.
				const glm::vec3 up = UpOf(ask);
				for (int axis = 0; axis < 3; ++axis)
					add(uint64_t(std::lround(up[axis] * 64.0f) + 64));
			}
			add(ask.Mesh.Revision);
			add(ask.Mesh.Content);
			add(ask.Mesh.Whole.FirstIndex);
			add(ask.Mesh.Whole.IndexCount);
			add(uint64_t(ask.Mesh.Whole.VertexOffset));
			add(ask.Mesh.Packed ? ask.Mesh.PackedByteOffset + 1ull : 0ull);
			return key;
		}
	}

	// `ScatterStack::Surface` of the piece whose numbers begin at `piece`, by what
	// engine-scatter-shape.glsl makes of them.
	static glm::vec3 SurfaceOf(std::span<const float> piece) {
		const float leaf = piece[12], cup = piece[14], head = piece[16];
		switch (scene::ShellShape(int(piece[0]))) {
		case scene::ShellShape::Scale: {
			// The straight line through its bend, with half of what the scales differ by.
			const float lift = 0.68f * std::lerp(0.55f, 1.0f, cup * 0.5f + 0.5f);
			const float middle = 0.18f + lift * 0.56f;
			return {middle, middle, lift * 0.5f * std::clamp(leaf, 1.0f, 1.42f)};
		}
		case scene::ShellShape::Cap:
		case scene::ShellShape::Bloom:
			return {1.0f - head, 1.0f, 0.0f};
		case scene::ShellShape::Ring:
		case scene::ShellShape::Dome:
			return {0.35f, 1.0f, 0.0f};
		default:
			return {0.0f, 1.0f, 0.0f};
		}
	}

	ScatterStack ScatterStack::Of(std::span<const float> texels) {
		ScatterStack stack;
		const auto biomes = uint32_t(texels[0]);
		stack.Pieces = std::min(uint32_t(texels[1]), PIECES);
		for (uint32_t at = 0; at < biomes; ++at)
			// How far a biome wants the skin to face up is the third number of its third texel.
			if (texels[(scene::SCATTER_HEAD_TEXELS + at * scene::SCATTER_BIOME_TEXELS + 2) * 4 + 2] != 0.0f)
				stack.Faces = true;
		constexpr size_t FIRST =
			scene::SCATTER_HEAD_TEXELS + scene::MAXIMUM_SCATTER_BIOMES * scene::SCATTER_BIOME_TEXELS;
		for (uint32_t at = 0; at < stack.Pieces; ++at) {
			const size_t texel = (FIRST + at * scene::SCATTER_PIECE_TEXELS) * 4;
			stack.Tall[at] = texels[texel + 1];
			stack.Spacing[at] = texels[texel + 2];
			// `ScatterSeen` in engine-scatter.glsl: a blade of a tuft, or half a piece of another shape.
			const float width = texels[texel + 7], blades = std::max(texels[texel + 10], 1.0f);
			stack.Feature[at] = stack.Spacing[at] * (texels[texel] == 0.0f ? 1.4f / blades : 0.5f * width);
			stack.Tuft[at] = texels[texel] == 0.0f;
			stack.Surface[at] = SurfaceOf(texels.subspan(texel));
			stack.Pictured[at] = texels[texel + 19] > 0.0f;

			uint64_t look = 0x84222325cbf29ce4ull;
			const auto add = [&look](float value) {
				look = (look ^ std::bit_cast<uint32_t>(value)) * 0x9e3779b97f4a7c15ull;
				look ^= look >> 29;
			};
			// As `ScatterTexels` packs them. Its height is baked at the coat's, which the pictures know.
			// Left out are the biome it is in, its density, gathering and scatter, the biomes it needs,
			// and the row of its mask.
			constexpr std::array<size_t, 7> PLACE{1, 3, 4, 5, 6, 27, 36};
			for (size_t number = 0; number < scene::SCATTER_PIECE_TEXELS * 4; ++number)
				if (std::ranges::find(PLACE, number) == PLACE.end()) add(texels[texel + number]);
			// A picture takes the tint of its biome.
			if (const float in = texels[texel + 3]; stack.Pictured[at] && in >= 0.0f)
				for (size_t part = 0; part < 3; ++part)
					add(texels
							[(scene::SCATTER_HEAD_TEXELS + size_t(in) * scene::SCATTER_BIOME_TEXELS + 3) * 4 +
							 part]);
			const auto row = size_t(texels[texel + 36]), cells = size_t(texels[texel + 37]);
			for (size_t down = 0; row != 0 && down < cells; ++down)
				for (size_t across = 0; across < cells; ++across)
					for (size_t half = 0; half < 2; ++half)
						add(texels[((row + down) * scene::SCATTER_TEXELS + across) * 4 + half]);
			stack.Look[at] = look;
		}
		return stack;
	}

	const ScatterPoints::Set *ScatterPoints::Find(RendererAccess::Impl &state, const Ask &ask) {
		if (Broken || ask.Stack.Pieces == 0 || ask.Texels == nullptr || ask.Size <= 0.0f) return nullptr;
		Trim(state);
		const auto [found, fresh] = Entries.try_emplace(PointKey(ask));
		Entry &entry = found->second;
		entry.Used = state.FrameCounter;
		if (fresh) {
			entry.Asked = state.FrameCounter;
			entry.Found.Stack = ask.Stack;
			// The walk goes over the box of each triangle, so the box of the mesh is about what
			// it takes at most.
			const glm::vec3 half =
				glm::abs(ask.Scale) * glm::vec3(ask.Mesh.Extent.X, ask.Mesh.Extent.Y, ask.Mesh.Extent.Z);
			const float area = 8.0f * (half.x * half.y + half.y * half.z + half.z * half.x);
			float seats = 0.0f;
			for (uint32_t at = 0; at < ask.Stack.Pieces; ++at)
				seats += area / std::pow(std::max(ask.Stack.Spacing[at] * ask.Size, 1e-4f), 2.0f);
			if (uint64_t(ask.Mesh.Whole.IndexCount / 3) * ask.Stack.Pieces > MOST_GROUPS ||
				!(seats <= MOST_SEATS) || ask.Mesh.JointCount != 0)
				entry.Stage = Phase::Refused;
		}
		// The mesh and the texels came to the device with the frame that asked first.
		if (entry.Stage == Phase::Asked && entry.Asked != state.FrameCounter && Affords(state.FrameCounter))
			entry.Stage = Run(state, ask, entry, 0) ? Phase::Counting : Phase::Refused;
		else if (entry.Stage == Phase::Counting)
			Collect(state, ask, entry);
		return entry.Stage == Phase::Ready ? &entry.Found : nullptr;
	}

	bool ScatterPoints::Affords(uint64_t frame) {
		if (PassFrame != frame) Passes = 0;
		PassFrame = frame;
		return Passes < MOST_PASSES;
	}

	bool ScatterPoints::Run(RendererAccess::Impl &state, const Ask &ask, Entry &entry, uint32_t points) {
		ENGINE_PROFILE_CAT("find scattered pieces", core::ProfileCategory::Render);
		ENGINE_DELTA("render.scatter.points.find");
		SDL_GPUComputePipeline *&pipeline = Pipelines[ask.Mesh.Packed ? 1 : 0];
		if (pipeline == nullptr)
			pipeline = ask.Mesh.Packed
						   ? state.LoadComputePipeline("scatter-points-packed.comp", 1, 2, 0, 2, 64, 1, 2)
						   : state.LoadComputePipeline("scatter-points.comp", 1, 2, 0, 2, 64, 1, 1);
		SDL_GPUBuffer *const vertices =
			ask.Mesh.Packed ? state.Meshes.PackedVertices() : state.Meshes.Vertices();
		SDL_GPUBuffer *const indices = state.Meshes.Indices();
		if (pipeline == nullptr) {
			Broken = true;
			return false;
		}
		if (vertices == nullptr || indices == nullptr) return false;

		// Counting has no points to write, but a binding needs a buffer.
		const SDL_GPUBufferCreateInfo pointInfo{
			.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
			.size = std::max(points, 1u) * uint32_t(sizeof(ScatterPoint)),
			.props = 0
		};
		SDL_GPUBuffer *const into = gpu::CreateBuffer(state.Device, &pointInfo);
		if (entry.Counts == nullptr) {
			const SDL_GPUBufferCreateInfo info{
				.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
				.size = COUNT_BYTES,
				.props = 0
			};
			entry.Counts = gpu::CreateBuffer(state.Device, &info);
		}
		if (points == 0 && entry.Readback == nullptr) {
			const SDL_GPUTransferBufferCreateInfo info{
				.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, .size = COUNT_BYTES, .props = 0
			};
			entry.Readback = gpu::CreateTransferBuffer(state.Device, &info);
		}
		const SDL_GPUTransferBufferCreateInfo startInfo{
			.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = COUNT_BYTES, .props = 0
		};
		SDL_GPUTransferBuffer *const starts = gpu::CreateTransferBuffer(state.Device, &startInfo);
		void *const mapped =
			starts != nullptr ? SDL_MapGPUTransferBuffer(state.Device, starts, false) : nullptr;
		if (mapped != nullptr) {
			std::array<uint32_t, PIECES> first{};
			for (uint32_t at = 1; points != 0 && at < PIECES; ++at)
				first[at] = entry.Found.Ends[at - 1];
			std::memcpy(mapped, first.data(), COUNT_BYTES);
			SDL_UnmapGPUTransferBuffer(state.Device, starts);
		}
		const bool whole = into != nullptr && entry.Counts != nullptr && mapped != nullptr &&
						   (points != 0 || entry.Readback != nullptr);
		SDL_GPUCommandBuffer *const command = whole ? SDL_AcquireGPUCommandBuffer(state.Device) : nullptr;
		bool sent = false;
		if (command != nullptr) {
			++Passes;
			SubmissionRange timing(state.Device, command, "gpu scattered pieces");
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{starts, 0};
			const SDL_GPUBufferRegion to{entry.Counts, 0, COUNT_BYTES};
			gpu::UploadBuffer(copy, &from, &to, false, "scattered pieces");
			SDL_EndGPUCopyPass(copy);

			SDL_GPUStorageBufferReadWriteBinding writes[2]{};
			writes[0].buffer = entry.Counts;
			writes[1].buffer = into;
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, writes, 2);
			SDL_BindGPUComputePipeline(pass, pipeline);
			const SDL_GPUTextureSamplerBinding stack{ask.Texels, state.Textures.Sampler()};
			SDL_BindGPUComputeSamplers(pass, 0, &stack, 1);
			SDL_GPUBuffer *const reads[]{vertices, indices};
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 2);
			const uint32_t triangles = ask.Mesh.Whole.IndexCount / 3;
			const PointJob job{
				glm::vec4(ask.Scale, ask.Size),
				glm::vec4(UpOf(ask), ask.World ? 1.0f : 0.0f),
				glm::vec4(ask.Place, 0.0f),
				glm::vec4(ask.Turn.x, ask.Turn.y, ask.Turn.z, ask.Turn.w),
				ask.Mesh.Whole.FirstIndex,
				triangles,
				ask.Mesh.Whole.VertexOffset,
				points
			};
			SDL_PushGPUComputeUniformData(command, 0, &job, sizeof(job));
			if (ask.Mesh.Packed) {
				const PackedMeshDescriptor descriptor = PackedMeshDescriptor::Of(ask.Mesh);
				SDL_PushGPUComputeUniformData(command, 1, &descriptor, sizeof(descriptor));
			}
			SDL_DispatchGPUCompute(
				pass, std::min(triangles, POINT_GROUPS), ask.Stack.Pieces, triangles / POINT_GROUPS + 1
			);
			SDL_EndGPUComputePass(pass);
			if (points == 0) {
				SDL_GPUCopyPass *const back = SDL_BeginGPUCopyPass(command);
				const SDL_GPUTransferBufferLocation held{entry.Readback, 0};
				gpu::DownloadBuffer(back, &to, &held, "scattered pieces");
				SDL_EndGPUCopyPass(back);
				timing.End();
				entry.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
				sent = entry.Fence != nullptr;
			} else {
				timing.End();
				sent = SDL_SubmitGPUCommandBuffer(command);
			}
		}
		if (starts != nullptr) gpu::ReleaseTransferBuffer(state.Device, starts);
		if (sent && points != 0)
			entry.Found.Points = into;
		else if (into != nullptr)
			gpu::ReleaseBuffer(state.Device, into);
		if (!sent) {
			ENGINE_WARN_EVERY(10.0, "render: no room to find scattered pieces: {}", SDL_GetError());
			Drop(state.Device, entry);
		}
		return sent;
	}

	void ScatterPoints::Collect(RendererAccess::Impl &state, const Ask &ask, Entry &entry) {
		if (!SDL_QueryGPUFence(state.Device, entry.Fence) || !Affords(state.FrameCounter)) return;
		SDL_ReleaseGPUFence(state.Device, std::exchange(entry.Fence, nullptr));
		entry.Stage = Phase::Refused;
		uint64_t all = 0;
		if (const void *const mapped = SDL_MapGPUTransferBuffer(state.Device, entry.Readback, false)) {
			std::array<uint32_t, PIECES> counts{};
			std::memcpy(counts.data(), mapped, COUNT_BYTES);
			SDL_UnmapGPUTransferBuffer(state.Device, entry.Readback);
			for (uint32_t at = 0; at < PIECES; ++at) {
				all += counts[at];
				entry.Found.Ends[at] = uint32_t(std::min<uint64_t>(all, MOST_POINTS + 1));
			}
			// None at all is an answer too: the skin alone is drawn.
			if (all <= MOST_POINTS && Run(state, ask, entry, std::max(uint32_t(all), 1u)))
				entry.Stage = Phase::Ready;
		}
		ENGINE_DEBUG(
			"render: {} scattered pieces on a part, {}",
			all,
			entry.Stage == Phase::Ready ? "drawn as points" : "left to the slices"
		);
		// Only the points are read from here on.
		SDL_GPUBuffer *const points = std::exchange(entry.Found.Points, nullptr);
		Drop(state.Device, entry);
		entry.Found.Points = points;
	}

	void ScatterPoints::Drop(SDL_GPUDevice *device, Entry &entry) {
		if (entry.Fence != nullptr) SDL_ReleaseGPUFence(device, std::exchange(entry.Fence, nullptr));
		if (entry.Counts != nullptr) gpu::ReleaseBuffer(device, std::exchange(entry.Counts, nullptr));
		if (entry.Readback != nullptr)
			gpu::ReleaseTransferBuffer(device, std::exchange(entry.Readback, nullptr));
		if (entry.Found.Points != nullptr)
			gpu::ReleaseBuffer(device, std::exchange(entry.Found.Points, nullptr));
	}

	void ScatterPoints::Trim(RendererAccess::Impl &state) {
		if (state.FrameCounter < Trimmed + 60) return;
		Trimmed = state.FrameCounter;
		for (auto at = Entries.begin(); at != Entries.end();) {
			// One that was asked for in a single frame is of a part that moves.
			const uint64_t idle = at->second.Stage == Phase::Asked ? 2 : IDLE_FRAMES;
			if (at->second.Used + idle >= state.FrameCounter) {
				++at;
				continue;
			}
			Drop(state.Device, at->second);
			at = Entries.erase(at);
		}
	}

	void ScatterPoints::Release(SDL_GPUDevice *device) {
		for (auto &[key, entry] : Entries)
			Drop(device, entry);
		Entries.clear();
		for (SDL_GPUComputePipeline *&pipeline : Pipelines)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(device, std::exchange(pipeline, nullptr));
	}
}
