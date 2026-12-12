#pragma once

// A fixed simulation rate under a variable frame rate.
//
// Without this, simulation advances by however long the frame took - so the
// same game behaves differently at 30 fps and 300, a recorded run does not
// replay, and every frame-time measurement conflates two rates that have no
// reason to match.
//
// The frame feeds it elapsed time and gets back how many simulation ticks to
// run. Whatever is left over is `Alpha`, and rendering interpolates by it:
// drawing at tick positions while rendering faster than the tick rate judders,
// visibly.
//
//     const int ticks = Timestep.Advance(frameSeconds);
//     for (int tick = 0; tick < ticks; tick++) {
//         Simulate(Timestep.Delta());      // always the same delta
//     }
//     Render(Timestep.Alpha());            // 0..1 between the last two ticks
//
// @tier L0 · shared

#include <cstdint>

namespace engine::core {

	// Accumulates frame time into deterministic, fixed-duration simulation ticks.
	class FixedTimestep {
	  public:
		// The complete clock state needed to resume a partially accumulated frame.
		struct State {
			// Simulation ticks per second.
			double Rate = 60.0;
			// Unspent wall time in seconds.
			double Accumulator = 0.0;
			// Ticks returned by Advance.
			uint64_t Ticks = 0;
			// Ticks discarded by the catch-up limit.
			uint64_t DroppedTicks = 0;
		};

		// A stall longer than this many ticks is given up on rather than
		// caught up. Eight at 60 Hz is about 130 ms.
		static constexpr int MAXIMUM_TICKS_PER_FRAME = 8;

		// Creates a timestep at `ticksPerSecond`, using 1 Hz when the rate is invalid.
		explicit FixedTimestep(double ticksPerSecond = 60.0);

		// Changes the rate immediately without discarding accumulated time.
		//
		// A nonfinite, nonpositive or unrepresentable rate becomes 1 Hz. Rate(), Delta(), and Alpha()
		// use the new rate as soon as this returns.
		void SetRate(double ticksPerSecond);

		// The current number of simulation ticks per second.
		double Rate() const {
			return TicksPerSecond;
		}

		// Seconds per tick. This is the delta every simulation system sees, and it
		// stays constant until the next SetRate().
		float Delta() const {
			return static_cast<float>(1.0 / TicksPerSecond);
		}

		// How many ticks to run for this frame. Zero is normal and correct:
		// a 300 fps frame usually advances no tick at all.
		//
		// Positive frame time is accumulated. If more than `maximumTicks` are owed,
		// the excess is dropped and no remainder is carried into the next frame.
		// The argument is clamped to one through `MAXIMUM_TICKS_PER_FRAME`.
		int Advance(float frameSeconds, int maximumTicks = MAXIMUM_TICKS_PER_FRAME);

		// Where the render sits between the last tick and the next, 0..1.
		float Alpha() const;

		// Frame seconds still to accumulate before Advance() returns a tick at
		// the current rate. Zero when a tick is already owed. A loop that feeds
		// this timestep can sleep this long without making a tick late.
		double SecondsUntilTick() const;

		// The number of ticks returned by Advance() since construction or Reset().
		uint64_t TotalTicks() const {
			return Ticks;
		}

		// Ticks abandoned to the clamp above.
		//
		// Worth surfacing rather than swallowing: it is the difference between
		// "the machine is slow" and "simulation is silently running slower than
		// its stated rate", and those need different responses.
		uint64_t Dropped() const {
			return DroppedTicks;
		}

		// Captures the rate, accumulated time and counters without rounding.
		//
		// @return The state for a later Restore.
		State Capture() const;

		// Restores a captured state, rejecting invalid rates and accumulated time.
		//
		// @param state State previously captured by a timestep.
		// @return False without changing this timestep when the state is invalid.
		bool Restore(const State &state);

		// Clears accumulated time and tick counts without changing the rate.
		void Reset();

	  private:
		double TicksPerSecond = 60.0;
		double Accumulator = 0.0;
		uint64_t Ticks = 0;
		uint64_t DroppedTicks = 0;
	};

	// The rate a running counter actually achieved, over a wall-clock window.
	//
	// Fed a monotonically increasing count, such as a world's simulation ticks,
	// once per frame. `Rate` updates once per window, so a label reading it is
	// steady. A different `source` restarts the window, so a counter from one
	// world is never subtracted from another's.
	//
	//     SimulationRate.Sample(now, universe.StatisticsOf(world).Ticks, world.Index);
	//     label("sim %.1f tps", SimulationRate.Rate);
	//
	// @since v0.26
	struct RateMeter {
		// Seconds each measurement spans.
		double Window = 1.0;
		// Counts per second over the last complete window.
		float Rate = 0.0f;
		// Whether one complete window has been measured for this source.
		bool Valid = false;

		// Records the counter's current value.
		//
		// @param now    Wall seconds from any monotonic clock.
		// @param count  The counter's current value.
		// @param source Which counter this is. A change restarts the window.
		// @return Whether `Rate` was refreshed.
		bool Sample(double now, uint64_t count, uint64_t source = 0) {
			if (!Primed || source != Source || count < AtStart) {
				Primed = true;
				Source = source;
				Started = now;
				AtStart = count;
				Rate = 0.0f;
				Valid = false;
				return false;
			}
			const double elapsed = now - Started;
			if (elapsed < Window) return false;
			Rate = static_cast<float>(static_cast<double>(count - AtStart) / elapsed);
			Valid = true;
			Started = now;
			AtStart = count;
			return true;
		}

	  private:
		double Started = 0.0;
		uint64_t AtStart = 0;
		uint64_t Source = 0;
		bool Primed = false;
	};
}
