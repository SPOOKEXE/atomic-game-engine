#include "OccupancyInternal.hpp"
#include "ThreadAffinity.hpp"
#include "WorkerPool.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/ThreadName.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Occupancy.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace engine::parallel {

	namespace {
		struct Pool;

		// What one worker did of a `ForWorkers`, for its lane of the frame graph.
		struct AssignedReading {
			uint64_t Started = 0;
			uint64_t Ended = 0;
			bool Entered = false;
			bool TookTask = false;
			// The caller did this lane's work, so the frame has it already.
			bool OnCaller = false;
			core::FrameGraph::Trace Trace;
		};

		// One dispatch. `Pool::Slot` is the batch workers are named for; a nested
		// or competing dispatch takes one from `Pool::Spare` and opens it to
		// whichever workers are idle.
		//
		// What every range writes sits on a line of its own, away from what every
		// range reads.
		struct Batch {
			Pool *Owner = nullptr;
			const std::function<void(size_t, size_t)> *Body = nullptr;
			const unsigned *AssignedWorkers = nullptr;
			bool CaptureAssigned = false;
			size_t Count = 0;
			size_t Grain = 0;
			alignas(64) std::atomic<size_t> Next{0};

			// Count ranges, not workers, so the join tracks completed work.
			std::atomic<size_t> Outstanding{0};

			alignas(64) std::mutex FailureGuard;
			std::exception_ptr Failure;

			// Aggregated before the final range releases the join.
			std::atomic<uint64_t> BusyNanoseconds{0};
			std::atomic<uint32_t> Participants{0};

			// The heap tag the dispatcher had open.
			uint32_t HeapTag = 0;

			// What each thread did, when `engine.jobs.occupancy` asks.
			bool Watched = false;
			occupancy::Reading Watch;

			// Idle workers draining this batch without having been named for it.
			std::atomic<uint32_t> Helpers{0};
			Batch *NextOpen = nullptr;
			bool Linked = false;
		};

		// One worker's private wake word, on its own cache line so a wake
		// touches nothing another worker is spinning on.
		//
		// `Asleep` and `Wake` are accessed sequentially consistently on both
		// sides, which makes the check a Dekker handshake: either the worker
		// sees its new `Wake` before it blocks, or the waker sees it asleep and
		// rings its band.
		//
		// `Wake` holds the generation of the last batch that named the worker,
		// which counts in fours, and two flags. `NAMED` stands from when a
		// dispatcher names it until it takes the batch up, or until the dispatcher
		// runs out of ranges and takes the name back: a worker that is slow to
		// wake is then not waited for. `BUSY` stands while it runs a batch or side
		// work, and a dispatcher skips it rather than wait out a long task.
		struct alignas(64) WorkerSlot {
			std::atomic<uint32_t> Wake{0};
			std::atomic<bool> Asleep{false};
		};

		constexpr uint32_t BUSY = 1;
		constexpr uint32_t NAMED = 2;

		// Where a band of workers sleeps. Waking sleepers one futex call at a
		// time costs the dispatching thread a syscall per worker, which over a
		// full pool was several times the whole handover; one ring per band
		// wakes them together. A ring also wakes the band's workers that have
		// no task, and they go straight back to sleep.
		struct alignas(64) SleepBand {
			std::atomic<uint32_t> Bell{0};
		};

		constexpr unsigned BAND_WIDTH = 8;

		// Workers pinned to distinct physical cores spin on their wake word for
		// this long before sleeping. A frame runs its parallel loops back to
		// back, and a spinning worker takes the next batch in well under a
		// microsecond where a sleeping one costs a futex wake and, on a busy
		// machine, a wait for the scheduler. Only the pinned prefix spins: it is
		// what narrow dispatches and every `ForWorkers` lane use, and a whole
		// pool spinning across hyperthread siblings burns its scheduler share
		// and is then preempted holding a range.
		constexpr uint64_t SPIN_NANOSECONDS = 30'000;

		// How long `ForWorkers` waits for a named worker to leave side work before
		// it does that lane itself. Enough for one that has finished helping and
		// is on its way out, and nothing against a world tick.
		constexpr uint64_t LANE_PATIENCE_NANOSECONDS = 5'000;

		void CpuRelax() {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
			_mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
			__asm__ __volatile__("yield");
#endif
		}

		// Ring every band that `touched` marks.
		void Ring(SleepBand *bands, const std::vector<uint8_t> &touched) {
			for (size_t index = 0; index < touched.size(); index++) {
				if (touched[index] != 0) {
					bands[index].Bell.fetch_add(1, std::memory_order_seq_cst);
					bands[index].Bell.notify_all();
				}
			}
		}

		thread_local BatchTiming LastTiming;

		// Whether a `Jobs::Itemised` is alive on this thread.
		thread_local bool itemised = false;

		// Process-wide so profiling cannot be bypassed by worker threads.
		std::atomic<bool> Forced{false};

		BatchTiming Inline(uint64_t nanoseconds) {
			const auto milliseconds = static_cast<float>(static_cast<double>(nanoseconds) / 1e6);
			return BatchTiming{milliseconds, milliseconds, 1};
		}

		struct Pool {
			Pool() {
				Slot.Owner = this;
			}
			~Pool();

			std::vector<std::thread> Workers;
			std::vector<platform::Processor> WorkerProcessors;
			std::vector<uint8_t> WorkerPinned;
			std::vector<AssignedReading> AssignedReadings;

			// Guards startup, shutdown and the worker-count queries. The
			// dispatch path never takes it: a batch is handed over through
			// each worker's `WorkerSlot` and joined on atomics.
			std::mutex Guard;
			std::condition_variable ReadyCondition;

			std::unique_ptr<WorkerSlot[]> Slots;
			std::unique_ptr<SleepBand[]> Bands;

			// Which bands the batch being published woke a worker in.
			std::vector<uint8_t> Touched;

			// Identity order for `For`, and the distinct named workers for
			// `ForWorkers`. Written only by the thread holding `Claimed`.
			std::vector<unsigned> Identity;
			std::vector<unsigned> Named;
			std::vector<uint8_t> NamedSeen;

			// Named workers that were inside a task, whose assigned work the
			// dispatcher does itself.
			std::vector<unsigned> Missed;

			// Pool-owned because workers may outlive the range-counted join.
			Batch Slot;

			// Workers woken for the current batch that have not yet left it.
			// Set by the dispatcher before the first wake, so the slot cannot
			// be rewritten while any woken worker still reads it.
			std::atomic<uint32_t> Inside{0};

			// Claiming prevents concurrent callers from sharing the slot.
			std::atomic<bool> Claimed{false};

			// Batches any idle worker may join, oldest first. `Spare` recycles
			// their storage, because a helper's last notify may land after the
			// dispatcher has returned.
			std::mutex OpenGuard;
			Batch *Open = nullptr;
			std::vector<std::unique_ptr<Batch>> Owned;
			std::vector<Batch *> Spare;

			// Workers inside side work.
			std::atomic<uint32_t> SideBusy{0};

			// Only workers from this index up run background tasks.
			unsigned BackgroundFrom = 0;

			// Read without the guard on dispatch; written only by Start and Stop,
			// which must not race a dispatch.
			std::atomic<unsigned> Size{0};

			// The pinned prefix, which spins before sleeping. Zero until Start
			// has counted it.
			std::atomic<unsigned> Spinners{0};

			Batch *Current = nullptr;
			uint32_t Generation = 0;
			unsigned Ready = 0;
			unsigned PinnedWorkers = 0;
			std::atomic<bool> Stopping{false};
		};

		struct PoolStorage {
			std::mutex Guard;
			std::unique_ptr<Pool> Active;
			// `Active`, readable without the guard. A dispatch must not race
			// `Stop`, so what it reads here stays alive for the dispatch.
			std::atomic<Pool *> Published{nullptr};
		};

		PoolStorage &Storage() {
			static PoolStorage storage;
			return storage;
		}

		Pool &CreatePool() {
			PoolStorage &storage = Storage();
			std::lock_guard lock(storage.Guard);
			if (storage.Active == nullptr) {
				storage.Active = std::make_unique<Pool>();
				storage.Published.store(storage.Active.get(), std::memory_order_release);
			}
			return *storage.Active;
		}

		Pool *ExistingPool() {
			return Storage().Published.load(std::memory_order_acquire);
		}

		constexpr size_t NO_RANGE = static_cast<size_t>(-1);

		void RunBody(Batch &batch, size_t begin, uint64_t &busy, occupancy::Share &share) {
			const size_t end = std::min(begin + batch.Grain, batch.Count);

			const uint64_t ran = batch.Watched ? ThreadCpuNanoseconds() : 0;
			const uint64_t started = core::Clock::Nanoseconds();
			try {
				(*batch.Body)(begin, end);
			} catch (...) {
				std::lock_guard lock(batch.FailureGuard);
				if (!batch.Failure) {
					batch.Failure = std::current_exception();
				}
			}
			const uint64_t ended = core::Clock::Nanoseconds();
			busy += ended - started;
			if (batch.Watched) share.Add(started, ended, ThreadCpuNanoseconds() - ran);
		}

		// A failed range still retires so the join cannot hang.
		void Retire(Batch &batch, size_t ranges = 1) {
			if (batch.Outstanding.fetch_sub(ranges, std::memory_order_acq_rel) == ranges) {
				batch.Outstanding.notify_all();
			}
		}

		// Block until `value` reads zero. The atomic wait spins briefly before
		// it sleeps, which is what a short join wants.
		template <class T> void WaitZero(const std::atomic<T> &value) {
			for (T seen = value.load(std::memory_order_acquire); seen != 0;
				 seen = value.load(std::memory_order_acquire)) {
				value.wait(seen, std::memory_order_acquire);
			}
		}

		// Publish a filled batch to at most `wanted` of the listed workers and
		// return how many took it. Workers inside a task are skipped, and listed
		// in `missed` when the caller has to do their share. The dispatching
		// thread signals each one directly: a spinning worker costs one atomic
		// exchange, and a chain of workers waking each other stalls behind
		// whichever link the scheduler preempts.
		unsigned Publish(
			Pool &pool,
			Batch &batch,
			const unsigned *workers,
			unsigned count,
			unsigned wanted,
			std::vector<unsigned> *missed = nullptr
		) {
			const uint32_t generation = pool.Generation += 4;
			pool.Current = &batch;
			pool.Inside.store(wanted, std::memory_order_relaxed);
			std::fill(pool.Touched.begin(), pool.Touched.end(), uint8_t{0});
			unsigned named = 0;
			for (unsigned at = 0; at < count && named < wanted; at++) {
				WorkerSlot &slot = pool.Slots[workers[at]];
				uint32_t idle = slot.Wake.load(std::memory_order_relaxed);
				if ((idle & BUSY) != 0 && missed != nullptr) {
					const uint64_t until = core::Clock::Nanoseconds() + LANE_PATIENCE_NANOSECONDS;
					while ((idle & BUSY) != 0 && core::Clock::Nanoseconds() < until) {
						CpuRelax();
						idle = slot.Wake.load(std::memory_order_relaxed);
					}
				}
				if ((idle & BUSY) != 0 ||
					!slot.Wake.compare_exchange_strong(idle, generation | NAMED, std::memory_order_seq_cst)) {
					if (missed != nullptr) missed->push_back(workers[at]);
					continue;
				}
				named++;
				if (slot.Asleep.load(std::memory_order_seq_cst)) {
					pool.Touched[workers[at] / BAND_WIDTH] = 1;
				}
			}
			if (named < wanted &&
				pool.Inside.fetch_sub(wanted - named, std::memory_order_acq_rel) == wanted - named) {
				pool.Inside.notify_all();
			}
			Ring(pool.Bands.get(), pool.Touched);
			return named;
		}

		// Let go of every worker the current batch named that has not taken it up.
		// Only for a batch with no range left: what those workers would do is find
		// that out, and the next dispatch would wait for the last of them to wake.
		void Unname(Pool &pool) {
			const unsigned size = pool.Size.load(std::memory_order_relaxed);
			uint32_t released = 0;
			for (unsigned worker = 0; worker < size; worker++) {
				uint32_t named = pool.Generation | NAMED;
				std::atomic<uint32_t> &wake = pool.Slots[worker].Wake;
				if (wake.load(std::memory_order_relaxed) == named &&
					wake.compare_exchange_strong(named, pool.Generation, std::memory_order_seq_cst))
					released++;
			}
			// Nobody else waits on this count.
			if (released != 0) pool.Inside.fetch_sub(released, std::memory_order_acq_rel);
		}

		// Hold one range until participant totals are published.
		// Returns how long the bodies it ran took.
		uint64_t Drain(Batch &batch, size_t first = NO_RANGE) {
			uint64_t busy = 0;
			occupancy::Share share;
			bool took = false;
			size_t pending = NO_RANGE;
			size_t begin = first;

			for (;;) {
				if (begin == NO_RANGE) {
					begin = batch.Next.fetch_add(batch.Grain, std::memory_order_relaxed);
					if (begin >= batch.Count) {
						break;
					}
				}

				if (pending != NO_RANGE) {
					Retire(batch);
				}

				RunBody(batch, begin, busy, share);
				took = true;
				pending = begin;
				begin = NO_RANGE;
			}

			if (took) {
				if (batch.Watched) batch.Watch.Add(share);
				batch.BusyNanoseconds.fetch_add(busy, std::memory_order_relaxed);
				batch.Participants.fetch_add(1, std::memory_order_relaxed);
			}

			if (pending != NO_RANGE) {
				Retire(batch);
			}
			return busy;
		}

		void DrainAssigned(Batch &batch, unsigned workerIndex) {
			AssignedReading *const reading =
				batch.CaptureAssigned ? &batch.Owner->AssignedReadings[workerIndex] : nullptr;
			std::optional<core::FrameGraph::TraceRecording> recording;
			if (reading != nullptr) {
				reading->OnCaller = core::FrameGraph::RecordsOnThisThread();
				reading->Started = core::Clock::Nanoseconds();
				recording.emplace(reading->Trace);
			}
			uint64_t busy = 0;
			occupancy::Share share;
			size_t ran = 0;

			for (size_t index = 0; index < batch.Count; index++) {
				if (batch.AssignedWorkers[index] != workerIndex) {
					continue;
				}
				RunBody(batch, index, busy, share);
				ran++;
			}

			// The whole lane retires at once, after its timing is published: the
			// caller cannot observe the join before every worker has contributed,
			// and lanes do not contend on the join once per task.
			if (ran > 0) {
				if (batch.Watched) batch.Watch.Add(share);
				batch.BusyNanoseconds.fetch_add(busy, std::memory_order_relaxed);
				batch.Participants.fetch_add(1, std::memory_order_relaxed);
				Retire(batch, ran);
			}
			if (reading != nullptr) {
				// Published before Inside retires, including workers that found no assigned task.
				recording.reset();
				reading->Ended = core::Clock::Nanoseconds();
				reading->Entered = true;
				reading->TookTask = ran > 0;
			}
		}

		// A worker's share of a batch, with what its ranges allocate filed where
		// the dispatcher's own ranges are.
		void DrainAsWorker(Batch &batch, unsigned workerIndex) {
			const core::HeapProfile::AdoptedScope dispatcher(batch.HeapTag);
			if (batch.AssignedWorkers == nullptr) {
				ENGINE_HEAP_SCOPE("jobs.drain");
				Drain(batch);
			} else {
				DrainAssigned(batch, workerIndex);
			}
		}

		// Workers that neither the current batch nor a task holds.
		unsigned IdleWorkers(const Pool &pool) {
			const uint32_t held =
				pool.Inside.load(std::memory_order_relaxed) + pool.SideBusy.load(std::memory_order_relaxed);
			const unsigned size = pool.Size.load(std::memory_order_relaxed);
			return size > held ? size - held : 0;
		}

		// Wake up to `count` sleeping workers, one ring each. Any worker can take
		// this work, so a ring that wakes a band neighbour instead is as good.
		void WakeSleepers(Pool &pool, unsigned count) {
			const unsigned size = pool.Size.load(std::memory_order_relaxed);
			for (unsigned worker = 0; worker < size && count > 0; worker++) {
				if (pool.Slots[worker].Asleep.load(std::memory_order_seq_cst)) {
					SleepBand &band = pool.Bands[worker / BAND_WIDTH];
					band.Bell.fetch_add(1, std::memory_order_seq_cst);
					band.Bell.notify_one();
					count--;
				}
			}
		}

		// Wake the whole band of one sleeping worker that runs background tasks.
		// A band also holds workers that do not, and a ring for one sleeper
		// could reach only one of those.
		void WakeBackgroundSleeper(Pool &pool) {
			const unsigned size = pool.Size.load(std::memory_order_relaxed);
			for (unsigned worker = pool.BackgroundFrom; worker < size; worker++) {
				if (pool.Slots[worker].Asleep.load(std::memory_order_seq_cst)) {
					SleepBand &band = pool.Bands[worker / BAND_WIDTH];
					band.Bell.fetch_add(1, std::memory_order_seq_cst);
					band.Bell.notify_all();
					return;
				}
			}
		}

		// Let any worker that runs out of other work join `batch`.
		void OpenBatch(Pool &pool, Batch &batch) {
			std::lock_guard lock(pool.OpenGuard);
			Batch **tail = &pool.Open;
			while (*tail != nullptr) {
				tail = &(*tail)->NextOpen;
			}
			*tail = &batch;
			batch.NextOpen = nullptr;
			batch.Linked = true;
			pool::Side().Batches.fetch_add(1, std::memory_order_seq_cst);
		}

		// Under `OpenGuard`.
		void Unlink(Pool &pool, Batch &batch) {
			for (Batch **at = &pool.Open; *at != nullptr; at = &(*at)->NextOpen) {
				if (*at == &batch) {
					*at = batch.NextOpen;
					break;
				}
			}
			batch.Linked = false;
			pool::Side().Batches.fetch_sub(1, std::memory_order_seq_cst);
		}

		// Stop admitting helpers and wait for the ones inside to leave.
		void CloseBatch(Pool &pool, Batch &batch) {
			{
				std::lock_guard lock(pool.OpenGuard);
				if (batch.Linked) Unlink(pool, batch);
			}
			WaitZero(batch.Helpers);
		}

		// Join the oldest open batch with ranges left.
		bool HelpOpenBatch(Pool &pool, unsigned workerIndex) {
			Batch *joined = nullptr;
			{
				std::lock_guard lock(pool.OpenGuard);
				while (pool.Open != nullptr) {
					Batch &oldest = *pool.Open;
					if (oldest.Next.load(std::memory_order_relaxed) < oldest.Count) {
						oldest.Helpers.fetch_add(1, std::memory_order_relaxed);
						joined = &oldest;
						break;
					}
					// Every range is taken, so nobody else needs to look at it.
					Unlink(pool, oldest);
				}
			}
			if (joined == nullptr) return false;
			DrainAsWorker(*joined, workerIndex);
			if (joined->Helpers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
				joined->Helpers.notify_all();
			}
			return true;
		}

		bool HasSideWork(bool background) {
			const pool::SideWork &side = pool::Side();
			if (side.Batches.load(std::memory_order_seq_cst) != 0) return true;
			const bool tasks = side.Frame.load(std::memory_order_seq_cst) != 0 ||
							   (background && (side.Background.load(std::memory_order_seq_cst) != 0 ||
											   side.UnwatchedPauses.load(std::memory_order_seq_cst) != 0));
			return tasks && !Forced.load(std::memory_order_relaxed);
		}

		// Block until a dispatcher names this worker, side work appears or the pool
		// stops, spinning first when this worker is a spinner.
		void AwaitWork(Pool &pool, WorkerSlot &slot, SleepBand &band, bool spins, bool background) {
			const auto found = [&] {
				return (slot.Wake.load(std::memory_order_seq_cst) & NAMED) != 0 || HasSideWork(background) ||
					   pool.Stopping.load(std::memory_order_seq_cst);
			};
			if (found()) {
				return;
			}

			if (spins) {
				const uint64_t until = core::Clock::Nanoseconds() + SPIN_NANOSECONDS;
				for (unsigned spin = 1;; spin++) {
					CpuRelax();
					if (found()) {
						return;
					}
					if ((spin & 63) == 0 && core::Clock::Nanoseconds() >= until) {
						break;
					}
				}
			}

			for (;;) {
				const uint32_t bell = band.Bell.load(std::memory_order_seq_cst);
				slot.Asleep.store(true, std::memory_order_seq_cst);
				bool awake = found();
				if (!awake) {
					band.Bell.wait(bell, std::memory_order_seq_cst);
					awake = found();
				}
				slot.Asleep.store(false, std::memory_order_relaxed);
				if (awake) {
					return;
				}
			}
		}

		void WorkerLoop(Pool &pool, unsigned workerIndex) {
			// What a worker allocates for itself. A range goes under the tag of
			// whoever dispatched it, see `DrainAsWorker`, and a task under its name.
			ENGINE_HEAP_SCOPE("jobs.worker");
			core::NameThread("worker " + std::to_string(workerIndex));

			const bool pinned = platform::PinCurrentThread(pool.WorkerProcessors[workerIndex]);
			{
				std::lock_guard lock(pool.Guard);
				pool.WorkerPinned[workerIndex] = pinned ? 1 : 0;
				pool.Ready++;
				pool.ReadyCondition.notify_one();
			}

			WorkerSlot &slot = pool.Slots[workerIndex];
			SleepBand &band = pool.Bands[workerIndex / BAND_WIDTH];
			const bool background = workerIndex >= pool.BackgroundFrom;
			for (;;) {
				const bool spins = workerIndex < pool.Spinners.load(std::memory_order_relaxed);
				AwaitWork(pool, slot, band, spins, background);
				if (pool.Stopping.load(std::memory_order_acquire)) {
					return;
				}

				// Fails when a dispatcher named this worker, or took the name back,
				// in between.
				uint32_t word = slot.Wake.load(std::memory_order_seq_cst);
				const uint32_t generation = word & ~NAMED;
				if (!slot.Wake.compare_exchange_strong(word, generation | BUSY, std::memory_order_seq_cst))
					continue;
				if ((word & NAMED) == 0) {
					pool.SideBusy.fetch_add(1, std::memory_order_relaxed);
					if (!HelpOpenBatch(pool, workerIndex)) {
						(void)pool::RunReadyTask(background, pool.Stopping);
					}
					pool.SideBusy.fetch_sub(1, std::memory_order_relaxed);
					slot.Wake.store(generation, std::memory_order_seq_cst);
					continue;
				}

				// Only a worker the dispatcher counted into `Inside` is named, and
				// a batch taken up is never taken back, so it is live until this
				// worker counts itself out.
				Batch &batch = *pool.Current;
				DrainAsWorker(batch, workerIndex);

				// Nameable again before it is out, because the next batch starts
				// once everybody is.
				slot.Wake.store(generation, std::memory_order_seq_cst);
				if (pool.Inside.fetch_sub(1, std::memory_order_acq_rel) == 1) {
					pool.Inside.notify_all();
				}
			}
		}

		void ShutdownPool(Pool &pool) {
			{
				std::lock_guard lock(pool.Guard);
				if (pool.Workers.empty()) {
					return;
				}
				pool.Stopping.store(true, std::memory_order_seq_cst);
			}
			pool::InterruptClockWatch();
			std::fill(pool.Touched.begin(), pool.Touched.end(), uint8_t{1});
			Ring(pool.Bands.get(), pool.Touched);

			for (std::thread &worker : pool.Workers) {
				worker.join();
			}

			std::lock_guard lock(pool.Guard);
			pool.Workers.clear();
			pool.WorkerProcessors.clear();
			pool.WorkerPinned.clear();
			pool.Ready = 0;
			pool.PinnedWorkers = 0;
			pool.Size.store(0, std::memory_order_relaxed);
		}

		Pool::~Pool() {
			ShutdownPool(*this);
		}

		void RunInline(size_t count, const std::function<void(size_t, size_t)> &body) {
			const uint64_t started = core::Clock::Nanoseconds();
			body(0, count);
			const uint64_t spent = core::Clock::Nanoseconds() - started;
			LastTiming = Inline(spent);
			if (occupancy::On()) occupancy::FileInline(body, spent);
		}

		void Fill(Batch &batch, const std::function<void(size_t, size_t)> &body, size_t count, size_t grain) {
			batch.Body = &body;
			batch.AssignedWorkers = nullptr;
			batch.Count = count;
			batch.Grain = grain;
			batch.Outstanding.store((count + grain - 1) / grain, std::memory_order_relaxed);
			batch.BusyNanoseconds.store(0, std::memory_order_relaxed);
			batch.Participants.store(0, std::memory_order_relaxed);
			batch.Failure = nullptr;
			batch.HeapTag = core::HeapProfile::Current();
			batch.Watched = occupancy::On();
			if (batch.Watched) batch.Watch.Reset();
		}

		// Record what a joined batch cost and hand back its failure.
		//
		// @param joined When the caller ran out of ranges and began to wait.
		std::exception_ptr Finish(Batch &batch, uint64_t dispatched, uint64_t joined) {
			const uint64_t ended = core::Clock::Nanoseconds();
			if (batch.Watched) batch.Watch.File(*batch.Body, ended - dispatched, ended - joined);
			LastTiming.BusyMilliseconds = static_cast<float>(
				static_cast<double>(batch.BusyNanoseconds.load(std::memory_order_relaxed)) / 1e6
			);
			LastTiming.WallMilliseconds = static_cast<float>(static_cast<double>(ended - dispatched) / 1e6);
			LastTiming.Participants = batch.Participants.load(std::memory_order_relaxed);
			return std::exchange(batch.Failure, nullptr);
		}

		// Puts the time of the threads that helped `caller` under the span that
		// dispatched, as work of its own kind.
		void ReportHelpers(const Batch &batch, uint64_t caller) {
			if (itemised || !core::FrameGraph::RecordsOnThisThread()) return;
			const uint64_t busy = batch.BusyNanoseconds.load(std::memory_order_relaxed);
			if (busy <= caller) return;
			core::FrameGraph::Report(
				"jobs.helpers",
				core::FrameGraph::OpenCategory(),
				static_cast<float>(static_cast<double>(busy - caller) / 1e6)
			);
		}

		// A `For` that found the pool claimed. Idle workers join it; with none
		// idle it runs inline, which costs two loads.
		void
		ForOpen(Pool &pool, size_t count, size_t grain, const std::function<void(size_t, size_t)> &body) {
			const unsigned idle = IdleWorkers(pool);
			if (idle == 0) {
				RunInline(count, body);
				return;
			}

			const uint64_t dispatched = core::Clock::Nanoseconds();
			Batch *batch = nullptr;
			{
				std::lock_guard lock(pool.OpenGuard);
				if (pool.Spare.empty()) {
					pool.Owned.push_back(std::make_unique<Batch>());
					pool.Spare.reserve(pool.Owned.size());
					batch = pool.Owned.back().get();
				} else {
					batch = pool.Spare.back();
					pool.Spare.pop_back();
				}
			}

			Fill(*batch, body, count, grain);
			batch->Next.store(grain, std::memory_order_relaxed);
			const size_t ranges = (count + grain - 1) / grain;
			OpenBatch(pool, *batch);
			WakeSleepers(pool, static_cast<unsigned>(std::min<size_t>(ranges - 1, idle)));
			uint64_t drained = 0;
			{
				ENGINE_PROFILE_CAT("jobs.drain", core::FrameGraph::OpenCategory());
				drained = Drain(*batch, 0);
			}
			const uint64_t joined = core::Clock::Nanoseconds();
			{
				ENGINE_PROFILE_CAT("jobs.join", core::ProfileCategory::Idle);
				CloseBatch(pool, *batch);
				WaitZero(batch->Outstanding);
			}

			const std::exception_ptr failure = Finish(*batch, dispatched, joined);
			ReportHelpers(*batch, drained);
			{
				std::lock_guard lock(pool.OpenGuard);
				pool.Spare.push_back(batch);
			}
			if (failure) {
				std::rethrow_exception(failure);
			}
		}
	}

	namespace pool {
		SideWork &Side() {
			static SideWork side;
			return side;
		}

		bool WorkersTakeTasks() {
			const Pool *pool = ExistingPool();
			return pool != nullptr && pool->Size.load(std::memory_order_relaxed) > 0 &&
				   !Forced.load(std::memory_order_relaxed);
		}

		namespace {
			// Under the storage guard, because a task may be woken by a thread
			// that knows nothing about the pool being stopped.
			void Wake(bool background) {
				PoolStorage &storage = Storage();
				std::lock_guard lock(storage.Guard);
				Pool *pool = storage.Active.get();
				if (pool == nullptr || IdleWorkers(*pool) == 0) return;
				if (background) {
					WakeBackgroundSleeper(*pool);
				} else {
					WakeSleepers(*pool, 1);
				}
			}
		}

		void WakeForFrameTask() {
			Wake(false);
		}

		void WakeForBackgroundTask() {
			Wake(true);
		}
	}

	void Jobs::Start(unsigned workers) {
		auto &pool = CreatePool();
		std::unique_lock lock(pool.Guard);

		if (!pool.Workers.empty()) {
			return;
		}

		const std::vector<platform::Processor> available = platform::AvailableProcessors();
		const std::vector<platform::Processor> distinctCores = platform::DistinctCoreProcessors();
		if (workers == 0) {
			// Leave one logical processor for the participating caller.
			workers = available.size() > 1 ? static_cast<unsigned>(available.size() - 1) : 0;
		}

		pool.Stopping.store(false, std::memory_order_relaxed);
		pool.Ready = 0;
		pool.PinnedWorkers = 0;
		pool.Slots = std::make_unique<WorkerSlot[]>(workers);
		const unsigned bands = (workers + BAND_WIDTH - 1) / BAND_WIDTH;
		pool.Bands = std::make_unique<SleepBand[]>(bands);
		pool.Touched.assign(bands, 0);
		pool.Identity.resize(workers);
		for (unsigned index = 0; index < workers; index++) {
			pool.Identity[index] = index;
		}
		pool.Named.reserve(workers);
		pool.NamedSeen.assign(workers, 0);
		pool.Missed.reserve(workers);
		// Half of the pool, taken from the end because the front is the pinned
		// prefix that narrow batches and every `ForWorkers` lane name first.
		pool.BackgroundFrom = workers - std::min(workers, std::max(1u, workers / 2));
		pool.Workers.reserve(workers);
		pool.WorkerProcessors.resize(workers);
		pool.WorkerPinned.assign(workers, 0);
		{
			ENGINE_HEAP_SCOPE("jobs.assigned.readings");
			pool.AssignedReadings.resize(workers);
		}
		for (unsigned index = 0; index < workers && index < distinctCores.size(); index++) {
			pool.WorkerProcessors[index] = distinctCores[index];
		}
		for (unsigned index = 0; index < workers; index++) {
			pool.Workers.emplace_back(WorkerLoop, std::ref(pool), index);
		}

		pool.ReadyCondition.wait(lock, [&] { return pool.Ready == workers; });
		pool.Size.store(workers, std::memory_order_relaxed);
		while (pool.PinnedWorkers < pool.WorkerPinned.size() && pool.WorkerPinned[pool.PinnedWorkers] != 0) {
			pool.PinnedWorkers++;
		}

		pool.Spinners.store(pool.PinnedWorkers, std::memory_order_relaxed);

		const size_t expectedPinned = std::min<size_t>(workers, distinctCores.size());
		if (workers > 0 && distinctCores.empty()) {
			ENGINE_WARN(
				"job system could not identify bindable physical cores; assigned-worker dispatch will run "
				"inline"
			);
		} else if (pool.PinnedWorkers < expectedPinned) {
			ENGINE_WARN(
				"job system pinned only {} of {} physical-core worker(s); assigned-worker dispatch will use "
				"that prefix",
				pool.PinnedWorkers,
				expectedPinned
			);
		}

		ENGINE_INFO(
			"job system started with {} worker(s), {} physical-core pinned", workers, pool.PinnedWorkers
		);
	}

	void Jobs::Stop() {
		if (occupancy::On() && ExistingPool() != nullptr)
			ENGINE_INFO("worker occupancy:\n{}", OccupancyTable());
		PoolStorage &storage = Storage();
		std::unique_ptr<Pool> stopped;
		{
			std::lock_guard lock(storage.Guard);
			storage.Published.store(nullptr, std::memory_order_release);
			stopped = std::move(storage.Active);
		}
		// Destruction joins every worker before releasing the condition variables.
		stopped.reset();
	}

	unsigned Jobs::WorkerCount() {
		Pool *pool = ExistingPool();
		if (pool == nullptr) {
			return 0;
		}
		std::lock_guard lock(pool->Guard);
		return static_cast<unsigned>(pool->Workers.size());
	}

	unsigned Jobs::PinnedWorkerCount() {
		Pool *pool = ExistingPool();
		if (pool == nullptr) {
			return 0;
		}
		std::lock_guard lock(pool->Guard);
		return pool->PinnedWorkers;
	}

	void
	Jobs::For(size_t count, size_t grain, const std::function<void(size_t, size_t)> &body, size_t minimum) {
		if (count == 0) {
			return;
		}
		if (grain == 0) {
			grain = DEFAULT_GRAIN;
		}

		Pool *existing = Forced.load(std::memory_order_relaxed) ? nullptr : ExistingPool();
		const size_t workers = existing == nullptr ? 0 : existing->Size.load(std::memory_order_relaxed);
		// The default floor was measured against cheap per-index work.
		const size_t floor = minimum > 0 ? minimum : grain * Jobs::MINIMUM_GRAINS;
		if (workers == 0 || count < floor) {
			RunInline(count, body);
			return;
		}
		Pool &pool = *existing;

		if (pool.Claimed.exchange(true, std::memory_order_acquire)) {
			ForOpen(pool, count, grain, body);
			return;
		}

		struct ClaimGuard {
			Pool &Owner;
			~ClaimGuard() {
				Owner.Claimed.store(false, std::memory_order_release);
			}
		} claim{pool};

		const uint64_t dispatched = core::Clock::Nanoseconds();

		const size_t ranges = (count + grain - 1) / grain;

		Batch &batch = pool.Slot;

		// Do not rewrite the slot while a prior worker still holds it.
		WaitZero(pool.Inside);

		Fill(batch, body, count, grain);

		// Reserve the caller's range before waking workers.
		batch.Next.store(grain, std::memory_order_relaxed);

		// Wake no more workers than the remaining ranges require. The lowest
		// indices are the ones pinned to distinct physical cores.
		const unsigned wanted = static_cast<unsigned>(std::min(ranges - 1, workers));
		const unsigned named =
			Publish(pool, batch, pool.Identity.data(), static_cast<unsigned>(workers), wanted);
		if (core::FrameGraph::IsEnabled()) core::Metrics::Count("jobs.signaled_workers", named);

		// Workers held by tasks could not be named, so let them in as they finish.
		const bool opened = named < wanted;
		if (opened) {
			OpenBatch(pool, batch);
		}

		uint64_t drained = 0;
		{
			ENGINE_PROFILE_CAT("jobs.drain", core::FrameGraph::OpenCategory());

			drained = Drain(batch, 0);
		}
		Unname(pool);

		const uint64_t joined = core::Clock::Nanoseconds();
		{
			// Waiting for the last range is idle time, not dispatch work.
			ENGINE_PROFILE_CAT("jobs.join", core::ProfileCategory::Idle);
			if (opened) {
				CloseBatch(pool, batch);
			}
			WaitZero(batch.Outstanding);
		}

		const std::exception_ptr failure = Finish(batch, dispatched, joined);
		ReportHelpers(batch, drained);
		if (failure) {
			std::rethrow_exception(failure);
		}
	}

	void Jobs::For(
		JobContext context,
		size_t count,
		size_t grain,
		const std::function<void(size_t, size_t)> &body,
		size_t minimum
	) {
		if (context == JobContext::Processed) {
			throw std::invalid_argument("Jobs::For cannot send a callback to another process");
		}
		if (context == JobContext::Threaded) {
			For(count, grain, body, minimum);
			return;
		}
		if (count == 0) {
			LastTiming = {};
			return;
		}

		RunInline(count, body);
	}

	void Jobs::ForWorkers(
		std::span<const unsigned> workerByIndex, const std::function<void(size_t, size_t)> &body
	) {
		ENGINE_PROFILE("jobs.assigned");
		if (workerByIndex.empty()) {
			return;
		}

		Pool *existing = ExistingPool();
		if (existing == nullptr) {
			RunInline(workerByIndex.size(), body);
			return;
		}
		Pool &pool = *existing;
		// Written by Start before it returns, and Start must not race a dispatch.
		const unsigned pinnedWorkers = pool.PinnedWorkers;

		const bool validMapping =
			pinnedWorkers > 0 &&
			std::all_of(workerByIndex.begin(), workerByIndex.end(), [pinnedWorkers](unsigned worker) {
				return worker < pinnedWorkers;
			});
		if (Forced.load(std::memory_order_relaxed) || !validMapping) {
			RunInline(workerByIndex.size(), body);
			return;
		}

		if (pool.Claimed.exchange(true, std::memory_order_acquire)) {
			RunInline(workerByIndex.size(), body);
			return;
		}

		struct ClaimGuard {
			Pool &Owner;
			~ClaimGuard() {
				Owner.Claimed.store(false, std::memory_order_release);
			}
		} claim{pool};

		const uint64_t dispatched = core::Clock::Nanoseconds();
		Batch &batch = pool.Slot;

		WaitZero(pool.Inside);
		batch.CaptureAssigned = core::FrameGraph::IsEnabled();
		if (batch.CaptureAssigned) {
			for (AssignedReading &reading : pool.AssignedReadings)
				reading.Entered = false;
		}

		Fill(batch, body, workerByIndex.size(), 1);
		batch.AssignedWorkers = workerByIndex.data();

		// Wake only the workers the mapping names, in first-named order.
		pool.Named.clear();
		for (const unsigned worker : workerByIndex) {
			if (pool.NamedSeen[worker] == 0) {
				pool.NamedSeen[worker] = 1;
				pool.Named.push_back(worker);
			}
		}
		for (const unsigned worker : pool.Named) {
			pool.NamedSeen[worker] = 0;
		}
		pool.Missed.clear();
		const auto wanted = static_cast<unsigned>(pool.Named.size());
		const unsigned named = Publish(pool, batch, pool.Named.data(), wanted, wanted, &pool.Missed);
		if (batch.CaptureAssigned) core::Metrics::Count("jobs.signaled_workers", named);

		// A named worker inside a task cannot take its lane until the task
		// suspends, so this thread, which would only wait, does that work now.
		for (const unsigned worker : pool.Missed) {
			DrainAssigned(batch, worker);
		}

		const uint64_t joined = core::Clock::Nanoseconds();
		{
			ENGINE_PROFILE_CAT("jobs.join.assigned", core::ProfileCategory::Idle);
			WaitZero(batch.Outstanding);

			// Wait for every woken worker to leave, so none still reads the
			// mapping once its caller returns.
			WaitZero(pool.Inside);
		}

		batch.AssignedWorkers = nullptr;
		const std::exception_ptr failure = Finish(batch, dispatched, joined);

		if (batch.CaptureAssigned) {
			uint64_t emptyNanoseconds = 0;
			unsigned emptyWorkers = 0;
			for (unsigned worker = 0; worker < pool.AssignedReadings.size(); worker++) {
				AssignedReading &reading = pool.AssignedReadings[worker];
				if (!reading.Entered || reading.OnCaller) continue;
				if (!reading.TookTask) {
					emptyNanoseconds += reading.Ended - reading.Started;
					emptyWorkers++;
					continue;
				}
				// The time to wake is not in the lane. It is the gap before it.
				core::SpliceLane(worker, reading.Started, reading.Ended, reading.Trace);
			}
			// Preserve observed empty-worker scan overhead without per-worker trees.
			core::Metrics::Count("jobs.assigned.empty_workers", emptyWorkers);
			if (emptyWorkers > 0) {
				core::FrameGraph::Report(
					"jobs.assigned.empty workers",
					core::ProfileCategory::Engine,
					static_cast<float>(static_cast<double>(emptyNanoseconds) / 1e6)
				);
			}
		}
		if (failure) {
			std::rethrow_exception(failure);
		}
	}

	Jobs::Itemised::Itemised() : Previous(std::exchange(itemised, true)) {}

	Jobs::Itemised::~Itemised() {
		itemised = Previous;
	}

	BatchTiming Jobs::LastBatch() {
		return LastTiming;
	}

	void SetForceSerialCompute(bool forced) {
		Forced.store(forced, std::memory_order_relaxed);
		if (!forced) {
			// Tasks readied while workers were told to leave them alone.
			pool::WakeForFrameTask();
			pool::WakeForBackgroundTask();
		}
	}

	bool ForceSerialCompute() {
		return Forced.load(std::memory_order_relaxed);
	}
}
