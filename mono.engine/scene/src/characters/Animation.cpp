#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>

namespace engine::scene {
	namespace {
		// Wraps reported per track per tick. A step crossing more is a degenerate
		// clip or speed; its head still lands where it should.
		constexpr int64_t MAXIMUM_REPORTED_TRACK_WRAPS = 64;

		uint32_t NextMaskRevision(uint32_t revision) {
			return revision == std::numeric_limits<uint32_t>::max() ? 1u : revision + 1u;
		}

		// Appends one report, counting it as dropped past the per-tick bound.
		void ReportTrackEvent(
			AnimationEvents &events,
			ecs::Entity track,
			AnimationEventKind kind,
			core::Name marker,
			uint32_t loop
		) {
			if (events.Log.size() >= AnimationEvents::MAXIMUM_PER_TICK) {
				events.Dropped++;
				return;
			}
			events.Log.push_back(AnimationEvent{events.NextSequence++, track, kind, marker, loop});
		}

		// A head stored outside its clip, by a seek or an old save, placed back
		// inside it without reporting anything.
		float NormalisedTrackTime(const AnimationTrack &track, float length) {
			if (!std::isfinite(track.TimePosition)) {
				return 0.0f;
			}
			if (!track.Looped) {
				return std::clamp(track.TimePosition, 0.0f, length);
			}
			const float wrapped = track.TimePosition - std::floor(track.TimePosition / length) * length;
			return wrapped >= length ? 0.0f : wrapped;
		}

		// Moves a track with a known timeline from its stored head to the
		// unwrapped clip time `to`, reporting each marker occurrence crossed in
		// the direction of travel, each wrap, and an unlooped track's end.
		// `from` is already inside the clip. Occurrences in (from, to] going
		// forward and [to, from) going back, so consecutive steps never report
		// one twice. A head leaving the clip's start on its first loop also
		// reports a marker at time zero, which no earlier step can have reached.
		void TravelTrack(
			AnimationTrack &next,
			ecs::Entity entity,
			const ClipTimeline &timeline,
			float from,
			float to,
			AnimationEvents &events
		) {
			const float length = timeline.Duration;
			const bool forward = to >= from;
			const bool leavesStart = forward && to > from && from == 0.0f && next.LoopCount == 0;
			const auto ahead = [&](float at, float end) {
				return (at > from || (leavesStart && at == 0.0f)) && at <= end;
			};
			if (!next.Looped) {
				const float end = std::clamp(to, 0.0f, length);
				for (const ClipMarker &marker : timeline.Markers) {
					const bool crossed =
						forward ? ahead(marker.Time, end) : marker.Time >= end && marker.Time < from;
					if (crossed) {
						ReportTrackEvent(
							events, entity, AnimationEventKind::MarkerReached, marker.Name, next.LoopCount
						);
					}
				}
				next.TimePosition = end;
				const bool finished =
					next.Playing && next.Speed != 0.0f && (forward ? to >= length : to <= 0.0f) && to != from;
				if (finished) {
					next.Playing = false;
					next.Stopping = false;
					ReportTrackEvent(events, entity, AnimationEventKind::Stopped, {}, next.LoopCount);
				}
				return;
			}

			// A step too long to count cycles in is placed without reports.
			constexpr float MAXIMUM_COUNTED_CYCLES = 1.0e9f;
			if (!std::isfinite(to) || std::abs(to / length) > MAXIMUM_COUNTED_CYCLES) {
				next.TimePosition = from;
				return;
			}

			// Whole cycles from the clip's start, so the stored head is in cycle 0.
			const int64_t first = static_cast<int64_t>(std::floor(std::min(from, to) / length));
			const int64_t last = static_cast<int64_t>(std::floor(std::max(from, to) / length));
			const int64_t wraps = forward ? last - static_cast<int64_t>(std::floor(from / length))
										  : static_cast<int64_t>(std::floor(from / length)) - first;
			const int64_t span = std::min(last - first, MAXIMUM_REPORTED_TRACK_WRAPS);
			const auto loopOf = [&](int64_t cycle) {
				const int64_t passed = forward ? cycle : -cycle;
				return next.LoopCount + static_cast<uint32_t>(std::max<int64_t>(passed, 0));
			};
			for (int64_t step = 0; step <= span; step++) {
				const int64_t cycle = forward ? first + step : last - step;
				// A wrap is entering this cycle from the previous one.
				if (step > 0) {
					ReportTrackEvent(events, entity, AnimationEventKind::DidLoop, {}, loopOf(cycle));
				}
				const float base = static_cast<float>(cycle) * length;
				const auto visit = [&](const ClipMarker &marker) {
					const float at = base + marker.Time;
					const bool crossed = forward ? ahead(at, to) : at >= to && at < from;
					if (crossed) {
						ReportTrackEvent(
							events, entity, AnimationEventKind::MarkerReached, marker.Name, loopOf(cycle)
						);
					}
				};
				if (forward) {
					for (const ClipMarker &marker : timeline.Markers)
						visit(marker);
				} else {
					for (auto marker = timeline.Markers.rbegin(); marker != timeline.Markers.rend(); ++marker)
						visit(*marker);
				}
			}
			next.LoopCount +=
				static_cast<uint32_t>(std::clamp<int64_t>(wraps, 0, std::numeric_limits<int32_t>::max()));
			const float wrapped = to - std::floor(to / length) * length;
			next.TimePosition = wrapped >= length || !std::isfinite(wrapped) ? 0.0f : wrapped;
		}

