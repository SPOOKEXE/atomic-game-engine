// The plants of a view's `FoliageField`s as a `RayScene` holds them.
//
// A forest is far more leaves than a thinned scene's tree of boxes should hold, so
// no ray meets one there. Each batch is a box of haze instead: as much leaf in a
// cubic metre as its plants have, in their average colour, so a ray gets as far
// through it as one gets through the plants on average. What stands below the crowns
// has a box of its own, far thinner and in the colour of the stems. Low plants of a square
// share one, by `MergeLowPlants`.
//
// The reference picture's scene has the plants themselves: one copy of the finest
// mesh of each species, and an instance for each plant.

#include "RayMesh.hpp"
#include "RayScene.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <span>
#include <vector>

namespace engine::render {
	namespace {
		// Batches one scene holds; the rest are left out.
		constexpr size_t MOST_PLANT_BOXES = 16384;
		// Plants whose tint and scale stand for a batch's.
		constexpr size_t PLANTS_ASKED = 256;
		// Plants one scene holds leaf by leaf. The rest of its instances are for parts that
		// arrive later and for haze.
		constexpr size_t MOST_GROWN = MAXIMUM_SCENE_INSTANCES / 4 * 3;
		// Half the side of an even box over how far its inside strays from the middle.
		constexpr float EVEN_REACH = 1.7320508f;
		// What of its surface a thing shows from any one side, on average over all of them:
		// a closed one a quarter, a leaf half.
		constexpr float CLOSED_SHOWS = 0.25f, LEAF_SHOWS = 0.5f;
		// Metres an eye goes before the nearest plants are looked for again.
		constexpr float CHOICE_STEP = 16.0f;
		// How much light `SurfaceTransmission` in surface-planes.glsl sends through a leaf
		// it falls straight on: 0.65 evenly, and 0.45 in a lobe that holds a third of that.
		constexpr float LEAF_PASSES = 0.8f;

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
		const core::Name owner = FoliageMeshOwner(state, view, name);
		if (!state.Meshes.Has(name, owner)) return 0;
		const MeshEntry &entry = state.Meshes.Resolve(name, owner);
		uint64_t stamp = MixPlants(1, entry.Revision);
		for (const core::Name &texture : entry.Textures)
			if (texture.IsValid())
				stamp = MixPlants(
					stamp,
					state.Textures.RevisionOf(texture, FoliageTextureOwner(state, view, texture, owner))
				);
		// Never zero, which is a species whose mesh is not here.
		return stamp | 1;
	}

