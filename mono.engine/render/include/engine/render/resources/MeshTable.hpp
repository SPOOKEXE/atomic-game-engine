#pragma once

// arch-waiver public-header: forward renderer API. Asset hosts retain this
// complete mesh residency contract.

// Renderer meshes share one vertex buffer and one index buffer.
// Growth makes larger buffers and copies the old ones into them on the device.
// `Drop` and `DropOwner` release meshes.
//
// `Add` accumulates on the host and `Flush` sends what is new, so the cost of
// admitting a batch of meshes is one transfer of the batch rather than one
// transfer of the whole table per mesh.
//
// @tier L12 · client

#include <engine/assets/Mesh.hpp>
#include <engine/core/GrowingArray.hpp>
#include <engine/core/Name.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

struct SDL_GPUBuffer;
struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPUTransferBuffer;

namespace engine::render {
	struct MeshDerived;

	// Where one run of triangles sits in the shared buffers.
	//
	// @client
	// @since v0.9
	struct MeshRange {
		// The first index of the run, as an offset into the shared index
		// buffer.
		uint32_t FirstIndex = 0;

		// How many indices it covers.
		uint32_t IndexCount = 0;

		// What to add to every index before it names a vertex.
		//
		// Draw calls apply this offset, so uploaded mesh indices stay unchanged.
		int32_t VertexOffset = 0;
	};

	// An immutable, material-local page of a resident mesh.
	//
	// Pages bound indirect work without changing the source index stream. Their
	// bounds and surface metric are built once at admission, so a view can make a
	// device-side LOD decision without reading mesh vertices back from the GPU.
	struct MeshCluster {
		// Indexed submesh range represented by this cluster.
		MeshRange Range;
		// Cluster bounds centre in mesh space.
		core::Vector3 Centre;
		// Cluster bounds half extent in mesh space.
		core::Vector3 Extent;
		// Surface area used by device-side LOD selection.
		float SurfaceArea = 0.0f;
		// Material run associated with Range.
		uint32_t Material = std::numeric_limits<uint32_t>::max();
	};

	// Scalar representation of one packed vertex stream.
	enum class PackedMeshFormat : uint32_t {
		Float32,
		Float16,
		Float8E4M3FN,
		Signed16,
		Unsigned16,
		Signed8,
		Unsigned8,
		Signed4,
		Unsigned4,
		Boolean,
	};

	// Layout and quantization range of one packed vertex attribute stream.
	struct PackedMeshStream {
		// Byte range within PackedMeshData::Vertices.
		uint32_t ByteOffset = 0;
		// Number of bytes occupied by this stream.
		uint32_t ByteCount = 0;
		// Attribute values stored in this stream.
		uint32_t ValueCount = 0;
		// Scalar components per attribute value.
		uint32_t Components = 0;
		// Scalar encoding used for each component.
		PackedMeshFormat Format = PackedMeshFormat::Float32;
		// Decoding range for normalized packed values.
		float Minimum = 0.0f;
		// Upper decoding range for normalized packed values.
		float Maximum = 1.0f;
	};

	// Packed mesh bytes and metadata admitted without expanding vertices.
	struct PackedMeshData {
		// Packed vertex attribute bytes.
		std::vector<std::byte> Vertices;
		// Triangle indexes into the packed vertex rows.
		std::vector<uint32_t> Indices;
		// Material ranges within Indices.
		std::vector<assets::Submesh> Submeshes;
		// Layout of position, normal, and texture streams.
		std::array<PackedMeshStream, 3> Streams;
		// Mesh-space axis-aligned bounds.
		core::Vector3 Minimum;
		// Mesh-space axis-aligned bounds maximum.
		core::Vector3 Maximum;
		// Number of vertex rows addressed by Indices.
		uint32_t VertexCount = 0;

		// Checks stream ranges, counts, and submesh indexes.
		bool IsValid() const;
	};

