#include "PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>
#include <unordered_map>
#include <vector>

// One rule holds this file together: a machine writes a sound's row only when it
// owns the row. A replica's own changes go to `LocalSound` and `LocalSoundGroup`
// beside it, and every reader here asks for the two merged.

namespace engine::scene {
	namespace {
		using ecs::Entity;
		using ecs::PropertyDescriptor;
		using ecs::Store;

		// Loops one tick may report. A clip of a few samples at full speed wraps
		// more often than anybody listens for.
		constexpr uint64_t MAXIMUM_LOOPS_PER_TICK = 16;

		// Groups a sound's level is followed through.
		constexpr size_t MAXIMUM_GROUP_DEPTH = 64;

		// How long a `PlayLocalSound` copy waits for a clip that never comes.
		constexpr double DISPOSABLE_WAIT_SECONDS = 60.0;

		// Whether this machine may write the entity's own rows.
		bool OwnsSound(const Store &store, Entity entity) {
			return !store.AdoptOnly() || Store::IsPredicted(entity);
		}

		// The fields a client's change is kept for until the server changes them.
		template <class Body> void EachSoundField(Body &&body) {
			body(&Sound::Group);
			body(&Sound::SoundId);
			body(&Sound::Volume);
			body(&Sound::Pan);
			body(&Sound::RollOffMinDistance);
			body(&Sound::RollOffMaxDistance);
			body(&Sound::Looped);
		}

		template <class Body> void EachField(const Sound &, Body &&body) {
			EachSoundField(body);
		}
		template <class Body> void EachField(const SoundGroup &, Body &&body) {
			body(&SoundGroup::Volume);
		}

		// Gives the fields the server has moved since `authored` its value.
		template <class Row> void FollowServer(const Row &row, Row &authored, Row &value) {
			EachField(row, [&](auto member) {
				if (row.*member == authored.*member) return;
				authored.*member = row.*member;
				value.*member = row.*member;
			});
		}

		// A row merged with this client's changes to it.
		template <class Row, class Local> Row Heard(const Store &store, Entity entity) {
			const Row *row = store.Get<Row>(entity);
			if (row == nullptr) return {};
			const Local *local = store.Get<Local>(entity);
			if (local == nullptr) return *row;
			Row authored = local->Authored;
			Row value = local->Value;
			FollowServer(*row, authored, value);
			return value;
		}

		struct FoundPlayback {
			SoundPlayback Row;
			// Whether `Row::Tick` is this machine's own.
			bool Local = true;
		};

		FoundPlayback FindPlayback(const Store &store, Entity entity) {
			const SoundPlayback *row = store.Get<SoundPlayback>(entity);
			if (row == nullptr) return {};
			if (OwnsSound(store, entity)) return {*row, true};
			const LocalSound *local = store.Get<LocalSound>(entity);
			if (local != nullptr && local->HasPlayback && local->Base == row->Revision) {
				return {local->Playback, true};
			}
			return {*row, false};
		}

		// Seconds of real time since the anchor was written.
		double AnchorAge(const Store &store, const FoundPlayback &found) {
			return world::SecondsSinceTick(store, found.Row.Tick, found.Row.Step, found.Local);
		}

		// Where playback would be with no end to the clip.
		double UnboundedPosition(const Store &store, const FoundPlayback &found) {
			if (!found.Row.Playing) return found.Row.Position;
			return found.Row.Position + AnchorAge(store, found) * static_cast<double>(found.Row.Speed);
		}

		double LengthOf(const Store &store, core::Name clip) {
			const SoundLengths *lengths = clip.IsValid() ? store.Resource<SoundLengths>() : nullptr;
			if (lengths == nullptr) return 0.0;
			const auto found = lengths->Seconds.find(clip.Id());
			return found == lengths->Seconds.end() ? 0.0 : found->second;
		}

		double PositionOf(const Store &store, Entity entity, const FoundPlayback &found) {
			const Sound sound = HeardSound(store, entity);
			const double length = LengthOf(store, sound.SoundId);
			// A clip that has not loaded is not moving yet.
			if (!(length > 0.0)) return found.Row.Position;
			const double position = UnboundedPosition(store, found);
			if (position < length) return position;
			return sound.Looped && found.Row.Playing ? std::fmod(position, length) : length;
		}

		void Report(Store &store, Entity entity, SoundEventKind kind, core::Name clip, uint64_t loops = 0) {
			if (store.Resource<SoundEvents>() == nullptr) store.SetResource(SoundEvents{});
			SoundEvents &events = *store.ResourceMutable<SoundEvents>();
			if (events.Log.size() >= SoundEvents::MAXIMUM) events.Log.pop_front();
			events.Log.push_back({events.NextSequence++, entity, kind, clip, loops});
		}