	// What one plant of scale one is to a ray, off its finest mesh.
	const RayScene::PlantLook *
	RayScene::PlantOf(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species) {
		const core::Name name = species.Meshes[0];
		if (!name.IsValid()) return nullptr;
		const core::Name owner = FoliageMeshOwner(state, view, name);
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
		NarrowSprays(state.Meshes, entry, mesh);

		std::vector<glm::vec4> means(std::max<size_t>(entry.Runs.size(), 1), glm::vec4(1.0f));
		for (size_t run = 0; run < std::min(means.size(), entry.Textures.size()); ++run) {
			const auto &tint = entry.Colours[run];
			means[run] = {tint[0], tint[1], tint[2], tint[3]};
			if (entry.Textures[run].IsValid())
				means[run] *=
					MeanOf(state, {entry.Textures[run], owner, FoliageWorldOf(view).second, view.WorldName})
						.value_or(glm::vec4(0.3f, 0.4f, 0.2f, 0.5f));
		}
		// Channel zero paints a plant by its vertices.
		const std::span<const float> painted = (entry.AttributeMask & 1u) != 0
												   ? state.Meshes.AttributeValuesOf(entry)
												   : std::span<const float>();
		// What is leaf and what is wood, as `ModelOf` reads it.
		const std::span<const float> kinds = (entry.AttributeMask & 2u) != 0
												 ? state.Meshes.AttributeValuesOf(entry)
												 : std::span<const float>();
		struct Piece {
			glm::vec3 Colour;
			float Area, Bottom, Top;
			bool Leaf;
		};
		std::vector<Piece> pieces;
		pieces.reserve(mesh.Indices.size() / 3);
		glm::vec3 low(std::numeric_limits<float>::max()), high(-low), colour(0.0f);
		// Its surface, the part of that which is leaf, and how it lies about the stem.
		float surface = 0.0f, leaf = 0.0f, middle = 0.0f;
		glm::vec3 squares(0.0f);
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
			const size_t kind = size_t(corners[0]) * 16 + 7;
			const Piece piece{
				glm::vec3(mean) * paint,
				area,
				std::min({a.y, b.y, c.y}),
				std::max({a.y, b.y, c.y}),
				kind >= kinds.size() || (kinds[kind] > 0.95f && kinds[kind] < 1.5f)
			};
			pieces.push_back(piece);
			surface += area;
			if (piece.Leaf) leaf += area;
			colour += piece.Colour * area;
			middle += (a.y + b.y + c.y) / 3.0f * area;
			squares += (a * a + b * b + c * c + a * b + b * c + c * a) / 6.0f * area;
		}
		if (surface <= 0.0f) return &look;
		squares /= surface;
		middle /= surface;
		// The box in which its surface would stray as far from the stem and from its own
		// middle if it were even there. One round all of it would be mostly corners.
		look.Reach = EVEN_REACH * std::sqrt((squares.x + squares.z) * 0.5f);
		const float strays = EVEN_REACH * std::sqrt(std::max(squares.y - middle * middle, 0.0f));
		look.Bottom = std::max(middle - strays, low.y);
		look.Top = std::min(middle + strays, high.y);
		look.Foot = low.y;
		look.Colour = glm::clamp(colour / surface, glm::vec3(0.0f), glm::vec3(1.0f));
		look.Leaf = leaf / surface;
		look.Shade = ShadeOf(mesh, means, low, high);
		// What of it would show if none of it were behind the rest.
		const float shown = leaf * LEAF_SHOWS + (surface - leaf) * CLOSED_SHOWS;
		look.Hides = std::clamp(1.0f - look.Shade / shown, 0.0f, 1.0f);