	// New values for part of one resident mesh's vertices, `MeshTable::Patch`'s
	// input. Each span is empty to leave that stream alone, or exactly `Count`
	// records: three floats per position or normal, two per texture
	// coordinate, four per attribute channel.
	struct MeshVertexPatch {
		uint32_t First = 0;
		uint32_t Count = 0;
		std::span<const float> Positions;
		std::span<const float> Normals;
		std::span<const float> TexCoords;
		std::array<std::span<const float>, 4> Attributes;
		// A box to fit the mesh with instead of the one its positions span
		// (`scene::EditableMeshFit`).
		std::optional<std::pair<core::Vector3, core::Vector3>> Fit;
	};

	// One mesh of `MeshTable::PatchAll`: what `Patch` takes, and what it answered.
	// @since v0.28
	struct MeshPatchOrder {
		core::Name Name;
		MeshVertexPatch Patch;
		bool Done = false;
	};

	// Outcome of copying resident mesh data to CPU-owned storage.
	enum class MeshCopyStatus : uint8_t {
		Copied,
		Missing,
		OverLimit,
		Packed,
		Invalid,
	};

	// One float4 shader channel of a resident mesh, vertex by vertex.
	struct MeshChannel {
		const float *First = nullptr;
		// Floats from one vertex to the next.
		size_t Stride = 0;
		size_t Count = 0;

		explicit operator bool() const {
			return First != nullptr;
		}

		// The four floats of one vertex below `Count`.
		const float *operator[](size_t vertex) const {
			return First + vertex * Stride;
		}
	};

	// One registered mesh.
	//
	// @client
	// @since v0.9
	struct MeshEntry {
		// Bumped for every replacement of this exact name and content owner.
		uint64_t Revision = 0;

		// The whole mesh, for a pass that does not care about materials - the
		// shadow pass draws this and binds nothing.
		MeshRange Whole;

		// The same triangles over corners that meet once in each place, for a pass that asks for
		// places alone: a cube has 8 of them and not 24. Only the built-in shapes have one, as a
		// world holds a hundred thousand of those. No indices where there is none.
		MeshRange Corners;

		// One run per material, in the order the mesh declared them.
		//
		// Empty for a mesh with no submeshes, which is every built-in: a
		// consumer draws `Whole` and uses its own default material.
		std::vector<MeshRange> Runs;

		// What each run samples and what colour it is multiplied by, parallel
		// to `Runs`.
		//@{
		std::vector<core::Name> Textures;
		std::vector<std::array<float, 4>> Colours;
		//@}

		// How much of a texture, in texture coordinates, one mesh unit covers: over
		// the whole mesh, and over each run. Zero when that is not known, as for a
		// packed mesh or one whose coordinates were patched. Mip residency reads it.
		//@{
		float UvDensity = 0.0f;
		std::vector<float> RunUvDensity;
		//@}

		// Cluster pages built with this residency entry. A patch that moves vertices leaves
		// their boxes and areas behind: read them after `MeshTable::BoundClusters`.
		//@{
		mutable std::vector<MeshCluster> Clusters;
		mutable bool ClustersBehind = false;
		//@}

		// The middle of the mesh's own bounding box, in mesh space.
		//
		// **Subtracted before scaling, so a model authored off-centre sits where
		// the part is** rather than at an offset nobody can see the cause of.
		core::Vector3 Centre;

		// Half the mesh's own bounding box, in mesh space.
		//
		// **This is what makes `MeshPart.Size` a box rather than a multiplier.**
		// The renderer scales by `HalfExtent / Extent`, so the mesh's own box is
		// mapped exactly onto the part's - which is Roblox's `MeshPart` semantic
		// and, more usefully here, the thing that makes `scene::Bounds` true.
		// `graph::CullAndBound` tests that box against the frustum, and before
		// this the drawn geometry could be any size at all relative to it: a
		// character baked at authored scale extended ten times further than the
		// box describing it and was culled while still on screen.
		//
		// Half of one on every axis for a built-in, whose geometry is a unit
		// shape about its own origin - so `HalfExtent / 0.5` is `HalfExtent * 2`
		// and every built-in draws exactly as it did before this field existed.
		core::Vector3 Extent{0.5f, 0.5f, 0.5f};