		SoundProgress ProgressOf(const Store &store, Entity entity) {
			const SoundProgress *held = store.Get<SoundProgress>(entity);
			if (held != nullptr && held->Of == entity) return *held;
			SoundProgress made;
			made.Of = entity;
			return made;
		}

		LocalSound LocalOf(const Store &store, Entity entity) {
			const Sound &row = *store.Get<Sound>(entity);
			const LocalSound *held = store.Get<LocalSound>(entity);
			if (held == nullptr) {
				LocalSound made;
				made.Authored = row;
				made.Value = row;
				return made;
			}
			LocalSound local = *held;
			FollowServer(row, local.Authored, local.Value);
			return local;
		}

		// Reports the clip the sound has now, once.
		void NoticeClip(Store &store, Entity entity, SoundProgress &progress) {
			const core::Name clip = HeardSound(store, entity).SoundId;
			const core::Name loaded = LengthOf(store, clip) > 0.0 ? clip : core::Name();
			if (progress.Loaded == loaded) return;
			progress.Loaded = loaded;
			if (loaded.IsValid()) Report(store, entity, SoundEventKind::Loaded, loaded);
		}

		// Writes a new anchor at `tick`, where this machine may write one.
		void AnchorAt(
			Store &store, Entity entity, SoundPlayback next, SoundAction action, bool jump, uint64_t tick
		) {
			next.Tick = tick;
			next.Step = static_cast<double>(store.Time().Delta);
			next.Revision++;
			if (jump) next.Jumps++;
			next.Action = action;
			next.Waiting = next.Playing && !(SoundLength(store, entity) > 0.0);

			if (OwnsSound(store, entity)) {
				store.Set(entity, next);
			} else {
				LocalSound local = LocalOf(store, entity);
				const SoundPlayback *row = store.Get<SoundPlayback>(entity);
				local.Playback = next;
				local.Base = row != nullptr ? row->Revision : 0;
				local.HasPlayback = true;
				store.Set(entity, local);
			}

			SoundProgress progress = ProgressOf(store, entity);
			progress.Seen = next;
			progress.SeenLoops = 0;
			progress.Known = true;
			progress.Finished = false;
			if (action == SoundAction::Play) progress.Loops = 0;
			// Ahead of what the caller reports about it.
			NoticeClip(store, entity, progress);
			store.Set(entity, progress);
		}

		// `AnchorAt` for this tick.
		void Anchor(Store &store, Entity entity, SoundPlayback next, SoundAction action, bool jump) {
			AnchorAt(store, entity, next, action, jump, store.Time().Tick);
		}

		// The playback with its position brought up to now.
		SoundPlayback PlaybackNow(const Store &store, Entity entity) {
			const FoundPlayback found = FindPlayback(store, entity);
			SoundPlayback now = found.Row;
			now.Position = PositionOf(store, entity, found);
			now.Playing = now.Playing && !ProgressOf(store, entity).Finished;
			return now;
		}

		bool IsSound(const Store &store, Entity entity) {
			return store.Alive(entity) && store.Has<Sound>(entity);
		}

		// Starts from where the position is, reporting `action`.
		void StartFromHere(Store &store, Entity entity, SoundAction action) {
			SoundPlayback next = PlaybackNow(store, entity);
			const double length = SoundLength(store, entity);
			if (length > 0.0 && next.Position >= length) next.Position = 0.0;
			next.Playing = true;
			Anchor(store, entity, next, action, true);
			Report(
				store,
				entity,
				action == SoundAction::Resume ? SoundEventKind::Resumed : SoundEventKind::Played,
				HeardSound(store, entity).SoundId
			);
		}

		// Reports what a replica's new row says happened.
		void ReportChange(
			Store &store,
			Entity entity,
			const SoundProgress &progress,
			const SoundPlayback &now,
			core::Name clip
		) {
			const SoundPlayback &seen = progress.Seen;
			if (now.Playing) {
				const bool started = !seen.Playing || progress.Finished;
				if (started && now.Action == SoundAction::Resume) {
					Report(store, entity, SoundEventKind::Resumed, clip);
				} else if (started || now.Action == SoundAction::Play) {
					Report(store, entity, SoundEventKind::Played, clip);
				}
				return;
			}
			if (now.Action == seen.Action && !seen.Playing) return;
			if (now.Action == SoundAction::Pause) Report(store, entity, SoundEventKind::Paused, clip);
			if (now.Action == SoundAction::Stop) Report(store, entity, SoundEventKind::Stopped, clip);
			if (now.Action == SoundAction::End && !progress.Finished)
				Report(store, entity, SoundEventKind::Ended, clip);
		}

