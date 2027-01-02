#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::effects {

	using core::Vector3;
	using ecs::Entity;
	using Action = EffectRuns::Action;
	using Row = EffectRuns::Row;
	using Plan = EffectRuns::Plan;

	namespace {
		// The first byte of every written row.
		constexpr uint8_t EFFECT_FORMAT = 1;
		// The same of an event's row, and of one from before events could share out the
		// particles of a burst, which ends early.
		//@{
		constexpr uint8_t EVENT_FORMAT = 2;
		constexpr uint8_t OLDER_EVENT_FORMAT = 1;
		//@}

		// How late an event may still happen: a player who sees an effect start a few
		// ticks after it did sees all of it, and one who joins seconds later does not
		// hear every sound at once.
		constexpr double CATCH_UP_SECONDS = 0.25;

		// Whether this machine may write the entity's own rows.
		bool OwnsEffect(const ecs::Store &store, Entity effect) {
			return !store.AdoptOnly() || ecs::Store::IsPredicted(effect);
		}

		// Seconds into the effect the row says it is now.
		double RowPosition(const ecs::Store &store, Entity effect, const EffectPlayback &row) {
			const VisualEffect *authored = store.Get<VisualEffect>(effect);
			const double age = world::SecondsSinceTick(store, row.Tick, row.Step, OwnsEffect(store, effect));
			return row.Position +
				   age * (authored == nullptr ? 1.0 : static_cast<double>(authored->TimeScale));
		}

		Action ActionOf(const ecs::Store &store, Entity target) {
			if (store.Get<ParticleEmitter>(target) != nullptr) return Action::Emit;
			if (store.Get<ProjectedDecal>(target) != nullptr) return Action::Stamp;
			if (store.Get<scene::Sound>(target) != nullptr) return Action::Sound;
			if (store.Get<VisualEffect>(target) != nullptr) return Action::Effect;
			if (store.Get<scene::Light>(target) != nullptr) return Action::Lamp;
			if (store.Get<Beam>(target) != nullptr || store.Get<Trail>(target) != nullptr)
				return Action::Ribbon;
			return Action::None;
		}

		// Whether what is started stays on for a while instead of happening once.
		bool Lasts(Action does) {
			return does == Action::Lamp || does == Action::Ribbon;
		}

		// Lengths already worked out, by effect and depth. Effects may start each other
		// in a circle, and without it every way round is walked.
		using KnownLengths =
			std::unordered_map<uint64_t, std::array<std::optional<double>, MAX_EFFECT_DEPTH>>;

		double LengthWithin(const ecs::Store &store, Entity effect, int depth, KnownLengths &known);

		double
		EventLengthWithin(const ecs::Store &store, const EffectEvent &event, int depth, KnownLengths &known) {
			const double repeats = static_cast<double>(std::max(event.Repeat, 1) - 1) *
								   static_cast<double>(std::max(event.Interval, 0.0f));
			if (event.Target == ecs::NULL_ENTITY || !store.Alive(event.Target)) return repeats;
			const Action does = ActionOf(store, event.Target);
			if (Lasts(does))
				return repeats + static_cast<double>(event.Duration) + static_cast<double>(event.FadeTime);
			if (does == Action::Emit) return repeats + static_cast<double>(event.Duration);
			if (does == Action::Effect) return repeats + LengthWithin(store, event.Target, depth + 1, known);
			return repeats;
		}

		double LengthWithin(const ecs::Store &store, Entity effect, int depth, KnownLengths &known) {
			const VisualEffect *authored = store.Get<VisualEffect>(effect);
			if (authored == nullptr || depth >= MAX_EFFECT_DEPTH) return 0.0;
			if (authored->Duration > 0.0f) return authored->Duration;
			// Only an effect inside another can be met twice.
			if (depth > 0) {
				const auto found = known.find(effect.Id);
				if (found != known.end() && found->second[depth]) return *found->second[depth];
			}
			double length = 0.0;
			store.EachChild(effect, [&](Entity child) {
				const EffectEvent *event = store.Get<EffectEvent>(child);
				if (event == nullptr || !event->Enabled || event->Trigger != EffectTrigger::Time) return;
				length = std::max(
					length, static_cast<double>(event->Time) + EventLengthWithin(store, *event, depth, known)
				);
			});
			if (depth > 0) known[effect.Id][depth] = length;
			return length;
		}

		// A value in [0, 1) for one happening of one event, by SplitMix64's finaliser.
		// The same on every machine that sees the same instances.
		float ChanceOf(Entity event, uint64_t happening) {
			uint64_t z = (event.Id * 0x9E3779B97F4A7C15ull) ^ ((happening + 1) * 0xD6E8FEB86659FD93ull);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return static_cast<float>((z ^ (z >> 31)) >> 40) * (1.0f / 16777216.0f);
		}

		// The events of an effect in tree order, and whether that is all of them.
		bool EventsOf(const ecs::Store &store, Entity effect, std::vector<Row> &rows) {
			rows.clear();
			bool all = true;
			store.EachChild(effect, [&](Entity child) {
				const EffectEvent *event = store.Get<EffectEvent>(child);
				if (event == nullptr || !event->Enabled || event->Target == ecs::NULL_ENTITY ||
					!store.Alive(event->Target))
					return;
				if (rows.size() < MAX_EFFECT_EVENTS)
					rows.push_back({child, *event, ActionOf(store, event->Target)});
				else
					all = false;
			});
			return all;
		}

		// Moves on when any effect or event is written, comes, goes or changes parent.
		uint64_t AuthoredVersion(const ecs::Store &store) {
			return 1 + store.ComponentChangeVersion<EffectEvent>() +
				   store.ComponentChangeVersion<VisualEffect>() +
				   store.ComponentChangeVersion<ecs::Hierarchy>() +
				   store.ComponentMembershipVersion<ecs::Hierarchy>();
		}

		// What an effect says, read again when it may have changed.
		Plan &PlanOf(const ecs::Store &store, EffectRuns &runs, Entity effect) {
			Plan &plan = runs.Plans[effect.Id];
			const uint64_t version = AuthoredVersion(store);
			if (std::exchange(plan.Authored, version) == version) return plan;
			plan.Lengths = {};
			const bool fits = EventsOf(store, effect, plan.Rows);
			// Without rows or a length it is over at once, looped or not.
			if (!fits) plan.Rows.clear();
			plan.Watches = std::ranges::any_of(plan.Rows, [](const Row &row) {
				return row.Event.Trigger == EffectTrigger::ParticleLived;
			});
			if (fits) {
				runs.Overfull.erase(effect.Id);
				return plan;
			}
			plan.Lengths.fill(0.0);
			if (!runs.Overfull.insert(effect.Id).second) return plan;
			const core::Name name = store.InstanceNameOf(effect);
			ENGINE_WARN(
				"visual effect '{}' has more than {} events and does not play",
				name.IsValid() ? name.Text() : "without a name",
				MAX_EFFECT_EVENTS
			);
			return plan;
		}

		double LengthOf(const ecs::Store &store, Entity effect, Plan &plan, int depth) {
			std::optional<double> &length = plan.Lengths[static_cast<size_t>(depth)];
			if (!length) {
				KnownLengths known;
				length = LengthWithin(store, effect, depth, known);
			}
			return *length;
		}

		// Whether an effect does something when `emitter`'s particles come, live or go.
		bool Follows(const std::vector<Row> &rows, Entity emitter) {
			return std::ranges::any_of(rows, [&](const Row &row) {
				return row.Event.Trigger != EffectTrigger::Time && row.Event.Source == emitter;
			});
		}

		// Whether an event cares for the particle of that number in its burst.
		bool Picks(const EffectEvent &event, uint32_t number) {
			const auto every = static_cast<uint32_t>(std::max(event.Every, 1));
			return number % every == static_cast<uint32_t>(std::max(event.Skip, 0)) % every;
		}

		// How many particles of a burst of `count` it cares for.
		double PickedOf(const EffectEvent &event, double count) {
			const auto every = static_cast<double>(std::max(event.Every, 1));
			const double skipped = std::fmod(static_cast<double>(std::max(event.Skip, 0)), every);
			return std::max(std::ceil((count - skipped) / every), 0.0);
		}

		// Whether an event may happen in an effect played this deep inside others.
		bool Reaches(const EffectEvent &event, int depth) {
			return event.MaxDepth <= 0 || depth < event.MaxDepth;
		}

		uint32_t RevisionOf(const ecs::Store &store, Entity effect) {
			const EffectPlayback *row = store.Get<EffectPlayback>(effect);
			return row == nullptr ? 0 : row->Revision;
		}

		// Where something happens that is not at the effect's own parts, and what it is
		// handed on.
		struct Place {
			Vector3 Position;
			Vector3 Velocity;
			float Scale = 1.0f;
			// The particle that what follows may go along with, or 0.
			uint64_t Particle = 0;
			// A number of the particle's own, for what is left to chance.
			uint32_t Draw = 0;
		};

		// One play of an effect: which, how deep inside others, and where, or null for
		// its own place.
		struct Stage {
			Entity Effect;
			int Depth = 0;
			const std::vector<Row> &Rows;
			const Place *At = nullptr;
		};

		// The share handed on by an event, held to what a size or a speed can be.
		float ScaledBy(float scale, const EffectEvent &event) {
			const float product = scale * event.Scale;
			return std::isfinite(product) ? std::clamp(product, 0.0f, 100.0f) : 1.0f;
		}

		void Raise(EffectRuns &runs, Entity target, float value) {
			if (!(value > 0.0f)) return;
			float &level = runs.Levels[target.Id];
			level = std::max(level, value);
		}

		// How far on something is that stays for `duration` and goes out over `fade`.
		float LevelAt(double age, float duration, float fade) {
			if (age < static_cast<double>(duration)) return 1.0f;
			if (!(fade > 0.0f)) return 0.0f;
			return std::clamp(
				1.0f - static_cast<float>(age - static_cast<double>(duration)) / fade, 0.0f, 1.0f
			);
		}

		// How the particles start that an event asks for.
		ParticleStart StartOf(const Stage &stage, const EffectEvent &event) {
			ParticleStart start;
			start.Scale = ScaledBy(stage.At == nullptr ? 1.0f : stage.At->Scale, event);
			if (stage.At != nullptr) {
				start.Placed = true;
				start.Position = stage.At->Position;
				start.Velocity = stage.At->Velocity * event.VelocityInheritance;
			}
			return start;
		}

		// Asks an emitter for particles, following them when the effect cares.
		void Ask(
			ecs::Store &store, EffectRuns &runs, const Stage &stage, const EffectEvent &event, uint32_t count
		) {
			ParticleStart start = StartOf(stage, event);
			start.Follower = Follows(stage.Rows, event.Target) ? stage.Effect : ecs::NULL_ENTITY;
			start.Depth = static_cast<uint8_t>(stage.Depth);
			count = std::min<uint32_t>(count, MAX_EVENT_PARTICLES);
			if (!EmitParticlesAt(store, event.Target, count, start)) runs.Refused++;
		}

		// Does what an event does once.
		void Happen(ecs::Store &store, EffectRuns &runs, const Stage &stage, const Row &row) {
			const EffectEvent &event = row.Event;
			const Entity target = event.Target;
			const Place *const at = stage.At;
			// What an earlier event of this tick took away.
			if (!store.Alive(target) || !Reaches(event, stage.Depth)) return;
			const uint64_t rides = at != nullptr && event.FollowParticle ? at->Particle : 0;
			if (row.Does == Action::Emit) {
				Ask(store, runs, stage, event, static_cast<uint32_t>(std::max(event.Count, 0)));
			} else if (row.Does == Action::Stamp) {
				core::CFrame place = scene::ResolveAttachment(store, target);
				if (at != nullptr) place.Position = at->Position;
				if (!StampDecal(store, target, place)) runs.Refused++;
			} else if (row.Does == Action::Sound) {
				if (at == nullptr) {
					(void)scene::PlaySound(store, target);
					return;
				}
				const Entity copy = runs.Voices.size() < MAX_EFFECT_VOICES
										? scene::PlaySoundCopy(store, target)
										: ecs::NULL_ENTITY;
				if (copy == ecs::NULL_ENTITY) {
					runs.Refused++;
					return;
				}
				store.Set(copy, scene::SoundSpot{at->Position});
				runs.Voices.push_back({copy, target, rides});
			} else if (row.Does == Action::Effect) {
				if (stage.Depth + 1 >= MAX_EFFECT_DEPTH) return;
				EffectRuns::Run run{.Depth = stage.Depth + 1};
				if (at == nullptr) {
					run.Revision = RevisionOf(store, target);
					if (target != stage.Effect) runs.Runs[target.Id] = run;
				} else if (runs.Plays.size() < MAX_PLACED_EFFECTS) {
					run.Loops = at->Draw;
					runs.Plays.push_back(
						{target, at->Position, at->Velocity, ScaledBy(at->Scale, event), rides, run}
					);
				} else {
					runs.Refused++;
				}
			} else if (at != nullptr && row.Does == Action::Lamp) {
				if (runs.Flashes.size() >= MAX_EFFECT_FLASHES) {
					runs.Refused++;
					return;
				}
				runs.Flashes.push_back(
					{target,
					 at->Position,
					 0.0f,
					 event.Duration,
					 event.FadeTime,
					 rides,
					 ScaledBy(at->Scale, event)}
				);
			}
		}

		// Does what is due in [from, to) of one pass through an effect.
		void Play(
			ecs::Store &store,
			EffectRuns &runs,
			const Stage &stage,
			EffectRuns::Run &run,
			double from,
			double to
		) {
			for (const Row &row : stage.Rows) {
				const EffectEvent &event = row.Event;
				if (event.Trigger != EffectTrigger::Time || !Reaches(event, stage.Depth)) continue;
				if (to <= static_cast<double>(event.Time)) continue;
				const auto repeat = static_cast<int64_t>(std::max(event.Repeat, 1));
				const double interval = std::max(static_cast<double>(event.Interval), 0.0);
				// Where a particle was, a light is a flash of its own.
				const bool lasts = Lasts(row.Does) && stage.At == nullptr;
				const bool runsOn = row.Does == Action::Emit && event.Duration > 0.0f;
				const double held =
					lasts ? static_cast<double>(event.Duration) + static_cast<double>(event.FadeTime)
						  : (runsOn ? static_cast<double>(event.Duration) : 0.0);
				// The repeats whose time, or whose stay, meets [from, to).
				const double begin = from - static_cast<double>(event.Time) - held;
				const double end = to - static_cast<double>(event.Time);
				int64_t first = 0, last = repeat;
				if (interval > 0.0) {
					// Held to the repeats before they are whole numbers: a tiny interval
					// makes more of them than an integer counts.
					const auto after = [&](double seconds) {
						return static_cast<int64_t>(
							std::min(static_cast<double>(repeat), std::ceil(seconds / interval))
						);
					};
					first = begin > 0.0 ? after(begin) : 0;
					last = after(end);
				} else if (begin > 0.0) {
					continue;
				}
				for (int64_t at = first; at < last; ++at) {
					const double time = static_cast<double>(event.Time) + interval * static_cast<double>(at);
					const uint64_t happening =
						uint64_t(run.Loops) * static_cast<uint64_t>(repeat) + static_cast<uint64_t>(at);
					if (event.Chance < 1.0f && ChanceOf(row.Id, happening) >= event.Chance) continue;
					if (lasts) {
						Raise(
							runs,
							event.Target,
							LevelAt(std::max(to - time, 0.0), event.Duration, event.FadeTime)
						);
					} else if (runsOn) {
						const double over = std::min(to, time + held) - std::max(from, time);
						const ParticleEmitter *emitter = store.Get<ParticleEmitter>(event.Target);
						if (!(over > 0.0) || emitter == nullptr) continue;
						auto &debts = run.Debts;
						auto debt = std::ranges::find(debts, row.Id, &EffectRuns::Run::Debt::Event);
						// The first particle comes at once, however low the rate.
						if (debt == debts.end()) debt = debts.insert(debts.end(), {row.Id, 1.0f});
						debt->Owed += emitter->Rate * static_cast<float>(over);
						const auto whole = static_cast<uint32_t>(std::min(1.0e9f, debt->Owed));
						debt->Owed -= static_cast<float>(whole);
						if (whole > 0) Ask(store, runs, stage, event, whole);
					} else if (time >= from) {
						Happen(store, runs, stage, row);
					}
				}
			}
		}

		// The point of its life at which an event wants a particle, in seconds.
		float LivedFor(const Row &row, const ParticleState &state, uint64_t happening) {
			const core::NumberRange &share = row.Event.LifeShare;
			// Another draw than the one `Chance` takes.
			const float drawn = ChanceOf(row.Id, ~happening);
			const float at = share.Minimum + (share.Maximum - share.Minimum) * drawn;
			return (at > 0.0f ? std::min(at, 1.0f) : 0.0f) * state.Lifetime;
		}

		// Does what the birth, the life or the death of one particle causes.
		//
		// @param from Its age a tick ago, for `EffectTrigger::ParticleLived`.
		void Trigger(
			ecs::Store &store,
			EffectRuns &runs,
			const EffectRuns::Followed &particle,
			EffectTrigger trigger,
			float from = 0.0f
		) {
			if (!store.Alive(particle.Effect) || !store.Has<VisualEffect>(particle.Effect) ||
				store.Has<scene::OutsideWorld>(particle.Effect))
				return;
			const ParticleState &state = particle.State;
			const uint64_t happening = uint64_t(state.Generation) << 32 | state.Seed;
			const Place place{
				state.Position,
				state.Velocity,
				state.Scale,
				trigger == EffectTrigger::ParticleDied ? 0 : particle.Key,
				state.Seed * 2654435761u + state.Generation
			};
			const Stage stage{
				particle.Effect, particle.Depth, PlanOf(store, runs, particle.Effect).Rows, &place
			};
			for (const Row &row : stage.Rows) {
				if (row.Event.Trigger != trigger || row.Event.Source != particle.Emitter ||
					!Picks(row.Event, particle.Number))
					continue;
				if (trigger == EffectTrigger::ParticleLived) {
					const float at = LivedFor(row, state, happening);
					// A point at the very start is met by the first step.
					if (at > state.Age || (at <= from && from > 0.0f)) continue;
				}
				if (row.Event.Chance < 1.0f && ChanceOf(row.Id, happening) >= row.Event.Chance) continue;
				Happen(store, runs, stage, row);
			}
		}

		// Brings what goes along with particles to where these are now.
		void Carry(ecs::Store &store, EffectRuns &runs) {
			// The particle of a key, or null once it is gone.
			const auto find = [&](uint64_t &key) -> const EffectRuns::Followed * {
				if (key == 0) return nullptr;
				const auto found =
					std::ranges::lower_bound(runs.Particles, key, {}, &EffectRuns::Followed::Key);
				if (found != runs.Particles.end() && found->Key == key) return &*found;
				key = 0;
				return nullptr;
			};
			for (EffectRuns::Flash &flash : runs.Flashes) {
				const bool rode = flash.Rides != 0;
				if (const auto *particle = find(flash.Rides))
					flash.Position = particle->State.Position;
				else if (rode)
					// Its star is out, so it goes out too.
					flash.Duration = std::min(flash.Duration, flash.Age);
			}
			for (EffectRuns::Placed &placed : runs.Plays)
				if (const auto *particle = find(placed.Rides)) {
					placed.Position = particle->State.Position;
					placed.Velocity = particle->State.Velocity;
				}
			std::erase_if(runs.Voices, [&](const EffectRuns::Voice &voice) {
				return !store.Alive(voice.Copy);
			});
			for (EffectRuns::Voice &voice : runs.Voices)
				if (const auto *particle = find(voice.Rides))
					store.Set(voice.Copy, scene::SoundSpot{particle->State.Position});
		}

		// Moves the followed particles on, and takes in the ones born last tick.
		void StepFollowed(ecs::Store &store, EffectRuns &runs, float delta) {
			ParticleSystem *system = store.ResourceMutable<ParticleSystem>();
			if (system == nullptr) {
				runs.Particles.clear();
				return;
			}
			struct Aged {
				EffectRuns::Followed Particle;
				float From = 0.0f;
			};
			static thread_local std::vector<EffectRuns::Followed> born, died;
			static thread_local std::vector<Aged> lived;
			born.clear();
			died.clear();
			lived.clear();
			for (ParticleBirths &births : system->Births) {
				if (births.Start.Follower == ecs::NULL_ENTITY || !births.Numbered) continue;
				const Entity follower = std::exchange(births.Start.Follower, ecs::NULL_ENTITY);
				for (uint32_t at = 0; at < births.Count; ++at) {
					if (runs.Particles.size() + born.size() >= MAX_FOLLOWED_PARTICLES) {
						runs.Refused += births.Count - at;
						break;
					}
					EffectRuns::Followed particle;
					particle.Effect = follower;
					particle.Emitter = births.Emitter;
					particle.Block = births.Block;
					particle.Number = at;
					particle.Depth = births.Start.Depth;
					if (!FollowBirth(*system, births, at, particle.State)) break;
					particle.Key = ++runs.LastKey;
					born.push_back(particle);
				}
			}
			// The particles of one effect stand together, so its plan is found once.
			Entity watched = ecs::NULL_ENTITY;
			bool watches = false;
			std::erase_if(runs.Particles, [&](EffectRuns::Followed &particle) {
				if (!store.Alive(particle.Emitter)) return true;
				if (std::exchange(watched, particle.Effect) != particle.Effect)
					watches = store.Alive(particle.Effect) && PlanOf(store, runs, particle.Effect).Watches;
				const float from = particle.State.Age;
				const bool lives = FollowStep(*system, particle.Block, delta, particle.State);
				if (!lives && !(particle.State.Lifetime > 0.0f)) return true;
				if (watches) lived.push_back({particle, from});
				if (!lives) died.push_back(particle);
				return !lives;
			});
			runs.Particles.insert(runs.Particles.end(), born.begin(), born.end());
			Carry(store, runs);
			for (const EffectRuns::Followed &particle : born)
				Trigger(store, runs, particle, EffectTrigger::ParticleBorn);
			for (const Aged &aged : lived)
				Trigger(store, runs, aged.Particle, EffectTrigger::ParticleLived, aged.From);
			for (const EffectRuns::Followed &particle : died)
				Trigger(store, runs, particle, EffectTrigger::ParticleDied);
		}

		// What one play of an effect asks for by its own events, and how often it plays
		// others.
		struct Demand {
			struct Node {
				Entity Effect;
				double Plays = 0.0;
				int MaxDepth = 0;
			};
			std::vector<std::pair<Entity, double>> Emitters;
			std::vector<Node> Effects;
		};

		Demand DemandOf(const ecs::Store &store, const std::vector<Row> &rows) {
			// Each emitter aimed at, in the order they first come, and for each row its
			// target's place in that list and its source's.
			std::vector<Entity> emitters;
			std::unordered_map<uint64_t, uint32_t> places;
			constexpr uint32_t NOWHERE = UINT32_MAX;
			struct Link {
				// `NOWHERE` by its value: MSVC makes no such struct when a default
				// names a constant of the function.
				uint32_t Target = UINT32_MAX;
				uint32_t Source = UINT32_MAX;
			};
			std::vector<Link> links(rows.size());
			for (size_t at = 0; at < rows.size(); ++at) {
				const Entity target = rows[at].Event.Target;
				if (store.Get<ParticleEmitter>(target) == nullptr) continue;
				const auto [found, made] =
					places.try_emplace(target.Id, static_cast<uint32_t>(emitters.size()));
				if (made) emitters.push_back(target);
				links[at].Target = found->second;
			}
			for (size_t at = 0; at < rows.size(); ++at)
				if (const auto found = places.find(rows[at].Event.Source.Id); found != places.end())
					links[at].Source = found->second;

			// How often an event of a particle happens, when so many are expected of its
			// source. Only one that picks among a burst has to know the bursts.
			std::vector<double> happens(rows.size());
			const auto triggered = [&](size_t row, const std::vector<double> &expected) {
				const uint32_t source = links[row].Source;
				if (source == NOWHERE) return 0.0;
				if (rows[row].Event.Every <= 1) return expected[source];
				double sum = 0.0;
				for (size_t at = 0; at < rows.size(); ++at)
					if (links[at].Target == source) {
						const EffectEvent &event = rows[at].Event;
						const bool runsOn = event.Trigger == EffectTrigger::Time && event.Duration > 0.0f;
						// What an emitter gives over time comes a few at once.
						sum += runsOn ? expected[source]
									  : happens[at] * PickedOf(rows[row].Event, std::max(event.Count, 0));
					}
				return std::min(sum, 1.0e6);
			};
			std::vector<double> expected(emitters.size()), next(emitters.size());
			// Each pass reaches one link further down a chain of particles.
			for (int link = 0; link < MAX_EFFECT_DEPTH; ++link) {
				std::ranges::fill(next, 0.0);
				for (size_t at = 0; at < rows.size(); ++at) {
					if (links[at].Target == NOWHERE) continue;
					const EffectEvent &event = rows[at].Event;
					const bool timed = event.Trigger == EffectTrigger::Time;
					double count = std::max(event.Count, 0);
					if (timed && event.Duration > 0.0f) {
						const ParticleEmitter *emitter = store.Get<ParticleEmitter>(event.Target);
						count = 1.0 + static_cast<double>(emitter->Rate) *
										  std::min(event.Duration, emitter->Lifetime.Maximum);
					}
					happens[at] =
						timed ? static_cast<double>(std::max(event.Repeat, 1)) : triggered(at, expected);
					count *= happens[at];
					double &sum = next[links[at].Target];
					sum = std::min(sum + count, 1.0e6);
				}
				if (next == expected) break;
				std::swap(expected, next);
			}
			Demand demand;
			for (size_t at = 0; at < emitters.size(); ++at)
				demand.Emitters.emplace_back(emitters[at], expected[at]);
			for (size_t at = 0; at < rows.size(); ++at) {
				if (rows[at].Does != Action::Effect) continue;
				const EffectEvent &event = rows[at].Event;
				const double plays = event.Trigger == EffectTrigger::Time
										 ? static_cast<double>(std::max(event.Repeat, 1))
										 : triggered(at, expected);
				if (plays > 0.0) demand.Effects.push_back({event.Target, plays, event.MaxDepth});
			}
			return demand;
		}

		// Tells each emitter how many of its particles may be in the air, in the effect
		// and in all it leads to, or a chain of small bursts would share the room of the
		// first. `seconds` is what one pass of a looped effect takes, and zero for one that
		// ends.
		void Reserve(ecs::Store &store, EffectRuns &runs, Entity effect, double seconds) {
			std::map<uint64_t, Demand> demands;
			std::map<uint64_t, double> plays{{effect.Id, 1.0}}, deeper, asked;
			for (int depth = 0; depth < MAX_EFFECT_DEPTH && !plays.empty(); ++depth) {
				deeper.clear();
				for (const auto &[id, times] : plays) {
					const Entity played{id};
					if (!store.Alive(played) || !store.Has<VisualEffect>(played)) continue;
					auto known = demands.find(id);
					if (known == demands.end())
						known = demands.emplace(id, DemandOf(store, PlanOf(store, runs, played).Rows)).first;
					for (const auto &[emitter, count] : known->second.Emitters) {
						double &sum = asked[emitter.Id];
						sum = std::min(sum + count * times, 1.0e6);
					}
					for (const Demand::Node &node : known->second.Effects)
						if (node.MaxDepth <= 0 || depth < node.MaxDepth) {
							double &sum = deeper[node.Effect.Id];
							sum = std::min(sum + node.Plays * times, 1.0e6);
						}
				}
				std::swap(plays, deeper);
			}
			for (const auto &[id, count] : asked) {
				const Entity emitter{id};
				// What an earlier pass left is still there. One that ends has room to be
				// played again over itself once.
				const double life =
					static_cast<double>(store.Get<ParticleEmitter>(emitter)->Lifetime.Maximum);
				const double passes = seconds > 0.0 ? 1.0 + std::ceil(life / seconds) : 2.0;
				ReserveParticles(store, emitter, static_cast<uint32_t>(std::min(count * passes, 1.0e6)));
			}
		}

		// The effect and all it leads to, each once.
		std::vector<Entity> ReachedFrom(const ecs::Store &store, Entity effect) {
			std::vector<Entity> reached{effect};
			std::unordered_set<uint64_t> known{effect.Id};
			std::vector<Row> rows;
			for (size_t at = 0; at < reached.size(); ++at) {
				(void)EventsOf(store, reached[at], rows);
				for (const Row &row : rows)
					if (row.Does == Action::Effect && known.insert(row.Event.Target.Id).second)
						reached.push_back(row.Event.Target);
			}
			return reached;
		}

		// Ends what an effect has going at its parts and at those of all it leads to.
		void EndParts(ecs::Store &store, EffectRuns &runs, Entity effect, bool clear) {
			const std::vector<Entity> ended = ReachedFrom(store, effect);
			std::unordered_set<uint64_t> effects, parts;
			std::vector<Row> rows;
			for (const Entity each : ended) {
				effects.insert(each.Id);
				const auto run = runs.Runs.find(each.Id);
				const bool plays = run != runs.Runs.end() && !run->second.Done;
				if (each != effect && plays) run->second.Done = true;
				(void)EventsOf(store, each, rows);
				for (const Row &row : rows) {
					const Entity target = row.Event.Target;
					parts.insert(target.Id);
					if (row.Does == Action::Sound && (each == effect || plays))
						(void)scene::StopSound(store, target);
					else if (clear && row.Does == Action::Emit)
						(void)ClearParticles(store, target);
					else if (clear && row.Does == Action::Stamp)
						(void)ClearDecalStamps(store, target);
				}
			}
			std::erase_if(runs.Plays, [&](const EffectRuns::Placed &placed) {
				return effects.contains(placed.Effect.Id);
			});
			std::erase_if(runs.Voices, [&](const EffectRuns::Voice &voice) {
				if (!parts.contains(voice.Sound.Id)) return false;
				if (store.Alive(voice.Copy)) store.DestroyInstance(voice.Copy);
				return true;
			});
			if (!clear) return;
			std::erase_if(runs.Particles, [&](const EffectRuns::Followed &particle) {
				return effects.contains(particle.Effect.Id);
			});
			std::erase_if(runs.Flashes, [&](const EffectRuns::Flash &flash) {
				return parts.contains(flash.Light.Id);
			});
		}

		// Takes up what the rows say, when one was written or an effect entered or left
		// the world.
		void Sync(ecs::Store &store, EffectRuns &runs) {
			const uint64_t seen = store.ComponentChangeVersion<EffectPlayback>() +
								  store.ComponentChangeVersion<VisualEffect>() +
								  store.ComponentMembershipVersion<scene::OutsideWorld>();
			if (seen == runs.Seen) return;
			runs.Seen = seen;
			std::erase_if(runs.Runs, [&](const auto &entry) {
				const Entity effect{entry.first};
				return !store.Alive(effect) || store.Get<VisualEffect>(effect) == nullptr ||
					   store.Has<scene::OutsideWorld>(effect);
			});
			std::erase_if(runs.Plans, [&](const auto &entry) { return !store.Alive(Entity{entry.first}); });
			std::erase_if(runs.Overfull, [&](uint64_t effect) { return !store.Alive(Entity{effect}); });
			if (auto *system = store.ResourceMutable<ParticleSystem>())
				std::erase_if(system->Reserved, [&](const auto &entry) {
					return !store.Alive(Entity{entry.first});
				});
			// Ending a part may add a row, which a walk may not see.
			static thread_local std::vector<std::pair<Entity, bool>> ending;
			ending.clear();
			store.Query<const VisualEffect, const EffectPlayback>().Without<scene::OutsideWorld>().Each(
				[&](Entity effect, const VisualEffect &authored, const EffectPlayback &row) {
					const auto held = runs.Runs.find(effect.Id);
					const bool known = held != runs.Runs.end();
					if (known && held->second.Revision == row.Revision) return;
					// Never played and never stopped.
					if (row.Revision == 0) {
						if (authored.AutoPlay) runs.Runs[effect.Id] = {};
						return;
					}
					EffectRuns::Run run{.Revision = row.Revision, .Done = true};
					if (!row.Playing) {
						if (known) ending.emplace_back(effect, row.Cleared);
					} else {
						const double position = RowPosition(store, effect, row);
						const double length = EffectLength(store, effect);
						// What was due in the last moment still happens.
						run.Position = std::max(position - CATCH_UP_SECONDS, row.Position);
						if (authored.Looped && length > 0.0) {
							run.Loops =
								static_cast<uint32_t>(std::min<double>(UINT32_MAX, run.Position / length));
							run.Position = std::fmod(run.Position, length);
							run.Done = false;
						} else {
							run.Done = run.Position > length;
						}
					}
					runs.Runs[effect.Id] = run;
				}
			);
			for (const auto &[effect, clear] : ending)
				EndParts(store, runs, effect, clear);
		}

		// One playing effect's tick.
		void StepRun(ecs::Store &store, EffectRuns &runs, Entity effect, EffectRuns::Run &run, float delta) {
			const VisualEffect *authored = store.Get<VisualEffect>(effect);
			if (authored == nullptr || !store.Alive(effect)) {
				run.Done = true;
				return;
			}
			Plan &plan = PlanOf(store, runs, effect);
			const Stage stage{effect, run.Depth, plan.Rows};
			const double length = LengthOf(store, effect, plan, run.Depth);
			const bool looped = authored->Looped && length > 0.0;
			const double speed = std::max(static_cast<double>(authored->TimeScale), 0.0);
			// Whoever plays another has made room for it.
			if (!std::exchange(run.Reserved, true) && run.Depth == 0)
				Reserve(store, runs, effect, looped ? length / speed : 0.0);
			double from = run.Position;
			double to = from + static_cast<double>(delta) * speed;
			// An event at the very end of an effect that lasts as long as its events is
			// inside it.
			const double last = authored->Duration > 0.0f ? length : length + 1.0e-6;
			// A tick longer than the effect plays it a few times, not once for each.
			for (int wraps = 0; looped && to >= length && wraps < 4; ++wraps) {
				Play(store, runs, stage, run, from, last);
				run.Loops++;
				run.Debts.clear();
				from = 0.0;
				to -= length;
			}
			if (looped) to = std::min(to, length);
			Play(
				store, runs, stage, run, from, looped || authored->Duration <= 0.0f ? to : std::min(to, last)
			);
			run.Position = to;
			run.Done = !looped && to >= length;
		}

		// One tick of an effect that plays where a particle was.
		void StepPlaced(ecs::Store &store, EffectRuns &runs, EffectRuns::Placed &placed, float delta) {
			EffectRuns::Run &run = placed.State;
			const VisualEffect *authored =
				store.Alive(placed.Effect) ? store.Get<VisualEffect>(placed.Effect) : nullptr;
			if (authored == nullptr || store.Has<scene::OutsideWorld>(placed.Effect)) {
				run.Done = true;
				return;
			}
			Plan &plan = PlanOf(store, runs, placed.Effect);
			const Place place{placed.Position, placed.Velocity, placed.Scale, placed.Rides, run.Loops};
			const double length = LengthOf(store, placed.Effect, plan, run.Depth);
			const double speed = std::max(static_cast<double>(authored->TimeScale), 0.0);
			const double to = run.Position + static_cast<double>(delta) * speed;
			Play(
				store,
				runs,
				{placed.Effect, run.Depth, plan.Rows, &place},
				run,
				run.Position,
				authored->Duration > 0.0f ? std::min(to, length) : to
			);
			run.Position = to;
			run.Done = to >= length;
		}

		// The world's runs, made at the first need of them.
		EffectRuns &RunsOf(ecs::Store &store) {
			if (!store.HasResource<EffectRuns>()) store.SetResource(EffectRuns{});
			return *store.ResourceMutable<EffectRuns>();
		}

		void WriteRow(ecs::Store &store, Entity effect, double seconds, bool playing, bool cleared) {
			EffectPlayback row;
			row.Revision = RevisionOf(store, effect) + 1;
			row.Position = std::max(seconds, 0.0);
			row.Tick = store.Time().Tick;
			row.Step = static_cast<double>(store.Time().Delta);
			row.Playing = playing;
			row.Cleared = cleared;
			store.Set(effect, row);
		}
	}

	bool PlayEffectHere(ecs::Store &store, Entity effect, double seconds) {
		if (!store.Alive(effect) || store.Get<VisualEffect>(effect) == nullptr || !std::isfinite(seconds))
			return false;
		RunsOf(store).Runs[effect.Id] = {
			.Revision = RevisionOf(store, effect), .Position = std::max(seconds, 0.0)
		};
		return true;
	}

	bool StopEffectHere(ecs::Store &store, Entity effect, bool clear) {
		if (!store.Alive(effect) || store.Get<VisualEffect>(effect) == nullptr) return false;
		// Kept as done, or its row would start it again.
		EffectRuns runs = std::move(RunsOf(store));
		runs.Runs[effect.Id] = {.Revision = RevisionOf(store, effect), .Done = true};
		EndParts(store, runs, effect, clear);
		RunsOf(store) = std::move(runs);
		return true;
	}

	bool PlayEffect(ecs::Store &store, Entity effect, double seconds) {
		if (!store.Alive(effect) || store.Get<VisualEffect>(effect) == nullptr || !std::isfinite(seconds))
			return false;
		if (!OwnsEffect(store, effect)) return PlayEffectHere(store, effect, seconds);
		WriteRow(store, effect, seconds, true, false);
		return true;
	}

	bool StopEffect(ecs::Store &store, Entity effect, bool clear) {
		if (!store.Alive(effect) || store.Get<VisualEffect>(effect) == nullptr) return false;
		if (!OwnsEffect(store, effect)) return StopEffectHere(store, effect, clear);
		WriteRow(store, effect, EffectPosition(store, effect), false, clear);
		return true;
	}

	namespace {
		// The run this machine has, unless a newer row replaces it at the next step.
		const EffectRuns::Run *RunOf(const ecs::Store &store, Entity effect) {
			const EffectRuns *runs = store.Resource<EffectRuns>();
			if (runs == nullptr) return nullptr;
			const auto found = runs->Runs.find(effect.Id);
			if (found == runs->Runs.end() || found->second.Revision != RevisionOf(store, effect))
				return nullptr;
			return &found->second;
		}
	}

	bool EffectPlaying(const ecs::Store &store, Entity effect) {
		if (const EffectRuns::Run *run = RunOf(store, effect)) return !run->Done;
		const EffectPlayback *row = store.Get<EffectPlayback>(effect);
		const VisualEffect *authored = store.Get<VisualEffect>(effect);
		if (row == nullptr || authored == nullptr || !row->Playing) return false;
		return authored->Looped || RowPosition(store, effect, *row) <= EffectLength(store, effect);
	}

	double EffectPosition(const ecs::Store &store, Entity effect) {
		if (const EffectRuns::Run *run = RunOf(store, effect)) return run->Done ? 0.0 : run->Position;
		if (!EffectPlaying(store, effect)) return 0.0;
		const double position = RowPosition(store, effect, *store.Get<EffectPlayback>(effect));
		const double length = EffectLength(store, effect);
		return store.Get<VisualEffect>(effect)->Looped && length > 0.0 ? std::fmod(position, length)
																	   : position;
	}

	double EffectLength(const ecs::Store &store, Entity effect) {
		KnownLengths known;
		return LengthWithin(store, effect, 0, known);
	}

	double EffectEventLength(const ecs::Store &store, const EffectEvent &event) {
		KnownLengths known;
		return EventLengthWithin(store, event, 0, known);
	}

	float EffectLevel(const EffectRuns *runs, Entity target) {
		if (runs == nullptr) return 0.0f;
		const auto found = runs->Levels.find(target.Id);
		return found == runs->Levels.end() ? 0.0f : found->second;
	}

	float FlashLevel(const EffectRuns::Flash &flash) {
		return LevelAt(static_cast<double>(flash.Age), flash.Duration, flash.FadeTime);
	}

	size_t StepEffects(ecs::Store &store, float delta) {
		if (store.CountMatching<VisualEffect>() == 0) {
			if (store.HasResource<EffectRuns>()) RunsOf(store) = {};
			return 0;
		}
		ENGINE_PROFILE_CAT("step effects", core::ProfileCategory::Particles);
		store.Observe<EffectPlayback>();
		store.Observe<VisualEffect>();
		store.Observe<scene::OutsideWorld>();
		store.Observe<EffectEvent>();
		store.Observe<ecs::Hierarchy>();
		// Held apart while it is stepped: an event may add another resource.
		EffectRuns runs = std::move(RunsOf(store));
		runs.Levels.clear();
		StepFollowed(store, runs, delta);
		Sync(store, runs);
		size_t playing = 0;
		for (auto &[id, run] : runs.Runs) {
			if (run.Done) continue;
			StepRun(store, runs, Entity{id}, run, delta);
			playing++;
		}
		// Those added while this runs are stepped as well.
		for (size_t at = 0; at < runs.Plays.size(); ++at)
			StepPlaced(store, runs, runs.Plays[at], delta);
		core::Metrics::SetGauge("effects.placed", static_cast<double>(runs.Plays.size()));
		std::erase_if(runs.Plays, [](const EffectRuns::Placed &placed) { return placed.State.Done; });
		std::erase_if(runs.Flashes, [&](EffectRuns::Flash &flash) {
			flash.Age += delta;
			return !store.Alive(flash.Light) || flash.Age >= flash.Duration + flash.FadeTime;
		});
		if (playing != 0) ENGINE_DELTA("effects.runs.step");
		core::Metrics::SetGauge("effects.playing", static_cast<double>(playing));
		core::Metrics::SetGauge("effects.followed", static_cast<double>(runs.Particles.size()));
		RunsOf(store) = std::move(runs);
		return playing;
	}

	// --- the file and wire form ------------------------------------------------
	//
	// Each number is held to the range its property clamps to.

	void WriteVisualEffects(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *effects = static_cast<const VisualEffect *>(source);
		for (size_t index = 0; index < count; index++) {
			writer.WriteUInt8(EFFECT_FORMAT);
			writer.WriteFloat(effects[index].Duration);
			writer.WriteFloat(effects[index].TimeScale);
			writer.WriteBool(effects[index].Looped);
			writer.WriteBool(effects[index].AutoPlay);
		}
	}

	void ReadVisualEffects(core::ByteReader &reader, void *destination, size_t count) {
		auto *effects = static_cast<VisualEffect *>(destination);
		for (size_t index = 0; index < count; index++) {
			if (reader.ReadUInt8() != EFFECT_FORMAT) return reader.Fail();
			effects[index] = {};
			effects[index].Duration = reader.ReadFloatWithin(0.0f, 100000.0f, 0.0f);
			effects[index].TimeScale = reader.ReadFloatWithin(0.0f, 100.0f, 1.0f);
			effects[index].Looped = reader.ReadBool();
			effects[index].AutoPlay = reader.ReadBool();
		}
	}

	void WriteEffectEvents(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *events = static_cast<const EffectEvent *>(source);
		for (size_t index = 0; index < count; index++) {
			const EffectEvent &event = events[index];
			writer.WriteUInt8(EVENT_FORMAT);
			writer.WriteUInt64(event.Target.Id);
			writer.WriteUInt64(event.Source.Id);
			writer.WriteFloat(event.Time);
			writer.WriteInt32(event.Repeat);
			writer.WriteFloat(event.Interval);
			writer.WriteFloat(event.Duration);
			writer.WriteFloat(event.FadeTime);
			writer.WriteInt32(event.Count);
			writer.WriteFloat(event.Chance);
			writer.WriteFloat(event.VelocityInheritance);
			writer.WriteUInt8(static_cast<uint8_t>(event.Trigger));
			writer.WriteBool(event.Enabled);
			writer.WriteBool(event.FollowParticle);
			writer.WriteInt32(event.Every);
			writer.WriteInt32(event.Skip);
			writer.WriteFloat(event.Scale);
			writer.WriteInt32(event.MaxDepth);
			writer.WriteFloat(event.LifeShare.Minimum);
			writer.WriteFloat(event.LifeShare.Maximum);
		}
	}

	void ReadEffectEvents(core::ByteReader &reader, void *destination, size_t count) {
		auto *events = static_cast<EffectEvent *>(destination);
		for (size_t index = 0; index < count; index++) {
			EffectEvent &event = events[index] = {};
			const uint8_t format = reader.ReadUInt8();
			if (format != EVENT_FORMAT && format != OLDER_EVENT_FORMAT) return reader.Fail();
			event.Target = Entity{reader.ReadUInt64()};
			event.Source = Entity{reader.ReadUInt64()};
			event.Time = reader.ReadFloatWithin(0.0f, 100000.0f, event.Time);
			event.Repeat = std::clamp(reader.ReadInt32(), 1, 10000);
			event.Interval = reader.ReadFloatWithin(0.0f, 100000.0f, event.Interval);
			event.Duration = reader.ReadFloatWithin(0.0f, 100000.0f, event.Duration);
			event.FadeTime = reader.ReadFloatWithin(0.0f, 1000.0f, event.FadeTime);
			event.Count = std::clamp(reader.ReadInt32(), 0, MAX_EVENT_PARTICLES);
			event.Chance = reader.ReadFloatWithin(0.0f, 1.0f, event.Chance);
			event.VelocityInheritance = reader.ReadFloatWithin(-100.0f, 100.0f, event.VelocityInheritance);
			// A trigger from a newer build never fires here, rather than at once.
			const uint8_t trigger = reader.ReadUInt8();
			const bool known = trigger <= static_cast<uint8_t>(EffectTrigger::ParticleLived);
			event.Trigger = known ? static_cast<EffectTrigger>(trigger) : EffectTrigger::Time;
			event.Enabled = reader.ReadBool() && known;
			if (format == OLDER_EVENT_FORMAT) continue;
			event.FollowParticle = reader.ReadBool();
			event.Every = std::clamp(reader.ReadInt32(), 1, MAX_EVENT_PARTICLES);
			event.Skip = std::clamp(reader.ReadInt32(), 0, MAX_EVENT_PARTICLES);
			event.Scale = reader.ReadFloatWithin(0.0f, 100.0f, event.Scale);
			event.MaxDepth = std::clamp(reader.ReadInt32(), 0, MAX_EFFECT_DEPTH);
			event.LifeShare.Minimum = reader.ReadFloatWithin(0.0f, 1.0f, event.LifeShare.Minimum);
			event.LifeShare.Maximum = reader.ReadFloatWithin(0.0f, 1.0f, event.LifeShare.Maximum);
		}
	}

	// Field by field in the struct's own layout, which is how rows were first written.
	void WriteEffectPlaybacks(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *rows = static_cast<const EffectPlayback *>(source);
		for (size_t index = 0; index < count; index++) {
			const EffectPlayback &row = rows[index];
			writer.WriteDouble(row.Position);
			writer.WriteUInt64(row.Tick);
			writer.WriteDouble(row.Step);
			writer.WriteUInt32(row.Revision);
			writer.WriteBool(row.Playing);
			writer.WriteBool(row.Cleared);
			writer.WriteUInt16(0);
		}
	}

	void ReadEffectPlaybacks(core::ByteReader &reader, void *destination, size_t count) {
		// Longer than any play, and short enough to count in.
		constexpr double LONGEST_SECONDS = 1.0e9;
		auto *rows = static_cast<EffectPlayback *>(destination);
		for (size_t index = 0; index < count; index++) {
			EffectPlayback &row = rows[index] = {};
			row.Position = reader.ReadDoubleWithin(0.0, LONGEST_SECONDS, 0.0);
			row.Tick = reader.ReadUInt64();
			row.Step = reader.ReadDoubleWithin(0.0, LONGEST_SECONDS, 0.0);
			row.Revision = reader.ReadUInt32();
			row.Playing = reader.ReadBool();
			row.Cleared = reader.ReadBool();
			(void)reader.ReadUInt16();
		}
	}
}
