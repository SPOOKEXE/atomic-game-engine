#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		using core::Vector3;
		using ecs::Entity;

		// Shorter than this a direction names no way.
		constexpr float LEAST_WAY = 1.0e-4f;

		// What the marks were last worked out from. Another answer needs another key.
		struct GravityReach {
			uint64_t Key = 0;
		};

		struct Reaching {
			Entity Controller;
			Entity Under;
			size_t Depth = 0;
		};

		// What a controller is under, or null when it reaches nothing.
		Entity ReachedBy(const ecs::Store &store, Entity controller) {
			Entity under = store.ParentOf(controller);
			// Beside or under the humanoid means the same character.
			if (under != ecs::NULL_ENTITY && store.Has<Humanoid>(under) && !store.Has<RigidBody>(under))
				under = store.ParentOf(under);
			// A service holds the whole world, and that is `Workspace.Gravity`.
			if (under == ecs::NULL_ENTITY || store.IsA(under, ServiceClass()) || under == WorkspaceOf(store))
				return ecs::NULL_ENTITY;
			return under;
		}

		// Each reached body with its controller, by the body's id.
		std::vector<std::pair<Entity, Entity>> DirectlyReached(ecs::Store &store) {
			std::vector<Reaching> controllers;
			store.Each<const GravityController>([&](Entity row, const GravityController &controller) {
				if (!controller.Enabled) return;
				Reaching reaching{row, ReachedBy(store, row), 0};
				if (reaching.Under == ecs::NULL_ENTITY) return;
				for (Entity up = reaching.Under; up != ecs::NULL_ENTITY; up = store.ParentOf(up))
					reaching.Depth++;
				controllers.push_back(reaching);
			});
			// The nearest above a part comes last and so has it. Of two under one thing, the
			// first made.
			std::sort(controllers.begin(), controllers.end(), [](const Reaching &a, const Reaching &b) {
				return a.Depth != b.Depth ? a.Depth < b.Depth : a.Controller.Id > b.Controller.Id;
			});
			std::vector<std::pair<Entity, Entity>> reached;
			std::unordered_map<uint64_t, size_t> places;
			for (const Reaching &reaching : controllers) {
				const auto take = [&](Entity part) {
					if (!store.Has<Simulated>(part) || !store.Has<RigidBody>(part)) return;
					const auto [place, fresh] = places.try_emplace(part.Id, reached.size());
					if (fresh)
						reached.emplace_back(part, reaching.Controller);
					else
						reached[place->second].second = reaching.Controller;
				};
				take(reaching.Under);
				store.EachDescendant(reaching.Under, take);
			}
			std::sort(reached.begin(), reached.end(), [](const auto &a, const auto &b) {
				return a.first.Id < b.first.Id;
			});
			return reached;
		}

		// Adds what is welded to a reached body, however far along.
		void SpreadOverWelds(ecs::Store &store, std::vector<std::pair<Entity, Entity>> &reached) {
			std::unordered_map<uint64_t, std::vector<Entity>> welded;
			const auto link = [&](Entity a, Entity b) {
				if (a == b || !store.Has<Simulated>(a) || !store.Has<Simulated>(b)) return;
				welded[a.Id].push_back(b);
				welded[b.Id].push_back(a);
			};
			store.Each<const WeldConstraint>([&](Entity, const WeldConstraint &weld) {
				if (weld.Enabled) link(weld.Part0, weld.Part1);
			});
			store.Each<const JointInstance>([&](Entity, const JointInstance &weld) {
				if (weld.Enabled) link(weld.Part0, weld.Part1);
			});
			if (welded.empty()) return;
			std::unordered_map<uint64_t, bool> known;
			for (const auto &[part, controller] : reached)
				known.emplace(part.Id, true);
			for (size_t at = 0; at < reached.size(); ++at) {
				const auto found = welded.find(reached[at].first.Id);
				if (found == welded.end()) continue;
				for (const Entity other : found->second)
					if (store.Has<RigidBody>(other) && known.emplace(other.Id, true).second)
						reached.emplace_back(other, reached[at].second);
			}
		}

		uint64_t KeyOf(const ecs::Store &store, const std::vector<std::pair<Entity, Entity>> &reached) {
			uint64_t key = MixSignature(reached.size(), 1);
			for (const auto &[part, controller] : reached)
				key = MixSignature(MixSignature(key, part.Id), controller.Id);
			for (const ecs::ComponentId link :
				 {ecs::Components::Of<WeldConstraint>(),
				  ecs::Components::Of<JointInstance>(),
				  ecs::Components::Of<Simulated>()})
				key = MixSignature(key, store.ComponentMutationVersion(link));
			return key == 0 ? 1 : key;
		}
	}

	void SyncGravityControllers(ecs::Store &store) {
		const size_t marked = store.Query<const OwnGravity>().Count();
		if (marked == 0 && store.Query<const GravityController>().Count() == 0) return;

		std::vector<std::pair<Entity, Entity>> reached = DirectlyReached(store);
		const uint64_t key = KeyOf(store, reached);
		const GravityReach *known = store.Resource<GravityReach>();
		const bool same = known != nullptr && known->Key == key;
		if (!same && !reached.empty()) SpreadOverWelds(store, reached);

		std::vector<Entity> gone, freed;
		std::unordered_map<uint64_t, Entity> wanted;
		if (!same)
			for (const auto &[part, controller] : reached)
				wanted.emplace(part.Id, controller);
		if (marked != 0)
			store.Each<const OwnGravity>([&](Entity part, const OwnGravity &own) {
				if (own.Controller == ecs::NULL_ENTITY) {
					// One asleep keeps its mark until it has been woken for the change, and
					// a character until it is back on its feet.
					const Transform *placed = store.Get<Transform>(part);
					const bool leans = placed != nullptr && store.Has<CharacterRoot>(part) &&
									   placed->Frame.UpVector() != Vector3::YAxis;
					if ((store.Has<Motion>(part) && !leans) || !store.Has<Simulated>(part))
						gone.push_back(part);
				} else if (!same && !wanted.contains(part.Id)) {
					freed.push_back(part);
				}
			});
		for (const Entity part : gone)
			store.Remove<OwnGravity>(part);
		for (const Entity part : freed)
			store.GetMutable<OwnGravity>(part)->Controller = ecs::NULL_ENTITY;
		if (same) return;

		const WorldGravity world = WorldGravityOf(store);
		for (const auto &[part, controller] : reached) {
			const OwnGravity *own = store.Get<OwnGravity>(part);
			if (own != nullptr && own->Controller == controller) continue;
			const Transform *placed = store.Get<Transform>(part);
			OwnGravity next{controller, {}, 0.0f};
			if (own != nullptr)
				next.Pull = own->Pull;
			else if (placed != nullptr)
				next.Pull = world.At(placed->Frame.Position);
			store.Set(part, next);
		}
		store.SetResource(GravityReach{key});
	}

	Weight WeightOf(
		const ecs::Store &store, const WorldGravity &world, ecs::Entity body, const core::Vector3 &local
	) {
		const OwnGravity *own = store.Get<OwnGravity>(body);
		const GravityController *controller =
			own == nullptr ? nullptr : store.Get<GravityController>(own->Controller);
		if (controller == nullptr) return {world.At(local), world.UpAt(local)};

		Vector3 down;
		if (const Transform *target = store.Get<Transform>(controller->Target))
			down = target->Frame.Position - local;
		if (!(down.Magnitude() > LEAST_WAY)) down = controller->Direction;
		if (!(down.Magnitude() > LEAST_WAY)) down = world.At(local);
		if (!(down.Magnitude() > LEAST_WAY)) down = -world.UpAt(local);
		if (!std::isfinite(down.X) || !std::isfinite(down.Y) || !std::isfinite(down.Z))
			return {world.At(local), world.UpAt(local)};
		down = down.Unit();
		return {down * controller->Strength, -down};
	}

	bool HasOwnUp(const ecs::Store &store, const WorldGravity &world, ecs::Entity body) {
		return world.Round() || store.Has<OwnGravity>(body);
	}

	Vector3 TurnedGravity(
		const ecs::Store &store,
		const WorldGravity &world,
		Entity near,
		const Vector3 &local,
		const Vector3 &authored
	) {
		Entity owner = near;
		while (owner != ecs::NULL_ENTITY && !store.Has<OwnGravity>(owner))
			owner = store.ParentOf(owner);
		if (!world.Round() && owner == ecs::NULL_ENTITY) return authored;
		return UprightOf(WeightOf(store, world, owner, local).Up).VectorToWorldSpace(authored);
	}

	void RegisterGravityControllerComponents() {
		ecs::Components::Register<GravityController>("scene.GravityController");
		ecs::Components::Register<OwnGravity>("scene.OwnGravity");
		// Its key counts writes of this run, which mean nothing to another.
		ecs::Components::Register<GravityReach>(
			"scene.GravityReach",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				std::fill_n(static_cast<GravityReach *>(destination), count, GravityReach{});
			}
		);
		constexpr ecs::ComponentDoc DOCS[] = {
			{"scene.GravityController",
			 "On a `GravityController`: the way and the strength of the pull on what it is under."},
			{"scene.OwnGravity",
			 "On a body that a `GravityController` reaches: which one, and what last pulled the body. Worked "
			 "out on each machine, and never sent."},
			{"scene.GravityReach",
			 "Resource: what the marks of `scene.OwnGravity` were worked out from. Never sent.",
			 true},
		};
		ecs::Components::Document(DOCS);
	}

	void RegisterGravityControllerClass() {
		using ecs::Classes;
		const ecs::ClassId controller = Classes::Register(
			"GravityController",
			Classes::Find(core::Name("Instance")),
			std::array{ecs::Components::Of<GravityController>()}
		);
		Classes::Property<&GravityController::Enabled>(controller, "Enabled");
		Classes::Property<&GravityController::Direction>(controller, "Direction");
		Classes::Property<&GravityController::Target>(controller, "Target");
		Classes::ClampedProperty<&GravityController::Strength, 0.0f, MAXIMUM_CONTROLLED_GRAVITY>(
			controller, "Strength"
		);
		TagDeclaredProperties(controller, core::Name("Physics"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"Enabled", "Whether it pulls. Off, the world does again."},
			{"Direction",
			 "The way down, in the world. Only its way counts, not its length. Zero is the world's own way "
			 "down."},
			{"Target", "A part to fall towards, wherever it goes. Goes before Direction."},
			{"Strength",
			 "How hard it pulls, in metres per second squared, 0 to 1,000. At 0 a thing floats, and a "
			 "character still stands the way it says."},
		};
		Classes::Document(controller, DOCS);
	}
}
