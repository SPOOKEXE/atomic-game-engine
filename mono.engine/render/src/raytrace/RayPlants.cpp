// The plants of a view's `FoliageField`s as a thinned `RayScene` holds them.
//
// A forest is far more leaves than a tree of boxes should hold, so no ray meets
// one. Each batch is a box of haze instead: as much leaf in a cubic metre as its
// plants have, in their average colour, so a ray gets as far through it as one
// gets through the plants on average.

#include "RayMesh.hpp"
#include "RayScene.hpp"
#include "RendererState.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <span>
#include <vector>

namespace engine::render {
	namespace {
		// Batches one scene holds; the rest are left out.
		constexpr size_t MOST_PLANT_BOXES = 16384;
		// Plants whose tint and scale stand for a batch's.
		constexpr size_t PLANTS_ASKED = 256;

		uint64_t MixPlants(uint64_t hash, uint64_t value) {
			return (std::rotl(hash, 27) ^ value) * 0x9E3779B97F4A7C15ull;
		}
		uint64_t BitsOf(float a, float b) {
			return uint64_t(std::bit_cast<uint32_t>(a)) << 32 | std::bit_cast<uint32_t>(b);
		}

		// The shadow of a mesh in square metres, on average over the three axes, where a
		// triangle of run `n` lets `1 - solid[n]` of the light through. Looked at along
		// each axis at the middles of a grid.
		float ShadeOf(
			const GeometryMesh &mesh,
			std::span<const glm::vec4> solid,
			const glm::vec3 &low,
			const glm::vec3 &high
		) {
			constexpr int CELLS = 64;
			std::vector<float> left(CELLS * CELLS);
			float shade = 0.0f;
			for (int axis = 0; axis < 3; ++axis) {
				const int u = (axis + 1) % 3, v = (axis + 2) % 3;
				const glm::vec2 from(low[u], low[v]);
				const glm::vec2 cell = glm::vec2(high[u] - low[u], high[v] - low[v]) / float(CELLS);
				if (cell.x <= 0.0f || cell.y <= 0.0f) continue;
				std::ranges::fill(left, 1.0f);
				for (size_t triangle = 0; triangle < mesh.Indices.size() / 3; ++triangle) {
					std::array<glm::vec2, 3> corners;
					for (size_t corner = 0; corner < 3; ++corner) {
						const glm::vec3 &at = mesh.Positions[mesh.Indices[triangle * 3 + corner]];
						corners[corner] = (glm::vec2(at[u], at[v]) - from) / cell - 0.5f;
					}
					const auto across = [](glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; };
					const float area = across(corners[1] - corners[0], corners[2] - corners[0]);
					if (area == 0.0f || !std::isfinite(area)) continue;
					const glm::vec2 least = glm::min(corners[0], glm::min(corners[1], corners[2]));
					const glm::vec2 most = glm::max(corners[0], glm::max(corners[1], corners[2]));
					const uint32_t run = mesh.Runs.empty() ? 0 : mesh.Runs[triangle];
					const float passes =
						1.0f - std::clamp(solid[std::min<size_t>(run, solid.size() - 1)].a, 0.0f, 1.0f);
					for (int y = std::max(int(std::ceil(least.y)), 0); y <= std::min(int(most.y), CELLS - 1);
						 ++y)
						for (int x = std::max(int(std::ceil(least.x)), 0);
							 x <= std::min(int(most.x), CELLS - 1);
							 ++x) {
							const glm::vec2 at{float(x), float(y)};
							bool inside = true;
							for (size_t corner = 0; corner < 3; ++corner) {
								const glm::vec2 a = corners[corner], b = corners[(corner + 1) % 3];
								inside = inside && across(b - a, at - a) * area >= 0.0f;
							}
							if (inside) left[size_t(y * CELLS + x)] *= passes;
						}
				}
				float dark = 0.0f;
				for (const float light : left)
					dark += 1.0f - light;
				shade += dark * cell.x * cell.y / 3.0f;
			}
			return shade;
		}

		GeometryMesh UnitBox() {
			GeometryMesh box;
			for (int corner = 0; corner < 8; ++corner)
				box.Positions.emplace_back(
					(corner & 1) != 0 ? 0.5f : -0.5f,
					(corner & 2) != 0 ? 0.5f : -0.5f,
					(corner & 4) != 0 ? 0.5f : -0.5f
				);
			box.Indices = {0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4,
						   2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5};
			return box;
		}
	}

