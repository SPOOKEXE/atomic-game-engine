#include "TerrainSight.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <utility>

namespace engine::render {
	namespace {
		glm::vec3 SightVector(const core::Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}

		// How far a box reaches over the plane it is furthest behind, and the one it is
		// furthest before: below zero is out, and a second value of zero or more is all in.
		std::array<float, 2> Reach(const TerrainSight::Planes &planes, const TerrainSight::Box &box) {
			const glm::vec3 centre = (box[0] + box[1]) * 0.5f, half = (box[1] - box[0]) * 0.5f;
			std::array<float, 2> reach{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
			for (const glm::vec4 &plane : planes) {
				const glm::vec3 normal(plane);
				const float middle = glm::dot(normal, centre) + plane.w;
				const float spread = glm::dot(glm::abs(normal), half);
				reach[0] = std::min(reach[0], middle + spread);
				reach[1] = std::min(reach[1], middle - spread);
				if (reach[0] < 0.0f) break;
			}
			return reach;
		}
	}

	TerrainSight::Planes TerrainSight::PlanesOf(const glm::mat4 &view, bool ends) {
		const glm::mat4 rows = glm::transpose(view);
		Planes planes{
			rows[3] + rows[0],
			rows[3] - rows[0],
			rows[3] + rows[1],
			rows[3] - rows[1],
			rows[2],
			rows[3] - rows[2]
		};
		if (!ends) planes[4] = planes[5] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
		return planes;
	}

	void TerrainSight::Hold(std::span<const Place> places, float voxelSize, bool round) {
		ENGINE_PROFILE_CAT("block terrain chunks", core::ProfileCategory::Render);
		ENGINE_DELTA("render.terrain.sight.block");
		Places.assign(places.begin(), places.end());
		Corners.clear();
		Blocks.clear();
		// Four chunks a side, and all that stand on each other.
		std::unordered_map<uint64_t, uint32_t> found;
		std::vector<uint32_t> blockOf;
		for (const Place &place : Places) {
			// Of round ground four chunks up as well, and every number whole: its places are far
			// from the zero and its levels many. Two blocks under one key would only be a wide one.
			const auto across = [](int32_t low, int32_t high) {
				return uint64_t(uint32_t(low >> 2)) << 32 | uint32_t(high >> 2);
			};
			const uint64_t key =
				round ? scene::TerrainMix(
							across(place.Key.X, place.Key.Z), across(place.Key.Y, place.Key.Level * 4)
						)
					  : uint64_t(uint32_t(place.Key.X >> 2)) << 32 ^
							uint64_t(uint32_t(place.Key.Z >> 2)) << 4 ^ place.Key.Level;
			const auto [at, fresh] = found.emplace(key, uint32_t(Blocks.size()));
			const std::array<double, 3> corner = scene::TerrainChunkCorner(place.Key, voxelSize);
			// More than single precision rounds a corner by, as far as ground is drawn. A wide
			// chunk of a planet is no nearer than its own width, and may be a thousand times that.
			const double rounding =
				round ? std::max(0.05, scene::TerrainCellSize(voxelSize, place.Key.Level) * 1.0e-3) : 0.05;
			const core::Vector3 &low = place.Bounds.Minimum, &high = place.Bounds.Maximum;
			const std::array<double, 3> least{
				corner[0] + low.X - rounding, corner[1] + low.Y - rounding, corner[2] + low.Z - rounding
			};
			const std::array<double, 3> most{
				corner[0] + high.X + rounding, corner[1] + high.Y + rounding, corner[2] + high.Z + rounding
			};
			if (fresh) Blocks.push_back({least, most});
			Block &block = Blocks[at->second];
			for (size_t axis = 0; axis < 3; ++axis) {
				block.Low[axis] = std::min(block.Low[axis], least[axis]);
				block.High[axis] = std::max(block.High[axis], most[axis]);
			}
			++block.Count;
			blockOf.push_back(at->second);
			Corners.push_back(corner);
		}
		uint32_t first = 0;
		for (Block &block : Blocks)
			block.First = std::exchange(first, first + block.Count), block.Count = 0;
		Order.resize(Places.size());
		for (uint32_t index = 0; index < Places.size(); ++index) {
			Block &block = Blocks[blockOf[index]];
			Order[block.First + block.Count++] = index;
		}
	}

	TerrainSight::Box TerrainSight::BoxOf(uint32_t index, const std::array<double, 3> &eye) const {
		const std::array<double, 3> &corner = Corners[index];
		const glm::vec3 low(float(corner[0] - eye[0]), float(corner[1] - eye[1]), float(corner[2] - eye[2]));
		return {
			low + SightVector(Places[index].Bounds.Minimum), low + SightVector(Places[index].Bounds.Maximum)
		};
	}

	uint32_t TerrainSight::See(
		const Planes &planes, const std::array<double, 3> &eye, std::vector<uint32_t> &seen
	) const {
		uint32_t looked = 0;
		for (const Block &block : Blocks) {
			Box box;
			for (int axis = 0; axis < 3; ++axis) {
				box[0][axis] = float(block.Low[axis] - eye[axis]);
				box[1][axis] = float(block.High[axis] - eye[axis]);
			}
			++looked;
			const std::array<float, 2> whole = Reach(planes, box);
			if (whole[0] < 0.0f) continue;
			const std::span<const uint32_t> own = std::span(Order).subspan(block.First, block.Count);
			if (whole[1] >= 0.0f) {
				seen.insert(seen.end(), own.begin(), own.end());
				continue;
			}
			looked += uint32_t(own.size());
			for (const uint32_t index : own)
				if (Reach(planes, BoxOf(index, eye))[0] >= 0.0f) seen.push_back(index);
		}
		return looked;
	}
}