		// How many vertices this entry owns, starting at `Whole.VertexOffset`.
		//
		// **Not drawn with, and here so the range can be given back.** A draw
		// needs an index count and a base vertex and nothing else; reclaiming
		// needs to know how much of the buffer stops being anybody's when this
		// entry is replaced. `Whole.IndexCount` was already the other half.
		uint32_t VertexCount = 0;

		// Number of palette entries a skinned instance must provide.
		uint16_t JointCount = 0;

		// Which of `assets::MeshData::Attributes` this mesh carries. Absent
		// channels read as zero.
		uint8_t AttributeMask = 0;
		// The first of this mesh's records in the table's channel values: four
		// floats for each channel of `AttributeMask`, vertex by vertex.
		// Meaningless with no mask; see `MeshTable::ChannelOf`.
		uint32_t AttributeFirst = 0;

		// Whether a picture draws `Whole` at once and in white, and not one run after the
		// other: there are none, or the vertices bring the colours the runs would have.
		bool DrawnWhole() const {
			return Runs.empty() || (AttributeMask & (1u << assets::MeshData::PAINT)) != 0;
		}

		// The morph targets of this mesh, or null for one without any. Another
		// pointer is another set, so a reader keeps what it built from one.
		std::shared_ptr<const std::vector<assets::MorphTarget>> Morphs;

		// Under which key `MeshTable` lets equal meshes share this entry's run, or zero for a
		// run that is only this entry's.
		uint64_t Content = 0;

		// Whether this entry uses the packed-vertex buffer.
		bool Packed = false;
		// First packed byte owned by this entry.
		uint32_t PackedByteOffset = 0;
		// Number of packed bytes owned by this entry.
		uint32_t PackedByteCount = 0;
		// Packed attribute layouts used to decode this entry.
		std::array<PackedMeshStream, 3> PackedStreams;
	};

	// The meshes a renderer can draw.
	//
	// @client
	// @since v0.9
	class MeshTable {
	  public:
		// The most vertices the table will hold across every mesh.
		//
		// A ceiling on device memory reachable from content, and the same
		// reasoning `assets::Mesh::MAXIMUM_VERTICES` carries one level down:
		// this one bounds the *sum*, because a game fetching a thousand valid
		// meshes is a thousand valid allocations.
		//
		// Four of the largest mesh `assets::Mesh` reads, because Studio Play
		// holds a world three times: as edited, as served and as joined.
		static constexpr size_t MAXIMUM_VERTICES = 16u * 1024u * 1024u;

		// The most records of channel values, which every vertex with all four fills.
		static constexpr size_t MAXIMUM_ATTRIBUTE_RECORDS = MAXIMUM_VERTICES * 4;

		// The same, for indices.
		static constexpr size_t MAXIMUM_INDICES = 64u * 1024u * 1024u;

		// How many flushes a freed run waits before it may be handed out again.
		//
		// **Three, because three is the most frames this engine can have in
		// flight.** `SDL_SetGPUAllowedFramesInFlight` takes 1 to 3 and
		// `Renderer` clamps to that, so a run freed three flushes ago cannot
		// still be read by anything the device has not finished. That is exactly
		// what lets `Upload` keep writing with `cycle` false: a reused run is
		// past nothing, but it is provably nobody's.
		static constexpr size_t DEFERRED_FRAMES = 3;

		// The most bytes one submission of the table sends to the device.
		//
		// **From the bus.** What comes after a submission on the queue waits until
		// it is done. An upload was measured at 25 GB/s on an RTX 4090, so this is
		// 0.7 ms there, and under 3 ms on a bus a quarter as fast. The meshes of
		// one demo's track are 143 MB, which in one go would be 6 ms.
		static constexpr size_t SUBMISSION_BYTES = 16u * 1024u * 1024u;

		// What `Claim` answers when no free run will do.
		static constexpr size_t NOWHERE = static_cast<size_t>(-1);

		MeshTable() = default;
		~MeshTable();

