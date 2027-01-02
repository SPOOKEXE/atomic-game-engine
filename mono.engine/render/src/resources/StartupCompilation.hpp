#pragma once

// Startup-only mailbox. Native compilation runs as one joined task while the
// window owner pumps events. No renderer state is inspected before that join.
// With no workers it runs on the owner, which pumps between operations.
//
// The work itself builds its pipelines on several threads, each of which calls
// `Start` and `Finish`.

#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/Renderer.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	struct StartupCompilationCancelled {};

	class StartupCompilation {
	  public:
		void Plan(size_t total) {
			std::lock_guard lock(Mutex);
			Total = total;
		}

		// Names what the calling thread does next, outside the planned count.
		//
		// Throws `StartupCompilationCancelled` when the owner has given up.
		void Operation(std::string_view name) {
			std::unique_lock lock(Mutex);
			if (Cancelled) throw StartupCompilationCancelled{};
			Name = name;
			PumpOwner(lock);
		}

		// Begins one of the planned pieces, on any thread, and throws as above. The
		// piece begun first of those still going is the one reported, because the rest
		// wait for it.
		//
		// @param name A literal: it is kept until `Finish`.
		void Start(std::string_view name) {
			std::unique_lock lock(Mutex);
			if (Cancelled) throw StartupCompilationCancelled{};
			Going.push_back(name);
			Name = Going.front();
			PumpOwner(lock);
		}

		void Finish(std::string_view name) {
			std::lock_guard lock(Mutex);
			if (const auto found = std::find(Going.begin(), Going.end(), name); found != Going.end())
				Going.erase(found);
			if (!Going.empty()) Name = Going.front();
			// A cancelled start never reports that it got to the end.
			if (!Cancelled) ++Completed;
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
				if (!accepted && !Cancelled) {
					Cancelled = true;
					// What finished while the owner was answering does not count.
					Completed = Reported;
				}
				if (done) break;
				Changed.wait_for(lock, std::chrono::milliseconds(16), [&] { return Done; });
			}
			scope.Join();
			if (callbackFailure) std::rethrow_exception(callbackFailure);
			if (failure) std::rethrow_exception(failure);
			return accepted && result;
		}

	  private:
		// Lets the owner pump when the work runs on its own thread.
		void PumpOwner(std::unique_lock<std::mutex> &lock) {
			if (Pump == nullptr) return;
			lock.unlock();
			if (Report(*Pump)) return;
			Cancelled = true;
			throw StartupCompilationCancelled{};
		}

		bool Report(const StartupProgressCallback &callback) {
			std::unique_lock lock(Mutex);
			const size_t completed = Completed;
			const size_t total = Total;
			const std::string name = Name;
			Reported = completed;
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
		// The count the last callback was given.
		size_t Reported = 0;
		std::string Name;
		// The pieces begun and not finished, oldest first.
		std::vector<std::string_view> Going;
		bool Cancelled = false;
		bool Done = false;
	};
}
