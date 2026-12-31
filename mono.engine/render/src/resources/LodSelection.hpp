#pragma once

// Host data for one GPU-selected mesh or billboard LOD choice.
//
// Each level is packed against its own mesh bounds before upload. Its immutable
// mesh clusters become indirect commands, then the compute pass chooses one
// resident level and enables only that level's cluster commands. A final
// authored billboard uses a camera-facing quad and its own texture. The result
// remains on the device, so meshes with different authored centres and extents
// still fill the same scene Bounds without a CPU readback.

#include "presentation/InstancePacking.hpp"

#include <engine/render/resources/MeshTable.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <type_traits>
#include <vector>

namespace engine::render {

	inline constexpr uint32_t NO_LOD_DRAW = std::numeric_limits<uint32_t>::max();

	// std430 input consumed by lod-select.comp.
	struct alignas(16) GpuLodSelection {
		glm::vec4 CentreTarget;
		glm::vec4 ExtentLevels;
		// w: 1 for a row that is drawn wherever it stands, not for the camera alone.
		glm::vec4 MinimumDistances;
		glm::uvec4 Triangles;
		glm::uvec4 FirstArguments;
		glm::uvec4 ArgumentCounts;
	};

	static_assert(std::is_standard_layout_v<GpuLodSelection>);
	static_assert(sizeof(GpuLodSelection) == 96);
	static_assert(offsetof(GpuLodSelection, CentreTarget) == 0);
	static_assert(offsetof(GpuLodSelection, ExtentLevels) == 16);
	static_assert(offsetof(GpuLodSelection, MinimumDistances) == 32);
	static_assert(offsetof(GpuLodSelection, Triangles) == 48);
	static_assert(offsetof(GpuLodSelection, FirstArguments) == 64);
	static_assert(offsetof(GpuLodSelection, ArgumentCounts) == 80);

	// std430 cluster page consumed by lod-select.comp. Centre and extent are
	// already transformed into world space because the selection pass has no
	// access to the graphics instance buffer.
	struct alignas(16) GpuLodCluster {
		// w: the surface, 0 for a range that has no box of its own to be hidden by.
		glm::vec4 CentreArea;
		glm::vec4 ExtentLevel;
		glm::uvec4 Draw;
	};

	static_assert(sizeof(GpuLodCluster) == 48);

	// A selected level owns every visible cluster. Surface metrics choose the
	// level as a whole, because cluster pages have no parent coverage mapping.
	inline bool
	ClusterVisibleAtSelectedLevel(uint32_t selectedLevel, uint32_t clusterLevel, float projectedArea) {
		return selectedLevel == clusterLevel && projectedArea > 0.0f && !std::isnan(projectedArea);
	}

	// Mirrors lod-select.comp for the CPU frame statistics. The device still owns
	// command visibility. This only chooses the page whose submitted triangles
	// the diagnostics report, avoiding a GPU-to-CPU readback just for a counter.
	inline float ProjectedLodArea(
		const GpuLodSelection &selection, const glm::mat4 &viewProjection, uint32_t width, uint32_t height
	) {
		glm::vec2 low{1.0f};
		glm::vec2 high{-1.0f};
		for (uint32_t corner = 0; corner < 8; ++corner) {
			const glm::vec3 signs{
				(corner & 1u) != 0 ? 1.0f : -1.0f,
				(corner & 2u) != 0 ? 1.0f : -1.0f,
				(corner & 4u) != 0 ? 1.0f : -1.0f,
			};
			const glm::vec3 point =
				glm::vec3(selection.CentreTarget) + glm::vec3(selection.ExtentLevels) * signs;
			const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
			if (clip.w <= 1e-4f) {
				return std::numeric_limits<float>::max();
			}
			const glm::vec2 ndc = glm::clamp(glm::vec2(clip) / clip.w, glm::vec2(-1.0f), glm::vec2(1.0f));
			low = glm::min(low, ndc);
			high = glm::max(high, ndc);
		}
		const glm::vec2 pixels = glm::max(high - low, glm::vec2(0.0f)) *
								 glm::vec2(static_cast<float>(width), static_cast<float>(height)) * 0.5f;
		return pixels.x * pixels.y;
	}

