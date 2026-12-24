
#include "raytrace/GeometryScene.hpp"

#include <engine/core/Profiling.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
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
				const glm::vec3 flat = glm::cross(triangle.B - triangle.A, triangle.C - triangle.A);
				for (size_t corner = 0; corner < 3; ++corner) {
					TracedCorner &out = rows[row * 3 + corner];
					out.TexCoord = shape.TexCoords.empty() ? glm::vec2(0.0f) : shape.TexCoords[index[corner]];
					const glm::vec3 smooth = normals.empty() ? glm::vec3(0.0f) : normals[index[corner]];
					out.Normal = PackNormal(glm::dot(smooth, smooth) > 0.0f ? smooth : flat);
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

	BuiltGeometry BuildGeometry(GeometryMesh mesh) {
		BuiltGeometry built;
		if (!Valid(mesh)) return built;
		built.Shape = std::make_shared<const GeometryMesh>(std::move(mesh));
		const GeometryMesh &shape = *built.Shape;
		BvhBuilder builder;
		builder.Begin(TriangleBoxes(shape, shape.Positions), BVH_LEAF_SIZE);
		for (uint64_t work = std::numeric_limits<uint64_t>::max(); !builder.Step(work);)
			work = std::numeric_limits<uint64_t>::max();
		built.Order = std::make_shared<const std::vector<uint32_t>>(std::move(builder.Order));
		built.Nodes = std::move(builder.Nodes);
		built.Triangles.resize(built.Order->size());
		built.Corners.resize(built.Order->size() * 3);
		WriteRows(
			shape, shape.Positions, shape.Normals, *built.Order, built.Triangles.data(), built.Corners.data()
		);
		built.Cost = BvhCost(built.Nodes);
		return built;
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
			return uint32_t(uint16_t(int16_t(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f))));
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
		mesh.Tree = ClaimTriangles(uint32_t(built.Triangles.size()));
		std::ranges::copy(built.Triangles, TriangleRows.begin() + mesh.Tree.First);
		std::ranges::copy(built.Corners, CornerRows.begin() + ptrdiff_t(mesh.Tree.First) * 3);
		mesh.Nodes = ClaimNodes(built.Nodes);
		Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
		Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
		++CameBuilt;
		return index;
	}

	GeometryRange GeometryScene::ClaimTriangles(uint32_t count) {
		const GeometryRange claimed{TriangleRanges.Claim(count), count};
		if (TriangleRows.size() < TriangleRanges.End()) {
			TriangleRows.resize(TriangleRanges.End());
			CornerRows.resize(size_t(TriangleRanges.End()) * 3);
		}
		return claimed;
	}

	GeometryRange GeometryScene::ClaimNodes(std::span<const BvhNode> nodes) {
		const GeometryRange claimed{NodeRanges.Claim(uint32_t(nodes.size())), uint32_t(nodes.size())};
		if (BottomNodes.size() < NodeRanges.End()) BottomNodes.resize(NodeRanges.End());
		std::ranges::copy(nodes, BottomNodes.begin() + claimed.First);
		return claimed;
	}

	void GeometryScene::Reserve(uint32_t triangles) {
		const size_t rows = size_t(TriangleRanges.End()) + triangles;
		TriangleRows.reserve(rows);
		CornerRows.reserve(rows * 3);
		// A tree has about six nodes for every ten triangles.
		BottomNodes.reserve(size_t(NodeRanges.End()) + size_t(triangles) * 3 / 4);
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
		if (Building == mesh) {
			Building = NO_GEOMETRY;
			BuildingShape.reset();
			BuildingOrder.reset();
			TriangleRanges.Release(BuildingTree.First, BuildingTree.Count);
			BuildingTree = {};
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
		NodeRanges.Release(mesh.Nodes.First, mesh.Nodes.Count);
		TriangleRanges.Release(mesh.Tree.First, mesh.Tree.Count);
		mesh.Nodes = mesh.Tree = {};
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

	void GeometryScene::BeginBuild(uint32_t index) {
		Mesh &mesh = Meshes[index];
		Building = index;
		mesh.BuildQueued = false;
		BuildingShape = mesh.Shape;
		BuildingOrder.reset();
		BuildingTree = {};
		BuildingRow = 0;
		BuildingPosed = !mesh.Positions.empty();

		// The same shape is already built: take its order and boxes.
		const uint32_t twin = std::exchange(mesh.Twin, NO_GEOMETRY);
		if (twin != NO_GEOMETRY && Meshes[twin].Order && Meshes[twin].Built == BuildingShape) {
			const Mesh &other = Meshes[twin];
			BuildingOrder = other.Order;
			const auto first = BottomNodes.begin() + other.Nodes.First;
			BuildingNodes.assign(first, first + other.Nodes.Count);
			BuildingPosed = true;
			return;
		}

		const std::vector<glm::vec3> &corners =
			mesh.Positions.empty() ? BuildingShape->Positions : mesh.Positions;
		MeshBuilder.Begin(TriangleBoxes(*BuildingShape, corners), BVH_LEAF_SIZE);
	}

	void GeometryScene::BuildMeshes(uint64_t work, GeometryUpdate &report) {
		if (Building == NO_GEOMETRY && BuildQueue.empty()) return;
		ENGINE_PROFILE_CAT("ray scene mesh trees", core::ProfileCategory::Render);
		const auto spend = [&work](uint64_t visits) { work -= std::min(work, visits); };
		while (work > 0) {
			if (Building == NO_GEOMETRY) {
				if (BuildQueue.empty()) return;
				const uint32_t mesh = BuildQueue.front();
				BuildQueue.pop_front();
				BeginBuild(mesh);
				spend(BuildingShape->Indices.size() / 3 + 1);
			}
			if (!BuildingOrder) {
				if (!MeshBuilder.Step(work)) return;
				BuildingOrder = std::make_shared<const std::vector<uint32_t>>(std::move(MeshBuilder.Order));
				BuildingNodes = std::move(MeshBuilder.Nodes);
			}
			const uint32_t rows = uint32_t(BuildingOrder->size());
			if (BuildingTree.Count != rows) BuildingTree = ClaimTriangles(rows);
			if (BuildingRow < rows) {
				// A row costs about what four box visits do.
				const uint32_t slice = uint32_t(std::min<uint64_t>(rows - BuildingRow, work / 4 + 1));
				WriteRows(
					*BuildingShape,
					BuildingShape->Positions,
					BuildingShape->Normals,
					std::span(*BuildingOrder).subspan(BuildingRow, slice),
					&TriangleRows[BuildingTree.First + BuildingRow],
					&CornerRows[size_t(BuildingTree.First + BuildingRow) * 3]
				);
				BuildingRow += slice;
				spend(uint64_t(slice) * 4);
				if (BuildingRow < rows) return;
			}
			Publish();
			++report.MeshesBuilt;
		}
	}

	void GeometryScene::Publish() {
		const uint32_t index = std::exchange(Building, NO_GEOMETRY);
		Mesh &mesh = Meshes[index];
		// The shape may have moved on while its tree was being built. With the same
		// triangles the order still serves; otherwise this older shape shows until
		// the next build.
		if (mesh.Shape != BuildingShape && SameTopology(*mesh.Shape, *BuildingShape) &&
			BuildingOrder->size() * 3 == mesh.Shape->Indices.size() && AllFinite(mesh.Shape->Positions)) {
			BuildingShape = mesh.Shape;
			QueuePose(index);
		}
		const bool sameGeometry = mesh.Order && mesh.Built == BuildingShape && !mesh.PoseQueued;
		ReleaseTree(mesh);
		mesh.Built = std::move(BuildingShape);
		mesh.Order = std::move(BuildingOrder);
		mesh.Tree = std::exchange(BuildingTree, {});
		mesh.Nodes = ClaimNodes(BuildingNodes);

		if (mesh.Built != mesh.Shape) {
			QueueBuild(index);
		} else if (mesh.PoseQueued) {
			BuildingPosed = true;
			mesh.PoseQueued = false;
			std::erase(PoseQueue, index);
		}
		if (BuildingPosed || !mesh.Normals.empty()) Refit(mesh);
		Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
		Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
		mesh.BuiltCost = BvhCost(std::span(BottomNodes).subspan(mesh.Nodes.First, mesh.Nodes.Count));
		if (!sameGeometry) {
			Version += mesh.Users.empty() ? 0 : 1;
			++mesh.Revision;
		}
		// Everything placing it points at the new rows straight away: the old ones
		// may belong to another mesh by the end of this update.
		for (const uint32_t slot : mesh.Users)
			Place(slot);
	}

	void GeometryScene::Refit(Mesh &mesh) {
		const bool posed = mesh.Built == mesh.Shape;
		WriteRows(
			*mesh.Built,
			posed && !mesh.Positions.empty() ? mesh.Positions : mesh.Built->Positions,
			posed && !mesh.Normals.empty() ? mesh.Normals : mesh.Built->Normals,
			*mesh.Order,
			TriangleRows.data() + mesh.Tree.First,
			CornerRows.data() + size_t(mesh.Tree.First) * 3
		);
		for (uint32_t step = mesh.Nodes.Count; step-- > 0 && mesh.Tree.Count > 0;) {
			BvhNode &node = BottomNodes[mesh.Nodes.First + step];
			if (node.Count == 0) {
				const BvhNode *children = &BottomNodes[mesh.Nodes.First + node.First];
				Enclose(node, children[0], children[1]);
				continue;
			}
			BvhBox box;
			for (uint32_t item = 0; item < node.Count; ++item) {
				const TracedTriangle &triangle = TriangleRows[mesh.Tree.First + node.First + item];
				box.Grow(triangle.A);
				box.Grow(triangle.B);
				box.Grow(triangle.C);
			}
			node.Minimum = box.Minimum;
			node.Maximum = box.Maximum;
		}
		Note(Changes.Triangles, mesh.Tree.First, mesh.Tree.Count);
		Note(Changes.MeshNodes, mesh.Nodes.First, mesh.Nodes.Count);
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
		Note(Changes.InstanceNodes, part.Leaf, 1);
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

	void GeometryScene::Settle(uint32_t index, const BvhNode &node, uint8_t height) {
		TopNodes[index] = node;
		Heights[index] = height;
		Snug[index] = AreaOf(node);
		if (node.Count == 0)
			Parents[node.First] = Parents[node.First + 1] = index;
		else
			Parts[node.First].Leaf = index;
		Note(Changes.InstanceNodes, index, 1);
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
			Note(Changes.InstanceNodes, node, 1);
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
			Note(Changes.InstanceNodes, index, 1);
			return;
		}
		const uint32_t pair = TopNodes[above].First, other = pair + (index == pair ? 1 : 0);
		Settle(above, BvhNode(TopNodes[other]), Heights[other]);
		TopNodes[pair] = TopNodes[pair + 1] = NOTHING;
		Heights[pair] = Heights[pair + 1] = 0;
		Note(Changes.InstanceNodes, pair, 2);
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
			Note(Changes.InstanceNodes, node, 1);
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
			Note(Changes.InstanceNodes, 0, 1);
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
		Note(Changes.InstanceNodes, 0, uint32_t(TopNodes.size()));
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
			Refit(mesh);
			++mesh.Revision;
			Version += mesh.Users.empty() ? 0 : 1;
			++report.MeshesRefitted;
			for (const uint32_t slot : mesh.Users)
				Place(slot);
			const float cost = BvhCost(std::span(BottomNodes).subspan(mesh.Nodes.First, mesh.Nodes.Count));
			if (cost > mesh.BuiltCost * budget.RebuildCost) QueueBuild(index);
		}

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

		report.PendingMeshes = uint32_t(BuildQueue.size()) + (Building != NO_GEOMETRY ? 1 : 0);
		report.PendingPoses = uint32_t(PoseQueue.size());
		report.PendingInstances = uint32_t(MoveQueue.size() + Unleafed);
		report.PendingLinks = uint32_t(Arrivals.size() + LinkQueue.size());
		return report;
	}

	GeometryChanges GeometryScene::TakeChanges() {
		for (auto *ranges :
			 {&Changes.InstanceNodes, &Changes.Instances, &Changes.MeshNodes, &Changes.Triangles})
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