	uint64_t RayScene::PlantStamp(
		RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species
	) const {
		const core::Name name = species.Meshes[0];
		if (!name.IsValid()) return 0;
		const core::Name content = view.ContentOwnerOf(view.WorldName);
		const core::Name owner = state.ViewMeshOwner(name, content, view.WorldName);
		if (!state.Meshes.Has(name, owner)) return 0;
		const MeshEntry &entry = state.Meshes.Resolve(name, owner);
		uint64_t stamp = MixPlants(1, entry.Revision);
		for (const core::Name &texture : entry.Textures)
			if (texture.IsValid())
				stamp = MixPlants(
					stamp,
					state.Textures.RevisionOf(
						texture,
						state.TextureContentOwnerWithFallback(texture, owner, view.WorldName, view.WorldName)
					)
				);
		// Never zero, which is a species whose mesh is not here.
		return stamp | 1;
	}

	// What one plant of scale one is to a ray, off its finest mesh.
	const RayScene::PlantLook *
	RayScene::PlantOf(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species) {
		const core::Name name = species.Meshes[0];
		if (!name.IsValid()) return nullptr;
		const core::Name owner =
			state.ViewMeshOwner(name, view.ContentOwnerOf(view.WorldName), view.WorldName);
		if (!state.Meshes.Has(name, owner)) return nullptr;
		const MeshEntry &entry = state.Meshes.Resolve(name, owner);
		PlantLook &look = PlantLooks[{name.Id(), owner.Id()}];
		if (look.Walk == PlantCount) return &look;
		const uint64_t stamp = PlantStamp(state, view, species);
		if (look.Stamp == stamp) {
			look.Walk = PlantCount;
			return &look;
		}
		look = {.Revision = entry.Revision, .Stamp = stamp, .Walk = PlantCount};
		GeometryMesh mesh;
		if (!ReadMesh(state.Meshes, entry, mesh)) return &look;

		std::vector<glm::vec4> means(std::max<size_t>(entry.Runs.size(), 1), glm::vec4(1.0f));
		for (size_t run = 0; run < std::min(means.size(), entry.Textures.size()); ++run) {
			const auto &tint = entry.Colours[run];
			means[run] = {tint[0], tint[1], tint[2], tint[3]};
			if (entry.Textures[run].IsValid())
				means[run] *= MeanOf(state, {entry.Textures[run], owner, view.WorldName, view.WorldName})
								  .value_or(glm::vec4(0.3f, 0.4f, 0.2f, 0.5f));
		}
		// Channel zero paints a plant by its vertices.
		const std::span<const float> painted = (entry.AttributeMask & 1u) != 0
												   ? state.Meshes.AttributeValuesOf(entry)
												   : std::span<const float>();
		glm::vec3 low(std::numeric_limits<float>::max()), high(-low), colour(0.0f);
		double leaf = 0.0;
		for (size_t triangle = 0; triangle < mesh.Indices.size() / 3; ++triangle) {
			const uint32_t *corners = &mesh.Indices[triangle * 3];
			const glm::vec3 a = mesh.Positions[corners[0]], b = mesh.Positions[corners[1]],
							c = mesh.Positions[corners[2]];
			low = glm::min(low, glm::min(a, glm::min(b, c)));
			high = glm::max(high, glm::max(a, glm::max(b, c)));
			const uint32_t run = mesh.Runs.empty() ? 0 : mesh.Runs[triangle];
			const glm::vec4 mean = means[std::min<size_t>(run, means.size() - 1)];
			const float area = 0.5f * glm::length(glm::cross(b - a, c - a)) * std::clamp(mean.a, 0.0f, 1.0f);
			if (!std::isfinite(area)) continue;
			glm::vec3 paint(1.0f);
			if (const size_t first = size_t(corners[0]) * 16; first + 3 <= painted.size())
				paint = {painted[first], painted[first + 1], painted[first + 2]};
			leaf += area;
			colour += glm::vec3(mean) * paint * area;
		}
		if (leaf <= 0.0) return &look;
		look.Low = low;
		look.High = high;
		look.Colour = glm::clamp(colour / float(leaf), glm::vec3(0.0f), glm::vec3(1.0f));
		look.Shade = ShadeOf(mesh, means, low, high);
		return &look;
	}