		// Points a track's fade at `target` over `fadeTime` seconds. A new
		// target, or `restart`, starts a fade from the current weight; the
		// target already being faded to keeps its progress, so a caller that
		// sends the same target every tick still arrives on time.
		void RetargetFade(AnimationTrack &track, float target, float fadeTime, bool restart) {
			if (!restart && target == track.WeightTarget) {
				return;
			}
			track.WeightTarget = target;
			track.FadeTime = fadeTime;
			track.FadeRemaining = fadeTime;
			if (track.Inertial && fadeTime > 0.0f) {
				RequestTransition(track, fadeTime);
				track.Weight = target;
				track.FadeTime = 0.0f;
				track.FadeRemaining = 0.0f;
			}
		}

		// The fade half of a step, and the stop it may finish. Weight covers
		// the rest of the way to its target over the fade's remaining time,
		// so a whole fade takes `FadeTime` whatever weight it started from.
		void FadeTrack(AnimationTrack &next, ecs::Entity entity, float delta, AnimationEvents *events) {
			const float target = std::clamp(next.WeightTarget, 0.0f, 1.0f);
			if (next.FadeTime <= 0.0f || !std::isfinite(next.FadeTime)) {
				next.Weight = target;
				next.FadeRemaining = 0.0f;
			} else if (next.Weight == target) {
				next.FadeRemaining = 0.0f;
			} else {
				// A target written straight to the row has no fade started for
				// it, and fades from here over the whole fade time.
				if (!(next.FadeRemaining > 0.0f) || !std::isfinite(next.FadeRemaining)) {
					next.FadeRemaining = next.FadeTime;
				}
				next.FadeRemaining = std::min(next.FadeRemaining, next.FadeTime);
				// Within a ten-thousandth of the fade, so float error in the
				// running remainder never leaves a sliver for one more tick.
				if (next.FadeRemaining - delta <= next.FadeTime * 1e-4f) {
					next.Weight = target;
					next.FadeRemaining = 0.0f;
				} else {
					next.Weight += (target - next.Weight) * (delta / next.FadeRemaining);
					next.FadeRemaining -= delta;
				}
			}
			next.Weight = std::clamp(next.Weight, 0.0f, 1.0f);
			if (next.Stopping && next.Weight <= 0.0f) {
				const bool wasPlaying = next.Playing;
				next.Playing = false;
				next.Stopping = false;
				if (wasPlaying && events != nullptr) {
					ReportTrackEvent(*events, entity, AnimationEventKind::Stopped, {}, next.LoopCount);
				}
			}
		}

