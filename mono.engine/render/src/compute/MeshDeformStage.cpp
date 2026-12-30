// See `MeshDeformStage.hpp`. The kernels are `resources/shaders/deform-*.comp`
// and their CPU twins `scene::meshdeform`.

#include "compute/MeshDeformStage.hpp"

#include "RenderSettings.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "compute/ClothStage.hpp"
#include "compute/ComputeGraph.hpp"
#include "compute/ScriptComputeBridge.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/View.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/deform/MeshDeformKernels.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

namespace engine::render {
	namespace meshdeform_detail {
		namespace md = scene::meshdeform;

		// The uniform block of `deform-common.glsl`.
		struct alignas(16) DeformUniforms {
			glm::vec4 Position{0.0f};
			glm::vec4 Rotation{0.0f, 0.0f, 0.0f, 1.0f};
			glm::vec4 Scale{1.0f};
			glm::uvec4 Counts{0u};
			glm::uvec4 Slots{0u};
			glm::uvec4 More{0u};
			glm::vec4 A{0.0f};
			glm::vec4 B{0.0f};
			glm::vec4 C{0.0f};
			glm::vec4 D{0.0f};
		};
		static_assert(sizeof(DeformUniforms) == 160);

		constexpr uint32_t NONE = 0xFFFFFFFFu;

		// What a part has that asks for a kernel, as bits.
		enum KernelUse : uint32_t {
			USE_ALWAYS = 1u << 0u,
			USE_CLOTH = 1u << 1u,
			USE_TENSION = 1u << 2u,
			USE_CONTACT = 1u << 3u,
			USE_SELF_CONTACT = 1u << 4u,
			USE_PROGRAM = 1u << 5u,
			USE_WRINKLE = 1u << 6u,
		};

		struct KernelRow {
			std::string_view Name;
			uint32_t Readonly = 0, Writable = 0, Threads = 64;
			// Any of these makes it before it is dispatched.
			uint32_t Uses = 0;
		};
		constexpr std::array KERNELS{
			KernelRow{"deform-skin.comp", 7, 2, 64, USE_ALWAYS},
			KernelRow{"deform-triangles.comp", 4, 1, 64, USE_ALWAYS},
			KernelRow{"deform-normals.comp", 3, 1, 64, USE_ALWAYS},
			KernelRow{"deform-store.comp", 4, 1, 64, USE_ALWAYS},
			KernelRow{"deform-cloth.comp", 3, 1, 64, USE_CLOTH},
			KernelRow{"deform-tension.comp", 3, 2, 64, USE_TENSION | USE_WRINKLE},
			KernelRow{"deform-contact-depth.comp", 5, 1, 256, USE_CONTACT},
			KernelRow{"deform-contact-target.comp", 8, 2, 64, USE_CONTACT},
			KernelRow{"deform-contact-spread.comp", 4, 1, 64, USE_CONTACT},
			KernelRow{"deform-contact-volume.comp", 5, 1, 256, USE_CONTACT},
			KernelRow{"deform-contact-apply.comp", 7, 3, 64, USE_CONTACT},
			KernelRow{"deform-contact-report.comp", 7, 1, 256, USE_CONTACT},
			KernelRow{"deform-self-count.comp", 3, 1, 64, USE_SELF_CONTACT},
			KernelRow{"deform-self-scan.comp", 2, 1, 256, USE_SELF_CONTACT},
			KernelRow{"deform-self-scatter.comp", 3, 1, 64, USE_SELF_CONTACT},
			KernelRow{"deform-self-query.comp", 5, 1, 64, USE_SELF_CONTACT},
			KernelRow{"deform-channel.comp", 3, 1, 64, USE_PROGRAM},
			KernelRow{"deform-wrinkle-attach.comp", 5, 3, 64, USE_WRINKLE},
			KernelRow{"deform-wrinkle-solve.comp", 4, 1, 64, USE_WRINKLE},
			KernelRow{"deform-wrinkle-finish.comp", 5, 3, 64, USE_WRINKLE},
		};

		uint32_t UsesOf(const scene::MeshDeformRow &row) {
			uint32_t uses = USE_ALWAYS;
			if (row.Cloth) uses |= USE_CLOTH;
			if (row.Wrinkle) uses |= USE_WRINKLE;
			for (const scene::DeformStep &step : row.Steps)
				switch (step.Kind) {
				case scene::DeformStepKind::Tension:
					uses |= USE_TENSION;
					break;
				case scene::DeformStepKind::SkinContact:
					uses |= USE_CONTACT | (step.Contact.SelfContact ? uint32_t(USE_SELF_CONTACT) : 0u);
					break;
				case scene::DeformStepKind::Program:
					uses |= USE_PROGRAM;
					break;
				}
			return uses;
		}
		// `deform-self-grid.glsl`'s cell count.
		constexpr uint32_t SELF_GRID_CELLS = 65536u;
		// `deform-common.glsl`'s rows per contactor.
		constexpr uint32_t CONTACTOR_ROWS = 5;
		// Rows a drawn vertex takes in the draw buffer: position, normal, four channels.
		constexpr uint32_t DRAW_ROWS = 6;
		// A part left out of every view this many frames gives its buffers back.
		constexpr uint64_t IDLE_FRAMES = 120;
		// Download buffers kept for reuse once their readback was read.
		constexpr size_t SPARE_DOWNLOADS = 4;
		// The longest step a spring or filter takes, so a hitch cannot launch one.
		constexpr float LONGEST_STEP = 0.1f;

		// Words of the topology header, as `deform-common.glsl` names them.
		enum TopologyField : uint32_t {
			VERTICES,
			TRIANGLES,
			CORNERS,
			GROUP,
			TRIANGLE_START,
			TRIANGLE_RING,
			NORMAL_START,
			NORMAL_RING,
			NEIGHBOUR_START,
			NEIGHBOUR_RING,
			NEIGHBOUR_WEIGHT,
			VERTEX_AREA,
			BOUNDARY,
			RESERVED,
			BEND_START,
			BEND_RING,
			BEND_REST,
			EDGE_REST,
			BASE_TRIANGLE,
			BARYCENTRIC,
			COORDINATES,
			PINNED,
			COARSE_CORNERS,
			HEADER = 32,
		};

		// Appends `values` to `words` and records where they start.
		template <class T>
		void Field(std::vector<uint32_t> &words, TopologyField field, std::span<const T> values) {
			static_assert(sizeof(T) % 4 == 0);
			words[field] = static_cast<uint32_t>(words.size());
			const size_t at = words.size();
			words.resize(at + values.size() * (sizeof(T) / 4));
			if (!values.empty()) std::memcpy(words.data() + at, values.data(), values.size() * sizeof(T));
		}

		std::vector<uint32_t> PackTopology(const md::Topology &topology, const md::WrinkleTopology *wrinkle) {
			std::vector<uint32_t> words(HEADER, 0u);
			words[VERTICES] = topology.VertexCount;
			words[TRIANGLES] = static_cast<uint32_t>(topology.Triangles.size() / 3);
			Field<uint32_t>(words, CORNERS, topology.Triangles);
			Field<uint32_t>(words, GROUP, topology.Group);
			Field<uint32_t>(words, TRIANGLE_START, topology.TriangleStart);
			Field<uint32_t>(words, TRIANGLE_RING, topology.TriangleRing);
			Field<uint32_t>(words, NORMAL_START, topology.NormalStart);
			Field<uint32_t>(words, NORMAL_RING, topology.NormalRing);
			Field<uint32_t>(words, NEIGHBOUR_START, topology.NeighbourStart);
			Field<uint32_t>(words, NEIGHBOUR_RING, topology.NeighbourRing);
			Field<float>(words, NEIGHBOUR_WEIGHT, topology.NeighbourWeight);
			Field<float>(words, VERTEX_AREA, topology.VertexArea);
			std::vector<uint32_t> boundary(topology.Boundary.begin(), topology.Boundary.end());
			Field<uint32_t>(words, BOUNDARY, boundary);
			if (wrinkle != nullptr) {
				Field<uint32_t>(words, BEND_START, wrinkle->BendStart);
				Field<uint32_t>(words, BEND_RING, wrinkle->BendRing);
				Field<float>(words, BEND_REST, wrinkle->BendRest);
				Field<float>(words, EDGE_REST, wrinkle->EdgeRest);
				Field<uint32_t>(words, BASE_TRIANGLE, wrinkle->BaseTriangle);
				Field<glm::vec3>(words, BARYCENTRIC, wrinkle->Barycentric);
				Field<glm::vec2>(words, COORDINATES, wrinkle->Coordinates);
				std::vector<uint32_t> pinned(wrinkle->Pinned.begin(), wrinkle->Pinned.end());
				Field<uint32_t>(words, PINNED, pinned);
				Field<uint32_t>(words, COARSE_CORNERS, wrinkle->CoarseTriangles);
			}
			return words;
		}

		// Two rows per triangle: `U^-1`, then the rest area in x.
		std::vector<glm::vec4> PackTensionRest(const md::TensionRest &rest) {
			std::vector<glm::vec4> rows(rest.Inverse.size() * 2);
			for (size_t triangle = 0; triangle < rest.Inverse.size(); ++triangle) {
				rows[triangle * 2] = rest.Inverse[triangle];
				rows[triangle * 2 + 1] = glm::vec4(rest.Area[triangle], 0.0f, 0.0f, 0.0f);
			}
			return rows;
		}

		uint32_t Reference(scene::AttributeRef reference) {
			return reference.IsValid() ? uint32_t(reference.Channel) * 4u + uint32_t(reference.Component)
									   : NONE;
		}

		uint32_t Groups(uint32_t count, uint32_t local) {
			return std::max(1u, (count + local - 1) / local);
		}

		struct Buffer {
			SDL_GPUBuffer *Handle = nullptr;
			uint32_t Bytes = 0;
		};

		struct TensionGpu {
			uint64_t Source = 0;
			Buffer State, Rest;
			// What the rest frames were built from: source, attribute, scale.
			uint64_t RestKey = 0;
			bool Primed = false;
			uint64_t Frame = 0;
		};

		struct ContactGpu {
			uint64_t Source = 0;
			Buffer Work, DisplacementA, DisplacementB, State, Sums, Depths, Reports, Contactors, SelfPairs,
				Grid;
			bool Primed = false;
			// World seconds the contact last touched anything; it runs until settled after.
			double LastTouch = -1.0e9;
			uint64_t Frame = 0;
		};

		struct ProgramGpu {
			uint64_t Source = 0;
			core::Name Program;
			uint64_t Revision = 0;
			computegraph::Program Code;
			std::vector<ComputeKernelBinary> Binaries;
			std::vector<SDL_GPUComputePipeline *> Pipelines;
			std::vector<uint32_t> Readonly, Writable;
			// The document's own buffers by name, kept across frames.
			std::map<std::string, Buffer> Owned;
			bool Failed = false;
			uint64_t Frame = 0;
		};

		// What a part's static buffers are worked out from, copied out of the mesh
		// table so that a task can do it.
		struct StaticSource {
			assets::MeshData Mesh;
			std::array<std::vector<glm::vec2>, 4> Attributes;
			glm::vec3 Centre{0.0f}, Scale{1.0f};
			// Vertices of one face of a solved lattice, or none.
			std::optional<uint32_t> Cloth;
		};

		// The same worked out, with the rows that go up to the device.
		struct StaticBake {
			uint32_t VertexCount = 0, IndexCount = 0;
			glm::vec3 Scale{0.0f};
			bool Cloth = false;
			md::Topology Topology;
			std::vector<glm::vec3> Rest, RestNormals;
			std::vector<glm::vec2> UVs;
			std::array<std::vector<glm::vec2>, 4> RestAttributes;
			float LargestRadius = 0.0f;
			std::vector<uint32_t> Words, Adjacency, Active;
			std::vector<glm::vec4> Rows, Tension;
		};

