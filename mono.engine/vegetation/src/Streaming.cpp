#include "LayerStream.hpp"
#include "Seeds.hpp"
#include "StreamState.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// Ticks a fast viewer is looked ahead, and how far at most. Nothing is grown ahead of
		// one who would not leave a chunk in that time.
		constexpr float AHEAD_TICKS = 45.0f;
		constexpr float MAXIMUM_AHEAD = 96.0f;
		// The same for far trees on round ground, where a flight comes down at hundreds of metres a second.
		constexpr float FAR_AHEAD_TICKS = 150.0f;
		constexpr float MAXIMUM_FAR_AHEAD = 1200.0f;
		// Metres in one tick past which a viewer was put somewhere and did not go there. On round ground
		// one may fly in from space.
		constexpr float LEAP = 8.0f;
		constexpr float LEAP_ROUND = 128.0f;
		// How much of a viewer's motion each tick replaces. A camera that is set once a frame
		// stands still in some ticks and goes twice as far in others.
		constexpr float FOLLOW = 0.125f;
		constexpr size_t REMEMBERED_EVENTS = 512;
	}

	void NoteEvent(ecs::Store &store, VegetationEvent event) {
		if (!store.HasResource<VegetationLog>()) store.SetResource(VegetationLog{});
		auto *log = store.ResourceMutable<VegetationLog>();
		event.Sequence = log->Next++;
		if (log->Recent.size() >= REMEMBERED_EVENTS) log->Recent.erase(log->Recent.begin());
		log->Recent.push_back(event);
	}

	// Every layer of one world.
	class Streamer {
	  public:
		explicit Streamer(uint64_t world) : World(world) {}

		uint64_t World;

		void Step(ecs::Store &store, VegetationRole role, const VegetationBudget &budget) {
			std::erase_if(Ending, [](const std::unique_ptr<Batch> &batch) {
				batch->Scope.Poll();
				return batch->Scope.Outstanding() == 0;
			});
			std::vector<Vector3> viewers = scene::ViewerPositions(store);
			const size_t bodies = viewers.size();
			const auto *onlookers = store.Resource<VegetationOnlookers>();
			const bool watched =
				onlookers != nullptr && !onlookers->Eyes.empty() && role == VegetationRole::Presented;
			if (watched)
				viewers.insert(viewers.end(), onlookers->Eyes.begin(), onlookers->Eyes.end());
			else if (onlookers != nullptr)
				role = VegetationRole::Colliders;
			// What was placed for a server has nothing to draw, and the other way round it is
			// not worth keeping. Trunks stand on until their chunk is placed again.
			const bool turned = std::exchange(Role, role) != role;
			if (turned) Refresh(ecs::NULL_ENTITY);
			std::vector<scene::ViewThrough> through;
			// `ViewerPositions` has the camera first, and whoever is drawn for sees through mouths.
			const size_t cameras = CamerasOf(store);
			if (role == VegetationRole::Presented) {
				float reach = 0.0f;
				store.Each<const VegetationLayer>([&](ecs::Entity, const VegetationLayer &layer) {
					if (layer.Enabled) reach = std::max({reach, layer.ViewDistance, layer.FarDistance});
				});
				const std::span<const Vector3> eyes(viewers);
				for (const Vector3 &eye : watched ? eyes.subspan(bodies) : eyes.first(cameras))
					std::ranges::copy(
						scene::ViewsThroughMouths(store, eye, reach), std::back_inserter(through)
					);
			}
			const bool moved = turned || bodies != Bodies || watched != Watched ||
							   !SameViews(through, Through, VIEWER_STEP) ||
							   !std::ranges::equal(viewers, Viewers, [](const Vector3 &a, const Vector3 &b) {
								   return (a - b).MagnitudeSquared() < VIEWER_STEP * VIEWER_STEP;
							   });
			FollowMotion(viewers, scene::LocalPlanetsOf(store));
			if (moved) {
				Viewers = viewers;
				Through = std::move(through);
			}
			Bodies = bodies;
			Watched = watched;
			const std::span<const Vector3> all(Viewers), held = all.first(Bodies);
			// In entity order, so every machine starts the same work first.
			std::vector<ecs::Entity> layers;
			store.Each<const VegetationLayer>([&](ecs::Entity entity, const VegetationLayer &layer) {
				if (layer.Enabled && !store.Has<scene::OutsideWorld>(entity) && InWorkspace(store, entity))
					layers.push_back(entity);
			});
			std::ranges::sort(layers, {}, &ecs::Entity::Id);
			std::erase_if(Painted, [&](const auto &held) {
				return std::ranges::none_of(layers, [&](ecs::Entity layer) {
					return store.Get<VegetationLayer>(layer)->Mask.Id() == held.first;
				});
			});
			for (auto layer = Layers.begin(); layer != Layers.end();) {
				if (std::ranges::binary_search(layers, layer->first.Id, {}, &ecs::Entity::Id)) {
					++layer;
					continue;
				}
				End(store, *layer->second);
				layer = Layers.erase(layer);
			}
			// A species is known by its instance's name, so a rename is an edit too.
			uint64_t species = Combine(
				store.ComponentChangeVersion<VegetationSpecies>(),
				store.ComponentMembershipVersion<VegetationSpecies>()
			);
			store.Each<const VegetationSpecies>([&](ecs::Entity entity, const VegetationSpecies &) {
				species = Combine(species, store.InstanceNameOf(entity).Id());
			});
			const std::vector<Vector3> ahead =
				moved ? Ahead(Motion, AHEAD_TICKS, MAXIMUM_AHEAD) : std::vector<Vector3>{};
			const std::vector<Vector3> farAhead =
				moved ? Ahead(Flight, FAR_AHEAD_TICKS, MAXIMUM_FAR_AHEAD) : std::vector<Vector3>{};
			for (const ecs::Entity entity : layers) {
				std::unique_ptr<LayerStream> &layer = Layers[entity];
				const bool fresh = layer == nullptr;
				if (fresh) {
					// A cloned layer brings its model's plants along.
					Sweep(store, entity);
					layer = std::make_unique<LayerStream>(entity);
				}
				if (layer->TakeAdrift()) layer->TakeBatches(Ending);
				layer->Step(
					store,
					Pool,
					role,
					budget,
					held,
					cameras,
					Watched ? all.subspan(Bodies) : held,
					Through,
					ahead,
					farAhead,
					moved || fresh,
					species
				);
			}
			TellWoods(store);
		}

		void Refresh(ecs::Entity which) {
			for (const auto &[entity, layer] : Layers)
				if (which == ecs::NULL_ENTITY || which == entity) layer->Refresh();
		}

		void Shift(const Vector3 &delta) {
			for (std::vector<Vector3> *places : {&Viewers, &Before})
				for (Vector3 &viewer : *places)
					viewer = viewer + delta;
			for (scene::ViewThrough &view : Through)
				view.Place = view.Place + delta;
			for (const auto &[entity, layer] : Layers)
				layer->Shift(delta);
		}

		VegetationStats Stats(ecs::Entity which) const {
			const auto layer = Layers.find(which);
			return layer == Layers.end() ? VegetationStats{} : layer->second->Stats();
		}

		void AppendStanding(
			const Vector3 &centre, float radius, ecs::Entity which, bool ground, std::vector<PlantNear> &out
		) const {
			for (const auto &[entity, layer] : Layers)
				if (which == ecs::NULL_ENTITY || which == entity)
					layer->AppendStanding(centre, radius, ground, out);
		}

		std::span<const ecs::Entity> Moving(ecs::Entity which) const {
			const auto layer = Layers.find(which);
			return layer == Layers.end() ? std::span<const ecs::Entity>{} : layer->second->Moving();
		}

		std::shared_ptr<const scene::ScatterGround> Paint(const ecs::Store &store, const core::Name &mask) {
			auto &held = Painted[mask.Id()];
			held = scene::HoldScatterGround(store, mask, held);
			return held;
		}

		bool Empty() const {
			return Layers.empty() && Ending.empty();
		}

	  private:
		struct ByIdentity {
			bool operator()(ecs::Entity a, ecs::Entity b) const {
				return a.Id < b.Id;
			}
		};

		// How many cameras `ViewerPositions` has, which come first.
		static size_t CamerasOf(const ecs::Store &store) {
			const auto *const camera = store.Resource<scene::ActiveCamera>();
			return camera != nullptr && camera->Entity != ecs::NULL_ENTITY && store.Alive(camera->Entity) &&
						   store.Has<scene::Transform>(camera->Entity)
					   ? 1
					   : 0;
		}

		// Says how the woods of the layer that reaches furthest go on past its last tree.
		void TellWoods(ecs::Store &store) const {
			std::shared_ptr<const scene::FarWoods> woods;
			LayerStream *from = nullptr;
			for (const auto &[entity, layer] : Layers)
				if (const auto &own = layer->Woods();
					own != nullptr && (woods == nullptr || own->From > woods->From)) {
					woods = own;
					from = layer.get();
				}
			std::vector<scene::BareSquare> bare;
			if (from != nullptr) from->AppendBare(store.Time().Tick, bare);
			static const std::vector<scene::ClearedPlace> NONE;
			const std::vector<scene::ClearedPlace> &cleared = from != nullptr ? from->ClearedPlaces() : NONE;
			const auto *const told = store.Resource<scene::FarWoodsShown>();
			static const scene::FarWoodsShown NOTHING;
			const scene::FarWoodsShown &was = told != nullptr ? *told : NOTHING;
			const bool sameBare = was.Bare != nullptr ? *was.Bare == bare : bare.empty();
			const bool sameCleared = was.Cleared != nullptr ? *was.Cleared == cleared : cleared.empty();
			if (was.Woods == woods && sameBare && sameCleared) return;
			scene::FarWoodsShown shown{std::move(woods), nullptr, was.Cleared};
			if (!bare.empty())
				shown.Bare = std::make_shared<const std::vector<scene::BareSquare>>(std::move(bare));
			if (!sameCleared)
				shown.Cleared = cleared.empty()
									? nullptr
									: std::make_shared<const std::vector<scene::ClearedPlace>>(cleared);
			store.SetResource(std::move(shown));
		}

		// Keeps how each viewer moves, in metres a tick over the ground.
		void FollowMotion(const std::vector<Vector3> &viewers, const scene::PlanetSet &planets) {
			if (Before.size() != viewers.size()) {
				Motion.assign(viewers.size(), {});
				Flight.assign(viewers.size(), {});
			} else {
				for (size_t index = 0; index < viewers.size(); ++index) {
					Vector3 step = viewers[index] - Before[index];
					if (planets.Any()) {
						const bool goes = step.MagnitudeSquared() < LEAP_ROUND * LEAP_ROUND;
						Flight[index] = goes ? Flight[index] + (step - Flight[index]) * FOLLOW : Vector3{};
						const Vector3 &at = viewers[index];
						const Vector3 up = planets.UpAt({double(at.X), double(at.Y), double(at.Z)});
						step = step - up * step.Dot(up);
					} else {
						step.Y = 0.0f;
					}
					if (step.MagnitudeSquared() < LEAP * LEAP)
						Motion[index] = Motion[index] + (step - Motion[index]) * FOLLOW;
					else
						Motion[index] = {};
				}
			}
			Before = viewers;
		}

		// Where the fast ones among those plants are drawn for will soon be.
		std::vector<Vector3> Ahead(const std::vector<Vector3> &motion, float ticks, float furthest) const {
			std::vector<Vector3> out;
			for (size_t index = Watched ? Bodies : 0; index < Viewers.size(); ++index) {
				Vector3 way = motion[index] * ticks;
				const float far = way.Magnitude();
				if (!(far >= CHUNK_EXTENT)) continue;
				if (far > furthest) way = way * (furthest / far);
				out.push_back(Viewers[index] + way);
			}
			return out;
		}

		static bool InWorkspace(const ecs::Store &store, ecs::Entity entity) {
			const ecs::Entity workspace =
				scene::ServiceOf(store, ecs::Classes::Find(core::Name("Workspace")));
			for (ecs::Entity at = entity; at != ecs::NULL_ENTITY; at = store.ParentOf(at))
				if (at == workspace) return true;
			return false;
		}

		static void Sweep(ecs::Store &store, ecs::Entity layer) {
			std::vector<ecs::Entity> leftovers;
			store.EachChild(layer, [&](ecs::Entity child) {
				if (store.Has<VegetationRow>(child)) leftovers.push_back(child);
			});
			for (const ecs::Entity child : leftovers)
				store.DestroyInstance(child);
		}

		void End(ecs::Store &store, LayerStream &layer) {
			layer.Clear(store, Pool);
			layer.TakeBatches(Ending);
		}

		FieldPool Pool;
		VegetationRole Role = VegetationRole::Presented;
		// Those in the world first, and how many they are.
		std::vector<Vector3> Viewers;
		// What those that are drawn for see through mouths.
		std::vector<scene::ViewThrough> Through;
		size_t Bodies = 0;
		// Where each was a tick ago, and how it moves.
		std::vector<Vector3> Before;
		std::vector<Vector3> Motion;
		// The same with up and down, in a world of round ground.
		std::vector<Vector3> Flight;
		// Whether the rest are eyes that draw in place of those in the world.
		bool Watched = false;
		// What is painted with each mask some layer names.
		std::map<uint32_t, std::shared_ptr<const scene::ScatterGround>> Painted;
		std::map<ecs::Entity, std::unique_ptr<LayerStream>, ByIdentity> Layers;
		// Cancelled work that has not stopped yet.
		Batches Ending;
	};

	namespace {
		// The world's streamer, made when it has none. Held by the caller, because a
		// resource may move while instances are made.
		std::shared_ptr<Streamer> StreamerOf(ecs::Store &store) {
			auto *state = store.ResourceMutable<VegetationState>();
			if (state == nullptr) {
				store.Observe<VegetationSpecies>();
				store.SetResource(VegetationState{});
				state = store.ResourceMutable<VegetationState>();
			}
			if (state->Held == nullptr || state->Held->World != store.Identity())
				state->Held = std::make_shared<Streamer>(store.Identity());
			return state->Held;
		}
	}

	void SetVegetationOnlookers(ecs::Store &store, VegetationOnlookers onlookers) {
		const auto *held = store.Resource<VegetationOnlookers>();
		if (held != nullptr && *held == onlookers) return;
		store.SetResource(std::move(onlookers));
	}

	void StreamVegetation(ecs::Store &store, VegetationRole role, const VegetationBudget &budget) {
		ENGINE_PROFILE_CAT("vegetation", core::ProfileCategory::Terrain);
		if (!store.HasResource<VegetationState>() && store.CountMatching<VegetationLayer>() == 0) return;
		StreamerOf(store)->Step(store, role, budget);
	}

	std::shared_ptr<const scene::ScatterGround> PaintedGround(ecs::Store &store, const core::Name &mask) {
		return StreamerOf(store)->Paint(store, mask);
	}

	void RegisterVegetationSystem(ecs::Scheduler &scheduler, VegetationRole role) {
		// After the terrain's chunks, whose paint it reads, and before physics takes
		// in the trunks.
		scheduler.Add(
			"vegetation.stream",
			ecs::Phase::PreSimulation,
			[role](ecs::Store &store) { StreamVegetation(store, role); },
			ecs::SystemOrder{{}, {"scene.terrain"}, {"physics.editable-mesh"}}
		);
		scheduler.SetCategory("vegetation.stream", core::ProfileCategory::Terrain);
		// Who went where in the tick before, for the plants they went through.
		scheduler.Add(
			"vegetation.trample",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { scene::StepTrample(store, TrailSecondsOf(store)); },
			ecs::SystemOrder{{}, {"vegetation.stream"}, {}}
		);
		scheduler.SetCategory("vegetation.trample", core::ProfileCategory::Terrain);
	}

	float TrailSecondsOf(ecs::Store &store) {
		float longest = 0.0f;
		if (store.CountMatching<VegetationLayer>() == 0) return longest;
		store.Each<const VegetationLayer>([&](ecs::Entity, const VegetationLayer &layer) {
			if (layer.Enabled && layer.Bend && layer.BendStrength > 0.0f)
				longest = std::max(longest, layer.TrailSeconds);
		});
		return longest;
	}

	VegetationStats StatsOf(const ecs::Store &store, ecs::Entity layer) {
		const auto *state = store.Resource<VegetationState>();
		return state == nullptr || state->Held == nullptr ? VegetationStats{} : state->Held->Stats(layer);
	}

	std::span<const ecs::Entity> MovingGround(const ecs::Store &store, ecs::Entity layer) {
		const auto *state = store.Resource<VegetationState>();
		if (state == nullptr || state->Held == nullptr) return {};
		return state->Held->Moving(layer);
	}

	void AppendStanding(
		const ecs::Store &store,
		const Vector3 &centre,
		float radius,
		ecs::Entity layer,
		bool ground,
		std::vector<PlantNear> &out
	) {
		const auto *state = store.Resource<VegetationState>();
		if (state == nullptr || state->Held == nullptr) return;
		state->Held->AppendStanding(centre, radius, layer, ground, out);
	}

	uint64_t NextVegetationEvent(const ecs::Store &store) {
		const auto *log = store.Resource<VegetationLog>();
		return log == nullptr ? 1 : log->Next;
	}

	std::vector<VegetationEvent> TakeVegetationEvents(const ecs::Store &store, uint64_t &cursor) {
		std::vector<VegetationEvent> out;
		const auto *log = store.Resource<VegetationLog>();
		if (log == nullptr || log->Next == cursor) return out;
		std::ranges::copy_if(log->Recent, std::back_inserter(out), [&](const VegetationEvent &event) {
			return event.Sequence >= cursor;
		});
		cursor = log->Next;
		return out;
	}

	void RefreshVegetation(ecs::Store &store, ecs::Entity layer) {
		if (auto *state = store.ResourceMutable<VegetationState>();
			state != nullptr && state->Held != nullptr)
			state->Held->Refresh(layer);
	}

	void ShiftVegetation(ecs::Store &store, const Vector3 &delta) {
		// Written by `Set` and not through a reference: replication compares every
		// row of a type that ever handed one out, each tick from then on.
		std::vector<std::pair<ecs::Entity, VegetationClearings>> moved;
		store.Each<const VegetationClearings>([&](ecs::Entity layer, const VegetationClearings &clearings) {
			if (!clearings.Spheres.empty()) moved.emplace_back(layer, clearings);
		});
		for (auto &[layer, clearings] : moved) {
			for (VegetationClearing &clearing : clearings.Spheres)
				clearing.Centre = clearing.Centre + delta;
			store.Set(layer, clearings);
		}
		if (auto *state = store.ResourceMutable<VegetationState>();
			state != nullptr && state->Held != nullptr)
			state->Held->Shift(delta);
	}
}
