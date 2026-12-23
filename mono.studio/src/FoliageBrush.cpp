#include "FoliageBrush.hpp"

#include "TerrainBrush.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace studio {
	namespace {
		using engine::core::CFrame;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::Store;
		using engine::scene::FoliageBatch;
		using engine::scene::FoliageInstance;
		using engine::scene::FoliageSpecies;

		// The most places one dab looks at, whatever the spacing and the radius.
		constexpr size_t MOST_PLACES = 65'536;

		// A number from 0 to 1 that depends on nothing but what goes in.
		struct Dice {
			uint64_t State;
			float operator()() {
				State += 0x9E3779B97F4A7C15ull;
				uint64_t mixed = State;
				mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ull;
				mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBull;
				return static_cast<float>((mixed ^ (mixed >> 31)) >> 40) / static_cast<float>(1u << 24);
			}
		};

		uint64_t PlaceKey(int32_t x, int32_t z) {
			return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z);
		}

		// Points on the ground, found by the square they are in. What stands on a
		// bridge does not crowd what stands under it.
		class Neighbours {
		  public:
			explicit Neighbours(float apart) : Apart(apart) {}

			void Add(const Vector3 &at) {
				Squares[PlaceKey(Square(at.X), Square(at.Z))].push_back(at);
			}

			bool Crowds(const Vector3 &at) const {
				for (int32_t x = -1; x <= 1; x++)
					for (int32_t z = -1; z <= 1; z++) {
						const auto found = Squares.find(PlaceKey(Square(at.X) + x, Square(at.Z) + z));
						if (found == Squares.end()) continue;
						for (const Vector3 &other : found->second)
							if (std::hypot(other.X - at.X, other.Z - at.Z) < Apart &&
								std::abs(other.Y - at.Y) < Apart)
								return true;
					}
				return false;
			}

		  private:
			int32_t Square(float along) const {
				return static_cast<int32_t>(std::floor(along / Apart));
			}
			float Apart;
			std::unordered_map<uint64_t, std::vector<Vector3>> Squares;
		};
	}

	FoliageGroundUnder FoliageGroundOf(Store &store) {
		engine::physics::SyncBroadphase(store);
		return [&store](std::span<const Vector3> from, float reach) {
			std::vector<engine::physics::RaycastRequest> rays;
			rays.reserve(from.size());
			for (const Vector3 &point : from)
				rays.push_back({engine::core::Ray(point, Vector3{0.0f, -1.0f, 0.0f}), reach});
			std::vector<std::optional<engine::physics::ColliderHit>> hits(rays.size());
			engine::physics::RaycastBatch(store, rays, {}, hits);
			std::vector<std::optional<FoliageGround>> out(rays.size());
			for (size_t at = 0; at < hits.size(); at++)
				if (hits[at] && hits[at]->Distance > 0.0f)
					out[at] = FoliageGround{hits[at]->Position, hits[at]->Normal};
			// Smooth ground has no colliders in a world that does not run.
			if (engine::scene::HasSmoothTerrain(store))
				for (size_t at = 0; at < out.size(); at++)
					if (const auto ground = SmoothGroundUnderRay(
							store, rays[at].Ray, out[at] ? from[at].Y - out[at]->Position.Y : reach
						))
						out[at] = FoliageGround{ground->Position, ground->Normal};
			return out;
		};
	}

	std::string FoliageBrushPanel::Stroke::Describe() const {
		constexpr const char *FULL = "This field is full. Erase some plants or paint into another field";
		if (Added != 0) return std::to_string(Added) + " planted" + (Refused ? std::string(". ") + FULL : "");
		if (Erased != 0) return std::to_string(Erased) + " erased";
		return Refused ? FULL : "";
	}

	FoliageInstance StandFoliage(
		const FoliageSpecies &species, const CFrame &field, const FoliageGround &ground, uint32_t seed
	) {
		Dice dice{seed};
		// Half way between up and a ceiling is no direction at all: such a plant
		// stands upright, turned by chance like any other.
		const Vector3 lean =
			Vector3{0.0f, 1.0f, 0.0f}.Lerp(ground.Normal, std::clamp(species.AlignToGround, 0.0f, 1.0f));
		const Vector3 up = lean.MagnitudeSquared() > 1e-6f ? lean.Unit() : Vector3{0.0f, 1.0f, 0.0f};
		const float turn = dice() * 2.0f * std::numbers::pi_v<float>;
		const Vector3 ahead{std::cos(turn), 0.0f, std::sin(turn)};
		const Vector3 right = ahead.Cross(up).Unit();
		const CFrame frame = CFrame::FromMatrix(ground.Position - up * species.Sink, right, up);
		const float scale = species.MinimumScale + (species.MaximumScale - species.MinimumScale) * dice();
		const float stray = std::clamp(species.ColourVariation, 0.0f, 1.0f);
		// Light and dark together, and a little apart by colour.
		const float shade = 1.0f - stray * dice();
		const engine::core::Color3 tint{
			shade * (1.0f - 0.35f * stray * dice()), shade, shade * (1.0f - 0.35f * stray * dice())
		};
		return engine::scene::MakeFoliageInstance(field.Inverse() * frame, scale, tint, 1.0f, dice());
	}

	std::vector<FoliageInstance> ScatterFoliage(
		const FoliageSpecies &species,
		engine::core::Name name,
		const CFrame &field,
		std::span<const FoliageBatch> standing,
		const FoliageGround &at,
		float headroom,
		const FoliageBrushSettings &settings,
		const FoliageGroundUnder &ground
	) {
		const Vector3 &centre = at.Position;
		const float radius = std::max(settings.Radius, 0.0f);
		const float apart = std::max(species.Spacing, 0.05f);

		Neighbours neighbours(apart);
		const Vector3 middle = field.PointToObjectSpace(centre);
		// New plants stand up to a radius away along the ground and two radii up or
		// down, and one that stands is measured where it was sunk to.
		const float reach = radius * std::sqrt(5.0f) + apart + std::abs(species.Sink);
		for (const FoliageBatch &batch : standing) {
			if (batch.Species != name || batch.Instances == nullptr) continue;
			const Vector3 nearest{
				std::clamp(middle.X, batch.Minimum.X, batch.Maximum.X),
				std::clamp(middle.Y, batch.Minimum.Y, batch.Maximum.Y),
				std::clamp(middle.Z, batch.Minimum.Z, batch.Maximum.Z)
			};
			if ((nearest - middle).MagnitudeSquared() > reach * reach) continue;
			for (const FoliageInstance &plant : *batch.Instances) {
				if ((plant.Position - middle).MagnitudeSquared() > reach * reach) continue;
				// Where the ground was before it was pushed in.
				const CFrame stands = field * engine::scene::FoliageInstanceFrame(plant);
				neighbours.Add(stands.PointToWorldSpace({0.0f, species.Sink, 0.0f}));
			}
		}

		// One place in each square of a grid laid over the world. The squares are
		// smaller than the spacing, so that turning down a crowded place leaves no
		// gap a plant would have fitted in, and dealt out in an order of their own,
		// so the grid does not show.
		const float square =
			std::max(apart * 0.6f, 2.0f * radius / std::sqrt(static_cast<float>(MOST_PLACES)));
		struct Place {
			uint64_t Order;
			uint64_t Key;
			Vector3 At;
			// How low its ground may be.
			float Lowest;
		};
		// The ground goes on as it lies here, more or less: it may rise by half the
		// headroom and drop by a radius. A normal of one stone in the middle tilts
		// neither the start on its low side nor the end on its high side.
		const float lift = std::max(std::min(headroom, radius) * 0.5f, 0.02f);
		const float ceiling = headroom < radius ? std::max(headroom * 0.95f, lift) : radius * 2.0f;
		const auto rises = [&](float x, float z) {
			const float along = -(at.Normal.X * (x - centre.X) + at.Normal.Z * (z - centre.Z));
			return std::clamp(along / std::max(at.Normal.Y, 0.01f), -radius, radius);
		};
		std::vector<Place> places;
		const auto low = [&](float along) {
			return static_cast<int32_t>(std::floor((along - radius) / square));
		};
		const auto high = [&](float along) {
			return static_cast<int32_t>(std::floor((along + radius) / square));
		};
		for (int32_t x = low(centre.X); x <= high(centre.X); x++)
			for (int32_t z = low(centre.Z); z <= high(centre.Z); z++) {
				const uint64_t key = PlaceKey(x, z) * 0xD6E8FEB86659FD93ull + settings.Seed;
				Dice dice{key};
				if (dice() >= settings.Density) continue;
				Vector3 from{
					(static_cast<float>(x) + dice()) * square, 0.0f, (static_cast<float>(z) + dice()) * square
				};
				if (std::hypot(from.X - centre.X, from.Z - centre.Z) > radius) continue;
				const float rise = rises(from.X, from.Z);
				from.Y = centre.Y + std::min(std::max(rise, 0.0f) + lift, ceiling);
				places.push_back(
					{static_cast<uint64_t>(dice() * static_cast<float>(1u << 24)),
					 key,
					 from,
					 centre.Y + std::min(rise, 0.0f) - radius}
				);
			}
		std::ranges::sort(places, {}, [](const Place &place) { return std::pair(place.Order, place.Key); });

		std::vector<Vector3> from;
		from.reserve(places.size());
		for (const Place &place : places)
			from.push_back(place.At);
		const std::vector<std::optional<FoliageGround>> found = ground(from, radius * 4.0f);

		const float level =
			std::cos(std::clamp(species.MaximumSlope, 0.0f, 180.0f) * std::numbers::pi_v<float> / 180.0f);
		std::vector<FoliageInstance> out;
		for (size_t place = 0; place < places.size() && place < found.size(); place++) {
			const std::optional<FoliageGround> &spot = found[place];
			if (!spot || spot->Position.Y < places[place].Lowest || spot->Normal.Y < level ||
				neighbours.Crowds(spot->Position))
				continue;
			neighbours.Add(spot->Position);
			out.push_back(
				StandFoliage(species, field, *spot, static_cast<uint32_t>(places[place].Key >> 16))
			);
		}
		return out;
	}

	bool FoliageBrushPanel::Stroke::Dab(
		Store &store, Entity species, const FoliageGround &at, const FoliageBrushSettings &settings
	) {
		// Dabs overlap well, and a plant that is placed is placed once.
		if (Last && (settings.Mode == FoliageBrushMode::Place ||
					 (*Last - at.Position).Magnitude() <= settings.Radius * 0.25f))
			return false;
		Last = at.Position;
		const FoliageDab did = DabFoliage(store, Field, species, at, settings);
		Added += did.Added;
		Erased += did.Erased;
		Refused |= did.Refused;
		return true;
	}

	FoliageDab DabFoliage(
		Store &store,
		Entity field,
		Entity species,
		const FoliageGround &at,
		const FoliageBrushSettings &settings
	) {
		const auto *place = store.Get<engine::scene::Transform>(field);
		if (place == nullptr || !store.Has<engine::scene::FoliageField>(field)) return {};
		const auto *look = store.Alive(species) ? store.Get<FoliageSpecies>(species) : nullptr;
		const engine::core::Name name =
			look != nullptr ? store.InstanceNameOf(species) : engine::core::Name{};
		if (settings.Mode == FoliageBrushMode::Erase) {
			if (settings.OnlySpecies && look == nullptr) return {};
			return {
				.Erased = engine::scene::EraseFoliage(
					store,
					field,
					at.Position,
					settings.Radius,
					settings.OnlySpecies ? name : engine::core::Name{}
				)
			};
		}
		if (look == nullptr) return {};
		// Copied, because adding plants may move what they point at.
		const FoliageSpecies kind = *look;
		const CFrame frame = place->Frame;
		std::vector<FoliageInstance> plants;
		if (settings.Mode == FoliageBrushMode::Place) {
			const auto seed = static_cast<uint32_t>(
				PlaceKey(
					static_cast<int32_t>(at.Position.X * 100.0f), static_cast<int32_t>(at.Position.Z * 100.0f)
				) * 0xD6E8FEB86659FD93ull >>
				32
			);
			plants.push_back(StandFoliage(kind, frame, at, seed + settings.Seed));
		} else {
			const FoliageGroundUnder ground = FoliageGroundOf(store);
			const auto over = engine::physics::Raycast(
				store,
				engine::core::Ray(at.Position + at.Normal * 0.02f, Vector3{0.0f, 1.0f, 0.0f}),
				settings.Radius
			);
			plants = ScatterFoliage(
				kind,
				name,
				frame,
				store.Get<engine::scene::FoliageField>(field)->Batches,
				at,
				over ? over->Distance : settings.Radius,
				settings,
				ground
			);
		}
		const size_t count = plants.size();
		if (count == 0) return {};
		if (!engine::scene::AddFoliage(store, field, name, std::move(plants))) return {.Refused = true};
		return {.Added = count};
	}
}
