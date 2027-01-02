#pragma once

// The JavaScript half of the two-VM surface.
//
// Private to this module, for the same reason `LuauRuntime.hpp` is: no
// `JSRuntime` or `JSContext` reaches a public header, so adding this VM changed
// no caller.

#include <engine/script/Runtime.hpp>

#include <quickjs.h>
#include <unordered_map>
#include <vector>

namespace engine::script {

	class JavaScriptRuntime final : public Runtime {
	  public:
		class EntryGuard {
		  public:
			explicit EntryGuard(const JavaScriptRuntime &runtime);
			EntryGuard(const EntryGuard &) = delete;
			EntryGuard &operator=(const EntryGuard &) = delete;

			operator bool() const;

		  private:
			Runtime::StackGuard Crossing;
		};

		JavaScriptRuntime(ecs::Store &store, const RuntimeLimits &limits);
		~JavaScriptRuntime() override;

		bool Run(std::string_view source, std::string_view name) override;
		DataScriptPackageRunResult RunDataScriptPackage(
			const DataScriptPackageContext &context, std::string_view source, std::string_view entry
		) override;

		bool RunInstance(ecs::Entity instance) override;
		void StopScript(ecs::Entity instance) override;

		bool Heartbeat(float delta) override;
		bool RenderStepped(float delta) override;
		void FireOriginMoved(const core::Vector3 &shift) override;

		Language Which() const override {
			return Language::JavaScript;
		}

		ScriptSurface Surface() const override;

		// The interrupt counter the step budget already maintains.
		//
		// **Nothing is added to the hot path to produce this**, exactly as on
		// the Luau side. It moves in polls of ten thousand safepoints, because
		// QuickJS asks the handler on a fixed divider, and counts large
		// allocations and long native loops as the safepoints they stand for.
		//
		// @return Cumulative steps since this runtime was made.
		uint64_t StepsTaken() const override;
		VmMemorySnapshot MemorySnapshot() const override;

		// --- the host seam ---------------------------------------------------

		void SetHost(HostSurface *host) override;
		bool Invoke(HostCallback callback, HostArguments arguments) override;
		bool Invoke(HostCallback callback, HostArguments arguments, HostValue &result) override;
		bool ResolveHostCall(uint64_t token, bool succeeded, HostValue value, std::string failure) override;
		bool FireHostEvent(ecs::Entity subject, std::string_view event, HostArguments arguments) override;
		void Release(HostCallback callback) override;

	  private:
		bool
		RunSource(std::string_view source, std::string_view name, const HostRole &, ecs::Entity instance);
		// Drains promise reactions until there are none left, or until
		// `RuntimeLimits::JobBudget` of them have run.
		//
		// **The host drives this, and that is the entire reason a JavaScript VM
		// can live inside a deterministic tick.** A runtime that owned its own
		// event loop would resolve work at a point nobody chose.
		//
		// **The bound is what keeps that true.** A reaction may queue a
		// reaction, so an unbounded drain is a tick that never ends.
		//
		// @return `false` when a job threw or the queue outlasted its budget,
		//         with `Error` filled in.
		bool DrainJobs();

		// Logs the promise rejections still unhandled once the jobs drained, each
		// named by the script its stack starts in, and forgets them. A script
		// makes these by the thousand, so past a few only their number is logged.
		void ReportRejections();

		struct Rejection {
			JSValue Promise = JS_UNDEFINED;
			JSValue Reason = JS_UNDEFINED;
		};
		// Rejected promises with no handler yet, in the order they were rejected.
		// One handled since is left undefined, and `RejectionAt` finds it.
		std::vector<Rejection> Rejections;
		std::unordered_map<const void *, size_t> RejectionAt;

		JSRuntime *Vm = nullptr;
		JSContext *Context = nullptr;
		bool PackageUsed = false;
	};
}
