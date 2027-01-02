#include "Assemblies.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "WorldResource.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyRates.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/BodyRate.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

namespace engine::physics {
	namespace {
		using core::Vector3;
		using ecs::Entity;
		using scene::BodyRate;

		// Bodies to a worker. One costs about 60 ns under eight volumes.
		constexpr size_t RATE_GRAIN = 256;

		// What a walk notes of a row whose rate is another now: that, or that time let it go.
		constexpr uint8_t TURNED = 1, LET_GO = 2;

		struct RateAnswer {
			float Rate = 1.0f;
			bool KeepsPush = true;
			bool operator==(const RateAnswer &) const = default;
		};

		// A walk over constant columns changes nothing, and only the store's signature says
		// otherwise.
		template <class Row> bool HasAny(const ecs::Store &store) {
			return const_cast<ecs::Store &>(store).Query<const Row>().Count() != 0;
		}

		// What is asked for each body: the volumes, the things with a time of their own and the
		// welded sets, looked up once.
		class RateSource {
		  public:
			// Whether any body could have another rate than one.
			static bool Needed(const ecs::Store &store) {
				return scene::TimeFieldOf(store) != nullptr || HasAny<scene::LocalTime>(store);
			}

			explicit RateSource(const ecs::Store &store) : Store(store) {
				if (const scene::TimeField *field = scene::TimeFieldOf(store)) Field = *field;
				for (size_t at = 0; at < Field.Count; at++)
					Drops = Drops || !Field.Volumes[at].KeepsPush;
				if (HasAny<scene::LocalTime>(store)) ListCarriers();
				World = PreparedWorld(store);
				if (World != nullptr) Assemblies = &PipelineInternals::Solver(*World).Assemblies;
			}

			// Works out every welded set at once, for a walk over all bodies.
			void AskAssemblies() {
				if (Assemblies == nullptr) return;
				Asked.resize(Assemblies->List.size());
				for (size_t at = 0; at < Asked.size(); at++)
					Asked[at] = OfAssembly(Assemblies->List[at]);
			}

			RateAnswer Of(Entity body, const Vector3 &place) const {
				if (Assemblies != nullptr && !Assemblies->List.empty()) {
					const Entity root = World->RigidAssemblyRoot(body);
					const RigidAssembly *assembly =
						root == ecs::NULL_ENTITY ? nullptr : Assemblies->Find(root);
					if (assembly != nullptr) {
						const size_t at = static_cast<size_t>(assembly - Assemblies->List.data());
						return at < Asked.size() ? Asked[at] : OfAssembly(*assembly);
					}
				}
				return At(TimeOf(body), place);
			}

		  private:
			struct Carrier {
				Entity Thing;
				scene::LocalTimeScale Time;
			};

			// The things a `LocalTime` is right under, by id.
			void ListCarriers() {
				const_cast<ecs::Store &>(Store).Each<const scene::LocalTime>(
					[&](Entity row, const scene::LocalTime &own) {
						const Entity under = Store.ParentOf(row);
						if (own.Enabled && under != ecs::NULL_ENTITY)
							Carriers.push_back({under, scene::LocalTimeOf(Store, under)});
					}
				);
				std::sort(Carriers.begin(), Carriers.end(), [](const Carrier &a, const Carrier &b) {
					return a.Thing.Id < b.Thing.Id;
				});
			}

			// `scene::LocalTimeOf`, without a walk over the children of everything above.
			const scene::LocalTimeScale *OwnTimeOf(Entity body) const {
				for (Entity up = body; up != ecs::NULL_ENTITY; up = Store.ParentOf(up)) {
					const auto found = std::lower_bound(
						Carriers.begin(), Carriers.end(), up, [](const Carrier &entry, Entity wanted) {
							return entry.Thing.Id < wanted.Id;
						}
					);
					if (found != Carriers.end() && found->Thing == up) return &found->Time;
				}
				return nullptr;
			}