		MeshTable(const MeshTable &) = delete;
		MeshTable &operator=(const MeshTable &) = delete;

		// Takes the device and registers the engine's built-in meshes.
		//
		// Registers the fallback mesh used for unknown names.
		//
		// @param device The GPU device. Kept, not owned.
		// @return `false` when the built-ins could not be uploaded.
		bool Initialise(SDL_GPUDevice *device);

		// Releases the buffers.
		void Shutdown();

		// Registers a mesh, replacing one of the same name and content owner.
		// Empty owner selects shared content. Scoped queries never search other owners;
		// Resolve returns the built-in fallback when the scoped name is absent.
		//
		// The bytes are kept on the host until `Flush`, so a burst of arrivals
		// costs one upload rather than one each.
		//
		// **Replacing a name gives its old run back**, to be handed out again
		// once no frame in flight can still be reading it - see
		// `DEFERRED_FRAMES`. That is what makes a mesh a script rewrites every
		// frame cost a bounded amount of the table rather than a copy per frame.
		//
		// **Equal bytes are held once**, whatever their names and owners: their entries share
		// one run, on the host and on the device, until one of them is patched.
		//
		// @param name The name a `DrawInstance` will ask for.
		// @param mesh The geometry. An invalid one is refused.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for an invalid mesh or a table that would overflow.
		bool Add(const core::Name &name, const assets::MeshData &mesh, core::Name owner = {});
		// The same with what is read out of the mesh made ahead, by `DeriveMesh` in
		// `src/resources/MeshDerived.hpp`.
		// @since v0.28
		bool Add(
			const core::Name &name, const assets::MeshData &mesh, const MeshDerived &derived, core::Name owner
		);
		// Registers validated packed geometry without expanding its vertex attributes.
		bool AddPacked(const core::Name &name, const PackedMeshData &mesh, core::Name owner = {});

		// Rewrites part of a resident mesh's vertices where they already sit.
		//
		// **No new run, no index change**, except for a mesh that shares its run, which is
		// given its own first. The host copy is overwritten and
		// only the patched vertices are marked for the next upload. A frame
		// already submitted read its copy before this one's transfer, because
		// the copy pass is ordered after it on the queue. Bounds and cluster
		// boxes follow moved positions, and the entry's revision moves.
		//
		// @return `false`, changing nothing, for an unknown or packed entry, a
		//         range past its vertices, a span of the wrong length or an
		//         attribute channel the entry does not carry, or when a shared entry
		//         finds no room for its own run.
		bool Patch(const core::Name &name, const MeshVertexPatch &patch, core::Name owner = {});
		// `Patch` for each order in turn, with the vertices written side by side on the
		// workers. A world of cloth moves dozens of meshes a frame.
		//
		// @return How many were done.
		// @since v0.28
		size_t PatchAll(std::span<MeshPatchOrder> orders, core::Name owner = {});

		// Uploads whatever `Add` has accumulated.
		//
		// Safe to call when no mesh has changed, and cheap: only the runs
		// written since the last flush are sent, so a hundred meshes admitted in
		// one frame cost one transfer of their own size rather than a hundred
		// transfers of the whole table.
		//
		// **Also the table's clock.** Every call counts as a frame whether or
		// not anything was sent, which is what ages a freed run towards being
		// reusable. A caller that stops flushing stops reclaiming.
		//
		// @return `false` when the upload failed. The table keeps whatever it
		//         had, so a failed upload is a frame drawn with the old
		//         geometry rather than with none.
		bool Flush();

		// Sends this frame's pending mesh-residency delta ahead of the draws in the
		// command buffer owned by the render graph. A quiet node still advances the
		// deferred-run clock, because retirement is measured in rendered frames.
		//
		// A delta of up to `SUBMISSION_BYTES` is recorded into `command`, and
		// `Settle` is owed once that one was handed in. A larger one, or one that
		// needs a larger buffer, is submitted here in pieces of its own.
		//
		// @param command The frame command buffer that consumes the resident rows.
		//        It must be submitted after this call and before the next one.
		// @return `false` when a device allocation or transfer operation failed.
		//         What was on the device before is still there and still right, and
		//         all of the delta is sent again by the next call.
		bool Record(SDL_GPUCommandBuffer *command);

