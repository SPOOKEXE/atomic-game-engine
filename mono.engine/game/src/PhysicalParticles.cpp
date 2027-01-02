#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/water/RoundWater.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Runtime.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace engine::game {
	namespace {
		using scene::PhysicalParticle;
		using scene::PhysicalParticleField;
		using scene::PhysicalParticleRecord;
		using Q3 = std::array<int64_t, 3>;

		constexpr int64_t ONE = 65536;
		// Below this speed away from a surface after a bounce, in Q16 metres per
		// second, a particle stops hopping: it rolls on a surface gravity holds
		// it to, and rests on any other.
		constexpr int64_t REST_SPEED = ONE / 2;
		// Share of gravity along the surface a rolling solid sphere takes, 5/7.
		constexpr int64_t ROLLING_SHARE = ONE * 5 / 7;
		// Rolling resistance: speed lost per second along the surface, as a
		// fraction of the gravity pressing the particle onto it. Ground flatter
		// than about 16 degrees cannot keep a particle rolling.
		constexpr int64_t ROLLING_RESISTANCE = ONE / 5;
		// How far below a rolling particle, in radii, the ground may drop in one
		// step before it leaves the surface and falls.
		constexpr int64_t CONTACT_SKIN = ONE / 2;
		// Share of its speed through water a particle loses a second, and the
		// metres a second one rises by for each metre it is under, to at most the
		// last.
		//@{
		constexpr int64_t WATER_DRAG = ONE * 8;
		constexpr int64_t FLOAT_RATE = ONE * 4;
		constexpr int64_t FLOAT_SPEED = ONE * 2;
		//@}
		// Most particles one step may spawn; the low 12 bits of an id.
		constexpr uint32_t MAX_SPAWNS_PER_STEP = 4095;

		int64_t ToQ(double value) {
			return std::llround(value * static_cast<double>(ONE));
		}
		double FromQ(int64_t value) {
			return static_cast<double>(value) / static_cast<double>(ONE);
		}
		Q3 ToQ(core::Vector3 value) {
			return {ToQ(value.X), ToQ(value.Y), ToQ(value.Z)};
		}
		core::Vector3 FromQ(const Q3 &value) {
			return {
				static_cast<float>(FromQ(value[0])),
				static_cast<float>(FromQ(value[1])),
				static_cast<float>(FromQ(value[2]))
			};
		}

		uint64_t Mix(uint64_t value) {
			value += 0x9E3779B97F4A7C15ull;
			value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
			value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
			return value ^ (value >> 31);
		}

		// A signed fraction of `scale` from 16 hash bits, in [-scale, scale].
		int64_t Spread(uint64_t bits, int64_t scale) {
			return (static_cast<int64_t>(bits & 0xFFFF) - 32768) * scale / 32768;
		}

		// The clock a record steps on this frame.
		struct Clock {
			uint64_t Now = 0;
			uint64_t Epoch = 0;
			uint32_t Rate = 20;
			float Alpha = 1.0f;
			bool Shared = false;
		};

		Clock ClockOf(const ecs::Store &store, ecs::Entity source) {
			if (const auto *clock = store.Get<scene::WeatherClock>(scene::WeatherLayerOf(store, source));
				clock && scene::ValidWeatherClock(*clock)) {
				return {
					clock->Tick,
					clock->Epoch,
					clock->TickRate,
					static_cast<float>(std::clamp(clock->Fraction, 0.0, 1.0)),
					true
				};
			}
			const auto time = store.Time();
			const float delta = std::isfinite(time.Delta) && time.Delta > 0 ? time.Delta : 1.0f / 60.0f;
			const auto rate = static_cast<uint32_t>(std::clamp(std::lround(1.0f / delta), 1l, 1000l));
			return {time.Tick, 0, rate, std::clamp(time.Alpha, 0.0f, 1.0f), false};
		}

		uint32_t LifetimeTicks(const PhysicalParticleField &field, uint32_t rate) {
			return std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(field.Lifetime * rate)));
		}

		// Centre of the spawn box at `tick`. A field sourced from a tornado moves with its foot.
		core::Vector3 OriginAt(const ecs::Store &store, const PhysicalParticleRecord &record, uint64_t tick) {
			const ecs::Entity layer = scene::WeatherLayerOf(store, record.Source);
			if (layer == ecs::NULL_ENTITY || layer == record.Source) return record.Origin;
			const auto *clock = store.Get<scene::WeatherClock>(layer);
			const double seconds = clock ? scene::WeatherSecondsAt(*clock, tick) : 0.0;
			const auto field = scene::PrepareVortex(*store.Get<scene::WeatherVortex>(record.Source), seconds);
			return record.Origin + field.CentreMetres;
		}

		// Particles per second the field spawns at `tick`. A sourced field
		// samples its weather once per clock second, at that second's first
		// tick, so a replay reads the same samples the live run did.
		double SpawnRate(ecs::Store &store, const PhysicalParticleRecord &record, uint64_t tick) {
			const auto *link = store.Get<scene::PhysicalParticleSource>(record.Field);
			if (!link || record.Source == ecs::NULL_ENTITY) return record.Settings.Rate;
			const uint64_t sampled = tick - tick % record.TickRate;
			const core::Vector3 origin = OriginAt(store, record, sampled);
			const float ground = origin.Y - record.Settings.HalfExtent.Y;
			const ecs::Entity layer = scene::WeatherLayerOf(store, record.Source);
			const auto sample = weather::QueryWeatherAt(store, layer, origin, ground, sampled);
			if (!sample) return 0.0;
			const auto &rates = sample->Precipitation;
			double value = 0.0;
			switch (link->Channel) {
			case scene::ParticleChannel::Rain:
				value = rates.LiquidMillimetresPerHour;
				break;
			case scene::ParticleChannel::Snow:
				value = rates.SnowMillimetresPerHour;
				break;
			case scene::ParticleChannel::Hail:
				value = rates.HailMillimetresPerHour;
				break;
			case scene::ParticleChannel::All:
				value = rates.LiquidMillimetresPerHour + rates.SnowMillimetresPerHour +
						rates.HailMillimetresPerHour;
				break;
			case scene::ParticleChannel::Debris:
				value = sample->Debris;
				break;
			}
			return std::max(0.0, static_cast<double>(record.Settings.Rate) * link->Scale * value);
		}

		void Spawn(ecs::Store &store, PhysicalParticleRecord &record, uint64_t tick) {
			const PhysicalParticleField &field = record.Settings;
			if (!field.Enabled || record.Dying) return;
			// A pure function of the tick, so a replay spawns what the live run
			// did: the whole part of the per-step rate, plus one more when this
			// tick's hash falls under the fraction. The cap is per step, sized so
			// a full lifetime of spawns stays within `MaxParticles`.
			const double perStep = SpawnRate(store, record, tick) / record.TickRate;
			const auto whole = static_cast<uint64_t>(std::floor(perStep));
			const auto fraction = static_cast<uint64_t>(std::llround((perStep - std::floor(perStep)) * ONE));
			const uint64_t roll = Mix(field.Seed ^ Mix(tick)) & (ONE - 1);
			const uint64_t lifetime = LifetimeTicks(field, record.TickRate);
			const uint64_t cap =
				field.MaxParticles == 0 ? 0 : std::max<uint64_t>(1, field.MaxParticles / lifetime);
			const uint64_t count =
				std::min<uint64_t>({whole + (roll < fraction ? 1 : 0), cap, MAX_SPAWNS_PER_STEP});

			const Q3 origin = ToQ(OriginAt(store, record, tick));
			const Q3 half = ToQ(field.HalfExtent);
			const Q3 velocity = ToQ(field.Velocity);
			const int64_t jitter = ToQ(field.Jitter);
			for (uint32_t index = 0; index < count; ++index) {
				const uint64_t key = Mix(Mix(field.Seed ^ (tick << 20)) ^ index);
				const uint64_t other = Mix(key);
				PhysicalParticle particle;
				particle.Id = (tick << 12) | index;
				particle.Position = {
					origin[0] + Spread(key, half[0]),
					origin[1] + half[1],
					origin[2] + Spread(key >> 16, half[2]),
				};
				particle.Previous = particle.Position;
				particle.Velocity = {
					velocity[0] + Spread(other, jitter),
					velocity[1] + Spread(other >> 16, jitter),
					velocity[2] + Spread(other >> 32, jitter),
				};
				record.Particles.push_back(particle);
			}
		}

		// The wind round the field at `tick`, or nothing when its particles ignore the wind.
		// `response` receives the share of it, in Q16, they take up each step.
		std::optional<weather::WeatherWind>
		WindAt(ecs::Store &store, const PhysicalParticleRecord &record, uint64_t tick, int64_t &response) {
			const auto *link = store.Get<scene::PhysicalParticleSource>(record.Field);
			response = link ? std::min(ToQ(std::max(link->WindResponse, 0.0f)) / record.TickRate, ONE) : 0;
			const ecs::Entity layer = scene::WeatherLayerOf(store, record.Source);
			if (response == 0 || layer == ecs::NULL_ENTITY) return std::nullopt;
			const core::Vector3 origin = OriginAt(store, record, tick);
			return weather::QueryWeatherWind(
				store, layer, origin, origin.Y - record.Settings.HalfExtent.Y, tick
			);
		}

		// Wind to 1/16 metre per second, coarse enough that the last bits of a machine's sine and
		// exponential do not reach a particle.
		Q3 Steadied(core::Vector3 wind) {
			constexpr double STEPS = 16.0;
			const auto steady = [](float value) { return std::llround(value * STEPS) * (ONE / 16); };
			return {steady(wind.X), steady(wind.Y), steady(wind.Z)};
		}

		// The world's water with its waves taken out. Waves move with a clock a
		// replay does not have, and a level is the same on every machine.
		water::WaterField StillWater(ecs::Store &store) {
			if (store.CountMatching<scene::WaterBody>() == 0 && !water::HasRoundWater(store)) return {};
			water::WaterField still = water::CurrentWater(store);
			for (water::CompiledWater &body : still.Bodies)
				body.Waves = {};
			if (still.Round != nullptr) {
				auto round = std::make_shared<water::RoundWater>(*still.Round);
				for (water::RoundDress &dress : round->Dresses)
					dress.Waves = {};
				still.Round = std::move(round);
			}
			return still;
		}

		struct Afloat : water::WaterSample {
			// How far under the surface the particle is.
			int64_t Under = 0;
			// Whether it is of a planet, whose heights are not along Y.
			bool Round = false;
		};

		// The water a particle at `position` is in or on.
		std::optional<Afloat> WaterRound(const water::WaterField &still, const Q3 &position) {
			if (still.Bodies.empty() && still.Round == nullptr) return std::nullopt;
			const core::Vector3 place = FromQ(position);
			const auto sample = still.At(place);
			if (!sample) return std::nullopt;
			Afloat afloat{*sample};
			if (still.Round != nullptr && still.Round->Of(sample->Body) != nullptr) {
				// Straight down to the ball, for no axis of the world tells heights there.
				const water::LevelWater level = still.Round->LevelAt(place);
				if (level.Field.Bodies.empty()) return std::nullopt;
				afloat.Under = ToQ(level.Field.Bodies.front().SurfaceY);
				afloat.Round = true;
			} else {
				afloat.Under = ToQ(sample->Height) - position[1];
			}
			return afloat.Under >= 0 ? std::optional(afloat) : std::nullopt;
		}

		// One step afloat: carried along by the water and up to its surface.
		void Float(PhysicalParticle &particle, const Afloat &sample, int64_t rate) {
			const Q3 flow = Steadied(sample.Velocity);
			const int64_t share = std::min(WATER_DRAG / rate, ONE);
			const int64_t rise = std::min(sample.Under * FLOAT_RATE / ONE, FLOAT_SPEED);
			if (sample.Round) {
				const Q3 up = ToQ(sample.Up);
				for (int axis = 0; axis < 3; ++axis)
					particle.Velocity[axis] +=
						(flow[axis] + up[axis] * rise / ONE - particle.Velocity[axis]) * share / ONE;
				particle.Rolling = false;
				return;
			}
			for (int axis = 0; axis < 3; axis += 2)
				particle.Velocity[axis] += (flow[axis] - particle.Velocity[axis]) * share / ONE;
			particle.Velocity[1] += (rise - particle.Velocity[1]) * share / ONE;
			particle.Rolling = false;
		}

		// The segment from `from` to `to` as one batched ray. A zero-length
		// segment asks for nothing.
		physics::RaycastRequest Segment(core::Vector3 from, core::Vector3 to) {
			const core::Vector3 segment = to - from;
			const float length = segment.Magnitude();
			if (!(length > 0.0f)) return physics::RaycastRequest{core::Ray{from, core::Vector3{}}, 0.0f};
			return physics::RaycastRequest{core::Ray{from, segment / length}, length};
		}

		// Particles stop on anchored parts only. A moving body can be in a
		// different place on another machine at the same tick, so every
		// simulated body is passed through inside the query and the ray finds
		// whatever still part is behind them.
		physics::PhysicsQueryParams StaticFilter() {
			physics::PhysicsQueryParams filter;
			filter.Triggers = physics::QueryTriggers::Exclude;
			filter.Accept = [](const ecs::Store &reader, ecs::Entity collider) {
				return !reader.Has<scene::Simulated>(collider);
			};
			return filter;
		}

		int64_t Dot(const Q3 &a, const Q3 &b) {
			return (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / ONE;
		}

		// Q16 length. A correctly rounded double square root gives every
		// machine the same answer.
		int64_t Length(const Q3 &value) {
			const double sum = static_cast<double>(value[0]) * static_cast<double>(value[0]) +
							   static_cast<double>(value[1]) * static_cast<double>(value[1]) +
							   static_cast<double>(value[2]) * static_cast<double>(value[2]);
			return std::llround(std::sqrt(sum));
		}

		// Gravity a particle on a surface of unit normal `normal` presses into
		// it with, in Q16 metres per second squared. Zero or less: gravity does
		// not hold it there.
		int64_t Pressing(const Q3 &acceleration, const Q3 &normal) {
			return -Dot(acceleration, normal);
		}

		// One step of rolling on the surface of `normal`: gravity along the
		// surface at the rolling share, any motion off the plane removed, then
		// rolling resistance taken from the speed.
		void Roll(Q3 &velocity, const Q3 &acceleration, const Q3 &normal, int64_t rate) {
			const int64_t pressing = Pressing(acceleration, normal);
			for (int axis = 0; axis < 3; ++axis) {
				const int64_t along = acceleration[axis] + normal[axis] * pressing / ONE;
				velocity[axis] += along * ROLLING_SHARE / ONE / rate;
			}
			const int64_t off = Dot(velocity, normal);
			for (int axis = 0; axis < 3; ++axis)
				velocity[axis] -= normal[axis] * off / ONE;
			const int64_t speed = Length(velocity);
			const int64_t loss = pressing * ROLLING_RESISTANCE / ONE / rate;
			if (speed <= loss) {
				velocity = {};
				return;
			}
			for (int axis = 0; axis < 3; ++axis)
				velocity[axis] = velocity[axis] * (speed - loss) / speed;
		}

		// Where the segment a particle tests this step ends: past `next` by
		// one radius toward the ground it last hit, so its sphere rather than
		// its centre stops on ground like that. Without such ground it reaches
		// along gravity, and without gravity along its motion. A rolling
		// particle already sits one radius off its ground, so it reaches one
		// radius ahead and meets only what rises in its way.
		Q3 Reach(const PhysicalParticle &particle, const Q3 &next, const Q3 &acceleration, int64_t radius) {
			Q3 toward{};
			if (particle.Rolling || acceleration == Q3{}) {
				for (int axis = 0; axis < 3; ++axis)
					toward[axis] = next[axis] - particle.Position[axis];
			} else if (Pressing(acceleration, particle.Contact) > 0) {
				for (int axis = 0; axis < 3; ++axis)
					toward[axis] = -particle.Contact[axis];
			} else {
				toward = acceleration;
			}
			const int64_t length = Length(toward);
			Q3 end = next;
			if (length == 0) return end;
			for (int axis = 0; axis < 3; ++axis)
				end[axis] += toward[axis] * radius / length;
			return end;
		}

		void Step(
			ecs::Store &store,
			PhysicalParticleRecord &record,
			const water::WaterField &still,
			uint64_t tick,
			bool report
		) {
			const PhysicalParticleField &field = record.Settings;
			const int64_t rate = record.TickRate;
			const Q3 acceleration = ToQ(field.Acceleration);
			const int64_t radius = ToQ(field.Radius);
			const int64_t restitution = ToQ(field.Restitution);
			const uint32_t lifetime = LifetimeTicks(field, record.TickRate);
			uint32_t reported = 0;
			int64_t response = 0;
			const auto wind = record.Particles.empty() ? std::nullopt : WindAt(store, record, tick, response);

			// Three passes so every particle's rays go to the index as one batch:
			// move and gather the sweeps, then gather the surface probes of the
			// rolling particles the sweep did not stop, then apply both in
			// particle order. Particles never test each other, so a particle's
			// rays do not depend on another's result within a step, and the
			// collision events still come out in particle order.
			static thread_local std::vector<size_t> moving;
			static thread_local std::vector<Q3> targets;
			static thread_local std::vector<physics::RaycastRequest> sweeps;
			static thread_local std::vector<std::optional<physics::ColliderHit>> sweepHits;
			static thread_local std::vector<physics::RaycastRequest> probes;
			static thread_local std::vector<std::optional<physics::ColliderHit>> probeHits;
			moving.clear();
			targets.clear();
			sweeps.clear();
			probes.clear();

			for (size_t index = 0; index < record.Particles.size(); ++index) {
				PhysicalParticle &particle = record.Particles[index];
				particle.Previous = particle.Position;
				++particle.Age;
				if (particle.Resting) continue;
				const auto afloat = WaterRound(still, particle.Position);
				Q3 push{};
				if (wind && !particle.Rolling && !afloat) {
					const Q3 air = Steadied(wind->At(FromQ(particle.Position)));
					for (int axis = 0; axis < 3; ++axis)
						push[axis] = (air[axis] - particle.Velocity[axis]) * response / ONE;
				}
				if (particle.Rolling && Pressing(acceleration, particle.Contact) <= 0)
					particle.Rolling = false;
				if (afloat) {
					Float(particle, *afloat, rate);
				} else if (particle.Rolling) {
					Roll(particle.Velocity, acceleration, particle.Contact, rate);
				} else {
					for (int axis = 0; axis < 3; ++axis)
						particle.Velocity[axis] += acceleration[axis] / rate + push[axis];
				}
				Q3 next;
				for (int axis = 0; axis < 3; ++axis)
					next[axis] = particle.Position[axis] + particle.Velocity[axis] / rate;
				moving.push_back(index);
				targets.push_back(next);
				sweeps.push_back(
					Segment(FromQ(particle.Position), FromQ(Reach(particle, next, acceleration, radius)))
				);
			}
			const physics::PhysicsQueryParams filter = StaticFilter();
			sweepHits.assign(sweeps.size(), std::nullopt);
			physics::RaycastBatch(store, sweeps, filter, sweepHits);

			// Follow the surface: a rolling particle the sweep did not stop looks
			// for its ground under the new position.
			const int64_t depth = radius + radius * CONTACT_SKIN / ONE;
			for (size_t slot = 0; slot < moving.size(); ++slot) {
				const PhysicalParticle &particle = record.Particles[moving[slot]];
				if (sweepHits[slot] || !particle.Rolling) continue;
				Q3 below;
				for (int axis = 0; axis < 3; ++axis)
					below[axis] = targets[slot][axis] - particle.Contact[axis] * depth / ONE;
				probes.push_back(Segment(FromQ(targets[slot]), FromQ(below)));
			}
			probeHits.assign(probes.size(), std::nullopt);
			physics::RaycastBatch(store, probes, filter, probeHits);

			const auto log = [&](const PhysicalParticle &particle,
								 ecs::Entity hit,
								 core::Vector3 position,
								 core::Vector3 normal) {
				if (!report || record.Dying || reported >= field.MaxEventsPerStep) return;
				++reported;
				scene::ParticleCollision collision;
				collision.Field = record.Field;
				collision.Hit = hit;
				collision.Position = position;
				collision.Velocity = FromQ(particle.Velocity);
				collision.Normal = normal;
				collision.Colour = field.Colour;
				collision.Radius = field.Radius;
				collision.AgeSeconds = static_cast<float>(particle.Age) / record.TickRate;
				collision.ParticleId = particle.Id;
				collision.Response = field.Response;
				scene::LogParticleCollision(store, collision);
			};
			size_t probed = 0;
			for (size_t slot = 0; slot < moving.size(); ++slot) {
				PhysicalParticle &particle = record.Particles[moving[slot]];
				Q3 next = targets[slot];
				const std::optional<physics::ColliderHit> &hit = sweepHits[slot];
				// Water it falls into before it meets anything else.
				const auto met = WaterRound(still, next);
				const bool level = met && !met->Round;
				const bool fallsIn = met && (level ? particle.Position[1] > ToQ(met->Height) &&
														 (!hit || hit->Position.Y < met->Height)
												   : !WaterRound(still, particle.Position) &&
														 (!hit || WaterRound(still, ToQ(hit->Position))));
				if (fallsIn) {
					if (!hit && particle.Rolling) ++probed;
					const Q3 up = ToQ(met->Up);
					if (level)
						next[1] = ToQ(met->Height);
					else
						for (int axis = 0; axis < 3; ++axis)
							next[axis] += up[axis] * met->Under / ONE;
					log(particle, met->Body, FromQ(next), met->Normal);
					particle.Position = next;
					particle.Rolling = false;
					if (field.Response == scene::ParticleResponse::Die) particle.Age = lifetime;
					continue;
				}
				if (!hit) {
					if (particle.Rolling) {
						// Sit one radius off the ground, or fall when it has dropped away.
						const std::optional<physics::ColliderHit> &ground = probeHits[probed++];
						const Q3 surface = ground ? ToQ(ground->Normal) : Q3{};
						if (ground && Pressing(acceleration, surface) > 0) {
							const Q3 at = ToQ(ground->Position);
							for (int axis = 0; axis < 3; ++axis)
								next[axis] = at[axis] + surface[axis] * radius / ONE;
							particle.Contact = surface;
							particle.Resting = particle.Velocity == Q3{};
						} else {
							particle.Rolling = false;
						}
					}
					particle.Position = next;
					continue;
				}
				const Q3 normal = ToQ(hit->Normal);
				const Q3 at = ToQ(hit->Position);
				const Q3 before = particle.Velocity;
				log(particle, hit->Owner, hit->Position, hit->Normal);

				// Rest one radius off the surface so the next step starts outside it.
				for (int axis = 0; axis < 3; ++axis)
					particle.Position[axis] = at[axis] + normal[axis] * radius / ONE;
				particle.Contact = normal;
				particle.Rolling = false;
				switch (field.Response) {
				case scene::ParticleResponse::Die:
					particle.Age = lifetime;
					break;
				case scene::ParticleResponse::Stick:
					particle.Velocity = {};
					particle.Resting = true;
					break;
				case scene::ParticleResponse::Bounce: {
					const int64_t along = Dot(before, normal);
					if (along < 0) {
						const int64_t kept = along + along * restitution / ONE;
						for (int axis = 0; axis < 3; ++axis)
							particle.Velocity[axis] -= normal[axis] * kept / ONE;
					}
					const int64_t away = Dot(particle.Velocity, normal);
					if (away >= REST_SPEED) break;
					if (Pressing(acceleration, normal) > 0) {
						// Too slow to hop: drop the motion off the surface and roll.
						for (int axis = 0; axis < 3; ++axis)
							particle.Velocity[axis] -= normal[axis] * away / ONE;
						particle.Rolling = true;
					} else if (Length(particle.Velocity) < REST_SPEED) {
						particle.Velocity = {};
						particle.Resting = true;
					}
					break;
				}
				}
			}
			std::erase_if(record.Particles, [&](const PhysicalParticle &particle) {
				return particle.Age >= lifetime;
			});
			Spawn(store, record, tick);
		}

		// Brings one record to `clock.Now`. A new record, a changed clock or a
		// gap longer than a lifetime replays from `Now - Lifetime` with no
		// reports; an unshared clock skips the replay, since no other machine
		// could agree with it anyway.
		void Advance(
			ecs::Store &store,
			PhysicalParticleRecord &record,
			const water::WaterField &still,
			const Clock &clock
		) {
			const uint32_t lifetime = LifetimeTicks(record.Settings, clock.Rate);
			const auto changed = [&] {
				return record.Epoch != clock.Epoch || record.TickRate != clock.Rate ||
					   clock.Now < record.Tick;
			};
			if (record.Dying && record.Started && changed()) {
				// A dying record has no instance left to agree about; it only
				// needs to keep falling, so it adopts whatever clock remains.
				record.Epoch = clock.Epoch;
				record.TickRate = clock.Rate;
				record.Tick = clock.Now > 0 ? clock.Now - 1 : 0;
			}
			bool report = true;
			if (!record.Started || changed() || clock.Now - record.Tick > lifetime) {
				record.Particles.clear();
				record.Epoch = clock.Epoch;
				record.TickRate = clock.Rate;
				const uint64_t replay = clock.Shared ? lifetime : 0;
				record.Tick = clock.Now - std::min<uint64_t>(clock.Now, replay);
				record.Started = true;
				report = false;
			}
			const uint64_t live = clock.Now;
			while (record.Tick < live) {
				++record.Tick;
				// The last tick is the only one this machine reaches live
				// after a replay; ordinary catch-up reports every tick.
				Step(store, record, still, record.Tick, report || record.Tick == live);
			}
			record.Alpha = clock.Alpha;
		}
	}

	void StepPhysicalParticles(ecs::Store &store) {
		const bool anyField = store.CountMatching<scene::PhysicalParticleField>() > 0;
		if (!anyField && !store.HasResource<scene::PhysicalParticleWorld>()) return;
		ENGINE_PROFILE_CAT("physical particles", core::ProfileCategory::Particles);
		if (!store.HasResource<scene::PhysicalParticleWorld>())
			store.SetResource(scene::PhysicalParticleWorld{});

		// Collected first: stepping queries the weather, which may touch the store.
		struct Live {
			ecs::Entity Field;
			PhysicalParticleField Settings;
			core::Vector3 Origin;
		};
		std::vector<Live> fields;
		// A field in storage emits nothing; its live particles run out as a
		// destroyed field's do.
		store.Query<const PhysicalParticleField, const scene::Transform>()
			.Without<scene::OutsideWorld>()
			.Each([&](ecs::Entity entity,
					  const PhysicalParticleField &field,
					  const scene::Transform &transform) {
				fields.push_back(
					{entity, scene::SanitizePhysicalParticleField(field), transform.Frame.Position}
				);
			});

		// Taken out of the store while stepping: a weather query or the first
		// logged collision sets a resource, which may move the one holding them.
		std::vector<PhysicalParticleRecord> records =
			std::move(store.ResourceMutable<scene::PhysicalParticleWorld>()->Records);
		for (PhysicalParticleRecord &record : records)
			record.Dying = true;
		if (!fields.empty()) ENGINE_DELTA("game.particles.physical.step");
		for (const Live &field : fields) {
			auto found = std::find_if(records.begin(), records.end(), [&](const auto &record) {
				return record.Field == field.Field;
			});
			if (found == records.end()) {
				records.push_back({});
				found = records.end() - 1;
				found->Field = field.Field;
			}
			found->Settings = field.Settings;
			found->Origin = field.Origin;
			const auto *link = store.Get<scene::PhysicalParticleSource>(field.Field);
			found->Source = link ? link->Source : ecs::NULL_ENTITY;
			found->Dying = false;
		}

		const water::WaterField still = records.empty() ? water::WaterField{} : StillWater(store);
		for (PhysicalParticleRecord &record : records)
			Advance(store, record, still, ClockOf(store, record.Source));
		std::erase_if(records, [](const auto &record) { return record.Dying && record.Particles.empty(); });
		store.ResourceMutable<scene::PhysicalParticleWorld>()->Records = std::move(records);
	}

	void RegisterPhysicalParticleSystem(ecs::Scheduler &scheduler) {
		scheduler.Add(
			"particles.physical",
			ecs::Phase::Animation,
			StepPhysicalParticles,
			ecs::SystemOrder{{}, {}, {}, {"weather.runtime", "weather.ground"}}
		);
		scheduler.SetCategory("particles.physical", core::ProfileCategory::Particles);
	}
}
