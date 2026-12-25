#pragma once

// Breakpoints and iteration profiling inside one Luau VM.
//
// ## How a breakpoint is placed
//
// The VM has an instruction for it. The first instruction of the line is
// patched in every loaded function that holds the line, and put back when the
// breakpoint goes. A run with a breakpoint in it therefore executes at full
// speed between hits, and a run without one holds no trace of this file.
//
// ## How an iteration is measured
//
// `BreakProfiler` does the arithmetic. This class feeds it from the callbacks
// the VM already has: the interrupt at every call, return and loop turn, the
// two allocation callbacks, and the two around a resume. All of them are
// installed when an interval opens and removed when the last one closes.
//
// What a capture allocates is charged to its own memory category, so no
// measured number contains it.

#include "LuauBindings.hpp"

#include <engine/script/BreakProfiler.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

// The VM's compiled function.
struct Proto;

namespace engine::script {

	// A chunk name without `=` and the execution side, as an author knows it.
	std::string_view AuthoredChunkName(std::string_view name);

	// The part of the debugger that meets the VM. One per runtime, made when its
	// first breakpoint is.
	class LuauBreakpoints {
	  public:
		explicit LuauBreakpoints(lua_State *main);
		~LuauBreakpoints();
		LuauBreakpoints(const LuauBreakpoints &) = delete;
		LuauBreakpoints &operator=(const LuauBreakpoints &) = delete;

		// Patches every loaded function again when the list has changed.
		void Sync();

		// Patches the function on top of `thread`, which has just been loaded.
		// `Sync` was called before the load.
		//
		// @return `false` when a measured line holds no code at this
		//         optimisation level. The caller compiles again at level 0.
		bool Bind(lua_State *thread);

		// A host entry starts, so each breakpoint may capture its share again.
		void BeginBeat() {
			Captured.clear();
		}

		// Ends every open interval, because the run is over.
		void CloseAll();

		// Around an engine binding, called only while `LuauContext::Measuring`.
		//@{
		void CallBegin(lua_State *state);
		void CallEnd(lua_State *state);
		//@}

		// `debug.profilebegin` and `debug.profileend`, under the same condition.
		//@{
		void LabelBegin(lua_State *state, std::string_view label);
		void LabelEnd(lua_State *state);
		//@}

		// A thread was collected.
		void ThreadDropped(lua_State *thread);

	  private:
		// A breakpoint that stands on one instruction.
		struct Touch {
			uint64_t Breakpoint = 0;
			// Whether this is the end line of a span.
			bool Ends = false;
		};

		struct HookScope;

		static void OnBreak(lua_State *state, lua_Debug *record);
		static void OnInterrupt(lua_State *state, int collector);
		static void OnAllocate(
			lua_State *state, void *block, size_t oldSize, size_t newSize, uint8_t category, int type, int tag
		);
		static void OnFree(lua_State *state, void *block);
		static void OnResume(lua_State *state);
		static void OnSuspend(lua_State *state);

		// Runs the breakpoints on the instruction `state` stands on.
		//
		// @return Whether one of them stops the script.
		bool Reach(lua_State *state);
		void Capture(lua_State *state, Breakpoint &point);
		ProbeStart StartOf(lua_State *state, const Breakpoint &point);
		uint32_t ThreadNumber(const lua_State *thread);
		// Installs or removes the callbacks, by whether an interval is open.
		void UpdateHooks();
		void PatchLoaded();
		// Takes every breakpoint out of the code.
		//
		// @return Every loaded function.
		std::vector<Proto *> RestoreLoaded();
		// Places every enabled breakpoint in these functions.
		//
		// @return `false` when a breakpoint names one of their sources and a line
		//         of it holds no code there.
		bool Patch(std::span<Proto *const> functions);

		lua_State *Main = nullptr;
		LuauContext &Context;
		Debugger &Points;
		BreakProfiler Profiler;
		uint64_t PatchedRevision = 0;
		// What `Patch` last answered for every loaded function.
		bool Complete = true;
		// What stands on each patched instruction, by its address.
		std::unordered_map<const void *, std::vector<Touch>> Sites;
		std::unordered_map<uint64_t, uint64_t> Captured;
		std::unordered_map<const void *, uint32_t> ThreadNumbers;
		uint32_t LastThreadNumber = 0;

		void (*BaseInterrupt)(lua_State *, int) = nullptr;
		bool Hooked = false;
		// Whether a hook is running, so nothing it causes is measured.
		bool Inside = false;
		// Whether the block being resized is a thread's own stack, when its
		// frames cannot be read.
		bool StackMoving = false;
		uint64_t CollectorStarted = 0;
		// The function allocations were last charged to.
		const void *AllocatingThread = nullptr;
		const void *AllocatingFrame = nullptr;
	};

	// Patches this VM's code when its breakpoints have changed since the last
	// call. Two loads and a compare when nothing has.
	void SyncLuauBreakpoints(LuauContext &context);
}
