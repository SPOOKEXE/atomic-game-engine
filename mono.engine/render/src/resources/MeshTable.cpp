#include "RendererTestHooks.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/MeshDerived.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/MeshTable.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <bit>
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

		// A key that equal meshes have in common. It looks at a few hundred records only,
		// as the bytes are compared before two meshes share a run. Never zero.
		uint64_t ContentKey(const assets::MeshData &mesh, uint8_t mask) {
			uint64_t key = 0xcbf29ce484222325ull;
			const auto add = [&key](uint64_t value) {
				key = (key ^ value) * 0x100000001b3ull;
				key ^= key >> 29;
			};
			add(mesh.Vertices.size());
			add(mesh.Indices.size());
			add(mask);
			const size_t vertexStep = mesh.Vertices.size() / 256 + 1;
			for (size_t at = 0; at < mesh.Vertices.size(); at += vertexStep)
				for (const float value : mesh.Vertices[at].Position)
					add(std::bit_cast<uint32_t>(value));
			for (const auto &channel : mesh.Attributes)
				for (size_t at = 0; at < channel.size(); at += vertexStep)
					for (const float value : channel[at])
						add(std::bit_cast<uint32_t>(value));
			const size_t indexStep = mesh.Indices.size() / 256 + 1;
			for (size_t at = 0; at < mesh.Indices.size(); at += indexStep)
				add(mesh.Indices[at]);
			return key == 0 ? 1 : key;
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

		// Takes a point into a box, with the comparisons `std::min` and `std::max` make. Plain
		// floats, as a drawn cloth's mesh is patched whole each frame.
		void Grow(float (&low)[3], float (&high)[3], const float *at) {
			for (int axis = 0; axis < 3; axis++) {
				low[axis] = at[axis] < low[axis] ? at[axis] : low[axis];
				high[axis] = high[axis] < at[axis] ? at[axis] : high[axis];
			}
		}

		// Cuts a mesh into pieces a view can leave out one by one. A mesh that bones or
		// morphs move has none: its pieces would keep the boxes they have at rest, and every
		// piece is a draw call of its own in every level and pass.
		void AddClusters(std::vector<MeshCluster> &clusters, const assets::MeshData &mesh) {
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
					clusters.push_back({
						{first + offset, indices, 0},
						(minimum + maximum) * 0.5f,
						(maximum - minimum) * 0.5f,
						area,
						material,
					});
				}
			};
			// As `MeshEntry::DrawnWhole` has it.
			if (mesh.Submeshes.empty() || !mesh.Attributes[assets::MeshData::PAINT].empty()) {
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
			const core::Name name(assets::BuiltinName(builtin));
			const assets::MeshData mesh = assets::MakeBuiltin(builtin);
			if (!Add(name, mesh) || !AddCorners(Entries.at(MeshKey(name, {})), mesh)) {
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

	bool MeshTable::AddCorners(MeshEntry &entry, const assets::MeshData &mesh) {
		std::vector<assets::MeshVertex> corners;
		std::vector<uint32_t> indices;
		indices.reserve(mesh.Indices.size());
		for (const uint32_t index : mesh.Indices) {
			const assets::MeshVertex &vertex = mesh.Vertices[index];
			const auto same = std::ranges::find_if(corners, [&](const assets::MeshVertex &corner) {
				return std::ranges::equal(corner.Position, vertex.Position);
			});
			indices.push_back(uint32_t(same - corners.begin()));
			if (same == corners.end()) corners.push_back(vertex);
		}
		// A smooth shape shares its corners already.
		if (corners.size() * 4 > mesh.Vertices.size() * 3) return true;
		Room room;
		if (!Reserve(corners.size(), indices.size(), 0, room)) return false;
		std::ranges::copy(corners, HostVertices.begin() + ptrdiff_t(room.Vertex));
		std::ranges::copy(indices, HostIndices.begin() + ptrdiff_t(room.Index));
		MarkDirty(DirtyVertices, room.Vertex, corners.size());
		MarkDirty(DirtyIndices, room.Index, indices.size());
		Dirty = true;
		entry.Corners = {uint32_t(room.Index), uint32_t(indices.size()), int32_t(room.Vertex)};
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
		Carried = {};
		Submissions = 0;
		LargestSubmission = 0;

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
		++ContentRevision;
		Shared.clear();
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

	MeshDerived DeriveMesh(const assets::MeshData &mesh) {
		MeshDerived derived;
		derived.Valid = mesh.IsValid();
		if (!derived.Valid) return derived;

		for (size_t channel = 0; channel < mesh.Attributes.size(); channel++)
			if (!mesh.Attributes[channel].empty())
				derived.AttributeMask |= static_cast<uint8_t>(1u << channel);
		// The records an entry holds: a channel it does not carry takes no room.
		const size_t each = static_cast<size_t>(std::popcount(derived.AttributeMask));
		derived.Attributes.resize(mesh.Vertices.size() * each * 4);
		size_t place = 0;
		for (const auto &channel : mesh.Attributes) {
			if (channel.empty()) continue;
			for (size_t vertex = 0; vertex < mesh.Vertices.size(); vertex++)
				std::copy(
					channel[vertex].begin(),
					channel[vertex].end(),
					derived.Attributes.begin() + static_cast<ptrdiff_t>((vertex * each + place) * 4)
				);
			place++;
		}

		derived.Content = ContentKey(mesh, derived.AttributeMask);
		derived.RunUvDensity.reserve(mesh.Submeshes.size());
		for (const assets::Submesh &submesh : mesh.Submeshes)
			derived.RunUvDensity.push_back(UvDensityOf(mesh, submesh.FirstIndex, submesh.IndexCount));
		derived.UvDensity = UvDensityOf(mesh, 0, static_cast<uint32_t>(mesh.Indices.size()));
		AddClusters(derived.Clusters, mesh);
		return derived;
	}

	bool MeshTable::Add(const core::Name &name, const assets::MeshData &mesh, core::Name owner) {
		return name.IsValid() && Add(name, mesh, DeriveMesh(mesh), owner);
	}

	bool MeshTable::Add(
		const core::Name &name, const assets::MeshData &mesh, const MeshDerived &derived, core::Name owner
	) {
		if (!name.IsValid() || !derived.Valid) {
			return false;
		}

		const uint8_t mask = derived.AttributeMask;
		const bool carrying = mask != 0;
		const std::vector<float> &values = derived.Attributes;
		const size_t records = values.size() / 4;

		// **Two worlds that hold the same mesh hold it once.** A server and a client played
		// in one process grow the same forest, and each names its meshes for itself.
		const uint64_t content = derived.Content;
		const auto held = Shared.find(content);
		const bool unheld = held == Shared.end();
		const bool sharing = !unheld && held->second.Mask == mask &&
							 held->second.Vertices == mesh.Vertices.size() &&
							 held->second.Indices == mesh.Indices.size() &&
							 std::memcmp(
								 HostVertices.data() + held->second.At.Vertex,
								 mesh.Vertices.data(),
								 mesh.Vertices.size() * sizeof(assets::MeshVertex)
							 ) == 0 &&
							 std::memcmp(
								 HostIndices.data() + held->second.At.Index,
								 mesh.Indices.data(),
								 mesh.Indices.size() * sizeof(uint32_t)
							 ) == 0 &&
							 (records == 0 || std::memcmp(
												  HostAttributeValues.data() + held->second.At.Attribute * 4,
												  values.data(),
												  values.size() * sizeof(float)
											  ) == 0);
		Room room;
		if (sharing) {
			room = held->second.At;
			held->second.Holders++;
		} else {
			if (!Reserve(mesh.Vertices.size(), mesh.Indices.size(), records, room)) {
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
			std::copy(
				mesh.Vertices.begin(),
				mesh.Vertices.end(),
				HostVertices.begin() + static_cast<ptrdiff_t>(room.Vertex)
			);
			std::copy(
				mesh.Indices.begin(),
				mesh.Indices.end(),
				HostIndices.begin() + static_cast<ptrdiff_t>(room.Index)
			);
			std::copy(
				values.begin(),
				values.end(),
				HostAttributeValues.begin() + static_cast<ptrdiff_t>(room.Attribute * 4)
			);
			MarkDirty(DirtyVertices, room.Vertex, mesh.Vertices.size());
			MarkDirty(DirtyIndices, room.Index, mesh.Indices.size());
			MarkDirty(DirtyAttributes, room.Attribute, records);
			AttributeRowsDirty = AttributeRowsDirty || carrying;
			Dirty = true;
			// Other bytes under the same key keep it, and this mesh shares with nobody.
			if (unheld)
				Shared.emplace(content, SharedRun{room, mesh.Vertices.size(), mesh.Indices.size(), mask, 1});
		}

		MeshEntry entry;
		entry.Revision = ++ContentRevision;

		// **The mesh's own box, which is what turns `Size` into a size.**
		// `Mesh::Read` derives these from the vertices - nothing on disk states
		// them - so they are the true bounds and a file that lied about its own
		// could not make a part cull wrong. See `MeshEntry::Extent`.
		entry.Centre = (mesh.Minimum + mesh.Maximum) * 0.5f;
		entry.Extent = (mesh.Maximum - mesh.Minimum) * 0.5f;

		entry.Content = sharing || unheld ? content : 0;
		entry.Whole.FirstIndex = static_cast<uint32_t>(room.Index);
		entry.Whole.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
		entry.Whole.VertexOffset = static_cast<int32_t>(room.Vertex);
		entry.VertexCount = static_cast<uint32_t>(mesh.Vertices.size());
		entry.JointCount = mesh.JointCount;
		if (!mesh.Morphs.empty())
			entry.Morphs = std::make_shared<const std::vector<assets::MorphTarget>>(mesh.Morphs);
		if (carrying) {
			entry.AttributeMask = mask;
			entry.AttributeFirst = static_cast<uint32_t>(room.Attribute);
		}

		for (const assets::Submesh &submesh : mesh.Submeshes) {
			MeshRange run;
			run.FirstIndex = entry.Whole.FirstIndex + submesh.FirstIndex;
			run.IndexCount = submesh.IndexCount;
			run.VertexOffset = entry.Whole.VertexOffset;
			entry.Runs.push_back(run);

			// Intern asset names at the renderer boundary.
			entry.Textures.push_back(submesh.Texture.empty() ? core::Name() : core::Name(submesh.Texture));
			entry.Colours.push_back({
				submesh.BaseColour[0],
				submesh.BaseColour[1],
				submesh.BaseColour[2],
				submesh.BaseColour[3],
			});
		}
		entry.RunUvDensity = derived.RunUvDensity;
		entry.UvDensity = derived.UvDensity;
		entry.Clusters = derived.Clusters;
		for (MeshCluster &cluster : entry.Clusters) {
			cluster.Range.FirstIndex += entry.Whole.FirstIndex;
			cluster.Range.VertexOffset = entry.Whole.VertexOffset;
		}

		Install(name, owner, std::move(entry));
		return true;
	}

	bool MeshTable::AddPacked(const core::Name &name, const PackedMeshData &mesh, core::Name owner) {
		if (!name.IsValid() || !mesh.IsValid()) return false;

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
		Dirty = true;
		Install(name, owner, std::move(entry));
		return true;
	}

	MeshEntry *MeshTable::AdmitPatch(const core::Name &name, const MeshVertexPatch &patch, core::Name owner) {
		const auto found = Entries.find(MeshKey(name, owner));
		if (found == Entries.end()) return nullptr;
		MeshEntry &entry = found->second;
		if (entry.Packed || entry.Whole.VertexOffset < 0 || patch.First > entry.VertexCount ||
			patch.Count > entry.VertexCount - patch.First)
			return nullptr;
		const auto fits = [&](std::span<const float> values, size_t width) {
			return values.empty() || values.size() == size_t(patch.Count) * width;
		};
		if (!fits(patch.Positions, 3) || !fits(patch.Normals, 3) || !fits(patch.TexCoords, 2)) return nullptr;
		for (size_t channel = 0; channel < patch.Attributes.size(); channel++) {
			if (!fits(patch.Attributes[channel], 4)) return nullptr;
			if (!patch.Attributes[channel].empty() && (entry.AttributeMask & (1u << channel)) == 0)
				return nullptr;
		}
		if (patch.Count == 0) return &entry;
		if (!TakeOwnRun(entry)) return nullptr;

		if (!patch.Positions.empty() || !patch.Normals.empty() || !patch.TexCoords.empty())
			MarkDirty(
				DirtyVertices, static_cast<size_t>(entry.Whole.VertexOffset) + patch.First, patch.Count
			);
		const size_t each = static_cast<size_t>(std::popcount(entry.AttributeMask));
		if (std::ranges::any_of(patch.Attributes, [](const auto &values) { return !values.empty(); }))
			MarkDirty(DirtyAttributes, size_t(entry.AttributeFirst) + patch.First * each, patch.Count * each);
		if (!patch.TexCoords.empty()) {
			entry.UvDensity = 0.0f;
			std::fill(entry.RunUvDensity.begin(), entry.RunUvDensity.end(), 0.0f);
		}
		// The corners would stand where the shape was.
		if (!patch.Positions.empty()) entry.Corners = {};
		entry.Revision = ++ContentRevision;
		Dirty = true;
		return &entry;
	}

	void MeshTable::WritePatch(MeshEntry &entry, const MeshVertexPatch &patch) {
		if (patch.Count == 0) return;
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
		const uint32_t mask = entry.AttributeMask;
		const size_t each = static_cast<size_t>(std::popcount(mask));
		const size_t firstRecord = size_t(entry.AttributeFirst) + patch.First * each;
		for (size_t channel = 0; channel < patch.Attributes.size(); channel++) {
			if (patch.Attributes[channel].empty()) continue;
			const size_t place = static_cast<size_t>(std::popcount(mask & ((1u << channel) - 1u)));
			for (size_t vertex = 0; vertex < patch.Count; vertex++)
				std::copy_n(
					patch.Attributes[channel].data() + vertex * 4,
					4,
					HostAttributeValues.begin() +
						static_cast<ptrdiff_t>((firstRecord + vertex * each + place) * 4)
				);
		}

		if (!patch.Positions.empty()) {
			// The whole entry's box, since a moved vertex can shrink it as well
			// as grow it, unless the patch brings its fit.
			const assets::MeshVertex *vertices = HostVertices.data() + base;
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
					Grow(low, high, vertices[vertex].Position);
				minimum = {low[0], low[1], low[2]};
				maximum = {high[0], high[1], high[2]};
			}
			entry.Centre = (minimum + maximum) * 0.5f;
			entry.Extent = (maximum - minimum) * 0.5f;
			entry.ClustersBehind = !entry.Clusters.empty();
		}
	}

	void MeshTable::BoundClusters(const MeshEntry &entry) const {
		if (!entry.ClustersBehind) return;
		entry.ClustersBehind = false;
		// Over their own unchanged indices, each in one pass that grows the box and sums the
		// area triangle by triangle.
		const assets::MeshVertex *vertices = HostVertices.data() + entry.Whole.VertexOffset;
		const uint32_t *indices = HostIndices.data();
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
				Grow(low, high, a);
				Grow(low, high, b);
				Grow(low, high, c);
				const float abX = b[0] - a[0], abY = b[1] - a[1], abZ = b[2] - a[2];
				const float acX = c[0] - a[0], acY = c[1] - a[1], acZ = c[2] - a[2];
				const float x = abY * acZ - abZ * acY;
				const float y = abZ * acX - abX * acZ;
				const float z = abX * acY - abY * acX;
				area += 0.5f * std::sqrt(x * x + y * y + z * z);
			}
			// Indices past the last whole triangle still bound the cluster.
			for (; index < end; index++)
				Grow(low, high, vertices[indices[index]].Position);
			const core::Vector3 lowest{low[0], low[1], low[2]};
			const core::Vector3 highest{high[0], high[1], high[2]};
			cluster.Centre = (lowest + highest) * 0.5f;
			cluster.Extent = (highest - lowest) * 0.5f;
			cluster.SurfaceArea = area;
		}
	}

	bool MeshTable::Patch(const core::Name &name, const MeshVertexPatch &patch, core::Name owner) {
		MeshEntry *const entry = AdmitPatch(name, patch, owner);
		if (entry == nullptr) return false;
		WritePatch(*entry, patch);
		return true;
	}

	size_t MeshTable::PatchAll(std::span<MeshPatchOrder> orders, core::Name owner) {
		std::vector<std::pair<MeshEntry *, const MeshVertexPatch *>> writes;
		writes.reserve(orders.size());
		std::unordered_set<const MeshEntry *> met;
		size_t done = 0;
		const auto write = [&] {
			// Most meshes are a few microseconds of work, less than it costs to wake a worker
			// for them, so a share is as many as make a few thousand vertices.
			size_t vertices = 0;
			for (const auto &[entry, patch] : writes)
				vertices += patch->Count;
			const size_t grain = 1 + 4096 * writes.size() / std::max<size_t>(vertices, 1);
			parallel::Jobs::For(
				writes.size(),
				grain,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; ++at)
						WritePatch(*writes[at].first, *writes[at].second);
				},
				grain * 4
			);
			writes.clear();
			met.clear();
		};
		for (MeshPatchOrder &order : orders) {
			MeshEntry *const entry = AdmitPatch(order.Name, order.Patch, owner);
			order.Done = entry != nullptr;
			if (!order.Done) continue;
			++done;
			// A second patch of one mesh goes over the first.
			if (!met.insert(entry).second) {
				write();
				met.insert(entry);
			}
			writes.emplace_back(entry, &order.Patch);
		}
		write();
		return done;
	}

	bool MeshTable::Flush() {
		// **Counted before the early return, because a quiet frame is still a
		// frame.** This is what `Claim` measures a freed run's age in, and a
		// counter that only moved when something was sent would leave a table
		// nobody is writing to unable to ever reuse anything.
		Generation++;
		return !Dirty || Upload(nullptr);
	}

	bool MeshTable::Record(SDL_GPUCommandBuffer *command) {
		Generation++;
		return !Dirty || (command != nullptr && Upload(command));
	}

	void MeshTable::Settle(bool submitted) {
		if (!submitted) {
			const auto again = [](std::vector<Span> &dirty, const std::vector<Span> &carried) {
				for (const Span &span : carried)
					MarkDirty(dirty, span.Offset, span.Count);
			};
			again(DirtyVertices, Carried.Vertices);
			again(DirtyIndices, Carried.Indices);
			again(DirtyPackedBytes, Carried.PackedBytes);
			again(DirtyAttributes, Carried.Attributes);
			AttributeRowsDirty = AttributeRowsDirty || Carried.AttributeRows;
			Dirty = Dirty || Carried.Any;
		}
		Carried = {};
	}

	bool MeshTable::Stage(std::span<const Parcel> parcels, size_t bytes) {
		if (Staging == nullptr || bytes > StagingCapacity) {
			size_t capacity = std::max(StagingCapacity, bytes);
			if (StagingCapacity != 0) capacity = std::max(capacity, StagingCapacity * 2);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = static_cast<uint32_t>(std::min(capacity, SUBMISSION_BYTES));
			SDL_GPUTransferBuffer *const larger = gpu::CreateTransferBuffer(Device, &info);
			if (larger == nullptr) return false;
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(Device, Staging);
			Staging = larger;
			StagingCapacity = info.size;
		}
		// Cycled, so what an earlier copy still reads is not written.
		auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(Device, Staging, true));
		if (mapped == nullptr) return false;
		for (const Parcel &parcel : parcels) {
			std::memcpy(mapped, parcel.From, parcel.Bytes);
			mapped += parcel.Bytes;
		}
		SDL_UnmapGPUTransferBuffer(Device, Staging);
		return true;
	}

	bool MeshTable::Upload(SDL_GPUCommandBuffer *frame) {
		if (Device == nullptr || HostVertices.empty() || HostIndices.empty()) return false;
		constexpr size_t VERTEX = sizeof(assets::MeshVertex), INDEX = sizeof(uint32_t),
						 WORD = sizeof(uint32_t), RECORD = 4 * sizeof(float);

		// Buffers that have to be larger. Each takes the place of the old one only when the
		// copy out of that one is handed in, so a failure before that changes nothing.
		struct Growth {
			SDL_GPUBuffer **Held;
			size_t *Capacity;
			size_t Larger;
			SDL_GPUBufferLocation From;
			SDL_GPUBufferLocation To;
			size_t Kept;
		};
		std::vector<Growth> growths;
		const auto failed = [&](const char *step) {
			ENGINE_ERROR("mesh table: {}: {}", step, SDL_GetError());
			for (const Growth &growth : growths)
				gpu::ReleaseBuffer(Device, growth.To.buffer);
			return false;
		};
		// The buffer to write into, with room for `needed` elements of `unit` bytes, or null.
		// Grown geometrically to avoid a new one for every arrival. `kept` bytes of the old
		// one move on the device, from byte `from` to byte `to`: sending the whole table
		// again took a frame of 180 ms at 360 MB.
		const auto roomFor = [&](SDL_GPUBuffer *&held,
								 size_t &capacity,
								 size_t needed,
								 size_t unit,
								 SDL_GPUBufferUsageFlags usage,
								 size_t kept,
								 size_t from,
								 size_t to) -> SDL_GPUBuffer * {
			if (held != nullptr && needed <= capacity && from == to) return held;
			size_t larger = capacity == 0 ? needed : capacity;
			while (larger < needed)
				larger *= 2;
			SDL_GPUBufferCreateInfo info{};
			info.usage = usage;
			info.size = static_cast<uint32_t>(larger * unit);
			SDL_GPUBuffer *const buffer =
				test_support::MeshBufferFailure.Consume() ? nullptr : gpu::CreateBuffer(Device, &info);
			if (buffer == nullptr) return nullptr;
			growths.push_back({
				&held,
				&capacity,
				larger,
				{held, static_cast<uint32_t>(from)},
				{buffer, static_cast<uint32_t>(to)},
				held == nullptr ? 0 : std::min(kept, capacity * unit - from),
			});
			return buffer;
		};

		// Tessellation reads the canonical resident stream on the device, and so do the fins
		// of a shelled surface. The CPU copy remains upload-only and never receives generated
		// geometry.
		SDL_GPUBuffer *const vertices = roomFor(
			VertexBuffer,
			VertexCapacity,
			HostVertices.size(),
			VERTEX,
			SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
			HostVertices.size() * VERTEX,
			0,
			0
		);
		if (vertices == nullptr) return failed("vertex buffer");
		SDL_GPUBuffer *const indices = roomFor(
			IndexBuffer,
			IndexCapacity,
			HostIndices.size(),
			INDEX,
			SDL_GPU_BUFFERUSAGE_INDEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
			HostIndices.size() * INDEX,
			0,
			0
		);
		if (indices == nullptr) return failed("index buffer");
		SDL_GPUBuffer *packed = PackedVertexBuffer;
		if (!HostPackedVertices.empty()) {
			packed = roomFor(
				PackedVertexBuffer,
				PackedCapacity,
				HostPackedVertices.size(),
				1,
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
				HostPackedVertices.size(),
				0,
				0
			);
			if (packed == nullptr) return failed("packed vertex buffer");
		}

		// More rows than the table has room for move every value, on the device like the rest.
		std::vector<uint32_t> header;
		SDL_GPUBuffer *attributes = AttributeBuffer;
		size_t rows = AttributeRowCapacity;
		size_t valuesAt = (2 + rows * 4) * WORD;
		if (AttributesPending()) {
			header = BuildAttributeHeader();
			if (header[0] > rows) rows = std::max<size_t>(rows, 64);
			while (rows < header[0])
				rows *= 2;
			const size_t from = valuesAt;
			valuesAt = (2 + rows * 4) * WORD;
			header[1] = static_cast<uint32_t>(valuesAt / WORD);
			const size_t kept = HostAttributeValues.size() * sizeof(float);
			attributes = roomFor(
				AttributeBuffer,
				AttributeCapacity,
				std::bit_ceil(std::max<size_t>(valuesAt + kept, 256)),
				1,
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
				kept,
				from,
				valuesAt
			);
			if (attributes == nullptr) return failed("attribute buffer");
		}

		// **A list of runs rather than a high-water mark.** A mark describes a delta
		// only while every write is an append; a replacement that reuses a freed run
		// writes into the middle, and one line cannot say so. The runs are coalesced as
		// they are recorded, so the ordinary case - a burst of arrivals landing end to
		// end - is still exactly one region.
		//
		// The rows go first, so a larger attribute buffer never holds values without them.
		// Packed bytes go last, as only they can end off a word.
		std::vector<Parcel> parcels;
		size_t total = 0;
		const auto lay = [&](const std::vector<Span> &spans,
							 const void *from,
							 size_t unit,
							 SDL_GPUBuffer *to,
							 size_t at,
							 const char *label) {
			size_t laid = 0;
			for (const Span &span : spans) {
				parcels.push_back({
					static_cast<const std::byte *>(from) + span.Offset * unit,
					to,
					at + span.Offset * unit,
					span.Count * unit,
					label,
				});
				laid += span.Count * unit;
			}
			total += laid;
			return laid;
		};
		std::vector<Span> headerWords;
		if (AttributeRowsDirty || attributes != AttributeBuffer) headerWords.push_back({0, header.size()});
		size_t attributeBytes = lay(headerWords, header.data(), WORD, attributes, 0, "mesh attributes");
		size_t geometryBytes = lay(DirtyVertices, HostVertices.data(), VERTEX, vertices, 0, "mesh vertices");
		geometryBytes += lay(DirtyIndices, HostIndices.data(), INDEX, indices, 0, "mesh indices");
		attributeBytes +=
			lay(DirtyAttributes, HostAttributeValues.data(), RECORD, attributes, valuesAt, "mesh attributes");
		const size_t packedBytes =
			lay(DirtyPackedBytes, HostPackedVertices.data(), 1, packed, 0, "mesh packed vertices");

		// **Before the frame's command, on the same queue**, so its draws come after. What fits
		// one piece and moves no buffer goes with the frame.
		const bool ahead = frame == nullptr || !growths.empty() || total > SUBMISSION_BYTES;
		size_t piecesSent = 0;
		for (size_t next = 0; next < parcels.size();) {
			std::vector<Parcel> piece;
			size_t bytes = 0;
			while (next < parcels.size() && bytes < SUBMISSION_BYTES) {
				Parcel &rest = parcels[next];
				Parcel part = rest;
				part.Bytes = std::min(rest.Bytes, SUBMISSION_BYTES - bytes);
				rest.From += part.Bytes;
				rest.Offset += part.Bytes;
				rest.Bytes -= part.Bytes;
				if (rest.Bytes == 0) ++next;
				bytes += part.Bytes;
				piece.push_back(part);
			}
			if (!Stage(piece, bytes)) return failed("transfer buffer");
			SDL_GPUCommandBuffer *const command = ahead ? SDL_AcquireGPUCommandBuffer(Device) : frame;
			if (command == nullptr) return failed("command buffer");
			// Recorded into the frame it is part of what the frame times.
			SubmissionRange timing(Device, ahead ? command : nullptr, "gpu mesh upload");
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) {
				if (ahead) SDL_CancelGPUCommandBuffer(command);
				return failed("copy pass");
			}
			for (const Growth &growth : growths)
				if (growth.Kept > 0)
					SDL_CopyGPUBufferToBuffer(
						copy, &growth.From, &growth.To, static_cast<uint32_t>(growth.Kept), false
					);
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
			// reading it.
			size_t read = 0;
			for (const Parcel &part : piece) {
				const SDL_GPUTransferBufferLocation source{Staging, static_cast<uint32_t>(read)};
				const SDL_GPUBufferRegion destination{
					part.To, static_cast<uint32_t>(part.Offset), static_cast<uint32_t>(part.Bytes)
				};
				gpu::UploadBuffer(copy, &source, &destination, false, part.Label);
				read += part.Bytes;
			}
			SDL_EndGPUCopyPass(copy);
			if (ahead) {
				if (test_support::MeshSubmissionFailure.ArmedWith(static_cast<int64_t>(piecesSent)) &&
					test_support::MeshSubmissionFailure.Consume()) {
					SDL_CancelGPUCommandBuffer(command);
					return failed("submission");
				}
				timing.End();
				if (!SDL_SubmitGPUCommandBuffer(command)) return failed("submission");
				piecesSent++;
				Submissions++;
			}
			LargestSubmission = std::max(LargestSubmission, bytes);

			for (const Growth &growth : growths) {
				// It stays alive for as long as this copy or a frame in flight reads it.
				if (*growth.Held != nullptr) gpu::ReleaseBuffer(Device, *growth.Held);
				*growth.Held = growth.To.buffer;
				*growth.Capacity = growth.Larger;
			}
			if (!growths.empty()) {
				AttributeRowCapacity = rows;
				core::Metrics::SetGauge(
					"render.mesh.resident_bytes",
					static_cast<double>(VertexCapacity * VERTEX + IndexCapacity * INDEX)
				);
				core::Metrics::SetGauge(
					"render.mesh.packed_resident_bytes", static_cast<double>(PackedCapacity)
				);
			}
			growths.clear();
		}

		if (!ahead)
			Carried = {
				std::move(DirtyVertices),
				std::move(DirtyIndices),
				std::move(DirtyPackedBytes),
				std::move(DirtyAttributes),
				AttributeRowsDirty,
				true,
			};
		DirtyVertices.clear();
		DirtyIndices.clear();
		DirtyPackedBytes.clear();
		DirtyAttributes.clear();
		AttributeRowsDirty = false;
		AttributeUploadBytes += attributeBytes;
		PackedUploadBytes += packedBytes;
		render::Count(RenderCounter::MeshPackedUploadBytes, packedBytes);
		if (geometryBytes + packedBytes > 0) Uploads++;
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
		for (uint32_t channel = 0; channel < copied.Attributes.size(); ++channel)
			if (const MeshChannel values = ChannelOf(entry, channel))
				for (size_t vertex = 0; vertex < values.Count; ++vertex)
					std::copy_n(values[vertex], 4, copied.Attributes[channel].emplace_back().begin());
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

	void MeshTable::ReleaseRun(const MeshEntry &entry) {
		if (const auto held = Shared.find(entry.Content); entry.Content != 0 && held != Shared.end()) {
			if (--held->second.Holders > 0) return;
			Shared.erase(held);
		}
		if (entry.AttributeMask != 0) {
			Release(
				FreeAttributes,
				entry.AttributeFirst,
				size_t(entry.VertexCount) * std::popcount(entry.AttributeMask),
				Generation
			);
			AttributeRowsDirty = true;
			Dirty = true;
		}
		if (entry.Packed)
			Release(FreePackedBytes, entry.PackedByteOffset, entry.PackedByteCount, Generation);
		else
			Release(
				FreeVertices, static_cast<size_t>(entry.Whole.VertexOffset), entry.VertexCount, Generation
			);
		Release(FreeIndices, entry.Whole.FirstIndex, entry.Whole.IndexCount, Generation);
	}

	// After the new one has its room, so a refused mesh leaves the old one as it was.
	void MeshTable::Install(const core::Name &name, core::Name owner, MeshEntry entry) {
		MeshEntry &kept = Entries[MeshKey(name, owner)];
		if (kept.Revision != 0) ReleaseRun(kept);
		kept = std::move(entry);
	}

	bool MeshTable::Reserve(size_t vertices, size_t indices, size_t records, Room &room) {
		// Reused where a run will have it, appended where none will. All are claimed before
		// anything is written, so a table that cannot hold the mesh is refused without
		// having half-taken it.
		room = {
			Claim(FreeVertices, vertices, Generation),
			Claim(FreeIndices, indices, Generation),
			Claim(FreeAttributes, records, Generation),
		};
		const bool growVertices = room.Vertex == NOWHERE;
		const bool growIndices = room.Index == NOWHERE;
		const bool growAttributes = records != 0 && room.Attribute == NOWHERE;
		if ((growVertices && HostVertices.size() + vertices > MAXIMUM_VERTICES) ||
			(growIndices && HostIndices.size() + indices > MAXIMUM_INDICES) ||
			(growAttributes && HostAttributeValues.size() / 4 + records > MAXIMUM_ATTRIBUTE_RECORDS)) {
			if (!growVertices) Release(FreeVertices, room.Vertex, vertices, Generation);
			if (!growIndices) Release(FreeIndices, room.Index, indices, Generation);
			if (records != 0 && !growAttributes) Release(FreeAttributes, room.Attribute, records, Generation);
			return false;
		}
		// By a quarter, not by the double that `resize` takes: a forest's table is some
		// hundred megabytes, and twice that stood empty.
		const auto append = [](auto &host, size_t count) {
			const size_t at = host.size();
			if (at + count > host.capacity())
				host.reserve(std::max(at + count, host.capacity() + host.capacity() / 4));
			host.resize(at + count);
			return at;
		};
		if (growVertices) room.Vertex = append(HostVertices, vertices);
		if (growIndices) room.Index = append(HostIndices, indices);
		if (growAttributes) room.Attribute = append(HostAttributeValues, records * 4) / 4;
		if (records == 0) room.Attribute = 0;
		return true;
	}

	uint64_t MeshTable::ResidentBytes(const MeshEntry &entry) const {
		const uint64_t indices = uint64_t(entry.Whole.IndexCount) * sizeof(uint32_t);
		if (entry.Packed) return entry.PackedByteCount + indices;
		const uint64_t channels = uint64_t(std::popcount(entry.AttributeMask)) * 4 * sizeof(float);
		const uint64_t bytes = entry.VertexCount * (sizeof(assets::MeshVertex) + channels) + indices;
		if (entry.Content == 0) return bytes;
		const auto held = Shared.find(entry.Content);
		return held == Shared.end() || held->second.Holders == 0 ? bytes : bytes / held->second.Holders;
	}

	bool MeshTable::TakeOwnRun(MeshEntry &entry) {
		if (entry.Content == 0) return true;
		const auto held = Shared.find(entry.Content);
		if (held->second.Holders > 1) {
			const size_t vertices = entry.VertexCount, indices = entry.Whole.IndexCount;
			const size_t records = vertices * std::popcount(entry.AttributeMask);
			const Room from = held->second.At;
			Room to;
			if (!Reserve(vertices, indices, records, to)) return false;
			std::copy_n(HostVertices.data() + from.Vertex, vertices, HostVertices.data() + to.Vertex);
			std::copy_n(HostIndices.data() + from.Index, indices, HostIndices.data() + to.Index);
			std::copy_n(
				HostAttributeValues.data() + from.Attribute * 4,
				records * 4,
				HostAttributeValues.data() + to.Attribute * 4
			);
			MarkDirty(DirtyVertices, to.Vertex, vertices);
			MarkDirty(DirtyIndices, to.Index, indices);
			MarkDirty(DirtyAttributes, to.Attribute, records);
			AttributeRowsDirty = AttributeRowsDirty || records != 0;
			Dirty = true;
			const auto move = [&](MeshRange &range) {
				range.FirstIndex = static_cast<uint32_t>(range.FirstIndex - from.Index + to.Index);
				range.VertexOffset = static_cast<int32_t>(to.Vertex);
			};
			move(entry.Whole);
			for (MeshRange &run : entry.Runs)
				move(run);
			for (MeshCluster &cluster : entry.Clusters)
				move(cluster.Range);
			entry.AttributeFirst = static_cast<uint32_t>(to.Attribute);
			held->second.Holders--;
		} else {
			Shared.erase(held);
		}
		entry.Content = 0;
		return true;
	}

	std::vector<uint32_t> MeshTable::BuildAttributeHeader() const {
		std::vector<const MeshEntry *> carrying;
		for (const auto &[key, entry] : Entries)
			if (entry.AttributeMask != 0 && !entry.Packed) carrying.push_back(&entry);
		std::sort(carrying.begin(), carrying.end(), [](const MeshEntry *left, const MeshEntry *right) {
			return left->Whole.VertexOffset < right->Whole.VertexOffset;
		});
		// Entries that share a run share its row.
		carrying.erase(
			std::unique(
				carrying.begin(),
				carrying.end(),
				[](const MeshEntry *left, const MeshEntry *right) {
					return left->Whole.VertexOffset == right->Whole.VertexOffset;
				}
			),
			carrying.end()
		);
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

	size_t MeshTable::DropOwner(core::Name owner) {
		if (!owner.IsValid()) return 0;
		++ContentRevision;
		return std::erase_if(Entries, [&](const auto &pair) {
			if (uint32_t(pair.first >> 32) != owner.Id()) return false;
			ReleaseRun(pair.second);
			return true;
		});
	}

	bool MeshTable::Drop(const core::Name &name, core::Name owner) {
		if (!name.IsValid()) return false;
		const auto found = Entries.find(MeshKey(name, owner));
		if (found == Entries.end()) return false;
		ReleaseRun(found->second);
		Entries.erase(found);
		++ContentRevision;
		return true;
	}

}