		struct Entry {
			core::Name World;
			uint64_t Part = 0;
			uint64_t Frame = 0;
			// The topology and rest shape the static buffers were built from.
			uint32_t VertexCount = 0, IndexCount = 0;
			glm::vec3 Scale{0.0f};
			int32_t VertexOffset = -1;
			bool Built = false;
			// Built as a lattice the device solves.
			bool Cloth = false;
			md::Topology Topology;
			std::vector<glm::vec3> Rest, RestNormals;
			std::vector<glm::vec2> UVs;
			// The first two floats of each channel the mesh came with, which tension reads.
			std::array<std::vector<glm::vec2>, 4> RestAttributes;
			float LargestRadius = 0.0f;
			// The above on its way, for a part that was new last frame.
			std::optional<parallel::Arrival<StaticBake>> Baking;
			// The targets `MorphWords` was built from, their weights this frame
			// and whether any is away from what the mesh already holds.
			std::shared_ptr<const std::vector<assets::MorphTarget>> Morphs;
			bool Morphed = false;
			Buffer MorphWords, MorphWeights;
			Buffer TopologyWords, RestRows, TensionRest, Frames, Attributes, Palette, Adjacency, Active;
			std::array<Buffer, 2> Deformed;
			uint32_t Current = 0;
			bool Primed = false;
			double Seconds = 0.0;
			std::vector<TensionGpu> Tensions;
			std::vector<ContactGpu> Contacts;
			std::vector<ProgramGpu> Programs;
			// WrinkleMesh.
			int32_t Subdivision = -1;
			md::WrinkleTopology Fine;
			core::Name FineName, FineOwner;
			Buffer FineTopology, FineRest, Anchors, GuessA, GuessB, Offsets, FineDeformed, FineAttributes,
				FineFrames, WrinkleTension;
			bool WrinklePrimed = false;
			// The record this frame and the drawn mesh's first vertex.
			uint32_t Record = NONE;
			int32_t DrawnFirst = 0;
			uint32_t DrawnCount = 0;
		};

		struct DeformKey {
			uint32_t World = 0;
			uint64_t Part = 0;
			bool operator<(const DeformKey &other) const {
				return World != other.World ? World < other.World : Part < other.Part;
			}
		};

		// One readback in flight.
		struct Pending {
			SDL_GPUFence *Fence = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t TransferBytes = 0;
			struct Slice {
				SDL_GPUBuffer *From = nullptr;
				// For positions, the drawn attributes too, at `AttributesOffset`.
				SDL_GPUBuffer *Attributes = nullptr;
				uint32_t AttributesOffset = 0;
				core::Name World;
				uint64_t Part = 0;
				uint64_t Contact = 0;
				bool Positions = false;
				uint32_t Offset = 0;
				uint32_t Count = 0;
				double Seconds = 0.0;
				std::vector<uint64_t> Sources;
			};
			std::vector<Slice> Slices;
		};

		struct Published {
			double Seconds = -1.0;
			std::vector<core::Vector3> Positions;
			std::vector<float> Attributes;
		};

		struct PublishedContacts {
			double Seconds = -1.0;
			std::vector<scene::ContactReport> Reports;
		};
	}

	using namespace meshdeform_detail;

	struct MeshDeformStage::State {
		RendererAccess::Impl &Host;
		ClothStage Cloth;
		std::map<DeformKey, Entry> Entries;
		uint64_t Frame = 0;
		Buffer Draw, Bricks, Empty;
		// The bytes of `Draw` this frame's records and vertices fill.
		uint32_t DrawUsed = 0;
		uint64_t BrickKey = 0;
		std::vector<std::pair<DeformKey, uint32_t>> Records;
		std::unordered_map<std::string_view, SDL_GPUComputePipeline *> Pipelines;
		// Kernels being made, and the uses whose kernels were begun.
		struct Warmed {
			std::string_view Name;
			parallel::Arrival<SDL_GPUComputePipeline *> Pipeline;
		};
		std::vector<Warmed> Warming;
		uint32_t WarmedUses = 0;
		// Whether an entry waits for its rest shape.
		bool Baking = false;
		SDL_GPUTransferBuffer *Upload = nullptr;
		uint32_t UploadBytes = 0;
		std::vector<Pending> InFlight;
		// Download buffers whose readback was read, kept for the next one:
		// creating a buffer of a few megabytes every frame cost more than
		// reading it back.
		std::vector<std::pair<SDL_GPUTransferBuffer *, uint32_t>> SpareDownloads;
		uint64_t DownloadFrame = 0;
		std::map<std::pair<uint32_t, uint64_t>, Published> Positions;
		std::map<std::pair<uint32_t, uint64_t>, PublishedContacts> Contacts;
		MeshDeformStatistics Statistics;
		// Device time from timestamps around the stage's work, collected when
		// resolved (never waited for), reported to the GPU frame graph, and
		// logged every two seconds with `render.deform-timing` on.
		VulkanTimestamps Timestamps;
		bool TimestampsProbed = false;
		std::vector<uint32_t> TimedSlots;
		bool Timing = core::Config::Read(settings::DEFORM_TIMING).Boolean;
		double TimingLogged = 0.0;
		std::vector<double> TimingSamples;
		// Last, so that its tasks end before what they use.
		parallel::TaskScope Builds{
			"mesh deform", parallel::TaskLane::Background, core::ProfileCategory::Cloth
		};

		explicit State(RendererAccess::Impl &host) : Host(host), Cloth(host) {}

		SDL_GPUDevice *Device() const {
			return Host.Device;
		}

		static ComputeShape ShapeOf(const KernelRow &kernel) {
			return {kernel.Name, 0, kernel.Readonly, 0, kernel.Writable, kernel.Threads, 1, 1};
		}

		SDL_GPUComputePipeline *Pipeline(std::string_view name) {
			auto found = Pipelines.find(name);
			if (found == Pipelines.end() && !Warming.empty()) {
				CollectPipelines();
				found = Pipelines.find(name);
			}
			if (found != Pipelines.end()) return found->second;
			const auto kernel = std::ranges::find(KERNELS, name, &KernelRow::Name);
			SDL_GPUComputePipeline *pipeline =
				kernel == KERNELS.end() ? nullptr : Host.MakeComputePipeline(ShapeOf(*kernel));
			Pipelines.emplace(name, pipeline);
			return pipeline;
		}

		// Begins the kernels of uses not seen before. A part is drawn undeformed in
		// the frame it first shows, so they have that frame to be made in.
		void Warm(uint32_t uses) {
			const uint32_t fresh = uses & ~WarmedUses;
			if (fresh == 0) return;
			WarmedUses |= fresh;
			for (const KernelRow &kernel : KERNELS) {
				if ((kernel.Uses & fresh) == 0 || Pipelines.contains(kernel.Name) ||
					std::ranges::any_of(Warming, [&](const Warmed &made) {
						return made.Name == kernel.Name;
					}))
					continue;
				Warming.push_back({kernel.Name, Builds.Start("mesh deform pipeline", [this, &kernel] {
									   return Host.MakeComputePipeline(ShapeOf(kernel));
								   })});
			}
		}

		// Waits for the kernels begun and keeps them.
		void CollectPipelines() {
			ENGINE_PROFILE_CAT("wait for mesh deform builds", core::ProfileCategory::Idle);
			Builds.Join();
			for (const Warmed &made : Warming)
				Pipelines.emplace(made.Name, made.Pipeline.Take());
			Warming.clear();
		}

		// Takes in what the last frame began: its kernels, and the rest shapes of the
		// parts that were new in it. Waiting here, and not looking whether they are
		// there, keeps the frame a part is first deformed in the same on every machine.
		void CollectBuilds() {
			if (Warming.empty() && !Baking) return;
			CollectPipelines();
			Baking = false;
			ENGINE_PROFILE_CAT("mesh deform upload rest", core::ProfileCategory::Cloth);
			for (auto &[key, entry] : Entries)
				if (entry.Baking) {
					StaticBake bake = entry.Baking->Take();
					entry.Baking.reset();
					(void)FinishStatic(entry, std::move(bake));
				}
		}

		bool Ensure(Buffer &buffer, size_t bytes, bool draw = false) {
			bytes = std::max<size_t>(bytes, 16);
			if (buffer.Handle != nullptr && buffer.Bytes >= bytes) return true;
			if (bytes > 512u * 1024u * 1024u) return false;
			Release(buffer);
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
						 SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
						 (draw ? SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ : 0u);
			info.size = static_cast<uint32_t>(draw ? std::bit_ceil(bytes) : bytes);
			buffer.Handle = gpu::CreateBuffer(Device(), &info);
			buffer.Bytes = buffer.Handle != nullptr ? info.size : 0;
			if (buffer.Handle == nullptr)
				ENGINE_ERROR("mesh deform buffer of {} bytes: {}", bytes, SDL_GetError());
			return buffer.Handle != nullptr;
		}

		// A download buffer of at least `bytes`, spare or new; `held` is its size.
		SDL_GPUTransferBuffer *AcquireDownload(uint32_t bytes, uint32_t &held) {
			auto best = SpareDownloads.end();
			for (auto at = SpareDownloads.begin(); at != SpareDownloads.end(); ++at)
				if (at->second >= bytes && (best == SpareDownloads.end() || at->second < best->second))
					best = at;
			DownloadFrame = Frame;
			if (best != SpareDownloads.end()) {
				SDL_GPUTransferBuffer *transfer = best->first;
				held = best->second;
				SpareDownloads.erase(best);
				return transfer;
			}
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = std::bit_ceil(bytes);
			SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device(), &info);
			held = transfer != nullptr ? info.size : 0;
			return transfer;
		}

		// Keeps a download buffer the device is done with for reuse, the
		// smallest one going once more are spare than readbacks fly at once.
		void ReturnDownload(SDL_GPUTransferBuffer *transfer, uint32_t bytes) {
			SpareDownloads.emplace_back(transfer, bytes);
			if (SpareDownloads.size() <= SPARE_DOWNLOADS) return;
			const auto smallest = std::min_element(
				SpareDownloads.begin(), SpareDownloads.end(), [](const auto &l, const auto &r) {
					return l.second < r.second;
				}
			);
			gpu::ReleaseTransferBuffer(Device(), smallest->first);
			SpareDownloads.erase(smallest);
		}

		// The copies that wait for this buffer go with it: they may wait for many frames
		// when nothing is drawn, and would then be written through a dead handle.
		void Release(Buffer &buffer) {
			if (buffer.Handle != nullptr) {
				std::erase_if(Staging, [&](const Staged &staged) { return staged.Buffer == buffer.Handle; });
				gpu::ReleaseBuffer(Device(), buffer.Handle);
			}
			buffer = {};
		}

		void Release(Entry &entry) {
			for (Buffer *buffer :
				 {&entry.MorphWords,   &entry.MorphWeights,	 &entry.TopologyWords, &entry.RestRows,
				  &entry.TensionRest,  &entry.Frames,		 &entry.Attributes,	   &entry.Palette,
				  &entry.Adjacency,	   &entry.Active,		 &entry.Deformed[0],   &entry.Deformed[1],
				  &entry.FineTopology, &entry.FineRest,		 &entry.Anchors,	   &entry.GuessA,
				  &entry.GuessB,	   &entry.Offsets,		 &entry.FineDeformed,  &entry.FineAttributes,
				  &entry.FineFrames,   &entry.WrinkleTension})
				Release(*buffer);
			for (TensionGpu &tension : entry.Tensions) {
				Release(tension.State);
				Release(tension.Rest);
			}
			for (ContactGpu &contact : entry.Contacts)
				for (Buffer *buffer :
					 {&contact.Work,
					  &contact.DisplacementA,
					  &contact.DisplacementB,
					  &contact.State,
					  &contact.Sums,
					  &contact.Depths,
					  &contact.Reports,
					  &contact.Contactors,
					  &contact.SelfPairs,
					  &contact.Grid})
					Release(*buffer);
			for (ProgramGpu &program : entry.Programs)
				Release(program);
		}

		void Release(ProgramGpu &program) {
			for (SDL_GPUComputePipeline *pipeline : program.Pipelines)
				if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(Device(), pipeline);
			program.Pipelines.clear();
			for (auto &[name, buffer] : program.Owned)
				Release(buffer);
			program.Owned.clear();
		}

		// Uploads gathered this frame: a destination, its offset and the bytes.
		struct Staged {
			SDL_GPUBuffer *Buffer = nullptr;
			uint32_t Offset = 0;
			std::vector<std::byte> Bytes;
		};
		std::vector<Staged> Staging;

		template <class T> void Stage(const Buffer &buffer, std::span<const T> values, uint32_t offset = 0) {
			if (buffer.Handle == nullptr || values.empty()) return;
			Staged staged{buffer.Handle, offset, std::vector<std::byte>(values.size_bytes())};
			std::memcpy(staged.Bytes.data(), values.data(), values.size_bytes());
			Staging.push_back(std::move(staged));
		}