	// Applies area selection first, then the optional distance floor. Distance
	// bands are a minimum coarse level, so the two answers combine with max.
	inline uint8_t SelectAuthoredLodLevel(
		const GpuLodSelection &selection,
		const glm::mat4 &viewProjection,
		core::Vector3 eye,
		std::array<float, 3> minimumDistances,
		uint32_t width,
		uint32_t height,
		float distanceScale = 1.0f
	) {
		const uint32_t levelCount = std::clamp(
			static_cast<uint32_t>(selection.ExtentLevels.w), 1u, static_cast<uint32_t>(scene::LOD_LEVELS)
		);
		const float area = ProjectedLodArea(selection, viewProjection, width, height);
		uint32_t chosen = 0;
		if (area > 0.0f && !std::isnan(area)) {
			chosen = levelCount - 1;
			for (uint32_t level = 0; level < levelCount; ++level) {
				const uint32_t triangles = selection.Triangles[level];
				if (triangles != 0 && area / static_cast<float>(triangles) >= selection.CentreTarget.w) {
					chosen = level;
					break;
				}
			}
		}
		const bool validOverride =
			selection.MinimumDistances.x > 0.0f && std::isfinite(selection.MinimumDistances.x) &&
			std::isfinite(selection.MinimumDistances.y) && std::isfinite(selection.MinimumDistances.z) &&
			selection.MinimumDistances.x < selection.MinimumDistances.y &&
			selection.MinimumDistances.y < selection.MinimumDistances.z;
		if (validOverride) {
			minimumDistances = {
				selection.MinimumDistances.x,
				selection.MinimumDistances.y,
				selection.MinimumDistances.z,
			};
		}
		const bool validDistances =
			minimumDistances[0] > 0.0f && std::isfinite(minimumDistances[0]) &&
			std::isfinite(minimumDistances[1]) && std::isfinite(minimumDistances[2]) &&
			minimumDistances[0] < minimumDistances[1] && minimumDistances[1] < minimumDistances[2];
		if (!validDistances) {
			return static_cast<uint8_t>(chosen);
		}
		const float distance =
			glm::length(glm::vec3(selection.CentreTarget) - glm::vec3(eye.X, eye.Y, eye.Z)) * distanceScale;
		uint32_t floor = 0;
		if (distance >= minimumDistances[0]) floor = 1;
		if (distance >= minimumDistances[1]) floor = 2;
		if (distance >= minimumDistances[2]) floor = 3;
		return static_cast<uint8_t>(std::max(chosen, std::min(floor, levelCount - 1)));
	}

	struct LodDrawLevel {
		const MeshEntry *Mesh = nullptr;
		uint32_t FirstArgument = 0;
		uint32_t ArgumentCount = 0;
		uint32_t Row = 0;
		core::Name Texture;
		// Whether it is the picture that turns to the eye, not a mesh turned with the part.
		bool Billboard = false;
	};

	struct LodDrawRange {
		MeshRange Range;
		uint32_t Material = std::numeric_limits<uint32_t>::max();
	};

	struct LodDraw {
		uint32_t Slot = 0;
		uint8_t LevelCount = 0;
		std::array<LodDrawLevel, scene::LOD_LEVELS> Levels{};
	};

	struct LodPlan {
		std::vector<GpuLodSelection> Selections;
		std::vector<GpuLodCluster> Clusters;
		std::vector<GpuInstance> Instances;
		std::vector<uint32_t> Indices;
		std::vector<uint32_t> SkinOffsets;
		std::vector<SDL_GPUIndexedIndirectDrawCommand> Commands;
		// What each of the commands draws.
		std::vector<LodDrawRange> Ranges;
		std::vector<LodDraw> Draws;
		// Of the ladders it was built from, zero for none. A plan with the key of another one says the
		// same, and a ladder has a page for each of some thousand clusters.
		uint64_t Key = 0;

