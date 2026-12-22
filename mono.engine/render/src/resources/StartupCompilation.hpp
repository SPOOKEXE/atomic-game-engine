#pragma once

// Startup-only mailbox. Native compilation runs as one joined task while the
// window owner pumps events. No renderer state is inspected before that join.
// With no workers it runs on the owner, which pumps between operations.

#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/Renderer.hpp>

#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <string>

namespace engine::render {
	struct StartupCompilationCancelled {};

	class StartupCompilation {
	  public:
		void Plan(size_t total) {
			std::lock_guard lock(Mutex);
			Total = total;
		}

		void BeginGroup() {
			std::lock_guard lock(Mutex);
			if (Cancelled) throw StartupCompilationCancelled{};
			if (GroupOpen) ++Completed;
			GroupOpen = true;
		}

		void Operation(std::string_view name) {
			std::unique_lock lock(Mutex);
			if (Cancelled) throw StartupCompilationCancelled{};
			Name = name;
			if (Pump == nullptr) return;
			lock.unlock();
			if (Report(*Pump)) return;
			Cancelled = true;
			throw StartupCompilationCancelled{};
		}

		void Complete() {
			std::lock_guard lock(Mutex);
			if (Cancelled) throw StartupCompilationCancelled{};
			if (GroupOpen) ++Completed;
			GroupOpen = false;
		}

		// Work exceptions cross only after joining. A callback exception also
		// cancels and joins before it propagates to the owner.
		bool Run(const std::function<bool()> &work, const StartupProgressCallback &callback) {
			if (!callback) return work();
			if (parallel::Jobs::WorkerCount() == 0 || parallel::ForceSerialCompute()) {
				return RunOnOwner(work, callback);
			}
			std::exception_ptr failure;
			bool result = false;
			parallel::TaskScope scope(
				"render.startup", parallel::TaskLane::Background, core::ProfileCategory::Assets
			);
			(void)scope.Start("render.startup.compile", [&] {
				try {
					result = work();
				} catch (const StartupCompilationCancelled &) {
					result = false;
				} catch (...) {
					// Preserve allocation and backend failures for owner-thread cleanup.
					failure = std::current_exception();
				}
				std::lock_guard lock(Mutex);
				Done = true;
				Changed.notify_one();
			});
			std::exception_ptr callbackFailure;
			bool accepted = true;
			for (;;) {
				std::unique_lock lock(Mutex);
				const bool done = Done;
				lock.unlock();
				if (!callbackFailure) {
					try {
						accepted = Report(callback) && accepted;
					} catch (...) {
						callbackFailure = std::current_exception();
						accepted = false;
					}
				}
				lock.lock();
				if (!accepted) Cancelled = true;
				if (done) break;
				Changed.wait_for(lock, std::chrono::milliseconds(16), [&] { return Done; });
			}
			scope.Join();
			if (callbackFailure) std::rethrow_exception(callbackFailure);
			if (failure) std::rethrow_exception(failure);
			return accepted && result;
		}

	  private:
		bool Report(const StartupProgressCallback &callback) {
			std::unique_lock lock(Mutex);
			const size_t completed = Completed;
			const size_t total = Total;
			const std::string name = Name;
			lock.unlock();
			return callback({completed, total, name});
		}

		// Cancellation and a callback's exception both leave through the work.
		bool RunOnOwner(const std::function<bool()> &work, const StartupProgressCallback &callback) {
			if (!Report(callback)) return false;
			Pump = &callback;
			bool result = false;
			try {
				result = work();
			} catch (const StartupCompilationCancelled &) {
				return false;
			}
			return Report(callback) && result;
		}

		// Set while the work runs on the thread that must also pump the window.
		const StartupProgressCallback *Pump = nullptr;
		std::mutex Mutex;
		std::condition_variable Changed;
		size_t Completed = 0;
		size_t Total = 0;
		std::string Name;
		bool GroupOpen = false;
		bool Cancelled = false;
		bool Done = false;
	};
}