		// One grouped track waiting for its leader.
		struct SyncGroupMember {
			ecs::Entity Entity;
			AnimationTrack Track;
			const ClipTimeline *Timeline = nullptr;
		};

		// Whether `left` leads its group over `right`: the heavier, ties to the
		// lower entity id.
		bool LeadsGroup(const SyncGroupMember &left, const SyncGroupMember &right) {
			if (left.Track.Weight != right.Track.Weight) return left.Track.Weight > right.Track.Weight;
			return left.Entity.Id < right.Entity.Id;
		}

		// A group member's step in its own clip: the leader travels at its own
		// speed, and a follower moves from the leader's phase before the step
		// to its phase after it.
		AnimationTrackStep
		GroupStep(const SyncGroupMember &leader, const SyncGroupMember &member, float delta) {
			const float leaderLength = leader.Timeline->Duration;
			const float leaderFrom = NormalisedTrackTime(leader.Track, leaderLength);
			const float leaderTo =
				leaderFrom + (std::isfinite(leader.Track.Speed) ? delta * leader.Track.Speed : 0.0f);
			if (member.Entity == leader.Entity) {
				return {leaderFrom, leaderTo};
			}
			const auto inCycles = [&](float time) {
				return leader.Track.Looped ? time / leaderLength
										   : std::clamp(time, 0.0f, leaderLength) / leaderLength;
			};
			const float length = member.Timeline->Duration;
			return {inCycles(leaderFrom) * length, inCycles(leaderTo) * length};
		}

		// The sync group a playing track with a known timeline keeps time
		// with, keyed by its animator, or nothing.
		std::optional<std::pair<ecs::Entity, core::Name>>
		SyncGroupOf(const ecs::Store &store, ecs::Entity entity, const AnimationTrack &track) {
			const AnimationTrackLayer *layer = store.Get<AnimationTrackLayer>(entity);
			if (!track.Playing || layer == nullptr || !layer->SyncGroup.IsValid()) {
				return std::nullopt;
			}
			const ecs::Entity animator = AnimatorOfTrack(store, entity);
			if (animator == ecs::NULL_ENTITY) {
				return std::nullopt;
			}
			return std::make_pair(animator, layer->SyncGroup);
		}
	}

	bool LocalAnimationTrack(const ecs::Store &store, ecs::Entity track) {
		return ecs::Store::IsPredicted(track) && store.Has<ecs::ClientLocal>(track);
	}

	ecs::Entity AnimatorOfTrack(const ecs::Store &store, ecs::Entity track) {
		for (ecs::Entity walk = store.ParentOf(track); walk != ecs::NULL_ENTITY;
			 walk = store.ParentOf(walk)) {
			if (store.Get<Animator>(walk) != nullptr) {
				return walk;
			}
		}
		return ecs::NULL_ENTITY;
	}

	const ClipTimeline *ClipTimelineOf(const ecs::Store &store, ecs::Entity clip) {
		const AnimationClip *reference = store.Get<AnimationClip>(clip);
		const RootMotionClips *clips = store.Resource<RootMotionClips>();
		if (reference == nullptr || clips == nullptr) {
			return nullptr;
		}
		if (reference->Buffer != ecs::NULL_ENTITY) {
			const AnimationBuffer *buffer = store.Get<AnimationBuffer>(reference->Buffer);
			const auto found = clips->Buffers.find(reference->Buffer);
			if (buffer == nullptr || found == clips->Buffers.end() || !found->second.Loaded ||
				found->second.Revision != buffer->Revision || !found->second.Timeline.has_value()) {
				return nullptr;
			}
			return &*found->second.Timeline;
		}
		if (!reference->Asset.IsValid()) {
			return nullptr;
		}
		const auto found = clips->Timelines.find(reference->Asset.Id());
		return found == clips->Timelines.end() ? nullptr : &found->second;
	}