		// Says what became of the command buffer last given to `Record`. One that
		// was never submitted sent nothing, so its delta is owed again.
		void Settle(bool submitted);

		// Submissions the table made of its own, and the most bytes it ever put
		// into one command buffer, its own or a frame's.
		//@{
		size_t SubmissionCount() const {
			return Submissions;
		}
		size_t LargestSubmissionBytes() const {
			return LargestSubmission;
		}
		//@}

		// How many device uploads have happened.
		//
		// The number `Flush` exists to keep down, and therefore the number worth
		// asserting: a burst of arrivals that moves this by more than one has
		// lost the batching it is supposed to have.
		size_t UploadCount() const {
			return Uploads;
		}

		// Vertices and indices added but not yet uploaded.
		//
		// What the next `Flush` will send, which is the other half of the same
		// property: a delta that is the size of the whole table means the mark
		// was not kept.
		//@{
		size_t PendingVertexCount() const {
			return Total(DirtyVertices);
		}
		size_t PendingIndexCount() const {
			return Total(DirtyIndices);
		}
		size_t PendingPackedByteCount() const {
			return Total(DirtyPackedBytes);
		}

		// How many host slots are owned by nobody, waiting to be reused.
		//
		// A table whose meshes are rewritten in place holds this steady; one
		// that only ever grows leaves it at zero. See `FreeVertices`.
		//@{
		size_t FreeVertexCount() const;
		size_t FreeIndexCount() const;
		//@}

		// How much host storage the table holds, reachable or not.
		//
		// **The number that used to climb forever.** A mesh rewritten every
		// frame settles at `DEFERRED_FRAMES + 1` copies of itself and stays
		// there; before reclamation it added one copy a frame until the table
		// refused it.
		//@{
		size_t HostVertexCount() const {
			return HostVertices.size();
		}

		// The CPU copy of one mesh's vertices, or empty for a packed mesh, whose
		// vertices live only in their packed bytes.
		std::span<const assets::MeshVertex> HostVerticesOf(const MeshEntry &mesh) const {
			if (mesh.Packed || mesh.Whole.VertexOffset < 0 ||
				size_t(mesh.Whole.VertexOffset) + mesh.VertexCount > HostVertices.size()) {
				return {};
			}
			return std::span(HostVertices).subspan(size_t(mesh.Whole.VertexOffset), mesh.VertexCount);
		}
		// The CPU copy of a range's indices, relative to its first vertex.
		std::span<const uint32_t> HostIndicesOf(const MeshRange &range) const {
			if (size_t(range.FirstIndex) + range.IndexCount > HostIndices.size()) return {};
			return std::span(HostIndices).subspan(range.FirstIndex, range.IndexCount);
		}
		// The CPU copy of every packed mesh's bytes, which its streams point into.
		std::span<const std::byte> HostPackedBytes() const {
			return HostPackedVertices;
		}
		size_t HostIndexCount() const {
			return HostIndices.size();
		}
		size_t HostPackedByteCount() const {
			return HostPackedVertices.size();
		}
		// What the CPU's copies of all meshes take of its memory.
		size_t HostHeldBytes() const {
			return HostVertices.HeldBytes() + HostIndices.HeldBytes() + HostPackedVertices.HeldBytes() +
				   HostAttributeValues.HeldBytes();
		}
		size_t PackedResidentBytes() const {
			return PackedCapacity;
		}
		size_t UploadedPackedBytes() const {
			return PackedUploadBytes;
		}
		//@}
		//@}

		// One shader channel of a mesh, or an empty one for a channel the mesh does not
		// carry. Good until the table changes.
		MeshChannel ChannelOf(const MeshEntry &mesh, uint32_t channel) const {
			const uint32_t bit = 1u << channel, mask = mesh.AttributeMask;
			const size_t stride = size_t(std::popcount(mask)) * 4, first = size_t(mesh.AttributeFirst) * 4;
			if ((mask & bit) == 0 || first + mesh.VertexCount * stride > HostAttributeValues.size())
				return {};
			return {
				HostAttributeValues.data() + first + size_t(std::popcount(mask & (bit - 1))) * 4,
				stride,
				mesh.VertexCount
			};
		}

