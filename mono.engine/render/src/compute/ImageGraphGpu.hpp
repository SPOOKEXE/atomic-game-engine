#pragma once

// Device residency derived from imagegraph documents. Authored values remain with
// their host; these copies and signatures exist only to reuse accepted GPU work.

#include "diagnostics/VulkanTimestamps.hpp"
#include "resources/ChannelStorage.hpp"
#include "resources/ShaderBinary.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

namespace engine::render {
	struct ImageGraphGpuUniforms {
		std::array<uint32_t, 4> Control{};
		std::array<int32_t, 4> Extents{};
		std::array<int32_t, 4> Region{};
		std::array<float, 4> Colour{};
		std::array<float, 4> Affine{};
		std::array<float, 4> Parameters{};
		std::array<std::array<float, 4>, 2> Values{};
		std::array<std::array<float, 4>, 4> StopPositions{};
		std::array<std::array<float, 4>, 16> StopColours{};
	};
	static_assert(sizeof(ImageGraphGpuUniforms) == 448);

	// One device image: its size, with the bytes all its levels really take, and the channels it
	// keeps. Only a publication has more than one level, since only surfaces see it from afar.
	struct ImageGraphGpuImage {
		imagegraph::ImageExtent Extent;
		ChannelStorage Storage;
		uint32_t Levels = 1;

		bool operator==(const ImageGraphGpuImage &) const = default;
	};
	struct ImageGraphGpuNode {
		SDL_GPUTexture *Texture = nullptr;
		ImageGraphGpuImage Image;
		uint64_t AuthoredSignature = 0;
		// What the texture holds. The image stays as it was when the texture is given up, so that
		// the next one is stored alike.
		uint64_t AcceptedSignature = 0;
		// What was last worked out, whether or not an image kept it.
		uint64_t ComputedSignature = 0;
		// A node that changed read this one while it stood still, so its image is worth keeping.
		bool Kept = false;
	};
	struct ImageGraphFusionInput;
	// Nodes that one dispatch draws. See ImageGraphFusion.hpp.
	struct ImageGraphFusedPass {
		// In drawing order.
		std::vector<uint32_t> Nodes;
		// Whose images it samples and writes, in binding order.
		std::vector<uint32_t> Reads;
		std::vector<uint32_t> Writes;
		// Its shader. Empty for one node, which the one-node shader draws, and once it is compiled.
		std::string Source;
	};
	// The shader of one fused pass, shared by every graph that has the same one.
	struct ImageGraphProgram {
		explicit ImageGraphProgram(SDL_GPUDevice *device) : Device(device) {}
		~ImageGraphProgram();
		ImageGraphProgram(const ImageGraphProgram &) = delete;
		ImageGraphProgram &operator=(const ImageGraphProgram &) = delete;

		SDL_GPUDevice *Device;
		// Set by the task that makes it.
		std::atomic<SDL_GPUComputePipeline *> Pipeline{nullptr};
		std::atomic<bool> Refused{false};
	};
	// One set of nodes that was drawn together, and once it has come back often enough, the passes
	// that draw it. See ImageGraphFusion.hpp.
	struct ImageGraphFusedPlan {
		uint64_t Key = 0;
		uint32_t Seen = 0;
		uint64_t Used = 0;
		bool Refused = false;
		std::vector<ImageGraphFusedPass> Passes;
		// One for each pass, null where the one-node shader draws it.
		std::vector<std::shared_ptr<ImageGraphProgram>> Programs;
	};
	struct ImageGraphGpuPublication {
		core::Name Name;
		SDL_GPUTexture *Texture = nullptr; // Owned by TextureTable after commit.
		ImageGraphGpuImage Image;
		imagegraph::OutputSpace Space = imagegraph::OutputSpace::SRGB;
		imagegraph::OutputFormat Format = imagegraph::OutputFormat::RGBA8;
		uint64_t Signature = 0;
	};
	struct ImageGraphGpuDocument {
		core::Name Owner;
		imagegraph::Document Document;
		imagegraph::Plan Plan;
		std::vector<ImageGraphSourceBinding> Sources;
		std::vector<ImageGraphGpuNode> Nodes;
		std::vector<ImageGraphGpuPublication> Publications;
		uint64_t GeometrySignature = 0;
		std::vector<imagegraph::ExecutionPlan> Executions;
		std::vector<uint64_t> ExecutionSignatures;
		std::vector<ImageGraphFusedPlan> Fused;
		// Evaluations in a row that ran fused.
		uint32_t FusedRun = 0;
		// Content-addressed source texture the last Pending evaluation waits for.
		core::Name NeededSource;
		core::Name MissingSource;
		// When this graph last recorded work into its resident nodes. One that has rested a
		// Bounds::Idle gives them up to a graph that would otherwise be sliced; see EvictResting.
		std::chrono::steady_clock::time_point Changed{};
	};