			scene::LocalTimeScale TimeOf(Entity body) const {
				const scene::LocalTimeScale *own = Carriers.empty() ? nullptr : OwnTimeOf(body);
				return own == nullptr ? scene::LocalTimeScale{} : *own;
			}

			// One for the set: that of the root, or of the first part after it with a time of
			// its own.
			RateAnswer OfAssembly(const RigidAssembly &assembly) const {
				const scene::Transform *root = Store.Get<scene::Transform>(assembly.Root);
				if (root == nullptr) return {};
				const scene::LocalTimeScale *own = nullptr;
				for (uint32_t at = 0; at < assembly.MemberCount && own == nullptr && !Carriers.empty(); at++)
					own = OwnTimeOf(Assemblies->Members[assembly.FirstMember + at].Part);
				return At(
					own == nullptr ? scene::LocalTimeScale{} : *own,
					root->Frame.PointToWorldSpace(assembly.Centre)
				);
			}

			RateAnswer At(const scene::LocalTimeScale &own, const Vector3 &place) const {
				RateAnswer answer{own.RateAt(Field, place), true};
				if (!(answer.Rate >= scene::STILL_TIME_RATE)) answer.Rate = 0.0f;
				for (size_t at = 0; Drops && own.Volumes && at < Field.Count; at++)
					if (!Field.Volumes[at].KeepsPush && Field.WeightAt(at, place) > 0.0f)
						answer.KeepsPush = false;
				return answer;
			}

			const ecs::Store &Store;
			scene::TimeField Field;
			// Whether any volume takes the momentum away.
			bool Drops = false;
			std::vector<Carrier> Carriers;
			const PhysicsWorld *World = nullptr;
			const AssemblySet *Assemblies = nullptr;
			std::vector<RateAnswer> Asked;
		};