		// And what stands below it, which is the stem of most trees.
		float stem = 0.0f, stemLeaf = 0.0f;
		glm::vec3 bark(0.0f);
		for (const Piece &piece : pieces) {
			const float tall = piece.Top - piece.Bottom;
			const float part = tall > 0.0f ? std::clamp((look.Bottom - piece.Bottom) / tall, 0.0f, 1.0f)
										   : float(piece.Bottom < look.Bottom);
			const float area = piece.Area * part;
			stem += area;
			if (piece.Leaf) stemLeaf += area;
			bark += piece.Colour * area;
		}
		if (stem <= 0.0f) return &look;
		look.StemColour = glm::clamp(bark / stem, glm::vec3(0.0f), glm::vec3(1.0f));
		look.StemLeaf = stemLeaf / stem;
		look.StemShade = std::min(stemLeaf * LEAF_SHOWS + (stem - stemLeaf) * CLOSED_SHOWS, look.Shade);
		look.Shade -= look.StemShade;
		return &look;
	}

	const RayScene::PlantModel *
	RayScene::ModelOf(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species) {
		const core::Name name = species.Meshes[0];
		if (!name.IsValid()) return nullptr;
		const core::Name owner = FoliageMeshOwner(state, view, name);
		if (!state.Meshes.Has(name, owner)) return nullptr;
		const MeshEntry &entry = state.Meshes.Resolve(name, owner);
		PlantModel &model = PlantModels[{
			name.Id(),
			owner.Id(),
			std::bit_cast<uint32_t>(species.AlphaCutoff),
			std::bit_cast<uint32_t>(species.Translucency),
			std::bit_cast<uint32_t>(species.Roughness),
		}];
		model.LastSeen = PlantCount;
		const auto ready = [&model] { return model.Mesh == NO_GEOMETRY ? nullptr : &model; };
		if (model.Revision == entry.Revision) return ready();
		model.Revision = entry.Revision;
		model.Serial = ++PlantSerial;
		GeometryMesh mesh;
		if (!ReadMesh(state.Meshes, entry, mesh)) return ready();
		NarrowSprays(state.Meshes, entry, mesh);

		// What `foliage-paint.glsl` reads: channel zero is a colour, and in channel one w
		// says what is leaf. Without that everything is.
		if ((entry.AttributeMask & 3u) != 0) {
			const std::span<const float> values = state.Meshes.AttributeValuesOf(entry);
			mesh.Paint.assign(mesh.Positions.size(), glm::vec4(1.0f));
			for (size_t corner = 0; corner < mesh.Paint.size() && corner * 16 + 8 <= values.size();
				 ++corner) {
				const float *const at = &values[corner * 16];
				if ((entry.AttributeMask & 1u) != 0) mesh.Paint[corner] = {at[0], at[1], at[2], 1.0f};
				if ((entry.AttributeMask & 2u) != 0)
					mesh.Paint[corner].w = at[7] > 0.95f && at[7] < 1.5f ? 1.0f : 0.0f;
			}
		}
		if (model.Mesh == NO_GEOMETRY)
			model.Mesh = Geometry.AddMesh(std::move(mesh));
		else
			Geometry.ReplaceMesh(model.Mesh, std::move(mesh));

		// The rows and layers of the mesh before may still be read.
		if (model.Count > 0)
			PlantsFreed.push_back(
				{model.First, model.Count, std::move(model.Layers), Geometry.AskedMoves() + 1}
			);
		model.Layers.clear();
		model.Count = std::max<uint32_t>(uint32_t(entry.Runs.size()), 1);
		model.First = MaterialRanges.Claim(model.Count);
		if (Materials.size() < MaterialRanges.End()) Materials.resize(MaterialRanges.End());
		MaterialsDirty = true;
		for (uint32_t run = 0; run < model.Count; ++run) {
			RayMaterial material;
			material.Flags = ray_material::PLANT | uint32_t(scene::AlphaMode::Transparency);
			if (run < entry.Colours.size()) {
				const auto &colour = entry.Colours[run];
				material.Base = {colour[0], colour[1], colour[2], colour[3]};
			}
			if (run < entry.Textures.size() && entry.Textures[run].IsValid()) {
				const RayLayers::Wanted wanted{
					entry.Textures[run], owner, FoliageWorldOf(view).second, view.WorldName
				};
				material.Flags |= ray_material::CUTOUT;
				material.Colour = Colours.LayerOf(wanted);
				if (material.Colour >= 0)
					model.Layers.push_back(material.Colour);
				else
					material.Base *= MeanOf(state, wanted).value_or(glm::vec4(0.3f, 0.4f, 0.2f, 1.0f));
			}
			if ((material.Flags & ray_material::CUTOUT) == 0) {
				// A run without an image is all there or not at all.
				material.Opacity = material.Base.a < species.AlphaCutoff ? 0.0f : 1.0f;
				material.Base.a = 1.0f;
			}
			material.Cutoff = species.AlphaCutoff;
			// An average in place of an image, as `Averaged` writes it.
			material.Roughness =
				-2 - int32_t(std::lround(std::clamp(species.Roughness, 0.0f, 1.0f) * 255.0f));
			// As `WriteFoliage` has it.
			material.Specular = 0.5f;
			material.Transmission = std::clamp(species.Translucency, 0.0f, 1.0f) * LEAF_PASSES;
			Materials[model.First + run] = material;
		}
		return ready();
	}

	void RayScene::Fell(HeldPlants &held) {
		for (const uint32_t slot : held.Grown)
			Geometry.RemoveInstance(slot);
		PlantsGrown -= held.Grown.size();
		held.Grown = {};
		held.Stamp = 0;
	}

	void RayScene::Grow(
		HeldPlants &held,
		const core::CFrame &field,
		const scene::FoliageBatch &batch,
		const PlantModel &model,
		bool casts
	) {
		uint64_t stamp = MixPlants(MixPlants(batch.Key, model.Serial), casts ? 2 : 1);
		stamp = MixPlants(stamp, BitsOf(field.Position.X, field.Position.Y));
		stamp = MixPlants(stamp, BitsOf(field.Position.Z, field.QuaternionW));
		stamp = MixPlants(stamp, BitsOf(field.QuaternionX, field.QuaternionY));
		stamp = MixPlants(stamp, BitsOf(field.QuaternionZ, 0.0f)) | 1;
		if (held.Stamp == stamp) return;
		if (held.Grown.size() > batch.Count()) Fell(held);
		held.Stamp = stamp;
		held.Grown.reserve(batch.Count());
		GeometryInstance placed;
		placed.Mesh = model.Mesh;
		placed.FirstMaterial = model.First;
		placed.Mask = ray_mask::CAMERA | ray_mask::BOUNCE | (casts ? ray_mask::SHADOW : 0u);
		for (size_t plant = 0; plant < batch.Count(); ++plant) {
			const scene::FoliageInstance &one = (*batch.Instances)[plant];
			placed.Frame = field * scene::FoliageInstanceFrame(one);
			placed.Scale = glm::vec3(one.Scale);
			placed.Tint = one.Tint;
			if (plant < held.Grown.size()) {
				Geometry.SetInstance(held.Grown[plant], placed);
			} else if (const uint32_t slot = Geometry.AddInstance(placed); slot != NO_GEOMETRY) {
				held.Grown.push_back(slot);
				++PlantsGrown;
			} else {
				break;
			}
		}
	}

	void RayScene::SyncPlants(RendererAccess::Impl &state, const View &view) {
		std::erase_if(PlantsFreed, [&](const FreedPlants &freed) {
			if (freed.Moves > Geometry.MadeMoves()) return false;
			for (uint32_t row = freed.First; row < freed.First + freed.Count; ++row)
				Materials[row] = {};
			for (const int32_t layer : freed.Layers)
				Colours.Drop(layer);
			MaterialRanges.Release(freed.First, freed.Count);
			return true;
		});
		uint64_t signature = view.Foliage.empty() ? 1 : 2;
		// Studio's panels of one server share a scene, and each player's plants are their own.
		if (!view.Foliage.empty()) signature = MixPlants(signature, FoliageWorldOf(view).second.Id());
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
			// Where the eye is matters only when not every plant is held.
			if (PlantEye &&
				(!PlantsChosenFrom || ((PlantsRefused > 0 || std::isfinite(PlantReach)) &&
									   glm::distance(*PlantEye, *PlantsChosenFrom) > CHOICE_STEP))) {
				PlantsChosenFrom = PlantEye;
				++PlantChoices;
			}
			signature = MixPlants(signature, PlantChoices);
		}
		if (signature == PlantSignature) return;
		ENGINE_PROFILE_CAT("ray scene plants", core::ProfileCategory::Render);
		PlantSignature = signature;
		if (PlantBox == NO_GEOMETRY) PlantBox = Geometry.AddMesh(UnitBox());

		++PlantCount;
		++Done.Plants;
		struct Batch {
			const FoliageFieldView *Field;
			size_t Index;
			float Away;
			const PlantModel *Model;
		};
		std::vector<Batch> batches;
		for (const FoliageFieldView &field : view.Foliage)
			for (size_t index = 0; index < field.Batches.size(); ++index)
				if (field.Batches[index].Count() > 0) batches.push_back({&field, index, 0.0f, nullptr});
		PlantsRefused = 0;
		if (PlantEye) {
			for (Batch &batch : batches) {
				const scene::FoliageBatch &plants = batch.Field->Batches[batch.Index];
				const core::Vector3 eye = batch.Field->Frame.PointToObjectSpace(
					core::Vector3(PlantsChosenFrom->x, PlantsChosenFrom->y, PlantsChosenFrom->z)
				);
				const glm::vec3 at(eye.X, eye.Y, eye.Z);
				batch.Away = glm::distance(
					at,
					glm::clamp(
						at,
						glm::vec3(plants.Minimum.X, plants.Minimum.Y, plants.Minimum.Z),
						glm::vec3(plants.Maximum.X, plants.Maximum.Y, plants.Maximum.Z)
					)
				);
			}
			std::ranges::stable_sort(batches, {}, &Batch::Away);
			const size_t others = Geometry.InstanceCount() - PlantsGrown + batches.size() * 2;
			size_t room = std::min(
				MOST_GROWN, MAXIMUM_SCENE_INSTANCES - std::min<size_t>(others, MAXIMUM_SCENE_INSTANCES)
			);
			for (Batch &batch : batches) {
				if (batch.Away > PlantReach) break;
				const size_t count = batch.Field->Batches[batch.Index].Count();
				// Past the first that finds no room all are haze, so they end at one distance.
				if (count > room) room = 0;
				if (room > 0)
					batch.Model =
						ModelOf(state, view, batch.Field->Species[batch.Field->SpeciesOf[batch.Index]]);
				else
					PlantsRefused += count;
				if (batch.Model != nullptr) room -= count;
			}
			// Those that stand no more go first, so that the scene has room for the rest.
			for (const Batch &batch : batches)
				if (batch.Model == nullptr)
					if (const auto held = Plants.find({batch.Field->Source.Id, batch.Index});
						held != Plants.end())
						Fell(held->second);
		}
		std::vector<PlantHaze> hazes;
		std::map<uint64_t, const core::CFrame *> frames;
		for (const Batch &chosen : batches) {
			const FoliageFieldView &field = *chosen.Field;
			const scene::FoliageBatch &batch = field.Batches[chosen.Index];
			const scene::FoliageSpecies &species = field.Species[field.SpeciesOf[chosen.Index]];
			const std::pair<uint64_t, uint64_t> key{field.Source.Id, chosen.Index};
			auto held = Plants.find(key);
			const auto hold = [&] {
				if (held == Plants.end() && Plants.size() < MOST_PLANT_BOXES)
					held = Plants.emplace(key, HeldPlants{}).first;
				if (held != Plants.end()) held->second.LastSeen = PlantCount;
				return held != Plants.end();
			};
			if (chosen.Model != nullptr) {
				if (!hold()) continue;
				Grow(held->second, field.Frame, batch, *chosen.Model, species.CastShadow);
				continue;
			}
			const PlantLook *look = PlantOf(state, view, species);
			if (look == nullptr || look->Shade + look->StemShade <= 0.0f || !hold()) continue;
			AskPlants(held->second, batch);
			const HeldPlants &asked = held->second;
			if (asked.Squares <= 0.0f) continue;
			const float reach = look->Reach * asked.Scale;
			PlantHaze plants;
			plants.Low = {batch.Minimum.X - reach, batch.Minimum.Y, batch.Minimum.Z - reach};
			plants.High = {batch.Maximum.X + reach, batch.Maximum.Y, batch.Maximum.Z + reach};
			plants.Casts = species.CastShadow;
			plants.Short = look->Top * asked.Scale <= LOW_PLANTS;
			const float leaves = asked.Squares * float(batch.Count());
			const float passes = std::clamp(species.Translucency, 0.0f, 1.0f) * LEAF_PASSES;
			// The crowns, or what stands below them.
			const auto part = [&](uint64_t which,
								  float bottom,
								  float top,
								  const glm::vec3 &colour,
								  float shade,
								  float leaf,
								  float hides) {
				if (shade <= 0.0f) return;
				plants.Bottom = bottom * asked.Scale;
				plants.Top = top * asked.Scale;
				plants.Colour = colour * asked.Tint;
				plants.Shade = shade * leaves;
				plants.Passes = passes * leaf;
				plants.Hides = hides;
				plants.Key = {field.Source.Id, chosen.Index, which, 0};
				hazes.push_back(plants);
			};
			part(0, look->Bottom, look->Top, look->Colour, look->Shade, look->Leaf, look->Hides);
			part(1, look->Foot, look->Bottom, look->StemColour, look->StemShade, look->StemLeaf, 0.0f);
			frames.emplace(field.Source.Id, &field.Frame);
		}
		for (const PlantHaze &plants : MergeLowPlants(hazes)) {
			auto box = Hazes.find(plants.Key);
			if (box == Hazes.end()) {
				if (Hazes.size() >= MOST_PLANT_BOXES) continue;
				box = Hazes.emplace(plants.Key, HeldHaze{}).first;
			}
			box->second.LastSeen = PlantCount;
			FillHaze(box->second, *frames.at(plants.Key[0]), plants);
		}
		std::erase_if(Hazes, [&](auto &entry) {
			if (entry.second.LastSeen == PlantCount) return false;
			DropHaze(entry.second);
			return true;
		});
		std::erase_if(Plants, [&](auto &entry) {
			HeldPlants &held = entry.second;
			if (held.LastSeen == PlantCount) return false;
			Fell(held);
			return true;
		});
		std::erase_if(PlantModels, [&](auto &entry) {
			PlantModel &model = entry.second;
			if (model.LastSeen == PlantCount) return false;
			if (model.Mesh != NO_GEOMETRY) Geometry.RemoveMesh(model.Mesh);
			if (model.Count > 0)
				PlantsFreed.push_back(
					{model.First, model.Count, std::move(model.Layers), Geometry.AskedMoves() + 1}
				);
			return true;
		});
		Named.reset();
		if (PlantsRefused > 0 && !Thins && !std::exchange(RaysOf(state).ToldOfHaze, true))
			ENGINE_WARN(
				"reference picture: {} of {} plants are haze, as a scene holds {} leaf by leaf",
				PlantsRefused,
				PlantsRefused + PlantsGrown,
				PlantsGrown
			);
	}

	void RayScene::AskPlants(HeldPlants &held, const scene::FoliageBatch &batch) {
		if (held.Asked == batch.Key) return;
		held.Asked = batch.Key;
		// Every so many plants, for their tint and for powers of their scale.
		const size_t step = (batch.Count() + PLANTS_ASKED - 1) / PLANTS_ASKED;
		glm::vec3 tint(0.0f);
		float squares = 0.0f, fourths = 0.0f, asked = 0.0f;
		for (size_t plant = 0; plant < batch.Count(); plant += step) {
			const scene::FoliageInstance &one = (*batch.Instances)[plant];
			tint += glm::vec3(one.Tint & 255u, one.Tint >> 8 & 255u, one.Tint >> 16 & 255u) / 255.0f;
			squares += one.Scale * one.Scale;
			fourths += one.Scale * one.Scale * one.Scale * one.Scale;
			asked += 1.0f;
		}
		// How far leaf strays goes with a plant's scale, and how much leaf it has with the
		// square of that.
		held.Scale = squares > 0.0f ? std::sqrt(fourths / squares) : 0.0f;
		held.Squares = asked > 0.0f ? squares / asked : 0.0f;
		held.Tint = asked > 0.0f ? tint / asked : glm::vec3(1.0f);
	}

	void RayScene::FillHaze(HeldHaze &box, const core::CFrame &field, const PlantHaze &plants) {
		const bool fresh = box.Slot == NO_GEOMETRY;
		if (fresh) {
			box.Row = MaterialRanges.Claim(1);
			if (Materials.size() < MaterialRanges.End()) Materials.resize(MaterialRanges.End());
		}
		RayMaterial material;
		material.Flags = ray_material::HAZE;
		material.Base = glm::vec4(plants.Colour, 1.0f);
		// Leaf a cubic metre, where a cutout has its cutoff.
		material.Cutoff = plants.Density();
		material.Specular = plants.Hides;
		material.Transmission = plants.Passes;
		if (fresh || std::memcmp(&box.Material, &material, sizeof(material)) != 0) {
			Materials[box.Row] = box.Material = material;
			MaterialsDirty = true;
		}

		const glm::vec3 low = plants.Low + glm::vec3(0.0f, plants.Bottom, 0.0f);
		const glm::vec3 high = plants.High + glm::vec3(0.0f, plants.Top, 0.0f), centre = (low + high) * 0.5f;
		GeometryInstance placed;
		placed.Mesh = PlantBox;
		placed.Frame = field * core::CFrame(core::Vector3(centre.x, centre.y, centre.z));
		placed.Scale = glm::max(high - low, glm::vec3(0.01f));
		placed.FirstMaterial = box.Row;
		placed.Mask = ray_mask::BOUNCE_HAZE | (plants.Casts ? ray_mask::SHADOW_HAZE : 0u);
		// A thinned scene's camera sees plants as they are drawn.
		if (PlantEye && !Thins) placed.Mask |= ray_mask::CAMERA_HAZE;
		if (fresh)
			box.Slot = Geometry.AddInstance(placed);
		else
			Geometry.SetInstance(box.Slot, placed);
		// Its row goes back, as nothing says it is taken.
		if (box.Slot == NO_GEOMETRY) MaterialRanges.Release(box.Row, 1);
	}

	void RayScene::DropHaze(HeldHaze &box) {
		if (box.Slot == NO_GEOMETRY) return;
		Geometry.RemoveInstance(box.Slot);
		box.Slot = NO_GEOMETRY;
		PlantsFreed.push_back({box.Row, 1, {}, Geometry.AskedMoves() + 1});
	}
}
