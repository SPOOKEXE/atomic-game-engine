#pragma once

// Effects made of several parts that happen in time: a flash, then sparks, a scorch
// under them, a sound, smoke where each spark dies.
//
// A `VisualEffect` is an instance with a place. Its parts are ordinary instances
// under it: particle emitters, beams, trails, lights, projected decals, sounds and
// other effects, authored off. What happens to them and when is its `EffectEvent`
// children, one row each, so the whole effect is saved, cloned and sent like any
// other part of the tree and needs no script.
//
// **What a part does follows from its class**, so an event has no action to choose:
//
// - `ParticleEmitter`: a burst of `Count` particles, or with a `Duration` its own
//   `Rate` for that long.
// - `Beam`, `Trail` and the lights: on for `Duration`, then out over `FadeTime`.
// - `ProjectedDecal`: one stamp where the decal is.
// - `Sound`: played from its start.
// - `VisualEffect`: played.
//
// **When is the event's trigger**: a time, or the birth, the death or a point in the
// life of a particle this effect asked its `Source` emitter for. Then the part answers
// where that particle is. A beam and a trail have one place, so they answer to time only.
//
// **Effects make a graph.** The effects are its nodes and the events aimed at an effect
// its ways. A star that dies plays a whole effect where it was, whose own stars may play
// the next, or the same one again. Each such play is an `EffectRuns::Placed`, so one
// authored effect plays at many places at once. `Every` and `Skip` share the particles
// of a burst out among several events, `Scale` makes what follows smaller and slower,
// and `MaxDepth` or `MAX_EFFECT_DEPTH` ends a circle.
//
// Playing is a row, `EffectPlayback`, anchored to a tick like a sound's, so it
// replicates and one who joins half-way sees the rest. Everything that follows from
// it is `EffectRuns`, a resource of each machine that draws. The authored parts are
// never written.
//
// A particle a device steps is never read back. `StepEffects` follows those of a
// `Source` on the host instead, by the emitter's own functions, up to
// `MAX_FOLLOWED_PARTICLES`. Give a `Source` no `Rate` of its own running: its
// particles would take numbers the effect's own are followed by.
//
// @tier L8 · shared

