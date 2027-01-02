#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/wormhole/Shape.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <span>

namespace engine::scene {

	std::vector<core::Vector3> ViewerPositions(const ecs::Store &store) {
		std::vector<core::Vector3> viewers;
		const auto place = [&](ecs::Entity entity) {
			if (entity == ecs::NULL_ENTITY || !store.Alive(entity)) return;
			if (const Transform *transform = store.Get<Transform>(entity))
				viewers.push_back(transform->Frame.Position);
		};
		if (const ActiveCamera *camera = store.Resource<ActiveCamera>()) place(camera->Entity);
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const Character>([&](ecs::Entity model,
																  const Character &character) {
			// A character in storage is nowhere.
			if (store.Has<RosterMember>(model) && !store.Has<OutsideWorld>(model)) place(character.Root);
		});
		// A replica keeps no roster. It makes things for its own player and nobody else.
		if (const LocalPlayer *own = store.Resource<LocalPlayer>(); own != nullptr && store.AdoptOnly()) {
			const ecs::Entity model = CharacterOf(store, own->Instance);
			if (const Character *character = store.Get<Character>(model);
				character != nullptr && !store.Has<RosterMember>(model) && !store.Has<OutsideWorld>(model))
				place(character->Root);
		}
		return viewers;
	}

	std::vector<ViewThrough>
	ViewsThroughMouths(const ecs::Store &store, const core::Vector3 &eye, float range) {
		std::array<WormholeState, MAX_SCENE_WORMHOLES> pairs;
		const size_t count = ResolveWormholes(store, pairs);
		struct Way {
			core::Vector3 Near;
			ViewThrough View;
			// Across both of its openings.
			float Wide = 0.0f;
			bool Followed = false;
		};
		constexpr float NEVER = std::numeric_limits<float>::infinity();
		std::vector<Way> ways;
		ways.reserve(count * 2);
		for (const WormholeState &pair : std::span(pairs).first(count)) {
			// What is past a mouth into another world is made by that world.
			if (pair.RemoteSide != WORMHOLE_LOCAL_PAIR) continue;
			const wormhole::WormholeShape shape{
				.Kind = static_cast<wormhole::ShapeKind>(pair.Shape),
				.Size = {pair.Size.X, pair.Size.Y, pair.Size.Z},
				.Depth = pair.Depth,
				.Squash = pair.Squash,
				.Softness = pair.Softness
			};
			const float wide = 2.0f * static_cast<float>(wormhole::BoundingRadius(shape));
			ways.push_back({pair.FrameA.Position, {pair.FrameB.Position, NEVER}, wide});
			ways.push_back({pair.FrameB.Position, {pair.FrameA.Position, NEVER}, wide});
		}
		// `behind` leads back through the mouth the look comes out of, which shows nothing new.
		const auto look = [&](const core::Vector3 &from, float gone, size_t behind) {
			for (size_t index = 0; index < ways.size(); ++index) {
				Way &way = ways[index];
				if (index == behind) continue;
				way.View.Gone =
					std::min(way.View.Gone, gone + std::max((way.Near - from).Magnitude() - way.Wide, 0.0f));
			}
		};
		look(eye, 0.0f, ways.size());
		// The nearest first, so that each is followed by its shortest way.
		for (size_t left = ways.size(); left != 0; --left) {
			Way *next = nullptr;
			for (Way &way : ways)
				if (!way.Followed && (next == nullptr || way.View.Gone < next->View.Gone)) next = &way;
			if (!(next->View.Gone < range)) break;
			next->Followed = true;
			look(next->View.Place, next->View.Gone, static_cast<size_t>(next - ways.data()) ^ 1);
		}
		// In the order of the mouths, so that an eye that goes about changes the numbers alone.
		std::vector<ViewThrough> views;
		for (const Way &way : ways)
			if (way.Followed) views.push_back(way.View);
		return views;
	}
}
