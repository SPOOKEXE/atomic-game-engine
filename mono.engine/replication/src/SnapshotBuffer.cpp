#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>

namespace engine::replication {

	namespace {
		// How long the measured rate averages over. Long enough that a pause
		// moves it by a few percent rather than halving it, short enough that
		// it still describes this connection.
		constexpr double RATE_WINDOW_SECONDS = 8.0;

		// How much has to have happened before a ratio means anything. A
		// quarter of a second is seven ticks at 30 Hz and fifteen at 60, which
		// is enough to tell those two apart by a mile.
		constexpr double RATE_MINIMUM_SECONDS = 0.25;
		constexpr double RATE_MINIMUM_TICKS = 4.0;
	}

	SnapshotBuffer::SnapshotBuffer(const InterpolationSettings &settings) : Settings_(settings) {
		// A history of nothing would leave `Sample` with no pose to hold and a
		// world that never drew, and a history of one can never bracket. Two is
		// the floor at which this class does its job at all.
		Settings_.HistoryTicks = std::max<size_t>(Settings_.HistoryTicks, 2);
	}

	const SnapshotBuffer::Pose &SnapshotBuffer::Oldest(const Track &track, size_t index) {
		const size_t capacity = track.Ring.size();
		return track.Ring[(track.Head + capacity - track.Count + index) % capacity];
	}

	uint64_t SnapshotBuffer::LastOf(const Track &track) const {
		const uint64_t last = Oldest(track, track.Count - 1).Last;
		return StandFrom_ != 0 && last >= StandFrom_ ? Newest_ : last;
	}

	std::optional<core::CFrame> SnapshotBuffer::Latest(ecs::Entity entity) const {
		const auto found = Tracks.find(entity);
		if (found == Tracks.end() || found->second.Count == 0) return std::nullopt;
		return Oldest(found->second, found->second.Count - 1).Frame;
	}

	bool SnapshotBuffer::Holds(uint64_t tick, uint64_t publication) const {
		return Started &&
			   (tick < Newest_ || (tick == Newest_ && (publication == 0 || publication <= Publication_)));
	}

	void SnapshotBuffer::List(ecs::Entity entity, Track &track) {
		if (MovingLost || track.Listed) return;
		track.Listed = true;
		Moving.push_back(entity);
	}

	bool SnapshotBuffer::TakeMoved(std::vector<ecs::Entity> &moved) {
		moved.clear();
		const auto gliding = [this](const Track &track) {
			return track.Count > 0 && RenderTicks < static_cast<double>(Oldest(track, track.Count - 1).Tick);
		};
		if (MovingLost) {
			MovingLost = false;
			Moving.clear();
			for (auto &[entity, track] : Tracks) {
				track.Listed = gliding(track);
				if (track.Listed) Moving.push_back(entity);
			}
			return false;
		}
		moved = Moving;
		std::erase_if(Moving, [&](ecs::Entity entity) {
			const auto found = Tracks.find(entity);
			if (found == Tracks.end()) return true;
			found->second.Listed = gliding(found->second);
			return !found->second.Listed;
		});
		return true;
	}

	void SnapshotBuffer::Prune() {
		// Anything older than the history kept can no longer bracket a render
		// position the clock is allowed to reach, so it is a track for an entity
		// that was destroyed, forgotten, or left this client's interest. Without
		// this the map grows for the life of the connection.
		const uint64_t horizon = Settings_.HistoryTicks;
		if (Newest_ <= horizon || Newest_ - PrunedAt < horizon / 2) {
			return;
		}
		PrunedAt = Newest_;

		const uint64_t cutoff = Newest_ - horizon;
		for (auto entry = Tracks.begin(); entry != Tracks.end();) {
			const Track &track = entry->second;
			if (track.Count > 0 && LastOf(track) < cutoff) {
				List(entry->first, entry->second);
				entry = Tracks.erase(entry);
			} else {
				++entry;
			}
		}
	}