		bool FlushStaging(SDL_GPUCommandBuffer *command) {
			if (Staging.empty()) return true;
			size_t total = 0;
			for (const Staged &staged : Staging)
				total += staged.Bytes.size();
			if (Upload == nullptr || UploadBytes < total) {
				if (Upload != nullptr) gpu::ReleaseTransferBuffer(Device(), Upload);
				SDL_GPUTransferBufferCreateInfo info{};
				info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
				info.size = static_cast<uint32_t>(std::bit_ceil(total));
				Upload = gpu::CreateTransferBuffer(Device(), &info);
				UploadBytes = Upload != nullptr ? info.size : 0;
				if (Upload == nullptr) return false;
			}
			auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device(), Upload, true));
			if (mapped == nullptr) return false;
			size_t at = 0;
			for (const Staged &staged : Staging) {
				std::memcpy(mapped + at, staged.Bytes.data(), staged.Bytes.size());
				at += staged.Bytes.size();
			}
			SDL_UnmapGPUTransferBuffer(Device(), Upload);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			at = 0;
			for (const Staged &staged : Staging) {
				const SDL_GPUTransferBufferLocation source{Upload, static_cast<uint32_t>(at)};
				const SDL_GPUBufferRegion destination{
					staged.Buffer, staged.Offset, static_cast<uint32_t>(staged.Bytes.size())
				};
				gpu::UploadBuffer(copy, &source, &destination, false, "mesh-deform.input");
				at += staged.Bytes.size();
			}
			SDL_EndGPUCopyPass(copy);
			Staging.clear();
			return true;
		}

		SDL_GPUBuffer *Or(const Buffer &buffer) const {
			return buffer.Handle != nullptr ? buffer.Handle : Empty.Handle;
		}

		void Dispatch(
			SDL_GPUCommandBuffer *command,
			SDL_GPUComputePipeline *pipeline,
			std::initializer_list<SDL_GPUBuffer *> reads,
			std::initializer_list<SDL_GPUBuffer *> writes,
			const DeformUniforms &uniforms,
			uint32_t groups
		) {
			if (pipeline == nullptr) return;
			std::array<SDL_GPUStorageBufferReadWriteBinding, 8> bindings{};
			uint32_t written = 0;
			for (SDL_GPUBuffer *buffer : writes)
				bindings[written++].buffer = buffer != nullptr ? buffer : Empty.Handle;
			std::array<SDL_GPUBuffer *, 8> readable{};
			uint32_t read = 0;
			for (SDL_GPUBuffer *buffer : reads)
				readable[read++] = buffer != nullptr ? buffer : Empty.Handle;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, bindings.data(), written);
			if (pass == nullptr) return;
			SDL_BindGPUComputePipeline(pass, pipeline);
			if (read > 0) SDL_BindGPUComputeStorageBuffers(pass, 0, readable.data(), read);
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(pass, groups, 1, 1);
			SDL_EndGPUComputePass(pass);
			Statistics.Dispatches++;
			Count(RenderCounter::MeshDeformDispatches, 1);
		}

		// A part's static buffers in three steps: copied off the mesh table, worked
		// out on any thread, and handed to the device.
		//@{
		bool TakeStatic(
			const MeshEntry &mesh,
			core::Name name,
			core::Name owner,
			glm::vec3 scale,
			const scene::DeviceClothPart *cloth,
			StaticSource &out
		) const;
		static StaticBake BakeStatic(StaticSource source);
		bool FinishStatic(Entry &entry, StaticBake bake);
		//@}
		void BuildWrinkle(Entry &entry, const scene::WrinkleMesh &wrinkle, core::Name name, core::Name owner);
		void PrepareMorphs(Entry &entry, const MeshEntry &mesh, std::span<const scene::MorphWeight> weights);
		void RunTension(
			SDL_GPUCommandBuffer *command,
			Entry &entry,
			const scene::DeformStep &step,
			const DeformUniforms &base,
			float dt
		);
		ContactGpu *PrepareContact(
			Entry &entry,
			const scene::DeformStep &step,
			std::span<const uint32_t> brickFirsts,
			std::span<const scene::ContactBrickRow> bricks,
			double seconds
		);
		void RunContact(
			SDL_GPUCommandBuffer *command,
			Entry &entry,
			ContactGpu &contact,
			const scene::DeformStep &step,
			const DeformUniforms &base,
			float dt,
			double seconds
		);
		void RunProgram(
			SDL_GPUCommandBuffer *command,
			Entry &entry,
			const scene::DeformStep &step,
			const DeformUniforms &base
		);
		void Normals(
			SDL_GPUCommandBuffer *command,
			const Buffer &topology,
			const Buffer &rest,
			const Buffer &deformed,
			const Buffer &frames,
			const DeformUniforms &base
		);
		void Poll();
		void PollTimings();
		void LogTimings();
	};

	// The targets as `deform-skin.comp` walks them: for each vertex where its
	// moves start, one more for the last one's end, then every move as the target
	// it belongs to and a position. Built once for a set of targets; the weights
	// go up every frame there are any.
	void MeshDeformStage::State::PrepareMorphs(
		Entry &entry, const MeshEntry &mesh, std::span<const scene::MorphWeight> weights
	) {
		entry.Morphed = false;
		if (mesh.Morphs == nullptr) return;
		if (entry.Morphs != mesh.Morphs) {
			const uint32_t vertices = mesh.VertexCount;
			std::vector<uint32_t> words(size_t(vertices) + 1, 0u);
			size_t moves = 0;
			for (const assets::MorphTarget &target : *mesh.Morphs)
				for (const assets::MorphDelta &delta : target.Deltas) {
					words[size_t(delta.Vertex) + 1]++;
					moves++;
				}
			for (size_t vertex = 0; vertex < vertices; ++vertex)
				words[vertex + 1] += words[vertex];
			std::vector<uint32_t> next(words.begin(), words.end() - 1);
			for (uint32_t &start : words)
				start = vertices + 1 + start * 4;
			words.resize(words.size() + moves * 4);
			for (size_t target = 0; target < mesh.Morphs->size(); ++target)
				for (const assets::MorphDelta &delta : (*mesh.Morphs)[target].Deltas) {
					const size_t at = size_t(vertices) + 1 + size_t(next[delta.Vertex]++) * 4;
					words[at] = static_cast<uint32_t>(target);
					for (size_t axis = 0; axis < 3; ++axis)
						words[at + 1 + axis] = std::bit_cast<uint32_t>(delta.Position[axis]);
				}
			if (!Ensure(entry.MorphWords, words.size() * 4)) return;
			Stage<uint32_t>(entry.MorphWords, words);
			entry.Morphs = mesh.Morphs;
		}
		std::vector<float> values(mesh.Morphs->size(), 0.0f);
		for (size_t target = 0; target < values.size(); ++target) {
			const assets::MorphTarget &shape = (*mesh.Morphs)[target];
			const auto shown = std::ranges::find_if(weights, [&](const scene::MorphWeight &weight) {
				return weight.Target.Text() == shape.Name;
			});
			if (shown != weights.end()) values[target] = shown->Weight - shape.DefaultWeight;
			entry.Morphed = entry.Morphed || values[target] != 0.0f;
		}
		if (!entry.Morphed) return;
		if (Ensure(entry.MorphWeights, values.size() * 4))
			Stage<float>(entry.MorphWeights, values);
		else
			entry.Morphed = false;
	}

	bool MeshDeformStage::State::TakeStatic(
		const MeshEntry &mesh,
		core::Name name,
		core::Name owner,
		glm::vec3 scale,
		const scene::DeviceClothPart *cloth,
		StaticSource &out
	) const {
		if (Host.Meshes.Copy(name, out.Mesh, 4u * 1024u * 1024u, 16u * 1024u * 1024u, owner) !=
			MeshCopyStatus::Copied)
			return false;
		out.Centre = glm::vec3(mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z);
		out.Scale = scale;
		if (cloth != nullptr) out.Cloth = cloth->Count;
		for (uint32_t channel = 0; channel < out.Attributes.size(); ++channel) {
			const MeshChannel values = Host.Meshes.ChannelOf(mesh, channel);
			if (!values) continue;
			std::vector<glm::vec2> &rest = out.Attributes[channel];
			rest.reserve(values.Count);
			for (size_t v = 0; v < values.Count; ++v)
				rest.push_back({values[v][0], values[v][1]});
		}
		return true;
	}

	StaticBake MeshDeformStage::State::BakeStatic(StaticSource source) {
		const assets::MeshData &data = source.Mesh;
		StaticBake bake;
		const size_t count = data.Vertices.size();
		bake.Rest.resize(count);
		bake.RestNormals.resize(count);
		bake.UVs.resize(count);
		for (size_t v = 0; v < count; ++v) {
			const assets::MeshVertex &vertex = data.Vertices[v];
			// Rest in the instance's scaled rigid frame: mesh space times scale,
			// less the centre the instance transform subtracts.
			bake.Rest[v] =
				(glm::vec3(vertex.Position[0], vertex.Position[1], vertex.Position[2]) - source.Centre) *
				source.Scale;
			bake.RestNormals[v] = glm::vec3(vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]);
			bake.UVs[v] = glm::vec2(vertex.TexCoord[0], vertex.TexCoord[1]);
		}
		bake.Cloth = source.Cloth.has_value();
		if (bake.Cloth && data.Indices.size() >= 3) {
			// A lattice's mesh is as the cloth lay when the device took it,
			// stretched to a box that follows the cloth since, with its two faces
			// in one place: no guide to which faces smooth together. It rests as
			// a flat grid, which its UVs lay out, and the two faces are kept a
			// sheet's size apart.
			const uint32_t face = *source.Cloth;
			const uint32_t *const c = data.Indices.data();
			const glm::vec2 across = bake.UVs[c[1]] - bake.UVs[c[0]], up = bake.UVs[c[2]] - bake.UVs[c[1]];
			const glm::vec2 size(
				glm::length(bake.Rest[c[1]] - bake.Rest[c[0]]) / std::max(std::abs(across.x), 1e-6f),
				glm::length(bake.Rest[c[2]] - bake.Rest[c[1]]) / std::max(std::abs(up.y), 1e-6f)
			);
			std::vector<glm::vec3> flat(count), normals(count);
			// Particles' spheres keep the places and normals they were drawn
			// with, set apart from the sheet so none welds to it.
			float reach = 0.0f;
			for (size_t v = size_t(face) * 2; v < count; ++v)
				reach = std::max(reach, glm::length(bake.Rest[v]));
			const glm::vec3 apart(0.0f, 0.0f, reach + 2.0f * (size.x + size.y) + 1.0f);
			for (size_t v = 0; v < count; ++v) {
				const bool front = v < face, sheet = v < size_t(face) * 2;
				flat[v] = sheet ? glm::vec3(
									  bake.UVs[v].x * size.x,
									  -bake.UVs[v].y * size.y,
									  front ? 0.0f : -(size.x + size.y)
								  )
								: bake.Rest[v] + apart;
				normals[v] = sheet ? glm::vec3(0.0f, 0.0f, front ? 1.0f : -1.0f) : bake.RestNormals[v];
			}
			bake.Topology = md::BuildTopology(flat, normals, data.Indices);
		} else
			bake.Topology = md::BuildTopology(bake.Rest, bake.RestNormals, data.Indices);
		bake.RestAttributes = std::move(source.Attributes);
		bake.VertexCount = static_cast<uint32_t>(count);
		bake.IndexCount = static_cast<uint32_t>(data.Indices.size());
		bake.Scale = source.Scale;
		for (size_t t = 0; t + 2 < bake.Topology.Triangles.size(); t += 3) {
			const glm::vec3 a = bake.Rest[bake.Topology.Triangles[t]],
							b = bake.Rest[bake.Topology.Triangles[t + 1]],
							c = bake.Rest[bake.Topology.Triangles[t + 2]];
			const glm::vec3 centre = (a + b + c) / 3.0f;
			bake.LargestRadius = std::max(
				{bake.LargestRadius,
				 glm::length(a - centre),
				 glm::length(b - centre),
				 glm::length(c - centre)}
			);
		}
		bake.Words = PackTopology(bake.Topology, nullptr);
		bake.Rows.resize(count * 3);
		for (size_t v = 0; v < count; ++v) {
			bake.Rows[v * 3] = glm::vec4(bake.Rest[v], 1.0f);
			bake.Rows[v * 3 + 1] = glm::vec4(bake.RestNormals[v], 0.0f);
			bake.Rows[v * 3 + 2] = glm::vec4(bake.UVs[v], 0.0f, 0.0f);
		}
		bake.Tension = PackTensionRest(md::BuildTensionRest(bake.Topology, bake.Rest, bake.UVs, {}, 1.0f));
		bake.Adjacency = bake.Topology.NeighbourStart;
		bake.Adjacency.insert(
			bake.Adjacency.end(), bake.Topology.NeighbourRing.begin(), bake.Topology.NeighbourRing.end()
		);
		bake.Active.resize(count);
		for (uint32_t v = 0; v < count; ++v)
			bake.Active[v] = v;
		return bake;
	}

	bool MeshDeformStage::State::FinishStatic(Entry &entry, StaticBake bake) {
		const size_t count = bake.VertexCount, triangles = bake.Topology.Triangles.size() / 3;
		if (!Ensure(entry.TopologyWords, bake.Words.size() * 4) ||
			!Ensure(entry.RestRows, bake.Rows.size() * 16) ||
			!Ensure(entry.TensionRest, bake.Tension.size() * 16) || !Ensure(entry.Frames, triangles * 64) ||
			!Ensure(entry.Attributes, count * 64) || !Ensure(entry.Deformed[0], count * 48) ||
			!Ensure(entry.Deformed[1], count * 48) || !Ensure(entry.Adjacency, bake.Adjacency.size() * 4) ||
			!Ensure(entry.Active, bake.Active.size() * 4)) {
			entry.Built = false;
			return false;
		}
		Stage<uint32_t>(entry.TopologyWords, bake.Words);
		Stage<glm::vec4>(entry.RestRows, bake.Rows);
		Stage<glm::vec4>(entry.TensionRest, bake.Tension);
		Stage<uint32_t>(entry.Adjacency, bake.Adjacency);
		Stage<uint32_t>(entry.Active, bake.Active);
		entry.Topology = std::move(bake.Topology);
		entry.Rest = std::move(bake.Rest);
		entry.RestNormals = std::move(bake.RestNormals);
		entry.UVs = std::move(bake.UVs);
		entry.RestAttributes = std::move(bake.RestAttributes);
		entry.LargestRadius = bake.LargestRadius;
		entry.VertexCount = bake.VertexCount;
		entry.IndexCount = bake.IndexCount;
		entry.Scale = bake.Scale;
		entry.Cloth = bake.Cloth;
		entry.Built = true;
		entry.Primed = false;
		entry.Subdivision = -1;
		for (TensionGpu &tension : entry.Tensions)
			tension.Primed = false, tension.RestKey = 0;
		for (ContactGpu &contact : entry.Contacts)
			contact.Primed = false;
		return true;
	}

	void MeshDeformStage::State::BuildWrinkle(
		Entry &entry, const scene::WrinkleMesh &wrinkle, core::Name name, core::Name owner
	) {
		const int32_t subdivision = std::clamp(wrinkle.Subdivision, 0, 3);
		if (entry.Subdivision == subdivision) return;
		entry.Fine =
			md::BuildWrinkleTopology(entry.Topology, entry.Rest, entry.RestNormals, entry.UVs, subdivision);
		const uint32_t count = static_cast<uint32_t>(entry.Fine.BaseTriangle.size());
		const uint32_t triangles = static_cast<uint32_t>(entry.Fine.Triangles.size() / 3);
		const std::vector<uint32_t> words = PackTopology(entry.Fine.Fine, &entry.Fine);
		std::vector<glm::vec4> rest(size_t(count) * 3);
		for (uint32_t v = 0; v < count; ++v) {
			rest[v * 3] = glm::vec4(entry.Fine.Rest[v], 1.0f);
			rest[v * 3 + 1] = glm::vec4(0.0f);
			rest[v * 3 + 2] = glm::vec4(entry.Fine.UVs[v], 0.0f, 0.0f);
		}
		if (!Ensure(entry.FineTopology, words.size() * 4) || !Ensure(entry.FineRest, rest.size() * 16) ||
			!Ensure(entry.Anchors, size_t(count) * 64) || !Ensure(entry.GuessA, size_t(count) * 16) ||
			!Ensure(entry.GuessB, size_t(count) * 16) || !Ensure(entry.Offsets, size_t(count) * 16) ||
			!Ensure(entry.FineDeformed, size_t(count) * 48) ||
			!Ensure(entry.FineAttributes, size_t(count) * 64) ||
			!Ensure(entry.FineFrames, size_t(triangles) * 64) ||
			!Ensure(entry.WrinkleTension, size_t(entry.VertexCount) * 16))
			return;
		Stage<uint32_t>(entry.FineTopology, words);
		Stage<glm::vec4>(entry.FineRest, rest);
		entry.Subdivision = subdivision;
		entry.WrinklePrimed = false;
		entry.FineName = subdivision > 0 ? WrinkleMeshName(name, subdivision) : name;
		entry.FineOwner = owner;
		if (subdivision == 0) return;
		// The split mesh the part draws: a flat split of the coarse mesh, so its
		// box (and the instance transform built from it) is the coarse mesh's.
		assets::MeshData source;
		if (Host.Meshes.Copy(name, source, 4u * 1024u * 1024u, 16u * 1024u * 1024u, owner) !=
			MeshCopyStatus::Copied)
			return;
		assets::MeshData fine;
		fine.Vertices.resize(count);
		for (uint32_t v = 0; v < count; ++v) {
			const uint32_t *c = &entry.Fine.CoarseTriangles[size_t(entry.Fine.BaseTriangle[v]) * 3];
			const glm::vec3 w = entry.Fine.Barycentric[v];
			assets::MeshVertex &vertex = fine.Vertices[v];
			for (int axis = 0; axis < 3; ++axis) {
				vertex.Position[axis] = source.Vertices[c[0]].Position[axis] * w.x +
										source.Vertices[c[1]].Position[axis] * w.y +
										source.Vertices[c[2]].Position[axis] * w.z;
				vertex.Normal[axis] = source.Vertices[c[0]].Normal[axis] * w.x +
									  source.Vertices[c[1]].Normal[axis] * w.y +
									  source.Vertices[c[2]].Normal[axis] * w.z;
			}
			vertex.TexCoord[0] = entry.Fine.UVs[v].x;
			vertex.TexCoord[1] = entry.Fine.UVs[v].y;
			const auto &paint = source.Attributes[assets::MeshData::PAINT];
			if (paint.empty()) continue;
			auto &blended = fine.Attributes[assets::MeshData::PAINT].emplace_back();
			for (int part = 0; part < 4; ++part)
				blended[part] = paint[c[0]][part] * w.x + paint[c[1]][part] * w.y + paint[c[2]][part] * w.z;
		}
		fine.Indices = entry.Fine.Triangles;
		fine.Submeshes.push_back(
			assets::Submesh{
				0,
				static_cast<uint32_t>(fine.Indices.size()),
				source.Submeshes.empty() ? std::string() : source.Submeshes[0].Material,
				{}
			}
		);
		if (!Host.Meshes.Add(entry.FineName, fine, owner))
			ENGINE_WARN("WrinkleMesh: could not register '{}'", entry.FineName.Text());
	}

	void MeshDeformStage::State::Normals(
		SDL_GPUCommandBuffer *command,
		const Buffer &topology,
		const Buffer &rest,
		const Buffer &deformed,
		const Buffer &frames,
		const DeformUniforms &base
	) {
		DeformUniforms uniforms = base;
		uniforms.Slots = glm::uvec4(0u);
		Dispatch(
			command,
			Pipeline("deform-triangles.comp"),
			{topology.Handle, rest.Handle, deformed.Handle, Empty.Handle},
			{frames.Handle},
			uniforms,
			Groups(base.Counts.y, 64)
		);
		Dispatch(
			command,
			Pipeline("deform-normals.comp"),
			{topology.Handle, rest.Handle, frames.Handle},
			{deformed.Handle},
			uniforms,
			Groups(base.Counts.x, 64)
		);
	}

	void MeshDeformStage::State::RunTension(
		SDL_GPUCommandBuffer *command,
		Entry &entry,
		const scene::DeformStep &step,
		const DeformUniforms &base,
		float dt
	) {
		auto found = std::find_if(entry.Tensions.begin(), entry.Tensions.end(), [&](const TensionGpu &t) {
			return t.Source == step.Source;
		});
		if (found == entry.Tensions.end()) {
			entry.Tensions.emplace_back().Source = step.Source;
			found = entry.Tensions.end() - 1;
		}
		TensionGpu &tension = *found;
		tension.Frame = Frame;
		const scene::TensionDeformer &settings = step.Tension;
		if (!Ensure(tension.State, size_t(entry.VertexCount) * 16)) return;
		// A pattern source has its own rest frames, from the attribute's rest values.
		const Buffer *rest = &entry.TensionRest;
		if (settings.Source == scene::TensionSource::Attribute) {
			const uint64_t key = (uint64_t(std::bit_cast<uint32_t>(settings.SourceScale)) << 8) |
								 uint64_t(std::clamp(settings.SourceAttribute, 0, 3)) | (uint64_t(1) << 63);
			if (tension.RestKey != key) {
				std::vector<glm::vec2> coordinates =
					entry.RestAttributes[static_cast<size_t>(std::clamp(settings.SourceAttribute, 0, 3))];
				coordinates.resize(entry.VertexCount, glm::vec2(0.0f));
				const auto rows = PackTensionRest(
					md::BuildTensionRest(
						entry.Topology, entry.Rest, entry.UVs, coordinates, settings.SourceScale
					)
				);
				if (!Ensure(tension.Rest, rows.size() * 16)) return;
				Stage<glm::vec4>(tension.Rest, rows);
				tension.RestKey = key;
				tension.Primed = false;
			}
			rest = &tension.Rest;
		}
		DeformUniforms uniforms = base;
		uniforms.Slots = glm::uvec4(1u, 0u, 0u, 0u);
		Dispatch(
			command,
			Pipeline("deform-triangles.comp"),
			{entry.TopologyWords.Handle,
			 entry.RestRows.Handle,
			 entry.Deformed[entry.Current].Handle,
			 rest->Handle},
			{entry.Frames.Handle},
			uniforms,
			Groups(base.Counts.y, 64)
		);
		uniforms.Slots = glm::uvec4(
			settings.OutputAttribute >= 0 && settings.OutputAttribute < 4 ? uint32_t(settings.OutputAttribute)
																		  : NONE,
			Reference(settings.Slack),
			0u,
			0u
		);
		uniforms.A = glm::vec4(settings.Smoothing, settings.Memory, tension.Primed ? 1.0f : 0.0f, dt);
		Dispatch(
			command,
			Pipeline("deform-tension.comp"),
			{entry.TopologyWords.Handle, entry.RestRows.Handle, entry.Frames.Handle},
			{entry.Attributes.Handle, tension.State.Handle},
			uniforms,
			Groups(base.Counts.x, 64)
		);
		tension.Primed = true;
	}

	ContactGpu *MeshDeformStage::State::PrepareContact(
		Entry &entry,
		const scene::DeformStep &step,
		std::span<const uint32_t> brickFirsts,
		std::span<const scene::ContactBrickRow> bricks,
		double seconds
	) {
		auto found = std::find_if(entry.Contacts.begin(), entry.Contacts.end(), [&](const ContactGpu &c) {
			return c.Source == step.Source;
		});
		if (found == entry.Contacts.end()) {
			entry.Contacts.emplace_back().Source = step.Source;
			found = entry.Contacts.end() - 1;
		}
		ContactGpu &contact = *found;
		contact.Frame = Frame;
		const scene::SkinContact &settings = step.Contact;
		const auto &contactors = step.Contactors;
		if (!contactors.empty()) contact.LastTouch = seconds;
		// Nothing near and every spring and memory settled: the contact costs nothing.
		const double settle = 3.0 * settings.Recovery + 6.0 * settings.MemoryTime + 0.25;
		if (contactors.empty() && !settings.SelfContact && contact.Primed &&
			seconds - contact.LastTouch > settle)
			return nullptr;
		const size_t vertices = entry.VertexCount;
		const size_t triangles = entry.Topology.Triangles.size() / 3;
		const size_t count = std::max<size_t>(contactors.size(), 1);
		if (!Ensure(contact.Work, vertices * 48) || !Ensure(contact.DisplacementA, vertices * 16) ||
			!Ensure(contact.DisplacementB, vertices * 16) || !Ensure(contact.State, vertices * 32) ||
			!Ensure(contact.Sums, 16) || !Ensure(contact.Depths, count * 16) ||
			!Ensure(contact.Reports, count * 48) ||
			!Ensure(contact.Contactors, count * CONTACTOR_ROWS * 16) ||
			!Ensure(contact.SelfPairs, vertices * 16))
			return nullptr;
		if (settings.SelfContact && !Ensure(contact.Grid, (size_t(3) * SELF_GRID_CELLS + 1 + triangles) * 4))
			return nullptr;
		std::vector<glm::vec4> rows;
		rows.reserve(contactors.size() * CONTACTOR_ROWS);
		for (const scene::Contactor &contactor : contactors) {
			const glm::quat rotation = contactor.Frame.Rotation();
			const core::Vector3 &p = contactor.Frame.Position;
			rows.emplace_back(p.X, p.Y, p.Z, float(static_cast<uint8_t>(contactor.Shape)));
			rows.emplace_back(rotation.x, rotation.y, rotation.z, rotation.w);
			rows.emplace_back(
				contactor.HalfExtent.X, contactor.HalfExtent.Y, contactor.HalfExtent.Z, contactor.Radius
			);
			glm::vec4 extra(contactor.HalfLength, 0.0f, 0.0f, 0.0f);
			glm::vec4 corner(0.0f);
			if (contactor.Shape == scene::ContactorShape::Field && contactor.Brick < bricks.size() &&
				contactor.Brick < brickFirsts.size()) {
				const scene::ContactBrickRow &brick = bricks[contactor.Brick];
				extra.y = std::bit_cast<float>(brickFirsts[contactor.Brick]);
				extra.z = std::bit_cast<float>(uint32_t(brick.Resolution));
				extra.w = brick.Cell;
				corner = glm::vec4(brick.Minimum.X, brick.Minimum.Y, brick.Minimum.Z, 0.0f);
			}
			rows.push_back(extra);
			rows.push_back(corner);
		}
		Stage<glm::vec4>(contact.Contactors, rows);
		return &contact;
	}

	void MeshDeformStage::State::RunContact(
		SDL_GPUCommandBuffer *command,
		Entry &entry,
		ContactGpu &contact,
		const scene::DeformStep &step,
		const DeformUniforms &base,
		float dt,
		double seconds
	) {
		(void)seconds;
		const scene::SkinContact &settings = step.Contact;
		const auto contactors = static_cast<uint32_t>(step.Contactors.size());
		SDL_GPUBuffer *topology = entry.TopologyWords.Handle, *rest = entry.RestRows.Handle;
		SDL_GPUBuffer *deformed = entry.Deformed[entry.Current].Handle;
		DeformUniforms uniforms = base;
		if (contactors > 0) {
			uniforms.Slots = glm::uvec4(contactors, 0u, 0u, 0u);
			Dispatch(
				command,
				Pipeline("deform-contact-depth.comp"),
				{topology, rest, deformed, contact.Contactors.Handle, Or(Bricks)},
				{contact.Depths.Handle},
				uniforms,
				contactors
			);
		}
		if (settings.SelfContact) {
			const float reach = std::max(settings.SelfContactDistance, 1e-3f);
			uniforms.C = glm::vec4(reach + 1.5f * entry.LargestRadius, reach, 0.0f, 0.0f);
			uniforms.Slots = glm::uvec4(1u, Reference(settings.RegionAttribute), 0u, 0u);
			Dispatch(
				command,
				Pipeline("deform-self-count.comp"),
				{topology, rest, deformed},
				{contact.Grid.Handle},
				uniforms,
				SELF_GRID_CELLS / 64
			);
			uniforms.Slots.x = 0u;
			Dispatch(
				command,
				Pipeline("deform-self-count.comp"),
				{topology, rest, deformed},
				{contact.Grid.Handle},
				uniforms,
				Groups(base.Counts.y, 64)
			);
			Dispatch(
				command,
				Pipeline("deform-self-scan.comp"),
				{topology, rest},
				{contact.Grid.Handle},
				uniforms,
				1
			);
			Dispatch(
				command,
				Pipeline("deform-self-scatter.comp"),
				{topology, rest, deformed},
				{contact.Grid.Handle},
				uniforms,
				Groups(base.Counts.y, 64)
			);
			Dispatch(
				command,
				Pipeline("deform-self-query.comp"),
				{topology, rest, deformed, contact.Grid.Handle, entry.Attributes.Handle},
				{contact.SelfPairs.Handle},
				uniforms,
				Groups(base.Counts.x, 64)
			);
		}
		uniforms.Slots =
			glm::uvec4(contactors, Reference(settings.SoftnessAttribute), settings.SelfContact ? 1u : 0u, 0u);
		uniforms.A =
			glm::vec4(settings.Softness, settings.SoftnessScale, settings.MinSoftness, settings.Falloff);
		Dispatch(
			command,
			Pipeline("deform-contact-target.comp"),
			{topology,
			 rest,
			 deformed,
			 contact.Contactors.Handle,
			 Or(Bricks),
			 contact.Depths.Handle,
			 entry.Attributes.Handle,
			 contact.SelfPairs.Handle},
			{contact.Work.Handle, contact.DisplacementA.Handle},
			uniforms,
			Groups(base.Counts.x, 64)
		);
		Buffer *last = &contact.DisplacementA, *next = &contact.DisplacementB;
		for (int32_t sweep = 0; sweep < std::clamp(settings.Iterations, 0, 64); ++sweep) {
			Dispatch(
				command,
				Pipeline("deform-contact-spread.comp"),
				{topology, rest, contact.Work.Handle, last->Handle},
				{next->Handle},
				uniforms,
				Groups(base.Counts.x, 64)
			);
			std::swap(last, next);
		}
		Dispatch(
			command,
			Pipeline("deform-contact-volume.comp"),
			{topology, rest, deformed, contact.Work.Handle, last->Handle},
			{contact.Sums.Handle},
			uniforms,
			1
		);
		uniforms.Slots = glm::uvec4(
			contactors,
			Reference(settings.PressureAttribute),
			Reference(settings.MemoryAttribute),
			contact.Primed ? 1u : 0u
		);
		uniforms.A = glm::vec4(settings.Bulge, settings.Recovery, settings.Overshoot, settings.MemoryTime);
		uniforms.B = glm::vec4(dt, settings.Falloff, 0.0f, 0.0f);
		Dispatch(
			command,
			Pipeline("deform-contact-apply.comp"),
			{topology,
			 rest,
			 contact.Contactors.Handle,
			 Or(Bricks),
			 contact.Work.Handle,
			 last->Handle,
			 contact.Sums.Handle},
			{deformed, entry.Attributes.Handle, contact.State.Handle},
			uniforms,
			Groups(base.Counts.x, 64)
		);
		if (contactors > 0) {
			Dispatch(
				command,
				Pipeline("deform-contact-report.comp"),
				{topology,
				 rest,
				 contact.Contactors.Handle,
				 Or(Bricks),
				 contact.Work.Handle,
				 contact.State.Handle,
				 deformed},
				{contact.Reports.Handle},
				uniforms,
				contactors
			);
		}
		contact.Primed = true;
	}

	void MeshDeformStage::State::RunProgram(
		SDL_GPUCommandBuffer *command, Entry &entry, const scene::DeformStep &step, const DeformUniforms &base
	) {
		auto found = std::find_if(entry.Programs.begin(), entry.Programs.end(), [&](const ProgramGpu &p) {
			return p.Source == step.Source;
		});
		if (found == entry.Programs.end()) {
			entry.Programs.emplace_back().Source = step.Source;
			found = entry.Programs.end() - 1;
		}
		ProgramGpu &program = *found;
		program.Frame = Frame;
		if (!Host.ComputeRegistry) return;
		computegraph::Program code;
		uint64_t revision = 0;
		if (!Host.ComputeRegistry->FindProgram(
				entry.World.Text(), step.Program.Program.Text(), code, revision
			))
			return;
		if (revision != program.Revision || program.Program != step.Program.Program) {
			Release(program);
			program.Code = std::move(code);
			program.Revision = revision;
			program.Program = step.Program.Program;
			program.Failed = false;
			program.Binaries.clear();
			program.Readonly.clear();
			program.Writable.clear();
			for (const computegraph::KernelDesc &kernel : program.Code.Definition.Kernels) {
				const auto source = std::find_if(
					program.Code.Kernels.begin(), program.Code.Kernels.end(), [&](const auto &k) {
						return k.Name == kernel.Name;
					}
				);
				ComputeKernelBinary binary;
				std::string error;
				if (source == program.Code.Kernels.end() || !LoadComputeKernel(*source, binary, error)) {
					ENGINE_WARN(
						"MeshDeformer '{}': kernel '{}': {}", program.Program.Text(), kernel.Name, error
					);
					program.Failed = true;
					break;
				}
				uint32_t readonly = 0, writable = 0;
				for (const computegraph::KernelPort &port : binary.Reflection.Ports)
					(port.Permission == computegraph::Access::Read ? readonly : writable)++;
				SDL_GPUComputePipelineCreateInfo info{};
				info.code = reinterpret_cast<const Uint8 *>(binary.Words.data());
				info.code_size = binary.Words.size() * sizeof(uint32_t);
				info.entrypoint = Host.Binary.EntryPoint;
				info.format = Host.Binary.Format;
				info.num_readonly_storage_buffers = readonly;
				info.num_readwrite_storage_buffers = writable;
				info.num_uniform_buffers = binary.Uniform ? 1 : 0;
				info.threadcount_x = binary.Reflection.Local[0];
				info.threadcount_y = binary.Reflection.Local[1];
				info.threadcount_z = binary.Reflection.Local[2];
				SDL_GPUComputePipeline *pipeline = CreateDeviceCompute(Device(), info);
				if (pipeline == nullptr) {
					ENGINE_WARN(
						"MeshDeformer '{}': kernel '{}': {}",
						program.Program.Text(),
						kernel.Name,
						SDL_GetError()
					);
					program.Failed = true;
					break;
				}
				program.Pipelines.push_back(pipeline);
				program.Readonly.push_back(readonly);
				program.Writable.push_back(writable);
				program.Binaries.push_back(std::move(binary));
			}
		}
		if (program.Failed) return;
		const uint32_t vertices = entry.VertexCount;
		struct Bound {
			SDL_GPUBuffer *Handle = nullptr;
			uint32_t Count = 0, Capacity = 0, Stride = 0;
		};
		// The stage's buffers by the names a program binds, then its own.
		const auto bufferOf = [&](const std::string &name) -> Bound {
			if (name == "Deformed")
				return {entry.Deformed[entry.Current].Handle, vertices * 3, vertices * 3, 16};
			if (name == "Previous")
				return {
					entry.Deformed[entry.Primed ? entry.Current ^ 1u : entry.Current].Handle,
					vertices * 3,
					vertices * 3,
					16
				};
			if (name == "Rest") return {entry.RestRows.Handle, vertices * 3, vertices * 3, 16};
			if (name == "Attributes") return {entry.Attributes.Handle, vertices * 4, vertices * 4, 16};
			if (name == "Active") return {entry.Active.Handle, vertices, vertices, 4};
			if (name == "Adjacency") {
				const auto words =
					uint32_t(entry.Topology.NeighbourStart.size() + entry.Topology.NeighbourRing.size());
				return {entry.Adjacency.Handle, words, words, 4};
			}
			for (const computegraph::BufferDesc &declared : program.Code.Definition.Buffers) {
				if (declared.Name != name) continue;
				// computegraph's per-buffer ceiling holds here too.
				const uint64_t bytes = uint64_t(declared.Capacity) * declared.Stride;
				if (bytes > 64u * 1024u * 1024u) return {};
				Buffer &owned = program.Owned[name];
				if (!Ensure(owned, size_t(bytes))) return {};
				return {owned.Handle, declared.LogicalCount, declared.Capacity, declared.Stride};
			}
			return {};
		};
		for (const computegraph::PassDesc &pass : program.Code.Definition.Passes) {
			const auto kernel = std::find_if(
				program.Code.Definition.Kernels.begin(),
				program.Code.Definition.Kernels.end(),
				[&](const auto &k) { return k.Name == pass.Kernel; }
			);
			if (kernel == program.Code.Definition.Kernels.end()) continue;
			const size_t index = size_t(kernel - program.Code.Definition.Kernels.begin());
			if (index >= program.Binaries.size()) continue;
			const ComputeKernelBinary &binary = program.Binaries[index];
			std::array<SDL_GPUBuffer *, 16> reads{};
			std::array<SDL_GPUStorageBufferReadWriteBinding, 16> writes{};
			ComputeKernelParameters parameters;
			for (const computegraph::KernelPort &port : binary.Reflection.Ports) {
				const auto binding =
					std::find_if(pass.Bindings.begin(), pass.Bindings.end(), [&](const auto &b) {
						return b.Port == port.Name;
					});
				const Bound bound = binding != pass.Bindings.end() ? bufferOf(binding->Buffer) : Bound{};
				const bool writable = port.Permission != computegraph::Access::Read;
				if (port.Binding >= 16) continue;
				if (writable)
					writes[port.Binding].buffer = bound.Handle != nullptr ? bound.Handle : Empty.Handle;
				else
					reads[port.Binding] = bound.Handle != nullptr ? bound.Handle : Empty.Handle;
				parameters.Buffers[(writable ? 16u : 0u) + port.Binding] = {
					bound.Count, bound.Capacity, bound.Stride, 0u
				};
			}
			const Bound dispatch = bufferOf(pass.DispatchBuffer);
			parameters.Dispatch = {dispatch.Count, 0u, 0u, 0u};
			SDL_GPUComputePass *compute =
				SDL_BeginGPUComputePass(command, nullptr, 0, writes.data(), program.Writable[index]);
			if (compute == nullptr) continue;
			SDL_BindGPUComputePipeline(compute, program.Pipelines[index]);
			if (program.Readonly[index] > 0)
				SDL_BindGPUComputeStorageBuffers(compute, 0, reads.data(), program.Readonly[index]);
			if (binary.Uniform) SDL_PushGPUComputeUniformData(command, 0, &parameters, sizeof(parameters));
			SDL_DispatchGPUCompute(
				compute, Groups(dispatch.Count, std::max(binary.Reflection.Local[0], 1u)), 1, 1
			);
			SDL_EndGPUComputePass(compute);
			Statistics.Dispatches++;
			Count(RenderCounter::MeshDeformDispatches, 1);
		}
		// The program's results replace the stage's shape, and its channels:
		// all four, or with OutputAttribute set only that one (then one vec4 a vertex).
		const auto result = program.Owned.find("Result");
		const auto channels = program.Owned.find("AttributeResult");
		const int32_t only = step.Program.OutputAttribute;
		const bool whole = only < 0 || only > 3;
		if ((result != program.Owned.end() && result->second.Handle != nullptr) ||
			(whole && channels != program.Owned.end() && channels->second.Handle != nullptr)) {
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			if (result != program.Owned.end() && result->second.Handle != nullptr) {
				const SDL_GPUBufferLocation source{result->second.Handle, 0};
				const SDL_GPUBufferLocation destination{entry.Deformed[entry.Current].Handle, 0};
				SDL_CopyGPUBufferToBuffer(
					copy, &source, &destination, std::min(result->second.Bytes, vertices * 48u), false
				);
			}
			if (whole && channels != program.Owned.end() && channels->second.Handle != nullptr) {
				const SDL_GPUBufferLocation source{channels->second.Handle, 0};
				const SDL_GPUBufferLocation destination{entry.Attributes.Handle, 0};
				SDL_CopyGPUBufferToBuffer(
					copy, &source, &destination, std::min(channels->second.Bytes, vertices * 64u), false
				);
			}
			SDL_EndGPUCopyPass(copy);
		}
		if (!whole && channels != program.Owned.end() && channels->second.Handle != nullptr &&
			channels->second.Bytes >= vertices * 16u) {
			DeformUniforms uniforms = base;
			uniforms.Slots = glm::uvec4(uint32_t(only), 0u, 0u, 0u);
			Dispatch(
				command,
				Pipeline("deform-channel.comp"),
				{entry.TopologyWords.Handle, entry.RestRows.Handle, channels->second.Handle},
				{entry.Attributes.Handle},
				uniforms,
				Groups(vertices, 64)
			);
		}
	}

	void MeshDeformStage::State::PollTimings() {
		for (auto at = TimedSlots.begin(); at != TimedSlots.end();) {
			std::array<double, VulkanTimestamps::MARKS> times{};
			uint32_t count = 0;
			if (!Timestamps.Collect(*at, times.data(), count)) {
				++at;
				continue;
			}
			at = TimedSlots.erase(at);
			if (count < 2) continue;
			// The device's timestamp period puts these in nanoseconds.
			const double milliseconds = VulkanTimestamps::Between(times.data(), 0, count - 1) * 1e-6;
			Statistics.DeviceMilliseconds = milliseconds;
			core::GpuFrameGraph::Report("gpu mesh deform", static_cast<float>(milliseconds));
			if (Timing) TimingSamples.push_back(milliseconds);
		}
	}

	void MeshDeformStage::State::LogTimings() {
		if (!Timing || TimingSamples.empty()) return;
		const double now = double(core::Clock::Nanoseconds()) * 1e-9;
		if (now - TimingLogged < 2.0) return;
		std::vector<double> sorted = TimingSamples;
		std::sort(sorted.begin(), sorted.end());
		ENGINE_INFO(
			"mesh deform: {} parts, {} vertices, {} dispatches, device {:.3f} ms median, {:.3f} ms worst of "
			"{}",
			Statistics.Parts,
			Statistics.Vertices,
			Statistics.Dispatches,
			sorted[sorted.size() / 2],
			sorted.back(),
			sorted.size()
		);
		TimingSamples.clear();
		TimingLogged = now;
	}

	void MeshDeformStage::State::Poll() {
		for (auto at = InFlight.begin(); at != InFlight.end();) {
			if (!SDL_QueryGPUFence(Device(), at->Fence)) {
				++at;
				continue;
			}
			const auto *mapped =
				static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(Device(), at->Transfer, false));
			if (mapped != nullptr) {
				for (const Pending::Slice &slice : at->Slices) {
					const auto *rows = reinterpret_cast<const glm::vec4 *>(mapped + slice.Offset);
					if (slice.Positions) {
						Published &published = Positions[{slice.World.Id(), slice.Part}];
						published.Seconds = slice.Seconds;
						published.Positions.resize(slice.Count);
						for (uint32_t v = 0; v < slice.Count; ++v)
							published.Positions[v] =
								core::Vector3(rows[v * 3].x, rows[v * 3].y, rows[v * 3].z);
						const auto *channels =
							reinterpret_cast<const float *>(mapped + slice.AttributesOffset);
						published.Attributes.assign(channels, channels + size_t(slice.Count) * 16);
					} else {
						PublishedContacts &published = Contacts[{slice.World.Id(), slice.Contact}];
						published.Seconds = slice.Seconds;
						published.Reports.clear();
						for (uint32_t c = 0; c < slice.Count && c < slice.Sources.size(); ++c) {
							const glm::vec4 point = rows[c * 3], normal = rows[c * 3 + 1],
											pressure = rows[c * 3 + 2];
							if (!(normal.w > 0.0f)) continue;
							published.Reports.push_back(
								scene::ContactReport{
									.Contactor = slice.Sources[c],
									.Point = core::Vector3(point.x, point.y, point.z),
									.Normal = core::Vector3(normal.x, normal.y, normal.z),
									.Depth = normal.w,
									.Pressure = pressure.x,
								}
							);
						}
					}
				}
				SDL_UnmapGPUTransferBuffer(Device(), at->Transfer);
			}
			SDL_ReleaseGPUFence(Device(), at->Fence);
			ReturnDownload(at->Transfer, at->TransferBytes);
			at = InFlight.erase(at);
		}
		// Nothing read back for a while: the spare buffers go too.
		if (Frame - DownloadFrame > IDLE_FRAMES && !SpareDownloads.empty()) {
			for (const auto &[transfer, bytes] : SpareDownloads)
				gpu::ReleaseTransferBuffer(Device(), transfer);
			SpareDownloads.clear();
		}
	}

	MeshDeformStage::MeshDeformStage(void *rendererState)
		: Held(std::make_unique<State>(*static_cast<RendererAccess::Impl *>(rendererState))) {}

	MeshDeformStage::~MeshDeformStage() {
		Shutdown();
	}

	void MeshDeformStage::Run(std::span<const View> views) {
		State &state = *Held;
		ENGINE_PROFILE_CAT("mesh deform", core::ProfileCategory::Cloth);
		state.Frame++;
		const double lastDevice = state.Statistics.DeviceMilliseconds;
		state.Statistics = {};
		state.Statistics.DeviceMilliseconds = lastDevice;
		{
			ENGINE_PROFILE_CAT("mesh deform poll", core::ProfileCategory::Cloth);
			state.Poll();
			state.Cloth.Poll();
			state.PollTimings();
		}
		state.CollectBuilds();
		for (auto &[key, entry] : state.Entries)
			entry.Record = NONE;
		for (auto at = state.Entries.begin(); at != state.Entries.end();) {
			if (state.Frame - at->second.Frame > IDLE_FRAMES) {
				state.Release(at->second);
				at = state.Entries.erase(at);
			} else
				++at;
		}
		state.Statistics.WaitingUploads = static_cast<uint32_t>(state.Staging.size());
		const bool any = std::any_of(views.begin(), views.end(), [](const View &view) {
			return !view.MeshDeformers.empty();
		});
		if (state.Device() == nullptr) return;
		// Before the parts, which draw what it solves. A sheet is stepped whether
		// or not a view sees any of it.
		{
			ENGINE_PROFILE_CAT("mesh deform cloth", core::ProfileCategory::Cloth);
			std::vector<ClothSheetView> sheets;
			for (const View &view : views)
				for (const scene::MeshDeformRow &row : view.MeshDeformers)
					if (row.Cloth)
						sheets.push_back(
							{view.MeshDeformWorld.IsValid() ? view.MeshDeformWorld : view.WorldName,
							 row.Cloth->Sheet.get()}
						);
			state.Cloth.Run(sheets, state.Timing || state.Host.ProfileTier == ProfilingTier::Full);
			state.Statistics.Dispatches += state.Cloth.Dispatches();
			state.Statistics.ClothParticles = state.Cloth.Particles();
			state.Statistics.ClothDeviceMilliseconds = state.Cloth.DeviceMilliseconds();
		}
		if (!any) return;
		uint32_t uses = 0;
		for (const View &view : views)
			for (const scene::MeshDeformRow &row : view.MeshDeformers)
				uses |= UsesOf(row);
		state.Warm(uses);
		if (!state.Ensure(state.Empty, 256)) return;

		// Bricks of every view, concatenated, uploaded when the set changes.
		std::vector<std::vector<uint32_t>> brickFirsts(views.size());
		{
			uint64_t key = 1469598103934665603ull;
			size_t floats = 0;
			for (size_t v = 0; v < views.size(); ++v)
				for (const scene::ContactBrickRow &brick : views[v].ContactBricks) {
					brickFirsts[v].push_back(static_cast<uint32_t>(floats));
					floats += brick.Distances.size();
					key = (key ^ brick.Key) * 1099511628211ull;
				}
			if (floats > 0 && (key != state.BrickKey || state.Bricks.Handle == nullptr)) {
				std::vector<float> all;
				all.reserve(floats);
				for (const View &view : views)
					for (const scene::ContactBrickRow &brick : view.ContactBricks)
						all.insert(all.end(), brick.Distances.begin(), brick.Distances.end());
				if (state.Ensure(state.Bricks, all.size() * 4)) state.Stage<float>(state.Bricks, all);
				state.BrickKey = key;
			}
		}

		struct Work {
			Entry *Part = nullptr;
			const View *Source = nullptr;
			size_t ViewIndex = 0;
			const scene::DrawInstance *Instance = nullptr;
			const scene::MeshDeformRow *Row = nullptr;
			GpuInstance Skin, Drawn;
			uint32_t DrawnFirst = 0, DrawnCount = 0, Joints = 0, FirstVertex = 0;
			std::vector<ContactGpu *> Contacts;
		};
		std::vector<Work> work;
		for (size_t viewIndex = 0; viewIndex < views.size(); ++viewIndex) {
			const View &view = views[viewIndex];
			if (view.MeshDeformers.empty()) continue;
			ENGINE_PROFILE_CAT("mesh deform parts", core::ProfileCategory::Cloth);
			ENGINE_DELTA_ROWS("render.deform.parts.find", view.Instances.size(), view.MeshDeformers.size());
			const core::Name world = view.MeshDeformWorld.IsValid() ? view.MeshDeformWorld : view.WorldName;
			std::vector<uint64_t> parts;
			for (const scene::MeshDeformRow &row : view.MeshDeformers)
				parts.push_back(row.Part);
			std::unordered_map<uint64_t, const scene::DrawInstance *> drawn;
			for (const scene::DrawInstance &instance : view.Instances)
				if (instance.Variant == 0 &&
					(instance.SourceWorld.IsValid() ? instance.SourceWorld : view.WorldName) == world &&
					std::binary_search(parts.begin(), parts.end(), instance.Source))
					drawn.emplace(instance.Source, &instance);
			for (const scene::MeshDeformRow &row : view.MeshDeformers) {
				const DeformKey key{world.Id(), row.Part};
				if (std::any_of(work.begin(), work.end(), [&](const Work &w) {
						return w.Part->World == world && w.Part->Part == row.Part;
					}))
					continue;
				const auto found = drawn.find(row.Part);
				if (found == drawn.end()) continue;
				const scene::DrawInstance &instance = *found->second;
				core::Name sourceName = instance.Mesh;
				if (row.Wrinkle && row.Wrinkle->Subdivision > 0) {
					const std::string_view text = sourceName.Text();
					const size_t mark = text.find("#wrinkle");
					if (mark != std::string_view::npos) sourceName = core::Name(text.substr(0, mark));
				}
				const core::Name contentOwner = view.ContentOwnerOf(world);
				const core::Name sourceOwner = state.Host.ViewMeshOwner(sourceName, contentOwner, world);
				if (!state.Host.Meshes.Has(sourceName, sourceOwner)) continue;
				const MeshEntry &source = state.Host.Meshes.Resolve(sourceName, sourceOwner);
				if (source.Packed || source.VertexCount == 0 || source.Whole.IndexCount == 0 ||
					source.Whole.VertexOffset < 0)
					continue;
				Entry &entry = state.Entries[key];
				entry.World = world;
				entry.Part = row.Part;
				entry.Frame = state.Frame;
				// Seen by another view already this frame, and on its way.
				if (entry.Baking) continue;
				const GpuInstance skin = ToGpu(instance, source);
				// Solved cloth is stored through whatever box the part has, and
				// that changes every step.
				const bool rescaled =
					!row.Cloth && glm::any(
									  glm::greaterThan(
										  glm::abs(skin.Scale - entry.Scale),
										  glm::vec3(1e-6f) * glm::max(glm::abs(skin.Scale), glm::vec3(1.0f))
									  )
								  );
				if (!entry.Built || entry.VertexCount != source.VertexCount ||
					entry.IndexCount != source.Whole.IndexCount || entry.Cloth != row.Cloth.has_value() ||
					rescaled) {
					StaticSource taken;
					if (!state.TakeStatic(
							source,
							sourceName,
							sourceOwner,
							skin.Scale,
							row.Cloth ? &*row.Cloth : nullptr,
							taken
						))
						continue;
					// One that cannot be drawn deformed before the next frame anyway is
					// worked out beside this one.
					if (entry.VertexOffset != source.Whole.VertexOffset) {
						state.Baking = true;
						entry.Baking =
							state.Builds.Start("mesh deform rest", [taken = std::move(taken)]() mutable {
								return State::BakeStatic(std::move(taken));
							});
					} else {
						ENGINE_PROFILE_CAT("mesh deform rest", core::ProfileCategory::Cloth);
						if (!state.FinishStatic(entry, State::BakeStatic(std::move(taken)))) continue;
					}
				}
				// A range that moved this frame is uploaded by this frame's graph,
				// after the stage; the part draws undeformed until next frame.
				if (entry.VertexOffset != source.Whole.VertexOffset) {
					entry.VertexOffset = source.Whole.VertexOffset;
					entry.Primed = false;
					continue;
				}
				Work item;
				item.Part = &entry;
				item.Source = &view;
				item.ViewIndex = viewIndex;
				item.Instance = &instance;
				item.Row = &row;
				item.Skin = skin;
				item.Drawn = skin;
				item.FirstVertex = static_cast<uint32_t>(source.Whole.VertexOffset);
				item.DrawnFirst = static_cast<uint32_t>(source.Whole.VertexOffset);
				item.DrawnCount = source.VertexCount;
				if (row.Wrinkle) {
					state.BuildWrinkle(entry, *row.Wrinkle, sourceName, sourceOwner);
					if (entry.Subdivision < 0) continue;
					if (entry.Subdivision > 0) {
						if (!state.Host.Meshes.Has(entry.FineName, entry.FineOwner)) continue;
						const MeshEntry &fine = state.Host.Meshes.Resolve(entry.FineName, entry.FineOwner);
						if (fine.Whole.VertexOffset < 0) continue;
						item.Drawn = ToGpu(instance, fine);
						item.DrawnFirst = static_cast<uint32_t>(fine.Whole.VertexOffset);
						item.DrawnCount = fine.VertexCount;
					}
				} else
					entry.Subdivision = -1;
				// The palette exactly as `ViewRecordingPack` hands it to the vertex stages.
				const uint64_t end = uint64_t(instance.SkinFirst) + instance.SkinCount;
				if (source.JointCount != 0 && source.JointCount <= instance.SkinCount &&
					end <= view.JointFrames.size()) {
					item.Joints = source.JointCount;
					std::vector<glm::vec4> palette(size_t(item.Joints) * 2);
					for (uint32_t joint = 0; joint < item.Joints; ++joint) {
						const core::CFrame &frame = view.JointFrames[instance.SkinFirst + joint];
						const glm::quat rotation = UnpackRotation(PackRotation(frame.Rotation()));
						palette[joint * 2] =
							glm::vec4(frame.Position.X, frame.Position.Y, frame.Position.Z, 0.0f);
						palette[joint * 2 + 1] = glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w);
					}
					if (state.Ensure(entry.Palette, palette.size() * 16))
						state.Stage<glm::vec4>(entry.Palette, palette);
				}
				state.PrepareMorphs(entry, source, row.Morphs);
				for (const scene::DeformStep &step : row.Steps)
					if (step.Kind == scene::DeformStepKind::SkinContact)
						item.Contacts.push_back(state.PrepareContact(
							entry, step, brickFirsts[viewIndex], view.ContactBricks, view.DeformSeconds
						));
				work.push_back(std::move(item));
			}
		}
		if (work.empty()) {
			state.DrawUsed = 0;
			return;
		}

		ENGINE_PROFILE_CAT("mesh deform record", core::ProfileCategory::Cloth);
		// The draw buffer: a count row, a record row per part, then its vertices.
		uint32_t rows = 1 + static_cast<uint32_t>(work.size());
		std::vector<glm::uvec4> records(1 + work.size(), glm::uvec4(0u));
		records[0] = glm::uvec4(static_cast<uint32_t>(work.size()), 0u, 0u, 0u);
		std::vector<uint32_t> dataFirst(work.size());
		for (size_t index = 0; index < work.size(); ++index) {
			dataFirst[index] = rows;
			records[1 + index] = glm::uvec4(rows, work[index].DrawnFirst, work[index].DrawnCount, 0u);
			rows += work[index].DrawnCount * DRAW_ROWS;
			Entry &entry = *work[index].Part;
			entry.Record = static_cast<uint32_t>(index);
			entry.DrawnFirst = static_cast<int32_t>(work[index].DrawnFirst);
			entry.DrawnCount = work[index].DrawnCount;
		}
		if (!state.Ensure(state.Draw, size_t(rows) * 16, true)) return;
		state.DrawUsed = rows * 16;
		state.Stage<glm::uvec4>(state.Draw, records);

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(state.Device());
		if (command == nullptr) return;
		if (!state.FlushStaging(command)) {
			SDL_CancelGPUCommandBuffer(command);
			return;
		}
		// Timed while something reads device time, or on request.
		uint32_t timing = VulkanTimestamps::NO_SLOT;
		if (state.Timing || state.Host.ProfileTier == ProfilingTier::Full) {
			if (!state.TimestampsProbed) {
				state.TimestampsProbed = true;
				state.Timestamps.Probe(state.Device());
			}
			timing = state.Timestamps.Begin(command);
			if (timing != VulkanTimestamps::NO_SLOT) state.Timestamps.Mark(command);
		}
		std::vector<Pending::Slice> slices;
		uint32_t readbackBytes = 0;
		for (size_t index = 0; index < work.size(); ++index) {
			Work &item = work[index];
			Entry &entry = *item.Part;
			const View &view = *item.Source;
			const float dt =
				entry.Primed ? static_cast<float>(
								   std::clamp(view.DeformSeconds - entry.Seconds, 0.0, double(LONGEST_STEP))
							   )
							 : 0.0f;
			entry.Seconds = view.DeformSeconds;
			entry.Current ^= 1u;
			const uint32_t triangles = static_cast<uint32_t>(entry.Topology.Triangles.size() / 3);
			DeformUniforms base;
			const glm::quat rotation = UnpackRotation(item.Skin.Rotation);
			base.Position = glm::vec4(item.Skin.Position, 0.0f);
			base.Rotation = glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w);
			base.Scale = glm::vec4(item.Skin.Scale, dt);
			base.Counts = glm::uvec4(entry.VertexCount, triangles, item.FirstVertex, item.Joints);
			Buffer &deformed = entry.Deformed[entry.Current];
			DeformUniforms skinning = base;
			skinning.Slots = glm::uvec4(entry.Morphed ? 1u : 0u, 0u, 0u, 0u);
			state.Dispatch(
				command,
				state.Pipeline("deform-skin.comp"),
				{entry.TopologyWords.Handle,
				 entry.RestRows.Handle,
				 state.Host.Meshes.Vertices(),
				 state.Host.Meshes.Attributes(),
				 state.Or(entry.Palette),
				 state.Or(entry.MorphWords),
				 state.Or(entry.MorphWeights)},
				{deformed.Handle, entry.Attributes.Handle},
				skinning,
				Groups(entry.VertexCount, 64)
			);
			if (item.Row->Cloth) {
				const scene::DeviceClothPart &cloth = *item.Row->Cloth;
				const uint32_t first = state.Cloth.FirstOf(entry.World, *cloth.Sheet);
				if (first != NONE) {
					DeformUniforms uniforms = base;
					uniforms.Slots = glm::uvec4(
						first + cloth.First, cloth.Count, std::bit_cast<uint32_t>(cloth.ParticleRadius), 0u
					);
					state.Dispatch(
						command,
						state.Pipeline("deform-cloth.comp"),
						{entry.TopologyWords.Handle, entry.RestRows.Handle, state.Cloth.Positions()},
						{deformed.Handle},
						uniforms,
						Groups(entry.VertexCount, 64)
					);
				}
			}
			size_t contactIndex = 0;
			for (const scene::DeformStep &step : item.Row->Steps) {
				switch (step.Kind) {
				case scene::DeformStepKind::Tension:
					state.RunTension(command, entry, step, base, dt);
					break;
				case scene::DeformStepKind::SkinContact: {
					ContactGpu *contact = item.Contacts[contactIndex++];
					if (contact == nullptr) break;
					state.RunContact(command, entry, *contact, step, base, dt, view.DeformSeconds);
					if (step.Contactors.empty()) {
						// Nothing near: nothing in touch, known without the device.
						PublishedContacts &published = state.Contacts[{entry.World.Id(), step.Source}];
						published.Seconds = view.DeformSeconds;
						published.Reports.clear();
					} else {
						Pending::Slice slice;
						slice.From = contact->Reports.Handle;
						slice.World = entry.World;
						slice.Part = entry.Part;
						slice.Contact = step.Source;
						slice.Offset = readbackBytes;
						slice.Count = static_cast<uint32_t>(step.Contactors.size());
						slice.Seconds = view.DeformSeconds;
						for (const scene::Contactor &contactor : step.Contactors)
							slice.Sources.push_back(contactor.Source);
						readbackBytes += slice.Count * 48;
						slices.push_back(std::move(slice));
					}
					break;
				}
				case scene::DeformStepKind::Program:
					state.RunProgram(command, entry, step, base);
					break;
				}
			}
			state.Normals(command, entry.TopologyWords, entry.RestRows, deformed, entry.Frames, base);
			const Buffer *drawnTopology = &entry.TopologyWords, *drawnRest = &entry.RestRows,
						 *drawnDeformed = &deformed, *drawnAttributes = &entry.Attributes;
			DeformUniforms drawn = base;
			if (item.Row->Wrinkle && entry.Subdivision >= 0) {
				const scene::WrinkleMesh &settings = *item.Row->Wrinkle;
				const uint32_t fineCount = static_cast<uint32_t>(entry.Fine.BaseTriangle.size());
				const uint32_t fineTriangles = static_cast<uint32_t>(entry.Fine.Triangles.size() / 3);
				// The coarse tension that seeds the folds, measured without filters.
				DeformUniforms uniforms = base;
				uniforms.Slots = glm::uvec4(1u, 0u, 0u, 0u);
				state.Dispatch(
					command,
					state.Pipeline("deform-triangles.comp"),
					{entry.TopologyWords.Handle,
					 entry.RestRows.Handle,
					 deformed.Handle,
					 entry.TensionRest.Handle},
					{entry.Frames.Handle},
					uniforms,
					Groups(triangles, 64)
				);
				uniforms.Slots = glm::uvec4(NONE, NONE, 0u, 0u);
				uniforms.A = glm::vec4(0.0f);
				state.Dispatch(
					command,
					state.Pipeline("deform-tension.comp"),
					{entry.TopologyWords.Handle, entry.RestRows.Handle, entry.Frames.Handle},
					{entry.Attributes.Handle, entry.WrinkleTension.Handle},
					uniforms,
					Groups(entry.VertexCount, 64)
				);
				DeformUniforms fine = base;
				fine.Counts = glm::uvec4(fineCount, fineTriangles, 0u, 0u);
				const float wavelength =
					settings.Wavelength > 0.0f
						? settings.Wavelength
						: md::WrinkleWavelength(settings.FabricStiffness, settings.SubstrateStiffness);
				fine.Slots =
					glm::uvec4(Reference(settings.RadiusAttribute), 0u, 0u, entry.WrinklePrimed ? 1u : 0u);
				fine.A = glm::vec4(settings.Radius, wavelength, settings.Sharpness, settings.Seed);
				state.Dispatch(
					command,
					state.Pipeline("deform-wrinkle-attach.comp"),
					{entry.FineTopology.Handle,
					 entry.FineRest.Handle,
					 deformed.Handle,
					 entry.WrinkleTension.Handle,
					 entry.Attributes.Handle},
					{entry.Anchors.Handle, entry.GuessA.Handle, entry.Offsets.Handle},
					fine,
					Groups(fineCount, 64)
				);
				fine.A = glm::vec4(settings.PreStretch, settings.Bending, 0.0f, 0.0f);
				Buffer *last = &entry.GuessA, *next = &entry.GuessB;
				for (int32_t sweep = 0; sweep < std::clamp(settings.Iterations, 0, 128); ++sweep) {
					state.Dispatch(
						command,
						state.Pipeline("deform-wrinkle-solve.comp"),
						{entry.FineTopology.Handle,
						 entry.FineRest.Handle,
						 entry.Anchors.Handle,
						 last->Handle},
						{next->Handle},
						fine,
						Groups(fineCount, 64)
					);
					std::swap(last, next);
				}
				state.Dispatch(
					command,
					state.Pipeline("deform-wrinkle-finish.comp"),
					{entry.FineTopology.Handle,
					 entry.FineRest.Handle,
					 entry.Anchors.Handle,
					 last->Handle,
					 entry.Attributes.Handle},
					{entry.FineDeformed.Handle, entry.Offsets.Handle, entry.FineAttributes.Handle},
					fine,
					Groups(fineCount, 64)
				);
				state.Normals(
					command, entry.FineTopology, entry.FineRest, entry.FineDeformed, entry.FineFrames, fine
				);
				entry.WrinklePrimed = true;
				drawnTopology = &entry.FineTopology;
				drawnRest = &entry.FineRest;
				drawnDeformed = &entry.FineDeformed;
				drawnAttributes = &entry.FineAttributes;
				drawn.Counts = fine.Counts;
			}
			const glm::quat drawnRotation = UnpackRotation(item.Drawn.Rotation);
			drawn.Position = glm::vec4(item.Drawn.Position, 0.0f);
			drawn.Rotation = glm::vec4(drawnRotation.x, drawnRotation.y, drawnRotation.z, drawnRotation.w);
			drawn.Scale = glm::vec4(item.Drawn.Scale, dt);
			drawn.Slots = glm::uvec4(dataFirst[index], 0u, 0u, 0u);
			state.Dispatch(
				command,
				state.Pipeline("deform-store.comp"),
				{drawnTopology->Handle, drawnRest->Handle, drawnDeformed->Handle, drawnAttributes->Handle},
				{state.Draw.Handle},
				drawn,
				Groups(item.DrawnCount, 64)
			);
			if (item.Row->WantPositions) {
				Pending::Slice slice;
				slice.From = drawnDeformed->Handle;
				slice.Attributes = drawnAttributes->Handle;
				slice.World = entry.World;
				slice.Part = entry.Part;
				slice.Positions = true;
				slice.Offset = readbackBytes;
				slice.Count = item.DrawnCount;
				slice.Seconds = view.DeformSeconds;
				readbackBytes += item.DrawnCount * 48;
				slice.AttributesOffset = readbackBytes;
				readbackBytes += item.DrawnCount * 64;
				slices.push_back(std::move(slice));
			}
			entry.Primed = true;
			state.Statistics.Parts++;
			state.Statistics.Vertices += item.DrawnCount;
		}

		Pending pending;
		if (!slices.empty()) {
			pending.Transfer = state.AcquireDownload(readbackBytes, pending.TransferBytes);
			if (pending.Transfer != nullptr) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				for (const Pending::Slice &slice : slices) {
					// Three rows a vertex of positions, or three rows a contactor of reports.
					const SDL_GPUBufferRegion source{slice.From, 0, slice.Count * 48u};
					const SDL_GPUTransferBufferLocation destination{pending.Transfer, slice.Offset};
					gpu::DownloadBuffer(copy, &source, &destination, "mesh-deform.vertices");
					if (slice.Attributes == nullptr) continue;
					const SDL_GPUBufferRegion channels{slice.Attributes, 0, slice.Count * 64u};
					const SDL_GPUTransferBufferLocation into{pending.Transfer, slice.AttributesOffset};
					gpu::DownloadBuffer(copy, &channels, &into, "mesh-deform.attributes");
				}
				SDL_EndGPUCopyPass(copy);
				pending.Slices = std::move(slices);
			}
		}
		if (timing != VulkanTimestamps::NO_SLOT) {
			state.Timestamps.Mark(command);
			state.Timestamps.Submitted(timing);
			state.TimedSlots.push_back(timing);
		}
		state.LogTimings();
		if (pending.Transfer == nullptr) {
			SDL_SubmitGPUCommandBuffer(command);
			return;
		}
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		if (fence == nullptr) {
			gpu::ReleaseTransferBuffer(state.Device(), pending.Transfer);
			return;
		}
		pending.Fence = fence;
		state.InFlight.push_back(std::move(pending));
	}

	uint32_t MeshDeformStage::SkinWord(core::Name world, uint64_t source, const MeshEntry &mesh) const {
		const auto found = Held->Entries.find(DeformKey{world.Id(), source});
		if (found == Held->Entries.end()) return NONE;
		const Entry &entry = found->second;
		if (entry.Record == NONE || entry.DrawnFirst != mesh.Whole.VertexOffset ||
			entry.DrawnCount != mesh.VertexCount)
			return NONE;
		return 0x80000000u | entry.Record;
	}

	bool MeshDeformStage::HasDeformed() const {
		return !Held->Entries.empty();
	}

	SDL_GPUBuffer *MeshDeformStage::DrawBuffer() const {
		return Held->Draw.Handle;
	}

	uint32_t MeshDeformStage::DrawBytes() const {
		return Held->Draw.Handle != nullptr ? Held->DrawUsed : 0;
	}

	const MeshDeformStatistics &MeshDeformStage::Statistics() const {
		return Held->Statistics;
	}

	void MeshDeformStage::Publish(ecs::Store &store, core::Name world) {
		State &state = *Held;
		state.Cloth.Publish(store, world);
		const uint32_t id = world.Id();
		for (auto &[key, published] : state.Positions) {
			if (key.first != id) continue;
			const ecs::Entity part(key.second);
			if (!store.Alive(part)) continue;
			scene::DeformReadback readback;
			if (const auto *existing = store.Get<scene::DeformReadback>(part))
				readback.RequestedAt = existing->RequestedAt;
			if (const auto *existing = store.Get<scene::DeformReadback>(part);
				existing && existing->ReadAt >= published.Seconds)
				continue;
			readback.ReadAt = published.Seconds;
			readback.Positions = published.Positions;
			readback.Attributes = published.Attributes;
			store.Set(part, std::move(readback));
		}
		for (auto &[key, published] : state.Contacts) {
			if (key.first != id) continue;
			const ecs::Entity contact(key.second);
			if (!store.Alive(contact)) continue;
			scene::SkinContactState contactState;
			if (const auto *existing = store.Get<scene::SkinContactState>(contact)) {
				if (existing->ReadAt >= published.Seconds) continue;
				contactState = *existing;
			}
			contactState.ReadAt = published.Seconds;
			contactState.Contacts = published.Reports;
			std::vector<uint64_t> touching;
			for (const scene::ContactReport &report : published.Reports)
				touching.push_back(report.Contactor);
			std::sort(touching.begin(), touching.end());
			for (const uint64_t source : touching)
				if (!std::binary_search(contactState.Touching.begin(), contactState.Touching.end(), source) &&
					store.Alive(ecs::Entity(source)))
					scene::LogSkinContactTouch(store, contact, ecs::Entity(source));
			contactState.Touching = std::move(touching);
			store.Set(contact, std::move(contactState));
		}
	}

	void MeshDeformStage::Shutdown() {
		if (!Held) return;
		State &state = *Held;
		if (state.Device() == nullptr) return;
		state.Cloth.Shutdown();
		for (Pending &pending : state.InFlight) {
			SDL_WaitForGPUFences(state.Device(), true, &pending.Fence, 1);
			SDL_ReleaseGPUFence(state.Device(), pending.Fence);
			gpu::ReleaseTransferBuffer(state.Device(), pending.Transfer);
		}
		state.InFlight.clear();
		for (const auto &[transfer, bytes] : state.SpareDownloads)
			gpu::ReleaseTransferBuffer(state.Device(), transfer);
		state.SpareDownloads.clear();
		state.Timestamps.Shutdown();
		state.TimedSlots.clear();
		for (auto &[key, entry] : state.Entries)
			state.Release(entry);
		state.Entries.clear();
		state.Release(state.Draw);
		state.Release(state.Bricks);
		state.Release(state.Empty);
		if (!state.Warming.empty()) state.CollectPipelines();
		state.WarmedUses = 0;
		for (auto &[name, pipeline] : state.Pipelines)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device(), pipeline);
		state.Pipelines.clear();
		if (state.Upload != nullptr) gpu::ReleaseTransferBuffer(state.Device(), state.Upload);
		state.Upload = nullptr;
		state.UploadBytes = 0;
	}
}

namespace engine::render {
	void PublishMeshDeformReadbacks(Renderer &renderer, ecs::Store &store, core::Name world) {
		auto &state = RendererAccess::State(renderer);
		if (state && state->MeshDeform) state->MeshDeform->Publish(store, world);
	}

	MeshDeformFrame LastMeshDeformFrame(const Renderer &renderer) {
		const auto &state = RendererAccess::State(renderer);
		if (!state || !state->MeshDeform) return {};
		const MeshDeformStatistics &statistics = state->MeshDeform->Statistics();
		return {
			statistics.Parts,
			statistics.Vertices,
			statistics.Dispatches,
			statistics.DeviceMilliseconds,
			statistics.ClothParticles,
			statistics.ClothDeviceMilliseconds
		};
	}
}