#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/effects/ParticleSystem.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::core {
	class ByteReader;
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::effects {

	// What starts an event. Stored as its ordinal: append only.
	//
	// @since v0.28
	enum class EffectTrigger : uint8_t {
		// `Time` seconds into the effect.
		Time = 0,
		// Each particle of `Source`, as it is born.
		ParticleBorn = 1,
		// Each particle of `Source`, as its life ends.
		ParticleDied = 2,
		// Each particle of `Source`, once `LifeShare` of its life is over.
		ParticleLived = 3,
	};

	// What an author writes on a `VisualEffect`. Its place is the
	// `scene::Attachment` beside it.
	//
	// @since v0.28
	struct VisualEffect {
		// Seconds one play lasts, or 0 for as long as its timed events.
		float Duration = 0.0f;
		// Seconds of the effect per second. Its particles keep their own time.
		float TimeScale = 1.0f;
		// Starts again at the end, until stopped.
		bool Looped = false;
		// Plays by itself as it enters the world.
		bool AutoPlay = false;
	};

	// One row of an effect.
	//
	// @since v0.28
	struct EffectEvent {
		// The part it acts on.
		ecs::Entity Target = ecs::NULL_ENTITY;
		// The emitter whose particles trigger it; unused by `EffectTrigger::Time`.
		ecs::Entity Source = ecs::NULL_ENTITY;

		// Seconds into the effect, how many times, and how far apart.
		//@{
		float Time = 0.0f;
		int32_t Repeat = 1;
		float Interval = 0.1f;
		//@}

		// How long the target stays on, and how long it then takes to go out.
		//@{
		float Duration = 0.0f;
		float FadeTime = 0.0f;
		//@}

		// Particles in one burst.
		int32_t Count = 10;
		// How likely each time is to happen, 0 to 1.
		float Chance = 1.0f;
		// Share of the triggering particle's velocity its own particles start with. An
		// effect hands the particle's velocity on, and its own events take their share.
		float VelocityInheritance = 0.0f;

		EffectTrigger Trigger = EffectTrigger::Time;
		bool Enabled = true;
		// Whether what the event starts goes along with the particle: a light, a sound or
		// an effect. It stays where the particle dies.
		bool FollowParticle = false;

		// Of each burst of `Source`, only every so many-th particle triggers, beginning
		// after `Skip` of them.
		//@{
		int32_t Every = 1;
		int32_t Skip = 0;
		//@}
		// How large and how fast what it starts is, and how far a light at a particle reaches.
		// A particle hands it on to what it triggers, so it multiplies along a chain.
		float Scale = 1.0f;
		// The event happens only in an effect played less deep than this inside others,
		// or at any depth for 0.
		int32_t MaxDepth = 0;
		// For `EffectTrigger::ParticleLived`: when, as a share of its life. Each particle
		// draws its own between the two.
		core::NumberRange LifeShare{0.5f, 0.5f};
	};

	// Whether an effect plays, and since when. Replicated, and written only by
	// `PlayEffect` and `StopEffect`.
	struct EffectPlayback {
		// Seconds into the effect at `Tick`.
		double Position = 0.0;
		// The tick of the machine that wrote this, and the seconds one takes.
		uint64_t Tick = 0;
		double Step = 0.0;
		// Moves on every write.
		uint32_t Revision = 0;
		bool Playing = false;
		// Whether the stop also takes what is in the air.
		bool Cleared = false;
		// Explicit padding, which a snapshot holds two zero bytes for.
		uint8_t Reserved[2] = {};
	};

	// The most particles followed for their births and deaths in one world. One born
	// past it triggers nothing.
	inline constexpr size_t MAX_FOLLOWED_PARTICLES = 4096;
	// The most particles one event asks for at once.
	inline constexpr int32_t MAX_EVENT_PARTICLES = 1000;
	// The most lights that stand where a particle did.
	inline constexpr size_t MAX_EFFECT_FLASHES = 32;
	// The most sounds heard from where a particle was.
	inline constexpr size_t MAX_EFFECT_VOICES = 32;
	// The most effects that play where a particle was.
	inline constexpr size_t MAX_PLACED_EFFECTS = 2048;
	// Effects inside effects.
	inline constexpr int MAX_EFFECT_DEPTH = 8;
	// The most events of one effect that can happen: enabled ones, aimed at something.
	// One with more does not play.
	inline constexpr size_t MAX_EFFECT_EVENTS = 1024;

	// What each machine keeps for the effects it plays. A resource.
	struct EffectRuns {
		// What an event does, by the class of what it is aimed at.
		enum class Action : uint8_t { None, Emit, Stamp, Sound, Effect, Lamp, Ribbon };

		// One event of an effect as this machine last read it.
		struct Row {
			ecs::Entity Id = ecs::NULL_ENTITY;
			// arch-waiver ecs-copy: read again when `Run::Authored` moves, so a step need not walk the tree.
			EffectEvent Event;
			Action Does = Action::None;
		};

		// One playing effect.
		struct Run {
			// The `EffectPlayback` this machine has taken up. A newer one replaces what
			// `PlayEffectHere` started.
			uint32_t Revision = 0;
			// Seconds into the effect, and how many times it has started again.
			double Position = 0.0;
			uint32_t Loops = 0;
			int Depth = 0;
			// It is over, and stays here so that its row does not start it again.
			bool Done = false;
			// Fractions of a particle each emitting event owes.
			struct Debt {
				ecs::Entity Event = ecs::NULL_ENTITY;
				float Owed = 0.0f;
			};
			std::vector<Debt> Debts{};
			// Its emitters have been told how many particles to make room for.
			bool Reserved = false;
		};

		// What an effect says, read when something authored moved past `Authored` and
		// shared by all that play it.
		struct Plan {
			// Its events in tree order.
			std::vector<Row> Rows{};
			// Its seconds at each depth, worked out when first asked for.
			std::array<std::optional<double>, MAX_EFFECT_DEPTH> Lengths{};
			// Whether one of its events waits for a particle to have lived for a while.
			bool Watches = false;
			uint64_t Authored = 0;
		};

		// An effect that plays where a particle was, once and never looped.
		struct Placed {
			ecs::Entity Effect = ecs::NULL_ENTITY;
			core::Vector3 Position;
			core::Vector3 Velocity;
			float Scale = 1.0f;
			// `Followed::Key` of the particle it goes along with, or 0.
			uint64_t Rides = 0;
			Run State;
		};

		// A light standing where a particle was.
		struct Flash {
			ecs::Entity Light = ecs::NULL_ENTITY;
			core::Vector3 Position;
			float Age = 0.0f;
			float Duration = 0.0f;
			float FadeTime = 0.0f;
			// As `Placed::Rides`.
			uint64_t Rides = 0;
			// How many times as far it reaches as its light does. It is brighter by the square
			// of that, so what stands that much further off is lit as much.
			float Scale = 1.0f;
		};

		// A copy of a sound, heard from where a particle was.
		struct Voice {
			ecs::Entity Copy = ecs::NULL_ENTITY;
			ecs::Entity Sound = ecs::NULL_ENTITY;
			// As `Placed::Rides`.
			uint64_t Rides = 0;
		};

		// A particle of a `Source`, on the host.
		struct Followed {
			ecs::Entity Effect = ecs::NULL_ENTITY;
			ecs::Entity Emitter = ecs::NULL_ENTITY;
			// Never 0, and larger for one born later.
			uint64_t Key = 0;
			uint32_t Block = 0;
			// Its place in the burst it was born in.
			uint32_t Number = 0;
			// How deep inside others the effect plays that asked for it.
			int Depth = 0;
			ParticleState State;
		};

		// By effect. Ordered, so that one may start another while they are walked.
		std::map<uint64_t, Run> Runs;
		// By effect, for those that played. Ordered, so a reference outlives an insertion.
		std::map<uint64_t, Plan> Plans;
		// A deque, as one may start another while it is stepped.
		std::deque<Placed> Plays;
		// How far on each beam, trail or light is now, 0 to 1, by entity.
		std::unordered_map<uint64_t, float> Levels;
		std::vector<Flash> Flashes;
		std::vector<Voice> Voices;
		// In the order of their keys.
		std::vector<Followed> Particles;
		uint64_t LastKey = 0;

		// The writes and moves in and out of the world already taken up.
		uint64_t Seen = 0;
		// Times an event could not happen for want of room.
		uint64_t Refused = 0;
		// Effects with more than `MAX_EFFECT_EVENTS`, each told of once.
		std::unordered_set<uint64_t> Overfull;
	};

	// Plays an effect from its start, or from `seconds` in. On a client an effect the
	// server made plays there alone, until the server next plays or stops it.
	//
	// @return `false` when the entity is not an effect.
	bool PlayEffect(ecs::Store &store, ecs::Entity effect, double seconds = 0.0);

	// Ends an effect. What is in the air finishes, unless `clear`.
	bool StopEffect(ecs::Store &store, ecs::Entity effect, bool clear = false);

	// The same on this machine alone and without writing a row: what a client does
	// with a server's effect, and an editor's preview.
	//@{
	bool PlayEffectHere(ecs::Store &store, ecs::Entity effect, double seconds = 0.0);
	bool StopEffectHere(ecs::Store &store, ecs::Entity effect, bool clear = false);
	//@}

	// Whether it plays here now.
	bool EffectPlaying(const ecs::Store &store, ecs::Entity effect);

	// Seconds into the play that is running here, or 0.
	double EffectPosition(const ecs::Store &store, ecs::Entity effect);

	// Seconds one play lasts: `Duration`, or until its last timed event is over.
	double EffectLength(const ecs::Store &store, ecs::Entity effect);

	// Seconds one event keeps its target busy after `Time`, repeats included.
	double EffectEventLength(const ecs::Store &store, const EffectEvent &event);

	// How far on effects hold a beam, a trail or a light, 0 to 1. A thing is drawn at
	// the greater of this and its own `Enabled`.
	float EffectLevel(const EffectRuns *runs, ecs::Entity target);

	// How bright a flash is now, 0 to 1.
	float FlashLevel(const EffectRuns::Flash &flash);

	// Moves every playing effect on and asks its parts for what is due. Runs before
	// `RefreshEmitters`, on each machine that draws. A world without effects costs a
	// count of rows.
	//
	// @return How many effects are playing.
	size_t StepEffects(ecs::Store &store, float delta);

	void WriteVisualEffects(core::ByteWriter &writer, const void *source, size_t count);
	void ReadVisualEffects(core::ByteReader &reader, void *destination, size_t count);
	void WriteEffectEvents(core::ByteWriter &writer, const void *source, size_t count);
	void ReadEffectEvents(core::ByteReader &reader, void *destination, size_t count);
	void WriteEffectPlaybacks(core::ByteWriter &writer, const void *source, size_t count);
	void ReadEffectPlaybacks(core::ByteReader &reader, void *destination, size_t count);
}
