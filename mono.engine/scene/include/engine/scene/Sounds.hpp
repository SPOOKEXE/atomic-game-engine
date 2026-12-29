#pragma once

// Where a `Sound` is in its clip, and what that means on each machine.
//
// A playing sound is an anchor: a position, the tick it was at and how fast it
// moves from there. The position is worked out from the anchor wherever it is
// asked for, so nothing is written or sent while a sound plays, and a client
// that joins late hears the right place. A play, pause, seek or speed change
// writes a new anchor, which is what crosses.
//
// `scene` plays nothing. The client's mixer follows these rows, and a machine
// with no device moves through the clip all the same.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::scene {

	// What last moved a sound's anchor. It tells a replica which signal to fire.
	enum class SoundAction : uint8_t {
		None,
		Play,
		Resume,
		Pause,
		Stop,
		// The clip ran out.
		End,
		// A seek, a speed change or a new clip, which no signal reports.
		Move,
	};

	// Whether a sound plays, and from where.
	//
	// Replicated, and written only when something changes. Apart from `Sound` so
	// that a server write to the volume does not carry an old answer about
	// playing. Widest first, with the padding named, as a snapshot writes it raw.
	struct SoundPlayback {
		// The position at `Tick`, in seconds of the clip.
		double Position = 0.0;

		// Where `Play` begins: the last position a script set, as on Roblox.
		double Start = 0.0;

		// The tick of the machine that wrote this, and the seconds one takes.
		uint64_t Tick = 0;
		double Step = 0.0;

		// Seconds of the clip per second.
		float Speed = 1.0f;

		// Moves on every write.
		uint32_t Revision = 0;

		// Moves when the position jumps, so a mixer seeks only then.
		uint32_t Jumps = 0;

		// Whether the position advances.
		bool Playing = false;

		SoundAction Action = SoundAction::None;

		// Whether the clip's length was unknown when this was written. The sound
		// starts when its clip arrives.
		bool Waiting = false;

		// Explicit padding, for the reason every other `Reserved` gives.
		uint8_t Reserved = 0;

		bool operator==(const SoundPlayback &) const = default;
	};

	// What this machine has noticed about a sound. Local and never saved.
	struct SoundProgress {
		// The sound this is about. A clone carries its original's row, which says
		// nothing about the clone.
		ecs::Entity Of = ecs::NULL_ENTITY;

		// The playback whose changes have been reported.
		SoundPlayback Seen;

		// Loops since `Play`, and how many of them belong to `Seen`.
		uint64_t Loops = 0;
		uint64_t SeenLoops = 0;

		// The clip `Loaded` was reported for.
		core::Name Loaded;

		// Whether this machine has looked at the sound before. The first look
		// reports nothing: a joining client was not there for the start.
		bool Known = false;

		// Whether the clip ran out here before the authority said so.
		bool Finished = false;

		// Whether the sound is a `PlayLocalSound` copy, destroyed once it ends.
		bool Disposable = false;

		uint8_t Reserved[5] = {};
	};

	// A point in the world a sound is heard from instead of from its parent. Local and
	// never saved: it stands on a copy that has no parent, see `PlaySoundCopy`.
	struct SoundSpot {
		core::Vector3 Position;
	};

	// What a client's own scripts changed on a sound the server made.
	//
	// On Roblox a client may play, seek and fade a server's sound for itself
	// alone, and keeps its change until the server changes the same property.
	// The server's row stays as it was sent. Local and never saved.
	struct LocalSound {
		// The server's row when each field was last in step, and what this
		// client hears. A field the server has moved since takes its value.
		Sound Authored;
		Sound Value;

		// This client's own playback, in force while the server's revision is
		// still `Base`.
		SoundPlayback Playback;
		uint32_t Base = 0;
		bool HasPlayback = false;
		uint8_t Reserved[3] = {};
	};

	// The level of every sound that names the group, multiplied into the groups
	// above it.
	struct SoundGroup {
		float Volume = 0.5f;
	};

	// `LocalSound` for a group.
	struct LocalSoundGroup {
		SoundGroup Authored;
		SoundGroup Value;
	};

	// How long each clip this machine holds is, by content name. A resource its
	// host fills. A clip that is missing here has not loaded.
	struct SoundLengths {
		std::unordered_map<uint32_t, double> Seconds;
		// Moves when an entry does.
		uint64_t Revision = 0;
	};

	// What a sound reported.
	enum class SoundEventKind : uint8_t {
		Loaded,
		Played,
		Paused,
		Resumed,
		Stopped,
		DidLoop,
		Ended,
	};

	// One report, in the order it happened.
	struct SoundEvent {
		// Increases by one per event over the life of the world.
		uint64_t Sequence = 0;
		ecs::Entity Instance = ecs::NULL_ENTITY;
		SoundEventKind Kind = SoundEventKind::Loaded;
		core::Name SoundId;
		// For `DidLoop`, how many times it has looped since `Play`.
		uint64_t Loops = 0;
	};

	// A world's latest reports, as a resource. Local and never saved. Runtimes
	// read it with a cursor.
	struct SoundEvents {
		// Events kept. A runtime further behind than this misses the oldest.
		static constexpr size_t MAXIMUM = 4096;

		std::deque<SoundEvent> Log;
		uint64_t NextSequence = 1;
	};

	// The fastest a sound plays, as on Roblox.
	inline constexpr float MAXIMUM_SOUND_SPEED = 20.0f;

	// The sound as this machine hears it: the row, with a client's own changes.
	Sound HeardSound(const ecs::Store &store, ecs::Entity sound);

	// The playback this machine follows.
	SoundPlayback HeardPlayback(const ecs::Store &store, ecs::Entity sound);

	// Names the last jump in the playback this machine follows: a start, a seek,
	// or a change of whose playback it is. The same value means it only ran on.
	uint64_t SoundJump(const ecs::Store &store, ecs::Entity sound);

	// Whether it is playing here.
	bool SoundPlaying(const ecs::Store &store, ecs::Entity sound);

	// The length of its clip in seconds, or 0 until the clip has loaded.
	double SoundLength(const ecs::Store &store, ecs::Entity sound);

	// Where playback is now, in seconds of the clip.
	double SoundPosition(const ecs::Store &store, ecs::Entity sound);

	// The product of a group's volume and those of the groups it is inside, or 1
	// for no group.
	float SoundGroupVolume(const ecs::Store &store, ecs::Entity group);

	// `Sound:Play`, `Resume`, `Pause` and `Stop`. In a replica they change what
	// this client hears of a server's sound and leave the server's row alone.
	//
	// `Play` begins at the last position a script set. `Resume` needs a sound
	// that is not playing and continues from where it is.
	// @return `false` when the entity is not a sound.
	//@{
	bool PlaySound(ecs::Store &store, ecs::Entity sound);
	bool ResumeSound(ecs::Store &store, ecs::Entity sound);
	bool PauseSound(ecs::Store &store, ecs::Entity sound);
	bool StopSound(ecs::Store &store, ecs::Entity sound);
	//@}

	// Moves playback, also while paused or stopped. Clamped to the clip once its
	// length is known.
	// @return `false` for a position that is not finite, or no sound.
	bool SeekSound(ecs::Store &store, ecs::Entity sound, double seconds);

	// Changes how fast the position moves, keeping where it is.
	bool SetSoundSpeed(ecs::Store &store, ecs::Entity sound, float speed);

	// Destroys the sound once it has ended.
	void DisposeSoundWhenEnded(ecs::Store &store, ecs::Entity sound);

	// Plays a copy of a sound that only this machine has, with no parent, and
	// destroys it once it has ended. It stays out of saves and off the wire.
	// @return The copy, or `NULL_ENTITY` when the world refused one.
	ecs::Entity PlaySoundCopy(ecs::Store &store, ecs::Entity sound);

	// Records the length of one clip, or replaces the world's table when another
	// one is newer.
	//@{
	void RecordSoundLength(SoundLengths &lengths, core::Name name, double seconds);
	void PublishSoundLengths(ecs::Store &store, const SoundLengths &lengths);
	//@}

	// Moves every sound to this tick: ends and loops the ones whose clip ran out,
	// starts the ones whose clip arrived, and reports all of it. A replica ends
	// nothing of the server's and works out its reports from the rows it got.
	// @return The number of playing sounds.
	size_t AdvanceSounds(ecs::Store &store);

	// Runs `AdvanceSounds` each tick, after the scripts, which hear its reports on
	// the next one. Idempotent.
	void RegisterSoundClockSystem(ecs::Scheduler &scheduler);

	// The events with a sequence at or after `cursor`, which then moves past the
	// newest.
	std::vector<SoundEvent> TakeSoundEvents(const ecs::Store &store, uint64_t &cursor);

	// The cursor that skips everything reported so far.
	uint64_t FirstSoundEvent(const ecs::Store &store);

	// Called by `RegisterSceneComponents` and the class tree.
	//@{
	void RegisterSoundComponents();
	void RegisterSoundProperties(ecs::ClassId sound, ecs::ClassId group);
	//@}
}