		// Host floats held for the channels of every mesh, room for more included.
		size_t ResidentAttributeFloats() const {
			return HostAttributeValues.size();
		}

		// Channel records written but not yet sent, one for each channel of a
		// vertex, and channel bytes sent in all. Adding or patching one mesh moves
		// these by that mesh's records, never by every resident mesh's.
		//@{
		size_t PendingAttributeRecordCount() const {
			return Total(DirtyAttributes);
		}
		size_t UploadedAttributeBytes() const {
			return AttributeUploadBytes;
		}
		//@}

		// The entry for a name, or the default when the name is unknown.
		//
		// Unknown names resolve to the fallback mesh; this never returns null.
		const MeshEntry &Resolve(const core::Name &name, core::Name owner = {}) const;

		// Brings the boxes and areas of a mesh's clusters up to its patched vertices. Only the
		// choice of a level on the device reads them, so a patch does not. On the thread that
		// draws.
		void BoundClusters(const MeshEntry &entry) const;

		// Whether a name has been registered.
		//
		// @param name The name.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `true` when `Resolve` would return that mesh rather than the
		//         default.
		bool Has(const core::Name &name, core::Name owner = {}) const;

		// Monotonically changes when this exact resident mesh is replaced. Zero
		// means the name is not resident for the requested owner.
		uint64_t RevisionOf(const core::Name &name, core::Name owner = {}) const;

		// Another number whenever any mesh came, changed or went. While it stands, an entry
		// that `Resolve` gave is the same one and says the same.
		// @since v0.28
		uint64_t Edition() const {
			return ContentRevision;
		}

		// Copies exact resident geometry without reading back the GPU. Explicit limits
		// keep a control request from copying an arbitrarily large content mesh.
		// Packed runtime meshes have no expanded host vertices and are refused.
		MeshCopyStatus Copy(
			const core::Name &name,
			assets::MeshData &out,
			size_t vertexLimit,
			size_t indexLimit,
			core::Name owner = {}
		) const;

		// Retires one content owner. Its ranges become reusable after DEFERRED_FRAMES.
		// Shared entries are retained; an empty owner is refused. Returns entries retired.
		size_t DropOwner(core::Name owner);
		// Releases one exact owner-scoped entry. Its host ranges remain unavailable
		// until the deferred-frame window closes, like replacement storage.
		bool Drop(const core::Name &name, core::Name owner);

		// How many meshes are registered.
		size_t Count() const {
			return Entries.size();
		}

		// Device bytes of one entry: vertices, channel values and indices. Entries
		// that share a run split it, so a sum over the table counts it once.
		uint64_t ResidentBytes(const MeshEntry &entry) const;

		// Calls `visit(name, bytes)` for every entry of every owner, in no order.
		template <class Visit> void EachResident(Visit &&visit) const {
			for (const auto &[key, entry] : Entries)
				visit(core::Name::FromId(static_cast<uint32_t>(key)), ResidentBytes(entry));
		}

		// The shared buffers, for binding.
		//@{
		SDL_GPUBuffer *Vertices() const {
			return VertexBuffer;
		}
		SDL_GPUBuffer *Indices() const {
			return IndexBuffer;
		}
		SDL_GPUBuffer *PackedVertices() const {
			return PackedVertexBuffer;
		}
		// The shader channel table `editable-attributes.glsl` reads: a row
		// count, the word the values start at, one `{first vertex, vertex
		// count, first record, mask}` row per mesh with channels sorted by
		// first vertex, then four floats per record. Exists after the first
		// upload, with zero rows when no mesh has channels.
		SDL_GPUBuffer *Attributes() const {
			return AttributeBuffer;
		}
		//@}