	std::optional<AnimationJointMask> CompileAnimationMask(
		const ecs::Store &store,
		ecs::Entity rig,
		std::span<const core::Name> bones,
		bool descendants,
		core::Name *missing
	) {
		AnimationJointMask mask;
		// Parent slot per joint, for the descendant pass.
		std::array<uint16_t, MAX_JOINTS> parents;
		parents.fill(NO_JOINT);
		std::vector<bool> found(bones.size(), false);
		store.EachDescendant(rig, [&](ecs::Entity entity) {
			const Bone *bone = store.Get<Bone>(entity);
			if (bone == nullptr || bone->Joint >= MAX_JOINTS) {
				return;
			}
			parents[bone->Joint] = bone->ParentJoint;
			const core::Name name = store.InstanceNameOf(entity);
			for (size_t index = 0; index < bones.size(); index++) {
				if (bones[index] == name) {
					mask.set(bone->Joint);
					found[index] = true;
				}
			}
		});
		for (size_t index = 0; index < bones.size(); index++) {
			if (!found[index]) {
				if (missing != nullptr) *missing = bones[index];
				return std::nullopt;
			}
		}
		if (descendants) {
			// A parent slot is always lower than its child's, so one ascending
			// pass reaches every depth.
			for (size_t joint = 0; joint < MAX_JOINTS; joint++) {
				const uint16_t parent = parents[joint];
				if (parent < MAX_JOINTS && mask.test(parent)) {
					mask.set(joint);
				}
			}
		}
		return mask;
	}

	bool SetAnimationTrackMask(
		ecs::Store &store, ecs::Entity track, std::span<const core::Name> bones, bool descendants
	) {
		if (store.Get<AnimationTrack>(track) == nullptr ||
			bones.size() > AnimationTrackLayer::MAXIMUM_MASK_BONES) {
			return false;
		}
		AnimationTrackLayer layer;
		if (const AnimationTrackLayer *held = store.Get<AnimationTrackLayer>(track)) {
			layer = *held;
		}
		layer.Mask.assign(bones.begin(), bones.end());
		layer.MaskDescendants = descendants && !bones.empty();
		layer.MaskRevision = NextMaskRevision(layer.MaskRevision);
		store.Set(track, std::move(layer));
		return true;
	}

	bool SetAnimationTrackSyncGroup(ecs::Store &store, ecs::Entity track, core::Name group) {
		if (store.Get<AnimationTrack>(track) == nullptr) {
			return false;
		}
		const AnimationTrackLayer *held = store.Get<AnimationTrackLayer>(track);
		if (held == nullptr && !group.IsValid()) {
			return true;
		}
		AnimationTrackLayer layer = held != nullptr ? *held : AnimationTrackLayer{};
		layer.SyncGroup = group;
		store.Set(track, std::move(layer));
		return true;
	}

	void RequestTransition(AnimationTrack &track, float seconds) {
		if (!(seconds > 0.0f)) return;
		track.TransitionSerial++;
		track.TransitionHundredths =
			static_cast<uint8_t>(std::clamp(std::lround(std::min(seconds, 2.55f) * 100.0f), 1l, 255l));
	}

	bool PlayAnimationTrack(ecs::Store &store, ecs::Entity track, float fadeTime, float weight, float speed) {
		const AnimationTrack *held = store.Get<AnimationTrack>(track);
		if (held == nullptr) {
			return false;
		}
		AnimationTrack next = *held;
		if (!next.Playing || next.Stopping) {
			next.TimePosition = 0.0f;
			next.LoopCount = 0;
		}
		// A track that is not playing draws nothing, so it fades in from zero
		// even when it ended at full weight. A stopping one fades from where
		// it is.
		if (!next.Playing) {
			next.Weight = 0.0f;
		}
		RetargetFade(
			next,
			std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 1.0f,
			std::isfinite(fadeTime) ? std::max(fadeTime, 0.0f) : 0.0f,
			!next.Playing
		);
		next.Playing = true;
		next.Stopping = false;
		next.Speed = std::isfinite(speed) ? speed : 1.0f;
		store.Set(track, next);
		return true;
	}