		// @return Whether the sound is playing.
		bool AdvanceSound(Store &store, Entity entity) {
			if (!store.AdoptOnly()) {
				// Nothing to merge on a machine that owns its rows.
			} else if (const LocalSound *held = store.Get<LocalSound>(entity)) {
				const LocalSound local = LocalOf(store, entity);
				bool moved = false;
				EachSoundField([&](auto member) {
					moved |= local.Authored.*member != held->Authored.*member;
				});
				if (moved) store.Set(entity, local);
			}

			const Sound sound = HeardSound(store, entity);
			const double length = LengthOf(store, sound.SoundId);
			SoundProgress progress = ProgressOf(store, entity);
			const SoundProgress before = progress;

			NoticeClip(store, entity, progress);

			FoundPlayback found = FindPlayback(store, entity);
			const bool first = !progress.Known;
			if (first || found.Row != progress.Seen) {
				if (!first) ReportChange(store, entity, progress, found.Row, sound.SoundId);
				if (found.Row.Action == SoundAction::Play) progress.Loops = 0;
				progress.Seen = found.Row;
				progress.SeenLoops = 0;
				progress.Known = true;
				progress.Finished = false;
			}

			const bool copied = first || !(before.Seen == found.Row);
			if (copied && store.AdoptOnly() && OwnsSound(store, entity) && found.Row.Playing) {
				// A copy of another row, such as a player's own copy of the server's
				// interface. Its tick is not this machine's, so it starts here: where
				// the server has it, or where the copied row began.
				SoundPlayback next = found.Row;
				if (store.Has<ecs::InstanceProjection>(entity))
					next.Position = PositionOf(store, entity, {found.Row, false});
				next.Tick = store.Time().Tick;
				next.Step = static_cast<double>(store.Time().Delta);
				next.Waiting = !(length > 0.0);
				store.Set(entity, next);
				found.Row = next;
				progress.Seen = next;
			}

			if (found.Local && found.Row.Playing) {
				const double delta = static_cast<double>(store.Time().Delta);
				const bool arrived = found.Row.Waiting && length > 0.0;
				if (arrived || found.Row.Step != delta) {
					SoundPlayback next = found.Row;
					uint64_t tick = store.Time().Tick;
					if (!next.Waiting && tick > next.Tick) {
						// The old step holds up to the last tick, and this tick is
						// the first at the new one.
						tick--;
						next.Position += static_cast<double>(tick - next.Tick) * next.Step * next.Speed;
						if (sound.Looped && length > 0.0) next.Position = std::fmod(next.Position, length);
					}
					store.Set(entity, progress);
					// A clip that arrived starts here, wherever another machine had it.
					AnchorAt(store, entity, next, next.Action, arrived, tick);
					progress = ProgressOf(store, entity);
					found = FindPlayback(store, entity);
				}
			}

			bool playing = found.Row.Playing && !progress.Finished;
			const double position = playing && length > 0.0 ? UnboundedPosition(store, found) : 0.0;
			if (playing && length > 0.0 && position >= length) {
				if (sound.Looped) {
					const auto loops = static_cast<uint64_t>(position / length);
					if (loops > progress.SeenLoops) {
						const uint64_t crossed = loops - progress.SeenLoops;
						progress.SeenLoops = loops;
						if (first) {
							progress.Loops = loops;
						} else {
							const uint64_t reported = std::min(crossed, MAXIMUM_LOOPS_PER_TICK);
							progress.Loops += crossed;
							for (uint64_t back = reported; back > 0; back--) {
								Report(
									store,
									entity,
									SoundEventKind::DidLoop,
									sound.SoundId,
									progress.Loops - back + 1
								);
							}
						}
					}
				} else {
					playing = false;
					if (!first) Report(store, entity, SoundEventKind::Ended, sound.SoundId);
					if (found.Local) {
						SoundPlayback next = found.Row;
						next.Position = 0.0;
						next.Playing = false;
						store.Set(entity, progress);
						Anchor(store, entity, next, SoundAction::End, false);
						progress = ProgressOf(store, entity);
					} else {
						progress.Finished = true;
					}
				}
			}

			if (!(progress.Seen == before.Seen) || progress.Loops != before.Loops ||
				progress.SeenLoops != before.SeenLoops || progress.Loaded != before.Loaded ||
				progress.Known != before.Known || progress.Finished != before.Finished) {
				store.Set(entity, progress);
			}
			return playing;
		}

		// --- the properties ------------------------------------------------------