		// The words `Attributes` holds, built from the current entries.
		std::vector<uint32_t> BuildAttributeWords() const;

	  private:
		// Host bytes on their way to a place in a device buffer.
		struct Parcel {
			const std::byte *From = nullptr;
			SDL_GPUBuffer *To = nullptr;
			size_t Offset = 0;
			size_t Bytes = 0;
			const char *Label = nullptr;
		};

		// Sends every dirty run, into `frame` when it is small and moves no buffer.
		// Without a frame, always in submissions of its own.
		bool Upload(SDL_GPUCommandBuffer *frame);
		// Lays the parcels end to end in the staging buffer. `bytes` is their sum,
		// at most `SUBMISSION_BYTES`.
		bool Stage(std::span<const Parcel> parcels, size_t bytes);
		// The row count, the first value word and the rows, without the
		// padding up to `AttributeRowCapacity` or the values.
		std::vector<uint32_t> BuildAttributeHeader() const;
		// Where a mesh's bytes start: a vertex, an index and a record of channel values.
		struct Room {
			size_t Vertex = 0;
			size_t Index = 0;
			size_t Attribute = 0;
		};
		// A run that equal meshes share, and how many entries hold it.
		struct SharedRun {
			Room At;
			size_t Vertices = 0;
			size_t Indices = 0;
			uint8_t Mask = 0;
			size_t Holders = 0;
		};
		// Finds room for a mesh, or changes nothing and returns `false` when the table is full.
		bool Reserve(size_t vertices, size_t indices, size_t records, Room &room);
		// Puts an entry in the place of the one of that name, whose run is given back.
		void Install(const core::Name &name, core::Name owner, MeshEntry entry);
		// Gives an entry's run back, unless another entry still shares it.
		void ReleaseRun(const MeshEntry &entry);
		// Moves an entry off a shared run, so its bytes can be written. `false` when full.
		bool TakeOwnRun(MeshEntry &entry);
		// The two halves of a patch. The first checks it and does all but the vertices, and
		// may move every run. The second writes them, and touches only that entry.
		//@{
		MeshEntry *AdmitPatch(const core::Name &name, const MeshVertexPatch &patch, core::Name owner);
		void WritePatch(MeshEntry &entry, const MeshVertexPatch &patch);
		//@}

		// Fills in `MeshEntry::Corners` where that saves enough. False with no room for them.
		bool AddCorners(MeshEntry &entry, const assets::MeshData &mesh);
		bool AttributesPending() const {
			return AttributeRowsDirty || !DirtyAttributes.empty();
		}
		SDL_GPUBuffer *AttributeBuffer = nullptr;
		size_t AttributeCapacity = 0;
		// Rows the device table has room for before the values. **Grown
		// geometrically, because growing moves every value** into a new buffer.
		size_t AttributeRowCapacity = 0;
		size_t AttributeUploadBytes = 0;
		// A mesh with channels arrived or left, so the rows are resent. True
		// from the start so the first upload creates the buffer.
		bool AttributeRowsDirty = true;

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUBuffer *VertexBuffer = nullptr;
		SDL_GPUBuffer *IndexBuffer = nullptr;
		SDL_GPUBuffer *PackedVertexBuffer = nullptr;
		// The upload staging buffer, kept between uploads and mapped with
		// cycling: creating one per upload cost up to 2.5 ms a frame in
		// ClothBench, where every deformed mesh is resent each frame. Grown
		// geometrically up to `SUBMISSION_BYTES`, which no piece exceeds.
		SDL_GPUTransferBuffer *Staging = nullptr;
		size_t StagingCapacity = 0;

		// What is on the device, so a growth is a re-create rather than a
		// re-create every time.
		size_t VertexCapacity = 0;
		size_t IndexCapacity = 0;
		size_t PackedCapacity = 0;
		size_t PackedUploadBytes = 0;

		// Device uploads performed. See `UploadCount`.
		size_t Uploads = 0;

		// See `SubmissionCount` and `LargestSubmissionBytes`.
		size_t Submissions = 0;
		size_t LargestSubmission = 0;