	bool StopAnimationTrack(ecs::Store &store, ecs::Entity track, float fadeTime) {
		const AnimationTrack *held = store.Get<AnimationTrack>(track);
		if (held == nullptr) {
			return false;
		}
		if (!held->Playing) {
			return true;
		}
		AnimationTrack next = *held;
		next.Stopping = true;
		RetargetFade(next, 0.0f, std::isfinite(fadeTime) ? std::max(fadeTime, 0.0f) : 0.0f, false);
		store.Set(track, next);
		return true;
	}

	bool AdjustAnimationTrackWeight(ecs::Store &store, ecs::Entity track, float weight, float fadeTime) {
		const AnimationTrack *held = store.Get<AnimationTrack>(track);
		if (held == nullptr) {
			return false;
		}
		AnimationTrack next = *held;
		RetargetFade(
			next,
			std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : next.WeightTarget,
			std::isfinite(fadeTime) ? std::max(fadeTime, 0.0f) : 0.0f,
			false
		);
		store.Set(track, next);
		return true;
	}

	std::vector<AnimationEvent> TakeAnimationEvents(const ecs::Store &store, uint64_t &cursor) {
		std::vector<AnimationEvent> out;
		const AnimationEvents *events = store.Resource<AnimationEvents>();
		if (events == nullptr) {
			return out;
		}
		for (const AnimationEvent &event : events->Log) {
			if (event.Sequence >= cursor) out.push_back(event);
		}
		cursor = events->NextSequence;
		return out;
	}

	bool SetAnimationBuffer(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes) {
		const AnimationBuffer *held = store.Get<AnimationBuffer>(instance);
		if (held == nullptr || bytes.size() > AnimationBuffer::MAXIMUM_BYTES) {
			return false;
		}
		if (std::ranges::equal(held->Data, bytes)) return true;

		// Not `GetMutable`: replication would encode every clip again on every publish.
		AnimationBuffer *buffer = store.GetMutableImmediate<AnimationBuffer>(instance);
		buffer->Data.assign(bytes.begin(), bytes.end());
		buffer->Revision =
			buffer->Revision == std::numeric_limits<uint32_t>::max() ? 1u : buffer->Revision + 1u;
		return true;
	}

	ecs::Entity RigFor(const ecs::Store &store, ecs::Entity animator) {
		const Animator *driver = store.Get<Animator>(animator);
		if (driver == nullptr) {
			return ecs::NULL_ENTITY;
		}

		// A named rig wins even when it is nowhere near the animator, because
		// naming one is the explicit case and the walk below is the convenience.
		if (driver->Rig != ecs::NULL_ENTITY && store.Get<Skeleton>(driver->Rig) != nullptr) {
			return driver->Rig;
		}

		for (ecs::Entity walk = store.ParentOf(animator); walk != ecs::NULL_ENTITY;
			 walk = store.ParentOf(walk)) {
			if (store.Get<Skeleton>(walk) != nullptr) {
				return walk;
			}
			// An animator under a humanoid poses the body it steers.
			if (const auto *humanoid = store.Get<Humanoid>(walk);
				humanoid != nullptr && store.Get<Skeleton>(humanoid->RootPart) != nullptr) {
				return humanoid->RootPart;
			}
		}
		return ecs::NULL_ENTITY;
	}

	ecs::Entity AnimatorFor(const ecs::Store &store, ecs::Entity rig) {
		if (store.Get<Skeleton>(rig) == nullptr) {
			return ecs::NULL_ENTITY;
		}

		// **Two subtrees and never the whole world.** An animator either sits
		// under the rig it poses or beside it - Roblox's arrangement is an
		// `Animator` under a `Humanoid` under the character `Model`, with the
		// skinned mesh a sibling of that humanoid - so the rig's own subtree and
		// its parent's cover every rig anybody authors. A scan of every
		// `Animator` in the world would answer for the third case too and would
		// cost a walk of the world per call to do it; that case is what
		// `Animator::Rig` is for, and it is reached from the animator's side.
		const auto search = [&store, rig](ecs::Entity root) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachDescendant(root, [&](ecs::Entity descendant) {
				if (found == ecs::NULL_ENTITY && store.Get<Animator>(descendant) != nullptr &&
					RigFor(store, descendant) == rig) {
					found = descendant;
				}
			});
			return found;
		};

