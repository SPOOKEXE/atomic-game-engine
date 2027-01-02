#include "WorkerPool.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SystemScope.hpp>
#include <engine/parallel/Tasks.hpp>

#include <algorithm>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace engine::parallel {

	namespace detail {
		template <class Node> struct Link {
			Node *Previous = nullptr;
			Node *Next = nullptr;
		};

		enum class TaskState : uint8_t { Ready, Running, Waiting, Paused };

		// What the coroutine asked for when it last stopped. `Finish` is what is
		// left when it asked for nothing, which is only at its end.
		enum class TaskRequest : uint8_t { Finish, Continue, Slot, Queue, Pause };

		struct Turns;

		struct TaskNode {
			ScopeState *Scope = nullptr;
			std::string Name;
			std::shared_ptr<Slot> Result;
			std::coroutine_handle<> Root;
			std::coroutine_handle<> Resume;
			uint64_t Order = 0;

			// Written by the awaiter, read by the runner on the same thread.
			TaskRequest Request = TaskRequest::Finish;
			Slot *On = nullptr;
			std::chrono::nanoseconds PauseLength{0};
			std::string_view PauseReason;

			// Everything below is guarded by `Core::Guard`.
			TaskState State = TaskState::Running;
			uint64_t DueNanoseconds = 0;
			std::thread::id LastThread;
			// Time on threads other than the scope owner's, for the frame graph.
			uint64_t ElsewhereNanoseconds = 0;

			Link<TaskNode> InTurns;
			Link<TaskNode> InScope;
			Link<TaskNode> InAll;
			Link<TaskNode> InWait;
		};

		// An intrusive list through one of the node's links.
		template <class Node, Link<Node> Node::*Through> struct List {
			Node *First = nullptr;
			Node *Last = nullptr;

			void PushBack(Node &node) {
				Append(First, Last, node);
			}
			void Remove(Node &node) {
				Detach(First, Last, node);
			}

			static void Append(Node *&first, Node *&last, Node &node) {
				(node.*Through) = {last, nullptr};
				(last != nullptr ? (last->*Through).Next : first) = &node;
				last = &node;
			}
			static void Detach(Node *&first, Node *&last, Node &node) {
				const Link<Node> link = node.*Through;
				(link.Previous != nullptr ? (link.Previous->*Through).Next : first) = link.Next;
				(link.Next != nullptr ? (link.Next->*Through).Previous : last) = link.Previous;
				(node.*Through) = {};
			}
		};

		using WaitList = List<TaskNode, &TaskNode::InWait>;

		// The ready tasks of all scopes of one lane that have the same name. A system may start a
		// scope every tick, and is still one system.
		struct Turns {
			List<TaskNode, &TaskNode::InTurns> Ready;
			Link<Turns> InLane;
		};

		// Time one task name spent on other threads, until the owner reports it.
		struct TaskSpan {
			std::string Name;
			uint64_t Nanoseconds = 0;
		};

		struct ScopeState {
			std::string Name;
			TaskLane Lane = TaskLane::Frame;
			Turns *Shared = nullptr;
			core::ProfileCategory Category = core::ProfileCategory::Engine;
			std::atomic<bool> Cancelled{false};
			std::atomic<size_t> Outstanding{0};

			// Everything below is guarded by `Core::Guard`.
			List<TaskNode, &TaskNode::InAll> All;
			List<TaskNode, &TaskNode::InScope> Ready;
			size_t Running = 0;
			uint64_t NextOrder = 0;
			std::exception_ptr Failure;
			uint64_t FailureOrder = 0;
			std::vector<TaskSpan> Spans;

			// Raised when a task becomes ready or the last one ends, so a joiner
			// may spin for it before it sleeps.
			std::atomic<uint32_t> Changes{0};
			bool Sleeping = false;
			std::condition_variable Changed;
		};
	}

	namespace {
		using detail::ScopeState;
		using detail::Slot;
		using detail::TaskNode;
		using detail::TaskRequest;
		using detail::TaskState;

		// Every list in the task system under one lock. Slices run outside it, so
		// a hold is a few pointer writes.
		struct Core {
			std::mutex Guard;
			// Those of each lane that have a ready task, a task each in turn, so that a
			// system with thousands queued never holds up another's few.
			detail::List<detail::Turns, &detail::Turns::InLane> Ready[2];
			// By the name of the scopes. Names are few, so none is ever taken out.
			std::map<std::string, detail::Turns, std::less<>> Named[2];
			// Paused tasks in no order. There are few, and each is looked at once
			// per wake.
			detail::WaitList Paused;
			uint32_t PausedCount = 0;
			uint32_t WaitingCount = 0;

			// One background worker at a time watches the clock for `Paused`.
			bool ClockWatched = false;
			std::condition_variable ClockWake;

			std::atomic<uint64_t> Started{0};
			std::atomic<uint64_t> Finished{0};
			std::atomic<uint64_t> Resumed{0};
			std::atomic<uint64_t> Stolen{0};

			// What the metrics sink was last told.
			TaskStatistics Published;
		};

		// Never destroyed, because a scope with static storage may drain after
		// this file's own statics are gone.
		Core &Tasks() {
			static Core *core = new Core;
			return *core;
		}

		// A join with nothing to run spins this long before it sleeps. A frame's
		// tasks are short, and a sleeping joiner pays a scheduler wake.
		constexpr uint64_t JOIN_SPIN_NANOSECONDS = 20'000;

		// How long a join makes no progress before it says what it waits for.
		constexpr std::chrono::seconds STALL_REPORT{2};

		constexpr uint32_t MAXIMUM_STALL_LINES = 16;

		std::atomic<uint32_t> &ReadyCount(TaskLane lane) {
			return lane == TaskLane::Frame ? pool::Side().Frame : pool::Side().Background;
		}

		void SetState(Core &core, TaskNode &node, TaskState state) {
			const auto parked = [](TaskState value) {
				return value == TaskState::Waiting || value == TaskState::Paused;
			};
			core.WaitingCount -= parked(node.State) ? 1 : 0;
			core.WaitingCount += parked(state) ? 1 : 0;
			node.Scope->Running -= node.State == TaskState::Running ? 1 : 0;
			node.Scope->Running += state == TaskState::Running ? 1 : 0;
			node.State = state;
		}

		void Signal(ScopeState &scope) {
			scope.Changes.fetch_add(1, std::memory_order_release);
			if (scope.Sleeping) scope.Changed.notify_one();
		}

		// Under the guard. The caller wakes a worker once it has let go.
		void MakeReady(Core &core, TaskNode &node) {
			SetState(core, node, TaskState::Ready);
			detail::Turns &turns = *node.Scope->Shared;
			if (turns.Ready.First == nullptr)
				core.Ready[static_cast<size_t>(node.Scope->Lane)].PushBack(turns);
			turns.Ready.PushBack(node);
			node.Scope->Ready.PushBack(node);
			ReadyCount(node.Scope->Lane).fetch_add(1, std::memory_order_seq_cst);
			Signal(*node.Scope);
			if (node.Scope->Lane == TaskLane::Background && core.ClockWatched) core.ClockWake.notify_one();
		}

		void WakeFor(TaskLane lane) {
			if (lane == TaskLane::Frame) {
				pool::WakeForFrameTask();
			} else {
				pool::WakeForBackgroundTask();
			}
		}

		void TakeReady(Core &core, TaskNode &node) {
			auto &lane = core.Ready[static_cast<size_t>(node.Scope->Lane)];
			detail::Turns &turns = *node.Scope->Shared;
			lane.Remove(turns);
			turns.Ready.Remove(node);
			node.Scope->Ready.Remove(node);
			if (turns.Ready.First != nullptr) lane.PushBack(turns);
			ReadyCount(node.Scope->Lane).fetch_sub(1, std::memory_order_seq_cst);
			SetState(core, node, TaskState::Running);
		}

		// Under the guard. Whether some worker should be watching the clock.
		void UpdateUnwatched(Core &core) {
			pool::Side().UnwatchedPauses.store(
				core.ClockWatched ? 0 : core.PausedCount, std::memory_order_seq_cst
			);
		}

		void Unpause(Core &core, TaskNode &node) {
			core.Paused.Remove(node);
			core.PausedCount--;
			UpdateUnwatched(core);
			MakeReady(core, node);
		}

		// Queue the pauses that are over, of one scope or of all, and return when
		// the next one ends. Zero when there is none.
		uint64_t EndPauses(Core &core, const ScopeState *scope) {
			if (core.PausedCount == 0) return 0;
			const uint64_t now = core::Clock::Nanoseconds();
			uint64_t next = 0;
			for (TaskNode *node = core.Paused.First; node != nullptr;) {
				TaskNode *following = node->InWait.Next;
				if (scope == nullptr || node->Scope == scope) {
					if (node->DueNanoseconds <= now) {
						Unpause(core, *node);
					} else if (next == 0 || node->DueNanoseconds < next) {
						next = node->DueNanoseconds;
					}
				}
				node = following;
			}
			return next;
		}

		// Run the coroutine until it asks for something that is not here.
		void ResumeSlice(TaskNode &node) {
			do {
				node.Request = TaskRequest::Finish;
				node.Resume.resume();
			} while (node.Request == TaskRequest::Continue);
		}

		// Whether an ended task has something for a join to rethrow.
		bool FailedOnItsOwn(const std::exception_ptr &failure) {
			if (!failure) return false;
			try {
				std::rethrow_exception(failure);
			} catch (const TaskCancelled &) {
				return false;
			} catch (...) {
				return true;
			}
		}

		// Under the guard.
		void KeepSpan(TaskNode &node) {
			if (node.ElsewhereNanoseconds == 0) return;
			std::vector<detail::TaskSpan> &spans = node.Scope->Spans;
			const auto same = std::find_if(spans.begin(), spans.end(), [&](const detail::TaskSpan &span) {
				return span.Name == node.Name;
			});
			if (same != spans.end()) {
				same->Nanoseconds += node.ElsewhereNanoseconds;
			} else {
				spans.push_back({node.Name, node.ElsewhereNanoseconds});
			}
		}

		// Run one slice of a task this thread has taken, then act on what it
		// asked for. `node` may be gone afterwards.
		void RunSlice(Core &core, TaskNode &node) {
			core.Resumed.fetch_add(1, std::memory_order_relaxed);
			const std::thread::id thread = std::this_thread::get_id();
			if (node.LastThread != std::thread::id{} && node.LastThread != thread) {
				core.Stolen.fetch_add(1, std::memory_order_relaxed);
			}
			node.LastThread = thread;

			// A producer scope has no category, so what the task makes is given to its system here.
			const auto fileMemory = [&node] {
				if (core::NamesSystem(node.Scope->Category))
					core::FileHeapTag(node.Name, node.Scope->Category);
			};
			uint64_t elsewhere = 0;
			if (core::FrameGraph::RecordsOnThisThread()) {
				ENGINE_PROFILE_DYNAMIC("task", std::string_view(node.Name), node.Scope->Category);
				ResumeSlice(node);
			} else if (core::FrameGraph::IsEnabled()) {
				const uint64_t started = core::Clock::Nanoseconds();
				ENGINE_PROFILE_PRODUCER_DYNAMIC_STABLE("task", std::string_view(node.Name));
				fileMemory();
				ResumeSlice(node);
				elsewhere = core::Clock::Nanoseconds() - started;
			} else {
				ENGINE_PROFILE_PRODUCER_DYNAMIC_STABLE("task", std::string_view(node.Name));
				fileMemory();
				ResumeSlice(node);
			}

			ScopeState &scope = *node.Scope;
			if (node.Request == TaskRequest::Finish) {
				// The frame goes first: what the task captured must be dead before
				// a joiner can return.
				node.Root.destroy();
				std::unique_ptr<TaskNode> ended(&node);
				const bool failed = FailedOnItsOwn(node.Result->Failure);
				core.Finished.fetch_add(1, std::memory_order_relaxed);
				std::lock_guard lock(core.Guard);
				node.ElsewhereNanoseconds += elsewhere;
				KeepSpan(node);
				if (failed && (!scope.Failure || node.Order < scope.FailureOrder)) {
					scope.Failure = node.Result->Failure;
					scope.FailureOrder = node.Order;
				}
				scope.Running--;
				scope.All.Remove(node);
				// The last touch of the scope. Once it reads zero a joiner that
				// takes the guard may destroy it.
				if (scope.Outstanding.fetch_sub(1, std::memory_order_acq_rel) == 1) Signal(scope);
				return;
			}

			const TaskLane lane = scope.Lane;
			bool wake = false;
			bool watch = false;
			{
				std::lock_guard lock(core.Guard);
				node.ElsewhereNanoseconds += elsewhere;
				const bool cancelled = scope.Cancelled.load(std::memory_order_relaxed);
				switch (node.Request) {
				case TaskRequest::Slot:
					if (cancelled || node.On->Ready.load(std::memory_order_relaxed)) {
						MakeReady(core, node);
						wake = true;
					} else {
						SetState(core, node, TaskState::Waiting);
						detail::WaitList::Append(node.On->FirstWaiter, node.On->LastWaiter, node);
					}
					break;
				case TaskRequest::Pause:
					if (cancelled) {
						MakeReady(core, node);
						wake = true;
					} else {
						node.DueNanoseconds =
							core::Clock::Nanoseconds() +
							static_cast<uint64_t>(std::max<int64_t>(node.PauseLength.count(), 0));
						SetState(core, node, TaskState::Paused);
						core.Paused.PushBack(node);
						core.PausedCount++;
						UpdateUnwatched(core);
						// The watcher may be asleep until a later one than this,
						// and a joiner may not know there is one at all.
						core.ClockWake.notify_one();
						Signal(scope);
						watch = !core.ClockWatched;
					}
					break;
				case TaskRequest::Queue:
				case TaskRequest::Continue:
				case TaskRequest::Finish:
					MakeReady(core, node);
					wake = true;
					break;
				}
			}
			if (wake) WakeFor(lane);
			if (watch) pool::WakeForBackgroundTask();
		}

		std::vector<TaskWait> DescribeWaiting(const ScopeState &scope) {
			std::vector<TaskWait> waits;
			for (const TaskNode *node = scope.All.First; node != nullptr; node = node->InAll.Next) {
				switch (node->State) {
				case TaskState::Ready:
					waits.push_back({node->Name, "a worker"});
					break;
				case TaskState::Waiting:
					waits.push_back({node->Name, node->On->Name});
					break;
				case TaskState::Paused:
					waits.push_back({node->Name, std::string(node->PauseReason)});
					break;
				case TaskState::Running:
					break;
				}
			}
			return waits;
		}

		// Under the guard.
		TaskStatistics Count(const Core &core) {
			TaskStatistics statistics;
			statistics.Started = core.Started.load(std::memory_order_relaxed);
			statistics.Finished = core.Finished.load(std::memory_order_relaxed);
			statistics.Resumed = core.Resumed.load(std::memory_order_relaxed);
			statistics.Stolen = core.Stolen.load(std::memory_order_relaxed);
			statistics.Ready = pool::Side().Frame.load(std::memory_order_relaxed) +
							   pool::Side().Background.load(std::memory_order_relaxed);
			statistics.Waiting = core.WaitingCount;
			return statistics;
		}

		// Hand finished tasks to the frame graph and the counters to the metrics
		// sink, on the thread that owns the frame.
		void Report(Core &core, ScopeState &scope) {
			if (!core::FrameGraph::IsEnabled()) return;
			std::vector<detail::TaskSpan> spans;
			TaskStatistics before;
			TaskStatistics now;
			{
				std::lock_guard lock(core.Guard);
				spans.swap(scope.Spans);
				now = Count(core);
				before = std::exchange(core.Published, now);
			}
			for (const detail::TaskSpan &span : spans) {
				core::FrameGraph::ReportNamed(
					"task",
					span.Name,
					scope.Category,
					static_cast<float>(static_cast<double>(span.Nanoseconds) / 1e6)
				);
			}
			core::Metrics::Count("tasks.resumed", static_cast<double>(now.Resumed - before.Resumed));
			core::Metrics::Count("tasks.stolen", static_cast<double>(now.Stolen - before.Stolen));
			core::Metrics::SetGauge("tasks.ready", now.Ready);
			core::Metrics::SetGauge("tasks.waiting", now.Waiting);
		}
	}

	namespace pool {
		bool RunReadyTask(bool background, const std::atomic<bool> &stopping) {
			Core &core = Tasks();
			std::unique_lock lock(core.Guard);
			for (;;) {
				detail::Turns *turn = core.Ready[0].First;
				if (turn == nullptr && background) turn = core.Ready[1].First;
				if (turn != nullptr) {
					TaskNode *node = turn->Ready.First;
					TakeReady(core, *node);
					lock.unlock();
					RunSlice(core, *node);
					return true;
				}
				if (!background || core.PausedCount == 0 || core.ClockWatched) return false;

				core.ClockWatched = true;
				UpdateUnwatched(core);
				const uint64_t next = EndPauses(core, nullptr);
				if (next != 0 && !stopping.load(std::memory_order_seq_cst)) {
					const uint64_t now = core::Clock::Nanoseconds();
					core.ClockWake.wait_for(lock, std::chrono::nanoseconds(next > now ? next - now : 0));
					(void)EndPauses(core, nullptr);
				}
				core.ClockWatched = false;
				UpdateUnwatched(core);

				// This worker is about to run a task, so another takes the watch.
				if (core.Ready[0].First != nullptr || core.Ready[1].First != nullptr) {
					if (core.PausedCount != 0 ||
						pool::Side().Background.load(std::memory_order_relaxed) > 1) {
						lock.unlock();
						WakeForBackgroundTask();
						lock.lock();
					}
					continue;
				}
				return true;
			}
		}

		void InterruptClockWatch() {
			Core &core = Tasks();
			std::lock_guard lock(core.Guard);
			core.ClockWake.notify_all();
		}
	}

	namespace detail {
		void Slot::Publish() {
			Core &core = Tasks();
			bool wake[2]{};
			{
				std::lock_guard lock(core.Guard);
				Ready.store(true, std::memory_order_release);
				while (FirstWaiter != nullptr) {
					TaskNode &node = *FirstWaiter;
					WaitList::Detach(FirstWaiter, LastWaiter, node);
					MakeReady(core, node);
					wake[static_cast<size_t>(node.Scope->Lane)] = true;
				}
			}
			if (wake[0]) pool::WakeForFrameTask();
			if (wake[1]) pool::WakeForBackgroundTask();
		}

		void SuspendOnSlot(TaskNode &node, std::coroutine_handle<> self, Slot &slot) {
			node.Resume = self;
			node.On = &slot;
			node.Request = TaskRequest::Slot;
		}

		void SuspendToQueue(TaskNode &node, std::coroutine_handle<> self) {
			node.Resume = self;
			node.Request = TaskRequest::Queue;
		}

		void SuspendFor(
			TaskNode &node,
			std::coroutine_handle<> self,
			std::chrono::nanoseconds pause,
			std::string_view what
		) {
			node.Resume = self;
			node.PauseLength = pause;
			node.PauseReason = what;
			node.Request = TaskRequest::Pause;
		}

		void ContinueWith(TaskNode &node, std::coroutine_handle<> next) {
			node.Resume = next;
			node.Request = TaskRequest::Continue;
		}

		bool IsCancelled(const TaskNode &node) {
			return node.Scope->Cancelled.load(std::memory_order_acquire);
		}

		void ThrowIfCancelled(const TaskNode &node) {
			if (IsCancelled(node)) throw TaskCancelled();
		}

		void ThrowNotReady(const Slot &slot) {
			throw std::logic_error("arrival '" + slot.Name + "' was read before it was delivered");
		}

		void Launch(ScopeState &scope, std::string_view name, Root root, std::shared_ptr<Slot> result) {
			// Owns the coroutine until the node does, so a failed allocation
			// still destroys what it captured.
			struct Unstarted {
				std::coroutine_handle<> Handle;
				~Unstarted() {
					if (Handle) Handle.destroy();
				}
			} unstarted{root.Handle};
			auto node = std::make_unique<TaskNode>();
			node->Scope = &scope;
			node->Name = name;
			node->Result = std::move(result);
			node->Root = std::exchange(unstarted.Handle, nullptr);
			node->Resume = node->Root;
			root.Handle.promise().Node = node.get();

			Core &core = Tasks();
			core.Started.fetch_add(1, std::memory_order_relaxed);
			{
				std::lock_guard lock(core.Guard);
				node->Order = scope.NextOrder++;
				scope.Outstanding.fetch_add(1, std::memory_order_relaxed);
				scope.All.PushBack(*node);
				scope.Running++;
				MakeReady(core, *node.release());
			}
			WakeFor(scope.Lane);
		}
	}

	struct Countdown::State : detail::Slot {
		State(size_t count, std::string_view name) : Slot(name), Left(count) {}
		std::atomic<size_t> Left;
	};

	Countdown::Countdown(size_t count, std::string_view name) : Held(std::make_shared<State>(count, name)) {
		if (count == 0) Held->Publish();
	}

	void Countdown::Arrive(size_t arrivals) const {
		size_t left = Held->Left.load(std::memory_order_relaxed);
		while (left != 0 && !Held->Left.compare_exchange_weak(
								left, left - std::min(left, arrivals), std::memory_order_acq_rel
							)) {}
		if (left != 0 && left <= arrivals) Held->Publish();
	}

	bool Countdown::Ready() const {
		return Held->Ready.load(std::memory_order_acquire);
	}

	std::shared_ptr<detail::Slot> Countdown::AsSlot() const {
		return Held;
	}

	const char *TaskCancelled::what() const noexcept {
		return "task cancelled";
	}

	TaskStatistics ReadTaskStatistics() {
		Core &core = Tasks();
		std::lock_guard lock(core.Guard);
		return Count(core);
	}

	Task<void> Until(std::function<bool()> ready, std::string_view what, std::chrono::nanoseconds interval) {
		while (!ready())
			co_await Pause(interval, what);
	}

	TaskScope::TaskScope(std::string_view name, TaskLane lane, core::ProfileCategory category)
		: State(std::make_unique<detail::ScopeState>()) {
		State->Name = name;
		State->Lane = lane;
		State->Category = category;
		Core &core = Tasks();
		std::lock_guard lock(core.Guard);
		State->Shared = &core.Named[static_cast<size_t>(lane)].try_emplace(State->Name).first->second;
	}

	TaskScope::~TaskScope() {
		Cancel();
		try {
			Join();
		} catch (...) {
			// Documented: a failure nobody asked for goes with the scope.
		}
	}

	void TaskScope::Join() {
		Core &core = Tasks();
		ScopeState &scope = *State;
		{
			ENGINE_PROFILE_DYNAMIC("tasks.join", std::string_view(scope.Name), core::ProfileCategory::Idle);
			std::unique_lock lock(core.Guard);
			auto stalledSince = std::chrono::steady_clock::now();
			bool reported = false;
			while (scope.Outstanding.load(std::memory_order_acquire) != 0) {
				const uint64_t next = EndPauses(core, &scope);
				if (TaskNode *node = scope.Ready.First) {
					TakeReady(core, *node);
					lock.unlock();
					RunSlice(core, *node);
					lock.lock();
					stalledSince = std::chrono::steady_clock::now();
					continue;
				}

				// Nothing of this scope can run here, so the rest is on other
				// threads or waiting for them.
				const uint32_t changes = scope.Changes.load(std::memory_order_relaxed);
				lock.unlock();
				const uint64_t until = core::Clock::Nanoseconds() + JOIN_SPIN_NANOSECONDS;
				while (scope.Changes.load(std::memory_order_acquire) == changes &&
					   core::Clock::Nanoseconds() < until) {}
				lock.lock();
				if (scope.Changes.load(std::memory_order_relaxed) != changes) continue;

				std::chrono::nanoseconds patience = STALL_REPORT;
				if (next != 0) {
					const uint64_t now = core::Clock::Nanoseconds();
					patience = std::min<std::chrono::nanoseconds>(
						patience, std::chrono::nanoseconds(next > now ? next - now : 0)
					);
				}
				scope.Sleeping = true;
				scope.Changed.wait_for(lock, patience);
				scope.Sleeping = false;

				if (scope.Changes.load(std::memory_order_relaxed) != changes || scope.Running != 0 ||
					next != 0) {
					stalledSince = std::chrono::steady_clock::now();
				} else if (!reported && std::chrono::steady_clock::now() - stalledSince >= STALL_REPORT) {
					reported = true;
					const std::vector<TaskWait> waits = DescribeWaiting(scope);
					lock.unlock();
					ENGINE_WARN(
						"task scope '{}' has made no progress for {} s with {} task(s) waiting:",
						scope.Name,
						STALL_REPORT.count(),
						waits.size()
					);
					for (size_t index = 0; index < waits.size() && index < MAXIMUM_STALL_LINES; index++) {
						ENGINE_WARN("  '{}' waits for '{}'", waits[index].Task, waits[index].WaitsFor);
					}
					lock.lock();
				}
			}
		}
		Report(core, scope);

		std::exception_ptr failure;
		{
			std::lock_guard lock(core.Guard);
			failure = std::exchange(scope.Failure, nullptr);
		}
		if (failure) std::rethrow_exception(failure);
	}

	void TaskScope::Poll(std::chrono::nanoseconds budget) {
		Core &core = Tasks();
		ScopeState &scope = *State;
		if (!pool::WorkersTakeTasks()) {
			const uint64_t until =
				core::Clock::Nanoseconds() + static_cast<uint64_t>(std::max<int64_t>(budget.count(), 0));
			std::unique_lock lock(core.Guard);
			do {
				(void)EndPauses(core, &scope);
				TaskNode *node = scope.Ready.First;
				if (node == nullptr) break;
				TakeReady(core, *node);
				lock.unlock();
				RunSlice(core, *node);
				lock.lock();
			} while (core::Clock::Nanoseconds() < until);
		}
		Report(core, scope);
	}

	void TaskScope::Cancel() {
		Core &core = Tasks();
		ScopeState &scope = *State;
		bool wake = false;
		{
			std::lock_guard lock(core.Guard);
			scope.Cancelled.store(true, std::memory_order_release);
			for (TaskNode *node = scope.All.First; node != nullptr; node = node->InAll.Next) {
				if (node->State == TaskState::Waiting) {
					detail::WaitList::Detach(node->On->FirstWaiter, node->On->LastWaiter, *node);
					MakeReady(core, *node);
					wake = true;
				} else if (node->State == TaskState::Paused) {
					Unpause(core, *node);
					wake = true;
				}
			}
		}
		if (wake) WakeFor(scope.Lane);
	}

	const std::atomic<bool> &TaskScope::CancelFlag() const {
		return State->Cancelled;
	}

	size_t TaskScope::Outstanding() const {
		return State->Outstanding.load(std::memory_order_acquire);
	}

	std::vector<TaskWait> TaskScope::Waiting() const {
		std::lock_guard lock(Tasks().Guard);
		return DescribeWaiting(*State);
	}
}