	void SnapshotBuffer::RecordTick(uint64_t tick, uint64_t publication) {
		if (tick == 0) return;
		if (tick >= Newest_) Publication_ = std::max(Publication_, publication);
		if (!Started || tick > Newest_) {
			if (!Started) {
				// The clock starts a full delay behind, rather than at the tick
				// and easing back: easing from zero means the first second of a
				// connection is the world running slow, which is the first second
				// anybody looks at.
				RenderTicks = static_cast<double>(tick) - Settings_.DelayTicks;
				Started = true;
			}

			// **The rate window closes on a tick boundary, and both halves of it
			// move here.** Seconds accumulate every frame and ticks only arrive
			// four times as rarely, so a ratio taken part way through a tick is
			// systematically low - enough to read a steady 60 Hz stream as 56 and
			// draw the world in slow motion for it.
			if (Newest_ != 0) {
				// Counted as the ticks that passed rather than as arrivals: a
				// lost tick still happened on the server, and a rate that counted
				// only what landed would read a lossy link as a slow one.
				ObservedTicks += static_cast<double>(tick - Newest_);
				ObservedSeconds += Elapsed - ElapsedAtTick;
			}
			ElapsedAtTick = Elapsed;

			if (ObservedSeconds > RATE_WINDOW_SECONDS) {
				// Halving both keeps the ratio and drops the oldest half of the
				// window's influence, which is a sliding average without a ring of
				// samples to keep.
				ObservedSeconds *= 0.5;
				ObservedTicks *= 0.5;
			}

			Before_ = Newest_;
			Newest_ = tick;
			Stats_.Ticks++;
			Prune();
		}
	}

	void SnapshotBuffer::Record(
		uint64_t tick, ecs::Entity entity, const core::CFrame &frame, const std::optional<Chart> &chart
	) {
		if (tick == 0) {
			// Zero is what `Replica::Applied` reads before the joining snapshot
			// has landed, so it names no state at all.
			return;
		}

		// **The two exclusions, and they are the same rule stated twice.** An
		// entity in the predicted range was minted by this client and the server
		// has never heard of it; the nominated one is the local player, which is
		// run ahead precisely so the input does not feel delayed. Delaying either
		// is the lag prediction exists to remove, put straight back.
		if (entity == Predicted_ || ecs::Store::IsPredicted(entity)) {
			return;
		}

		if (!Started || tick > Newest_) RecordTick(tick);

		Track &track = Tracks[entity];
		if (track.Count > 0) {
			Pose &newest = track.Ring[(track.Head + track.Ring.size() - 1) % track.Ring.size()];
			if (newest.Last > tick) return;
			// It stood through the ticks that did not name it.
			if (tick == Newest_ && StandFrom_ != 0 && newest.Last >= StandFrom_ && newest.Last < Before_)
				newest.Last = Before_;
			const bool same = !chart && !newest.CoordinateChart && newest.Frame.Position == frame.Position &&
							  newest.Frame.Rotation() == frame.Rotation();
			if (newest.Last == tick) {
				// Same-tick editor publications replace the endpoint without
				// consuming history or moving the interpolation clock.
				if (tick != Newest_ || Publication_ <= track.Publication) return;
				track.Publication = Publication_;
				if (same) return;
				if (newest.Tick == tick) {
					newest = Pose{tick, tick, frame, chart};
					List(entity, track);
					return;
				}
				// The pose it rested at still stands up to the tick before.
				newest.Last = track.Prior;
			} else if (tick - newest.Last > Settings_.HistoryTicks) {
				// Nothing recorded it for a whole history, so it left and came back.
				track.Head = 0;
				track.Count = 0;
			} else if (same) {
				track.Prior = newest.Last;
				newest.Last = tick;
				track.Publication = Publication_;
				return;
			}
		}

		if (track.Count == track.Ring.size() && track.Count < Settings_.HistoryTicks) {
			// A full ring's oldest pose is at its head.
			std::rotate(
				track.Ring.begin(), track.Ring.begin() + static_cast<ptrdiff_t>(track.Head), track.Ring.end()
			);
			track.Head = track.Count;
			track.Ring.resize(std::clamp<size_t>(track.Count * 2, 1, Settings_.HistoryTicks));
		}
		List(entity, track);
		track.Ring[track.Head] = Pose{tick, tick, frame, chart};
		track.Publication = Publication_;
		track.Head = (track.Head + 1) % track.Ring.size();
		track.Count = std::min(track.Count + 1, track.Ring.size());
	}