		if (const ecs::Entity under = search(rig); under != ecs::NULL_ENTITY) {
			return under;
		}

		const ecs::Entity parent = store.ParentOf(rig);
		return parent == ecs::NULL_ENTITY ? ecs::NULL_ENTITY : search(parent);
	}

	bool ClipFitsRig(const AnimationClip &clip, const Skeleton &skeleton) {
		// A clip that names no rig plays anywhere, which is the permissive case
		// and the one an author gets before anybody has said otherwise. Stated
		// once here rather than at each caller, because two statements of it
		// would disagree about exactly this branch.
		if (!clip.Rig.IsValid()) {
			return true;
		}
		return clip.Rig == skeleton.Rig;
	}

	size_t AdvanceAnimationTracks(ecs::Store &store) {
		float delta = store.Time().Delta;
		if (!std::isfinite(delta) || delta < 0.0f) delta = 0.0f;
		if (store.Resource<AnimationEvents>() == nullptr) {
			store.SetResource(AnimationEvents{});
		}
		AnimationEvents &events = *store.ResourceMutable<AnimationEvents>();
		events.Log.clear();

		size_t changed = 0;
		const auto commit = [&](ecs::Entity entity, const AnimationTrack &held, const AnimationTrack &next) {
			const bool moved = next.TimePosition != held.TimePosition || next.Weight != held.Weight ||
							   next.FadeRemaining != held.FadeRemaining || next.Playing != held.Playing ||
							   next.Stopping != held.Stopping || next.LoopCount != held.LoopCount;
			if (moved) {
				store.Set(entity, next);
				changed++;
			}
		};

		// Grouped tracks by (animator, group) in first-seen order, so leaders
		// and reports come out in the same order on every machine. Nothing is
		// allocated while no playing track has a group.
		std::map<std::pair<uint64_t, uint32_t>, size_t> groupIndex;
		std::vector<std::vector<SyncGroupMember>> groups;

		// A replica keeps the authority's received heads and moves only its own.
		const bool localOnly = store.AdoptOnly();
		// A track under a rig in storage holds still: Roblox plays tracks only
		// on rigs it shows (Workspace and ViewportFrames). So does one that rests.
		store.Query<const AnimationTrack>().Without<Unpresented, Suspended>().Each(
			[&](ecs::Entity entity, const AnimationTrack &track) {
				if (localOnly && !LocalAnimationTrack(store, entity)) return;
				const ClipTimeline *timeline =
					track.Clip != ecs::NULL_ENTITY ? ClipTimelineOf(store, track.Clip) : nullptr;
				AnimationTrack next = track;
				if (timeline == nullptr || !(timeline->Duration > 0.0f)) {
					// Content unknown here: advance unwrapped and let the sampler wrap.
					if (track.Playing && std::isfinite(track.Speed) && std::isfinite(track.TimePosition)) {
						const float advanced = track.TimePosition + delta * track.Speed;
						if (std::isfinite(advanced)) next.TimePosition = advanced;
					}
					FadeTrack(next, entity, delta, &events);
					commit(entity, track, next);
					return;
				}
				if (const auto group = SyncGroupOf(store, entity, track)) {
					const auto key = std::make_pair(group->first.Id, group->second.Id());
					const auto [slot, added] = groupIndex.try_emplace(key, groups.size());
					if (added) groups.emplace_back();
					groups[slot->second].push_back(SyncGroupMember{entity, track, timeline});
					return;
				}
				const float from = NormalisedTrackTime(track, timeline->Duration);
				next.TimePosition = from;
				if (track.Playing && std::isfinite(track.Speed)) {
					TravelTrack(next, entity, *timeline, from, from + delta * track.Speed, events);
				}
				FadeTrack(next, entity, delta, &events);
				commit(entity, track, next);
			}
		);

		for (const std::vector<SyncGroupMember> &members : groups) {
			const SyncGroupMember &leader = *std::ranges::min_element(members, LeadsGroup);
			for (const SyncGroupMember &member : members) {
				AnimationTrack next = member.Track;
				// A follower is placed at the leader's phase without reports (a
				// phase correction, a track joining the group, a new leader),
				// then travels the leader's step, so the group reports exactly
				// the occurrences its phase crossed, each at the matched time.
				const AnimationTrackStep step = GroupStep(leader, member, delta);
				next.TimePosition = step.From;
				TravelTrack(next, member.Entity, *member.Timeline, step.From, step.To, events);
				FadeTrack(next, member.Entity, delta, &events);
				commit(member.Entity, member.Track, next);
			}
		}
		core::FrameGraph::Count(
			"tracks advanced", core::ProfileCategory::Animation, static_cast<double>(changed)
		);
		return changed;
	}

	AnimationTrackStep PlannedAnimationTrackStep(const ecs::Store &store, ecs::Entity track, float delta) {
		if (!std::isfinite(delta) || delta < 0.0f) delta = 0.0f;
		const AnimationTrack *held = store.Get<AnimationTrack>(track);
		if (held == nullptr) {
			return {};
		}
		const float speed = held->Playing && std::isfinite(held->Speed) ? held->Speed : 0.0f;
		const ClipTimeline *timeline =
			held->Clip != ecs::NULL_ENTITY ? ClipTimelineOf(store, held->Clip) : nullptr;
		if (timeline == nullptr || !(timeline->Duration > 0.0f)) {
			const float from = std::isfinite(held->TimePosition) ? held->TimePosition : 0.0f;
			return {from, from + delta * speed};
		}
		const SyncGroupMember self{track, *held, timeline};
		const auto group = SyncGroupOf(store, track, *held);
		if (!group) {
			const float from = NormalisedTrackTime(*held, timeline->Duration);
			return {from, from + delta * speed};
		}
		// The group's leader among the animator's tracks, as the clock picks it.
		SyncGroupMember leader = self;
		store.EachDescendant(group->first, [&](ecs::Entity entity) {
			const AnimationTrack *other = store.Get<AnimationTrack>(entity);
			if (other == nullptr || entity == track) return;
			const auto otherGroup = SyncGroupOf(store, entity, *other);
			if (!otherGroup || *otherGroup != *group || other->Clip == ecs::NULL_ENTITY) return;
			const ClipTimeline *otherTimeline = ClipTimelineOf(store, other->Clip);
			if (otherTimeline == nullptr || !(otherTimeline->Duration > 0.0f)) return;
			const SyncGroupMember candidate{entity, *other, otherTimeline};
			if (LeadsGroup(candidate, leader)) leader = candidate;
		});
		return GroupStep(leader, self, delta);
	}

	AnimationTrack AdvancedAnimationTrack(const AnimationTrack &track, float delta) {
		if (!std::isfinite(delta) || delta < 0.0f) delta = 0.0f;
		AnimationTrack next = track;
		if (track.Playing && std::isfinite(track.Speed) && std::isfinite(track.TimePosition)) {
			const float advanced = track.TimePosition + delta * track.Speed;
			if (std::isfinite(advanced)) {
				next.TimePosition = advanced;
			}
		}
		FadeTrack(next, ecs::NULL_ENTITY, delta, nullptr);
		return next;
	}

	void RegisterAnimationClockSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("advance-animation-tracks", ecs::Phase::Simulation)) return;
		scheduler.Add(
			"advance-animation-tracks",
			ecs::Phase::Simulation,
			[](ecs::Store &store) { (void)AdvanceAnimationTracks(store); },
			ecs::SystemOrder{{}, {}, {}, {"script-heartbeat"}}
		);
		scheduler.SetCategory("advance-animation-tracks", core::ProfileCategory::Animation);
	}

	ecs::ClassId AnimatorClass() {
		// Through the one tree registration, for `AttachmentClass`'s reason.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Animator"));
	}
}