	// One evaluation too large to keep resident, recorded in slices. Intermediates come
	// from a pool and return to it after their last reader; nothing survives the job.
	struct ImageGraphGpuJob {
		struct Pooled {
			SDL_GPUTexture *Texture = nullptr;
			ImageGraphGpuImage Image;
			bool Free = true;
		};
		const ImageGraphGpuDocument *Graph = nullptr;
		core::Name Published;
		uint64_t Signature = 0;
		imagegraph::ExecutionPlan Execution;
		// What each node's image stores.
		std::vector<ImageGraphGpuImage> Shapes;
		std::vector<uint32_t> Readers;
		// Pool index of each node's image, or -1.
		std::vector<int32_t> Images;
		std::vector<Pooled> Pool;
		int32_t Scratch = -1;
		// Next node in Execution.Order, its pass and its first unrecorded row.
		size_t Position = 0;
		uint32_t Pass = 0;
		uint32_t Row = 0;
		uint64_t Dispatches = 0;
		std::chrono::steady_clock::time_point Touched{};
	};

	// What one AdvanceImageGraphJob call evaluates and where it publishes.
	struct ImageGraphJobRequest {
		ImageGraphGpuDocument &Graph;
		core::Name Published;
		uint64_t Signature = 0;
		uint64_t PublicationSignature = 0;
		size_t Output = 0;
	};

	// Timestamps for every submission that can be on the device at once. One VulkanTimestamps holds
	// four of them, which is fewer than one frame of moving graphs submits.
	class ImageGraphGpuTimings {
	  public:
		static constexpr uint32_t BANKS = 3;
		static constexpr uint32_t SLOTS = BANKS * VulkanTimestamps::SLOTS;
		static constexpr uint32_t NO_SLOT = SLOTS;

		bool Probe(SDL_GPUDevice *);
		// Opens a free slot and writes its first mark, or returns NO_SLOT.
		uint32_t Begin(SDL_GPUCommandBuffer *);
		void Mark(uint32_t slot, SDL_GPUCommandBuffer *);
		void Submitted(uint32_t slot);
		void Abandon(uint32_t slot);
		bool Pending(uint32_t slot) const;
		bool Collect(uint32_t slot, double *times, uint32_t &count);
		void Shutdown();

	  private:
		std::array<VulkanTimestamps, BANKS> Banks;
	};

	struct ImageGraphGpuState {
		static constexpr size_t MAXIMUM_GRAPHS = 64;
		static constexpr size_t MAXIMUM_PENDING = 8;
		// What decides when a graph is cut into slices. A test lowers them, so that small
		// images reach them.
		struct Bounds {
			// Bytes that all graphs together keep.
			size_t Resident = imagegraph::Limits::MaximumRetainedBytes;
			// Pixel work one resident evaluation may submit at once.
			uint64_t ResidentWork = uint64_t(1024) * 1024 * 1024;
			// Pixel work one job slice records; the next waits for its fence.
			uint64_t SliceWork = uint64_t(256) * 1024 * 1024;
			// A job nobody asked for in this long is abandoned for the next graph.
			std::chrono::milliseconds Idle{2000};
			// How often evaluations ask the device what it has finished. Every graph of a frame
			// asks, and the answers of one frame are the same.
			std::chrono::microseconds Poll{1000};
			// Times the same nodes are drawn together before they get shaders of their own. A graph
			// that is drawn once never pays for a compile.
			uint32_t FuseAfter = 3;
			// Fused evaluations in a row after which images that only the one-node shader needs go.
			uint32_t ReleaseAfter = 60;
		};
		// Each node may retire its texture, plus one publication.
		static constexpr size_t MAXIMUM_RETIRED = imagegraph::Limits::MaximumNodes + 1;
		// Blur scratch shapes kept for the next blur.
		static constexpr size_t MAXIMUM_SCRATCHES = 4;
		// Sets of nodes one graph remembers. Inputs that move apart from each other make several.
		static constexpr size_t MAXIMUM_FUSED = 8;
		// Intermediate and publication formats; see INTERMEDIATES and PUBLICATIONS.
		static constexpr size_t INTERMEDIATE_FORMATS = 6;
		static constexpr size_t PUBLICATION_FORMATS = 8;
		struct Pending {
			SDL_GPUFence *Fence = nullptr;
			std::array<SDL_GPUTexture *, MAXIMUM_RETIRED> Retired{};
			std::array<size_t, MAXIMUM_RETIRED> Bytes{};
			size_t Count = 0;
		};
		struct Reservation {
			uint64_t Key = 0;
			bool Inserted = false;
		};
		// The wide row pass of a blur. Nothing in one outlives its blur, so every graph shares them.
		struct Scratch {
			SDL_GPUTexture *Texture = nullptr;
			ImageGraphGpuImage Image;
			std::chrono::steady_clock::time_point Used{};
		};
		// One pipeline for each storage format, made when a node first writes it, and whether the
		// device can write it at all.
		std::array<SDL_GPUComputePipeline *, INTERMEDIATE_FORMATS> Compute{};
		std::array<bool, INTERMEDIATE_FORMATS> Writable{};
		// One pass for each published format, likewise.
		std::array<SDL_GPUGraphicsPipeline *, PUBLICATION_FORMATS> Publish{};
		std::array<bool, PUBLICATION_FORMATS> Drawable{};
		std::vector<Scratch> Scratches;
		// Channels of each node in the document being evaluated, kept for its allocation.
		std::vector<core::ChannelLayout> Layouts;
		std::unordered_map<uint64_t, ImageGraphGpuDocument> Documents;
		std::array<Pending, MAXIMUM_PENDING> PendingSubmissions{};
		ImageGraphGpuJob Job;
		SDL_GPUFence *JobFence = nullptr;
		// Set after a job's allocation fails, so the retry does not run every frame.
		std::chrono::steady_clock::time_point JobRetryAt{};
		ImageGraphGpuTimings Timestamps;
		// What each timed submission evaluated, for the content work log.
		struct TimedWork {
			core::Name Asset;
			uint64_t SubmittedNanoseconds = 0;
			uint64_t Bytes = 0;
			// Which evaluation it was, or zero for a slice of one.
			uint64_t Sequence = 0;
		};
		std::array<TimedWork, ImageGraphGpuTimings::SLOTS> TimedWorks{};
		std::chrono::steady_clock::time_point Collected{};
		Bounds Bound;
		ImageGraphStatistics Profile;
		uint64_t Sequence = 0;
		bool Instrumented = false;
		std::map<assets::ContentHash, std::weak_ptr<ImageGraphProgram>> Programs;
		uint64_t FusedClock = 0;
		// The numbers of the pass being recorded.
		std::vector<std::array<uint32_t, 4>> Numbers;
		// Makes the programs. It ends before what its tasks use does.
		std::optional<parallel::TaskScope> Making;