		// Flushes performed, which is frames the table was asked to settle.
		//
		// **Counted separately from `Uploads` because reuse is timed in frames,
		// not in transfers.** A flush with nothing to send performs no upload
		// and still means a frame has passed, and a table with no device
		// performs no upload at all - so timing reclamation off `Uploads` would
		// never release anything in a headless build and could not be tested
		// without a GPU.
		size_t Generation = 0;

		// A run of host storage nobody owns, and the generation it stopped
		// being owned at.
		struct FreeBlock {
			size_t Offset = 0;
			size_t Count = 0;
			size_t FreedAt = 0;
		};

		// A run of host storage the device has not been told about.
		struct Span {
			size_t Offset = 0;
			size_t Count = 0;
		};

		// Storage given back by a replaced entry, in offset order.
		//
		// **The whole of what makes a mesh edited every frame sustainable.**
		// `Add` used to append every replacement and reclaim nothing, so an
		// `EditableMesh` a script rewrites per frame walked the table towards
		// `MAXIMUM_VERTICES` and was eventually refused - a mesh that silently
		// stopped following its own instance.
		//@{
		std::vector<FreeBlock> FreeVertices;
		std::vector<FreeBlock> FreeIndices;
		std::vector<FreeBlock> FreePackedBytes;
		std::vector<FreeBlock> FreeAttributes;
		//@}

		// What `Add` has written that `Upload` has not sent, in offset order.
		//
		// **A list rather than the single mark this used to keep.** A mark works
		// only while every write is an append; reusing a freed block writes into
		// the middle, and one high-water line cannot describe that.
		//@{
		std::vector<Span> DirtyVertices;
		std::vector<Span> DirtyIndices;
		std::vector<Span> DirtyPackedBytes;
		std::vector<Span> DirtyAttributes;
		//@}

		// What the last frame command was given, until `Settle` says it ran.
		struct CarriedRuns {
			std::vector<Span> Vertices;
			std::vector<Span> Indices;
			std::vector<Span> PackedBytes;
			std::vector<Span> Attributes;
			bool AttributeRows = false;
			bool Any = false;
		};
		CarriedRuns Carried;

		// Takes `count` contiguous slots from a free list, or `NOWHERE`.
		//
		// First fit over blocks old enough to reuse, splitting what is left. See
		// `DEFERRED_FRAMES` for what "old enough" means and why.
		static size_t Claim(std::vector<FreeBlock> &blocks, size_t count, size_t generation);

		// Gives `count` slots at `offset` back, merging with either neighbour.
		//
		// **Merged, or a mesh that shrinks and grows fragments its own hole into
		// rubble** - a run of small frees either side of a live entry is
		// unusable for anything bigger than the largest of them.
		static void Release(std::vector<FreeBlock> &blocks, size_t offset, size_t count, size_t generation);

		// Records that `count` slots at `offset` need sending, merging with
		// anything adjacent or overlapping.
		static void MarkDirty(std::vector<Span> &spans, size_t offset, size_t count);

		// How many slots a list of spans covers.
		static size_t Total(const std::vector<Span> &spans);

		// They grow in the middle of a frame, so growing may not copy them.
		core::GrowingArray<assets::MeshVertex> HostVertices{MAXIMUM_VERTICES};
		core::GrowingArray<uint32_t> HostIndices{MAXIMUM_INDICES};
		core::GrowingArray<std::byte> HostPackedVertices{MAXIMUM_VERTICES * sizeof(assets::MeshVertex)};
		// Channel values, four floats per record; free lists and dirty spans
		// count records.
		core::GrowingArray<float> HostAttributeValues{MAXIMUM_ATTRIBUTE_RECORDS * 4};
		std::unordered_map<uint64_t, MeshEntry> Entries;
		// The runs that a mesh with the same bytes may share, by `MeshEntry::Content`.
		std::unordered_map<uint64_t, SharedRun> Shared;
		MeshEntry Fallback;
		uint64_t ContentRevision = 0;
		bool Dirty = false;
	};
}