		bool Older(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		// Wakes what fell asleep against `body` while it stood still.
		void LetGo(ecs::Store &store, Entity body) {
			PhysicsWorld *world = PreparedWorldMutable(store);
			if (world == nullptr) return;
			SleepGroups &sleep = PipelineInternals::Solver(*world).Sleep;
			sleep.Pairs.Each(body, [&sleep](uint32_t slot) { sleep.Disturb(sleep.Contacts[slot].Group); });
		}

		void Give(ecs::Store &store, Entity body, const RateAnswer &answer) {
			const bool held = scene::BodyRateOf(store, body) == 0.0f;
			scene::SetBodyRate(store, body, answer.Rate, answer.KeepsPush);
			if (held && answer.Rate > 0.0f) LetGo(store, body);
		}

		// Takes the rows off what no longer moves in Workspace, which has the world's time.
		void DropStale(ecs::Store &store) {
			std::vector<Entity> stale;
			const auto list = [&stale](Entity body, const BodyRate &) { stale.push_back(body); };
			store.Query<const BodyRate>().Without<scene::Motion>().Each(list);
			store.Query<const BodyRate>().With<scene::Motion, scene::OutsideWorld>().Each(list);
			store.Query<const BodyRate>()
				.With<scene::Motion>()
				.Without<scene::Simulated, scene::OutsideWorld>()
				.Each(list);
			std::sort(stale.begin(), stale.end(), Older);
			for (const Entity body : stale)
				scene::SetBodyRate(store, body, 1.0f);
		}

		// What a walk over bodies found, by row.
		struct RateRows {
			std::vector<Entity> Bodies;
			std::vector<RateAnswer> Answers;
			// Whether the answer is another than the row says.
			std::vector<uint8_t> Turned;

			void Resize(size_t count) {
				Bodies.resize(count);
				Answers.resize(count);
				Turned.assign(count, 0);
			}
		};

		// Only what the solver moves. What a script moves has the time of the world.
		RateAnswer AnswerOf(
			const RateSource &source,
			Entity body,
			const scene::Transform &placed,
			const scene::RigidBody &kind
		) {
			return kind.Kind == scene::BodyKind::Dynamic ? source.Of(body, placed.Frame.Position)
														 : RateAnswer{};
		}

		// Gives a row to each body that has none and needs one.
		void MarkNew(ecs::Store &store, const RateSource &source) {
			static thread_local RateRows owned;
			RateRows &rows = owned;
			auto bodies = store.Query<const scene::Motion, const scene::Transform, const scene::RigidBody>();
			(void)bodies.With<scene::Simulated>();
			(void)bodies.Without<BodyRate, scene::CharacterRoot, scene::OutsideWorld, scene::Suspended>();
			rows.Resize(bodies.Count());
			bodies.EachBatchEntitiesParallel(
				[&source, &rows](
					size_t first,
					size_t count,
					const Entity *entities,
					const scene::Motion *,
					const scene::Transform *places,
					const scene::RigidBody *kinds
				) {
					for (size_t at = 0; at < count; at++) {
						rows.Bodies[first + at] = entities[at];
						rows.Answers[first + at] = AnswerOf(source, entities[at], places[at], kinds[at]);
					}
				},
				RATE_GRAIN
			);
			std::vector<std::pair<Entity, RateAnswer>> fresh;
			for (size_t at = 0; at < rows.Bodies.size(); at++)
				if (rows.Answers[at].Rate != 1.0f) fresh.emplace_back(rows.Bodies[at], rows.Answers[at]);
			// By entity, so the order does not say in which table each was.
			std::sort(fresh.begin(), fresh.end(), [](const auto &a, const auto &b) {
				return Older(a.first, b.first);
			});
			for (const auto &[body, answer] : fresh)
				scene::SetBodyRate(store, body, answer.Rate, answer.KeepsPush);
		}

		// Brings the rows there are up to date. Nothing is written where nothing changed.
		void UpdateMarked(ecs::Store &store, const RateSource &source) {
			static thread_local RateRows owned;
			RateRows &rows = owned;
			auto bodies = store.Query<
				const scene::Motion,
				const scene::Transform,
				const scene::RigidBody,
				const BodyRate>();
			(void)bodies.With<scene::Simulated>();
			(void)bodies.Without<scene::CharacterRoot, scene::OutsideWorld, scene::Suspended>();
			rows.Resize(bodies.Count());
			std::atomic<bool> any{false};
			bodies.EachBatchEntitiesParallel(
				[&source, &rows, &any](
					size_t first,
					size_t count,
					const Entity *entities,
					const scene::Motion *,
					const scene::Transform *places,
					const scene::RigidBody *kinds,
					const BodyRate *rates
				) {
					for (size_t at = 0; at < count; at++) {
						const RateAnswer answer = AnswerOf(source, entities[at], places[at], kinds[at]);
						rows.Bodies[first + at] = entities[at];
						rows.Answers[first + at] = answer;
						if (answer == RateAnswer{rates[at].Rate, rates[at].KeepsPush}) continue;
						rows.Turned[first + at] = rates[at].Held() && answer.Rate > 0.0f ? LET_GO : TURNED;
						any.store(true, std::memory_order_relaxed);
					}
				},
				RATE_GRAIN
			);
			if (!any.load(std::memory_order_relaxed)) return;
			// The same tables in the same order, so a row is found by its place.
			auto writes =
				store.Query<scene::Motion, const scene::Transform, const scene::RigidBody, BodyRate>();
			(void)writes.With<scene::Simulated>();
			(void)writes.Without<scene::CharacterRoot, scene::OutsideWorld, scene::Suspended>();
			writes.EachBatchParallel(
				[&rows](
					size_t first,
					size_t count,
					scene::Motion *motions,
					const scene::Transform *,
					const scene::RigidBody *,
					BodyRate *rates
				) {
					for (size_t at = 0; at < count; at++) {
						if (rows.Turned[first + at] == 0) continue;
						const RateAnswer &answer = rows.Answers[first + at];
						scene::TurnRate(motions[at], rates[at], answer.Rate, answer.KeepsPush);
					}
				},
				RATE_GRAIN
			);
			std::vector<Entity> even, freed;
			for (size_t at = 0; at < rows.Bodies.size(); at++) {
				if (rows.Turned[at] == 0) continue;
				store.MarkChanged<scene::Motion>(rows.Bodies[at]);
				store.MarkChanged<BodyRate>(rows.Bodies[at]);
				if (rows.Turned[at] == LET_GO) freed.push_back(rows.Bodies[at]);
				if (rows.Answers[at].Rate == 1.0f) even.push_back(rows.Bodies[at]);
			}
			std::sort(freed.begin(), freed.end(), Older);
			for (const Entity body : freed)
				LetGo(store, body);
			std::sort(even.begin(), even.end(), Older);
			for (const Entity body : even)
				store.Remove<BodyRate>(body);
		}

		// A character's root, which its controller moves: kinematic, and few.
		void UpdateCharacters(ecs::Store &store, const RateSource &source) {
			std::vector<std::pair<Entity, RateAnswer>> found;
			store.Query<const scene::Motion, const scene::Transform, const scene::RigidBody>()
				.With<scene::CharacterRoot>()
				.Without<scene::OutsideWorld, scene::Suspended>()
				.Each([&](Entity body,
						  const scene::Motion &,
						  const scene::Transform &placed,
						  const scene::RigidBody &) {
					found.emplace_back(body, source.Of(body, placed.Frame.Position));
				});
			std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
				return Older(a.first, b.first);
			});
			for (const auto &[body, answer] : found)
				Give(store, body, answer);
		}

