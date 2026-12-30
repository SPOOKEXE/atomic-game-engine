#include "BodyField.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/packing.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>

namespace engine::render {
	namespace {
		// A compute shader, its bindings and its work group's width.
		struct BodyKernelRow {
			const char *Name;
			uint8_t Reads, Writes;
			uint16_t Threads;
		};
		constexpr std::array<BodyKernelRow, size_t(BodyKernel::Count)> BODY_KERNELS{{
			{"body-clear.comp", 0, 1, 256},		 {"body-begin.comp", 0, 1, 1},
			{"body-spawn.comp", 1, 2, 64},		 {"body-mark.comp", 1, 4, 64},
			{"body-scan.comp", 0, 2, 256},		 {"body-gather.comp", 4, 7, 64},
			{"body-sort.comp", 5, 2, 64},		 {"body-pairs.comp", 5, 2, 64},
			{"body-args.comp", 0, 2, 1},		 {"body-narrow-round.comp", 8, 3, 64},
			{"body-narrow-hull.comp", 8, 3, 64}, {"body-narrow-bounds.comp", 7, 3, 64},
			{"body-world-pairs.comp", 7, 2, 64}, {"body-narrow-world.comp", 8, 3, 64},
			{"body-adjacency.comp", 2, 1, 64},	 {"body-colour.comp", 4, 3, 64},
			{"body-order.comp", 1, 2, 64},		 {"body-start.comp", 5, 1, 64},
			{"body-solve.comp", 6, 1, 64},		 {"body-dual.comp", 3, 1, 64},
			{"body-keep.comp", 2, 1, 64},		 {"body-finish.comp", 5, 3, 64},
			{"body-touch.comp", 8, 4, 64},		 {"body-part.comp", 8, 2, 64},
			{"body-file.comp", 2, 3, 64},		 {"body-cast.comp", 8, 5, 64},
			{"body-pose.comp", 4, 1, 64},		 {"body-cull.comp", 1, 2, 64},
			{"body-draw-args.comp", 0, 2, 1},
		}};

		constexpr uint32_t BODY_GROUP = 64;
		// Entries one group of `body-scan.comp` adds up.
		constexpr uint32_t BODY_SCAN_BLOCK = 2048;
		constexpr uint32_t BODY_CELL_LEVELS = 4;
		constexpr uint32_t BODY_SOLVE_COLOURS = 12;
		constexpr uint32_t BODY_COLOUR_ROUNDS = 10;
		constexpr uint32_t BODY_SETTLE_SWEEPS = 2;
		// Rows of the argument buffer, as `body-args.comp` fills it.
		constexpr uint32_t ARGUMENTS_ACTIVE = 0, ARGUMENTS_ROUND = 1, ARGUMENTS_HULL = 2,
						   ARGUMENTS_CONTACTS = 3, ARGUMENTS_WORLD = 4, ARGUMENTS_OLD = 5,
						   ARGUMENTS_COLOURS = 8, ARGUMENT_ROWS = 20;
		// Contacts and pairs kept for each body simulated. A heap of boxes has
		// about four of the first and seven of the second.
		constexpr uint32_t CONTACTS_PER_BODY = 5, PAIRS_PER_BODY = 16;
		constexpr uint32_t BODY_CONTACT_BYTES = 144, BODY_IMPULSE_BYTES = 64, BODY_ACTIVE_BYTES = 144,
						   BODY_MOTION_BYTES = 32, BODY_SORTED_BYTES = 32;
		// Pairs with the world kept for each body simulated, as `body-world.glsl`
		// has them, and boxes of the world one step wakes bodies in.
		constexpr uint32_t WORLD_PAIRS_PER_BODY = 4, BODY_WORLD_PAIR_BYTES = 64, MOST_WAKE_BOXES = 32;
		constexpr uint32_t PACKED_STATE_WORDS = 8, FULL_STATE_WORDS = 16;
		// Pushes one step applies; the rest wait for the next.
		constexpr size_t PUSHES_PER_STEP = 4;
		// Reports on their way back at once.
		constexpr size_t MOST_PENDING_REPORTS = 3;

		uint32_t BodyGroups(uint64_t count, uint32_t width = BODY_GROUP) {
			return uint32_t((count + width - 1) / width);
		}

		glm::vec3 BodyVector(const core::Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}

		glm::vec4 BodyTurn(const glm::quat &q) {
			return {q.x, q.y, q.z, q.w};
		}

		float LargestScaleRadius(const std::array<BodyShapeRow, scene::MAX_GPU_BODY_SHAPES> &rows) {
			float largest = 0.0f;
			for (const BodyShapeRow &row : rows)
				if (row.Kind != 0) largest = std::max(largest, row.Size.w);
			return largest;
		}
	}

	uint32_t BodyField::BufferBytes(Slot slot) const {
		switch (slot) {
		case Shapes:
			return uint32_t(sizeof(Rows));
		case States:
			return Capacity * 4 * (Full ? FULL_STATE_WORDS : PACKED_STATE_WORDS);
		case Flags:
			return (Capacity + 1) * 4;
		case Wakes:
		case SlotColours:
		case CellsOf:
		case ActiveOf:
		case ActiveOfOther:
			return Capacity * 4;
		case Counters:
			return BODY_COUNTERS * 4;
		case Arguments:
			return ARGUMENT_ROWS * 12;
		case Bodies:
			return MostActive * BODY_ACTIVE_BYTES;
		case Motions:
			return MostActive * BODY_MOTION_BYTES;
		case Cells:
			return TableSize * 4;
		case Sorted:
			return Capacity * BODY_SORTED_BYTES;
		case Blocks:
			return (BodyGroups(std::max(Capacity + 1, TableSize), BODY_SCAN_BLOCK) + 1) * 4;
		case Pairs:
			return MostPairs * 8;
		case WakeBoxes:
			return MOST_WAKE_BOXES * 32;
		case WorldPairs:
			return MostActive * WORLD_PAIRS_PER_BODY * BODY_WORLD_PAIR_BYTES;
		case EventList:
			return MAXIMUM_GPU_BODY_EVENTS * uint32_t(sizeof(BodyEventRow));
		case Order:
		case SlotsOf:
		case SlotsOfOther:
		case Colours:
		case ColoursOther:
			return MostActive * 4;
		case Adjacency:
		case AdjacencyOther:
			return (MostActive + 1 + 2 * MostContacts) * 4;
		case Contacts:
		case ContactsOther:
			return MostContacts * BODY_CONTACT_BYTES;
		case Impulses:
		case ImpulsesOther:
			return MostContacts * BODY_IMPULSE_BYTES;
		case InstanceRows:
		case InstanceRowsBefore:
			return Capacity * uint32_t(sizeof(GpuInstance));
		case DrawSlots:
			return Capacity * BODY_DRAW_SETS * 4;
		case DrawLists:
			return DrawList(true, scene::MAX_GPU_BODY_SHAPES, 0) * 4;
		case DrawCommands:
			return DrawList(true, scene::MAX_GPU_BODY_SHAPES, 0) *
				   uint32_t(sizeof(SDL_GPUIndexedIndirectDrawCommand));
		case CastBounds:
			return 32;
		case NoWorld:
			return 4096;
		case CastRequests:
		case CastAnswers:
		case WorldNodes:
		case WorldInstances:
		case WorldMeshNodes:
		case WorldTriangles:
		case WorldColliders:
		case WorldShapes:
		case BufferCount:
			break;
		}
		return 0;
	}