		template <class Value> constexpr ecs::PropertyType TypeFor() {
			if constexpr (std::is_same_v<Value, bool>) return ecs::PropertyType::Bool;
			if constexpr (std::is_same_v<Value, float>) return ecs::PropertyType::Float;
			if constexpr (std::is_same_v<Value, double>) return ecs::PropertyType::Double;
			if constexpr (std::is_same_v<Value, core::Name>) return ecs::PropertyType::Name;
			if constexpr (std::is_same_v<Value, Entity>) return ecs::PropertyType::Reference;
		}

		template <class> struct FieldOf;
		template <class Row, class Type> struct FieldOf<Type Row::*> {
			using Component = Row;
			using Value = Type;
		};

		template <class Row> struct LocalRow;
		template <> struct LocalRow<Sound> {
			using Type = LocalSound;
		};
		template <> struct LocalRow<SoundGroup> {
			using Type = LocalSoundGroup;
		};

		LocalSoundGroup LocalGroupOf(const Store &store, Entity entity) {
			const SoundGroup &row = *store.Get<SoundGroup>(entity);
			const LocalSoundGroup *held = store.Get<LocalSoundGroup>(entity);
			LocalSoundGroup local = held != nullptr ? *held : LocalSoundGroup{row, row};
			FollowServer(row, local.Authored, local.Value);
			return local;
		}

		// Writes one field to the row, or to this client's copy of it.
		template <auto Member>
		bool
		WriteSoundField(Store &store, Entity entity, const typename FieldOf<decltype(Member)>::Value &value) {
			using Row = typename FieldOf<decltype(Member)>::Component;
			const Row *row = store.Get<Row>(entity);
			if (row == nullptr) return false;
			if (OwnsSound(store, entity)) {
				if (row->*Member == value) return true;
				Row next = *row;
				next.*Member = value;
				store.Set(entity, next);
			} else if constexpr (std::is_same_v<Row, Sound>) {
				LocalSound local = LocalOf(store, entity);
				if (store.Has<LocalSound>(entity) && local.Value.*Member == value) return true;
				local.Value.*Member = value;
				store.Set(entity, local);
			} else {
				LocalSoundGroup local = LocalGroupOf(store, entity);
				if (store.Has<LocalSoundGroup>(entity) && local.Value.*Member == value) return true;
				local.Value.*Member = value;
				store.Set(entity, local);
			}
			return true;
		}

		template <auto Member> PropertyDescriptor SoundField(std::string_view name) {
			using Row = typename FieldOf<decltype(Member)>::Component;
			using Value = typename FieldOf<decltype(Member)>::Value;
			using Local = typename LocalRow<Row>::Type;
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = TypeFor<Value>();
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Field;
			// A client changes what it hears and never the server's row.
			property.ReplicaLocalWrite = true;
			property.Reads =
				&ecs::ComponentSet::Intern({ecs::Components::Of<Row>(), ecs::Components::Of<Local>()});
			property.Writes = &ecs::ComponentSet::Intern({ecs::Components::Of<Row>()});
			property.Get = [](const Store &store, Entity entity, void *out) {
				if (!store.Has<Row>(entity)) return false;
				*static_cast<Value *>(out) = Heard<Row, Local>(store, entity).*Member;
				return true;
			};
			property.Set = [](Store &store, Entity entity, const void *value) {
				return WriteSoundField<Member>(store, entity, *static_cast<const Value *>(value));
			};
			return property;
		}

		// `SoundField` with its value held to a range. NaN is refused.
		template <auto Member, int Low, int High> PropertyDescriptor RangedField(std::string_view name) {
			PropertyDescriptor property = SoundField<Member>(name);
			property.Set = [](Store &store, Entity entity, const void *value) {
				const float wanted = *static_cast<const float *>(value);
				if (std::isnan(wanted)) return false;
				return WriteSoundField<Member>(
					store, entity, std::clamp(wanted, static_cast<float>(Low), static_cast<float>(High))
				);
			};
			return property;
		}

