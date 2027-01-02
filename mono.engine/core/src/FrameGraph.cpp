#include <engine/core/Clock.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/FrameReaders.hpp>
#include <engine/core/FrameWindow.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/SystemScope.hpp>
#include <engine/core/ThreadName.hpp>
#include <engine/core/WorkerLanes.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace engine::core {

	// One frame, or one worker's part of one: what was recorded, then what was
	// worked out from it.
	struct FrameRecord {
		// Where the calls that filled it were measured from.
		uint64_t StartNanoseconds = 0;
		uint64_t EndNanoseconds = 0;
		// What `EndFrame` was told.
		bool Drew = true;

		std::vector<FrameSpan> Spans;
		std::vector<size_t> Open;
		// RecordNamed() spans opened past MAXIMUM_RECORDED_SPANS, which
		// later records of the same name fold into.
		std::vector<size_t> FoldTargets;
		// Tracked past MAXIMUM_DEPTH as well as below it, so that a Pop
		// under the budget still matches the Push that opened it.
		uint32_t Depth = 0;
		// The outermost scope open now that was not recorded: when it opened, zero
		// for none, and at which depth. Everything under it is dropped as well.
		uint64_t DroppedSince = 0;
		uint32_t DroppedDepth = 0;

		// The `CORE_WAIT_SPAN`s, and what the thread had waited when it was last asked.
		std::vector<size_t> CoreWaits;
		uint64_t CoreWaitSeen = 0;

		// Names copied for spans whose text does not outlive the call. A
		// deque because a span keeps a view into the string and a vector
		// would move a short one out from under it as it grew. Entries are
		// reused rather than freed, so a steady frame stops allocating.
		std::deque<std::string> Names;
		size_t NameCount = 0;

		std::vector<FrameCount> Counts;

		// Worker traces spliced into this frame. Its spans view their names.
		std::vector<std::unique_ptr<FrameRecord>> Spliced;

		size_t OwnerDropped = 0;
		size_t OffThreadDropped = 0;

		// What `Analyse` works out from the spans.
		//@{
		// Where the next reported child of each span is placed.
		std::vector<float> ChildEnds;
		std::vector<float> ChildMilliseconds;
		// Which spans `MarkLaneSpans` says have a place of their own.
		std::vector<uint8_t> InLane;
		float Milliseconds = 0.0f;
		float UnmarkedMilliseconds = 0.0f;
		float Categories[static_cast<size_t>(ProfileCategory::Count)] = {};
		float Owners[static_cast<size_t>(ProfileOwner::Count)] = {};
		std::optional<FrameTriggerHit> Hit;
		//@}

		size_t Dropped() const {
			return OwnerDropped + OffThreadDropped;
		}
	};

	namespace {

		constexpr uint32_t NO_NAME = UINT32_MAX;

		struct HistoryFrame {
			double Seconds = 0.0;
			float Milliseconds = 0.0f;

			// How much of `Milliseconds` the thread spent waiting.
			//
			// **Kept per frame because it cannot be recovered from the spans.**
			// A span's history reading is its *busy* time, and an `Idle` span's
			// busy time is zero by construction - so a frame that was sixteen
			// milliseconds of vsync wait and a frame that was sixteen
			// milliseconds of work record an identical set of span readings.
			// Without this the snapshot could show the frame total and every
			// span in it and still not say which of the two it was.
			float IdleMilliseconds = 0.0f;
			// Where this frame's readings begin in `State::Readings`, and how
			// many there are.
			//
			// **A slice of one shared ring, and it used to be a `std::vector`
			// per frame.** The window holds up to `MAXIMUM_HISTORY_FRAMES`
			// frames, so that was twenty thousand separate heap blocks, each
			// keeping whatever capacity the busiest frame ever to occupy that
			// slot had needed - and none of it given back when the panel closed.
			// The heap profiler measured a headless client reaching **10 MiB
			// across 20,249 live blocks inside `EndFrame`, still climbing after
			// forty seconds**, for a panel nobody had open.
			//
			// It looked bounded and was not, in the way that matters: the bound
			// was twenty thousand times the worst frame anybody ever recorded,
			// which is forty megabytes, and it was approached slowly enough to
			// read as a leak on any graph short of an hour. A slice into a ring
			// the whole window shares makes the figure a constant that is
			// allocated once and stated below.
			uint32_t FirstReading = 0;
			uint32_t ReadingCount = 0;
		};

		// One span's worst reading in one retained frame.
		struct HistoryReading {
			uint32_t Name = 0;
			float Milliseconds = 0.0f;
		};

		// Finished frames on their way to the analysis thread and back.
		//
		// The frame thread only ever holds `Guard` to move pointers, so a slow
		// analysis costs it nothing.
		struct Pipeline {
			std::mutex Guard;
			std::condition_variable Wake;
			std::condition_variable Settled;
			std::deque<std::unique_ptr<FrameRecord>> Pending;
			std::deque<std::unique_ptr<FrameRecord>> Done;
			// Emptied records, which keep their capacity.
			std::vector<std::unique_ptr<FrameRecord>> Free;
			bool Busy = false;
			bool Stop = false;
			std::thread Worker;
		};

		struct State {
			// Both are read by every thread that opens a scope.
			std::atomic<bool> Enabled{false};
			std::atomic<bool> Recording{false};

			// One thread writes this in `BeginFrame` and every job worker reads
			// it below to decide whether a span is theirs. Relaxed on both
			// sides: nothing is published through it, and a worker that reads a
			// stale owner for one span drops a span it would have dropped.
			std::atomic<std::thread::id> Owner;

			// The frame being recorded, and the one the readers see. Both belong
			// to the collecting thread.
			std::unique_ptr<FrameRecord> Building;
			std::unique_ptr<FrameRecord> Published = std::make_unique<FrameRecord>();
			// The rule that fired, from the moment its frame was published until
			// `ClearTrigger`. Belongs to the collecting thread too.
			std::optional<FrameTriggerHit> Hit;

			// Counted from worker threads, so a span opened off the owning
			// thread is counted rather than locked for.
			std::atomic<size_t> OffThreadDroppedThisFrame{0};

			Pipeline Pipe;
			size_t Skipped = 0;

			std::mutex SinkGuard;
			FrameGraph::Sink Sink;
			// The one beside it, for `SetFrameReader`.
			FrameGraph::Sink Reader;

			// Held by whoever reads or writes anything below: the thread that
			// analyses a frame, and the collecting thread asking about the window.
			std::mutex WindowGuard;

			// --- history ------------------------------------------------------
			//
			// A span is the same span across frames because it has the same
			// name, and the views a frame hands out point into that frame's own
			// pool. So the text is owned here, once, and everything below refers
			// to it by index.
			//
			// Not core::Name: that interns for the life of the process and never
			// forgets, which is right for a component name and wrong for text a
			// script chose. This table is bounded and says when it fills.
			std::vector<std::string> HistoryNames;
			// Hashed with a transparent hash, so a string_view looks up without
			// building a string. This runs per span per frame: one hash and one
			// compare, where an ordered map paid a string compare per tree level.
			struct NameHash {
				using is_transparent = void;
				size_t operator()(std::string_view text) const {
					return std::hash<std::string_view>{}(text);
				}
			};
			std::unordered_map<std::string, uint32_t, NameHash, std::equal_to<>> HistoryNameIds;

			// This frame's worst reading per span, indexed by name id, plus
			// which ids the frame touched - so it clears in the size of the
			// frame rather than the size of the table. Seen is its own flag
			// rather than a nonzero reading: a span can genuinely take 0.00 ms
			// and still have run.
			std::vector<float> FrameMaximums;
			std::vector<uint8_t> FrameSeen;
			std::vector<uint32_t> FrameTouched;

			// Per span, its worst reading in each of the last RECENT_FRAMES
			// frames. A ring: the oldest is overwritten rather than everything
			// shifted.
			std::vector<std::vector<float>> RecentRings;
			size_t RecentCursor = 0;

			std::vector<HistoryFrame> History;
			size_t HistoryStart = 0;
			size_t HistoryCount = 0;
			size_t HistoryNamesDropped = 0;
			// Spans the collecting thread dropped (span or depth budget, or a
			// negative duration) in the frames since the window was emptied.
			size_t HistorySpansDropped = 0;

			// The last frames whole, while somebody reads them.
			bool RecentKept = false;
			FrameWindow Recent;

			// Every retained frame's span readings, in one ring.
			//
			// Frames are written in order and their readings are contiguous, so
			// the oldest retained frame's slice is always the tail - which is
			// what lets a frame be evicted by advancing two integers rather than
			// by freeing anything.
			std::vector<HistoryReading> Readings;
			size_t ReadingsHead = 0;
			size_t ReadingsUsed = 0;

			// --- folded stacks ------------------------------------------------
			// Atomic, so that asking for it does not wait for a frame that is being folded.
			std::atomic<bool> Folding = false;
			FoldedStacks Folded;
			size_t FoldedFrameCount = 0;

			// --- triggers -----------------------------------------------------
			std::vector<FrameTrigger> Triggers;
			bool Latched = false;

			~State() {
				StopWorker(*this);
			}

			static void StopWorker(State &state) {
				if (!state.Pipe.Worker.joinable()) return;
				{
					const std::lock_guard lock(state.Pipe.Guard);
					state.Pipe.Stop = true;
				}
				state.Pipe.Wake.notify_all();
				state.Pipe.Worker.join();
				state.Pipe.Stop = false;
			}
		};

		// Scope callbacks must not construct the graph's name pools on an audio thread.
		constinit std::atomic<State *> publishedState{nullptr};

		// The trace this thread is recording into, which takes every span the
		// thread opens whoever owns the frame.
		constinit thread_local FrameRecord *tracing = nullptr;
		constinit thread_local uint64_t tracedNanoseconds = 0;

		State &Get() {
			static State state;
			publishedState.store(&state, std::memory_order_release);
			return state;
		}

		float MillisecondsBetween(uint64_t start, uint64_t end) {
			return static_cast<float>(static_cast<double>(end - start) / 1'000'000.0);
		}

		void Empty(FrameRecord &record) {
			record.Spans.clear();
			record.Open.clear();
			record.FoldTargets.clear();
			record.Depth = 0;
			record.DroppedSince = 0;
			record.CoreWaits.clear();
			record.NameCount = 0;
			record.Counts.clear();
			record.OwnerDropped = 0;
			record.OffThreadDropped = 0;
			record.Hit.reset();
		}

		std::unique_ptr<FrameRecord> TakeRecord(Pipeline &pipe) {
			{
				const std::lock_guard lock(pipe.Guard);
				if (!pipe.Free.empty()) {
					std::unique_ptr<FrameRecord> record = std::move(pipe.Free.back());
					pipe.Free.pop_back();
					return record;
				}
			}
			return std::make_unique<FrameRecord>();
		}

		// Gives a record back, with the traces it was holding. `Guard` is held.
		void Recycle(Pipeline &pipe, std::unique_ptr<FrameRecord> record) {
			if (record == nullptr) return;
			for (std::unique_ptr<FrameRecord> &trace : record->Spliced) {
				Empty(*trace);
				pipe.Free.push_back(std::move(trace));
			}
			record->Spliced.clear();
			Empty(*record);
			pipe.Free.push_back(std::move(record));
		}

		// Where the calling thread records now, or null. A refused thread is
		// counted, since a partial graph must not look complete.
		FrameRecord *Recorder() {
			if (tracing != nullptr) return tracing;
			State *state = publishedState.load(std::memory_order_acquire);
			if (state == nullptr || !state->Recording.load(std::memory_order_relaxed)) return nullptr;
			// Worker threads are Tracy's job, or a `Trace`'s. Counting them here
			// rather than locking keeps the frame thread's path free of contention.
			if (std::this_thread::get_id() != state->Owner.load(std::memory_order_relaxed)) {
				state->OffThreadDroppedThisFrame.fetch_add(1, std::memory_order_relaxed);
				return nullptr;
			}
			return state->Building.get();
		}

		std::atomic<bool> coreWaitsRecorded{false};

		// Shorter scopes do not ask, which costs a system call. What they waited goes to
		// the next longer one that closes around or after them.
		constexpr float CORE_WAIT_SCOPE_MILLISECONDS = 0.25f;
		// Less is the scheduler at work and explains nothing.
		constexpr float CORE_WAIT_MILLISECONDS = 0.1f;

		// Adds what the thread waited for a core below the scope that just closed. The
		// innermost long scope closes first, so it gets the wait and not its parents.
		void NoteCoreWait(FrameRecord &record, size_t index) {
			const FrameSpan &scope = record.Spans[index];
			if (scope.Milliseconds < CORE_WAIT_SCOPE_MILLISECONDS ||
				!coreWaitsRecorded.load(std::memory_order_relaxed))
				return;
			const uint64_t waited = CoreWaitNanoseconds();
			const float milliseconds =
				std::min(MillisecondsBetween(record.CoreWaitSeen, waited), scope.Milliseconds);
			record.CoreWaitSeen = waited;
			// A scope that waits on purpose is named for it already.
			if (milliseconds < CORE_WAIT_MILLISECONDS || scope.Category == ProfileCategory::Idle ||
				scope.Depth + 1 >= FrameGraph::MAXIMUM_DEPTH ||
				record.Spans.size() >= FrameGraph::MAXIMUM_SPANS)
				return;
			const FrameSpan wait{
				.Name = CORE_WAIT_SPAN,
				.Depth = scope.Depth + 1,
				.Parent = static_cast<uint32_t>(index),
				.StartMilliseconds = scope.StartMilliseconds,
				.Milliseconds = milliseconds,
				.Category = ProfileCategory::Idle,
				.Owner = scope.Owner,
			};
			record.CoreWaits.push_back(record.Spans.size());
			record.Spans.push_back(wait);
		}

		// Takes that back for a span whose duration somebody else measured.
		void ForgetCoreWait(FrameRecord &record, size_t index) {
			if (record.CoreWaits.empty() || record.Spans[record.CoreWaits.back()].Parent != index) return;
			record.Spans.pop_back();
			record.CoreWaits.pop_back();
		}

		// Whether a child's time is part of its parent's. A reported child ran
		// on another thread, so it is part of a parent only where that parent is
		// itself the total of reported work.
		bool CountsInParent(const FrameSpan &child, const FrameSpan &parent) {
			return !child.Concurrent && (!child.Reported || parent.Summary);
		}

		void ClearHistory(State &state) {
			// **The name table goes with the window, and it did not.** Zeroing
			// the rings emptied the readings and left the names that indexed
			// them, so the MAXIMUM_HISTORY_NAMES budget was spent once per
			// process rather than once per session: open the panel in one
			// scene, close it, open it in another, and the second scene's spans
			// were turned away by a table full of the first one's. The snapshot
			// said so in a WARNING line, which is the only reason it was
			// findable at all.
			//
			// The cost is that a name's ring is allocated again on the first
			// collected frame of the next session, which is the same frame that
			// takes the window's own storage - one hitch, at the moment
			// somebody opened a profiler, rather than a quota that never comes
			// back.
			state.ReadingsHead = 0;
			state.ReadingsUsed = 0;

			state.HistoryNames.clear();
			state.HistoryNameIds.clear();
			state.RecentRings.clear();
			state.FrameMaximums.clear();
			state.FrameSeen.clear();
			state.FrameTouched.clear();

			state.RecentCursor = 0;
			state.HistoryStart = 0;
			state.HistoryCount = 0;
			state.HistoryNamesDropped = 0;
			state.HistorySpansDropped = 0;
		}

		uint32_t HistoryNameId(State &state, std::string_view name) {
			auto found = state.HistoryNameIds.find(name);
			if (found != state.HistoryNameIds.end()) {
				return found->second;
			}
			if (state.HistoryNames.size() >= FrameGraph::MAXIMUM_HISTORY_NAMES) {
				state.HistoryNamesDropped++;
				return NO_NAME;
			}

			const auto id = static_cast<uint32_t>(state.HistoryNames.size());
			state.HistoryNames.emplace_back(name);
			state.HistoryNameIds.emplace(state.HistoryNames.back(), id);
			// New names arrive mid-window, so the ring starts zeroed: the span
			// did not appear in the frames before this one, which is what zero
			// means.
			state.RecentRings.emplace_back(FrameGraph::RECENT_FRAMES, 0.0f);
			state.FrameMaximums.push_back(0.0f);
			state.FrameSeen.push_back(0);
			return id;
		}

		// Reduces the frame just recorded to one worst reading per span, then
		// feeds both consumers. Called from EndFrame on the spans about to be
		// published, so nothing walks the tree twice.
		// Whether this binary was compiled with optimisation on.
		//
		// GCC and Clang define `__OPTIMIZE__` for any `-O` above zero and leave
		// it undefined at `-O0`. MSVC has no equivalent, so `NDEBUG` stands in -
		// it is a weaker question, and the answer it gives is the right one for
		// the presets this repository ships.
		constexpr bool OptimisedBuild() {
#if defined(_MSC_VER)
#if defined(NDEBUG)
			return true;
#else
			return false;
#endif
#elif defined(__OPTIMIZE__)
			return true;
#else
			return false;
#endif
		}

		// Retires the oldest retained frame, giving its readings back to the
		// ring. Two integers and a subtraction; nothing is freed.
		void DropOldestFrame(State &state) {
			if (state.HistoryCount == 0) {
				return;
			}
			state.ReadingsUsed -= state.History[state.HistoryStart].ReadingCount;
			state.HistoryStart = (state.HistoryStart + 1) % FrameGraph::MAXIMUM_HISTORY_FRAMES;
			state.HistoryCount--;
		}

		// Visits one retained frame's readings in the order they were recorded.
		template <typename Visitor>
		void ForEachReading(const State &state, const HistoryFrame &frame, Visitor visit) {
			for (uint32_t offset = 0; offset < frame.ReadingCount; offset++) {
				const size_t at = (frame.FirstReading + offset) % state.Readings.size();
				visit(state.Readings[at]);
			}
		}

		void RecordHistory(State &state, const FrameRecord &record) {
			for (const auto &span : record.Spans) {
				const uint32_t id = HistoryNameId(state, span.Name);
				if (id == NO_NAME) {
					continue;
				}
				if (!state.FrameSeen[id]) {
					state.FrameSeen[id] = 1;
					state.FrameTouched.push_back(id);
				}
				// **The busy part, matching the column it sits beside.** RMAX taken
				// from inclusive time would put 20 ms next to a span whose readable
				// cost is 0.15, and the worst frame of a vsync wait is a worse
				// vsync wait rather than anything to act on.
				const float busy = std::max(span.Milliseconds - span.IdleMilliseconds, 0.0f);
				state.FrameMaximums[id] = std::max(state.FrameMaximums[id], busy);
			}

			// Every tracked span gets a slot this frame, not only the ones that
			// ran: a span absent from this frame scored zero in it, and without
			// writing that, the ring would keep a stale reading alive forever.
			for (size_t id = 0; id < state.RecentRings.size(); id++) {
				state.RecentRings[id][state.RecentCursor] = state.FrameMaximums[id];
			}
			state.RecentCursor = (state.RecentCursor + 1) % FrameGraph::RECENT_FRAMES;

			// **Room is made before the frame is placed, and it is made in two
			// currencies.** The window is bounded by frames *and* by readings,
			// and at a few thousand frames a second the second bound is the one
			// that binds: twenty thousand frames of fifty spans is a million
			// readings, and the ring holds a quarter of that. Whichever runs
			// out first evicts from the same end.
			const size_t wanted = std::min(state.FrameTouched.size(), state.Readings.size());
			while (state.HistoryCount == FrameGraph::MAXIMUM_HISTORY_FRAMES) {
				DropOldestFrame(state);
			}
			while (state.HistoryCount > 0 && state.ReadingsUsed + wanted > state.Readings.size()) {
				DropOldestFrame(state);
			}

			const size_t slot =
				(state.HistoryStart + state.HistoryCount) % FrameGraph::MAXIMUM_HISTORY_FRAMES;
			state.HistoryCount++;

			HistoryFrame &frame = state.History[slot];
			frame.Seconds = static_cast<double>(record.EndNanoseconds) / 1'000'000'000.0;
			frame.Milliseconds = record.Milliseconds;
			frame.IdleMilliseconds = record.Categories[static_cast<size_t>(ProfileCategory::Idle)];
			frame.FirstReading = static_cast<uint32_t>(state.ReadingsHead);
			frame.ReadingCount = 0;

			for (uint32_t id : state.FrameTouched) {
				if (frame.ReadingCount >= wanted) {
					// One frame with more distinct spans than the whole ring
					// holds. The rest are dropped rather than allowed to wrap
					// over its own slice, which would make a frame's readings
					// the *last* few it recorded and say nothing about it.
					break;
				}
				state.Readings[state.ReadingsHead] = HistoryReading{id, state.FrameMaximums[id]};
				state.ReadingsHead = (state.ReadingsHead + 1) % state.Readings.size();
				frame.ReadingCount++;
			}
			state.ReadingsUsed += frame.ReadingCount;

			// Whatever fell out of the time window. Dropping from the front of a
			// ring is two indices, which is the reason it is a ring.
			while (state.HistoryCount > 1 &&
				   frame.Seconds - state.History[state.HistoryStart].Seconds > FrameGraph::HISTORY_SECONDS) {
				DropOldestFrame(state);
			}

			for (uint32_t id : state.FrameTouched) {
				state.FrameMaximums[id] = 0.0f;
				state.FrameSeen[id] = 0;
			}
			state.FrameTouched.clear();
		}

		// Somewhere to keep a runtime name for the rest of the frame. Assigning
		// into an existing string reuses its buffer; the deque node it lives in
		// never moves, so the view handed back stays good.
		std::string_view Intern(FrameRecord &record, std::string_view name) {
			if (record.NameCount == record.Names.size()) {
				record.Names.emplace_back(name);
			} else {
				record.Names[record.NameCount].assign(name);
			}
			return record.Names[record.NameCount++];
		}

		// Past RecordNamed()'s budget, the span this record repeats: the
		// earlier record past the budget with the same parent, depth, category
		// and name. Only the last FOLD_LOOK_BACK targets are searched, which
		// covers the handful of bindings a script loop alternates between.
		FrameSpan *FoldTarget(FrameRecord &record, std::string_view name, ProfileCategory category) {
			constexpr size_t FOLD_LOOK_BACK = 256;
			const uint32_t parent =
				record.Open.empty() ? FrameGraph::NO_PARENT : static_cast<uint32_t>(record.Open.back());
			const size_t count = record.FoldTargets.size();
			const size_t stop = count > FOLD_LOOK_BACK ? count - FOLD_LOOK_BACK : 0;
			for (size_t at = count; at > stop; at--) {
				FrameSpan &span = record.Spans[record.FoldTargets[at - 1]];
				if (span.Parent == parent && span.Depth == record.Depth && span.Category == category &&
					span.Name == name) {
					return &span;
				}
			}
			return nullptr;
		}

		// Nearest-rank from sorted readings. Not interpolated: with thousands of
		// readings the neighbouring ones are indistinguishable, and an interpolated
		// p99 can report a number no frame actually took.
		float Percentile(const std::vector<float> &sorted, double fraction) {
			if (sorted.empty()) {
				return 0.0f;
			}
			const auto rank = static_cast<size_t>(fraction * static_cast<double>(sorted.size() - 1) + 0.5);
			return sorted[std::min(rank, sorted.size() - 1)];
		}

		// How many of the worst frames the snapshot lists individually. The
		// summary says a span spikes; these say which frames, so two spans
		// spiking together can be told from two spiking apart.
		constexpr size_t WORST_FRAMES = 40;
		// Spans listed per worst frame, largest first.
		constexpr size_t WORST_FRAME_SPANS = 6;
	}

	std::string_view GetTriggerSubjectName(TriggerSubject subject) {
		switch (subject) {
		case TriggerSubject::Span:
			return "span";
		case TriggerSubject::SpanSelf:
			return "span self";
		case TriggerSubject::Category:
			return "category";
		case TriggerSubject::Frame:
			return "frame";
		case TriggerSubject::Unmarked:
			return "unmarked";
		case TriggerSubject::Dropped:
			return "dropped";
		}
		return "?";
	}

	std::string_view GetTriggerTestName(TriggerTest test) {
		switch (test) {
		case TriggerTest::Above:
			return "over";
		case TriggerTest::Below:
			return "under";
		}
		return "?";
	}

	std::string_view GetCategoryName(ProfileCategory category) {
		switch (category) {
		case ProfileCategory::Engine:
			return "engine";
		case ProfileCategory::Render:
			return "render";
		case ProfileCategory::Gpu:
			return "GPU";
		case ProfileCategory::ECS:
			return "ECS";
		case ProfileCategory::Physics:
			return "physics";
		case ProfileCategory::Simulation:
			return "sim";
		case ProfileCategory::Idle:
			return "IDLE";
		case ProfileCategory::Script:
			return "script";
		case ProfileCategory::Network:
			return "net";
		case ProfileCategory::Assets:
			return "assets";
		case ProfileCategory::Interface:
			return "gui";
		case ProfileCategory::Particles:
			return "particles";
		case ProfileCategory::Animation:
			return "animation";
		case ProfileCategory::Bones:
			return "bones";
		case ProfileCategory::Cloth:
			return "cloth";
		case ProfileCategory::Audio:
			return "audio";
		case ProfileCategory::Weather:
			return "weather";
		case ProfileCategory::Terrain:
			return "terrain";
		case ProfileCategory::Images:
			return "images";
		case ProfileCategory::Portals:
			return "portals";
		case ProfileCategory::Count:
			break;
		}
		return "?";
	}

	std::string_view GetProfileOwnerName(ProfileOwner owner) {
		switch (owner) {
		case ProfileOwner::All:
			return "all";
		case ProfileOwner::Engine:
			return "engine";
		case ProfileOwner::Server:
			return "server";
		case ProfileOwner::Client:
			return "client";
		case ProfileOwner::Studio:
			return "studio";
		case ProfileOwner::Count:
			break;
		}
		return "?";
	}

	ProfileDomain DomainOf(ProfileCategory category) {
		switch (category) {
		case ProfileCategory::ECS:
		case ProfileCategory::Physics:
		case ProfileCategory::Simulation:
		case ProfileCategory::Script:
		case ProfileCategory::Network:
		case ProfileCategory::Animation:
		case ProfileCategory::Bones:
		case ProfileCategory::Cloth:
		case ProfileCategory::Terrain:
			return ProfileDomain::Simulation;
		case ProfileCategory::Render:
		case ProfileCategory::Gpu:
		case ProfileCategory::Interface:
		case ProfileCategory::Particles:
		case ProfileCategory::Weather:
		case ProfileCategory::Images:
		case ProfileCategory::Portals:
			return ProfileDomain::Render;
		case ProfileCategory::Engine:
		case ProfileCategory::Assets:
		case ProfileCategory::Audio:
		case ProfileCategory::Idle:
		case ProfileCategory::Count:
			break;
		}
		return ProfileDomain::Other;
	}

	std::string_view GetProfileDomainName(ProfileDomain domain) {
		switch (domain) {
		case ProfileDomain::All:
			return "all";
		case ProfileDomain::Simulation:
			return "simulation";
		case ProfileDomain::Render:
			return "render";
		case ProfileDomain::Other:
			return "other";
		case ProfileDomain::Count:
			break;
		}
		return "?";
	}

	void FrameGraph::SetEnabled(bool enabled) {
		auto &state = Get();
		if (state.Enabled.load(std::memory_order_relaxed) == enabled) {
			return;
		}

		Flush();
		state.Enabled.store(enabled, std::memory_order_relaxed);

		// The window is about what is being watched now. Collection only runs
		// while the panel is open, so keeping frames from the last time it was
		// open would put a gap of arbitrary length in the middle of a five
		// second snapshot and give the recent maximum a reading from a
		// different scene.
		const std::lock_guard window(state.WindowGuard);
		ClearHistory(state);
		state.Recent.Clear();

		if (enabled) {
			// The retained window's storage, taken when the panel opens rather
			// than on the first frame it collects. Opening a profiler is a
			// keypress and is allowed to cost something; the frame after it is a
			// measurement.
			//
			// Not released on the way out. Freeing it would put the same hitch
			// back the next time the panel opened, in exchange for memory nothing
			// else is contending for.
			state.History.resize(FrameGraph::MAXIMUM_HISTORY_FRAMES);
			state.Readings.assign(FrameGraph::MAXIMUM_HISTORY_READINGS, HistoryReading{});
		} else {
			const std::lock_guard lock(state.Pipe.Guard);
			Recycle(state.Pipe, std::exchange(state.Published, std::make_unique<FrameRecord>()));
		}
	}

	bool FrameGraph::IsEnabled() {
		// Asked on the audio thread, so it must not construct the graph.
		const State *state = publishedState.load(std::memory_order_acquire);
		return state != nullptr && state->Enabled.load(std::memory_order_relaxed);
	}

	bool FrameGraph::RecordsOnThisThread() {
		if (tracing != nullptr) return true;
		const State *existing = publishedState.load(std::memory_order_acquire);
		return existing != nullptr &&
			   std::this_thread::get_id() == existing->Owner.load(std::memory_order_relaxed) &&
			   existing->Recording.load(std::memory_order_relaxed);
	}

	ProfileCategory FrameGraph::OpenCategory() {
		if (!RecordsOnThisThread()) return ProfileCategory::Engine;
		const FrameRecord *record = Recorder();
		return record->Open.empty() ? ProfileCategory::Engine : record->Spans[record->Open.back()].Category;
	}

	void SetCoreWaitsRecorded(bool recorded) {
		coreWaitsRecorded.store(recorded, std::memory_order_relaxed);
	}

	void FrameGraph::BeginFrame() {
		auto &state = Get();
		if (!state.Enabled.load(std::memory_order_relaxed)) {
			state.Recording.store(false, std::memory_order_relaxed);
			return;
		}

		if (state.Building == nullptr) {
			state.Building = TakeRecord(state.Pipe);
		}
		FrameRecord &record = *state.Building;
		{
			const std::lock_guard lock(state.Pipe.Guard);
			for (std::unique_ptr<FrameRecord> &trace : record.Spliced) {
				Recycle(state.Pipe, std::move(trace));
			}
			record.Spliced.clear();
		}
		Empty(record);

		// Reserving on a record's first frame keeps the allocation out of every
		// subsequent measurement.
		if (record.Spans.capacity() < MAXIMUM_SPANS) {
			record.Spans.reserve(MAXIMUM_SPANS);
		}

		// Recording starts at a frame boundary and never partway through one.
		// A frame that began before the panel opened is missing everything that
		// ran before the switch, and published it would read as one enormous
		// frame with three spans in it.
		state.OffThreadDroppedThisFrame.store(0, std::memory_order_relaxed);
		state.Owner.store(std::this_thread::get_id(), std::memory_order_relaxed);
		if (coreWaitsRecorded.load(std::memory_order_relaxed)) record.CoreWaitSeen = CoreWaitNanoseconds();
		record.StartNanoseconds = Clock::Nanoseconds();
		state.Recording.store(true, std::memory_order_relaxed);
	}

	void AccumulateIdleMilliseconds(std::span<FrameSpan> spans) {
		for (size_t index = 0; index < spans.size(); index++) {
			if (spans[index].Category != ProfileCategory::Idle) {
				continue;
			}

			// Self time rather than inclusive, so a wait nested inside another
			// wait is not counted twice.
			const float waited = spans[index].SelfMilliseconds;
			spans[index].IdleMilliseconds += waited;

			// Walked to the root rather than added to one parent: every
			// ancestor contains this wait, not only the immediate one. Bounded
			// by the span count as well as by depth, because a malformed parent
			// chain must not hang the frame that produced it.
			size_t node = index;
			for (size_t step = 0; step < spans.size(); step++) {
				const size_t parent = spans[node].Parent;
				// A worker's wait is not the wait of the thread that joined it.
				if (parent == node || parent >= spans.size() || !CountsInParent(spans[node], spans[parent])) {
					break;
				}
				node = parent;
				spans[node].IdleMilliseconds += waited;
			}
		}
	}

	void AccumulateFoldedStacks(std::span<const FrameSpan> spans, FoldedStacks &totals) {
		// The stack of every span, built as the walk goes. Spans are in open
		// order, so a parent is always an earlier entry and its path is already
		// here - which is what makes this one pass rather than a climb per span.
		std::vector<std::string> paths;
		paths.reserve(spans.size());

		for (size_t index = 0; index < spans.size(); index++) {
			const FrameSpan &span = spans[index];

			std::string path;
			if (span.Parent < index) {
				path.reserve(paths[span.Parent].size() + span.Name.size() + 1);
				path.assign(paths[span.Parent]);
				path.push_back(';');
			}
			// A semicolon inside a name would read as a second frame, so it is
			// replaced rather than left to split the stack. Runtime names come
			// from scripts and asset paths, which is where one would come from.
			for (const char letter : span.Name) {
				path.push_back(letter == ';' ? ':' : letter);
			}

			// Negative self time is possible on a malformed tree and would
			// subtract width from a stack that really ran.
			if (span.SelfMilliseconds > 0.0f) {
				totals[path] += static_cast<double>(span.SelfMilliseconds) * 1000.0;
			} else {
				// Still recorded, at zero, so a stack that only ever costs
				// rounding is visible as a name rather than absent.
				totals.try_emplace(path, 0.0);
			}

			paths.push_back(std::move(path));
		}
	}

	bool WriteFoldedStacks(const std::filesystem::path &path, const FoldedStacks &totals) {
		std::ofstream out(path, std::ios::trunc);
		if (!out) {
			return false;
		}

		for (const auto &[stack, microseconds] : totals) {
			const auto whole = static_cast<uint64_t>(microseconds + 0.5);
			if (whole == 0) {
				continue;
			}
			out << stack << ' ' << whole << '\n';
		}

		return out.good();
	}

	namespace {

		// Reads what one rule asks for out of the frame that has just been
		// measured.
		//
		// @param record A frame `Analyse` has finished with.
		// @param rule   What to read.
		// @return The reading, in milliseconds or a count for `Dropped`, or
		//         nothing when the rule names a span this frame did not run.
		//
		// **Nothing rather than zero for an absent span, and it is the `under`
		// rules that need it.** "`pump events` under 1 ms" is a question about a
		// frame that pumped events; answering it with the zero of a frame that
		// did not would stop the graph on the first frame where nothing
		// happened, which is every frame before the one somebody is waiting for.
		std::optional<float> ReadTrigger(const FrameRecord &record, const FrameTrigger &rule) {
			switch (rule.Subject) {
			case TriggerSubject::Span:
			case TriggerSubject::SpanSelf: {
				// Totalled over every occurrence rather than taking the
				// worst, because a span that opens forty times in a bad
				// frame is a bad frame even when no single one of the forty
				// is slow. That is the reported case exactly: `pump events`
				// is one span per event.
				float found = 0.0f;
				bool ran = false;
				for (const FrameSpan &span : record.Spans) {
					if (span.Name == rule.Name) {
						found +=
							rule.Subject == TriggerSubject::Span ? span.Milliseconds : span.SelfMilliseconds;
						ran = true;
					}
				}
				if (!ran) {
					return std::nullopt;
				}
				return found;
			}

			case TriggerSubject::Category:
				return record.Categories[static_cast<size_t>(rule.Category)];

			case TriggerSubject::Frame:
				return record.Milliseconds;

			case TriggerSubject::Unmarked:
				return record.UnmarkedMilliseconds;

			case TriggerSubject::Dropped:
				return static_cast<float>(record.Dropped());
			}
			return 0.0f;
		}

		// What a rule was reading, spelled for whoever reads the hit.
		std::string DescribeTrigger(const FrameTrigger &rule) {
			switch (rule.Subject) {
			case TriggerSubject::Span:
				return rule.Name;
			case TriggerSubject::SpanSelf:
				return rule.Name + " (self)";
			case TriggerSubject::Category:
				return std::string(GetCategoryName(rule.Category));
			case TriggerSubject::Frame:
				return "frame";
			case TriggerSubject::Unmarked:
				return "unmarked";
			case TriggerSubject::Dropped:
				return "dropped spans";
			}
			return "";
		}

		// Arms the latch on the first rule this frame meets.
		//
		// First rather than worst: the rules are a list somebody wrote in an
		// order, and a reader who is told two things fired at once has to work
		// out which one they care about. One rule, one reading, one frame.
		void EvaluateTriggers(State &state, FrameRecord &record) {
			for (size_t index = 0; index < state.Triggers.size(); index++) {
				const FrameTrigger &rule = state.Triggers[index];
				if (!rule.Enabled) {
					continue;
				}

				const std::optional<float> reading = ReadTrigger(record, rule);
				if (!reading.has_value()) {
					continue;
				}

				const bool met =
					rule.Test == TriggerTest::Above ? *reading > rule.Threshold : *reading < rule.Threshold;
				if (!met) {
					continue;
				}

				record.Hit = FrameTriggerHit{
					.Rule = index,
					.Reading = *reading,
					.Threshold = rule.Threshold,
					.Subject = DescribeTrigger(rule),
				};
				state.Latched = true;
				return;
			}
		}
	}

	void FrameGraph::SetTriggers(std::span<const FrameTrigger> triggers) {
		State &state = Get();
		const std::lock_guard window(state.WindowGuard);
		state.Triggers.assign(triggers.begin(), triggers.end());
	}

	const FrameTriggerHit *FrameGraph::Triggered() {
		const State &state = Get();
		return state.Hit.has_value() ? &*state.Hit : nullptr;
	}

	void FrameGraph::ClearTrigger() {
		State &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		state.Hit.reset();
		state.Latched = false;
	}

	void FrameGraph::SetFoldingEnabled(bool enabled) {
		auto &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		if (enabled) {
			state.Folded.clear();
			state.FoldedFrameCount = 0;
		}
		state.Folding = enabled;
	}

	bool FrameGraph::IsFolding() {
		return Get().Folding;
	}

	size_t FrameGraph::FoldedFrames() {
		auto &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		return state.FoldedFrameCount;
	}

	bool FrameGraph::WriteFolded(const std::filesystem::path &path) {
		auto &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		if (state.Folded.empty()) {
			return false;
		}
		return WriteFoldedStacks(path, state.Folded);
	}

	namespace {
		// The kernel says how long a scope waited for a core and not when. It is drawn in
		// the widest stretch that no child covers, and never longer than that: a child that
		// covers the rest was itself too short to ask.
		void PlaceCoreWaits(FrameRecord &record) {
			std::vector<FrameSpan> &spans = record.Spans;
			for (const size_t index : record.CoreWaits) {
				FrameSpan &wait = spans[index];
				const FrameSpan &scope = spans[wait.Parent];
				float covered = scope.StartMilliseconds;
				float start = covered;
				float widest = 0.0f;
				const auto stretch = [&](float until) {
					if (until - covered <= widest) return;
					widest = until - covered;
					start = covered;
				};
				for (size_t child = wait.Parent + 1; child < index; child++) {
					if (spans[child].Parent != wait.Parent || !CountsInParent(spans[child], scope)) continue;
					stretch(spans[child].StartMilliseconds);
					covered = std::max(covered, spans[child].StartMilliseconds + spans[child].Milliseconds);
				}
				stretch(scope.StartMilliseconds + scope.Milliseconds);
				wait.StartMilliseconds = start;
				wait.Milliseconds = std::min(wait.Milliseconds, widest);
			}
		}

		// Fills in everything a frame's spans imply: where reported work is
		// placed, self and idle time, the category and owner totals. Reads no
		// shared state, so it needs no lock.
		void Analyse(FrameRecord &record) {
			std::vector<FrameSpan> &spans = record.Spans;
			const float total = MillisecondsBetween(record.StartNanoseconds, record.EndNanoseconds);
			record.Milliseconds = total;
			PlaceCoreWaits(record);

			// Reported worker spans are reconstructed after their join, so place them
			// after the preceding direct child in the logical CPU tree. Those of a
			// worker's lane have the time they ran at and keep it. Device samples
			// have duration but no CPU start; keep them on their own time axis and do
			// not let them move later CPU reports.
			record.ChildEnds.assign(spans.size(), 0.0f);
			MarkLaneSpans(spans, record.InLane);
			// The direct children a span's self time excludes. Spans are in open
			// order, so one pass reaches every child after its parent.
			record.ChildMilliseconds.assign(spans.size(), 0.0f);
			for (size_t index = 0; index < spans.size(); index++) {
				FrameSpan &span = spans[index];
				if (span.Parent < index && CountsInParent(span, spans[span.Parent])) {
					record.ChildMilliseconds[span.Parent] += span.Milliseconds;
				}
				if (span.Reported && span.Category == ProfileCategory::Gpu) {
					span.StartMilliseconds = 0.0f;
					continue;
				}
				if (span.Parent < index) {
					const FrameSpan &parent = spans[span.Parent];
					float &childEnd = record.ChildEnds[span.Parent];
					childEnd = std::max(childEnd, parent.StartMilliseconds);
					if (span.Reported && record.InLane[index] == 0) {
						span.StartMilliseconds = childEnd;
					}
					childEnd = std::max(childEnd, span.StartMilliseconds + span.Milliseconds);
				}
				record.ChildEnds[index] = span.StartMilliseconds;
			}
			for (size_t index = 0; index < spans.size(); index++) {
				spans[index].SelfMilliseconds =
					std::max(spans[index].Milliseconds - record.ChildMilliseconds[index], 0.0f);
			}

			// Idle inside: what part of each span's inclusive time was waiting.
			//
			// Here rather than in a panel because the history needs it too: a
			// recent maximum taken from wall time beside a share taken from busy
			// time are two numbers on one row that disagree.
			AccumulateIdleMilliseconds(spans);

			std::fill(std::begin(record.Categories), std::end(record.Categories), 0.0f);
			std::fill(std::begin(record.Owners), std::end(record.Owners), 0.0f);
			// Root spans only. Their durations are inclusive, so adding the deeper
			// ones would count the same nanoseconds again.
			float marked = 0.0f;
			for (const FrameSpan &span : spans) {
				if (span.Depth == 0) {
					marked += span.Milliseconds;
				}
				// The frame's idle time is its own thread's. A worker waiting
				// inside a world it ticks is not the frame waiting.
				if (!span.Reported || span.Category != ProfileCategory::Idle) {
					record.Categories[static_cast<size_t>(span.Category)] += span.SelfMilliseconds;
				}
				record.Owners[static_cast<size_t>(ProfileOwner::All)] += span.SelfMilliseconds;
				const auto owner = static_cast<size_t>(span.Owner);
				if (owner > static_cast<size_t>(ProfileOwner::All) &&
					owner < static_cast<size_t>(ProfileOwner::Count)) {
					record.Owners[owner] += span.SelfMilliseconds;
				}
			}

			// The frame's own self time: what ran inside no scope at all. A panel
			// that lists 0.3 ms of spans under a heading that says 1.1 ms is
			// failing to report 0.8 ms of it.
			//
			// Clamped, because two readings of one clock either side of a tree of
			// spans can round apart.
			record.UnmarkedMilliseconds = total > marked ? total - marked : 0.0f;

			// One row per count and category. A system that ran once per world or
			// per viewport adds up.
			std::vector<FrameCount> &counts = record.Counts;
			size_t kept = 0;
			for (size_t index = 0; index < counts.size(); index++) {
				const auto end = counts.begin() + static_cast<std::ptrdiff_t>(kept);
				const auto same = std::find_if(counts.begin(), end, [&](const FrameCount &other) {
					return other.Category == counts[index].Category && other.Name == counts[index].Name;
				});
				if (same != end) {
					same->Value += counts[index].Value;
				} else {
					counts[kept++] = counts[index];
				}
			}
			counts.resize(kept);
		}

		// Everything that happens to a frame after it was recorded. Runs on the
		// analysis thread, or inside `EndFrame` when there is none.
		void Finish(State &state, FrameRecord &record) {
			Analyse(record);
			const auto describe = [&record] {
				return AnalysedFrame{
					.Spans = record.Spans,
					.Counts = record.Counts,
					.Seconds = static_cast<double>(record.EndNanoseconds) / 1'000'000'000.0,
					.Milliseconds = record.Milliseconds,
					.IdleMilliseconds = record.Categories[static_cast<size_t>(ProfileCategory::Idle)],
					.UnmarkedMilliseconds = record.UnmarkedMilliseconds,
					.Dropped = record.Dropped(),
					.OffThreadDropped = record.OffThreadDropped,
					.Hit = record.Hit.has_value() ? &*record.Hit : nullptr,
					.Drew = record.Drew,
				};
			};
			{
				const std::lock_guard window(state.WindowGuard);
				RecordHistory(state, record);
				state.HistorySpansDropped += record.OwnerDropped;
				if (state.Folding) {
					AccumulateFoldedStacks(record.Spans, state.Folded);
					state.FoldedFrameCount++;
				}
				// Every frame passes here, so a rule sees the one bad frame a
				// panel sampling four times a second would miss.
				if (!state.Triggers.empty() && !state.Latched) {
					EvaluateTriggers(state, record);
				}
				if (state.RecentKept) state.Recent.Add(describe());
			}
			const std::lock_guard sink(state.SinkGuard);
			if (state.Sink) state.Sink(describe());
			if (state.Reader) state.Reader(describe());
		}

		void AnalyseFrames(State &state) {
			NameThread("frame analysis");
			Pipeline &pipe = state.Pipe;
			std::unique_lock lock(pipe.Guard);
			for (;;) {
				pipe.Wake.wait(lock, [&] { return pipe.Stop || !pipe.Pending.empty(); });
				if (pipe.Pending.empty()) return;
				std::unique_ptr<FrameRecord> record = std::move(pipe.Pending.front());
				pipe.Pending.pop_front();
				pipe.Busy = true;
				lock.unlock();
				Finish(state, *record);
				lock.lock();
				pipe.Done.push_back(std::move(record));
				pipe.Busy = false;
				pipe.Settled.notify_all();
			}
		}

		// `Guard` is held.
		void Publish(State &state, std::unique_ptr<FrameRecord> record) {
			if (record->Hit.has_value()) state.Hit = record->Hit;
			Recycle(state.Pipe, std::exchange(state.Published, std::move(record)));
		}

		// Publishes the newest analysed frame. One a rule fired on is published
		// in its turn, so the reader sees that frame and not the one after.
		// `Guard` is held.
		void PublishDone(State &state) {
			Pipeline &pipe = state.Pipe;
			while (!pipe.Done.empty()) {
				std::unique_ptr<FrameRecord> record = std::move(pipe.Done.front());
				pipe.Done.pop_front();
				Publish(state, std::move(record));
				if (state.Published->Hit.has_value()) return;
			}
		}
	}

	void FrameGraph::SetBackgroundAnalysis(bool enabled) {
		State &state = Get();
		if (enabled == state.Pipe.Worker.joinable()) return;
		if (enabled) {
			state.Pipe.Worker = std::thread([&state] { AnalyseFrames(state); });
			return;
		}
		State::StopWorker(state);
		const std::lock_guard lock(state.Pipe.Guard);
		PublishDone(state);
	}

	void FrameGraph::SetSink(Sink sink) {
		State &state = Get();
		const std::lock_guard lock(state.SinkGuard);
		state.Sink = std::move(sink);
	}

	void SetFrameReader(FrameGraph::Sink reader) {
		State &state = Get();
		const std::lock_guard lock(state.SinkGuard);
		state.Reader = std::move(reader);
	}

	void FrameGraph::Flush() {
		State &state = Get();
		if (!state.Pipe.Worker.joinable()) return;
		std::unique_lock lock(state.Pipe.Guard);
		state.Pipe.Settled.wait(lock, [&] { return state.Pipe.Pending.empty() && !state.Pipe.Busy; });
		PublishDone(state);
	}

	size_t FrameGraph::SkippedFrames() {
		return Get().Skipped;
	}

	void FrameGraph::EndFrame(bool drew) {
		auto &state = Get();
		if (!state.Recording.load(std::memory_order_relaxed)) {
			return;
		}
		state.Recording.store(false, std::memory_order_relaxed);

		FrameRecord &record = *state.Building;
		record.EndNanoseconds = Clock::Nanoseconds();
		record.Drew = drew;
		const float total = MillisecondsBetween(record.StartNanoseconds, record.EndNanoseconds);

		// A scope still open at EndFrame is a missing destructor, or an early
		// return inside one. Closed against the frame boundary rather than
		// published with a zero duration, which would read as "free".
		for (const size_t index : record.Open) {
			FrameSpan &span = record.Spans[index];
			span.Milliseconds = total - span.StartMilliseconds;
		}
		record.Open.clear();
		record.Depth = 0;
		record.OffThreadDropped = state.OffThreadDroppedThisFrame.load(std::memory_order_relaxed);

		// Only when something was dropped, so a run whose report has no such
		// row is a run that lost no spans, rather than one nobody can tell
		// apart from a row of zeroes.
		if (record.Dropped() > 0) {
			Metrics::Count(FrameGraph::DROPPED_COUNTER, static_cast<double>(record.Dropped()));
		}

		Pipeline &pipe = state.Pipe;
		if (!pipe.Worker.joinable()) {
			Finish(state, record);
			const std::lock_guard lock(pipe.Guard);
			Publish(state, std::move(state.Building));
			return;
		}

		{
			const std::lock_guard lock(pipe.Guard);
			PublishDone(state);
			// The analysis cannot keep up. Losing this frame's reading costs the
			// frame nothing, and waiting for it would make the profiler the thing
			// being measured.
			if (pipe.Pending.size() >= MAXIMUM_PENDING_FRAMES) {
				state.Skipped++;
				return;
			}
			pipe.Pending.push_back(std::move(state.Building));
		}
		pipe.Wake.notify_one();
	}

	const std::vector<FrameSpan> &FrameGraph::Spans() {
		return Get().Published->Spans;
	}

	const std::vector<FrameCount> &FrameGraph::Counts() {
		return Get().Published->Counts;
	}

	float FrameGraph::FrameMilliseconds() {
		return Get().Published->Milliseconds;
	}

	float FrameGraph::UnmarkedMilliseconds() {
		return Get().Published->UnmarkedMilliseconds;
	}

	float FrameGraph::CategoryMilliseconds(ProfileCategory category) {
		if (category >= ProfileCategory::Count) {
			return 0.0f;
		}
		return Get().Published->Categories[static_cast<size_t>(category)];
	}

	float FrameGraph::OwnerMilliseconds(ProfileOwner owner) {
		if (owner >= ProfileOwner::Count) {
			return 0.0f;
		}
		return Get().Published->Owners[static_cast<size_t>(owner)];
	}

	size_t FrameGraph::Dropped() {
		return Get().Published->Dropped();
	}

	size_t FrameGraph::OffThreadDropped() {
		return Get().Published->OffThreadDropped;
	}

	size_t FrameGraph::OwnerDropped() {
		return Get().Published->OwnerDropped;
	}

	float FrameGraph::RecentMaximum(std::string_view name) {
		auto &state = Get();
		const std::lock_guard window(state.WindowGuard);

		auto found = state.HistoryNameIds.find(name);
		if (found == state.HistoryNameIds.end()) {
			return 0.0f;
		}

		float worst = 0.0f;
		for (float reading : state.RecentRings[found->second]) {
			worst = std::max(worst, reading);
		}
		return worst;
	}

	size_t FrameGraph::HistoryFrames() {
		State &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		return state.HistoryCount;
	}

	void FrameGraph::ResetHistory() {
		State &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		ClearHistory(state);
	}

	namespace {
		double WindowSeconds(const State &state) {
			if (state.HistoryCount < 2) {
				return 0.0;
			}
			const size_t last =
				(state.HistoryStart + state.HistoryCount - 1) % FrameGraph::MAXIMUM_HISTORY_FRAMES;
			return state.History[last].Seconds - state.History[state.HistoryStart].Seconds;
		}
	}

	double FrameGraph::HistorySeconds() {
		State &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		return WindowSeconds(state);
	}

	void FrameGraph::SetRecentKept(bool kept) {
		State &state = Get();
		// Only this thread writes it, so asking again every frame takes no lock.
		if (state.RecentKept == kept) return;
		// A frame handed over before this call is not part of the window.
		Flush();
		const std::lock_guard window(state.WindowGuard);
		state.RecentKept = kept;
		state.Recent.Clear();
	}

	FrameReading FrameGraph::ReadRecent(FrameStatistic statistic) {
		State &state = Get();
		const std::lock_guard window(state.WindowGuard);
		return state.Recent.Read(statistic);
	}

	FrameWindow FrameGraph::CopyRecent() {
		State &state = Get();
		const std::lock_guard window(state.WindowGuard);
		return state.Recent;
	}

	bool FrameGraph::IsOptimisedBuild() {
		return OptimisedBuild();
	}

	bool FrameGraph::WriteSnapshot(const std::filesystem::path &path) {
		auto &state = Get();
		Flush();
		const std::lock_guard window(state.WindowGuard);
		if (state.HistoryCount == 0) {
			return false;
		}

		std::ofstream out(path, std::ios::trunc);
		if (!out) {
			return false;
		}

		// Gathered by name id, in one pass over the window.
		std::vector<std::vector<float>> readings(state.HistoryNames.size());
		std::vector<float> frameMilliseconds;
		frameMilliseconds.reserve(state.HistoryCount);

		const double firstSeconds = state.History[state.HistoryStart].Seconds;
		for (size_t offset = 0; offset < state.HistoryCount; offset++) {
			const HistoryFrame &frame = state.History[(state.HistoryStart + offset) % MAXIMUM_HISTORY_FRAMES];
			frameMilliseconds.push_back(frame.Milliseconds);
			ForEachReading(state, frame, [&](const HistoryReading &reading) {
				readings[reading.Name].push_back(reading.Milliseconds);
			});
		}

		double frameTotal = 0.0;
		float frameWorst = 0.0f;
		for (float milliseconds : frameMilliseconds) {
			frameTotal += milliseconds;
			frameWorst = std::max(frameWorst, milliseconds);
		}

		// The waiting, gathered the same way the frame times were.
		std::vector<float> idleMilliseconds;
		idleMilliseconds.reserve(state.HistoryCount);
		double idleTotal = 0.0;
		for (size_t index = 0; index < state.HistoryCount; index++) {
			const float waited =
				state.History[(state.HistoryStart + index) % MAXIMUM_HISTORY_FRAMES].IdleMilliseconds;
			idleMilliseconds.push_back(waited);
			idleTotal += waited;
		}

		char line[512];
		out << "atomic frame graph snapshot\n";

		// **Said first, because every number below it is wrong without it.**
		// The `dev` preset compiles the engine at `-O0` while the vendored code
		// keeps `-O2`, which is the right trade for a build you iterate on and
		// the wrong one to read a profile from. Measured on one scene, the same
		// display, the same frame, `dev` against `release`: `convert instances`
		// 11.99 ms against 0.179, `graph.light-bounds` 10.18 against 0.120,
		// `sync rendered` 26.5 against 0.74. Between thirty and eighty times,
		// span by span.
		//
		// A reader without this line sees a plausible-looking frame and spends a
		// day optimising the compiler's missing inliner. The panel already warns
		// about forced serial compute for exactly this reason and this is the
		// larger of the two.
		if (!OptimisedBuild()) {
			out << "WARNING  this build is unoptimised - every figure below is "
				   "tens of times its shipped cost\n";
		}
		std::snprintf(
			line,
			sizeof(line),
			"window   %zu frames over %.3f s (bounds: %.1f s, %zu frames)\n",
			state.HistoryCount,
			WindowSeconds(state),
			HISTORY_SECONDS,
			MAXIMUM_HISTORY_FRAMES
		);
		out << line;

		// Frame order is used again for the worst-frame list, so this is the one
		// percentile copy. Sorting it once serves both ranks.
		std::vector<float> percentileScratch = frameMilliseconds;
		std::sort(percentileScratch.begin(), percentileScratch.end());
		const float p99 = Percentile(percentileScratch, 0.99);
		const float p50 = Percentile(percentileScratch, 0.50);
		std::snprintf(
			line,
			sizeof(line),
			"frame ms mean %.3f  max %.3f  p99 %.3f  p50 %.3f\n",
			frameTotal / static_cast<double>(state.HistoryCount),
			frameWorst,
			p99,
			p50
		);
		out << line;

		// **Beside the frame total, because the span table below cannot say
		// this.** Every span reading there is *busy* time, and an `Idle` span's
		// busy time is zero by construction - so a sixteen-millisecond frame
		// that was all vsync wait and one that was all work show the same rows.
		// Reading the table and finding nothing that adds up to the frame is the
		// correct outcome, and this is the line that says why.
		std::sort(idleMilliseconds.begin(), idleMilliseconds.end());
		std::snprintf(
			line,
			sizeof(line),
			"idle ms  mean %.3f  p99 %.3f  p50 %.3f   (waiting; the span rows below are busy time)\n",
			state.HistoryCount == 0 ? 0.0 : idleTotal / static_cast<double>(state.HistoryCount),
			Percentile(idleMilliseconds, 0.99),
			Percentile(idleMilliseconds, 0.50)
		);
		out << line;

		if (state.HistoryNamesDropped > 0) {
			std::snprintf(
				line,
				sizeof(line),
				"WARNING  %zu span names past the %zu tracked were not recorded\n",
				state.HistoryNamesDropped,
				MAXIMUM_HISTORY_NAMES
			);
			out << line;
		}
		// A frame that ran out of span budget lost the spans after it, and its
		// parents' time then reads as unaccounted. Said here so a truncated
		// window does not look complete.
		if (state.HistorySpansDropped > 0) {
			std::snprintf(
				line,
				sizeof(line),
				"WARNING  %zu spans were dropped on the recording thread (past %zu spans or %u deep)\n",
				state.HistorySpansDropped,
				MAXIMUM_SPANS,
				MAXIMUM_DEPTH
			);
			out << line;
		}

		// Every number below is that span's worst single reading in a frame,
		// the same quantity the panel's RMAX column shows. Not a per-frame
		// total: a span that opens once per camera would otherwise read as the
		// sum of six cameras and not compare with anything else here.
		out << "\nper span, worst reading in a frame. sorted by max.\n";
		std::snprintf(
			line, sizeof(line), "%-34s %7s %8s %8s %8s %8s\n", "span", "frames", "mean", "p50", "p99", "max"
		);
		out << line;

		std::vector<uint32_t> order;
		for (uint32_t id = 0; id < static_cast<uint32_t>(readings.size()); id++) {
			if (!readings[id].empty()) {
				order.push_back(id);
			}
		}
		std::sort(order.begin(), order.end(), [&readings](uint32_t left, uint32_t right) {
			return *std::max_element(readings[left].begin(), readings[left].end()) >
				   *std::max_element(readings[right].begin(), readings[right].end());
		});

		for (uint32_t id : order) {
			std::vector<float> &span = readings[id];
			double total = 0.0;
			float worst = 0.0f;
			for (float milliseconds : span) {
				total += milliseconds;
				worst = std::max(worst, milliseconds);
			}
			std::sort(span.begin(), span.end());
			const float spanP50 = Percentile(span, 0.50);
			const float spanP99 = Percentile(span, 0.99);
			std::snprintf(
				line,
				sizeof(line),
				"%-34s %7zu %8.3f %8.3f %8.3f %8.3f\n",
				state.HistoryNames[id].c_str(),
				span.size(),
				total / static_cast<double>(span.size()),
				spanP50,
				spanP99,
				worst
			);
			out << line;
		}

		// The worst frames themselves. The summary says a span spikes; this says
		// whether it spikes alone or whether the whole frame went with it.
		std::vector<size_t> worstOrder(state.HistoryCount);
		for (size_t offset = 0; offset < state.HistoryCount; offset++) {
			worstOrder[offset] = offset;
		}
		std::sort(worstOrder.begin(), worstOrder.end(), [&frameMilliseconds](size_t left, size_t right) {
			return frameMilliseconds[left] > frameMilliseconds[right];
		});

		const size_t listed = std::min(WORST_FRAMES, state.HistoryCount);
		std::snprintf(line, sizeof(line), "\nworst %zu frames, and the biggest spans in each\n", listed);
		out << line;

		for (size_t rank = 0; rank < listed; rank++) {
			const HistoryFrame &frame =
				state.History[(state.HistoryStart + worstOrder[rank]) % MAXIMUM_HISTORY_FRAMES];

			std::snprintf(
				line, sizeof(line), "  +%8.4f s  %8.3f ms ", frame.Seconds - firstSeconds, frame.Milliseconds
			);
			out << line;

			std::vector<HistoryReading> spans;
			spans.reserve(frame.ReadingCount);
			ForEachReading(state, frame, [&](const HistoryReading &reading) { spans.push_back(reading); });
			std::sort(
				spans.begin(), spans.end(), [](const HistoryReading &left, const HistoryReading &right) {
					return left.Milliseconds > right.Milliseconds;
				}
			);

			for (size_t index = 0; index < spans.size() && index < WORST_FRAME_SPANS; index++) {
				std::snprintf(
					line,
					sizeof(line),
					" %s %.3f",
					state.HistoryNames[spans[index].Name].c_str(),
					spans[index].Milliseconds
				);
				out << line;
			}
			out << "\n";
		}

		return out.good();
	}

	// --- scopes ----------------------------------------------------------------

	// Shared by every way of adding a span. Returns the index of the span it
	// opened, or a sentinel; the depth moves either way, so the matching Pop
	// stays balanced.
	size_t FrameGraph::Push(std::string_view name, ProfileCategory category, ProfileOwner owner) {
		FrameRecord *record = Recorder();
		if (record == nullptr) {
			return NOT_RECORDING;
		}

		// Deeper than the budget, or out of buffer. The depth still has to move
		// so the matching close moves it back - otherwise every sibling after a
		// dropped span is recorded one level too deep.
		if (record->Depth >= MAXIMUM_DEPTH || record->Spans.size() >= MAXIMUM_SPANS) {
			record->OwnerDropped++;
			if (record->DroppedSince == 0) {
				record->DroppedSince = Clock::Nanoseconds();
				record->DroppedDepth = record->Depth;
			}
			record->Depth++;
			return DEPTH_ONLY;
		}

		// Only recorded spans are on the stack, and a span is skipped only when
		// its parent was, so the top of the stack is this one's parent.
		const uint32_t parent = record->Open.empty() ? NO_PARENT : static_cast<uint32_t>(record->Open.back());
		const size_t index = record->Spans.size();
		record->Spans.push_back(
			FrameSpan{
				.Name = name,
				.Depth = record->Depth,
				.Parent = parent,
				.StartMilliseconds = MillisecondsBetween(record->StartNanoseconds, Clock::Nanoseconds()),
				.Category = category,
				.Owner = owner,
			}
		);
		record->Open.push_back(index);
		record->Depth++;
		return index;
	}

	void FrameGraph::Pop(size_t index) {
		if (index == NOT_RECORDING) {
			return;
		}
		FrameRecord *record = Recorder();
		if (record == nullptr) {
			return;
		}
		// Before the DEPTH_ONLY return, not after. A scope past the budget still
		// moved the depth, so its close has to move it back.
		if (record->Depth > 0) {
			record->Depth--;
		}
		if (index == DEPTH_ONLY && record->DroppedSince != 0 && record->Depth == record->DroppedDepth) {
			if (!record->Open.empty()) {
				record->Spans[record->Open.back()].DroppedMilliseconds +=
					MillisecondsBetween(record->DroppedSince, Clock::Nanoseconds());
			}
			record->DroppedSince = 0;
		}

		// Closed out of order is possible only by constructing a scope on the
		// heap - made hard on purpose by the deleted copy and move.
		if (index == DEPTH_ONLY || record->Open.empty() || record->Open.back() != index) {
			return;
		}

		FrameSpan &span = record->Spans[index];
		span.Milliseconds =
			MillisecondsBetween(record->StartNanoseconds, Clock::Nanoseconds()) - span.StartMilliseconds;
		record->Open.pop_back();
		NoteCoreWait(*record, index);
	}

	namespace {
		constinit thread_local ProfileCategory threadSystem = ProfileCategory::Engine;

		// A scope keeps the system its thread worked for before it in the top byte of its
		// index. A span's index and the two sentinels need 24 bits at most.
		constexpr unsigned SYSTEM_SHIFT = std::numeric_limits<size_t>::digits - 8;
		constexpr size_t INDEX_MASK = (size_t{1} << SYSTEM_SHIFT) - 1;
		static_assert(FrameGraph::MAXIMUM_SPANS < INDEX_MASK - 1);

		size_t EnterSystem(size_t index, std::string_view tag, ProfileCategory category) {
			const auto before = static_cast<size_t>(threadSystem);
			if (NamesSystem(category)) {
				threadSystem = category;
#if defined(MONO_HEAP_PROFILE)
				FileHeapTag(tag, category);
#else
				(void)tag;
#endif
			}
			return (index & INDEX_MASK) | before << SYSTEM_SHIFT;
		}

		// Gives back the index `Push` returned.
		size_t LeaveSystem(size_t kept) {
			threadSystem = static_cast<ProfileCategory>(kept >> SYSTEM_SHIFT);
			const size_t index = kept & INDEX_MASK;
			// The sentinels are the two highest numbers and lost their top byte.
			return index >= INDEX_MASK - 1 ? index | ~INDEX_MASK : index;
		}
	}

	ProfileCategory CurrentSystem() {
		return threadSystem;
	}

	FrameGraph::Scope::Scope(std::string_view name, ProfileCategory category, ProfileOwner owner) {
		Index = EnterSystem(Push(name, category, owner), name, category);
	}

	FrameGraph::Scope::~Scope() {
		Pop(LeaveSystem(Index));
	}

	FrameGraph::CopiedScope::CopiedScope(
		std::string_view fallback, std::string_view name, ProfileCategory category, ProfileOwner owner
	) {
		// An empty name is a caller that looked up nothing, because nothing was
		// listening when it decided to.
		const size_t index = Push(name.empty() ? fallback : name, category, owner);
		// Interned after the push, so a name is only copied for a span that exists.
		if (!name.empty() && index != NOT_RECORDING && index != DEPTH_ONLY) {
			FrameRecord &record = *Recorder();
			record.Spans[index].Name = Intern(record, name);
		}
		Index = EnterSystem(index, fallback, category);
	}

	FrameGraph::ReportedScope::ReportedScope(
		std::string_view name, ProfileCategory category, float milliseconds, ProfileOwner owner
	)
		: Milliseconds(milliseconds) {
		if (!(milliseconds >= 0.0f)) {
			if (FrameRecord *record = Recorder()) record->OwnerDropped++;
			return;
		}
		Index = Push(name, category, owner);
	}

	FrameGraph::ReportedScope::~ReportedScope() {
		Pop(Index);
		if (Index == NOT_RECORDING || Index == DEPTH_ONLY) {
			return;
		}
		if (FrameRecord *record = Recorder()) {
			ForgetCoreWait(*record, Index);
			FrameSpan &span = record->Spans[Index];
			span.Milliseconds = Milliseconds;
			span.Reported = true;
			span.Summary = true;
		}
	}

	void FrameGraph::Report(
		std::string_view name, ProfileCategory category, float milliseconds, ProfileOwner owner
	) {
		ReportNamed(name, {}, category, milliseconds, owner);
	}

	void FrameGraph::ReportNamed(
		std::string_view fallback,
		std::string_view name,
		ProfileCategory category,
		float milliseconds,
		ProfileOwner owner
	) {
		FrameRecord *record = Recorder();
		if (record == nullptr) {
			return;
		}

		// Ignored rather than clamped. A negative duration means the producer
		// measured wrongly - two clocks, or a start it never set - and folding
		// it to zero would put a plausible bar on the graph instead of a
		// missing one.
		if (!(milliseconds >= 0.0f) || record->Depth >= MAXIMUM_DEPTH ||
			record->Spans.size() >= MAXIMUM_SPANS) {
			record->OwnerDropped++;
			return;
		}

		// Opened and closed here, so it is a leaf under whatever is currently
		// open. The elapsed time this thread measured is the cost of the call;
		// the number worth showing is the one the producer reported.
		const size_t index = Push(name.empty() ? fallback : Intern(*record, name), category, owner);
		Pop(index);
		ForgetCoreWait(*record, index);
		FrameSpan &span = record->Spans[index];
		span.Milliseconds = milliseconds;
		span.Reported = true;
	}

	void FrameGraph::RecordNamed(
		std::string_view fallback,
		std::string_view name,
		ProfileCategory category,
		float milliseconds,
		ProfileOwner owner
	) {
		if (!RecordsOnThisThread()) {
			return;
		}
		FrameRecord &record = *Recorder();

		if (!(milliseconds >= 0.0f)) {
			record.OwnerDropped++;
			return;
		}
		// Inside a dropped scope the time is already on its way to the parent.
		const auto drop = [&record, milliseconds] {
			record.OwnerDropped++;
			if (record.DroppedSince == 0 && !record.Open.empty())
				record.Spans[record.Open.back()].DroppedMilliseconds += milliseconds;
		};
		if (record.Depth >= MAXIMUM_DEPTH) {
			drop();
			return;
		}

		// Past the budget a repeated name adds to its earlier span instead of
		// taking a new one, so per-call records cannot fill the buffer and drop
		// the scopes that open after them. The folded bar starts at its first
		// call and lasts as long as all of them.
		const bool folding = record.Spans.size() >= MAXIMUM_RECORDED_SPANS;
		if (folding) {
			if (FrameSpan *target = FoldTarget(record, name.empty() ? fallback : name, category)) {
				target->Milliseconds += milliseconds;
				return;
			}
		}
		if (record.Spans.size() >= MAXIMUM_SPANS) {
			drop();
			return;
		}

		const size_t index = Push(name.empty() ? fallback : Intern(record, name), category, owner);
		Pop(index);
		ForgetCoreWait(record, index);
		if (folding) {
			record.FoldTargets.push_back(index);
		}
		FrameSpan &span = record.Spans[index];
		span.Milliseconds = milliseconds;
		span.StartMilliseconds = std::max(0.0f, span.StartMilliseconds - milliseconds);
	}

	void FrameGraph::Count(std::string_view name, ProfileCategory category, double value) {
		if (!RecordsOnThisThread()) {
			return;
		}
		FrameRecord &record = *Recorder();
		if (record.Counts.size() >= MAXIMUM_COUNTS) {
			record.OwnerDropped++;
			return;
		}
		record.Counts.push_back({name, category, value});
	}

	// --- worker traces -----------------------------------------------------------

	FrameGraph::Trace::Trace() = default;

	FrameGraph::Trace::~Trace() {
		Clear();
	}

	FrameGraph::Trace::Trace(Trace &&other) noexcept = default;

	FrameGraph::Trace &FrameGraph::Trace::operator=(Trace &&other) noexcept {
		if (this != &other) {
			Clear();
			Data = std::move(other.Data);
		}
		return *this;
	}

	bool FrameGraph::Trace::IsEmpty() const {
		return Data == nullptr || (Data->Spans.empty() && Data->Counts.empty());
	}

	void FrameGraph::Trace::Clear() {
		if (Data == nullptr) return;
		State &state = Get();
		const std::lock_guard lock(state.Pipe.Guard);
		Recycle(state.Pipe, std::move(Data));
	}

	FrameGraph::TraceRecording::TraceRecording(Trace &trace) {
		State *state = publishedState.load(std::memory_order_acquire);
		// The frame's own thread already records, and a trace inside a trace
		// belongs to the outer one.
		if (state == nullptr || !state->Enabled.load(std::memory_order_relaxed) || RecordsOnThisThread()) {
			return;
		}
		if (trace.Data == nullptr) trace.Data = TakeRecord(state->Pipe);
		StartNanoseconds = Clock::Nanoseconds();
		if (trace.Data->Spans.empty()) trace.Data->StartNanoseconds = StartNanoseconds;
		tracing = trace.Data.get();
		if (coreWaitsRecorded.load(std::memory_order_relaxed)) tracing->CoreWaitSeen = CoreWaitNanoseconds();
		Active = true;
	}

	FrameGraph::TraceRecording::~TraceRecording() {
		if (!Active) return;
		// Here, because the frame that takes the trace knows its spans by other numbers.
		PlaceCoreWaits(*tracing);
		tracing->CoreWaits.clear();
		tracing = nullptr;
		tracedNanoseconds += Clock::Nanoseconds() - StartNanoseconds;
	}

	uint64_t FrameGraph::TracedNanoseconds() {
		return tracedNanoseconds;
	}

	void FrameGraph::Splice(Trace &trace) {
		if (trace.Data == nullptr) return;
		if (!RecordsOnThisThread()) {
			trace.Clear();
			return;
		}
		FrameRecord &record = *Recorder();
		FrameRecord &part = *trace.Data;
		const uint32_t parent = record.Open.empty() ? NO_PARENT : static_cast<uint32_t>(record.Open.back());
		const size_t base = record.Spans.size();
		const size_t room = MAXIMUM_SPANS - std::min(base, MAXIMUM_SPANS);

		// Spans too deep here leave with everything under them, so every index
		// kept has a kept parent.
		std::vector<uint32_t> placed(part.Spans.size(), NO_PARENT);
		for (size_t index = 0; index < part.Spans.size(); index++) {
			FrameSpan span = part.Spans[index];
			const bool root = span.Parent >= index;
			const uint32_t at = root ? parent : placed[span.Parent];
			if (record.Spans.size() - base >= room || span.Depth + record.Depth >= MAXIMUM_DEPTH ||
				(!root && at == NO_PARENT)) {
				record.OwnerDropped++;
				if (!root && at != NO_PARENT && CountsInParent(span, part.Spans[span.Parent]))
					record.Spans[at].DroppedMilliseconds += span.Milliseconds;
				continue;
			}
			// Asked before both spans are marked reported, which would lose that
			// this one had already come from a third thread.
			if (root ? span.Reported : !CountsInParent(span, part.Spans[span.Parent])) span.Concurrent = true;
			if (!root) record.Spans[at].Summary = true;
			span.Parent = at;
			span.Depth += record.Depth;
			span.Reported = true;
			placed[index] = static_cast<uint32_t>(record.Spans.size());
			record.Spans.push_back(span);
		}
		record.Counts.insert(record.Counts.end(), part.Counts.begin(), part.Counts.end());
		record.OwnerDropped += part.OwnerDropped;
		// Kept whole rather than emptied, because the spans view its names.
		record.Spliced.push_back(std::move(trace.Data));
	}

	// --- worker lanes ------------------------------------------------------------

	namespace {
		// Lanes past the last name share it. No pool here pins that many workers.
		constexpr unsigned LANE_NAMES = 256;

		std::string_view LaneName(unsigned worker) {
			static const std::vector<std::string> names = [] {
				std::vector<std::string> made;
				made.reserve(LANE_NAMES);
				for (unsigned index = 0; index < LANE_NAMES; index++)
					made.push_back(std::string(WORKER_LANE_SPAN) + std::to_string(index));
				return made;
			}();
			return names[std::min(worker, LANE_NAMES - 1)];
		}
	}

	void SpliceLane(unsigned worker, uint64_t started, uint64_t ended, FrameGraph::Trace &trace) {
		if (!FrameGraph::RecordsOnThisThread()) {
			trace.Clear();
			return;
		}
		FrameRecord &record = *Recorder();
		const size_t lane = record.Spans.size();
		{
			const FrameGraph::ReportedScope scope(
				LaneName(worker), ProfileCategory::Engine, MillisecondsBetween(started, ended)
			);
			FrameGraph::Splice(trace);
		}
		// The trace counts from its own start, which is the lane's.
		const float from = MillisecondsBetween(record.StartNanoseconds, started);
		for (size_t index = lane; index < record.Spans.size(); index++) {
			FrameSpan &span = record.Spans[index];
			span.StartMilliseconds = index == lane ? from : from + span.StartMilliseconds;
		}
	}
}