	void BodyField::Release(RendererAccess::Impl &state) {
		SDL_GPUDevice *const device = state.Device;
		DropMeshes(state);
		for (uint32_t slot = 0; slot < BufferCount; ++slot) {
			SDL_GPUBuffer *const buffer = std::exchange(Buffers[slot], nullptr);
			if (buffer != nullptr && slot < BORROWED_BUFFERS) gpu::ReleaseBuffer(device, buffer);
		}
		Touching = false;
		EventsTaken = false;
		Sources.reset();
		Heard.clear();
		Waking.clear();
		for (PendingReport &report : Pending) {
			if (report.Fence != nullptr) SDL_ReleaseGPUFence(device, report.Fence);
			if (report.Readback != nullptr) gpu::ReleaseTransferBuffer(device, report.Readback);
		}
		Pending.clear();
		Capacity = 0;
	}

	bool BodyField::CreateBuffers(RendererAccess::Impl &state, uint32_t first, uint32_t end) {
		for (uint32_t slot = first; slot < end; ++slot) {
			SDL_GPUBufferCreateInfo info{};
			info.size = BufferBytes(Slot(slot));
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
			if (slot != Shapes) info.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			if (slot == Arguments || slot == DrawCommands) info.usage |= SDL_GPU_BUFFERUSAGE_INDIRECT;
			if (slot == InstanceRows || slot == InstanceRowsBefore || slot == DrawSlots || slot == Wakes)
				info.usage |= SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			Buffers[slot] = gpu::CreateBuffer(state.Device, &info);
			Last.DeviceBytes += info.size;
			if (Buffers[slot] == nullptr) {
				ENGINE_WARN("device bodies: no room for a field of {}: {}", Capacity, SDL_GetError());
				Release(state);
				return false;
			}
		}
		return true;
	}

	bool BodyField::Reserve(RendererAccess::Impl &state, const GpuBodyFieldView &view) {
		const bool same = Capacity == view.Field.MaxBodies && Full == view.Field.FullPrecision &&
						  (Full || HalfExtent == view.Field.HalfExtent);
		HalfExtent = view.Field.HalfExtent;
		if (same && Buffers[0] != nullptr) return true;
		// Packed positions are shares of the box and a ring's order is its size's,
		// so a change of either starts the field again from the bursts still listed.
		Release(state);
		Capacity = view.Field.MaxBodies;
		Full = view.Field.FullPrecision;
		MostActive = std::min(Capacity, MAXIMUM_ACTIVE_GPU_BODIES);
		MostContacts = MostActive * CONTACTS_PER_BODY;
		MostPairs = MostActive * PAIRS_PER_BODY;
		TableSize = std::clamp(std::bit_ceil(Capacity * 2), 1024u, 1u << 20);
		const uint64_t told = Last.Events;
		Last = {};
		Last.Events = told;
		Last.StateBytes = 4 * (Full ? FULL_STATE_WORDS : PACKED_STATE_WORDS);
		if (!CreateBuffers(state, 0, SIMULATION_BUFFERS)) return false;
		Bounds = {};
		PosedSteps = 0;
		PosedAt = PosedBefore = 0;
		Arrivals.clear();
		Fresh = true;
		ShapesDirty = true;
		Steps = 1;
		Owed = 0.0f;
		LastCommand = 0;
		ClearedBefore = 0;
		ClearDue = WakeDue = false;
		NextBody = 0;
		LastExpiry = 0;
		FiledSteps = 0;
		Bursts.clear();
		Pushes.clear();
		return true;
	}

	void BodyField::UploadShapes(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = uint32_t(sizeof(Rows));
		SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(state.Device, &info);
		void *const mapped =
			staging != nullptr ? SDL_MapGPUTransferBuffer(state.Device, staging, false) : nullptr;
		if (mapped != nullptr) {
			std::memcpy(mapped, Rows.data(), sizeof(Rows));
			SDL_UnmapGPUTransferBuffer(state.Device, staging);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{staging, 0};
			const SDL_GPUBufferRegion to{Buffers[Shapes], 0, uint32_t(sizeof(Rows))};
			gpu::UploadBuffer(copy, &from, &to, false, "device bodies");
			SDL_EndGPUCopyPass(copy);
			ShapesDirty = false;
		}
		if (staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, staging);
	}

	bool BodyField::Meet(RendererAccess::Impl &state, const BodyWorld *world) {
		const bool touching = world != nullptr;
		// Bodies asleep on what has gone fall, and ones in the air land.
		if (touching != Touching) {
			WakeDue = true;
			Disturbed = Steps + 1;
		}
		Touching = touching;
		Last.Obstacles = touching ? world->Count : 0;
		if (!touching) {
			Sources.reset();
			for (uint32_t slot = BORROWED_BUFFERS; slot < BufferCount; ++slot)
				Buffers[slot] = nullptr;
			Waking.clear();
			return true;
		}
		if (Buffers[WorldPairs] == nullptr && !CreateBuffers(state, WorldPairs, WorldPairs + 1)) return false;
		for (uint32_t at = 0; at < world->Buffers.size(); ++at)
			Buffers[BORROWED_BUFFERS + at] = world->Buffers[at];
		WorldFastest = world->Fastest;
		Sources = world->Sources;
		// The field's box in the world, and the boxes that meet it.
		const glm::mat3 turn = glm::mat3_cast(Frame.Rotation());
		const glm::vec3 centre = BodyVector(Frame.Position), half = BodyVector(HalfExtent);
		const glm::vec3 reach =
			glm::abs(turn[0]) * half.x + glm::abs(turn[1]) * half.y + glm::abs(turn[2]) * half.z;
		for (const BodyWake &wake : world->Wakes) {
			if (glm::any(glm::greaterThan(wake.Low, centre + reach)) ||
				glm::any(glm::lessThan(wake.High, centre - reach)))
				continue;
			Waking.push_back(wake);
			Disturbed = Steps + 1;
		}
		// Past the most one step takes, the rest wake as one box round them.
		if (Waking.size() > MOST_WAKE_BOXES) {
			BodyWake &last = Waking[MOST_WAKE_BOXES - 1];
			for (size_t at = MOST_WAKE_BOXES; at < Waking.size(); ++at) {
				last.Low = glm::min(last.Low, Waking[at].Low);
				last.High = glm::max(last.High, Waking[at].High);
			}
			Waking.resize(MOST_WAKE_BOXES);
		}
		return true;
	}