	void SnapshotBuffer::Advance(double frameSeconds) {
		// `Network` and not `Simulation`, although this is the interpolation
		// clock: what it costs is a function of how many ticks the buffer is
		// holding, which is a property of the link and of nothing else. A
		// stalling client wants both halves of that under one bar.
		ENGINE_PROFILE_CAT("replica.advance", core::ProfileCategory::Network);

		if (!Started) {
			return;
		}

		// A clock that went backwards is the caller's problem and not this
		// class's to amplify: a negative step would drag the render position back
		// through poses it has already drawn.
		frameSeconds = std::max(frameSeconds, 0.0);

		// Only the running total moves here. What the rate is measured over is
		// closed off in `Record`, on a tick boundary.
		Elapsed += frameSeconds;

		const double newest = static_cast<double>(Newest_);
		double behind = newest - RenderTicks;

		// **One-sided, because the other side cannot happen.** The clamp at the
		// bottom of this function keeps the render position at or before the
		// newest sample, so `behind` is never negative and a clock running *too
		// far ahead* is not a state this can reach. Past this much lag the
		// connection paused rather than jittered, and easing back would be
		// seconds of a world that is visibly late.
		if (behind > Settings_.DelayTicks + Settings_.ResyncTicks) {
			RenderTicks = newest - Settings_.DelayTicks;
			behind = Settings_.DelayTicks;
			Stats_.Resyncs++;
		}

		// **The deadband is one tick wide either side, and it is not slack.**
		// Ticks arrive one at a time, so `behind` is a sawtooth by construction:
		// it jumps by one the instant a tick lands and falls back by one over the
		// period before the next. A correction that fired inside that swing would
		// be chasing the staircase rather than the drift, and the world would
		// speed up and slow down once per tick - which is the judder this class
		// exists to remove, rebuilt out of the cure.
		double rate = 1.0;
		if (behind > Settings_.DelayTicks + 1.0) {
			// The link is delivering faster than the clock is consuming, so the
			// world is drawn later than it needs to be. Run a little fast.
			rate = 1.0 + Settings_.CorrectionFraction;
		} else if (behind < Settings_.DelayTicks - 1.0) {
			// The budget is being eaten. Run a little slow, which spends less of
			// it per frame and buys the late packet time to arrive.
			rate = 1.0 - Settings_.CorrectionFraction;
		}

		RenderTicks += frameSeconds * MeasuredTickRate() * rate;

		// **The clock still stops at the newest sample, and that is D00010
		// unchanged.** Past it there is nothing to interpolate toward, so a
		// render position beyond it would be asking `Sample` to invent a pose
		// out of two it does not have.
		//
		// **What is recorded instead is how much it could not spend**, which is
		// the one thing a caller needs to place a body that carries its own
		// derivative. A guess made from a velocity the authority sent is a
		// different object from a guess made from nothing: see
		// `DeadReckonSeconds` for who may act on it, and `replication/AGENTS.md`
		// for why those are not the same decision.
		if (RenderTicks > newest) {
			const double overshootTicks = RenderTicks - newest;
			RenderTicks = newest;
			Stats_.Stalls++;

			// Capped, not accumulated without bound: past the horizon the
			// integrated error exceeds the error in the pose it was integrated
			// from. A tick rate of zero divides to an infinity the cap absorbs.
			Reckoned = std::min(Reckoned + overshootTicks / MeasuredTickRate(), Settings_.ExtrapolateSeconds);
		} else if (Reckoned > 0.0) {
			// Given back over time rather than dropped. The offset is a
			// function of this number, so easing it to zero is the correction.
			Reckoned = std::max(Reckoned - frameSeconds * Settings_.UnwindFraction, 0.0);
		}

		if (Reckoned > 0.0) {
			Stats_.Extrapolated++;
		}
	}

	std::optional<core::CFrame> SnapshotBuffer::Sample(ecs::Entity entity) {
		if (entity == Predicted_ || ecs::Store::IsPredicted(entity)) {
			return std::nullopt;
		}

		const auto found = Tracks.find(entity);
		if (found == Tracks.end() || found->second.Count == 0) {
			return std::nullopt;
		}

		const Track &track = found->second;

		// Before the oldest pose held, or after the newest: there is one end to
		// hold onto and nothing to interpolate with. The first happens on the
		// frames right after an entity comes into view, the second is the stall
		// `Advance` counts.
		const Pose &oldest = Oldest(track, 0);
		if (RenderTicks <= static_cast<double>(oldest.Tick)) {
			Stats_.Held++;
			return oldest.Frame;
		}

		const Pose &newest = Oldest(track, track.Count - 1);
		if (RenderTicks >= static_cast<double>(LastOf(track))) {
			Stats_.Held++;
			return newest.Frame;
		}

		// Resting since before the render position, or up to it.
		if (RenderTicks >= static_cast<double>(newest.Tick)) {
			Stats_.Interpolated++;
			return newest.Frame;
		}

		// The two that bracket it. Walked from the newest end because the render
		// position is normally within a couple of ticks of it, and the history is
		// short enough that a binary search would cost more than it saved.
		for (size_t index = track.Count - 1; index > 0; index--) {
			const Pose &after = Oldest(track, index);
			const Pose &before = Oldest(track, index - 1);
			if (RenderTicks < static_cast<double>(before.Tick)) {
				continue;
			}
			if (RenderTicks <= static_cast<double>(before.Last)) {
				Stats_.Interpolated++;
				return before.Frame;
			}

			// The span is whatever arrived, not one tick: a lost or late tick
			// leaves a gap and the two either side of it are still the right
			// pair to interpolate between.
			const double span = static_cast<double>(after.Tick) - static_cast<double>(before.Last);
			const double alpha = (RenderTicks - static_cast<double>(before.Last)) / span;

			core::CFrame mapped = before.Frame;
			const Chart beforeChart = before.CoordinateChart.value_or(Chart{});
			if (after.CoordinateChart && beforeChart.Serial != after.CoordinateChart->Serial &&
				beforeChart.Scale > 0.0f && after.CoordinateChart->Scale > 0.0f) {
				// Raw positions on either side of a chart transition may be rooms
				// apart. Move the older endpoint through the same cumulative-map
				// delta before blending, so the interpolation stays at the exit.
				const float scale = after.CoordinateChart->Scale / beforeChart.Scale;
				const auto rotation =
					after.CoordinateChart->Frame.Rotation() * glm::conjugate(beforeChart.Frame.Rotation());
				const core::CFrame rotationFrame(core::Vector3::Zero, rotation);
				const auto position = after.CoordinateChart->Frame.Position -
									  rotationFrame.VectorToWorldSpace(beforeChart.Frame.Position * scale);
				const core::CFrame through(position, rotation);
				mapped = core::CFrame(
					through.PointToWorldSpace(before.Frame.Position * scale),
					rotation * before.Frame.Rotation()
				);
			}

			Stats_.Interpolated++;

			// NLerp rather than Lerp, for the reason `CFrame` gives: consecutive
			// received ticks are a few degrees apart at most, where the two agree
			// to well under a pixel and one of them costs an `acos`.
			return mapped.NLerp(after.Frame, static_cast<float>(alpha));
		}

		// Unreachable while the two guards above hold, and cheaper to answer than
		// to assert: the oldest pose is the honest fallback for a render position
		// that is somehow before everything held.
		Stats_.Held++;
		return oldest.Frame;
	}