		// A property worked out from the playback.
		template <class Value, Value (*Read)(const Store &, Entity)>
		PropertyDescriptor PlaybackField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = TypeFor<Value>();
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Writable = false;
			property.DocumentWritable = false;
			property.Reads = &ecs::ComponentSet::Intern(
				{ecs::Components::Of<SoundPlayback>(), ecs::Components::Of<LocalSound>()}
			);
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const Store &store, Entity entity, void *out) {
				if (!store.Has<Sound>(entity)) return false;
				*static_cast<Value *>(out) = Read(store, entity);
				return true;
			};
			property.Set = [](Store &, Entity, const void *) { return false; };
			return property;
		}

		// The same, assigned through `Write`.
		template <class Value, Value (*Read)(const Store &, Entity), bool (*Write)(Store &, Entity, Value)>
		PropertyDescriptor PlaybackControl(std::string_view name) {
			PropertyDescriptor property = PlaybackField<Value, Read>(name);
			property.Writable = true;
			property.DocumentWritable = true;
			property.ReplicaLocalWrite = true;
			property.Kind = ecs::PropertyKind::Field;
			property.Writes = &ecs::ComponentSet::Intern({ecs::Components::Of<SoundPlayback>()});
			property.Set = [](Store &store, Entity entity, const void *value) {
				return Write(store, entity, *static_cast<const Value *>(value));
			};
			return property;
		}

		bool SetPlaying(Store &store, Entity entity, bool playing) {
			if (!IsSound(store, entity)) return false;
			if (playing == SoundPlaying(store, entity)) return true;
			if (!playing) return PauseSound(store, entity);
			const bool paused = FindPlayback(store, entity).Row.Action == SoundAction::Pause;
			StartFromHere(store, entity, paused ? SoundAction::Resume : SoundAction::Play);
			return true;
		}

		float SpeedOf(const Store &store, Entity entity) {
			return HeardPlayback(store, entity).Speed;
		}

		bool ClipLoaded(const Store &store, Entity entity) {
			return SoundLength(store, entity) > 0.0;
		}

		bool NotPlaying(const Store &store, Entity entity) {
			return !SoundPlaying(store, entity);
		}

		bool SetClip(Store &store, Entity entity, const void *value) {
			const auto clip = *static_cast<const core::Name *>(value);
			if (!store.Has<Sound>(entity)) return false;
			if (HeardSound(store, entity).SoundId == clip) return true;
			const bool written = WriteSoundField<&Sound::SoundId>(store, entity, clip);
			// A position in the old clip means nothing in the new one.
			SoundPlayback next = FindPlayback(store, entity).Row;
			next.Playing = SoundPlaying(store, entity);
			if (next.Playing || next.Position != 0.0 || next.Start != 0.0) {
				next.Position = 0.0;
				next.Start = 0.0;
				Anchor(store, entity, next, next.Playing ? SoundAction::Move : next.Action, true);
			}
			return written;
		}

		bool SetLooped(Store &store, Entity entity, const void *value) {
			const bool looped = *static_cast<const bool *>(value);
			if (!store.Has<Sound>(entity)) return false;
			if (HeardSound(store, entity).Looped == looped) return true;
			const bool playing = SoundPlaying(store, entity);
			// The anchor may be loops ago, which would be past the end without them.
			const SoundPlayback now = PlaybackNow(store, entity);
			const bool written = WriteSoundField<&Sound::Looped>(store, entity, looped);
			if (playing) Anchor(store, entity, now, SoundAction::Move, false);
			return written;
		}

		constexpr ecs::PropertyDoc SOUND_PROPERTY_DOCS[] = {
			{"SoundId", "Published audio asset that plays."},
			{"Volume", "Loudness, 1 as authored, 0 to 10."},
			{"Pan", "Stereo placement, -1 full left to 1 full right."},
			{"SoundGroup", "Group whose volume multiplies this sound's; nil for none."},
			{"Looped", "Starts again when it ends."},
			{"Playing", "Whether it is playing. Assigning false pauses it and true continues it."},
			{"PlaybackSpeed", "Seconds of the clip played per second, 0 to 20; pitch follows it."},
			{"TimePosition", "Position in the clip, in seconds; assigning it seeks. Never saved."},
			{"TimeLength", "Length of the clip, in seconds; 0 until it has loaded."},
			{"IsLoaded", "Whether this machine holds the clip."},
			{"IsPlaying", "Whether it is playing, read-only."},
			{"IsPaused", "Whether it is not playing, read-only."},
			{"RollOffMinDistance", "Distance in metres within which a positional sound is at full volume."},
			{"RollOffMaxDistance", "Distance in metres at which a positional sound falls silent."},
		};

		constexpr ecs::PropertyDoc SOUND_GROUP_PROPERTY_DOCS[] = {
			{"Volume", "Multiplies every sound in the group and every group inside it, 0 to 10."},
		};

		template <class T> void RegisterLocalRow(const char *name) {
			ecs::Components::Register<T>(
				name,
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *rows = static_cast<T *>(destination);
					for (size_t index = 0; index < count; index++)
						rows[index] = {};
				}
			);
		}
	}

	Sound HeardSound(const Store &store, Entity sound) {
		return Heard<Sound, LocalSound>(store, sound);
	}

	SoundPlayback HeardPlayback(const Store &store, Entity sound) {
		return FindPlayback(store, sound).Row;
	}

	uint64_t SoundJump(const Store &store, Entity sound) {
		const FoundPlayback found = FindPlayback(store, sound);
		return (found.Local ? uint64_t{1} << 32 : 0) | found.Row.Jumps;
	}

	bool SoundPlaying(const Store &store, Entity sound) {
		const SoundPlayback playback = FindPlayback(store, sound).Row;
		if (!playback.Playing) return false;
		// `Finished` speaks of the playback it was noticed on.
		const SoundProgress progress = ProgressOf(store, sound);
		return !(progress.Finished && progress.Seen == playback);
	}

	double SoundLength(const Store &store, Entity sound) {
		return LengthOf(store, HeardSound(store, sound).SoundId);
	}

	double SoundPosition(const Store &store, Entity sound) {
		const FoundPlayback found = FindPlayback(store, sound);
		// The server says where an ended sound is, and it says 0.
		if (found.Row.Playing && !SoundPlaying(store, sound)) return 0.0;
		return PositionOf(store, sound, found);
	}

	float SoundGroupVolume(const Store &store, Entity group) {
		float volume = 1.0f;
		for (size_t depth = 0; depth < MAXIMUM_GROUP_DEPTH; depth++) {
			if (group == ecs::NULL_ENTITY || !store.Alive(group) || !store.Has<SoundGroup>(group)) break;
			volume *= Heard<SoundGroup, LocalSoundGroup>(store, group).Volume;
			group = store.ParentOf(group);
		}
		return volume;
	}

	bool PlaySound(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return false;
		SoundPlayback next = FindPlayback(store, sound).Row;
		const double length = SoundLength(store, sound);
		next.Position = length > 0.0 && next.Start >= length ? 0.0 : next.Start;
		next.Playing = true;
		Anchor(store, sound, next, SoundAction::Play, true);
		Report(store, sound, SoundEventKind::Played, HeardSound(store, sound).SoundId);
		return true;
	}

	bool ResumeSound(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return false;
		if (!SoundPlaying(store, sound)) StartFromHere(store, sound, SoundAction::Resume);
		return true;
	}

	bool PauseSound(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return false;
		if (!SoundPlaying(store, sound)) return true;
		SoundPlayback next = PlaybackNow(store, sound);
		next.Playing = false;
		Anchor(store, sound, next, SoundAction::Pause, false);
		Report(store, sound, SoundEventKind::Paused, HeardSound(store, sound).SoundId);
		return true;
	}

	bool StopSound(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return false;
		SoundPlayback next = PlaybackNow(store, sound);
		if (!next.Playing && next.Position == 0.0) return true;
		next.Playing = false;
		next.Position = 0.0;
		Anchor(store, sound, next, SoundAction::Stop, false);
		Report(store, sound, SoundEventKind::Stopped, HeardSound(store, sound).SoundId);
		return true;
	}

	bool SeekSound(Store &store, Entity sound, double seconds) {
		if (!IsSound(store, sound) || !std::isfinite(seconds)) return false;
		SoundPlayback next = PlaybackNow(store, sound);
		const double length = SoundLength(store, sound);
		next.Position = std::max(0.0, seconds);
		if (length > 0.0) next.Position = std::min(next.Position, length);
		next.Start = next.Position;
		Anchor(store, sound, next, next.Playing ? SoundAction::Move : next.Action, true);
		return true;
	}

	bool SetSoundSpeed(Store &store, Entity sound, float speed) {
		if (!IsSound(store, sound) || std::isnan(speed)) return false;
		SoundPlayback next = PlaybackNow(store, sound);
		speed = std::clamp(speed, 0.0f, MAXIMUM_SOUND_SPEED);
		if (next.Speed == speed) return true;
		next.Speed = speed;
		Anchor(store, sound, next, next.Playing ? SoundAction::Move : next.Action, false);
		return true;
	}

	void DisposeSoundWhenEnded(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return;
		SoundProgress progress = ProgressOf(store, sound);
		progress.Disposable = true;
		store.Set(sound, progress);
	}

	Entity PlaySoundCopy(Store &store, Entity sound) {
		if (!IsSound(store, sound)) return ecs::NULL_ENTITY;
		Sound row = HeardSound(store, sound);
		// A copy that looped would never end.
		row.Looped = false;
		SoundPlayback playback;
		playback.Speed = FindPlayback(store, sound).Row.Speed;
		const Entity copy =
			store.CreatePredictedInstance(store.ClassOf(sound), store.InstanceNameOf(sound).Text());
		if (copy == ecs::NULL_ENTITY) return copy;
		store.Set(copy, ecs::ClientLocal{});
		store.Set(copy, row);
		store.Set(copy, playback);
		PlaySound(store, copy);
		DisposeSoundWhenEnded(store, copy);
		return copy;
	}

	void RecordSoundLength(SoundLengths &lengths, core::Name name, double seconds) {
		if (!name.IsValid() || !std::isfinite(seconds) || !(seconds > 0.0)) return;
		double &held = lengths.Seconds[name.Id()];
		if (held == seconds) return;
		held = seconds;
		lengths.Revision++;
	}

	void PublishSoundLengths(Store &store, const SoundLengths &lengths) {
		const SoundLengths *held = store.Resource<SoundLengths>();
		if (held != nullptr && held->Revision == lengths.Revision) return;
		store.SetResource(lengths);
	}

	size_t AdvanceSounds(Store &store) {
		// A sound that neither plays nor waits to be destroyed changes nothing in a
		// tick, until somebody writes one of the rows it is worked out from. So a pass
		// that wrote nothing leaves the list of the others, and the next one looks at
		// those alone. Kept per thread and per store: a miss costs a walk.
		struct Stirring {
			std::array<uint64_t, 8> Key{};
			std::vector<Entity> Sounds;
			size_t All = 0;
		};
		static thread_local std::unordered_map<uint64_t, Stirring> settled;
		const std::array<ecs::ComponentId, 6> read{
			ecs::Components::Of<Sound>(),
			ecs::Components::Of<SoundPlayback>(),
			ecs::Components::Of<LocalSound>(),
			ecs::Components::Of<SoundProgress>(),
			ecs::Components::Of<ecs::InstanceProjection>(),
			ecs::Components::Of<ecs::InstanceClass>(),
		};
		bool trusted = true;
		for (const ecs::ComponentId id : read)
			trusted = trusted && !store.ComponentMutationEscaped(id);
		const auto current = [&] {
			const SoundLengths *lengths = store.Resource<SoundLengths>();
			std::array<uint64_t, 8> key{lengths != nullptr ? lengths->Revision + 1 : 0, store.AdoptOnly()};
			for (size_t at = 0; at < read.size(); at++)
				key[at + 2] = store.ComponentMutationVersion(read[at]);
			return key;
		};
		const std::array<uint64_t, 8> before = current();
		const auto known = trusted ? settled.find(store.Identity()) : settled.end();
		const bool resting = known != settled.end() && known->second.Key == before;

		// Collected first, because what follows writes to the store.
		std::vector<Entity> sounds;
		size_t all = 0;
		if (resting) {
			sounds = known->second.Sounds;
			all = known->second.All;
		} else {
			store.Each<const Sound>([&](Entity entity, const Sound &) { sounds.push_back(entity); });
			all = sounds.size();
		}

		std::vector<Entity> stirring;
		size_t playing = 0;
		for (const Entity entity : sounds) {
			if (!store.Alive(entity)) continue;
			const SoundProgress *progress = store.Get<SoundProgress>(entity);
			// One tick after the report, so a handler still finds the sound.
			const bool disposable = progress != nullptr && progress->Disposable && progress->Of == entity;
			if (disposable && !SoundPlaying(store, entity)) {
				store.DestroyInstance(entity);
				continue;
			}
			const bool plays = AdvanceSound(store, entity);
			playing += plays ? 1 : 0;
			if (plays || disposable) stirring.push_back(entity);
			const FoundPlayback found = disposable ? FindPlayback(store, entity) : FoundPlayback{};
			if (disposable && found.Row.Waiting && AnchorAge(store, found) > DISPOSABLE_WAIT_SECONDS)
				store.DestroyInstance(entity);
		}
		// Nothing is kept of a store without sounds, as its walk is free.
		if (trusted && !resting && all != 0 && current() == before) {
			// One seen once and gone is a few bytes.
			if (settled.size() > 256) settled.clear();
			settled[store.Identity()] = {before, std::move(stirring), all};
		}
		if (!sounds.empty()) ENGINE_DELTA_ROWS("scene.sounds.advance", sounds.size(), playing);
		core::FrameGraph::Count("sounds", core::ProfileCategory::Audio, static_cast<double>(all));
		core::FrameGraph::Count("sounds playing", core::ProfileCategory::Audio, static_cast<double>(playing));
		return playing;
	}

	void RegisterSoundClockSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("advance-sounds", ecs::Phase::Simulation)) return;
		scheduler.Add(
			"advance-sounds",
			ecs::Phase::Simulation,
			[](Store &store) { (void)AdvanceSounds(store); },
			ecs::SystemOrder{{}, {}, {}, {"script-heartbeat"}}
		);
		scheduler.SetCategory("advance-sounds", core::ProfileCategory::Audio);
	}

	std::vector<SoundEvent> TakeSoundEvents(const Store &store, uint64_t &cursor) {
		std::vector<SoundEvent> out;
		const SoundEvents *events = store.Resource<SoundEvents>();
		if (events == nullptr || events->NextSequence == cursor) return out;
		for (const SoundEvent &event : events->Log) {
			if (event.Sequence >= cursor) out.push_back(event);
		}
		cursor = events->NextSequence;
		return out;
	}

	uint64_t FirstSoundEvent(const Store &store) {
		const SoundEvents *events = store.Resource<SoundEvents>();
		return events == nullptr ? 1 : events->NextSequence;
	}

	void RegisterSoundComponents() {
		ecs::Components::Register<SoundPlayback>("scene.SoundPlayback");
		ecs::Components::Register<SoundGroup>("scene.SoundGroup");
		RegisterLocalRow<SoundProgress>("scene.SoundProgress");
		RegisterLocalRow<SoundSpot>("scene.SoundSpot");
		RegisterLocalRow<LocalSound>("scene.LocalSound");
		RegisterLocalRow<LocalSoundGroup>("scene.LocalSoundGroup");
		RegisterLocalRow<SoundLengths>("scene.SoundLengths");
		RegisterLocalRow<SoundEvents>("scene.SoundEvents");
	}

	void RegisterSoundProperties(ecs::ClassId sound, ecs::ClassId group) {
		using ecs::Classes;

		// `SoundId` names a published asset as `MeshId` does, extension included.
		PropertyDescriptor clip = SoundField<&Sound::SoundId>("SoundId");
		clip.Set = SetClip;
		Classes::Computed(sound, clip);
		// Ten is Roblox's ceiling. The graph carries a level over full scale and
		// the device clamps once, so a quiet clip can be brought up.
		Classes::Computed(sound, RangedField<&Sound::Volume, 0, 10>("Volume"));
		Classes::Computed(sound, RangedField<&Sound::Pan, -1, 1>("Pan"));
		PropertyDescriptor member = SoundField<&Sound::Group>("SoundGroup");
		member.ReferenceClass = core::Name("SoundGroup");
		member.Nullable = true;
		// The raw handle, which follows a group through a clone.
		member.GetStoredReference = [](const Store &store, Entity entity, void *out) {
			const Sound *row = store.Get<Sound>(entity);
			if (row == nullptr) return false;
			*static_cast<Entity *>(out) = row->Group;
			return true;
		};
		member.PrepareStoredReference = [](Store &store, Entity entity, Entity) -> Entity * {
			Sound *row = store.GetMutable<Sound>(entity);
			return row == nullptr ? nullptr : &row->Group;
		};
		member.Set = [](Store &store, Entity entity, const void *value) {
			const Entity wanted = *static_cast<const Entity *>(value);
			if (wanted != ecs::NULL_ENTITY && store.Alive(wanted) && !store.Has<SoundGroup>(wanted))
				return false;
			return WriteSoundField<&Sound::Group>(store, entity, wanted);
		};
		Classes::Computed(sound, member);
		PropertyDescriptor looped = SoundField<&Sound::Looped>("Looped");
		looped.Set = SetLooped;
		Classes::Computed(sound, looped);
		Classes::Computed(sound, PlaybackControl<float, SpeedOf, SetSoundSpeed>("PlaybackSpeed"));
		Classes::Computed(sound, SoundField<&Sound::RollOffMinDistance>("RollOffMinDistance"));
		Classes::Computed(sound, SoundField<&Sound::RollOffMaxDistance>("RollOffMaxDistance"));
		// Last of the saved ones, so a loaded sound starts with its clip and speed set.
		Classes::Computed(sound, PlaybackControl<bool, SoundPlaying, SetPlaying>("Playing"));
		PropertyDescriptor position = PlaybackControl<double, SoundPosition, SeekSound>("TimePosition");
		// Where a track was when the world was saved is not part of the world.
		position.DocumentWritable = false;
		position.CountsRepeats = true;
		position.Kind = ecs::PropertyKind::Computed;
		Classes::Computed(sound, position);
		// These two change when the clip arrives, which `SoundProgress` records.
		for (PropertyDescriptor clipField :
			 {PlaybackField<double, SoundLength>("TimeLength"),
			  PlaybackField<bool, ClipLoaded>("IsLoaded")}) {
			clipField.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SoundProgress>()});
			Classes::Computed(sound, clipField);
		}
		Classes::Computed(sound, PlaybackField<bool, SoundPlaying>("IsPlaying"));
		Classes::Computed(sound, PlaybackField<bool, NotPlaying>("IsPaused"));
		Classes::Document(sound, SOUND_PROPERTY_DOCS);

		Classes::Computed(group, RangedField<&SoundGroup::Volume, 0, 10>("Volume"));
		Classes::Document(group, SOUND_GROUP_PROPERTY_DOCS);
		TagDeclaredProperties(group, core::Name("Audio"));
	}
}