	void BodyField::UploadWakes(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		// Into the field's frame, each grown by the widest cell so a body whose
		// centre is just outside still wakes.
		std::array<glm::vec4, MOST_WAKE_BOXES * 2> rows{};
		const glm::quat back = glm::conjugate(Frame.Rotation());
		const glm::mat3 turn = glm::mat3_cast(back);
		const glm::vec3 origin = BodyVector(Frame.Position);
		const uint32_t count = uint32_t(std::min<size_t>(Waking.size(), MOST_WAKE_BOXES));
		for (uint32_t at = 0; at < count; ++at) {
			const glm::vec3 middle = back * ((Waking[at].Low + Waking[at].High) * 0.5f - origin);
			const glm::vec3 half = (Waking[at].High - Waking[at].Low) * 0.5f;
			const glm::vec3 reach = glm::abs(turn[0]) * half.x + glm::abs(turn[1]) * half.y +
									glm::abs(turn[2]) * half.z + glm::vec3(LargestCell);
			rows[at * 2] = glm::vec4(middle - reach, 0.0f);
			rows[at * 2 + 1] = glm::vec4(middle + reach, 0.0f);
		}
		Waking.clear();
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = count * 32;
		SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(state.Device, &info);
		void *const mapped =
			staging != nullptr ? SDL_MapGPUTransferBuffer(state.Device, staging, false) : nullptr;
		if (mapped != nullptr) {
			std::memcpy(mapped, rows.data(), count * 32);
			SDL_UnmapGPUTransferBuffer(state.Device, staging);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{staging, 0};
			const SDL_GPUBufferRegion to{Buffers[WakeBoxes], 0, count * 32};
			gpu::UploadBuffer(copy, &from, &to, false, "device bodies");
			SDL_EndGPUCopyPass(copy);
			WakeBoxCount = count;
		} else
			WakeDue = true;
		if (staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, staging);
	}

	void BodyField::TakeCommands() {
		if (Definition.ClearedBefore > ClearedBefore) {
			ClearDue = ClearedBefore != 0 || LastCommand != 0;
			ClearedBefore = Definition.ClearedBefore;
			std::erase_if(Bursts, [&](const Burst &burst) { return burst.Command.Sequence < ClearedBefore; });
			Disturbed = Steps + 1;
		}
		const bool arriving = LastCommand == 0;
		for (const scene::GpuBodyCommand &command : Definition.Commands) {
			if (command.Sequence <= LastCommand) continue;
			if (!arriving && command.Sequence != LastCommand + 1)
				Last.MissedCommands += command.Sequence - LastCommand - 1;
			LastCommand = command.Sequence;
			if (command.Sequence < ClearedBefore) continue;
			Disturbed = Steps + 1;
			if (command.Kind == scene::GpuBodyCommandKind::Impulse) {
				if (!arriving) Pushes.push_back(command);
				continue;
			}
			Burst burst;
			burst.Command = command;
			burst.Command.Count = std::min(command.Count, Capacity);
			if (burst.Command.Count > 0) Bursts.push_back(std::move(burst));
		}
	}

	SDL_GPUComputePass *BodyField::Open(
		Recording &recording,
		BodyKernel kernel,
		std::initializer_list<Slot> reads,
		std::initializer_list<Slot> writes
	) {
		std::array<SDL_GPUStorageBufferReadWriteBinding, 8> written{};
		std::array<SDL_GPUBuffer *, 8> read{};
		size_t count = 0;
		for (const Slot slot : writes)
			written[count++].buffer = Buffers[slot];
		SDL_GPUComputePass *const pass =
			SDL_BeginGPUComputePass(recording.Command, nullptr, 0, written.data(), uint32_t(count));
		SDL_BindGPUComputePipeline(pass, recording.Kernels[size_t(kernel)]);
		count = 0;
		for (const Slot slot : reads)
			read[count++] = Buffers[slot];
		if (count > 0) SDL_BindGPUComputeStorageBuffers(pass, 0, read.data(), uint32_t(count));
		SDL_PushGPUComputeUniformData(recording.Command, 0, &recording.Uniforms, sizeof(BodyUniforms));
		return pass;
	}

	void BodyField::Run(
		Recording &recording,
		BodyKernel kernel,
		std::initializer_list<Slot> reads,
		std::initializer_list<Slot> writes,
		uint32_t groups
	) {
		SDL_GPUComputePass *const pass = Open(recording, kernel, reads, writes);
		SDL_DispatchGPUCompute(pass, groups, 1, 1);
		SDL_EndGPUComputePass(pass);
	}

	void BodyField::RunIndirect(
		Recording &recording,
		BodyKernel kernel,
		std::initializer_list<Slot> reads,
		std::initializer_list<Slot> writes,
		uint32_t row
	) {
		SDL_GPUComputePass *const pass = Open(recording, kernel, reads, writes);
		SDL_DispatchGPUComputeIndirect(pass, Buffers[Arguments], row * 12);
		SDL_EndGPUComputePass(pass);
	}

	void BodyField::Clear(Recording &recording, Slot slot, uint32_t words, uint32_t value) {
		recording.Uniforms.Step[1] = words;
		recording.Uniforms.Extra[0].x = std::bit_cast<float>(value);
		Run(recording, BodyKernel::Clear, {}, {slot}, BodyGroups(words, 256));
	}

	void BodyField::Scan(Recording &recording, Slot slot, uint32_t words) {
		recording.Uniforms.Step[1] = words;
		const uint32_t blocks = BodyGroups(words, BODY_SCAN_BLOCK);
		for (const uint32_t mode : {0u, 1u, 2u}) {
			recording.Uniforms.Extra[0].x = float(mode);
			Run(recording, BodyKernel::Scan, {}, {slot, Blocks}, mode == 1 ? 1 : blocks);
		}
	}

