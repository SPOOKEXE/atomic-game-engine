
#include "raytrace/GeometryScene.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace engine::render {
	namespace {
		// Where a leaf with nothing placed sits. Boxes there are left out of the
		// ones above, and its row's empty mask stops a ray that gets that far.
		constexpr float NOWHERE = 1e30f;

		// Ranges kept before they are merged, so a scene nobody uploads stays small.
		constexpr size_t MOST_RANGES = 1024;
		// Rows apart at which two ranges are still worth one copy.
		constexpr uint32_t MERGE_GAP = 64;

		// What it costs to write a triangle's rows, in box visits. Copying them costs as much:
		// they are not in the processor's cache, and are sent to the device after.
		constexpr uint64_t WRITE_COST = 4;
		// Box visits between two looks at whether a tree is still wanted, and the most a
		// thread without workers spends on one before it goes on with the frame.
		constexpr uint64_t BUILD_SLICE = 1u << 16;
		// Triangles whose trees are made at a time and wait to be shown, unless one mesh has
		// more: about 150 bytes each.
		constexpr size_t MOST_MAKING = 1u << 20;
		// Box visits worth waking another thread for.
		constexpr uint64_t WORTH_SHARING = 1u << 14;

		// About what a mesh's tree and rows cost.
		uint64_t WorkOf(const GeometryMesh &mesh) {
			const uint64_t triangles = mesh.Indices.size() / 3;
			return triangles * (uint64_t(std::bit_width(triangles)) + WRITE_COST) + 1;
		}

		// Whether the calling thread is the one that runs background tasks.
		bool Alone() {
			return parallel::Jobs::WorkerCount() == 0 || parallel::ForceSerialCompute();
		}

		bool Finite(const glm::vec3 &value) {
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		glm::vec3 ToGlm(const core::Vector3 &value) {
			return {value.X, value.Y, value.Z};
		}

		bool IsNowhere(const BvhNode &node) {
			return node.Minimum.x >= NOWHERE;
		}

		// A node's box around its two children, leaving out empty ones.
		void Enclose(BvhNode &node, const BvhNode &left, const BvhNode &right) {
			if (IsNowhere(left) || IsNowhere(right)) {
				const BvhNode &only = IsNowhere(left) ? right : left;
				node.Minimum = only.Minimum;
				node.Maximum = only.Maximum;
				return;
			}
			node.Minimum = glm::min(left.Minimum, right.Minimum);
			node.Maximum = glm::max(left.Maximum, right.Maximum);
		}

		// A row no ray meets: a leaf of slot zero's, which says nothing is there.
		constexpr BvhNode NOTHING{glm::vec3(NOWHERE), 0, glm::vec3(NOWHERE), 1};

		// A row of the instance tree for rays: up to four nodes in place of a pair, each of the
		// pair that has children giving way to them. The pair of row `row` is the nodes before
		// and at twice its number. Row zero is the root's, or holds the root when that is a leaf.
		WideNode Widen(const std::vector<BvhNode> &nodes, uint32_t row) {
			WideNode wide;
			WideSources sources{NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD, NO_WIDE_CHILD};
			uint32_t count = 0;
			const auto put = [&](uint32_t index) {
				const BvhNode &node = nodes[index];
				if (IsNowhere(node)) return;
				sources[count] = index;
				wide.Words[count++] =
					node.Count > 0 ? node.First | node.Count << WIDE_COUNT_SHIFT : WideRoom(node.First);
			};
			if (row == 0 && nodes[0].Count > 0) {
				put(0);
			} else {
				const uint32_t pair = row == 0 ? nodes[0].First : row * 2 - 1;
				for (uint32_t side = pair; side < pair + 2; ++side) {
					if (nodes[side].Count > 0) {
						put(side);
						continue;
					}
					put(nodes[side].First);
					put(nodes[side].First + 1);
				}
			}
			FitWide(wide, nodes, sources);
			return wide;
		}

		float AreaOf(const BvhNode &node) {
			return IsNowhere(node) ? 0.0f : BvhBox{node.Minimum, node.Maximum}.Area();
		}
		float AreaOf(const BvhNode &one, const BvhNode &two) {
			BvhNode both;
			Enclose(both, one, two);
			return AreaOf(both);
		}
		bool Apart(const BvhNode &one, const BvhNode &two) {
			return glm::any(glm::greaterThan(one.Minimum, two.Maximum)) ||
				   glm::any(glm::greaterThan(two.Minimum, one.Maximum));
		}

		void Merge(std::vector<GeometryRange> &ranges, uint32_t gap) {
			std::sort(ranges.begin(), ranges.end(), [](const GeometryRange &a, const GeometryRange &b) {
				return a.First < b.First;
			});
			size_t kept = 0;
			for (const GeometryRange &range : ranges) {
				if (kept > 0 && range.First <= ranges[kept - 1].First + ranges[kept - 1].Count + gap) {
					GeometryRange &last = ranges[kept - 1];
					last.Count = std::max(last.First + last.Count, range.First + range.Count) - last.First;
				} else {
					ranges[kept++] = range;
				}
			}
			ranges.resize(kept);
		}

		void Note(std::vector<GeometryRange> &ranges, uint32_t first, uint32_t count) {
			if (count == 0) return;
			if (!ranges.empty() && ranges.back().First == first && ranges.back().Count == count) return;
			ranges.push_back({first, count});
			if (ranges.size() < MOST_RANGES) return;
			Merge(ranges, MERGE_GAP);
			// Still many: one copy of everything between costs less than tracking.
			if (ranges.size() > MOST_RANGES / 2)
				ranges = {
					{ranges.front().First, ranges.back().First + ranges.back().Count - ranges.front().First}
				};
		}

		bool SameTopology(const GeometryMesh &a, const GeometryMesh &b) {
			return a.Positions.size() == b.Positions.size() && a.Indices == b.Indices && a.Runs == b.Runs;
		}

		bool AllFinite(std::span<const glm::vec3> points) {
			return std::all_of(points.begin(), points.end(), Finite);
		}

		bool Valid(const GeometryMesh &mesh) {
			const size_t corners = mesh.Positions.size(), indices = mesh.Indices.size();
			if (indices % 3 != 0 || indices / 3 > MAXIMUM_SCENE_TRIANGLES) return false;
			if (!mesh.Normals.empty() && mesh.Normals.size() != corners) return false;
			if (!mesh.TexCoords.empty() && mesh.TexCoords.size() != corners) return false;
			if (!mesh.Runs.empty() && mesh.Runs.size() != indices / 3) return false;
			if (!mesh.Paint.empty() && mesh.Paint.size() != corners) return false;
			return std::all_of(mesh.Indices.begin(), mesh.Indices.end(), [corners](uint32_t index) {
				return index < corners;
			});
		}

		// The box of every triangle, empty for one with a corner that is not finite.
		std::vector<BvhBox> TriangleBoxes(const GeometryMesh &shape, std::span<const glm::vec3> corners) {
			std::vector<BvhBox> boxes(shape.Indices.size() / 3);
			for (size_t triangle = 0; triangle < boxes.size(); ++triangle) {
				BvhBox box;
				bool finite = true;
				for (size_t corner = 0; corner < 3; ++corner) {
					const glm::vec3 &point = corners[shape.Indices[triangle * 3 + corner]];
					finite = finite && Finite(point);
					box.Grow(point);
				}
				if (finite) boxes[triangle] = box;
			}
			return boxes;
		}

		// Writes a run of triangle rows, one for each entry of `order`, and three corners
		// for each of them.
		void WriteRows(
			const GeometryMesh &shape,
			std::span<const glm::vec3> corners,
			std::span<const glm::vec3> normals,
			std::span<const uint32_t> packed,
			std::span<const uint32_t> order,
			TracedTriangle *triangles,
			TracedCorner *rows
		) {
			for (size_t row = 0; row < order.size(); ++row) {
				const uint32_t source = order[row];
				const uint32_t *index = &shape.Indices[size_t(source) * 3];
				TracedTriangle &triangle = triangles[row];
				triangle = {
					corners[index[0]],
					source,
					corners[index[1]],
					shape.Runs.empty() ? 0 : shape.Runs[source],
					corners[index[2]],
					0,
				};
				for (size_t corner = 0; corner < 3; ++corner) {
					TracedCorner &out = rows[row * 3 + corner];
					out.TexCoord = shape.TexCoords.empty() ? glm::vec2(0.0f) : shape.TexCoords[index[corner]];
					const glm::vec3 smooth = normals.empty() ? glm::vec3(0.0f) : normals[index[corner]];
					if (glm::dot(smooth, smooth) > 0.0f)
						out.Normal = packed.empty() ? PackNormal(smooth) : packed[index[corner]];
					else
						out.Normal = PackNormal(glm::cross(triangle.B - triangle.A, triangle.C - triangle.A));
				}
				if (shape.Paint.empty()) continue;
				float leaf = 0.0f;
				for (size_t corner = 0; corner < 3; ++corner) {
					const glm::vec4 &paint = shape.Paint[index[corner]];
					rows[row * 3 + corner].Paint =
						glm::packF3x9_E1x5(glm::clamp(glm::vec3(paint), glm::vec3(0.0f), glm::vec3(64.0f)));
					leaf += std::clamp(paint.w, 0.0f, 1.0f) / 3.0f;
				}
				triangle.Leaf = 1u + uint32_t(leaf * 254.0f + 0.5f);
			}
		}
	}

	namespace {
		// A mesh's tree and rows being made, a piece at a time and on any thread. With
		// `corners` the tree is around those and the rows are left out, as a pose moves them
		// again before they show.
		class TreeWork {
		  public:
			TreeWork(std::shared_ptr<const GeometryMesh> shape, std::vector<glm::vec3> corners)
				: Corners(std::move(corners)) {
				Built.Shape = std::move(shape);
			}

			// Spends about `work` box visits. True when `Built` has everything.
			bool Step(uint64_t work) {
				const GeometryMesh &shape = *Built.Shape;
				if (!Begun) {
					Begun = true;
					Builder.Begin(
						TriangleBoxes(shape, Corners.empty() ? shape.Positions : Corners), BVH_LEAF_SIZE
					);
				}
				if (Built.Order == nullptr) {
					if (!Builder.Step(work)) return false;
					Built.Order = std::make_shared<const std::vector<uint32_t>>(std::move(Builder.Order));
					Built.Nodes = std::move(Builder.Nodes);
					Builder = {};
					if (!Corners.empty()) return true;
					Built.Cost = BvhCost(Built.Nodes);
					Built.Triangles.resize(Built.Order->size());
					Built.Corners.resize(Built.Order->size() * 3);
					Widening.Begin(Built.Nodes);
				}
				if (Corners.empty() && Built.Wide.empty()) {
					if (!Widening.Step(Built.Nodes, work)) return false;
					Built.Wide = std::move(Widening.Nodes);
				}
				const size_t rows = Corners.empty() ? Built.Order->size() : 0;
				const size_t slice = size_t(std::min<uint64_t>(rows - Row, work / WRITE_COST + 1));
				WriteRows(
					shape,
					shape.Positions,
					shape.Normals,
					{},
					std::span(*Built.Order).subspan(Row, slice),
					Built.Triangles.data() + Row,
					Built.Corners.data() + Row * 3
				);
				Row += slice;
				return Row == rows;
			}

			BuiltGeometry Built;

		  private:
			std::vector<glm::vec3> Corners;
			BvhBuilder Builder;
			WideBuilder Widening;
			size_t Row = 0;
			bool Begun = false;
		};

		BuiltGeometry BuildWhole(std::shared_ptr<const GeometryMesh> shape, std::vector<glm::vec3> corners) {
			TreeWork tree(std::move(shape), std::move(corners));
			while (!tree.Step(std::numeric_limits<uint64_t>::max())) {}
			return std::move(tree.Built);
		}
	}

	BuiltGeometry BuildGeometry(GeometryMesh mesh) {
		if (!Valid(mesh)) return {};
		return BuildWhole(std::make_shared<const GeometryMesh>(std::move(mesh)), {});
	}

	uint32_t PackNormal(const glm::vec3 &normal) {
		const glm::vec3 size = glm::abs(normal);
		const float total = size.x + size.y + size.z;
		if (!(total > 0.0f) || !std::isfinite(total)) return 0;
		glm::vec2 folded(normal.x / total, normal.y / total);
		if (normal.z < 0.0f)
			folded = {
				(1.0f - std::abs(folded.y)) * (folded.x >= 0.0f ? 1.0f : -1.0f),
				(1.0f - std::abs(folded.x)) * (folded.y >= 0.0f ? 1.0f : -1.0f),
			};
		const auto quantise = [](float value) {
			const float whole = std::clamp(value, -1.0f, 1.0f) * 32767.0f;
			// `std::lround`, which is a call into the library for each of a frame's normals.
			return uint32_t(uint16_t(int16_t(double(whole) + (whole < 0.0f ? -0.5 : 0.5))));
		};
		return quantise(folded.x) | quantise(folded.y) << 16;
	}

	glm::vec3 UnpackNormal(uint32_t packed) {
		const float x = std::max(float(int16_t(packed & 0xffffu)) / 32767.0f, -1.0f),
					y = std::max(float(int16_t(packed >> 16)) / 32767.0f, -1.0f);
		glm::vec3 normal(x, y, 1.0f - std::abs(x) - std::abs(y));
		const float fold = std::max(-normal.z, 0.0f);
		normal.x += normal.x >= 0.0f ? -fold : fold;
		normal.y += normal.y >= 0.0f ? -fold : fold;
		return glm::normalize(normal);
	}

	bool GeometryInstance::operator==(const GeometryInstance &other) const {
		return Mesh == other.Mesh && Frame.Position == other.Frame.Position &&
			   Frame.QuaternionX == other.Frame.QuaternionX && Frame.QuaternionY == other.Frame.QuaternionY &&
			   Frame.QuaternionZ == other.Frame.QuaternionZ && Frame.QuaternionW == other.Frame.QuaternionW &&
			   Scale == other.Scale && Centre == other.Centre && FirstMaterial == other.FirstMaterial &&
			   Mask == other.Mask && Tint == other.Tint && Early == other.Early;
	}

	uint32_t RowRanges::Claim(uint32_t count) {
		for (auto hole = Free.begin(); hole != Free.end(); ++hole) {
			if (hole->second < count) continue;
			const auto [first, size] = *hole;
			Free.erase(hole);
			if (size > count) Free.emplace(first + count, size - count);
			return first;
		}
		const uint32_t first = High;
		High += count;
		return first;
	}

	void RowRanges::Release(uint32_t first, uint32_t count) {
		if (count == 0) return;
		auto hole = Free.emplace(first, count).first;
		if (const auto next = std::next(hole); next != Free.end() && first + count == next->first) {
			hole->second += next->second;
			Free.erase(next);
		}
		if (hole != Free.begin()) {
			const auto before = std::prev(hole);
			if (before->first + before->second == hole->first) {
				before->second += hole->second;
				Free.erase(hole);
				hole = before;
			}
		}
		if (hole->first + hole->second == High) {
			High = hole->first;
			Free.erase(hole);
		}
	}

	GeometryScene::GeometryScene() {
		SweepInstances();
	}

	// --- Meshes ---------------------------------------------------------------

	uint32_t GeometryScene::Hold(std::shared_ptr<const GeometryMesh> shape) {
		const size_t triangles = shape->Indices.size() / 3;
		if (HeldTriangles + triangles > MAXIMUM_SCENE_TRIANGLES) return NO_GEOMETRY;
		uint32_t index = uint32_t(Meshes.size());
		if (FreeMeshes.empty()) {
			Meshes.emplace_back();
		} else {
			index = FreeMeshes.back();
			FreeMeshes.pop_back();
		}
		Mesh &added = Meshes[index];
		const uint64_t revision = added.Revision;
		added = {};
		added.Used = true;
		added.Revision = revision + 1;
		added.Shape = std::move(shape);
		HeldTriangles += triangles;
		return index;
	}

	uint32_t GeometryScene::AddMesh(GeometryMesh mesh) {
		if (!Valid(mesh)) return NO_GEOMETRY;
		const uint32_t index = Hold(std::make_shared<const GeometryMesh>(std::move(mesh)));
		if (index != NO_GEOMETRY) QueueBuild(index);
		return index;
	}

	uint32_t GeometryScene::AddBuilt(BuiltGeometry built) {
		if (built.Shape == nullptr) return NO_GEOMETRY;
		const uint32_t index = Hold(built.Shape);
		if (index == NO_GEOMETRY) return NO_GEOMETRY;
		Mesh &mesh = Meshes[index];
		mesh.Built = std::move(built.Shape);
		mesh.Order = std::move(built.Order);
		mesh.BuiltCost = built.Cost;
		mesh.Tree = {
			TriangleRanges.Claim(uint32_t(built.Triangles.size())), uint32_t(built.Triangles.size())
		};
		HoldRows(mesh.Tree.First + mesh.Tree.Count);
		std::ranges::copy(built.Triangles, TriangleRows.begin() + mesh.Tree.First);
		std::ranges::copy(built.Corners, CornerRows.begin() + ptrdiff_t(mesh.Tree.First) * 3);
		mesh.Nodes = ClaimNodes(built.Nodes);
		std::ranges::copy(built.Wide, WideRows.begin() + mesh.Nodes.First / 2);
		Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
		Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
		++CameBuilt;
		return index;
	}

	void GeometryScene::HoldRows(uint32_t end) {
		if (TriangleRows.size() >= end) return;
		// Room for all that was asked for, before there is much to move.
		if (TriangleRows.capacity() < end && HeldTriangles > TriangleRanges.End())
			Reserve(uint32_t(HeldTriangles + HeldTriangles / 4 - TriangleRanges.End()));
		TriangleRows.resize(end);
		CornerRows.resize(size_t(end) * 3);
	}

	GeometryRange GeometryScene::ClaimNodes(std::span<const BvhNode> nodes) {
		// An even number, so that every tree starts at one and has its `WideNode`s at half of it.
		const uint32_t count = uint32_t(nodes.size());
		const GeometryRange claimed{NodeRanges.Claim(WideRoom(count) * 2), count};
		if (BottomNodes.size() < NodeRanges.End()) {
			BottomNodes.resize(NodeRanges.End());
			WideRows.resize(NodeRanges.End() / 2);
		}
		std::ranges::copy(nodes, BottomNodes.begin() + claimed.First);
		return claimed;
	}

	void GeometryScene::Reserve(uint32_t triangles) {
		const size_t rows = size_t(TriangleRanges.End()) + triangles;
		TriangleRows.reserve(rows);
		CornerRows.reserve(rows * 3);
		// A tree has about six nodes for every ten triangles.
		const size_t nodes = size_t(NodeRanges.End()) + size_t(triangles) * 3 / 4;
		BottomNodes.reserve(nodes);
		WideRows.reserve(nodes / 2);
	}

	uint32_t GeometryScene::AddDeforming(uint32_t source) {
		if (source >= Meshes.size() || !Meshes[source].Used) return NO_GEOMETRY;
		const std::shared_ptr<const GeometryMesh> shape = Meshes[source].Shape;
		const size_t triangles = shape->Indices.size() / 3;
		if (HeldTriangles + triangles > MAXIMUM_SCENE_TRIANGLES) return NO_GEOMETRY;
		const uint32_t index = AddMesh({});
		Meshes[index].Shape = shape;
		Meshes[index].Twin = source;
		HeldTriangles += triangles;
		return index;
	}

	bool GeometryScene::ReplaceMesh(uint32_t mesh, GeometryMesh shape) {
		if (mesh >= Meshes.size() || !Meshes[mesh].Used || !Valid(shape)) return false;
		Mesh &held = Meshes[mesh];
		const size_t before = held.Shape->Indices.size() / 3, after = shape.Indices.size() / 3;
		if (HeldTriangles - before + after > MAXIMUM_SCENE_TRIANGLES) return false;
		HeldTriangles = HeldTriangles - before + after;
		// The tree's order still fits when nothing but the corners changed and no
		// triangle was or is left out.
		const bool moved = held.Order && held.Built == held.Shape && held.Order->size() == after &&
						   SameTopology(*held.Built, shape) && AllFinite(shape.Positions);
		held.Shape = std::make_shared<const GeometryMesh>(std::move(shape));
		held.Positions.clear();
		held.Normals.clear();
		held.Twin = NO_GEOMETRY;
		if (moved) {
			held.Built = held.Shape;
			QueuePose(mesh);
		} else {
			QueueBuild(mesh);
		}
		return true;
	}

	bool
	GeometryScene::Pose(uint32_t mesh, std::vector<glm::vec3> positions, std::vector<glm::vec3> normals) {
		if (mesh >= Meshes.size() || !Meshes[mesh].Used) return false;
		Mesh &held = Meshes[mesh];
		if (positions.size() != held.Shape->Positions.size()) return false;
		if (!normals.empty() && normals.size() != positions.size()) return false;
		if (!AllFinite(positions)) return false;
		const std::vector<glm::vec3> &now = held.Positions.empty() ? held.Shape->Positions : held.Positions;
		if (positions == now && normals == held.Normals) return true;
		held.Positions = std::move(positions);
		held.Normals = std::move(normals);
		QueuePose(mesh);
		return true;
	}

	void GeometryScene::RemoveMesh(uint32_t mesh) {
		if (mesh >= Meshes.size() || !Meshes[mesh].Used) return;
		Mesh &held = Meshes[mesh];
		HeldTriangles -= held.Shape->Indices.size() / 3;
		if (held.UnderWay) {
			const auto making = std::ranges::find(Makings, mesh, &Making::Mesh);
			if (making->Unwanted) making->Unwanted->store(true, std::memory_order_relaxed);
			TriangleRanges.Release(making->Tree.First, making->Tree.Count);
			Makings.erase(making);
		}
		std::erase(BuildQueue, mesh);
		std::erase(PoseQueue, mesh);
		if (held.Order) ++Version;
		ReleaseTree(held);
		// Its rows are free to be reused, so what placed it stops showing now.
		for (const uint32_t slot : held.Users) {
			Parts[slot].Source.Mesh = NO_GEOMETRY;
			Rows[slot].Mask = 0;
			Note(Changes.Instances, slot, 1);
			QueueMove(slot);
		}
		const uint64_t revision = held.Revision;
		held = {};
		held.Revision = revision + 1;
		FreeMeshes.push_back(mesh);
	}

	void GeometryScene::ReleaseTree(Mesh &mesh) {
		NodeRanges.Release(mesh.Nodes.First, WideRoom(mesh.Nodes.Count) * 2);
		TriangleRanges.Release(mesh.Tree.First, mesh.Tree.Count);
		mesh.Nodes = mesh.Tree = {};
		mesh.WideFrom = {};
	}

	void GeometryScene::QueueBuild(uint32_t mesh) {
		if (Meshes[mesh].BuildQueued) return;
		Meshes[mesh].BuildQueued = true;
		BuildQueue.push_back(mesh);
	}

	void GeometryScene::QueuePose(uint32_t mesh) {
		if (Meshes[mesh].PoseQueued) return;
		Meshes[mesh].PoseQueued = true;
		PoseQueue.push_back(mesh);
	}

	GeometryScene::Making GeometryScene::NextBuild() {
		Making making;
		making.Mesh = BuildQueue.front();
		BuildQueue.pop_front();
		Mesh &mesh = Meshes[making.Mesh];
		mesh.BuildQueued = false;
		mesh.UnderWay = true;
		making.Built.Shape = mesh.Shape;
		making.Twin = std::exchange(mesh.Twin, NO_GEOMETRY);
		making.Posed = !mesh.Positions.empty();
		return making;
	}

	void GeometryScene::BuildBehind(Making &making) {
		// The mesh may have another shape or pose by now than when its turn came.
		const Mesh &mesh = Meshes[making.Mesh];
		const bool still = mesh.Shape == making.Built.Shape;
		making.Posed = still && !mesh.Positions.empty();
		making.Unwanted = std::make_shared<std::atomic<bool>>(false);
		making.Arrives = Builds.Start(
			"ray scene mesh tree",
			[shape = making.Built.Shape,
			 corners = still ? mesh.Positions : std::vector<glm::vec3>{},
			 unwanted = making.Unwanted,
			 &over = Builds.CancelFlag()]() mutable -> parallel::Task<BuiltGeometry> {
				TreeWork tree(std::move(shape), std::move(corners));
				while (!tree.Step(BUILD_SLICE)) {
					if (unwanted->load(std::memory_order_relaxed) || over.load(std::memory_order_relaxed))
						co_return BuiltGeometry{};
					// A worker sees one tree through, so that they come in the order asked.
					if (Alone()) co_await parallel::Yield();
				}
				co_return std::move(tree.Built);
			}
		);
	}

	void GeometryScene::BuildNow(uint64_t &work) {
		const size_t first = Makings.size();
		uint64_t sum = 0;
		size_t triangles = 0;
		while (!BuildQueue.empty() && triangles < MOST_MAKING) {
			const Mesh &mesh = Meshes[BuildQueue.front()];
			const uint64_t cost = WorkOf(*mesh.Shape);
			if (mesh.UnderWay || cost > work) break;
			work -= cost;
			sum += cost;
			triangles += mesh.Shape->Indices.size() / 3;
			Makings.push_back(NextBuild());
			Makings.back().Paid = true;
		}
		if (Makings.size() == first) return;
		parallel::Jobs::For(
			Makings.size() - first,
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = first + begin; index < first + end; ++index) {
					Making &making = Makings[index];
					if (making.Twin == NO_GEOMETRY)
						making.Built = BuildWhole(making.Built.Shape, Meshes[making.Mesh].Positions);
				}
			},
			sum < WORTH_SHARING ? std::numeric_limits<size_t>::max() : 2
		);
	}

	bool GeometryScene::Show(Making &making, uint64_t &work) {
		if (making.Arrives) {
			if (!making.Arrives->Ready()) return false;
			making.Built = making.Arrives->Take();
			making.Arrives.reset();
		}
		BuiltGeometry &built = making.Built;
		if (built.Order == nullptr) {
			// The same shape is already built: take its order and boxes.
			const uint32_t twin = std::exchange(making.Twin, NO_GEOMETRY);
			if (twin == NO_GEOMETRY || !Meshes[twin].Order || Meshes[twin].Built != built.Shape) {
				BuildBehind(making);
				return false;
			}
			const Mesh &other = Meshes[twin];
			built.Order = other.Order;
			const auto first = BottomNodes.begin() + other.Nodes.First;
			built.Nodes.assign(first, first + other.Nodes.Count);
			making.Posed = true;
		}
		const uint32_t rows = uint32_t(built.Order->size());
		if (making.Tree.Count != rows) making.Tree = {TriangleRanges.Claim(rows), rows};
		if (!making.Posed) {
			const uint64_t room = making.Paid ? rows : std::max<uint64_t>(work / WRITE_COST, 1);
			const uint32_t slice = uint32_t(std::min<uint64_t>(rows - making.Row, room));
			// Clearing the rows of a large mesh is a long frame by itself, so they come as they
			// are written.
			HoldRows(making.Tree.First + making.Row + slice);
			std::copy_n(
				built.Triangles.begin() + making.Row,
				slice,
				TriangleRows.begin() + ptrdiff_t(making.Tree.First + making.Row)
			);
			std::copy_n(
				built.Corners.begin() + ptrdiff_t(making.Row) * 3,
				size_t(slice) * 3,
				CornerRows.begin() + ptrdiff_t(making.Tree.First + making.Row) * 3
			);
			making.Row += slice;
			if (!making.Paid) work -= std::min(work, slice * WRITE_COST);
			if (making.Row < rows) return false;
		} else {
			HoldRows(making.Tree.First + rows);
			if (!making.Paid) work -= std::min(work, rows * WRITE_COST);
		}
		Publish(making);
		return true;
	}

	void GeometryScene::BuildMeshes(uint64_t work, GeometryUpdate &report) {
		if (Makings.empty() && BuildQueue.empty()) return;
		ENGINE_PROFILE_CAT("ray scene mesh trees", core::ProfileCategory::Render);
		const bool waits = work == std::numeric_limits<uint64_t>::max();
		// With nobody else to build them, about as long as `work` box visits take.
		if (waits)
			Builds.Join();
		else if (Builds.Outstanding() > 0)
			Builds.Poll(std::chrono::nanoseconds(std::min<uint64_t>(work, 1u << 18) * 8));
		while (work > 0 || (!Makings.empty() && Makings.front().Paid)) {
			// What is asked for later is not shown sooner, so it is only worth waiting for when
			// nothing is before it.
			if (Makings.empty()) BuildNow(work);
			if (Makings.empty()) break;
			if (Show(Makings.front(), work)) {
				Makings.pop_front();
				++report.MeshesBuilt;
			} else if (waits) {
				Builds.Join();
			} else {
				break;
			}
		}
		size_t triangles = 0;
		for (const Making &making : Makings)
			triangles += making.Built.Shape ? making.Built.Shape->Indices.size() / 3 : 0;
		while (!BuildQueue.empty() && !Meshes[BuildQueue.front()].UnderWay) {
			const size_t more = Meshes[BuildQueue.front()].Shape->Indices.size() / 3;
			if (!Makings.empty() && (Alone() || triangles + more > MOST_MAKING)) break;
			triangles += more;
			Makings.push_back(NextBuild());
			if (Makings.back().Twin == NO_GEOMETRY) BuildBehind(Makings.back());
		}
	}

	void GeometryScene::Publish(Making &making) {
		const uint32_t index = making.Mesh;
		BuiltGeometry &built = making.Built;
		Mesh &mesh = Meshes[index];
		mesh.UnderWay = false;
		// The shape may have moved on while its tree was being built. With the same
		// triangles the order still serves; otherwise this older shape shows until
		// the next build.
		if (mesh.Shape != built.Shape && SameTopology(*mesh.Shape, *built.Shape) &&
			built.Order->size() * 3 == mesh.Shape->Indices.size() && AllFinite(mesh.Shape->Positions)) {
			built.Shape = mesh.Shape;
			QueuePose(index);
		}
		const bool sameGeometry = mesh.Order && mesh.Built == built.Shape && !mesh.PoseQueued;
		ReleaseTree(mesh);
		mesh.Built = std::move(built.Shape);
		mesh.Order = std::move(built.Order);
		mesh.Tree = std::exchange(making.Tree, {});
		mesh.Nodes = ClaimNodes(built.Nodes);
		mesh.BuiltCost = built.Cost;

		bool posed = making.Posed || !mesh.Normals.empty();
		if (mesh.Built != mesh.Shape) {
			QueueBuild(index);
		} else if (mesh.PoseQueued) {
			posed = true;
			mesh.PoseQueued = false;
			std::erase(PoseQueue, index);
		}
		if (posed)
			mesh.BuiltCost = Refit(mesh);
		else
			std::ranges::copy(built.Wide, WideRows.begin() + mesh.Nodes.First / 2);
		Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
		Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
		if (!sameGeometry) {
			Version += mesh.Users.empty() ? 0 : 1;
			++mesh.Revision;
		}
		// Everything placing it points at the new rows straight away: the old ones
		// may belong to another mesh by the end of this update.
		for (const uint32_t slot : mesh.Users)
			Place(slot);
	}

	float GeometryScene::Refit(Mesh &mesh) {
		const bool posed = mesh.Built == mesh.Shape;
		const std::span<const glm::vec3> positions =
			posed && !mesh.Positions.empty() ? mesh.Positions : mesh.Built->Positions;
		const std::span<const glm::vec3> normals =
			posed && !mesh.Normals.empty() ? mesh.Normals : mesh.Built->Normals;
		const std::span<BvhNode> nodes = std::span(BottomNodes).subspan(mesh.Nodes.First, mesh.Nodes.Count);
		if (mesh.Tree.Count == 0 || nodes.empty()) return 0.0f;
		TracedTriangle *const triangles = TriangleRows.data() + mesh.Tree.First;
		TracedCorner *const corners = CornerRows.data() + size_t(mesh.Tree.First) * 3;
		// A large mesh has more threads than the one that `RefitPoses` gives it.
		constexpr size_t GRAIN = 2048;
		// A corner is in about six triangles, and its normal takes longer than the rest of a row.
		std::vector<uint32_t> packed(normals.size());
		parallel::Jobs::For(
			normals.size(),
			GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index)
					packed[index] = PackNormal(normals[index]);
			},
			GRAIN * 2
		);
		parallel::Jobs::For(
			mesh.Tree.Count,
			GRAIN,
			[&](size_t begin, size_t end) {
				WriteRows(
					*mesh.Built,
					positions,
					normals,
					packed,
					std::span(*mesh.Order).subspan(begin, end - begin),
					triangles + begin,
					corners + begin * 3
				);
			},
			GRAIN * 2
		);
		parallel::Jobs::For(
			nodes.size(),
			GRAIN,
			[&](size_t begin, size_t end) {
				for (BvhNode &node : nodes.subspan(begin, end - begin)) {
					if (node.Count == 0) continue;
					BvhBox box;
					for (const TracedTriangle &triangle : std::span(triangles + node.First, node.Count)) {
						box.Grow(triangle.A);
						box.Grow(triangle.B);
						box.Grow(triangle.C);
					}
					node.Minimum = box.Minimum;
					node.Maximum = box.Maximum;
				}
			},
			GRAIN * 2
		);
		// Children come after their parent, so from the back each finds both of its own done.
		double sum = 0.0;
		for (size_t index = nodes.size(); index-- > 0;) {
			BvhNode &node = nodes[index];
			if (node.Count == 0) Enclose(node, nodes[node.First], nodes[node.First + 1]);
			sum += double(BvhBox{node.Minimum, node.Maximum}.Area()) * std::max(node.Count, 1u);
		}
		WideNode *const wide = WideRows.data() + mesh.Nodes.First / 2;
		if (mesh.WideFrom.empty()) {
			WideBuilder widening;
			widening.Build(nodes);
			std::ranges::copy(widening.Nodes, wide);
			mesh.WideFrom = std::move(widening.Sources);
		} else {
			parallel::Jobs::For(
				mesh.WideFrom.size(),
				GRAIN / 4,
				[&](size_t begin, size_t end) {
					for (size_t index = begin; index < end; ++index)
						FitWide(wide[index], nodes, mesh.WideFrom[index]);
				},
				GRAIN / 2
			);
		}
		const float root = BvhBox{nodes[0].Minimum, nodes[0].Maximum}.Area();
		return root > 0.0f ? float(sum / root) : 0.0f;
	}

	void GeometryScene::RefitPoses(const GeometryBudget &budget, GeometryUpdate &report) {
		if (PoseQueue.empty()) return;
		ENGINE_PROFILE_CAT("ray scene refits", core::ProfileCategory::Render);
		struct Refitted {
			uint32_t Mesh;
			float Cost = 0.0f;
		};
		std::vector<Refitted> chosen;
		uint64_t triangles = 0;
		for (size_t waiting = PoseQueue.size(); waiting > 0; --waiting) {
			const uint32_t index = PoseQueue.front();
			Mesh &mesh = Meshes[index];
			// Waits for its tree: the build reads the pose when it publishes.
			if (!mesh.Order || mesh.Built != mesh.Shape) {
				PoseQueue.pop_front();
				PoseQueue.push_back(index);
				continue;
			}
			if (triangles > 0 && triangles + mesh.Tree.Count > budget.RefitTriangles) break;
			triangles += std::max(mesh.Tree.Count, 1u);
			PoseQueue.pop_front();
			mesh.PoseQueued = false;
			chosen.push_back({index});
		}
		// Each has rows and boxes of its own.
		parallel::Jobs::For(
			chosen.size(),
			1,
			[&](size_t begin, size_t end) {
				for (Refitted &refitted : std::span(chosen).subspan(begin, end - begin))
					refitted.Cost = Refit(Meshes[refitted.Mesh]);
			},
			triangles * WRITE_COST < WORTH_SHARING ? std::numeric_limits<size_t>::max() : 2
		);
		for (const auto &[index, cost] : chosen) {
			Mesh &mesh = Meshes[index];
			Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
			Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
			++mesh.Revision;
			Version += mesh.Users.empty() ? 0 : 1;
			++report.MeshesRefitted;
			report.TrianglesRefitted += mesh.Tree.Count;
			for (const uint32_t slot : mesh.Users)
				Place(slot);
			if (cost > mesh.BuiltCost * budget.RebuildCost) QueueBuild(index);
		}
	}

	// --- Instances ------------------------------------------------------------

	uint32_t GeometryScene::AddInstance(const GeometryInstance &instance) {
		uint32_t slot = uint32_t(Parts.size());
		// One whose last thing still has a leaf would drag that across the world, so it is
		// taken only when there is no other.
		const bool full = slot >= MAXIMUM_SCENE_INSTANCES;
		if (!FreeParts.empty() && (full || Parts[FreeParts.front()].Leaf == NO_GEOMETRY)) {
			slot = FreeParts.front();
			FreeParts.pop_front();
		} else if (!full) {
			Parts.emplace_back();
			Rows.emplace_back();
		} else {
			return NO_GEOMETRY;
		}
		Parts[slot].Used = true;
		Parts[slot].Source = {};
		SetInstance(slot, instance);
		QueueMove(slot);
		return slot;
	}

	void GeometryScene::SetInstance(uint32_t slot, const GeometryInstance &instance) {
		if (slot >= Parts.size() || !Parts[slot].Used || Parts[slot].Source == instance) return;
		Placed &part = Parts[slot];
		if (part.Source.Mesh != instance.Mesh) {
			Detach(slot);
			part.Source.Mesh = instance.Mesh;
			if (instance.Mesh < Meshes.size() && Meshes[instance.Mesh].Used) {
				part.User = uint32_t(Meshes[instance.Mesh].Users.size());
				Meshes[instance.Mesh].Users.push_back(slot);
			} else {
				part.Source.Mesh = NO_GEOMETRY;
			}
		}
		const uint32_t mesh = part.Source.Mesh;
		part.Source = instance;
		part.Source.Mesh = mesh;
		QueueMove(slot);
	}

	void GeometryScene::RemoveInstance(uint32_t slot) {
		if (slot >= Parts.size() || !Parts[slot].Used) return;
		Detach(slot);
		Placed &part = Parts[slot];
		part.Used = false;
		part.Source = {};
		if (Rows[slot].Mask != 0) ++Version;
		Rows[slot].Mask = 0;
		Note(Changes.Instances, slot, 1);
		QueueMove(slot);
		FreeParts.push_back(slot);
	}

	void GeometryScene::Detach(uint32_t slot) {
		const Placed &part = Parts[slot];
		if (part.Source.Mesh == NO_GEOMETRY) return;
		std::vector<uint32_t> &users = Meshes[part.Source.Mesh].Users;
		users[part.User] = users.back();
		Parts[users.back()].User = part.User;
		users.pop_back();
	}

	void GeometryScene::QueueMove(uint32_t slot) {
		if (Parts[slot].MoveQueued) return;
		Parts[slot].MoveQueued = true;
		MoveQueue.push_back(slot);
		++MovesAsked;
	}

	void GeometryScene::Place(uint32_t slot) {
		Placed &part = Parts[slot];
		const GeometryInstance &source = part.Source;
		const Mesh *mesh = source.Mesh == NO_GEOMETRY ? nullptr : &Meshes[source.Mesh];
		TracedInstance row;
		BvhBox box;
		const glm::vec3 position = ToGlm(source.Frame.Position);
		const glm::quat rotation = source.Frame.Rotation();
		const bool placeable = mesh && mesh->Order && mesh->Tree.Count > 0 && Finite(position) &&
							   Finite(source.Scale) && Finite(source.Centre) &&
							   std::isfinite(glm::dot(rotation, rotation)) &&
							   source.Scale.x * source.Scale.y * source.Scale.z != 0.0f;
		if (placeable) {
			const glm::mat3 axes = glm::mat3_cast(rotation);
			for (int axis = 0; axis < 3; ++axis)
				row.Rows[axis] = glm::vec4(axes[axis] / source.Scale[axis], source.Centre[axis]);
			row.Position = position;
			row.FirstNode = mesh->Nodes.First;
			row.FirstTriangle = mesh->Tree.First;
			row.FirstMaterial = source.FirstMaterial;
			row.Mask = source.Mask;
			row.Tint = source.Tint;

			const BvhNode &root = BottomNodes[mesh->Nodes.First];
			const glm::vec3 middle = root.Minimum * 0.5f + root.Maximum * 0.5f;
			const glm::vec3 half = (root.Maximum - root.Minimum) * 0.5f * glm::abs(source.Scale);
			const glm::vec3 centre = position + axes * (source.Scale * (middle - source.Centre));
			const glm::vec3 reach =
				glm::abs(axes[0]) * half.x + glm::abs(axes[1]) * half.y + glm::abs(axes[2]) * half.z;
			// Past the rounding of the placement, so no hit falls outside its box.
			const glm::vec3 pad = (glm::abs(centre) + reach) * 1e-6f + glm::vec3(1e-7f);
			box = {centre - reach - pad, centre + reach + pad};
			if (!Finite(box.Minimum) || !Finite(box.Maximum) || !Finite(glm::vec3(row.Rows[0])) ||
				!Finite(glm::vec3(row.Rows[1])) || !Finite(glm::vec3(row.Rows[2]))) {
				row = {};
				box = {};
			}
		}
		TracedInstance &held = Rows[slot];
		const bool rowChanged = row.Rows[0] != held.Rows[0] || row.Rows[1] != held.Rows[1] ||
								row.Rows[2] != held.Rows[2] || row.Position != held.Position ||
								row.FirstMaterial != held.FirstMaterial || row.Mask != held.Mask ||
								row.Tint != held.Tint;
		if (rowChanged && part.Leaf != NO_GEOMETRY && (row.Mask != 0 || held.Mask != 0)) ++Version;
		held = row;
		Note(Changes.Instances, slot, 1);

		part.Box = box;
		if (part.Leaf == NO_GEOMETRY) return Await(slot);
		if (box.Empty()) {
			// No ray sees the row any more, so the leaf can go whenever there is time for it.
			++Moves;
			return QueueLink(slot);
		}
		BvhNode &leaf = TopNodes[part.Leaf];
		const BvhBox shown = ShownBox(slot);
		if (shown.Minimum == leaf.Minimum && shown.Maximum == leaf.Maximum) return;
		leaf.Minimum = shown.Minimum;
		leaf.Maximum = shown.Maximum;
		Touch(part.Leaf, 1);
		RefitAbove(part.Leaf);
		++Moves;
		if (!IsNowhere(leaf) && Misfit(part.Leaf) != NO_GEOMETRY) QueueLink(slot);
	}

	void GeometryScene::QueueLink(uint32_t slot) {
		if (Parts[slot].LinkQueued) return;
		Parts[slot].LinkQueued = true;
		(Parts[slot].Waits ? Arrivals : LinkQueue).push_back(slot);
	}

	bool GeometryScene::Relink(uint32_t slot) {
		Placed &part = Parts[slot];
		if (part.Leaf != NO_GEOMETRY && part.Box.Empty()) {
			Unhang(part.Leaf);
			return true;
		}
		// A new tree is on its way when there is no room, and has a place for everything.
		if (!HasRoom()) return false;
		if (part.Leaf == NO_GEOMETRY) {
			if (!part.Waits) return false;
			const BvhBox shown = ShownBox(slot);
			Hang({shown.Minimum, slot, shown.Maximum, 1}, 0);
			Await(slot);
			++Moves;
			return true;
		}
		const uint32_t apart = Misfit(part.Leaf);
		if (apart == NO_GEOMETRY || IsNowhere(TopNodes[part.Leaf])) return false;
		const BvhNode moved = TopNodes[apart];
		const uint8_t height = Heights[apart];
		Unhang(apart);
		Hang(moved, height);
		return true;
	}

	bool GeometryScene::Stands(uint32_t slot) const {
		return !Parts[slot].Box.Empty() && (Rows[slot].Mask != 0 || Parts[slot].Source.Early);
	}

	void GeometryScene::Await(uint32_t slot) {
		Placed &part = Parts[slot];
		const bool waits = part.Leaf == NO_GEOMETRY && Stands(slot);
		Unleafed = Unleafed + (waits ? 1 : 0) - (part.Waits ? 1 : 0);
		part.Waits = waits;
		if (waits) QueueLink(slot);
	}

	void GeometryScene::Touch(uint32_t first, uint32_t count) {
		Note(Changes.InstanceNodes, first, count);
		// Past an eighth it takes less time to make every row again than to find which. A tree
		// that is new altogether has no place for what was listed of the one before.
		AllTouched =
			AllTouched || count == TopNodes.size() || (Touched.size() + count) * 8 > TopNodes.size() + 512;
		if (AllTouched) return Touched.clear();
		for (uint32_t index = first; index < first + count; ++index)
			Touched.push_back(index);
	}

	void GeometryScene::WidenInstances() {
		if (Touched.empty() && !AllTouched) return;
		ENGINE_PROFILE_CAT("ray scene wide tree", core::ProfileCategory::Render);
		const uint32_t count = WideRoom(uint32_t(TopNodes.size()));
		TopRows.resize(count);
		if (AllTouched) {
			// Rows a thread takes at a time.
			constexpr size_t SHARE = 1024;
			parallel::Jobs::For(
				count,
				SHARE,
				[&](size_t begin, size_t end) {
					for (size_t row = begin; row < end; ++row)
						TopRows[row] = Widen(TopNodes, uint32_t(row));
				},
				SHARE * 2
			);
			Note(Changes.InstanceRows, 0, count);
		} else {
			// A node is in the row of its pair and in that of the pair above, and near the root in
			// the first.
			const size_t own = Touched.size();
			for (size_t index = 0; index < own; ++index) {
				const uint32_t above = Parents[Touched[index]];
				Touched[index] = WideRoom(Touched[index]);
				if (above != NO_GEOMETRY) Touched.push_back(WideRoom(above));
			}
			Touched.push_back(0);
			std::ranges::sort(Touched);
			Touched.erase(std::ranges::unique(Touched).begin(), Touched.end());
			for (const uint32_t row : Touched) {
				const WideNode made = Widen(TopNodes, row);
				if (std::memcmp(&made, &TopRows[row], sizeof(made)) == 0) continue;
				TopRows[row] = made;
				Note(Changes.InstanceRows, row, 1);
			}
		}
		Touched.clear();
		AllTouched = false;
	}

	void GeometryScene::Settle(uint32_t index, const BvhNode &node, uint8_t height) {
		TopNodes[index] = node;
		Heights[index] = height;
		Snug[index] = AreaOf(node);
		if (node.Count == 0)
			Parents[node.First] = Parents[node.First + 1] = index;
		else
			Parts[node.First].Leaf = index;
		Touch(index, 1);
	}

	void GeometryScene::Lift(uint32_t index) {
		for (uint32_t node = Parents[index]; node != NO_GEOMETRY; node = Parents[node]) {
			const bool turned = Turn(node);
			BvhNode box = TopNodes[node];
			Enclose(box, TopNodes[box.First], TopNodes[box.First + 1]);
			const uint8_t height = uint8_t(1 + std::max(Heights[box.First], Heights[box.First + 1]));
			const bool same = box.Minimum == TopNodes[node].Minimum && box.Maximum == TopNodes[node].Maximum;
			if (same && !turned && height == Heights[node]) return;
			Heights[node] = height;
			Snug[node] = AreaOf(box);
			if (same) continue;
			TopNodes[node] = box;
			Touch(node, 1);
		}
	}

	bool GeometryScene::Turn(uint32_t index) {
		// What a turn must save of the area of the child it changes, to be worth the writes.
		constexpr float WORTH = 0.01f;
		const uint32_t pair = TopNodes[index].First;
		const int whole = 1 + std::max(Heights[pair], Heights[pair + 1]);
		float saved = 0.0f;
		uint32_t down = 0, up = 0, other = 0;
		for (uint32_t side = 0; side < 2; ++side) {
			const uint32_t lone = pair + side, both = pair + 1 - side;
			if (TopNodes[both].Count > 0) continue;
			const float area = AreaOf(TopNodes[both]);
			for (uint32_t rises = TopNodes[both].First; rises < TopNodes[both].First + 2; ++rises) {
				const uint32_t stays = TopNodes[both].First * 2 + 1 - rises;
				const float gain = area - AreaOf(TopNodes[lone], TopNodes[stays]);
				const int under = 1 + std::max(Heights[lone], Heights[stays]);
				if (gain <= std::max(saved, area * WORTH)) continue;
				if (1 + std::max(under, int(Heights[rises])) > whole) continue;
				saved = gain;
				down = lone, up = rises, other = both;
			}
		}
		if (saved <= 0.0f) return false;
		const BvhNode lowered = TopNodes[down];
		const uint8_t height = Heights[down];
		Settle(down, BvhNode(TopNodes[up]), Heights[up]);
		Settle(up, lowered, height);
		BvhNode box = TopNodes[other];
		Enclose(box, TopNodes[box.First], TopNodes[box.First + 1]);
		Settle(other, box, uint8_t(1 + std::max(Heights[box.First], Heights[box.First + 1])));
		return true;
	}

	void GeometryScene::Hang(const BvhNode &node, uint8_t height) {
		// A tree of nothing is a row of no one's.
		if (TopNodes[0].Count > 0 && Parts[TopNodes[0].First].Leaf != 0) return Settle(0, node, height);
		// Down to where a new pair adds the least area, counting what every box above grows by.
		uint32_t at = 0, beside = 0;
		for (uint32_t depth = 0;; ++depth) {
			const BvhNode &here = TopNodes[at];
			if (depth + 1 + std::max(Heights[at], height) <= BVH_MAX_DEPTH) beside = at;
			if (here.Count > 0) break;
			const float whole = AreaOf(here, node), grown = whole - AreaOf(here);
			std::array<float, 2> cost{};
			for (uint32_t side = 0; side < 2; ++side) {
				const BvhNode &child = TopNodes[here.First + side];
				cost[side] = grown + AreaOf(child, node) - (child.Count > 0 ? 0.0f : AreaOf(child));
			}
			if (whole < std::min(cost[0], cost[1])) break;
			at = here.First + (cost[1] < cost[0] ? 1 : 0);
		}
		uint32_t pair = uint32_t(TopNodes.size());
		if (FreePairs.empty()) {
			TopNodes.resize(pair + 2, NOTHING);
			Parents.resize(pair + 2, NO_GEOMETRY);
			Heights.resize(pair + 2, 0);
			Snug.resize(pair + 2, 0.0f);
		} else {
			pair = FreePairs.back();
			FreePairs.pop_back();
		}
		const BvhNode held = TopNodes[beside];
		const uint8_t under = Heights[beside];
		Settle(pair, held, under);
		Settle(pair + 1, node, height);
		BvhNode both;
		both.First = pair;
		Enclose(both, held, node);
		Settle(beside, both, uint8_t(1 + std::max(under, height)));
		Lift(beside);
	}

	void GeometryScene::Unhang(uint32_t index) {
		if (TopNodes[index].Count > 0) Parts[TopNodes[index].First].Leaf = NO_GEOMETRY;
		const uint32_t above = Parents[index];
		if (above == NO_GEOMETRY) {
			TopNodes[index] = NOTHING;
			Heights[index] = 0;
			Touch(index, 1);
			return;
		}
		const uint32_t pair = TopNodes[above].First, other = pair + (index == pair ? 1 : 0);
		Settle(above, BvhNode(TopNodes[other]), Heights[other]);
		TopNodes[pair] = TopNodes[pair + 1] = NOTHING;
		Heights[pair] = Heights[pair + 1] = 0;
		Touch(pair, 2);
		FreePairs.push_back(pair);
		Lift(above);
	}

	uint32_t GeometryScene::Misfit(uint32_t leaf) const {
		// How many times its area a node may grow to by what moves under it, and how far up it
		// is looked for: things that move together stay together.
		constexpr float LOOSE = 2.0f;
		constexpr int LEVELS = 3;
		const float least = AreaOf(TopNodes[leaf]);
		uint32_t node = leaf;
		for (int level = 0; level < LEVELS && Parents[node] != NO_GEOMETRY; ++level) {
			const uint32_t above = Parents[node];
			if (AreaOf(TopNodes[above]) > LOOSE * (Snug[above] + least)) return node;
			node = above;
		}
		return NO_GEOMETRY;
	}

	BvhBox GeometryScene::ShownBox(uint32_t slot) const {
		return Stands(slot) && !Parts[slot].Swept ? Parts[slot].Box
												  : BvhBox{glm::vec3(NOWHERE), glm::vec3(NOWHERE)};
	}

	void GeometryScene::RefitAbove(uint32_t leaf) {
		for (uint32_t node = Parents[leaf]; node != NO_GEOMETRY; node = Parents[node]) {
			BvhNode box = TopNodes[node];
			Enclose(box, TopNodes[box.First], TopNodes[box.First + 1]);
			if (box.Minimum == TopNodes[node].Minimum && box.Maximum == TopNodes[node].Maximum) return;
			TopNodes[node] = box;
			Touch(node, 1);
		}
	}

	void GeometryScene::SweepInstances() {
		if (TopNodes.empty()) {
			TopNodes.push_back(NOTHING);
			Parents = {NO_GEOMETRY};
			Heights = {0};
			Snug = {0.0f};
			if (Rows.empty()) {
				Parts.emplace_back();
				Rows.emplace_back();
				FreeParts.push_back(0);
				Note(Changes.Instances, 0, 1);
			}
			Touch(0, 1);
			return;
		}
		for (uint32_t index = uint32_t(TopNodes.size()); index-- > 0;) {
			BvhNode &node = TopNodes[index];
			if (node.Count == 0) {
				Enclose(node, TopNodes[node.First], TopNodes[node.First + 1]);
				Heights[index] = uint8_t(1 + std::max(Heights[node.First], Heights[node.First + 1]));
				Snug[index] = AreaOf(node);
				continue;
			}
			const BvhBox shown = ShownBox(node.First);
			node.Minimum = shown.Minimum;
			node.Maximum = shown.Maximum;
		}
		Touch(0, uint32_t(TopNodes.size()));
	}

	void GeometryScene::RebuildInstances(uint64_t work, bool worn, GeometryUpdate &report) {
		if (!InstanceBuild && !worn) return;
		ENGINE_PROFILE_CAT("ray scene instance tree", core::ProfileCategory::Render);
		if (!InstanceBuild) {
			std::vector<BvhBox> boxes(Parts.size());
			for (size_t slot = 0; slot < Parts.size(); ++slot)
				boxes[slot] = Parts[slot].Box;
			InstanceBuilder.Begin(std::move(boxes), 1);
			InstanceBuild = true;
			Moves = 0;
		}
		if (!InstanceBuilder.Step(work)) return;
		InstanceBuild = false;
		report.InstanceTreeRebuilt = true;

		// Whatever arrived or jumped while the tree was built goes into it by itself. Its slot
		// may have been another thing's when the build began, somewhere else altogether.
		std::vector<uint32_t> late;
		for (uint32_t slot = 0; slot < Parts.size(); ++slot) {
			if (Parts[slot].Leaf != NO_GEOMETRY) late.push_back(slot);
			Parts[slot].Leaf = NO_GEOMETRY;
		}
		InstanceCost = BvhCost(InstanceBuilder.Nodes);
		const bool empty = InstanceBuilder.Order.empty();
		TopNodes = empty ? std::vector<BvhNode>{} : std::move(InstanceBuilder.Nodes);
		Parents.assign(TopNodes.size(), NO_GEOMETRY);
		Heights.assign(TopNodes.size(), 0);
		Snug.assign(TopNodes.size(), 0.0f);
		FreePairs.clear();
		std::vector<uint32_t> gone;
		for (uint32_t index = 0; index < TopNodes.size(); ++index) {
			BvhNode &node = TopNodes[index];
			if (node.Count == 0) {
				Parents[node.First] = Parents[node.First + 1] = index;
				continue;
			}
			node.First = InstanceBuilder.Order[node.First];
			Parts[node.First].Leaf = index;
			const BvhBox shown = ShownBox(node.First);
			const BvhNode now{shown.Minimum, 0, shown.Maximum, 0};
			if (Parts[node.First].Box.Empty() || (!IsNowhere(now) && Apart(node, now))) gone.push_back(index);
		}
		// Out before the sweep, so that no box reaches for where they are now.
		std::vector<uint32_t> slots;
		for (const uint32_t index : gone)
			slots.push_back(TopNodes[index].First);
		for (const uint32_t slot : slots)
			Parts[slot].Swept = true;
		SweepInstances();
		for (const uint32_t slot : slots) {
			Parts[slot].Swept = false;
			Unhang(Parts[slot].Leaf);
		}
		for (const uint32_t slot : late) {
			const BvhBox shown = ShownBox(slot);
			if (Parts[slot].Leaf != NO_GEOMETRY || !Stands(slot)) continue;
			if (HasRoom()) Hang({shown.Minimum, slot, shown.Maximum, 1}, 0);
		}
		bool arrived = false;
		for (uint32_t slot = 0; slot < Parts.size(); ++slot) {
			arrived = arrived || (Parts[slot].Waits && Parts[slot].Leaf != NO_GEOMETRY);
			Await(slot);
		}
		Version += arrived ? 1 : 0;
	}

	float GeometryScene::InstanceTreeWear() const {
		return InstanceCost > 0.0f ? BvhCost(TopNodes) / InstanceCost : 1.0f;
	}

	GeometryUpdate GeometryScene::Update(const GeometryBudget &budget) {
		ENGINE_PROFILE_CAT("ray scene geometry", core::ProfileCategory::Render);
		GeometryUpdate report;
		report.MeshesBuilt = std::exchange(CameBuilt, 0);
		BuildMeshes(std::max<uint64_t>(budget.MeshWork, 1), report);

		RefitPoses(budget, report);

		for (uint32_t moves = std::max(budget.InstanceMoves, 1u); moves > 0 && !MoveQueue.empty(); --moves) {
			const uint32_t slot = MoveQueue.front();
			MoveQueue.pop_front();
			Parts[slot].MoveQueued = false;
			Place(slot);
			++MovesMade;
			++report.InstancesMoved;
		}

		// Measuring the tree visits all of it, so it waits for enough to have moved.
		bool worn = false;
		if (!InstanceBuild && Moves > 0 && Moves * 8 >= TopNodes.size()) {
			Moves = 0;
			worn = BvhCost(TopNodes) > InstanceCost * budget.RebuildCost;
		}
		// A crowd is quicker built than put in one by one, and still comes in meanwhile. A tree
		// as deep as a ray can follow takes nothing more in.
		worn = worn || Unleafed * 4 > InstanceCount() || LinkQueue.size() * 2 > InstanceCount() ||
			   (Unleafed > 0 && !HasRoom());
		RebuildInstances(std::max<uint64_t>(budget.InstanceWork, 1), worn, report);
		const size_t waited = Unleafed;
		const auto link = [&](std::deque<uint32_t> &queue, uint32_t most) {
			while (report.InstancesLinked < most && !queue.empty()) {
				const uint32_t slot = queue.front();
				queue.pop_front();
				Parts[slot].LinkQueued = false;
				report.InstancesLinked += Relink(slot) ? 1 : 0;
			}
		};
		// What waits to be met goes first. The rest only makes rays slower, and still gets a
		// quarter, or it would pile up for as long as a world streams.
		const uint32_t links = std::max(budget.InstanceLinks, 1u);
		link(Arrivals, links - links / 4);
		link(LinkQueue, links);
		link(Arrivals, links);
		Version += Unleafed < waited ? 1 : 0;
		WidenInstances();

		report.PendingMeshes = uint32_t(BuildQueue.size() + Makings.size());
		report.PendingPoses = uint32_t(PoseQueue.size());
		report.PendingInstances = uint32_t(MoveQueue.size() + Unleafed);
		report.PendingLinks = uint32_t(Arrivals.size() + LinkQueue.size());
		return report;
	}

	GeometryChanges GeometryScene::TakeChanges() {
		// For what `AddBuilt` placed since the last update.
		WidenInstances();
		for (auto *ranges :
			 {&Changes.InstanceNodes,
			  &Changes.InstanceRows,
			  &Changes.Instances,
			  &Changes.MeshNodes,
			  &Changes.Triangles})
			Merge(*ranges, MERGE_GAP);
		return std::exchange(Changes, {});
	}

	std::span<const TracedTriangle> GeometryScene::TrianglesOf(uint32_t mesh) const {
		if (mesh >= Meshes.size()) return {};
		return std::span(TriangleRows).subspan(Meshes[mesh].Tree.First, Meshes[mesh].Tree.Count);
	}

	uint64_t GeometryScene::MeshRevision(uint32_t mesh) const {
		return mesh < Meshes.size() ? Meshes[mesh].Revision : 0;
	}

	bool GeometryScene::MeshReady(uint32_t mesh) const {
		return mesh < Meshes.size() && Meshes[mesh].Order != nullptr;
	}

	bool GeometryScene::InstanceReady(uint32_t slot) const {
		if (slot >= Parts.size() || !Parts[slot].Used) return false;
		const Placed &part = Parts[slot];
		return !part.MoveQueued && !part.Waits;
	}

	// --- Rays -----------------------------------------------------------------

	void GeometryScene::SetCutout(uint32_t material, GeometryCutout cutout) {
		const auto held = Cutouts.find(material);
		if (!cutout.Mask) {
			if (held == Cutouts.end()) return;
			Cutouts.erase(held);
		} else {
			if (held != Cutouts.end() && held->second == cutout) return;
			Cutouts.insert_or_assign(material, std::move(cutout));
		}
		++Version;
	}

	// Whether a ray goes through a cutout here. The four texels are weighed as
	// `ray-scene.glsl` weighs them, so both find the same edge.
	bool GeometryScene::Passes(uint32_t material, uint32_t triangle, float u, float v) const {
		const auto found = Cutouts.find(material);
		if (found == Cutouts.end()) return false;
		const GeometryCutout &cutout = found->second;
		const AlphaMask &mask = *cutout.Mask;
		if (mask.Width == 0 || mask.Alpha.size() < size_t(mask.Width) * mask.Height) return false;
		const TracedCorner *corner = &CornerRows[size_t(triangle) * 3];
		const glm::vec2 coordinate =
			corner[0].TexCoord * (1.0f - u - v) + corner[1].TexCoord * u + corner[2].TexCoord * v;
		const glm::vec2 size(mask.Width, mask.Height);
		const glm::vec2 turned =
			glm::fract(glm::fract(coordinate) * cutout.Cell.x + glm::vec2(cutout.Cell.y, cutout.Cell.z));
		if (!std::isfinite(turned.x + turned.y)) return false;
		const glm::vec2 at = cutout.Pixelated ? turned * size : turned * size - 0.5f;
		const glm::vec2 base = glm::floor(at), part = cutout.Pixelated ? glm::vec2(0.0f) : at - base;
		const auto texel = [&](int x, int y) {
			const uint32_t column = uint32_t(int(base.x) + x + int(mask.Width)) % mask.Width,
						   row = uint32_t(int(base.y) + y + int(mask.Height)) % mask.Height;
			return float(mask.Alpha[size_t(row) * mask.Width + column]) / 255.0f;
		};
		const float alpha = glm::mix(
			glm::mix(texel(0, 0), texel(1, 0), part.x), glm::mix(texel(0, 1), texel(1, 1), part.x), part.y
		);
		return alpha * cutout.Scale < cutout.Cutoff;
	}

	template <bool AnyHit> GeometryHit GeometryScene::Trace(const Ray &ray, uint32_t mask) const {
		GeometryHit best;
		const float length = glm::dot(ray.Direction, ray.Direction);
		if (!Finite(ray.Origin) || !Finite(ray.Direction) || !(length > 0.0f) ||
			!(ray.Minimum <= ray.Maximum))
			return best;
		Ray world = ray;
		const glm::vec3 inverse = InverseDirection(ray.Direction);

		// A subtree waiting its turn, and where the ray enters it.
		struct Pending {
			uint32_t Node;
			float Entry;
		};
		// Visits a tree near child first, skipping what starts past the best hit.
		const auto walk = [](const std::vector<BvhNode> &nodes,
							 uint32_t root,
							 Ray &along,
							 const glm::vec3 &over,
							 auto &&leaf) {
			std::array<Pending, BVH_MAX_DEPTH + 3> stack;
			size_t depth = 0;
			float entry = 0.0f;
			if (!RayBox(along, over, nodes[root].Minimum, nodes[root].Maximum, entry)) return false;
			uint32_t at = root;
			while (true) {
				const BvhNode &node = nodes[at];
				if (node.Count > 0) {
					if (leaf(node)) return true;
				} else {
					const uint32_t left = root + node.First, right = left + 1;
					float leftEntry = 0.0f, rightEntry = 0.0f;
					const bool hitLeft =
						RayBox(along, over, nodes[left].Minimum, nodes[left].Maximum, leftEntry);
					const bool hitRight =
						RayBox(along, over, nodes[right].Minimum, nodes[right].Maximum, rightEntry);
					if (hitLeft && hitRight) {
						const bool leftFirst = leftEntry <= rightEntry;
						stack[depth++] = leftFirst ? Pending{right, rightEntry} : Pending{left, leftEntry};
						at = leftFirst ? left : right;
						continue;
					}
					if (hitLeft || hitRight) {
						at = hitLeft ? left : right;
						continue;
					}
				}
				do {
					if (depth == 0) return false;
					at = stack[--depth].Node;
				} while (stack[depth].Entry * (1.0f - 5e-7f) > along.Maximum);
			}
		};

		walk(TopNodes, 0, world, inverse, [&](const BvhNode &top) {
			const uint32_t slot = top.First;
			const TracedInstance &row = Rows[slot];
			if ((row.Mask & mask) == 0) return false;
			const glm::vec3 offset = world.Origin - row.Position;
			Ray local = world;
			for (int axis = 0; axis < 3; ++axis) {
				const glm::vec4 &turn = row.Rows[axis];
				local.Origin[axis] = turn.x * offset.x + turn.y * offset.y + turn.z * offset.z + turn.w;
				local.Direction[axis] =
					turn.x * ray.Direction.x + turn.y * ray.Direction.y + turn.z * ray.Direction.z;
			}
			const RayShear shear = ShearOf(local.Direction);
			return walk(
				BottomNodes,
				row.FirstNode,
				local,
				InverseDirection(local.Direction),
				[&](const BvhNode &node) {
					for (uint32_t item = 0; item < node.Count; ++item) {
						const uint32_t index = row.FirstTriangle + node.First + item;
						const TracedTriangle &triangle = TriangleRows[index];
						float t = 0.0f, u = 0.0f, v = 0.0f;
						if (!RayTriangle(local, shear, triangle.A, triangle.B, triangle.C, t, u, v)) continue;
						const bool nearer = t < best.Distance ||
											(t == best.Distance &&
											 (!best.Found || slot < best.Instance ||
											  (slot == best.Instance && triangle.Source < best.Triangle)));
						const uint32_t material = row.FirstMaterial + triangle.Run;
						if (!nearer || Passes(material, index, u, v)) continue;
						best = {true, t, slot, triangle.Source, material, u, v, index};
						local.Maximum = world.Maximum = t;
						if constexpr (AnyHit) return true;
					}
					return false;
				}
			);
		});
		return best;
	}

	GeometryHit GeometryScene::Closest(const Ray &ray, uint32_t mask) const {
		return Trace<false>(ray, mask);
	}

	bool GeometryScene::Any(const Ray &ray, uint32_t mask) const {
		return Trace<true>(ray, mask).Found;
	}
}