		// A table slot is reserved before recording. Commit cannot allocate and happens
		// only after submit succeeds; cancel removes only an empty newly reserved slot.
		bool Reserve(TextureTable &, core::Name owner, core::Name name, size_t bytes, Reservation &);
		void Cancel(TextureTable &, const Reservation &);
		SDL_GPUTexture *Commit(
			TextureTable &,
			const Reservation &,
			SDL_GPUTexture *,
			const ImageGraphGpuImage &,
			imagegraph::OutputSpace,
			imagegraph::OutputFormat
		);
		void Touch(TextureTable &, core::Name owner, core::Name name);
		void Collect(SDL_GPUDevice *);
		// Collects when Bounds::Poll has passed, or when no submission slot is left.
		void CollectDue(SDL_GPUDevice *);
		// A scratch of this shape, made when no earlier blur left one; null when that fails.
		SDL_GPUTexture *TakeScratch(SDL_GPUDevice *, const ImageGraphGpuImage &);
		void AbandonJob(SDL_GPUDevice *);
		// Releases the resident nodes of graphs other than `keep` that have not changed in a
		// Bounds::Idle, longest resting first, until `wanted` more bytes fit the retained budget.
		// Their publications stay, so they keep answering Reused until their next edit.
		void EvictResting(SDL_GPUDevice *, const ImageGraphGpuDocument &keep, size_t wanted);
		void ReleaseDocument(SDL_GPUDevice *, TextureTable &, ImageGraphGpuDocument &);
		// The passes for these nodes, or null while the one-node shader has to draw them: they have
		// not come back often enough, their shaders are being made, or they cannot be fused.
		const ImageGraphFusedPlan *
		Fuse(SDL_GPUDevice *, const ShaderBinary &, ImageGraphGpuDocument &, const ImageGraphFusionInput &);
		void Shutdown(SDL_GPUDevice *, TextureTable &);
	};

	// Native node family with up to four sampled inputs. Writes `rows` rows of
	// one bounded image from `firstRow`, a multiple of eight; zero rows means all of them.
	// `stored` is `ChannelStorage::Selection` of the target.
	bool RecordImageGraphNode(
		SDL_GPUCommandBuffer *,
		SDL_GPUComputePipeline *,
		SDL_GPUSampler *,
		const std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumInputs> &,
		SDL_GPUTexture *,
		const ImageGraphGpuUniforms &,
		uint32_t stored,
		uint32_t firstRow = 0,
		uint32_t rows = 0
	);
	// Draws one fused pass over an image of `extent`.
	bool RecordFusedImageGraphPass(
		SDL_GPUCommandBuffer *,
		SDL_GPUComputePipeline *,
		SDL_GPUSampler *,
		std::span<SDL_GPUTexture *const> reads,
		std::span<SDL_GPUTexture *const> writes,
		std::span<const std::array<uint32_t, 4>> numbers,
		const imagegraph::ImageExtent &extent
	);
	// The part of a source a publication copies and how. A zero extent copies
	// the whole source. Stored is `ChannelStorage::Selection` of the target.
	struct PublicationSource {
		uint32_t Width = 0;
		uint32_t Height = 0;
		bool Opaque = false;
		uint32_t Stored = ChannelStorage{}.Selection();
	};
	// Draws an intermediate into a publication target; decode applies only to sRGB RGBA8.
	bool RecordImageGraphPublication(
		SDL_GPUCommandBuffer *,
		SDL_GPUGraphicsPipeline *,
		SDL_GPUSampler *,
		SDL_GPUTexture *,
		SDL_GPUTexture *,
		bool decode,
		PublicationSource region = {},
		bool cycle = false
	);
}