	void BodyField::Spawn(Recording &recording, const Burst &burst) {
		const scene::GpuBodyCommand &command = burst.Command;
		const BodyUniforms held = recording.Uniforms;
		BodyUniforms &uniforms = recording.Uniforms;
		float radius = LargestScaleRadius(Rows);
		if (command.Shape < Rows.size() && Rows[command.Shape].Kind != 0) radius = Rows[command.Shape].Size.w;
		uint64_t expiry = 0;
		if (command.Lifetime > 0.0f) {
			expiry =
				Steps + std::max<uint64_t>(1, uint64_t(double(command.Lifetime) / GPU_BODY_STEP_SECONDS));
			expiry = std::min<uint64_t>(expiry, ~0u);
			LastExpiry = std::max(LastExpiry, expiry);
		}
		// The burst is asked for in the world, and bodies live in the field.
		const glm::quat back = glm::conjugate(Frame.Rotation());
		const glm::vec3 origin = back * (BodyVector(command.Frame.Position) - BodyVector(Frame.Position));
		uniforms.Levels = {burst.First % Capacity, command.Count, command.Seed, command.Shape};
		uniforms.Extra[0] = glm::vec4(origin, std::bit_cast<float>(uint32_t(expiry)));
		uniforms.Extra[1] = BodyTurn(back * command.Frame.Rotation());
		uniforms.Extra[2] = glm::vec4(BodyVector(command.Region), command.Spread);
		uniforms.Extra[3] = glm::vec4(back * BodyVector(command.Velocity), std::max(radius * 2.04f, 1e-3f));
		uniforms.Extra[4] = glm::vec4(back * BodyVector(command.AngularVelocity), 0.0f);
		Run(recording, BodyKernel::Spawn, {Shapes}, {States, Wakes}, BodyGroups(command.Count));
		uniforms = held;
	}

	void BodyField::RecordStep(Recording &recording, float seconds) {
		++Steps;
		++Ran;
		BodyUniforms &uniforms = recording.Uniforms;
		uniforms = {};
		uniforms.Limits = {Capacity, MostActive, MostContacts, MostPairs};
		uint32_t flags = (Definition.SolidBounds ? BODY_SOLID_BOUNDS : 0) |
						 (Definition.CanSleep ? BODY_CAN_SLEEP : 0) | (Full ? BODY_FULL_STATE : 0);
		uniforms.Step = {uint32_t(Steps), 0, TableSize - 1, flags};
		uniforms.Half = glm::vec4(BodyVector(HalfExtent), seconds);
		const glm::vec3 pull =
			glm::conjugate(Frame.Rotation()) * BodyVector(Gravity) * Definition.GravityScale;
		uniforms.Gravity = glm::vec4(pull, Definition.Friction);
		uniforms.Tuning = {
			Definition.Restitution, Definition.LinearDamping, Definition.AngularDamping, LargestCell
		};
		uniforms.Origin = glm::vec4(BodyVector(Frame.Position), 0.0f);
		uniforms.Turn = BodyTurn(Frame.Rotation());

		if (Fresh) {
			for (const Slot slot : {States, Wakes, SlotColours, Counters, ActiveOf, ActiveOfOther})
				Clear(recording, slot, BufferBytes(slot) / 4);
			for (const Slot slot : {Adjacency, AdjacencyOther})
				Clear(recording, slot, MostActive + 1);
			Fresh = false;
		}

		// Bursts whose room is clear, then the room of the ones after. A step that
		// clears the field makes nothing, or it would take the new ones too.
		uint32_t made = 0;
		while (!Bursts.empty() && !ClearDue) {
			Burst &next = Bursts.front();
			if (!next.Retired) {
				if (NextBody + next.Command.Count > Capacity) break;
				next.First = uint32_t(NextBody);
				NextBody += next.Command.Count;
			}
			Spawn(recording, next);
			if (Arrivals.size() < BODY_ARRIVAL_RANGES)
				Arrivals.emplace_back(next.First % Capacity, next.Command.Count);
			else
				Arrivals.assign(1, {0, Capacity});
			made += next.Command.Count;
			Bursts.pop_front();
		}
		uint32_t retired = 0, first = 0;
		for (Burst &next : Bursts) {
			if (retired + made + next.Command.Count > Capacity) break;
			next.First = uint32_t(NextBody % Capacity);
			if (retired == 0) first = next.First;
			next.Retired = true;
			NextBody += next.Command.Count;
			retired += next.Command.Count;
		}
		// Past the first lap the count is only ever used as a ring position.
		if (NextBody >= uint64_t(Capacity) * 2) NextBody = Capacity + NextBody % Capacity;
		if (made > 0 || retired > 0) Disturbed = Steps;

		uniforms.Levels = {LevelMask, first, retired, std::exchange(WakeBoxCount, 0u)};
		uint32_t pushes = 0;
		const glm::quat back = glm::conjugate(Frame.Rotation());
		for (; pushes < PUSHES_PER_STEP && !Pushes.empty(); ++pushes) {
			const scene::GpuBodyCommand &push = Pushes.front();
			const glm::vec3 centre = back * (BodyVector(push.Frame.Position) - BodyVector(Frame.Position));
			uniforms.Extra[pushes * 2] = glm::vec4(centre, push.Region.X);
			uniforms.Extra[pushes * 2 + 1] = glm::vec4(push.Velocity.X, 0.0f, 0.0f, 0.0f);
			Pushes.pop_front();
			Disturbed = Steps;
		}
		uint32_t once = 0;
		if (std::exchange(ClearDue, false)) once |= BODY_CLEAR_ALL;
		// Retiring more bodies than are simulated at once would leave some asleep
		// in the air.
		if (std::exchange(WakeDue, false) || retired > MostActive / 2) once |= BODY_WAKE_ALL;

		uniforms.Step[3] = flags | (std::exchange(EventsTaken, false) ? BODY_EVENTS_TAKEN : 0);
		Run(recording, BodyKernel::Begin, {}, {Counters}, 1);
		uniforms.Step[1] = pushes;
		uniforms.Step[3] = flags | once;
		Run(recording,
			BodyKernel::Mark,
			{WakeBoxes},
			{States, Wakes, Flags, Counters},
			BodyGroups(Capacity + 1));
		uniforms.Step[3] = flags;
		uniforms.Levels[3] = 0;
		Scan(recording, Flags, Capacity + 1);

		// The grid.
		const Slot activeOf = Now(ActiveOf), adjacency = Now(Adjacency), contacts = Now(Contacts),
				   impulses = Now(Impulses);
		const uint32_t slots = BodyGroups(Capacity);
		Clear(recording, Cells, TableSize);
		Run(recording,
			BodyKernel::Gather,
			{Shapes, States, Flags, SlotColours},
			{activeOf, Bodies, Motions, Cells, CellsOf, Counters, Now(SlotsOf)},
			slots);
		Scan(recording, Cells, TableSize);
		Run(recording, BodyKernel::Sort, {Shapes, States, activeOf, CellsOf, Bodies}, {Cells, Sorted}, slots);

		// Contacts.
		const auto arguments = [&] { Run(recording, BodyKernel::Arguments, {}, {Counters, Arguments}, 1); };
		arguments();
		RunIndirect(
			recording,
			BodyKernel::Pairs,
			{Shapes, Bodies, Cells, Sorted, States},
			{Pairs, Counters},
			ARGUMENTS_ACTIVE
		);
		if (Touching) {
			uniforms.Extra[0].x = WorldFastest;
			RunIndirect(
				recording,
				BodyKernel::WorldPairs,
				{Bodies,
				 Then(ActiveOf),
				 WorldNodes,
				 WorldInstances,
				 WorldMeshNodes,
				 WorldTriangles,
				 WorldColliders},
				{WorldPairs, Counters},
				ARGUMENTS_ACTIVE
			);
		}
		arguments();
		const std::initializer_list<Slot> solids = {
			Shapes,
			Bodies,
			States,
			Then(ActiveOf),
			Then(Adjacency),
			Then(Contacts),
			Then(Impulses),
			Pairs,
		};
		const std::initializer_list<Slot> found = {contacts, impulses, Counters};
		RunIndirect(recording, BodyKernel::NarrowRound, solids, found, ARGUMENTS_ROUND);
		RunIndirect(recording, BodyKernel::NarrowHull, solids, found, ARGUMENTS_HULL);
		if (Definition.SolidBounds)
			RunIndirect(
				recording,
				BodyKernel::NarrowBounds,
				{Shapes, Bodies, States, Then(ActiveOf), Then(Adjacency), Then(Contacts), Then(Impulses)},
				found,
				ARGUMENTS_ACTIVE
			);
		if (Touching)
			RunIndirect(
				recording,
				BodyKernel::NarrowWorld,
				{Shapes,
				 Bodies,
				 Then(Adjacency),
				 Then(Contacts),
				 Then(Impulses),
				 WorldPairs,
				 WorldColliders,
				 WorldShapes},
				found,
				ARGUMENTS_WORLD
			);
		arguments();

		// Who touches whom, and the colours.
		Clear(recording, adjacency, MostActive + 1);
		uniforms.Step[1] = 0;
		RunIndirect(recording, BodyKernel::Adjacency, {contacts, Counters}, {adjacency}, ARGUMENTS_CONTACTS);
		Scan(recording, adjacency, MostActive + 1);
		uniforms.Step[1] = 1;
		RunIndirect(recording, BodyKernel::Adjacency, {contacts, Counters}, {adjacency}, ARGUMENTS_CONTACTS);
		uniforms.Extra[0].x = float(BODY_COLOUR_ROUNDS);
		for (uint32_t round = 0; round < BODY_COLOUR_ROUNDS; ++round) {
			uniforms.Step[1] = round;
			const bool odd = (round & 1) != 0;
			RunIndirect(
				recording,
				BodyKernel::Colour,
				{Bodies, contacts, adjacency, odd ? Colours : ColoursOther},
				{odd ? ColoursOther : Colours, SlotColours, Counters},
				ARGUMENTS_ACTIVE
			);
		}
		const Slot colours = (BODY_COLOUR_ROUNDS & 1) != 0 ? Colours : ColoursOther;
		arguments();
		RunIndirect(recording, BodyKernel::Order, {colours}, {Order, Counters}, ARGUMENTS_ACTIVE);

		// The solve.
		RunIndirect(
			recording,
			BodyKernel::Start,
			{Bodies, contacts, impulses, adjacency, Counters},
			{Motions},
			ARGUMENTS_ACTIVE
		);
		const auto sweep = [&] {
			for (uint32_t colour = 0; colour < BODY_SOLVE_COLOURS; ++colour) {
				uniforms.Step[1] = colour;
				RunIndirect(
					recording,
					BodyKernel::Solve,
					{Bodies, contacts, impulses, adjacency, Order, Counters},
					{Motions},
					ARGUMENTS_COLOURS + colour
				);
			}
		};
		for (uint32_t iteration = 0; iteration < Definition.Iterations; ++iteration) {
			sweep();
			RunIndirect(
				recording, BodyKernel::Dual, {contacts, Motions, Counters}, {impulses}, ARGUMENTS_CONTACTS
			);
		}
		RunIndirect(recording, BodyKernel::Keep, {Motions, Counters}, {Bodies}, ARGUMENTS_ACTIVE);
		uniforms.Step[3] = flags | BODY_SETTLING;
		for (uint32_t iteration = 0; iteration < BODY_SETTLE_SWEEPS; ++iteration)
			sweep();
		uniforms.Step[3] = flags;
		RunIndirect(
			recording,
			BodyKernel::Finish,
			{Bodies, contacts, impulses, adjacency, Motions},
			{States, Wakes, Counters},
			ARGUMENTS_ACTIVE
		);
		if (!Listening) return;
		RunIndirect(
			recording,
			BodyKernel::Touch,
			{Shapes,
			 Bodies,
			 impulses,
			 adjacency,
			 Then(ActiveOf),
			 Then(Adjacency),
			 Then(Contacts),
			 Then(Impulses)},
			{Counters, EventList, contacts, States},
			ARGUMENTS_CONTACTS
		);
		// Clearing a field ends its contacts without a word.
		if ((once & BODY_CLEAR_ALL) != 0) return;
		RunIndirect(
			recording,
			BodyKernel::Part,
			{Shapes, States, activeOf, adjacency, contacts, Then(SlotsOf), Then(Adjacency), Then(Contacts)},
			{Counters, EventList},
			ARGUMENTS_OLD
		);
	}