	void RayScene::SyncPlants(RendererAccess::Impl &state, const View &view) {
		std::erase_if(PlantRowsFreed, [&](const std::pair<uint32_t, uint64_t> &row) {
			if (row.second > Geometry.MadeMoves()) return false;
			Materials[row.first] = {};
			MaterialRanges.Release(row.first, 1);
			return true;
		});
		uint64_t signature = view.Foliage.empty() ? 1 : 2;
		for (const FoliageFieldView &field : view.Foliage) {
			signature = MixPlants(MixPlants(signature, field.Source.Id), field.Revision);
			signature = MixPlants(signature, BitsOf(field.Frame.Position.X, field.Frame.Position.Y));
			signature = MixPlants(signature, BitsOf(field.Frame.Position.Z, field.Frame.QuaternionW));
			signature = MixPlants(signature, BitsOf(field.Frame.QuaternionX, field.Frame.QuaternionY));
			signature = MixPlants(signature, BitsOf(field.Frame.QuaternionZ, 0.0f));
		}
		if (!view.Foliage.empty()) {
			// Content arrives all the time while a world streams in, and next to none of it
			// is on a plant.
			if (signature != PlantFields || state.ResourceEpoch != PlantEpoch) {
				PlantFields = signature;
				PlantEpoch = state.ResourceEpoch;
				PlantStamps = 0;
				for (const FoliageFieldView &field : view.Foliage)
					for (const scene::FoliageSpecies &species : field.Species)
						PlantStamps = MixPlants(PlantStamps, PlantStamp(state, view, species));
			}
			signature = MixPlants(signature, PlantStamps);
		}
		if (signature == PlantSignature) return;
		ENGINE_PROFILE_CAT("ray scene plants", core::ProfileCategory::Render);
		PlantSignature = signature;
		if (PlantBox == NO_GEOMETRY) PlantBox = Geometry.AddMesh(UnitBox());

		++PlantCount;
		++Done.Plants;
		for (const FoliageFieldView &field : view.Foliage) {
			for (size_t index = 0; index < field.Batches.size(); ++index) {
				const scene::FoliageBatch &batch = field.Batches[index];
				const scene::FoliageSpecies &species = field.Species[field.SpeciesOf[index]];
				if (batch.Count() == 0) continue;
				const PlantLook *look = PlantOf(state, view, species);
				if (look == nullptr || look->Shade <= 0.0f) continue;

				// Every so many plants, for their tint and the square of their scale.
				const size_t step = (batch.Count() + PLANTS_ASKED - 1) / PLANTS_ASKED;
				glm::vec3 tint(0.0f);
				float squares = 0.0f, asked = 0.0f;
				for (size_t plant = 0; plant < batch.Count(); plant += step) {
					const scene::FoliageInstance &one = (*batch.Instances)[plant];
					tint += glm::vec3(one.Tint & 255u, one.Tint >> 8 & 255u, one.Tint >> 16 & 255u) / 255.0f;
					squares += one.Scale * one.Scale;
					asked += 1.0f;
				}
				const float largest = std::max(batch.LargestScale, 0.0f);
				const float reach =
					std::max({-look->Low.x, look->High.x, -look->Low.z, look->High.z}) * largest;
				const glm::vec3 low = glm::vec3(batch.Minimum.X, batch.Minimum.Y, batch.Minimum.Z) +
									  glm::vec3(-reach, std::min(look->Low.y, 0.0f) * largest, -reach);
				const glm::vec3 high = glm::vec3(batch.Maximum.X, batch.Maximum.Y, batch.Maximum.Z) +
									   glm::vec3(reach, std::max(look->High.y, 0.01f) * largest, reach);
				const glm::vec3 size = glm::max(high - low, glm::vec3(0.01f)), centre = (low + high) * 0.5f;
				const float shade = look->Shade * squares / asked * float(batch.Count());

				const std::pair<uint64_t, uint64_t> key{field.Source.Id, index};
				auto held = Plants.find(key);
				if (held == Plants.end()) {
					if (Plants.size() == MOST_PLANT_BOXES) continue;
					held = Plants.emplace(key, HeldPlants{}).first;
					held->second.Row = MaterialRanges.Claim(1);
					if (Materials.size() < MaterialRanges.End()) Materials.resize(MaterialRanges.End());
				}
				held->second.LastSeen = PlantCount;

				RayMaterial material;
				material.Flags = ray_material::HAZE;
				material.Base = glm::vec4(look->Colour * tint / asked, 1.0f);
				// Leaf a cubic metre, where a cutout has its cutoff.
				material.Cutoff = shade / (size.x * size.y * size.z);
				material.Specular = 0.0f;
				Materials[held->second.Row] = material;
				MaterialsDirty = true;

				GeometryInstance placed;
				placed.Mesh = PlantBox;
				placed.Frame = field.Frame * core::CFrame(core::Vector3(centre.x, centre.y, centre.z));
				placed.Scale = size;
				placed.FirstMaterial = held->second.Row;
				placed.Mask = ray_mask::BOUNCE_BLENDED | (species.CastShadow ? ray_mask::SHADOW_BLENDED : 0u);
				if (held->second.Slot == NO_GEOMETRY)
					held->second.Slot = Geometry.AddInstance(placed);
				else
					Geometry.SetInstance(held->second.Slot, placed);
			}
		}
		std::erase_if(Plants, [&](const auto &entry) {
			const HeldPlants &held = entry.second;
			if (held.LastSeen == PlantCount) return false;
			if (held.Slot != NO_GEOMETRY) Geometry.RemoveInstance(held.Slot);
			PlantRowsFreed.emplace_back(held.Row, Geometry.AskedMoves() + 1);
			return true;
		});
		Named.reset();
	}
}