		void Clear() {
			Key = 0;
			Selections.clear();
			Clusters.clear();
			Instances.clear();
			Indices.clear();
			SkinOffsets.clear();
			Commands.clear();
			Ranges.clear();
			Draws.clear();
		}

		std::span<const LodDrawRange> RangesOf(const LodDrawLevel &level) const {
			return std::span(Ranges).subspan(level.FirstArgument, level.ArgumentCount);
		}
	};

	struct LodTransferLayout {
		uint32_t Selections = 0;
		uint32_t Clusters = 0;
		uint32_t Instances = 0;
		uint32_t Indices = 0;
		uint32_t SkinOffsets = 0;
		uint32_t Arguments = 0;
		uint32_t Bytes = 0;
	};

	inline LodTransferLayout TransferLayoutOf(const LodPlan &plan) {
		LodTransferLayout layout;
		layout.Clusters = static_cast<uint32_t>(plan.Selections.size() * sizeof(GpuLodSelection));
		layout.Instances =
			layout.Clusters + static_cast<uint32_t>(plan.Clusters.size() * sizeof(GpuLodCluster));
		layout.Indices =
			layout.Instances + static_cast<uint32_t>(plan.Instances.size() * sizeof(GpuInstance));
		layout.SkinOffsets = layout.Indices + static_cast<uint32_t>(plan.Indices.size() * sizeof(uint32_t));
		layout.Arguments =
			layout.SkinOffsets + static_cast<uint32_t>(plan.SkinOffsets.size() * sizeof(uint32_t));
		layout.Bytes =
			layout.Arguments +
			static_cast<uint32_t>(plan.Commands.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand));
		return layout;
	}

	// A row and the meshes it is drawn from, before they are in a plan.
	struct LodAsk {
		uint32_t Slot = 0;
		uint32_t LevelCount = 0;
		std::array<const MeshEntry *, scene::LOD_LEVELS> Levels{};
		// What the last level is drawn from in place of its mesh, or null.
		const MeshEntry *Billboard = nullptr;
	};

	// Adds one resolved automatic/custom ladder. The caller resolves only resident meshes and
	// stops at the first missing level, so the GPU never chooses fallback cube
	// geometry for content that is still arriving.
	inline bool AppendAuthoredLod(
		LodPlan &plan,
		uint32_t slot,
		const scene::DrawInstance &instance,
		std::span<const MeshEntry *const> meshes,
		core::Name billboard = {},
		const MeshEntry *billboardMesh = nullptr,
		const scene::DrawInstance *billboardInstance = nullptr
	) {
		const uint32_t levelCount =
			static_cast<uint32_t>(std::min(meshes.size(), static_cast<size_t>(scene::LOD_LEVELS)));
		if (instance.LodStrategyMode == scene::LodStrategy::None || levelCount < 2) {
			return false;
		}

		LodDraw draw;
		draw.Slot = slot;
		draw.LevelCount = static_cast<uint8_t>(levelCount);

		GpuLodSelection selection{};
		const uint32_t selectionIndex = static_cast<uint32_t>(plan.Selections.size());
		selection.CentreTarget = glm::vec4{
			instance.Frame.Position.X,
			instance.Frame.Position.Y,
			instance.Frame.Position.Z,
			instance.LodTargetQuadArea > 0.0f ? instance.LodTargetQuadArea : scene::DEFAULT_TARGET_QUAD_AREA,
		};

		const glm::mat3 rotation{instance.Frame.ToMatrix()};
		const glm::vec3 half{instance.HalfExtent.X, instance.HalfExtent.Y, instance.HalfExtent.Z};
		const glm::vec3 extent =
			glm::abs(rotation[0]) * half.x + glm::abs(rotation[1]) * half.y + glm::abs(rotation[2]) * half.z;
		selection.ExtentLevels = glm::vec4{extent, static_cast<float>(levelCount)};
		selection.MinimumDistances = glm::vec4{
			instance.LodMinimumDistances[0],
			instance.LodMinimumDistances[1],
			instance.LodMinimumDistances[2],
			0.0f,
		};

		for (uint32_t level = 0; level < levelCount; ++level) {
			const bool isBillboard =
				billboard.IsValid() && billboardMesh != nullptr && level == levelCount - 1;
			const MeshEntry &mesh = isBillboard ? *billboardMesh : *meshes[level];
			const scene::DrawInstance &levelInstance =
				isBillboard && billboardInstance != nullptr ? *billboardInstance : instance;
			const glm::mat3 levelRotation{levelInstance.Frame.ToMatrix()};
			const uint32_t row = static_cast<uint32_t>(plan.Instances.size());
			const uint32_t firstArgument = static_cast<uint32_t>(plan.Commands.size());

			plan.Instances.push_back(ToGpu(levelInstance, mesh));
			plan.Indices.push_back(row);
			plan.SkinOffsets.push_back(
				mesh.JointCount != 0 && mesh.JointCount <= instance.SkinCount
					? instance.SkinFirst
					: std::numeric_limits<uint32_t>::max()
			);

			const auto addCommand = [&](const MeshRange &range,
										uint32_t material,
										const MeshCluster *cluster) {
				if (range.IndexCount == 0) {
					return;
				}
				const uint32_t argument = static_cast<uint32_t>(plan.Commands.size());
				plan.Commands.push_back(
					SDL_GPUIndexedIndirectDrawCommand{
						range.IndexCount,
						0,
						range.FirstIndex,
						range.VertexOffset,
						row,
					}
				);
				plan.Ranges.push_back({range, material});
				const glm::vec3 meshExtent{mesh.Extent.X, mesh.Extent.Y, mesh.Extent.Z};
				const glm::vec3 scale = half / glm::max(meshExtent, glm::vec3(1e-6f));
				const glm::vec3 localCentre =
					cluster == nullptr ? glm::vec3(mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z)
									   : glm::vec3(cluster->Centre.X, cluster->Centre.Y, cluster->Centre.Z);
				const glm::vec3 localExtent =
					cluster == nullptr ? meshExtent
									   : glm::vec3(cluster->Extent.X, cluster->Extent.Y, cluster->Extent.Z);
				const glm::vec3 centre =
					glm::vec3(
						instance.Frame.Position.X, instance.Frame.Position.Y, instance.Frame.Position.Z
					) +
					levelRotation *
						((localCentre - glm::vec3(mesh.Centre.X, mesh.Centre.Y, mesh.Centre.Z)) * scale);
				const glm::vec3 clusterExtent =
					glm::abs(levelRotation[0]) * (localExtent.x * std::abs(scale.x)) +
					glm::abs(levelRotation[1]) * (localExtent.y * std::abs(scale.y)) +
					glm::abs(levelRotation[2]) * (localExtent.z * std::abs(scale.z));
				plan.Clusters.push_back({
					{centre, cluster == nullptr ? 0.0f : cluster->SurfaceArea},
					{clusterExtent, static_cast<float>(level)},
					{selectionIndex, level, argument, std::max(range.IndexCount / 3u, 1u)},
				});
			};
			if (mesh.Clusters.empty()) {
				if (mesh.DrawnWhole()) {
					addCommand(mesh.Whole, std::numeric_limits<uint32_t>::max(), nullptr);
				} else {
					for (uint32_t material = 0; material < mesh.Runs.size(); material++) {
						addCommand(mesh.Runs[material], material, nullptr);
					}
				}
			} else {
				for (const MeshCluster &cluster : mesh.Clusters) {
					addCommand(cluster.Range, cluster.Material, &cluster);
				}
			}

			const uint32_t argumentCount = static_cast<uint32_t>(plan.Commands.size()) - firstArgument;
			draw.Levels[level] = {
				&mesh, firstArgument, argumentCount, row, levelInstance.Texture, isBillboard
			};
			selection.Triangles[level] = std::max(mesh.Whole.IndexCount / 3u, 1u);
			selection.FirstArguments[level] = firstArgument;
			selection.ArgumentCounts[level] = argumentCount;
		}

		plan.Selections.push_back(selection);
		plan.Draws.push_back(draw);
		return true;
	}
}
