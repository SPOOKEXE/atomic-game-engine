#include "diagnostics/GpuTransfers.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine::render {

	namespace {
		uint64_t MeshKey(const core::Name &name, core::Name owner) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}

		size_t PackedValueBytes(PackedMeshFormat format, size_t values) {
			switch (format) {
			case PackedMeshFormat::Float32:
				return values * 4;
			case PackedMeshFormat::Float16:
			case PackedMeshFormat::Signed16:
			case PackedMeshFormat::Unsigned16:
				return values * 2;
			case PackedMeshFormat::Float8E4M3FN:
			case PackedMeshFormat::Signed8:
			case PackedMeshFormat::Unsigned8:
				return values;
			case PackedMeshFormat::Signed4:
			case PackedMeshFormat::Unsigned4:
				return (values + 1) / 2;
			case PackedMeshFormat::Boolean:
				return (values + 7) / 8;
			}
			return 0;
		}

		constexpr uint32_t CLUSTER_TRIANGLES = 64;

		float TriangleArea(const assets::MeshData &mesh, uint32_t first) {
			const auto &a = mesh.Vertices[mesh.Indices[first]].Position;
			const auto &b = mesh.Vertices[mesh.Indices[first + 1]].Position;
			const auto &c = mesh.Vertices[mesh.Indices[first + 2]].Position;
			const float abx = b[0] - a[0], aby = b[1] - a[1], abz = b[2] - a[2];
			const float acx = c[0] - a[0], acy = c[1] - a[1], acz = c[2] - a[2];
			const float x = aby * acz - abz * acy;
			const float y = abz * acx - abx * acz;
			const float z = abx * acy - aby * acx;
			return 0.5f * std::sqrt(x * x + y * y + z * z);
		}

		// The side of a texture that one unit of these triangles covers, by area.
		float UvDensityOf(const assets::MeshData &mesh, uint32_t first, uint32_t count) {
			double surface = 0, covered = 0;
			for (uint32_t index = first; index + 2 < first + count; index += 3) {
				const auto &a = mesh.Vertices[mesh.Indices[index]].TexCoord;
				const auto &b = mesh.Vertices[mesh.Indices[index + 1]].TexCoord;
				const auto &c = mesh.Vertices[mesh.Indices[index + 2]].TexCoord;
				const float twice = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
				if (!std::isfinite(twice)) continue;
				covered += 0.5 * std::abs(twice);
				surface += TriangleArea(mesh, index);
			}
			return surface > 0 ? static_cast<float>(std::sqrt(covered / surface)) : 0.0f;
		}

		// Cuts a mesh into pieces a view can leave out one by one. A mesh that bones or
		// morphs move has none: its pieces would keep the boxes they have at rest, and every
		// piece is a draw call of its own in every level and pass.
		void AddClusters(MeshEntry &entry, const assets::MeshData &mesh) {
			if (mesh.JointCount != 0 || !mesh.Morphs.empty()) return;
			const auto addRange = [&](uint32_t first, uint32_t count, uint32_t material) {
				for (uint32_t offset = 0; offset < count; offset += CLUSTER_TRIANGLES * 3u) {
					const uint32_t indices = std::min(count - offset, CLUSTER_TRIANGLES * 3u);
					const float *const firstPoint = mesh.Vertices[mesh.Indices[first + offset]].Position;
					core::Vector3 minimum{firstPoint[0], firstPoint[1], firstPoint[2]};
					core::Vector3 maximum = minimum;
					float area = 0.0f;
					for (uint32_t index = first + offset; index < first + offset + indices; ++index) {
						const float *const source = mesh.Vertices[mesh.Indices[index]].Position;
						const core::Vector3 point{source[0], source[1], source[2]};
						minimum.X = std::min(minimum.X, point.X);
						minimum.Y = std::min(minimum.Y, point.Y);
						minimum.Z = std::min(minimum.Z, point.Z);
						maximum.X = std::max(maximum.X, point.X);
						maximum.Y = std::max(maximum.Y, point.Y);
						maximum.Z = std::max(maximum.Z, point.Z);
					}
					for (uint32_t index = first + offset; index < first + offset + indices; index += 3) {
						area += TriangleArea(mesh, index);
					}
					entry.Clusters.push_back({
						{entry.Whole.FirstIndex + first + offset, indices, entry.Whole.VertexOffset},
						(minimum + maximum) * 0.5f,
						(maximum - minimum) * 0.5f,
						area,
						material,
					});
				}
			};
			if (mesh.Submeshes.empty()) {
				addRange(0, static_cast<uint32_t>(mesh.Indices.size()), std::numeric_limits<uint32_t>::max());
				return;
			}
			for (uint32_t material = 0; material < mesh.Submeshes.size(); material++) {
				const assets::Submesh &run = mesh.Submeshes[material];
				addRange(run.FirstIndex, run.IndexCount, material);
			}
		}
	}

	bool PackedMeshData::IsValid() const {
		if (VertexCount == 0 || Indices.empty() || Indices.size() % 3 != 0 || Vertices.empty() ||
			Vertices.size() % 4 != 0)
			return false;
		size_t previousEnd = 0;
		for (size_t index = 0; index < Streams.size(); ++index) {
			const PackedMeshStream &stream = Streams[index];
			const uint32_t components = index == 2 ? 2u : 3u;
			if (static_cast<uint32_t>(stream.Format) > static_cast<uint32_t>(PackedMeshFormat::Boolean) ||
				stream.Components != components || stream.ValueCount != VertexCount * components ||
				stream.ByteOffset % 4 != 0 ||
				stream.ByteCount != PackedValueBytes(stream.Format, stream.ValueCount) ||
				static_cast<size_t>(stream.ByteOffset) + stream.ByteCount > Vertices.size() ||
				!std::isfinite(stream.Minimum) || !std::isfinite(stream.Maximum) ||
				stream.Maximum < stream.Minimum)
				return false;
			if (stream.ByteOffset < previousEnd) return false;
			previousEnd = static_cast<size_t>(stream.ByteOffset) + stream.ByteCount;
		}
		for (const uint32_t index : Indices)
			if (index >= VertexCount) return false;
		for (const assets::Submesh &submesh : Submeshes)
			if (submesh.IndexCount % 3 != 0 ||
				static_cast<size_t>(submesh.FirstIndex) + submesh.IndexCount > Indices.size())
				return false;
		return std::isfinite(Minimum.X) && std::isfinite(Minimum.Y) && std::isfinite(Minimum.Z) &&
			   std::isfinite(Maximum.X) && std::isfinite(Maximum.Y) && std::isfinite(Maximum.Z);
	}

	MeshTable::~MeshTable() {
		Shutdown();
	}

	bool MeshTable::Initialise(SDL_GPUDevice *device) {
		Device = device;
		if (Device == nullptr) {
			return false;
		}

		// Register all built-ins before content arrives.
		for (uint8_t index = 0; index < assets::BUILTIN_MESH_COUNT; index++) {
			const auto builtin = static_cast<assets::BuiltinMesh>(index);
			if (!Add(core::Name(assets::BuiltinName(builtin)), assets::MakeBuiltin(builtin))) {
				ENGINE_ERROR("mesh table: built-in {} was refused", assets::BuiltinName(builtin));
				return false;
			}
		}

		if (!Flush()) {
			return false;
		}

		// Resolve the fallback once; the draw loop never hashes unknown names.
		const auto found =
			Entries.find(MeshKey(core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube)), {}));
		if (found == Entries.end()) {
			return false;
		}
		Fallback = found->second;
		return true;
	}

	void MeshTable::Shutdown() {
		if (Device != nullptr) {
			if (VertexBuffer != nullptr) {
				gpu::ReleaseBuffer(Device, VertexBuffer);
			}
			if (IndexBuffer != nullptr) {
				gpu::ReleaseBuffer(Device, IndexBuffer);
			}
			if (PackedVertexBuffer != nullptr) gpu::ReleaseBuffer(Device, PackedVertexBuffer);
			if (AttributeBuffer != nullptr) gpu::ReleaseBuffer(Device, AttributeBuffer);
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(Device, Staging);
		}
		Staging = nullptr;
		StagingCapacity = 0;
		AttributeBuffer = nullptr;
		AttributeCapacity = 0;
		AttributeRowCapacity = 0;
		AttributeUploadBytes = 0;
		AttributeRowsDirty = true;

		VertexBuffer = nullptr;
		IndexBuffer = nullptr;
		PackedVertexBuffer = nullptr;
		VertexCapacity = 0;
		IndexCapacity = 0;
		PackedCapacity = 0;
		PackedUploadBytes = 0;
		Uploads = 0;
		Generation = 0;
		FreeVertices.clear();
		FreeIndices.clear();
		FreePackedBytes.clear();
		FreeAttributes.clear();
		DirtyVertices.clear();
		DirtyIndices.clear();
		DirtyPackedBytes.clear();
		DirtyAttributes.clear();
		HostVertices.clear();
		HostIndices.clear();
		HostPackedVertices.clear();
		HostAttributeValues.clear();
		Entries.clear();
		Fallback = MeshEntry{};
		Device = nullptr;
		Dirty = false;
	}

	size_t MeshTable::Claim(std::vector<FreeBlock> &blocks, size_t count, size_t generation) {
		if (count == 0) {
			return NOWHERE;
		}

		for (size_t at = 0; at < blocks.size(); at++) {
			FreeBlock &block = blocks[at];
			if (block.Count < count) {
				continue;
			}

			// **Old enough, not merely big enough.** A run freed this frame may
			// still be under a draw the device has not finished; see
			// `DEFERRED_FRAMES`. Skipped rather than refused, because a younger
			// block sitting at the front must not hide an older one behind it.
			if (generation < block.FreedAt + DEFERRED_FRAMES) {
				continue;
			}

			const size_t offset = block.Offset;
			if (block.Count == count) {
				blocks.erase(blocks.begin() + static_cast<ptrdiff_t>(at));
			} else {
				// The remainder keeps the block's age: it has been free at
				// least as long as the part just taken from it.
				block.Offset += count;
				block.Count -= count;
			}
			return offset;
		}

		// **Gaps left on different frames join here, once both are old enough**, which
		// `Release` cannot do without making the older one wait again. Only where nothing
		// fits, because the table would grow otherwise.
		size_t kept = 0;
		for (size_t at = 1; at < blocks.size(); at++) {
			FreeBlock &before = blocks[kept];
			const FreeBlock &block = blocks[at];
			if (before.Offset + before.Count == block.Offset &&
				generation >= std::max(before.FreedAt, block.FreedAt) + DEFERRED_FRAMES) {
				before.Count += block.Count;
				before.FreedAt = std::max(before.FreedAt, block.FreedAt);
			} else {
				blocks[++kept] = block;
			}
		}
		if (blocks.empty() || kept + 1 == blocks.size()) return NOWHERE;
		blocks.resize(kept + 1);
		return Claim(blocks, count, generation);
	}

	void MeshTable::Release(std::vector<FreeBlock> &blocks, size_t offset, size_t count, size_t generation) {
		if (count == 0) {
			return;
		}

		const auto after =
			std::lower_bound(blocks.begin(), blocks.end(), offset, [](const FreeBlock &block, size_t at) {
				return block.Offset < at;
			});
		const auto inserted = blocks.insert(after, FreeBlock{offset, count, generation});
		const size_t at = static_cast<size_t>(inserted - blocks.begin());

		// **Merged with the block after it first, then the one before**, so a
		// run that closes a gap between two free blocks becomes one block rather
		// than three. Doing the far side first keeps the index of the near one
		// valid.
		//
		// **Only blocks freed on the same frame merge, and that restriction is
		// load-bearing.** A merged block can only be handed out when every part
		// of it is old enough, so merging two different ages means taking the
		// newer - and a mesh rewritten every frame frees a run beside its own
		// last one every frame, which would keep resetting the age of one
		// ever-growing block and reclaim nothing at all. That is the exact bug
		// this whole change exists to remove, reintroduced by the tidying meant
		// to help it.
		//
		// Neighbours of different ages stay separate blocks and each becomes
		// reusable on its own. `Claim` joins them once both are old enough. Runs freed
		// together - a chunk replacing several meshes at once - still merge,
		// which is the case that fragments.
		if (at + 1 < blocks.size() && blocks[at].Offset + blocks[at].Count == blocks[at + 1].Offset &&
			blocks[at].FreedAt == blocks[at + 1].FreedAt) {
			blocks[at].Count += blocks[at + 1].Count;
			blocks.erase(blocks.begin() + static_cast<ptrdiff_t>(at) + 1);
		}
		if (at > 0 && blocks[at - 1].Offset + blocks[at - 1].Count == blocks[at].Offset &&
			blocks[at - 1].FreedAt == blocks[at].FreedAt) {
			blocks[at - 1].Count += blocks[at].Count;
			blocks.erase(blocks.begin() + static_cast<ptrdiff_t>(at));
		}
	}

	void MeshTable::MarkDirty(std::vector<Span> &spans, size_t offset, size_t count) {
		if (count == 0) {
			return;
		}

		const auto after =
			std::lower_bound(spans.begin(), spans.end(), offset, [](const Span &span, size_t at) {
				return span.Offset < at;
			});
		const auto inserted = spans.insert(after, Span{offset, count});
		size_t at = static_cast<size_t>(inserted - spans.begin());

		// Touching or overlapping spans become one, so an append that lands
		// against the previous one is a single copy rather than two.
		if (at > 0 && spans[at - 1].Offset + spans[at - 1].Count >= spans[at].Offset) {
			at--;
		}
		while (at + 1 < spans.size() && spans[at].Offset + spans[at].Count >= spans[at + 1].Offset) {
			const size_t end =
				std::max(spans[at].Offset + spans[at].Count, spans[at + 1].Offset + spans[at + 1].Count);
			spans[at].Count = end - spans[at].Offset;
			spans.erase(spans.begin() + static_cast<ptrdiff_t>(at) + 1);
		}
	}

	size_t MeshTable::Total(const std::vector<Span> &spans) {
		size_t total = 0;
		for (const Span &span : spans) {
			total += span.Count;
		}
		return total;
	}

	size_t MeshTable::FreeVertexCount() const {
		size_t total = 0;
		for (const FreeBlock &block : FreeVertices) {
			total += block.Count;
		}
		return total;
	}

	size_t MeshTable::FreeIndexCount() const {
		size_t total = 0;
		for (const FreeBlock &block : FreeIndices) {
			total += block.Count;
		}
		return total;
	}

	bool MeshTable::Add(const core::Name &name, const assets::MeshData &mesh, core::Name owner) {
		if (!name.IsValid() || !mesh.IsValid()) {
			return false;
		}

		// **The outgoing entry's storage is given back before the new one asks
		// for storage**, so a mesh rewritten at the same size takes its own run
		// back rather than growing the table. It cannot take it back *this*
		// frame - `Claim` refuses a run younger than `DEFERRED_FRAMES` - which
		// is what keeps the range a frame in flight is drawing from intact.
		if (const auto outgoing = Entries.find(MeshKey(name, owner)); outgoing != Entries.end()) {
			ReleaseAttributes(outgoing->second);
			if (outgoing->second.Packed)
				Release(
					FreePackedBytes,
					outgoing->second.PackedByteOffset,
					outgoing->second.PackedByteCount,
					Generation
				);
			else
				Release(
					FreeVertices,
					static_cast<size_t>(outgoing->second.Whole.VertexOffset),
					outgoing->second.VertexCount,
					Generation
				);
			Release(
				FreeIndices, outgoing->second.Whole.FirstIndex, outgoing->second.Whole.IndexCount, Generation
			);
		}

		// Reused where a run will have it, appended where none will. Both are
		// claimed before anything is written, so a table that cannot hold the
		// mesh is refused without having half-taken it.
		const bool carrying =
			std::any_of(mesh.Attributes.begin(), mesh.Attributes.end(), [](const auto &channel) {
				return !channel.empty();
			});
		const size_t records = carrying ? mesh.Vertices.size() : 0;
		size_t vertexAt = Claim(FreeVertices, mesh.Vertices.size(), Generation);
		size_t indexAt = Claim(FreeIndices, mesh.Indices.size(), Generation);
		size_t attributeAt = Claim(FreeAttributes, records, Generation);

		const bool growVertices = vertexAt == NOWHERE;
		const bool growIndices = indexAt == NOWHERE;
		const bool growAttributes = carrying && attributeAt == NOWHERE;

		if ((growVertices && HostVertices.size() + mesh.Vertices.size() > MAXIMUM_VERTICES) ||
			(growIndices && HostIndices.size() + mesh.Indices.size() > MAXIMUM_INDICES) ||
			(growAttributes && HostAttributeValues.size() / 16 + records > MAXIMUM_VERTICES)) {
			// **Whatever was claimed goes straight back**, or a refusal leaks
			// the run it had already taken.
			if (!growVertices) {
				Release(FreeVertices, vertexAt, mesh.Vertices.size(), Generation);
			}
			if (!growIndices) {
				Release(FreeIndices, indexAt, mesh.Indices.size(), Generation);
			}
			if (carrying && !growAttributes) Release(FreeAttributes, attributeAt, records, Generation);
			ENGINE_WARN(
				"mesh table: full, refusing {} of {} vertices and {} indices beside {} and {}",
				name.Text(),
				mesh.Vertices.size(),
				mesh.Indices.size(),
				HostVertices.size(),
				HostIndices.size()
			);
			return false;
		}

		if (growVertices) {
			vertexAt = HostVertices.size();
			HostVertices.resize(vertexAt + mesh.Vertices.size());
		}
		if (growIndices) {
			indexAt = HostIndices.size();
			HostIndices.resize(indexAt + mesh.Indices.size());
		}
		if (growAttributes) {
			attributeAt = HostAttributeValues.size() / 16;
			HostAttributeValues.resize((attributeAt + records) * 16);
		}

		MeshEntry entry;
		entry.Revision = ++ContentRevision;

		// **The mesh's own box, which is what turns `Size` into a size.**
		// `Mesh::Read` derives these from the vertices - nothing on disk states
		// them - so they are the true bounds and a file that lied about its own
		// could not make a part cull wrong. See `MeshEntry::Extent`.
		entry.Centre = (mesh.Minimum + mesh.Maximum) * 0.5f;
		entry.Extent = (mesh.Maximum - mesh.Minimum) * 0.5f;

		entry.Whole.FirstIndex = static_cast<uint32_t>(indexAt);
		entry.Whole.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
		entry.Whole.VertexOffset = static_cast<int32_t>(vertexAt);
		entry.VertexCount = static_cast<uint32_t>(mesh.Vertices.size());
		entry.JointCount = mesh.JointCount;
		if (!mesh.Morphs.empty())
			entry.Morphs = std::make_shared<const std::vector<assets::MorphTarget>>(mesh.Morphs);
		if (carrying) {
			// A reused run holds an old mesh's values, so absent channels are
			// cleared rather than assumed zero.
			const auto values = HostAttributeValues.begin() + static_cast<ptrdiff_t>(attributeAt * 16);
			std::fill(values, values + static_cast<ptrdiff_t>(records * 16), 0.0f);
			for (size_t channel = 0; channel < mesh.Attributes.size(); channel++) {
				if (mesh.Attributes[channel].empty()) continue;
				entry.AttributeMask |= static_cast<uint8_t>(1u << channel);
				for (size_t vertex = 0; vertex < records; vertex++)
					std::copy(
						mesh.Attributes[channel][vertex].begin(),
						mesh.Attributes[channel][vertex].end(),
						values + static_cast<ptrdiff_t>(vertex * 16 + channel * 4)
					);
			}
			entry.AttributeFirst = static_cast<uint32_t>(attributeAt);
			MarkDirty(DirtyAttributes, attributeAt, records);
			AttributeRowsDirty = true;
		}

		for (const assets::Submesh &submesh : mesh.Submeshes) {
			MeshRange run;
			run.FirstIndex = entry.Whole.FirstIndex + submesh.FirstIndex;
			run.IndexCount = submesh.IndexCount;
			run.VertexOffset = entry.Whole.VertexOffset;
			entry.Runs.push_back(run);
			entry.RunUvDensity.push_back(UvDensityOf(mesh, submesh.FirstIndex, submesh.IndexCount));

			// Intern asset names at the renderer boundary.
			entry.Textures.push_back(submesh.Texture.empty() ? core::Name() : core::Name(submesh.Texture));
			entry.Colours.push_back({
				submesh.BaseColour[0],
				submesh.BaseColour[1],
				submesh.BaseColour[2],
				submesh.BaseColour[3],
			});
		}
		entry.UvDensity = UvDensityOf(mesh, 0, static_cast<uint32_t>(mesh.Indices.size()));
		AddClusters(entry, mesh);

		std::copy(
			mesh.Vertices.begin(),
			mesh.Vertices.end(),
			HostVertices.begin() + static_cast<ptrdiff_t>(vertexAt)
		);
		std::copy(
			mesh.Indices.begin(), mesh.Indices.end(), HostIndices.begin() + static_cast<ptrdiff_t>(indexAt)
		);

		MarkDirty(DirtyVertices, vertexAt, mesh.Vertices.size());
		MarkDirty(DirtyIndices, indexAt, mesh.Indices.size());

		Entries[MeshKey(name, owner)] = std::move(entry);
		Dirty = true;
		return true;
	}

	bool MeshTable::AddPacked(const core::Name &name, const PackedMeshData &mesh, core::Name owner) {
		if (!name.IsValid() || !mesh.IsValid()) return false;

		if (const auto outgoing = Entries.find(MeshKey(name, owner)); outgoing != Entries.end()) {
			ReleaseAttributes(outgoing->second);
			if (outgoing->second.Packed)
				Release(
					FreePackedBytes,
					outgoing->second.PackedByteOffset,
					outgoing->second.PackedByteCount,
					Generation
				);
			else
				Release(
					FreeVertices,
					static_cast<size_t>(outgoing->second.Whole.VertexOffset),
					outgoing->second.VertexCount,
					Generation
				);
			Release(
				FreeIndices, outgoing->second.Whole.FirstIndex, outgoing->second.Whole.IndexCount, Generation
			);
		}

		size_t packedAt = Claim(FreePackedBytes, mesh.Vertices.size(), Generation);
		size_t indexAt = Claim(FreeIndices, mesh.Indices.size(), Generation);
		const bool growPacked = packedAt == NOWHERE;
		const bool growIndices = indexAt == NOWHERE;
		constexpr size_t maximumPackedBytes = MAXIMUM_VERTICES * sizeof(assets::MeshVertex);
		if ((growPacked && HostPackedVertices.size() + mesh.Vertices.size() > maximumPackedBytes) ||
			(growIndices && HostIndices.size() + mesh.Indices.size() > MAXIMUM_INDICES)) {
			if (!growPacked) Release(FreePackedBytes, packedAt, mesh.Vertices.size(), Generation);
			if (!growIndices) Release(FreeIndices, indexAt, mesh.Indices.size(), Generation);
			return false;
		}
		if (growPacked) {
			packedAt = HostPackedVertices.size();
			HostPackedVertices.resize(packedAt + mesh.Vertices.size());
		}
		if (growIndices) {
			indexAt = HostIndices.size();
			HostIndices.resize(indexAt + mesh.Indices.size());
		}

		MeshEntry entry;
		entry.Revision = ++ContentRevision;
		entry.Centre = (mesh.Minimum + mesh.Maximum) * 0.5f;
		entry.Extent = (mesh.Maximum - mesh.Minimum) * 0.5f;
		entry.Whole.FirstIndex = static_cast<uint32_t>(indexAt);
		entry.Whole.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
		entry.Whole.VertexOffset = 0;
		entry.VertexCount = mesh.VertexCount;
		entry.Packed = true;
		entry.PackedByteOffset = static_cast<uint32_t>(packedAt);
		entry.PackedByteCount = static_cast<uint32_t>(mesh.Vertices.size());
		entry.PackedStreams = mesh.Streams;
		for (PackedMeshStream &stream : entry.PackedStreams)
			stream.ByteOffset += entry.PackedByteOffset;

		for (const assets::Submesh &submesh : mesh.Submeshes) {
			entry.Runs.push_back({
				entry.Whole.FirstIndex + submesh.FirstIndex,
				submesh.IndexCount,
				0,
			});
			entry.RunUvDensity.push_back(0.0f);
			entry.Textures.push_back(submesh.Texture.empty() ? core::Name() : core::Name(submesh.Texture));
			entry.Colours.push_back({
				submesh.BaseColour[0],
				submesh.BaseColour[1],
				submesh.BaseColour[2],
				submesh.BaseColour[3],
			});
		}
		std::copy(mesh.Vertices.begin(), mesh.Vertices.end(), HostPackedVertices.begin() + packedAt);
		std::copy(mesh.Indices.begin(), mesh.Indices.end(), HostIndices.begin() + indexAt);
		MarkDirty(DirtyPackedBytes, packedAt, mesh.Vertices.size());
		MarkDirty(DirtyIndices, indexAt, mesh.Indices.size());
		Entries[MeshKey(name, owner)] = std::move(entry);
		Dirty = true;
		return true;
	}

	bool MeshTable::Patch(const core::Name &name, const MeshVertexPatch &patch, core::Name owner) {
		const auto found = Entries.find(MeshKey(name, owner));
		if (found == Entries.end()) return false;
		MeshEntry &entry = found->second;
		if (entry.Packed || entry.Whole.VertexOffset < 0 || patch.First > entry.VertexCount ||
			patch.Count > entry.VertexCount - patch.First)
			return false;
		const auto fits = [&](std::span<const float> values, size_t width) {
			return values.empty() || values.size() == size_t(patch.Count) * width;
		};
		if (!fits(patch.Positions, 3) || !fits(patch.Normals, 3) || !fits(patch.TexCoords, 2)) return false;
		for (size_t channel = 0; channel < patch.Attributes.size(); channel++) {
			if (!fits(patch.Attributes[channel], 4)) return false;
			if (!patch.Attributes[channel].empty() && (entry.AttributeMask & (1u << channel)) == 0)
				return false;
		}
		if (patch.Count == 0) return true;

		const size_t base = static_cast<size_t>(entry.Whole.VertexOffset);
		// A stream at a time over raw pointers: a drawn cloth's mesh is
		// patched whole every frame.
		assets::MeshVertex *patched = HostVertices.data() + base + patch.First;
		if (const float *from = patch.Positions.data(); !patch.Positions.empty())
			for (size_t record = 0; record < patch.Count; record++)
				for (int axis = 0; axis < 3; axis++)
					patched[record].Position[axis] = from[record * 3 + axis];
		if (const float *from = patch.Normals.data(); !patch.Normals.empty())
			for (size_t record = 0; record < patch.Count; record++)
				for (int axis = 0; axis < 3; axis++)
					patched[record].Normal[axis] = from[record * 3 + axis];
		if (const float *from = patch.TexCoords.data(); !patch.TexCoords.empty())
			for (size_t record = 0; record < patch.Count; record++)
				for (int axis = 0; axis < 2; axis++)
					patched[record].TexCoord[axis] = from[record * 2 + axis];
		const size_t firstRecord = size_t(entry.AttributeFirst) + patch.First;
		for (size_t channel = 0; channel < patch.Attributes.size(); channel++) {
			if (patch.Attributes[channel].empty()) continue;
			for (size_t record = 0; record < patch.Count; record++)
				std::copy_n(
					patch.Attributes[channel].data() + record * 4,
					4,
					HostAttributeValues.begin() +
						static_cast<ptrdiff_t>((firstRecord + record) * 16 + channel * 4)
				);
			MarkDirty(DirtyAttributes, firstRecord, patch.Count);
		}

		if (!patch.TexCoords.empty()) {
			entry.UvDensity = 0.0f;
			std::fill(entry.RunUvDensity.begin(), entry.RunUvDensity.end(), 0.0f);
		}

		if (!patch.Positions.empty()) {
			// The whole entry's box, since a moved vertex can shrink it as well
			// as grow it, unless the patch brings its fit. Clusters are rebuilt
			// over their own unchanged indices, each in one pass that grows the
			// box and sums the area triangle by triangle.
			//
			// Plain floats and pointers, with the comparisons `std::min` and
			// `std::max` make: a mesh drawing every particle of a cloth bench
			// is patched whole each frame, and on `dev` the calls per index
			// were about 30 ms of a frame (cloth-remake.md S21).
			const assets::MeshVertex *vertices = HostVertices.data() + base;
			const uint32_t *indices = HostIndices.data();
			const auto grow = [](float (&low)[3], float (&high)[3], const float *at) {
				for (int axis = 0; axis < 3; axis++) {
					low[axis] = at[axis] < low[axis] ? at[axis] : low[axis];
					high[axis] = high[axis] < at[axis] ? at[axis] : high[axis];
				}
			};
			core::Vector3 minimum;
			core::Vector3 maximum;
			if (patch.Fit) {
				minimum = patch.Fit->first;
				maximum = patch.Fit->second;
			} else {
				const float *start = vertices[0].Position;
				float low[3] = {start[0], start[1], start[2]};
				float high[3] = {start[0], start[1], start[2]};
				for (uint32_t vertex = 0; vertex < entry.VertexCount; vertex++)
					grow(low, high, vertices[vertex].Position);
				minimum = {low[0], low[1], low[2]};
				maximum = {high[0], high[1], high[2]};
			}
			entry.Centre = (minimum + maximum) * 0.5f;
			entry.Extent = (maximum - minimum) * 0.5f;
			for (MeshCluster &cluster : entry.Clusters) {
				const uint32_t first = cluster.Range.FirstIndex;
				const uint32_t end = first + cluster.Range.IndexCount;
				const float *start = vertices[indices[first]].Position;
				float low[3] = {start[0], start[1], start[2]};
				float high[3] = {start[0], start[1], start[2]};
				float area = 0.0f;
				uint32_t index = first;
				for (; index + 2 < end; index += 3) {
					const float *a = vertices[indices[index]].Position;
					const float *b = vertices[indices[index + 1]].Position;
					const float *c = vertices[indices[index + 2]].Position;
					grow(low, high, a);
					grow(low, high, b);
					grow(low, high, c);
					const float abX = b[0] - a[0], abY = b[1] - a[1], abZ = b[2] - a[2];
					const float acX = c[0] - a[0], acY = c[1] - a[1], acZ = c[2] - a[2];
					const float x = abY * acZ - abZ * acY;
					const float y = abZ * acX - abX * acZ;
					const float z = abX * acY - abY * acX;
					area += 0.5f * std::sqrt(x * x + y * y + z * z);
				}
				// Indices past the last whole triangle still bound the cluster.
				for (; index < end; index++)
					grow(low, high, vertices[indices[index]].Position);
				const core::Vector3 lowest{low[0], low[1], low[2]};
				const core::Vector3 highest{high[0], high[1], high[2]};
				cluster.Centre = (lowest + highest) * 0.5f;
				cluster.Extent = (highest - lowest) * 0.5f;
				cluster.SurfaceArea = area;
			}
		}

		if (!patch.Positions.empty() || !patch.Normals.empty() || !patch.TexCoords.empty())
			MarkDirty(DirtyVertices, base + patch.First, patch.Count);
		entry.Revision = ++ContentRevision;
		Dirty = true;
		return true;
	}

	bool MeshTable::Flush() {
		// **Counted before the early return, because a quiet frame is still a
		// frame.** This is what `Claim` measures a freed run's age in, and a
		// counter that only moved when something was sent would leave a table
		// nobody is writing to unable to ever reuse anything.
		Generation++;
		if (!Dirty) return true;
		if (Device == nullptr) return false;
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		if (command == nullptr) {
			ENGINE_ERROR("mesh table: acquire command buffer: {}", SDL_GetError());
			return false;
		}
		if (!Upload(command)) {
			SDL_CancelGPUCommandBuffer(command);
			return false;
		}
		SDL_SubmitGPUCommandBuffer(command);
		return true;
	}

	bool MeshTable::Record(SDL_GPUCommandBuffer *command) {
		Generation++;
		if (!Dirty) return true;
		return Upload(command);
	}

	namespace {
		// Puts a larger buffer in the place of `buffer`, with what that one holds. Without
		// one to copy from, every element there is has to be sent.
		//
		// @param dirty What is still to be sent, in elements.
		// @return `false` with no buffer at all.
		template <class Span>
		bool Enlarge(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			SDL_GPUBuffer *&buffer,
			size_t held,
			size_t bytes,
			SDL_GPUBufferUsageFlags usage,
			std::vector<Span> &dirty,
			size_t elements
		) {
			SDL_GPUBuffer *const old = buffer;
			if (old != nullptr && held == bytes) return true;
			SDL_GPUBufferCreateInfo info{};
			info.usage = usage;
			info.size = static_cast<uint32_t>(bytes);
			buffer = gpu::CreateBuffer(device, &info);
			SDL_GPUCopyPass *const copy =
				held > 0 && old != nullptr && buffer != nullptr ? SDL_BeginGPUCopyPass(command) : nullptr;
			if (copy != nullptr) {
				const SDL_GPUBufferLocation from{old, 0}, to{buffer, 0};
				SDL_CopyGPUBufferToBuffer(copy, &from, &to, static_cast<uint32_t>(held), false);
				SDL_EndGPUCopyPass(copy);
			} else
				dirty.assign(1, Span{0, elements});
			// It stays alive for as long as a frame in flight reads it.
			if (old != nullptr) gpu::ReleaseBuffer(device, old);
			return buffer != nullptr;
		}
	}

	bool MeshTable::Upload(SDL_GPUCommandBuffer *command) {
		if (Device == nullptr || command == nullptr || HostVertices.empty() || HostIndices.empty()) {
			return false;
		}

		// Grow geometrically to avoid recreating buffers for every arrival. What the old
		// buffers hold is copied on the device, so only the runs `Add` wrote since the last
		// upload are sent. Sending the whole table again took a frame of 180 ms at 360 MB.
		bool packedGrew = false;
		const bool grew = VertexBuffer == nullptr || HostVertices.size() > VertexCapacity ||
						  HostIndices.size() > IndexCapacity;
		// The commands may never run after a failure, so nothing is known to be on the device.
		const auto failed = [&] {
			if (grew) {
				DirtyVertices.assign(1, Span{0, HostVertices.size()});
				DirtyIndices.assign(1, Span{0, HostIndices.size()});
			}
			if (packedGrew) DirtyPackedBytes.assign(1, Span{0, HostPackedVertices.size()});
			return false;
		};
		if (grew) {
			const auto doubled = [](size_t capacity, size_t needed) {
				if (capacity == 0) return needed;
				while (capacity < needed)
					capacity *= 2;
				return capacity;
			};
			const size_t vertices = doubled(VertexCapacity, HostVertices.size());
			const size_t indices = doubled(IndexCapacity, HostIndices.size());
			constexpr size_t VERTEX = sizeof(assets::MeshVertex), INDEX = sizeof(uint32_t);
			// Tessellation reads the canonical resident stream on the device. The
			// CPU copy remains upload-only and never receives generated geometry.
			const bool made = Enlarge(
								  Device,
								  command,
								  VertexBuffer,
								  VertexCapacity * VERTEX,
								  vertices * VERTEX,
								  SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
								  DirtyVertices,
								  HostVertices.size()
							  ) &&
							  Enlarge(
								  Device,
								  command,
								  IndexBuffer,
								  IndexCapacity * INDEX,
								  indices * INDEX,
								  SDL_GPU_BUFFERUSAGE_INDEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
								  DirtyIndices,
								  HostIndices.size()
							  );
			if (!made) {
				ENGINE_ERROR("mesh table: buffers: {}", SDL_GetError());
				VertexCapacity = 0;
				IndexCapacity = 0;
				return failed();
			}
			VertexCapacity = vertices;
			IndexCapacity = indices;
			core::Metrics::SetGauge(
				"render.mesh.resident_bytes", static_cast<double>(vertices * VERTEX + indices * INDEX)
			);
		}
		if (!HostPackedVertices.empty() &&
			(PackedVertexBuffer == nullptr || HostPackedVertices.size() > PackedCapacity)) {
			size_t bytes = PackedCapacity == 0 ? HostPackedVertices.size() : PackedCapacity;
			while (bytes < HostPackedVertices.size())
				bytes *= 2;
			packedGrew = true;
			if (!Enlarge(
					Device,
					command,
					PackedVertexBuffer,
					PackedCapacity,
					bytes,
					SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
					DirtyPackedBytes,
					HostPackedVertices.size()
				)) {
				PackedCapacity = 0;
				return failed();
			}
			PackedCapacity = bytes;
			core::Metrics::SetGauge("render.mesh.packed_resident_bytes", static_cast<double>(bytes));
		}

		// **A list of runs rather than a high-water mark.** A mark describes a delta
		// only while every write is an append; a replacement that reuses a freed run
		// writes into the middle, and one line cannot say so. The runs are coalesced as
		// they are recorded, so the ordinary case - a burst of arrivals landing end to
		// end - is still exactly one region.
		const size_t vertexCount = Total(DirtyVertices);
		const size_t indexCount = Total(DirtyIndices);
		const size_t packedBytes = Total(DirtyPackedBytes);
		if (vertexCount == 0 && indexCount == 0 && packedBytes == 0) {
			if (AttributesPending()) {
				SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
				if (copy == nullptr) return failed();
				const bool uploaded = UploadAttributes(copy);
				SDL_EndGPUCopyPass(copy);
				if (!uploaded) return failed();
			}
			Dirty = false;
			return true;
		}

		const size_t vertexBytes = vertexCount * sizeof(assets::MeshVertex);
		const size_t indexBytes = indexCount * sizeof(uint32_t);

		const size_t uploadBytes = vertexBytes + indexBytes + packedBytes;
		if (Staging == nullptr || uploadBytes > StagingCapacity) {
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(Device, Staging);
			size_t capacity = StagingCapacity == 0 ? uploadBytes : StagingCapacity;
			while (capacity < uploadBytes)
				capacity *= 2;
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = static_cast<uint32_t>(capacity);
			Staging = gpu::CreateTransferBuffer(Device, &transferInfo);
			StagingCapacity = Staging == nullptr ? 0 : capacity;
		}
		SDL_GPUTransferBuffer *transfer = Staging;
		if (transfer == nullptr) {
			ENGINE_ERROR("mesh table: transfer buffer: {}", SDL_GetError());
			return failed();
		}

		// The spans laid end to end, vertices then indices, so one transfer
		// buffer carries a frame's worth of scattered edits. Cycled, so a
		// staging buffer an earlier frame's copy still reads is not written.
		auto *mapped = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(Device, transfer, true));
		size_t written = 0;
		for (const Span &span : DirtyVertices) {
			const size_t bytes = span.Count * sizeof(assets::MeshVertex);
			std::memcpy(mapped + written, HostVertices.data() + span.Offset, bytes);
			written += bytes;
		}
		for (const Span &span : DirtyIndices) {
			const size_t bytes = span.Count * sizeof(uint32_t);
			std::memcpy(mapped + written, HostIndices.data() + span.Offset, bytes);
			written += bytes;
		}
		for (const Span &span : DirtyPackedBytes) {
			std::memcpy(mapped + written, HostPackedVertices.data() + span.Offset, span.Count);
			written += span.Count;
		}
		SDL_UnmapGPUTransferBuffer(Device, transfer);

		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) {
			ENGINE_ERROR("mesh table: begin copy pass: {}", SDL_GetError());
			return failed();
		}

		// **Never cycled, which is the price of writing part of the buffer.**
		// Cycling hands back a fresh allocation whose contents are undefined, so
		// a partial write into a cycled buffer would discard every mesh it did
		// not name.
		//
		// **What makes that safe is `DEFERRED_FRAMES`, not the offsets.** It
		// used to be the offsets: every write was an append, so the copy landed
		// past anything a frame in flight could be reading. A reused run is not
		// past anything - it is storage that was in use three frames ago - and
		// the deferral is the whole of the argument that nothing is still
		// reading it. Batching the flush to once per frame is what keeps this to
		// one barrier.
		size_t read = 0;
		for (const Span &span : DirtyVertices) {
			const size_t bytes = span.Count * sizeof(assets::MeshVertex);
			SDL_GPUTransferBufferLocation source{transfer, static_cast<uint32_t>(read)};
			SDL_GPUBufferRegion destination{
				VertexBuffer,
				static_cast<uint32_t>(span.Offset * sizeof(assets::MeshVertex)),
				static_cast<uint32_t>(bytes)
			};
			gpu::UploadBuffer(copy, &source, &destination, false, "mesh vertices");
			read += bytes;
		}

		for (const Span &span : DirtyIndices) {
			const size_t bytes = span.Count * sizeof(uint32_t);
			SDL_GPUTransferBufferLocation source{transfer, static_cast<uint32_t>(read)};
			SDL_GPUBufferRegion destination{
				IndexBuffer,
				static_cast<uint32_t>(span.Offset * sizeof(uint32_t)),
				static_cast<uint32_t>(bytes)
			};
			gpu::UploadBuffer(copy, &source, &destination, false, "mesh indices");
			read += bytes;
		}

		for (const Span &span : DirtyPackedBytes) {
			SDL_GPUTransferBufferLocation source{transfer, static_cast<uint32_t>(read)};
			SDL_GPUBufferRegion destination{
				PackedVertexBuffer, static_cast<uint32_t>(span.Offset), static_cast<uint32_t>(span.Count)
			};
			gpu::UploadBuffer(copy, &source, &destination, false, "mesh packed vertices");
			read += span.Count;
		}

		const bool attributesUploaded = !AttributesPending() || UploadAttributes(copy);
		SDL_EndGPUCopyPass(copy);
		if (!attributesUploaded) return failed();

		DirtyVertices.clear();
		DirtyIndices.clear();
		DirtyPackedBytes.clear();
		PackedUploadBytes += packedBytes;
		render::Count(RenderCounter::MeshPackedUploadBytes, packedBytes);
		Uploads++;
		Dirty = false;
		return true;
	}

	const MeshEntry &MeshTable::Resolve(const core::Name &name, core::Name owner) const {
		if (name.IsValid()) {
			const auto found = Entries.find(MeshKey(name, owner));
			if (found != Entries.end()) {
				return found->second;
			}
		}
		return Fallback;
	}

	bool MeshTable::Has(const core::Name &name, core::Name owner) const {
		return name.IsValid() && Entries.find(MeshKey(name, owner)) != Entries.end();
	}

	uint64_t MeshTable::RevisionOf(const core::Name &name, core::Name owner) const {
		const auto found = Entries.find(MeshKey(name, owner));
		return found == Entries.end() ? 0 : found->second.Revision;
	}

	MeshCopyStatus MeshTable::Copy(
		const core::Name &name, assets::MeshData &out, size_t vertexLimit, size_t indexLimit, core::Name owner
	) const {
		if (!name.IsValid()) return MeshCopyStatus::Missing;
		const auto found = Entries.find(MeshKey(name, owner));
		if (found == Entries.end()) return MeshCopyStatus::Missing;
		const MeshEntry &entry = found->second;
		if (entry.Packed) return MeshCopyStatus::Packed;
		if (entry.VertexCount > vertexLimit || entry.Whole.IndexCount > indexLimit)
			return MeshCopyStatus::OverLimit;
		if (entry.Whole.VertexOffset < 0 ||
			static_cast<size_t>(entry.Whole.VertexOffset) + entry.VertexCount > HostVertices.size() ||
			static_cast<size_t>(entry.Whole.FirstIndex) + entry.Whole.IndexCount > HostIndices.size() ||
			entry.Runs.size() != entry.Textures.size() || entry.Runs.size() != entry.Colours.size())
			return MeshCopyStatus::Invalid;
		assets::MeshData copied;
		const size_t vertexAt = static_cast<size_t>(entry.Whole.VertexOffset);
		const size_t indexAt = entry.Whole.FirstIndex;
		copied.Vertices.assign(
			HostVertices.begin() + static_cast<ptrdiff_t>(vertexAt),
			HostVertices.begin() + static_cast<ptrdiff_t>(vertexAt + entry.VertexCount)
		);
		copied.Indices.assign(
			HostIndices.begin() + static_cast<ptrdiff_t>(indexAt),
			HostIndices.begin() + static_cast<ptrdiff_t>(indexAt + entry.Whole.IndexCount)
		);
		copied.JointCount = entry.JointCount;
		if (entry.Morphs != nullptr) copied.Morphs = *entry.Morphs;
		for (size_t index = 0; index < entry.Runs.size(); ++index) {
			const MeshRange &run = entry.Runs[index];
			if (run.FirstIndex < indexAt || run.FirstIndex - indexAt > entry.Whole.IndexCount ||
				run.IndexCount > entry.Whole.IndexCount - (run.FirstIndex - indexAt))
				return MeshCopyStatus::Invalid;
			assets::Submesh submesh;
			submesh.FirstIndex = run.FirstIndex - entry.Whole.FirstIndex;
			submesh.IndexCount = run.IndexCount;
			submesh.Texture = std::string(entry.Textures[index].Text());
			std::copy(entry.Colours[index].begin(), entry.Colours[index].end(), submesh.BaseColour);
			copied.Submeshes.push_back(std::move(submesh));
		}
		copied.ComputeBounds();
		if (!copied.IsValid()) return MeshCopyStatus::Invalid;
		out = std::move(copied);
		return MeshCopyStatus::Copied;
	}
	void MeshTable::ReleaseAttributes(const MeshEntry &entry) {
		if (entry.AttributeMask == 0) return;
		Release(FreeAttributes, entry.AttributeFirst, entry.VertexCount, Generation);
		AttributeRowsDirty = true;
		Dirty = true;
	}

	std::vector<uint32_t> MeshTable::BuildAttributeHeader() const {
		std::vector<const MeshEntry *> carrying;
		for (const auto &[key, entry] : Entries)
			if (entry.AttributeMask != 0 && !entry.Packed) carrying.push_back(&entry);
		std::sort(carrying.begin(), carrying.end(), [](const MeshEntry *left, const MeshEntry *right) {
			return left->Whole.VertexOffset < right->Whole.VertexOffset;
		});
		const size_t rows = std::max(AttributeRowCapacity, carrying.size());
		std::vector<uint32_t> words;
		words.reserve(2 + carrying.size() * 4);
		words.push_back(static_cast<uint32_t>(carrying.size()));
		words.push_back(static_cast<uint32_t>(2 + rows * 4));
		for (const MeshEntry *entry : carrying) {
			words.push_back(static_cast<uint32_t>(entry->Whole.VertexOffset));
			words.push_back(entry->VertexCount);
			words.push_back(entry->AttributeFirst);
			words.push_back(entry->AttributeMask);
		}
		return words;
	}

	std::vector<uint32_t> MeshTable::BuildAttributeWords() const {
		std::vector<uint32_t> words = BuildAttributeHeader();
		const size_t valuesAt = words[1];
		words.resize(valuesAt + HostAttributeValues.size());
		static_assert(sizeof(float) == sizeof(uint32_t));
		std::memcpy(words.data() + valuesAt, HostAttributeValues.data(), HostAttributeValues.size() * 4);
		return words;
	}

	bool MeshTable::UploadAttributes(SDL_GPUCopyPass *copy) {
		// **Only the rows and the records written since the last upload**, so a
		// small mesh arriving beside a 60k-vertex body sends its own records,
		// not the body's (resending all of them cost ~15 ms a frame at -O0). A
		// growth sends everything: it moves the values or empties the buffer.
		std::vector<uint32_t> header = BuildAttributeHeader();
		bool whole = false;
		if (header[0] > AttributeRowCapacity) {
			size_t rows = std::max<size_t>(AttributeRowCapacity, 64);
			while (rows < header[0])
				rows *= 2;
			AttributeRowCapacity = rows;
			header[1] = static_cast<uint32_t>(2 + rows * 4);
			whole = true;
		}
		const size_t valuesAt = header[1];
		const size_t bytes = (valuesAt + HostAttributeValues.size()) * sizeof(uint32_t);
		if (AttributeBuffer == nullptr || bytes > AttributeCapacity) {
			size_t capacity = std::max<size_t>(AttributeCapacity, 256);
			while (capacity < bytes)
				capacity *= 2;
			if (AttributeBuffer != nullptr) gpu::ReleaseBuffer(Device, AttributeBuffer);
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = static_cast<uint32_t>(capacity);
			AttributeBuffer = gpu::CreateBuffer(Device, &info);
			if (AttributeBuffer == nullptr) {
				AttributeCapacity = 0;
				ENGINE_ERROR("mesh table: attribute buffer: {}", SDL_GetError());
				return false;
			}
			AttributeCapacity = capacity;
			whole = true;
		}

		// Pieces as {first word, word count}, laid end to end in one transfer.
		std::vector<Span> pieces;
		std::vector<uint32_t> words;
		if (whole) {
			words = BuildAttributeWords();
			pieces.push_back({0, words.size()});
		} else {
			if (AttributeRowsDirty) {
				words = std::move(header);
				pieces.push_back({0, words.size()});
			}
			for (const Span &span : DirtyAttributes)
				pieces.push_back({valuesAt + span.Offset * 16, span.Count * 16});
		}
		size_t sent = 0;
		for (const Span &piece : pieces)
			sent += piece.Count;
		if (sent > 0) {
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = static_cast<uint32_t>(sent * sizeof(uint32_t));
			SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
			if (transfer == nullptr) return false;
			auto *mapped = static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
			if (mapped == nullptr) {
				gpu::ReleaseTransferBuffer(Device, transfer);
				return false;
			}
			size_t at = 0;
			for (const Span &piece : pieces) {
				// A whole or header piece is in `words`; a record piece is read
				// straight from the host values.
				const void *source = whole || piece.Offset < valuesAt
										 ? static_cast<const void *>(words.data() + piece.Offset)
										 : HostAttributeValues.data() + (piece.Offset - valuesAt);
				std::memcpy(mapped + at, source, piece.Count * sizeof(uint32_t));
				at += piece.Count;
			}
			SDL_UnmapGPUTransferBuffer(Device, transfer);
			// **Cycled only when everything is rewritten**, so a frame in flight
			// keeps the copy it was recorded against. A partial write cannot
			// cycle: the fresh allocation would hold nothing but the pieces.
			// In place is safe for the same reason as the vertex buffer: freed
			// records wait out `DEFERRED_FRAMES` before reuse.
			at = 0;
			for (const Span &piece : pieces) {
				const SDL_GPUTransferBufferLocation location{
					transfer, static_cast<uint32_t>(at * sizeof(uint32_t))
				};
				const SDL_GPUBufferRegion destination{
					AttributeBuffer,
					static_cast<uint32_t>(piece.Offset * sizeof(uint32_t)),
					static_cast<uint32_t>(piece.Count * sizeof(uint32_t))
				};
				gpu::UploadBuffer(copy, &location, &destination, whole, "mesh attributes");
				at += piece.Count;
			}
			gpu::ReleaseTransferBuffer(Device, transfer);
		}
		AttributeUploadBytes += sent * sizeof(uint32_t);
		DirtyAttributes.clear();
		AttributeRowsDirty = false;
		return true;
	}

	size_t MeshTable::DropOwner(core::Name owner) {
		if (!owner.IsValid()) return 0;
		return std::erase_if(Entries, [&](const auto &pair) {
			if (uint32_t(pair.first >> 32) != owner.Id()) return false;
			const MeshEntry &entry = pair.second;
			ReleaseAttributes(entry);
			if (entry.Packed)
				Release(FreePackedBytes, entry.PackedByteOffset, entry.PackedByteCount, Generation);
			else
				Release(
					FreeVertices, static_cast<size_t>(entry.Whole.VertexOffset), entry.VertexCount, Generation
				);
			Release(FreeIndices, entry.Whole.FirstIndex, entry.Whole.IndexCount, Generation);
			return true;
		});
	}

	bool MeshTable::Drop(const core::Name &name, core::Name owner) {
		if (!name.IsValid()) return false;
		const auto found = Entries.find(MeshKey(name, owner));
		if (found == Entries.end()) return false;
		const MeshEntry &entry = found->second;
		ReleaseAttributes(entry);
		if (entry.Packed)
			Release(FreePackedBytes, entry.PackedByteOffset, entry.PackedByteCount, Generation);
		else
			Release(
				FreeVertices, static_cast<size_t>(entry.Whole.VertexOffset), entry.VertexCount, Generation
			);
		Release(FreeIndices, entry.Whole.FirstIndex, entry.Whole.IndexCount, Generation);
		Entries.erase(found);
		return true;
	}

}