		// Counted and not gauged, so that they end with the last volume.
		void Report(ecs::Store &store) {
			const scene::TimeField *field = scene::TimeFieldOf(store);
			size_t bodies = 0, held = 0;
			store.Each<const BodyRate>([&](Entity, const BodyRate &rate) {
				bodies++;
				held += rate.Held() ? 1 : 0;
			});
			core::Metrics::Count("time.volumes", field == nullptr ? size_t{0} : field->Count);
			core::Metrics::Count("time.bodies", bodies);
			core::Metrics::Count("time.held", held);
		}
	}

	void SyncBodyRates(ecs::Store &store) {
		if (store.AdoptOnly()) return;
		const bool marked = scene::AnyBodyRate(store);
		if (!marked && !RateSource::Needed(store)) return;
		ENGINE_PROFILE_CAT("physics.body-rates", core::ProfileCategory::Physics);
		if (marked) DropStale(store);
		RateSource source(store);
		source.AskAssemblies();
		if (marked) UpdateMarked(store, source);
		MarkNew(store, source);
		UpdateCharacters(store, source);
		Report(store);
	}

	void SyncBodyRates(ecs::Store &store, std::span<const ecs::Entity> bodies) {
		if (bodies.empty() || (!scene::AnyBodyRate(store) && !RateSource::Needed(store))) return;
		const RateSource source(store);
		for (const Entity body : bodies) {
			const scene::Transform *placed = store.Get<scene::Transform>(body);
			const scene::RigidBody *kind = store.Get<scene::RigidBody>(body);
			if (placed == nullptr || kind == nullptr) continue;
			const bool moves =
				(kind->Kind == scene::BodyKind::Dynamic && store.Has<scene::Simulated>(body)) ||
				store.Has<scene::CharacterRoot>(body);
			const bool here = !store.Has<scene::OutsideWorld>(body);
			Give(store, body, moves && here ? source.Of(body, placed->Frame.Position) : RateAnswer{});
		}
	}

	void SyncBodyRate(ecs::Store &store, ecs::Entity body) {
		SyncBodyRates(store, std::span(&body, 1));
	}
}
