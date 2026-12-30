#pragma once

// Work that can stop in the middle when its data is not there yet.
//
// A task is a C++20 coroutine. `co_await` on something that has not happened
// puts the task aside and frees its worker for other ready work; when the data
// arrives the task is queued again, on any worker. A `TaskScope` owns every task
// it starts and its destructor cancels and drains them, so nothing a task
// captured can die before the task does.
//
// Tasks and `Jobs` share one set of threads, and a `Jobs` batch always goes
// first. In a lane the names of scopes take turns, a task each, and tasks of one
// name run in the order they were started. So name a scope after its system, by
// a fixed text. With no workers, or under `SetForceSerialCompute`, the thread that
// joins or polls a scope runs its tasks.
//
// @code
// TaskScope scope("terrain", TaskLane::Background);
// Arrival<Heights> heights("heights");
// auto mesh = scope.Start("terrain.mesh", [heights]() -> Task<Mesh> {
//     const Heights &ready = co_await heights;   // no thread waits here
//     co_return BuildMesh(ready);
// });
// heights.Set(Load());
// ...
// scope.Poll();                                  // the owner's frame
// if (mesh.Ready()) Publish(mesh.Take());
// @endcode
//
// Three rules the compiler cannot check:
//
// - Hold no lock, profile scope or thread-local reference across `co_await`. The
//   task may continue on another thread.
// - Inside a task, `co_await`; do not `Join`. A join holds the thread.
// - Join frame work inside the tick that started it. Publish background results
//   at one poll point on the owner's thread, in the order they were asked for.
//
// @tier L2 · shared