	bool BodyField::Quiet() const {
		return Last.Awake == 0 && Last.Steps > Disturbed && Bursts.empty() && Pushes.empty() && !ClearDue &&
			   !WakeDue;
	}

	bool BodyField::AtRest() const {
		if (Buffers[0] == nullptr || (Quiet() && Steps > LastExpiry + 1)) return true;
		// An empty field stays empty, though no step has said so.
		return Last.Alive == 0 && (Fresh || Last.Steps > Disturbed) && Bursts.empty();
	}

	bool BodyField::Advance(
		RendererAccess::Impl &state,
		std::span<SDL_GPUComputePipeline *const> kernels,
		const GpuBodyFieldView &view,
		float seconds,
		const BodyWorld *world
	) {
		Harvest(state.Device);
		const bool changed = Buffers[0] == nullptr || view.DefinitionRevision != DefinitionRevision ||
							 view.DefinitionRevision == 0;
		if (changed && !scene::ValidGpuBodyField(view.Field)) return false;
		if (changed && !Reserve(state, view)) return false;
		if (changed) {
			const bool disturbed = Definition.Shapes != view.Field.Shapes ||
								   Definition.GravityScale != view.Field.GravityScale ||
								   Definition.SolidBounds != view.Field.SolidBounds ||
								   Definition.CanSleep != view.Field.CanSleep;
			if (disturbed || ShapesDirty) {
				for (size_t index = 0; index < Rows.size(); ++index)
					Rows[index] = BodyShapeRowOf(view.Field.Shapes[index]);
				ShapesDirty = MeshesDirty = true;
				WakeDue = true;
				Disturbed = Steps + 1;
				// The largest body fits a cell of the widest level.
				const float largest = std::max(LargestScaleRadius(Rows), 1e-3f);
				const float reach = std::max({HalfExtent.X, HalfExtent.Y, HalfExtent.Z});
				// Keys take ten bits an axis before they wrap into each other.
				LargestCell = std::max(largest * 2.1f, reach * 2.0f / 1024.0f);
				LevelMask = 0;
				for (const BodyShapeRow &row : Rows) {
					if (row.Kind == 0) continue;
					const float least = std::max(std::floor(row.Look.w * 128.0f) - 1.0f, 1.0f) / 128.0f;
					for (uint32_t level = 0; level < BODY_CELL_LEVELS; ++level) {
						const float edge = LargestCell / float(1u << level);
						const bool last = level + 1 == BODY_CELL_LEVELS;
						// A level holds the widths between its edge and the next one's.
						if (edge >= 2.0f * row.Size.w * least * 0.999f &&
							(last || edge * 0.5f <= 2.0f * row.Size.w * 1.001f))
							LevelMask |= 1u << level;
					}
				}
			}
			Definition = view.Field;
			DefinitionRevision = view.DefinitionRevision;
			Listening = std::ranges::any_of(Definition.Shapes, [](const scene::GpuBodyShape &shape) {
				return shape.Kind != scene::GpuBodyShapeKind::None && shape.Events != 0;
			});
			if (Listening && Buffers[EventList] == nullptr && !CreateBuffers(state, EventList, EventList + 1))
				return false;
			TakeCommands();
		}
		if (Gravity != view.Gravity) {
			WakeDue = Gravity != core::Vector3{} || Steps > 1;
			Disturbed = Steps + 1;
		}
		Frame = view.Frame;
		Gravity = view.Gravity;
		if (!Meet(state, Definition.CollideWithWorld ? world : nullptr)) return false;
		if (!std::isfinite(seconds) || seconds <= 0.0f) return true;

		Owed += std::min(seconds, 1.0f);
		uint32_t due = uint32_t(Owed / GPU_BODY_STEP_SECONDS + 1e-3f);
		Owed = std::max(Owed - float(due) * GPU_BODY_STEP_SECONDS, 0.0f);
		if (due > MAXIMUM_GPU_BODY_STEPS) {
			Last.DroppedSeconds += double(due - MAXIMUM_GPU_BODY_STEPS) * GPU_BODY_STEP_SECONDS;
			due = MAXIMUM_GPU_BODY_STEPS;
		}
		if (due == 0) return true;
		// Nothing awake since the last time anything happened: nothing to do.
		// An expiry still to come keeps its own count of steps going.
		if (Quiet()) {
			if (Steps + due < LastExpiry) {
				Steps += due;
				Last.Steps = Steps;
				return true;
			}
			if (Steps > LastExpiry + 1) return true;
		}

		ENGINE_PROFILE_CAT("device bodies", core::ProfileCategory::Render);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
		if (command == nullptr) return false;
		SubmissionRange timing(state.Device, command, "gpu device bodies");
		ENGINE_DELTA("render.bodies.fields.step");
		if (ShapesDirty) UploadShapes(state, command);
		if (!Waking.empty()) UploadWakes(state, command);
		Recording recording{command, kernels, {}};
		for (uint32_t step = 0; step < due; ++step)
			RecordStep(recording, GPU_BODY_STEP_SECONDS);

		PendingReport report;
		if (Pending.size() < MOST_PENDING_REPORTS) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = BODY_COUNTERS * 4 + (Listening ? BufferBytes(EventList) : 0);
			report.Readback = gpu::CreateTransferBuffer(state.Device, &info);
			report.Steps = Steps;
			report.Listed = Listening;
			report.Frame = Frame;
			report.Sources = Sources;
		}
		if (report.Readback == nullptr) {
			timing.End();
			return SDL_SubmitGPUCommandBuffer(command);
		}
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion from{Buffers[Counters], 0, BODY_COUNTERS * 4};
		const SDL_GPUTransferBufferLocation into{report.Readback, 0};
		gpu::DownloadBuffer(copy, &from, &into, "device bodies");
		if (Listening) {
			const SDL_GPUBufferRegion list{Buffers[EventList], 0, BufferBytes(EventList)};
			const SDL_GPUTransferBufferLocation after{report.Readback, BODY_COUNTERS * 4};
			gpu::DownloadBuffer(copy, &list, &after, "device bodies");
		}
		SDL_EndGPUCopyPass(copy);
		timing.End();
		report.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		if (report.Fence == nullptr) {
			gpu::ReleaseTransferBuffer(state.Device, report.Readback);
			return false;
		}
		EventsTaken = Listening;
		Pending.push_back(std::move(report));
		return true;
	}

	void BodyField::TakeEvents(const PendingReport &report, const BodyEventRow *rows, uint32_t count) {
		constexpr uint32_t WORLD_KEY = 0x80000000u, COLLIDER_KEY = 0x40000000u;
		std::vector<BodyEventRow> sorted(rows, rows + count);
		// The device lists them in any order.
		std::ranges::sort(sorted, {}, [](const BodyEventRow &row) {
			return std::array{row.Info[0], row.Info[1], row.Info[2], row.Info[3]};
		});
		if (Heard.size() + count > KEPT_GPU_BODY_EVENTS)
			Heard.erase(Heard.begin(), Heard.begin() + (Heard.size() + count - KEPT_GPU_BODY_EVENTS));
		for (const BodyEventRow &row : sorted) {
			GpuBodyEvent event;
			event.Sequence = ++Last.Events;
			// The list has the low half; the report is a few steps later at most.
			event.Step = report.Steps - (uint32_t(report.Steps) - row.Info[0]);
			event.Kind = (row.Info[3] & scene::gpu_body_event::ENTER) != 0	? GpuBodyTouch::Enter
						 : (row.Info[3] & scene::gpu_body_event::STAY) != 0 ? GpuBodyTouch::Stay
																			: GpuBodyTouch::Exit;
			event.Body = row.Info[1];
			event.Shape = uint8_t(row.Info[3] >> 8);
			const uint32_t key = row.Info[2];
			if ((key & WORLD_KEY) == 0) {
				event.OtherBody = key;
				event.OtherShape = uint8_t(row.Info[3] >> 16);
			} else if ((key & COLLIDER_KEY) != 0) {
				const uint32_t slot = key & ~(WORLD_KEY | COLLIDER_KEY);
				event.Partner = GpuBodyPartner::Collider;
				if (report.Sources != nullptr && slot < report.Sources->size())
					event.Collider = (*report.Sources)[slot];
			} else
				event.Partner = GpuBodyPartner::Wall;
			event.Impulse = row.Point.w;
			event.Position = report.Frame.PointToWorldSpace({row.Point.x, row.Point.y, row.Point.z});
			const glm::vec3 normal = report.Frame.Rotation() * glm::vec3(row.Normal);
			event.Normal = {normal.x, normal.y, normal.z};
			Heard.push_back(event);
		}
	}

	void BodyField::Harvest(SDL_GPUDevice *device) {
		while (!Pending.empty() && SDL_QueryGPUFence(device, Pending.front().Fence)) {
			const PendingReport &report = Pending.front();
			if (const void *mapped = SDL_MapGPUTransferBuffer(device, report.Readback, false)) {
				BodyTotals totals;
				std::memcpy(&totals, static_cast<const uint32_t *>(mapped) + BODY_TOTALS_AT, sizeof(totals));
				std::memcpy(
					Bounds.data(), static_cast<const uint32_t *>(mapped) + BODY_BOUNDS_AT, sizeof(Bounds)
				);
				if (report.Listed)
					TakeEvents(
						report,
						reinterpret_cast<const BodyEventRow *>(
							static_cast<const std::byte *>(mapped) + BODY_COUNTERS * 4
						),
						std::min(totals.Events, MAXIMUM_GPU_BODY_EVENTS)
					);
				SDL_UnmapGPUTransferBuffer(device, report.Readback);
				Last.Steps = report.Steps;
				Last.Alive = totals.Alive;
				Last.Awake = totals.Awake;
				Last.Waiting = totals.Waiting;
				Last.Pairs = totals.Pairs;
				Last.Contacts = totals.Contacts;
				Last.Uncoloured = totals.Uncoloured;
				Last.LostPairs = totals.LostPairs;
				Last.LostContacts = totals.LostContacts;
				Last.LostCells = totals.LostCells;
				Last.LostWorld = totals.LostWorld;
				Last.WorldPairs = totals.WorldPairs;
				Last.LostEvents = totals.LostEvents;
				Last.Left = totals.Left;
				// Said again each time the losses double, so a field that keeps
				// overflowing is not a line a frame.
				const uint64_t lost = uint64_t(Last.LostPairs) + Last.LostContacts + Last.LostCells +
									  Last.LostWorld + Last.LostEvents;
				if (lost > CountedLost)
					core::Metrics::Count("render.device_bodies.lost", double(lost - CountedLost));
				CountedLost = lost;
				if (lost > WarnedLost * 2) {
					WarnedLost = lost;
					ENGINE_WARN(
						"device bodies: a field of {} bodies has turned away {} pairs, {} contacts, {} "
						"cell searches, {} pairs with the world and {} contact events; give it fewer bodies "
						"awake at once, a larger cell or a narrower event mask",
						Last.Alive,
						Last.LostPairs,
						Last.LostContacts,
						Last.LostCells,
						Last.LostWorld,
						Last.LostEvents
					);
				}
			}
			SDL_ReleaseGPUFence(device, report.Fence);
			gpu::ReleaseTransferBuffer(device, report.Readback);
			Pending.erase(Pending.begin());
		}
	}

	std::vector<GpuBodyPose> BodyField::Read(SDL_GPUDevice *device) {
		std::vector<GpuBodyPose> poses;
		if (Buffers[States] == nullptr || Fresh) return poses;
		const uint32_t bytes = BufferBytes(States);
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = bytes;
		SDL_GPUTransferBuffer *const readback = gpu::CreateTransferBuffer(device, &info);
		SDL_GPUCommandBuffer *const command =
			readback != nullptr ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
		if (command != nullptr) {
			SubmissionRange timing(device, command, "gpu body readback");
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion from{Buffers[States], 0, bytes};
			const SDL_GPUTransferBufferLocation into{readback, 0};
			gpu::DownloadBuffer(copy, &from, &into, "device bodies");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			const bool waited = fence != nullptr && SDL_WaitForGPUFences(device, true, &fence, 1);
			const auto *words =
				waited ? static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, readback, false))
					   : nullptr;
			if (words != nullptr) {
				const uint32_t stride = Full ? FULL_STATE_WORDS : PACKED_STATE_WORDS;
				for (uint32_t slot = 0; slot < Capacity; ++slot) {
					const uint32_t *row = words + size_t(slot) * stride;
					GpuBodyPose pose;
					uint32_t traits = 0;
					if (Full) {
						if (row[14] == 0) continue;
						std::array<float, 13> values;
						std::memcpy(values.data(), row, sizeof(values));
						pose.Frame = core::CFrame(
							{values[0], values[1], values[2]},
							glm::quat(values[6], values[3], values[4], values[5])
						);
						pose.Velocity = {values[7], values[8], values[9]};
						pose.AngularVelocity = {values[10], values[11], values[12]};
						traits = row[13];
					} else {
						if ((row[1] >> 31) == 0) continue;
						constexpr float LAST = 2097151.0f;
						const glm::vec3 share(
							float(row[0] & 0x1FFFFFu) / LAST,
							float(row[0] >> 21 | (row[1] & 0x3FFu) << 11) / LAST,
							float(row[1] >> 10 & 0x1FFFFFu) / LAST
						);
						const glm::vec3 at = (share * 2.0f - 1.0f) * BodyVector(HalfExtent);
						const glm::vec3 small =
							(glm::vec3(row[2] & 0x7FFFu, row[2] >> 15 & 0x7FFFu, row[3] & 0x7FFFu) /
								 32766.0f * 2.0f -
							 1.0f) *
							0.70710678f;
						const uint32_t largest = row[2] >> 30;
						glm::vec4 q;
						for (uint32_t axis = 0, next = 0; axis < 4; ++axis)
							q[axis] = axis == largest
										  ? std::sqrt(std::max(1.0f - glm::dot(small, small), 0.0f))
										  : small[next++];
						q = glm::normalize(q);
						pose.Frame = core::CFrame({at.x, at.y, at.z}, glm::quat(q.w, q.x, q.y, q.z));
						const glm::vec2 a = glm::unpackHalf2x16(row[4]), b = glm::unpackHalf2x16(row[5]),
										c = glm::unpackHalf2x16(row[6]);
						pose.Velocity = {a.x, a.y, b.x};
						pose.AngularVelocity = {b.y, c.x, c.y};
						traits = row[3];
					}
					pose.Slot = slot;
					pose.Shape = uint8_t(traits >> 15 & 7);
					pose.Asleep = (traits >> 18 & 1) != 0;
					pose.Scale = (float(traits >> 25) + 1.0f) / 128.0f;
					poses.push_back(pose);
				}
				SDL_UnmapGPUTransferBuffer(device, readback);
			}
			if (fence != nullptr) SDL_ReleaseGPUFence(device, fence);
		}
		if (readback != nullptr) gpu::ReleaseTransferBuffer(device, readback);
		Harvest(device);
		return poses;
	}

	// --- The renderer's own ---------------------------------------------------

	namespace {
		BodyField *
		FindBodyField(const RendererAccess::Impl *state, const GpuBodyWorld &world, ecs::Entity field) {
			if (state == nullptr || state->Bodies == nullptr) return nullptr;
			const BodyDevice::Held *const held = state->Bodies->Find(world, field);
			return held != nullptr ? held->Field.get() : nullptr;
		}
	}

	// Pipelines are made together, and not asked for again when one was refused.
	bool LoadBodyKernels(RendererAccess::Impl &state, BodyDevice &device) {
		if (device.Tried) return device.Ready;
		device.Tried = true;
		device.Ready = true;
		for (size_t index = 0; index < BODY_KERNELS.size(); ++index) {
			const BodyKernelRow &row = BODY_KERNELS[index];
			device.Kernels[index] =
				state.LoadComputePipeline(row.Name, 0, row.Reads, 0, row.Writes, row.Threads, 1);
			if (device.Kernels[index] == nullptr) {
				ENGINE_WARN("device bodies: {} did not load", row.Name);
				device.Ready = false;
			}
		}
		return device.Ready;
	}

	bool StepGpuBodies(
		Renderer &renderer,
		const GpuBodyWorld &world,
		std::span<const GpuBodyFieldView> fields,
		float seconds,
		const GpuBodyObstacles *obstacles
	) {
		RendererAccess::RequireOwningThread(renderer, "StepGpuBodies");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Device == nullptr) return false;
		return StepBodies(*State, world, fields, seconds, false, obstacles);
	}

	bool StepBodies(
		RendererAccess::Impl &state,
		const GpuBodyWorld &world,
		std::span<const GpuBodyFieldView> fields,
		float seconds,
		bool onceAFrame,
		const GpuBodyObstacles *obstacles
	) {
		if (state.Bodies == nullptr) {
			if (fields.empty()) return true;
			state.Bodies = std::make_shared<BodyDevice>();
		}
		BodyDevice &device = *state.Bodies;
		if (onceAFrame) {
			auto stepped = std::ranges::find(device.Stepped, world, &BodyDevice::SteppedWorld::World);
			if (stepped != device.Stepped.end() && stepped->Frame == state.FrameCounter) return true;
			if (stepped == device.Stepped.end()) stepped = device.Stepped.insert(stepped, {world, 0});
			stepped->Frame = state.FrameCounter;
		}
		std::erase_if(device.Fields, [&](BodyDevice::Held &held) {
			if (!(held.World == world) || std::ranges::any_of(fields, [&](const GpuBodyFieldView &view) {
					return view.Source == held.Source && view.Field.Enabled;
				}))
				return false;
			held.Field->Release(state);
			return true;
		});
		if (fields.empty()) return true;
		if (!LoadBodyKernels(state, device)) return false;
		bool good = fields.size() <= MAXIMUM_GPU_BODY_FIELDS;

		// The world's colliders, brought up to date once for all its fields.
		const BodyWorld *colliders = nullptr;
		const bool meets =
			obstacles != nullptr && std::ranges::any_of(fields, [](const GpuBodyFieldView &view) {
				return view.Field.Enabled && view.Field.CollideWithWorld;
			});
		if (!meets)
			std::erase_if(device.Worlds, [&](BodyDevice::HeldWorld &held) {
				if (!(held.World == world)) return false;
				held.Colliders->Release(state);
				return true;
			});
		else {
			auto held = std::ranges::find(device.Worlds, world, &BodyDevice::HeldWorld::World);
			if (held == device.Worlds.end()) {
				device.Worlds.push_back({world, std::make_unique<BodyWorld>()});
				held = std::prev(device.Worlds.end());
			}
			if (held->Colliders->Sync(state, world, *obstacles))
				colliders = held->Colliders.get();
			else
				good = false;
		}
		for (const GpuBodyFieldView &view : fields.first(std::min(fields.size(), MAXIMUM_GPU_BODY_FIELDS))) {
			if (!view.Field.Enabled) continue;
			auto held = std::ranges::find_if(device.Fields, [&](const BodyDevice::Held &candidate) {
				return candidate.World == world && candidate.Source == view.Source;
			});
			if (held == device.Fields.end()) {
				device.Fields.push_back({world, view.Source, std::make_unique<BodyField>()});
				held = std::prev(device.Fields.end());
			}
			good = held->Field->Advance(state, device.Kernels, view, seconds, colliders) && good;
		}
		return good;
	}

	GpuBodyReport GpuBodyReportOf(const Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field) {
		const BodyField *const held = FindBodyField(RendererAccess::State(renderer).get(), world, field);
		return held != nullptr ? held->Report() : GpuBodyReport{};
	}

	std::span<const GpuBodyEvent>
	GpuBodyEventsOf(const Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field) {
		const BodyField *const held = FindBodyField(RendererAccess::State(renderer).get(), world, field);
		return held != nullptr ? held->Events() : std::span<const GpuBodyEvent>{};
	}

	std::vector<GpuBodyPose> ReadGpuBodies(Renderer &renderer, const GpuBodyWorld &world, ecs::Entity field) {
		RendererAccess::RequireOwningThread(renderer, "ReadGpuBodies");
		const auto &State = RendererAccess::State(renderer);
		BodyField *const held = FindBodyField(State.get(), world, field);
		return held != nullptr ? held->Read(State->Device) : std::vector<GpuBodyPose>{};
	}

	void ForgetBodies(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		if (state.Bodies == nullptr) return;
		std::erase_if(state.Bodies->Stepped, [&](const BodyDevice::SteppedWorld &stepped) {
			return stepped.World == GpuBodyWorld{world, name};
		});
		std::erase_if(state.Bodies->Fields, [&](BodyDevice::Held &held) {
			if (!(held.World == GpuBodyWorld{world, name})) return false;
			held.Field->Release(state);
			return true;
		});
		std::erase_if(state.Bodies->Worlds, [&](BodyDevice::HeldWorld &held) {
			if (!(held.World == GpuBodyWorld{world, name})) return false;
			held.Colliders->Release(state);
			return true;
		});
	}

	void ReleaseBodies(RendererAccess::Impl &state) {
		if (state.Bodies == nullptr) return;
		for (BodyDevice::CastBatch &batch : state.Bodies->Casts)
			batch.Release(state.Device);
		for (BodyDevice::Held &held : state.Bodies->Fields)
			held.Field->Release(state);
		for (BodyDevice::HeldWorld &held : state.Bodies->Worlds)
			held.Colliders->Release(state);
		for (SDL_GPUComputePipeline *pipeline : state.Bodies->Kernels)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device, pipeline);
		state.Bodies.reset();
	}
}