	void SnapshotBuffer::Predict(ecs::Entity entity) {
		// A body let go was in no tick while it was predicted.
		if (Predicted_ != ecs::NULL_ENTITY && Predicted_ != entity) LetGo_ = true;
		Predicted_ = entity;
		Forget(entity);
	}

	void SnapshotBuffer::Forget(ecs::Entity entity) {
		const auto found = Tracks.find(entity);
		if (found == Tracks.end()) return;
		List(entity, found->second);
		Tracks.erase(found);
	}

	void SnapshotBuffer::Translate(const core::Vector3 &delta) {
		MovingLost = true;
		for (auto &[entity, track] : Tracks)
			for (Pose &pose : track.Ring) {
				pose.Frame.Position = pose.Frame.Position + delta;
				if (pose.CoordinateChart)
					pose.CoordinateChart->Frame =
						world::ShiftedMap(pose.CoordinateChart->Frame, pose.CoordinateChart->Scale, delta);
			}
	}

	void SnapshotBuffer::Clear() {
		Tracks.clear();
		Moving.clear();
		MovingLost = true;
		RenderTicks = 0.0;
		Newest_ = 0;
		Publication_ = 0;
		Before_ = 0;
		StandFrom_ = 0;
		LetGo_ = false;
		Started = false;
		Reckoned = 0.0;
		ObservedTicks = 0.0;
		ObservedSeconds = 0.0;
		Elapsed = 0.0;
		ElapsedAtTick = 0.0;
		PrunedAt = 0;
	}

	double SnapshotBuffer::MeasuredTickRate() const {
		if (ObservedSeconds < RATE_MINIMUM_SECONDS || ObservedTicks < RATE_MINIMUM_TICKS) {
			return Settings_.TickRate;
		}
		return ObservedTicks / ObservedSeconds;
	}

	double SnapshotBuffer::Behind() const {
		if (!Started) {
			return 0.0;
		}
		return static_cast<double>(Newest_) - RenderTicks;
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc REPLICATION_COMPONENT_DOCS[] = {
		{"replication.SnapshotBuffer",
		 "Per-world singleton on a replicated world: a ring of received poses per entity plus the render "
		 "clock, sampled at a fixed delay behind the newest tick.",
		 true},
	};

	void RegisterReplicationComponents() {
		ecs::Components::Document(REPLICATION_COMPONENT_DOCS);
		(void)world::RegisterOriginShift("replication", [](ecs::Store &store, const core::Vector3 &delta) {
			if (auto *buffer = store.ResourceMutable<SnapshotBuffer>()) buffer->Translate(delta);
		});

		ecs::Components::Register<SnapshotBuffer>(
			"replication.SnapshotBuffer",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *buffers = static_cast<SnapshotBuffer *>(destination);
				for (size_t index = 0; index < count; index++) {
					buffers[index].Clear();
				}
			}
		);
	}
}