#include <engine/core/FrameGraph.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace engine::parallel {
	template <class T> class Task;
	template <class T> class Arrival;
	class Countdown;
	class TaskScope;

	// Which work a worker prefers, and how many workers may run it.
	enum class TaskLane : uint8_t {
		// Joined inside the tick or frame that started it. Any worker runs it,
		// ahead of background work.
		Frame,
		// May take many frames. Half of the pool runs it, at least one, so a
		// tick always has the other workers.
		Background,
	};

	// Thrown out of `co_await` in a task whose scope was cancelled, and held by
	// the `Arrival` of a task that ended that way.
	class TaskCancelled : public std::exception {
	  public:
		// The fixed text "task cancelled".
		const char *what() const noexcept override;
	};

	// One task that is not running, and the name of what it is waiting for.
	struct TaskWait {
		std::string Task;	  // The name given to `TaskScope::Start`.
		std::string WaitsFor; // What it awaits, or "a worker" when it is ready to run.
	};

	// Totals since the process started, and levels at the moment of the call.
	struct TaskStatistics {
		uint64_t Started = 0;  // Tasks given to a scope.
		uint64_t Finished = 0; // Tasks that returned, threw or were cancelled.
		uint64_t Resumed = 0;  // Slices run, the first one of each task included.
		uint64_t Stolen = 0;   // Slices that continued on another thread than the last one.
		uint32_t Ready = 0;	   // Tasks waiting for a thread now.
		uint32_t Waiting = 0;  // Tasks waiting for data or a pause now.
	};

	// Reads the counters. For reports and tests only.
	//
	// @threadsafe
	TaskStatistics ReadTaskStatistics();

	// The types the templates below need. Nothing outside this header uses them.
	namespace detail {
		struct TaskNode;
		struct ScopeState;

		// One-shot readiness with the tasks suspended on it.
		struct Slot {
			explicit Slot(std::string_view name) : Name(name) {}
			Slot(const Slot &) = delete;
			Slot &operator=(const Slot &) = delete;

			// Marks the slot ready and queues every waiter.
			void Publish();

			std::atomic<bool> Claimed{false};
			std::atomic<bool> Ready{false};
			std::string Name;
			std::exception_ptr Failure;
			TaskNode *FirstWaiter = nullptr;
			TaskNode *LastWaiter = nullptr;
		};

		template <class T> using Stored = std::conditional_t<std::is_void_v<T>, std::monostate, T>;

		// A slot that also holds the value its task produced.
		template <class T> struct ValueSlot : Slot {
			using Slot::Slot;
			std::optional<Stored<T>> Value;
		};

		// What an awaiter asks for. The runner acts on it after the coroutine
		// has fully suspended, so no other thread can continue it early.
		void SuspendOnSlot(TaskNode &node, std::coroutine_handle<> self, Slot &slot);
		void SuspendToQueue(TaskNode &node, std::coroutine_handle<> self);
		void SuspendFor(
			TaskNode &node,
			std::coroutine_handle<> self,
			std::chrono::nanoseconds pause,
			std::string_view what
		);
		// Runs `next` as the same task, on this thread, without growing the stack.
		void ContinueWith(TaskNode &node, std::coroutine_handle<> next);
		void ThrowIfCancelled(const TaskNode &node);
		bool IsCancelled(const TaskNode &node);

		struct Yielding {};

		// What `co_await` takes to sleep for `Length`. `What` names the wait in reports.
		struct Pausing {
			std::chrono::nanoseconds Length;
			std::string_view What;
		};
		struct CheckingCancel {};

		// Waits for a slot. `Check` throws the cancel or the failure it ended with.
		struct SlotAwaiter {
			TaskNode *Node;
			std::shared_ptr<Slot> On;

			bool await_ready() const noexcept {
				return On->Ready.load(std::memory_order_acquire) || IsCancelled(*Node);
			}
			void await_suspend(std::coroutine_handle<> self) const {
				SuspendOnSlot(*Node, self, *On);
			}
			void Check() const {
				ThrowIfCancelled(*Node);
				if (On->Failure) std::rethrow_exception(On->Failure);
			}
		};

		// Waits for an arrival and reads its value in place.
		template <class T> struct ArrivalAwaiter : SlotAwaiter {
			decltype(auto) await_resume() const {
				Check();
				if constexpr (!std::is_void_v<T>) {
					return static_cast<const T &>(*static_cast<ValueSlot<T> &>(*On).Value);
				}
			}
		};

		// Waits for an arrival and moves its value out.
		template <class T> struct ArrivalTakeAwaiter : SlotAwaiter {
			T await_resume() const {
				Check();
				if constexpr (!std::is_void_v<T>) {
					return std::move(*static_cast<ValueSlot<T> &>(*On).Value);
				}
			}
		};

		// Waits for a countdown to reach zero.
		struct CountdownAwaiter : SlotAwaiter {
			void await_resume() const {
				Check();
			}
		};

		// Puts the task at the back of the queue.
		struct YieldAwaiter {
			TaskNode *Node;

			bool await_ready() const noexcept {
				return IsCancelled(*Node);
			}
			void await_suspend(std::coroutine_handle<> self) const {
				SuspendToQueue(*Node, self);
			}
			void await_resume() const {
				ThrowIfCancelled(*Node);
			}
		};

		// Suspends the task for the length its request asks.
		struct PauseAwaiter {
			TaskNode *Node;
			Pausing Request;

			bool await_ready() const noexcept {
				return IsCancelled(*Node);
			}
			void await_suspend(std::coroutine_handle<> self) const {
				SuspendFor(*Node, self, Request.Length, Request.What);
			}
			void await_resume() const {
				ThrowIfCancelled(*Node);
			}
		};

		// Never suspends. Throws when the task is cancelled.
		struct CancelAwaiter {
			TaskNode *Node;

			bool await_ready() const noexcept {
				return true;
			}
			void await_suspend(std::coroutine_handle<>) const noexcept {}
			void await_resume() const {
				ThrowIfCancelled(*Node);
			}
		};

		template <class T> struct TaskAwaiter;

		// What every coroutine of a task can await.
		struct PromiseBase {
			TaskNode *Node = nullptr;

			template <class T> TaskAwaiter<T> await_transform(Task<T> &&task) const;
			template <class T> ArrivalAwaiter<T> await_transform(const Arrival<T> &arrival) const;
			template <class T> ArrivalTakeAwaiter<T> await_transform(Arrival<T> &&arrival) const;
			CountdownAwaiter await_transform(const Countdown &countdown) const;
			YieldAwaiter await_transform(Yielding) const {
				return {Node};
			}
			PauseAwaiter await_transform(Pausing pause) const {
				return {Node, pause};
			}
			CancelAwaiter await_transform(CheckingCancel) const {
				return {Node};
			}
		};

		// The part of a `Task` promise that does not depend on its value.
		struct TaskPromiseBase : PromiseBase {
			std::coroutine_handle<> Parent;
			std::exception_ptr Failure;

			// Ends a child by continuing the coroutine that awaited it.
			struct Final {
				bool await_ready() const noexcept {
					return false;
				}
				template <class P> void await_suspend(std::coroutine_handle<P> self) const noexcept {
					ContinueWith(*self.promise().Node, self.promise().Parent);
				}
				void await_resume() const noexcept {}
			};

			std::suspend_always initial_suspend() const noexcept {
				return {};
			}
			Final final_suspend() const noexcept {
				return {};
			}
			void unhandled_exception() noexcept {
				Failure = std::current_exception();
			}
		};

		// The promise of a `Task<T>`, holding the value it returns.
		template <class T> struct TaskPromise : TaskPromiseBase {
			std::optional<T> Value;

			Task<T> get_return_object();
			template <class U>
				requires std::constructible_from<T, U &&>
			void return_value(U &&value) {
				Value.emplace(std::forward<U>(value));
			}
		};

		// The promise of a task that returns nothing.
		template <> struct TaskPromise<void> : TaskPromiseBase {
			Task<void> get_return_object();
			void return_void() const noexcept {}
		};

		// The coroutine a scope starts. It owns the callable, so a lambda's
		// captures live exactly as long as the task.
		struct Root {
			// The promise of a root. Nothing awaits it, so it stays suspended at its end.
			struct promise_type : PromiseBase {
				Root get_return_object() {
					return {std::coroutine_handle<promise_type>::from_promise(*this)};
				}
				std::suspend_always initial_suspend() const noexcept {
					return {};
				}
				std::suspend_always final_suspend() const noexcept {
					return {};
				}
				void return_void() const noexcept {}
				// `Drive` catches everything the task can throw.
				void unhandled_exception() const noexcept {
					std::terminate();
				}
			};
			std::coroutine_handle<promise_type> Handle;
		};

		// Takes ownership of `root` and queues it.
		void Launch(ScopeState &scope, std::string_view name, Root root, std::shared_ptr<Slot> result);

		// The value type of a callable that returns `T`, and whether it is a coroutine.
		template <class T> struct Returned {
			using Type = T;
			static constexpr bool IS_TASK = false;
		};

		// A callable that returns a `Task<T>` has the value type `T`.
		template <class T> struct Returned<Task<T>> {
			using Type = T;
			static constexpr bool IS_TASK = true;
		};
		template <class F> using ResultOf = Returned<std::invoke_result_t<std::decay_t<F> &>>;

		template <class F, class T> Root Drive(F body, Arrival<T> result);
	}

	// A coroutine producing a `T`, run by the task that awaits it.
	//
	// It does nothing until awaited, and belongs to whoever holds it. Return one
	// from a function to split a long task into parts; to run things side by
	// side, start them in a `TaskScope`.
	//
	// @warning A coroutine keeps references to its arguments. Pass values.
	template <class T = void> class [[nodiscard]] Task {
	  public:
		// The type the compiler looks for.
		using promise_type = detail::TaskPromise<T>;

		// Takes the coroutine over, leaving `other` empty.
		Task(Task &&other) noexcept : Handle(std::exchange(other.Handle, nullptr)) {}
		Task(const Task &) = delete;
		Task &operator=(const Task &) = delete;
		Task &operator=(Task &&) = delete;
		// Destroys the coroutine, with everything it still holds.
		~Task() {
			if (Handle) Handle.destroy();
		}

	  private:
		friend promise_type;
		friend struct detail::TaskAwaiter<T>;
		explicit Task(std::coroutine_handle<promise_type> handle) : Handle(handle) {}
		std::coroutine_handle<promise_type> Handle;
	};

	// A value that arrives once, from any thread, and the tasks waiting for it.
	//
	// Copies share one value. `TaskScope::Start` returns one for the task's
	// result; make your own for data that comes from outside the task system.
	// `co_await` on a named arrival gives a `const T &` that lives as long as the
	// arrival. `co_await` on a temporary moves the value out.
	template <class T = void> class Arrival {
	  public:
		// @param name What a stall report says a task is waiting for.
		explicit Arrival(std::string_view name) : Held(std::make_shared<detail::ValueSlot<T>>(name)) {}

		// Delivers the value and queues the waiting tasks.
		//
		// @return false when a value or failure was already delivered, and this
		//         one was dropped.
		// @threadsafe
		template <class... U> bool Set(U &&...value) const {
			if (Held->Claimed.exchange(true, std::memory_order_acq_rel)) return false;
			try {
				Held->Value.emplace(std::forward<U>(value)...);
			} catch (...) {
				// The value's own constructor failed, which its waiters must hear.
				Held->Failure = std::current_exception();
			}
			Held->Publish();
			return true;
		}

		// Delivers a failure, rethrown wherever the value is asked for.
		//
		// @return false when a value or failure was already delivered.
		// @threadsafe
		bool Fail(std::exception_ptr failure) const {
			if (Held->Claimed.exchange(true, std::memory_order_acq_rel)) return false;
			Held->Failure = std::move(failure);
			Held->Publish();
			return true;
		}

		// Whether a value or a failure is here. Never waits.
		//
		// @threadsafe
		bool Ready() const {
			return Held->Ready.load(std::memory_order_acquire);
		}

		// Whether what arrived is a failure.
		bool Failed() const {
			return Ready() && Held->Failure != nullptr;
		}

		// The value. Rethrows a failure, and throws `std::logic_error` when
		// nothing has arrived.
		const detail::Stored<T> &Value() const {
			return *Checked().Value;
		}

		// Moves the value out, for the one owner that consumes it.
		detail::Stored<T> Take() const {
			return std::move(*Checked().Value);
		}

	  private:
		friend struct detail::PromiseBase;
		friend class TaskScope;
		detail::ValueSlot<T> &Checked() const;
		std::shared_ptr<detail::ValueSlot<T>> Held;
	};

	// Ready once it has been counted down to zero. Copies share one count.
	class Countdown {
	  public:
		// @param count Arrivals needed. Zero is ready at once.
		// @param name  What a stall report says a task is waiting for.
		Countdown(size_t count, std::string_view name);

		// Counts `arrivals` down. Counting past zero does nothing more.
		//
		// @threadsafe
		void Arrive(size_t arrivals = 1) const;

		// Whether the count reached zero. Never waits.
		//
		// @threadsafe
		bool Ready() const;

	  private:
		friend struct detail::PromiseBase;
		struct State;
		std::shared_ptr<State> Held;
		std::shared_ptr<detail::Slot> AsSlot() const;
	};

	// `co_await Yield()` goes to the back of the queue, so other ready work runs.
	inline detail::Yielding Yield() {
		return {};
	}

	// `co_await Pause(length, what)` continues no sooner than `length` from now.
	//
	// @param what What a stall report says the task is waiting for. A literal.
	inline detail::Pausing Pause(std::chrono::nanoseconds length, std::string_view what = "a pause") {
		return {length, what};
	}

	// Waits until `ready` returns true, asking again every `interval`.
	//
	// For what cannot call `Arrival::Set`: a child process, a channel, a fence.
	// `ready` runs inside the task, so it may use what the task owns. While any
	// task pauses, one background worker watches the clock.
	//
	// @param ready    Asked at once, then after each interval. Must not block.
	// @param what     What a stall report says the task is waiting for. A literal.
	// @param interval How long to leave between questions.
	Task<void> Until(
		std::function<bool()> ready,
		std::string_view what,
		std::chrono::nanoseconds interval = std::chrono::milliseconds(1)
	);

	// Waits for every arrival, then rethrows the first failure in list order.
	//
	// Awaiting each in turn also waits for all of them, but leaves at the first
	// failure while the rest are still running.
	template <class T> Task<void> WhenAll(std::vector<Arrival<T>> arrivals);

	// Owns the tasks it starts.
	//
	// The destructor cancels them and waits until each has ended, so a scope
	// declared after the data its tasks use keeps that data alive long enough.
	// One thread at a time joins or polls a scope.
	class TaskScope {
	  public:
		// @param name     Names the scope in stall reports.
		// @param lane     Where its tasks run.
		// @param category Where the frame graph files their time.
		explicit TaskScope(
			std::string_view name,
			TaskLane lane = TaskLane::Frame,
			core::ProfileCategory category = core::ProfileCategory::Engine
		);
		// Cancels, then drains. A failure nobody asked for is dropped.
		~TaskScope();
		TaskScope(const TaskScope &) = delete;
		TaskScope &operator=(const TaskScope &) = delete;

		// Starts `body` as a task and returns where its result will arrive.
		//
		// `body` is a plain callable or a coroutine returning `Task<T>`. Either
		// way it is kept until the task ends, so a lambda may use its captures
		// after a `co_await`. A task may start others in its own scope.
		//
		// @param name What profiles and stall reports call the task.
		// @param body Called once, on whichever thread takes the task.
		// @threadsafe
		template <class F> auto Start(std::string_view name, F &&body) {
			using T = typename detail::ResultOf<F>::Type;
			Arrival<T> result(name);
			detail::Launch(
				*State, name, detail::Drive<std::decay_t<F>, T>(std::forward<F>(body), result), SlotOf(result)
			);
			return result;
		}

		// Runs this scope's ready tasks on the calling thread until all have
		// ended, sleeping while the rest are elsewhere. Never runs a task of
		// another scope.
		//
		// Rethrows the failure of the earliest started task that failed, as
		// `Jobs::For` does for a range. A cancelled task is not a failure. A
		// join that makes no progress logs what each task is waiting for.
		//
		// @tick
		void Join();

		// Lets the owner's frame move background work along.
		//
		// With workers this only reports finished tasks to the frame graph. With
		// none it runs ready tasks here for about `budget`, at least one slice.
		void Poll(std::chrono::nanoseconds budget = std::chrono::milliseconds(2));

		// Tells every task to stop: waits throw `TaskCancelled`, and tasks that
		// never ran do not start. Work inside a slice stops only if it reads
		// `CancelFlag`. Cannot be undone.
		//
		// @threadsafe
		void Cancel();

		// Set by `Cancel`. Pass it to a long computation that never awaits.
		//
		// @threadsafe
		const std::atomic<bool> &CancelFlag() const;

		// How many started tasks have not ended.
		//
		// @threadsafe
		size_t Outstanding() const;

		// Every task that is not running and what it is waiting for, in the order
		// they were started.
		//
		// @threadsafe
		std::vector<TaskWait> Waiting() const;

	  private:
		template <class T> static std::shared_ptr<detail::Slot> SlotOf(const Arrival<T> &arrival);
		std::unique_ptr<detail::ScopeState> State;
	};

	// --- implementation -------------------------------------------------------

	namespace detail {
		// Throws `std::logic_error` naming the arrival that was read too early.
		[[noreturn]] void ThrowNotReady(const Slot &slot);

		// Runs a child task as part of this one and returns its value.
		template <class T> struct TaskAwaiter {
			TaskNode *Node;
			std::coroutine_handle<TaskPromise<T>> Child;

			TaskAwaiter(TaskNode *node, Task<T> &task) : Node(node), Child(task.Handle) {}

			bool await_ready() const noexcept {
				return false;
			}
			void await_suspend(std::coroutine_handle<> self) const {
				Child.promise().Node = Node;
				Child.promise().Parent = self;
				ContinueWith(*Node, Child);
			}
			T await_resume() const {
				if (Child.promise().Failure) std::rethrow_exception(Child.promise().Failure);
				if constexpr (!std::is_void_v<T>) return std::move(*Child.promise().Value);
			}
		};

		template <class T> TaskAwaiter<T> PromiseBase::await_transform(Task<T> &&task) const {
			return TaskAwaiter<T>(Node, task);
		}
		template <class T> ArrivalAwaiter<T> PromiseBase::await_transform(const Arrival<T> &arrival) const {
			return {{Node, arrival.Held}};
		}
		template <class T> ArrivalTakeAwaiter<T> PromiseBase::await_transform(Arrival<T> &&arrival) const {
			return {{Node, arrival.Held}};
		}
		inline CountdownAwaiter PromiseBase::await_transform(const Countdown &countdown) const {
			return {{Node, countdown.AsSlot()}};
		}

		template <class T> Task<T> TaskPromise<T>::get_return_object() {
			return Task<T>(std::coroutine_handle<TaskPromise>::from_promise(*this));
		}
		inline Task<void> TaskPromise<void>::get_return_object() {
			return Task<void>(std::coroutine_handle<TaskPromise>::from_promise(*this));
		}

		template <class F, class T> Root Drive(F body, Arrival<T> result) {
			try {
				co_await CheckingCancel{};
				if constexpr (ResultOf<F>::IS_TASK) {
					if constexpr (std::is_void_v<T>) {
						co_await body();
						result.Set();
					} else {
						result.Set(co_await body());
					}
				} else if constexpr (std::is_void_v<T>) {
					body();
					result.Set();
				} else {
					result.Set(body());
				}
			} catch (...) {
				// Every failure belongs to whoever reads the result.
				result.Fail(std::current_exception());
			}
		}
	}

	template <class T> detail::ValueSlot<T> &Arrival<T>::Checked() const {
		if (!Ready()) detail::ThrowNotReady(*Held);
		if (Held->Failure) std::rethrow_exception(Held->Failure);
		return *Held;
	}

	template <class T> Task<void> WhenAll(std::vector<Arrival<T>> arrivals) {
		std::exception_ptr first;
		for (const Arrival<T> &arrival : arrivals) {
			try {
				co_await arrival;
			} catch (...) {
				if (!first) first = std::current_exception();
			}
		}
		co_await detail::CheckingCancel{};
		if (first) std::rethrow_exception(first);
	}

	template <class T> std::shared_ptr<detail::Slot> TaskScope::SlotOf(const Arrival<T> &arrival) {
		return arrival.Held;
	}
}
