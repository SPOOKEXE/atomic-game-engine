// See `ClothStage.hpp`.

#include "compute/ClothStage.hpp"

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// A sheet no view named for this many frames gives its particles up.
		constexpr uint64_t CLOTH_IDLE_FRAMES = 120;
		constexpr uint32_t NO_CLOTH_SLOT = ~0u;
		constexpr uint32_t GROUP = 64;
		// `SHEET_ROWS` in `cloth-common.glsl`.
		constexpr uint32_t SHEET_ROWS = 6;

		// `ClothUniforms` in `cloth-common.glsl`.
		struct ClothUniforms {
			std::array<uint32_t, 4> Counts{};
			std::array<uint32_t, 4> At{};
		};

		enum Kernel : uint8_t { Predict, Links, Collide, Anchor, Edges, KernelCount };
		// `At.z` of a `Links` dispatch.
		enum class LinkPass : uint32_t { Links, Tethers, Damp };
		// The sign bit of a link row's compliance: its ends lose their
		// stretching speed at the rate in their particle rows' w.
		constexpr uint32_t DAMPED = 0x80000000u;
		struct KernelSource {
			const char *Name;
			uint32_t Readonly, Writable;
		};
		constexpr std::array<KernelSource, KernelCount> CLOTH_KERNELS{{
			{"cloth-predict.comp", 2, 2},
			{"cloth-links.comp", 3, 2},
			{"cloth-collide.comp", 3, 1},
			{"cloth-anchor.comp", 2, 2},
			{"cloth-edges.comp", 4, 1},
		}};

		glm::vec4 Row(const core::Vector3 &v, float w) {
			return {v.X, v.Y, v.Z, w};
		}

		float Word(uint32_t value) {
			return std::bit_cast<float>(value);
		}

		using SheetKey = std::pair<uint32_t, uint64_t>;

		struct Slot {
			uint64_t Build = 0;
			std::shared_ptr<const scene::DeviceClothShape> Shape;
			uint32_t First = 0;
			uint32_t Count = 0;
			uint64_t Sequence = 0;
			core::Vector3 Shift;
			uint64_t Frame = 0;
		};

		struct Range {
			uint32_t First = 0, Count = 0;
		};

		// Particles on their way back.
		struct Flight {
			SDL_GPUFence *Fence = nullptr;
			std::vector<std::pair<SheetKey, Slot>> Slots;
			uint32_t Particles = 0;
		};
	}

	struct ClothStage::State {
		RendererAccess::Impl &Host;
		std::array<SDL_GPUComputePipeline *, KernelCount> Pipelines{};
		bool Loaded = false;
		uint64_t Frame = 0;
		std::map<SheetKey, Slot> Slots;
		uint32_t Particles = 0;
		std::vector<Range> Colours, EdgeColours;
		Range Tethers;
		// Whether any link held loses its stretching speed.
		bool Damped = false;

		SDL_GPUBuffer *ParticleRows = nullptr, *LinkRows = nullptr, *EdgeRows = nullptr, *Positions = nullptr,
					  *Previous = nullptr, *StepRows = nullptr;
		uint32_t StepBytes = 0;
		SDL_GPUTransferBuffer *Upload = nullptr, *Download = nullptr;
		uint32_t UploadBytes = 0, DownloadBytes = 0;
		Flight Back;
		std::map<SheetKey, scene::DeviceClothReturn> Returns;
		uint32_t Dispatches = 0;
		// Device time of timed runs, collected when resolved, never waited for.
		VulkanTimestamps Timestamps;
		bool Probed = false;
		std::vector<uint32_t> Timed;
		double DeviceMilliseconds = -1.0;

		explicit State(RendererAccess::Impl &host) : Host(host) {}

		// Whether the device has every kernel; loaded when first asked.
		bool Ready() {
			if (!Loaded && Host.Device != nullptr) {
				Loaded = true;
				ENGINE_PROFILE_CAT("cloth pipelines", core::ProfileCategory::Cloth);
				parallel::Jobs::For(
					CLOTH_KERNELS.size(),
					1,
					[this](size_t begin, size_t end) {
						for (size_t k = begin; k < end; ++k)
							Pipelines[k] = Host.LoadComputePipeline(
								CLOTH_KERNELS[k].Name,
								0,
								CLOTH_KERNELS[k].Readonly,
								0,
								CLOTH_KERNELS[k].Writable,
								GROUP,
								1
							);
					},
					2
				);
			}
			return std::all_of(Pipelines.begin(), Pipelines.end(), [](auto *p) { return p != nullptr; });
		}

		SDL_GPUBuffer *Make(size_t bytes) const {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			info.size = static_cast<uint32_t>(std::max<size_t>(bytes, 16));
			return gpu::CreateBuffer(Host.Device, &info);
		}

		void Drop(SDL_GPUBuffer *&buffer) const {
			if (buffer != nullptr) gpu::ReleaseBuffer(Host.Device, buffer);
			buffer = nullptr;
		}

		// A transfer buffer of at least `bytes` in place of `held`.
		bool Grow(SDL_GPUTransferBuffer *&held, uint32_t &size, size_t bytes, bool download) const {
			if (held != nullptr && size >= bytes) return true;
			if (held != nullptr) gpu::ReleaseTransferBuffer(Host.Device, held);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = download ? SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD : SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<uint32_t>(std::bit_ceil(std::max<size_t>(bytes, 256)));
			held = gpu::CreateTransferBuffer(Host.Device, &info);
			size = held != nullptr ? info.size : 0;
			return held != nullptr;
		}

		// Bytes for one place of one buffer.
		struct Sent {
			SDL_GPUBuffer *Into = nullptr;
			uint32_t Offset = 0;
			const void *Bytes = nullptr;
			uint32_t Size = 0;
		};

		bool Send(SDL_GPUCopyPass *copy, std::span<const Sent> sent) {
			size_t total = 0;
			for (const Sent &one : sent)
				total += one.Size;
			if (total == 0) return true;
			if (!Grow(Upload, UploadBytes, total, false)) return false;
			auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Host.Device, Upload, true));
			if (mapped == nullptr) return false;
			uint32_t at = 0;
			for (const Sent &one : sent) {
				std::memcpy(mapped + at, one.Bytes, one.Size);
				at += one.Size;
			}
			SDL_UnmapGPUTransferBuffer(Host.Device, Upload);
			at = 0;
			for (const Sent &one : sent) {
				if (one.Size == 0) continue;
				const SDL_GPUTransferBufferLocation from{Upload, at};
				const SDL_GPUBufferRegion into{one.Into, one.Offset, one.Size};
				gpu::UploadBuffer(copy, &from, &into, false, "cloth.sheets");
				at += one.Size;
			}
			return true;
		}

		bool Rebuild(SDL_GPUCommandBuffer *command, const std::map<SheetKey, Slot> &wanted);
		bool Step(SDL_GPUCommandBuffer *command, const std::map<SheetKey, const scene::DeviceClothSheet *> &);
		void ReadBack(SDL_GPUCommandBuffer *command);

		void Dispatch(
			SDL_GPUCommandBuffer *command,
			Kernel kernel,
			std::initializer_list<SDL_GPUBuffer *> reads,
			std::initializer_list<SDL_GPUBuffer *> writes,
			const ClothUniforms &uniforms,
			uint32_t count
		) {
			std::array<SDL_GPUStorageBufferReadWriteBinding, 2> bindings{};
			uint32_t at = 0;
			for (SDL_GPUBuffer *buffer : writes)
				bindings[at++].buffer = buffer;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, bindings.data(), at);
			if (pass == nullptr) return;
			SDL_BindGPUComputePipeline(pass, Pipelines[kernel]);
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads.begin(), uint32_t(reads.size()));
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(pass, (count + GROUP - 1) / GROUP, 1, 1);
			SDL_EndGPUComputePass(pass);
			++Dispatches;
		}
	};

	// Lays `wanted` out in new buffers. A sheet the old ones hold keeps its
	// particles where the device has them.
	bool ClothStage::State::Rebuild(SDL_GPUCommandBuffer *command, const std::map<SheetKey, Slot> &wanted) {
		std::map<SheetKey, Slot> next = wanted;
		uint32_t count = 0, sheet = 0;
		size_t links = 0, tethers = 0;
		for (auto &[key, slot] : next) {
			slot.First = count;
			slot.Count = static_cast<uint32_t>(slot.Shape->Positions.size());
			count += slot.Count;
			links += slot.Shape->Links.size();
			tethers += slot.Shape->Tethers.size();
		}
		std::vector<std::array<uint32_t, 4>> particles(count), rows, edges;
		std::vector<glm::vec4> positions(count), previous(count);
		rows.reserve(links + tethers);
		bool damped = false;
		for (const auto &[key, slot] : next) {
			const scene::DeviceClothShape &shape = *slot.Shape;
			for (uint32_t p = 0; p < slot.Count; ++p) {
				particles[slot.First + p] = {sheet, shape.Anchors[p], shape.Collides[p], 0u};
				positions[slot.First + p] = Row(shape.Positions[p], shape.InverseMasses[p]);
				previous[slot.First + p] = Row(shape.Previous[p], shape.InverseMasses[p]);
			}
			// A lattice's links share one rate, so its particles carry it.
			for (const scene::DeviceClothLink &link : shape.Links)
				if (link.Damping > 0.0f) {
					particles[slot.First + link.A][3] = particles[slot.First + link.B][3] =
						std::bit_cast<uint32_t>(link.Damping);
					damped = true;
				}
			++sheet;
		}
		const auto add = [](std::vector<std::array<uint32_t, 4>> &into,
							const Slot &slot,
							const scene::DeviceClothLink &link) {
			into.push_back(
				{slot.First + link.A,
				 slot.First + link.B,
				 std::bit_cast<uint32_t>(link.Rest),
				 std::bit_cast<uint32_t>(link.Compliance) | (link.Damping > 0.0f ? DAMPED : 0u)}
			);
		};
		// Each sheet's colour c joins every other's, so a colour stays one dispatch.
		const auto colour = [&](std::vector<std::array<uint32_t, 4>> &into,
								const std::vector<scene::DeviceClothLink> scene::DeviceClothShape::*list,
								const std::vector<uint32_t> scene::DeviceClothShape::*ends) {
			size_t colours = 0;
			for (const auto &[key, slot] : next)
				colours = std::max(colours, ((*slot.Shape).*ends).size());
			std::vector<Range> ranges;
			for (size_t c = 0; c < colours; ++c) {
				const auto first = static_cast<uint32_t>(into.size());
				for (const auto &[key, slot] : next) {
					const std::vector<uint32_t> &end = (*slot.Shape).*ends;
					if (c >= end.size()) continue;
					for (uint32_t l = c == 0 ? 0 : end[c - 1]; l < end[c]; ++l)
						add(into, slot, ((*slot.Shape).*list)[l]);
				}
				ranges.push_back({first, static_cast<uint32_t>(into.size()) - first});
			}
			return ranges;
		};
		std::vector<Range> ranges =
			colour(rows, &scene::DeviceClothShape::Links, &scene::DeviceClothShape::ColourEnds);
		std::vector<Range> edgeRanges =
			colour(edges, &scene::DeviceClothShape::Edges, &scene::DeviceClothShape::EdgeColourEnds);
		const Range held{static_cast<uint32_t>(rows.size()), static_cast<uint32_t>(tethers)};
		for (const auto &[key, slot] : next)
			for (const scene::DeviceClothLink &tether : slot.Shape->Tethers)
				add(rows, slot, tether);

		SDL_GPUBuffer *particleRows = Make(size_t(count) * 16), *linkRows = Make(rows.size() * 16),
					  *edgeRows = Make(edges.size() * 16), *newPositions = Make(size_t(count) * 16),
					  *newPrevious = Make(size_t(count) * 16);
		SDL_GPUCopyPass *copy = nullptr;
		const bool made = particleRows != nullptr && linkRows != nullptr && edgeRows != nullptr &&
						  newPositions != nullptr && newPrevious != nullptr &&
						  (copy = SDL_BeginGPUCopyPass(command)) != nullptr;
		const auto bytes = [](const auto &values) { return uint32_t(values.size() * sizeof(values[0])); };
		const std::array<Sent, 5> sent{{
			{particleRows, 0, particles.data(), bytes(particles)},
			{linkRows, 0, rows.data(), bytes(rows)},
			{edgeRows, 0, edges.data(), bytes(edges)},
			{newPositions, 0, positions.data(), bytes(positions)},
			{newPrevious, 0, previous.data(), bytes(previous)},
		}};
		if (!made || !Send(copy, sent)) {
			if (copy != nullptr) SDL_EndGPUCopyPass(copy);
			for (SDL_GPUBuffer *buffer : {particleRows, linkRows, edgeRows, newPositions, newPrevious})
				Drop(buffer);
			return false;
		}
		for (auto &[key, slot] : next) {
			const auto old = Slots.find(key);
			if (old == Slots.end() || old->second.Build != slot.Build) continue;
			slot.Sequence = old->second.Sequence;
			slot.Shift = old->second.Shift;
			for (const auto &[from, into] :
				 {std::pair(Positions, newPositions), std::pair(Previous, newPrevious)}) {
				const SDL_GPUBufferLocation source{from, old->second.First * 16};
				const SDL_GPUBufferLocation destination{into, slot.First * 16};
				SDL_CopyGPUBufferToBuffer(copy, &source, &destination, slot.Count * 16, false);
			}
		}
		SDL_EndGPUCopyPass(copy);
		for (SDL_GPUBuffer **buffer : {&ParticleRows, &LinkRows, &EdgeRows, &Positions, &Previous})
			Drop(*buffer);
		ParticleRows = particleRows;
		LinkRows = linkRows;
		EdgeRows = edgeRows;
		Positions = newPositions;
		Previous = newPrevious;
		Particles = count;
		Slots = std::move(next);
		Colours = std::move(ranges);
		EdgeColours = std::move(edgeRanges);
		Tethers = held;
		Damped = damped;
		return true;
	}

	bool ClothStage::State::Step(
		SDL_GPUCommandBuffer *command, const std::map<SheetKey, const scene::DeviceClothSheet *> &sheets
	) {
		// What each slot has yet to take, oldest first.
		std::vector<std::vector<const scene::DeviceClothStep *>> due(Slots.size());
		size_t rounds = 0, index = 0;
		for (const auto &[key, slot] : Slots) {
			if (const auto named = sheets.find(key); named != sheets.end())
				for (const auto &step : named->second->Steps)
					if (step->Sequence > slot.Sequence) due[index].push_back(step.get());
			rounds = std::max(rounds, due[index++].size());
		}
		if (rounds == 0) return false;

		std::vector<glm::vec4> rows(rounds * Slots.size() * SHEET_ROWS, glm::vec4(0.0f));
		struct Most {
			uint32_t Substeps = 0;
			bool Pulls = false, Colliders = false, Anchors = false;
		};
		std::vector<Most> most(rounds);
		index = 0;
		for (auto &[key, slot] : Slots) {
			for (size_t round = 0; round < due[index].size(); ++round) {
				const scene::DeviceClothStep &step = *due[index][round];
				const float h = step.Seconds / float(step.Substeps);
				const bool pulls = std::any_of(step.Anchors.begin(), step.Anchors.end(), [](const auto &a) {
					return a.Strength > 0.0f && a.Strength < 1.0f;
				});
				const auto anchors = static_cast<uint32_t>(rows.size());
				for (const scene::DeviceClothAnchor &anchor : step.Anchors) {
					rows.push_back(Row(anchor.From, 0.0f));
					rows.push_back(Row(anchor.Target, anchor.Strength));
				}
				const auto colliders = static_cast<uint32_t>(rows.size());
				for (const scene::DeviceClothCollider &collider : step.Colliders) {
					const glm::quat from = collider.From.Rotation(), to = collider.Frame.Rotation();
					rows.push_back(Row(collider.From.Position, float(collider.Shape)));
					rows.emplace_back(from.x, from.y, from.z, from.w);
					rows.push_back(Row(collider.Frame.Position, collider.Friction));
					rows.emplace_back(to.x, to.y, to.z, to.w);
					rows.push_back(Row(collider.Size, 0.0f));
				}
				glm::vec4 *const row = &rows[(round * Slots.size() + index) * SHEET_ROWS];
				row[0] = Row(step.Gravity, h);
				row[1] = Row(step.Wind, 1.0f - std::exp(-std::max(0.0f, step.WindDrag) * h));
				row[2] = {std::pow(std::clamp(step.Damping, 0.0f, 1.0f), h), step.Thickness, 0.0f, 0.0f};
				row[3] = {
					Word(step.Substeps),
					Word(colliders),
					Word(static_cast<uint32_t>(step.Colliders.size())),
					0.0f
				};
				row[4] = Row(step.Shift - slot.Shift, pulls ? 1.0f : 0.0f);
				row[5] = {Word(anchors), 0.0f, 0.0f, 0.0f};
				slot.Shift = step.Shift;
				slot.Sequence = step.Sequence;
				Most &top = most[round];
				top.Substeps = std::max(top.Substeps, step.Substeps);
				top.Pulls = top.Pulls || pulls;
				top.Colliders = top.Colliders || !step.Colliders.empty();
				top.Anchors = top.Anchors || !step.Anchors.empty();
			}
			++index;
		}

		const auto size = static_cast<uint32_t>(rows.size() * sizeof(glm::vec4));
		if (StepRows == nullptr || StepBytes < size) {
			Drop(StepRows);
			StepBytes = std::bit_ceil(size);
			StepRows = Make(StepBytes);
			if (StepRows == nullptr) {
				StepBytes = 0;
				return false;
			}
		}
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const Sent sent{StepRows, 0, rows.data(), size};
		const bool uploaded = Send(copy, std::span(&sent, 1));
		SDL_EndGPUCopyPass(copy);
		if (!uploaded) return false;

		const auto sheetCount = static_cast<uint32_t>(Slots.size());
		for (uint32_t round = 0; round < rounds; ++round) {
			const Most &top = most[round];
			for (uint32_t substep = 0; substep < top.Substeps; ++substep) {
				ClothUniforms uniforms;
				uniforms.Counts = {Particles, sheetCount, 0, Particles};
				uniforms.At = {round, substep, 0, 0};
				Dispatch(
					command, Predict, {ParticleRows, StepRows}, {Positions, Previous}, uniforms, Particles
				);
				const auto links = [&](const Range &range, LinkPass pass) {
					if (range.Count == 0) return;
					uniforms.Counts[2] = range.First;
					uniforms.Counts[3] = range.Count;
					uniforms.At[2] = static_cast<uint32_t>(pass);
					Dispatch(
						command,
						Links,
						{ParticleRows, StepRows, LinkRows},
						{Positions, Previous},
						uniforms,
						range.Count
					);
				};
				const auto edges = [&](const Range &range) {
					if (range.Count == 0 || !top.Colliders) return;
					uniforms.Counts[2] = range.First;
					uniforms.Counts[3] = range.Count;
					Dispatch(
						command,
						Edges,
						{ParticleRows, StepRows, EdgeRows, Previous},
						{Positions},
						uniforms,
						range.Count
					);
				};
				const auto collide = [&](uint32_t again) {
					if (!top.Colliders) return;
					uniforms.At[2] = again;
					Dispatch(
						command, Collide, {ParticleRows, StepRows, Previous}, {Positions}, uniforms, Particles
					);
				};
				for (const Range &colour : Colours)
					links(colour, LinkPass::Links);
				links(Tethers, LinkPass::Tethers);
				// Links against shapes first, so the particles' own test has the last word.
				// Four coloured dispatches a substep, about 0.15 ms for 64 flags of 32 x 32
				// where the point test's one costs 0.01: dispatch count is its limit.
				for (const Range &colour : EdgeColours)
					edges(colour);
				collide(0);
				if (top.Anchors) {
					Dispatch(
						command, Anchor, {ParticleRows, StepRows}, {Positions, Previous}, uniforms, Particles
					);
					if (top.Pulls) collide(1);
				}
				// Once a substep is solved, as `DampSprings` is after each of the CPU's.
				if (Damped)
					for (const Range &colour : Colours)
						links(colour, LinkPass::Damp);
			}
		}
		return true;
	}

	// Asks for every particle, unless the last ones asked for are still coming.
	void ClothStage::State::ReadBack(SDL_GPUCommandBuffer *command) {
		const uint32_t bytes = Particles * 16;
		if (!Grow(Download, DownloadBytes, size_t(bytes) * 2, true)) return;
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return;
		uint32_t at = 0;
		for (SDL_GPUBuffer *buffer : {Positions, Previous}) {
			const SDL_GPUBufferRegion from{buffer, 0, bytes};
			const SDL_GPUTransferBufferLocation into{Download, at};
			gpu::DownloadBuffer(copy, &from, &into, "cloth.particles");
			at += bytes;
		}
		SDL_EndGPUCopyPass(copy);
		Back.Slots.assign(Slots.begin(), Slots.end());
		Back.Particles = Particles;
	}

	ClothStage::ClothStage(RendererAccess::Impl &host) : Held(std::make_unique<State>(host)) {}

	ClothStage::~ClothStage() {
		Shutdown();
	}

	void ClothStage::Run(std::span<const ClothSheetView> sheets, bool timed) {
		State &state = *Held;
		ENGINE_PROFILE_CAT("device cloth", core::ProfileCategory::Cloth);
		++state.Frame;
		state.Dispatches = 0;
		if ((sheets.empty() && state.Slots.empty()) || !state.Ready()) return;

		std::map<SheetKey, const scene::DeviceClothSheet *> named;
		for (const ClothSheetView &view : sheets)
			named.emplace(SheetKey{view.World.Id(), view.Sheet->Group}, view.Sheet);
		std::map<SheetKey, Slot> wanted;
		bool changed = false;
		for (auto &[key, slot] : state.Slots) {
			if (named.contains(key)) slot.Frame = state.Frame;
			if (state.Frame - slot.Frame > CLOTH_IDLE_FRAMES)
				changed = true;
			else
				wanted.emplace(key, slot);
		}
		for (const auto &[key, sheet] : named) {
			Slot &slot = wanted[key];
			slot.Frame = state.Frame;
			if (slot.Build == sheet->Build && slot.Shape == sheet->Shape) continue;
			// A new shape of the same build is retuned links: its particles stay.
			if (slot.Build != sheet->Build) {
				slot.Sequence = 0;
				slot.Shift = {};
			}
			slot.Build = sheet->Build;
			slot.Shape = sheet->Shape;
			changed = true;
		}
		if (wanted.empty()) {
			Shutdown();
			return;
		}
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(state.Host.Device);
		if (command == nullptr) return;
		uint32_t timing = VulkanTimestamps::NO_SLOT;
		if (timed) {
			if (!state.Probed) {
				state.Probed = true;
				(void)state.Timestamps.Probe(state.Host.Device);
			}
			timing = state.Timestamps.Begin(command);
			if (timing != VulkanTimestamps::NO_SLOT) state.Timestamps.Mark(command);
		}
		if (changed) ENGINE_DELTA("render.cloth.build");
		if (changed && !state.Rebuild(command, wanted)) {
			ENGINE_ERROR("device cloth: {}", SDL_GetError());
			if (timing != VulkanTimestamps::NO_SLOT) state.Timestamps.Abandon(timing);
			SDL_CancelGPUCommandBuffer(command);
			return;
		}
		const bool stepped = state.Step(command, named);
		const bool read = stepped && state.Back.Fence == nullptr;
		if (read) state.ReadBack(command);
		if (timing != VulkanTimestamps::NO_SLOT) {
			state.Timestamps.Mark(command);
			state.Timestamps.Submitted(timing);
			state.Timed.push_back(timing);
		}
		if (read)
			state.Back.Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		else
			SDL_SubmitGPUCommandBuffer(command);
	}

	void ClothStage::Poll() {
		State &state = *Held;
		for (auto at = state.Timed.begin(); at != state.Timed.end();) {
			std::array<double, VulkanTimestamps::MARKS> times{};
			uint32_t count = 0;
			if (!state.Timestamps.Collect(*at, times.data(), count)) {
				++at;
				continue;
			}
			at = state.Timed.erase(at);
			if (count < 2) continue;
			state.DeviceMilliseconds = VulkanTimestamps::Between(times.data(), 0, count - 1) * 1e-6;
			core::GpuFrameGraph::Report("gpu device cloth", static_cast<float>(state.DeviceMilliseconds));
		}
		Flight &back = state.Back;
		if (back.Fence == nullptr || !SDL_QueryGPUFence(state.Host.Device, back.Fence)) return;
		SDL_ReleaseGPUFence(state.Host.Device, back.Fence);
		back.Fence = nullptr;
		const auto *rows = static_cast<const glm::vec4 *>(
			SDL_MapGPUTransferBuffer(state.Host.Device, state.Download, false)
		);
		if (rows == nullptr) return;
		for (const auto &[key, slot] : back.Slots) {
			scene::DeviceClothReturn &moved = state.Returns[key];
			moved.Group = key.second;
			moved.Build = slot.Build;
			moved.Sequence = slot.Sequence;
			moved.Shift = slot.Shift;
			const auto take = [&](const glm::vec4 *from, std::vector<core::Vector3> &into) {
				into.resize(slot.Count);
				for (uint32_t p = 0; p < slot.Count; ++p)
					into[p] = {from[p].x, from[p].y, from[p].z};
			};
			take(rows + slot.First, moved.Positions);
			take(rows + back.Particles + slot.First, moved.Previous);
		}
		SDL_UnmapGPUTransferBuffer(state.Host.Device, state.Download);
	}

	void ClothStage::Publish(const ecs::Store &store, core::Name world) {
		State &state = *Held;
		if (!state.Ready()) return;
		scene::OfferDeviceCloth(store);
		for (auto at = state.Returns.begin(); at != state.Returns.end();) {
			if (at->first.first != world.Id()) {
				++at;
				continue;
			}
			scene::ReturnDeviceCloth(store, std::move(at->second));
			at = state.Returns.erase(at);
		}
	}

	SDL_GPUBuffer *ClothStage::Positions() const {
		return Held->Positions;
	}

	uint32_t ClothStage::FirstOf(core::Name world, const scene::DeviceClothSheet &sheet) const {
		const auto found = Held->Slots.find({world.Id(), sheet.Group});
		return found != Held->Slots.end() && found->second.Build == sheet.Build ? found->second.First
																				: NO_CLOTH_SLOT;
	}

	uint32_t ClothStage::Particles() const {
		return Held->Particles;
	}

	uint32_t ClothStage::Dispatches() const {
		return Held->Dispatches;
	}

	double ClothStage::DeviceMilliseconds() const {
		return Held->DeviceMilliseconds;
	}

	void ClothStage::Shutdown() {
		State &state = *Held;
		if (state.Host.Device == nullptr) return;
		if (state.Back.Fence != nullptr) {
			SDL_WaitForGPUFences(state.Host.Device, true, &state.Back.Fence, 1);
			SDL_ReleaseGPUFence(state.Host.Device, state.Back.Fence);
		}
		state.Back = {};
		// Timestamps are released with the pools, which a timed run in flight may still write.
		if (!state.Timed.empty()) SDL_WaitForGPUIdle(state.Host.Device);
		state.Timestamps.Shutdown();
		state.Timed.clear();
		state.Probed = false;
		for (SDL_GPUBuffer **buffer :
			 {&state.ParticleRows,
			  &state.LinkRows,
			  &state.EdgeRows,
			  &state.Positions,
			  &state.Previous,
			  &state.StepRows})
			state.Drop(*buffer);
		for (SDL_GPUTransferBuffer **buffer : {&state.Upload, &state.Download}) {
			if (*buffer != nullptr) gpu::ReleaseTransferBuffer(state.Host.Device, *buffer);
			*buffer = nullptr;
		}
		for (SDL_GPUComputePipeline *&pipeline : state.Pipelines) {
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Host.Device, pipeline);
			pipeline = nullptr;
		}
		state.StepBytes = state.UploadBytes = state.DownloadBytes = 0;
		state.Particles = 0;
		state.Loaded = false;
		state.Slots.clear();
		state.Returns.clear();
	}
}
