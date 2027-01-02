#include "LuauBreakpoints.hpp"

#include "LuauFrames.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/HeapThreadCounters.hpp>
#include <engine/core/Log.hpp>

#include <Luau/Bytecode.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <iterator>
#include <ldebug.h>
#include <ldo.h>
#include <lmem.h>
#include <lobject.h>
#include <lstate.h>
#include <lualib.h>
#include <string>
#include <utility>

// This reads and patches the VM's own code. Luau's public `lua_breakpoint` moves
// a breakpoint to the next line that has code and reaches only a function on the
// stack; a debugger has to place one on exactly the line asked for, in functions
// loaded long ago.

namespace engine::script {

	namespace {
		// Where a capture's own strings go, so they are in no measured number.
		constexpr int CAPTURE_CATEGORY = LUA_MEMORY_CATEGORIES - 1;

		// Patched instructions remembered before stale ones are swept out.
		constexpr size_t MAXIMUM_SITES = 65536;

		// Values one capture renders. A frame of nested tables multiplies fast.
		constexpr size_t MAXIMUM_CAPTURED_VALUES = 2048;

		const Closure *FunctionAt(const CallInfo *frame) {
			return ttisfunction(frame->func) ? clvalue(frame->func) : nullptr;
		}

		uint8_t OpAt(const Proto *function, int index) {
			return function->debuginsn != nullptr ? function->debuginsn[index]
												  : static_cast<uint8_t>(LUAU_INSN_OP(function->code[index]));
		}

		// --- the stack, as the profiler reads it -------------------------------

		CallInfo *FrameAt(const void *frames, uint32_t level) {
			// The first record belongs to the thread and holds no function.
			return static_cast<const lua_State *>(frames)->base_ci + 1 + level;
		}

		const LuauContext::Binding *BindingOf(const Closure *function) {
			if (function->c.f != InvokeProfiledBinding || function->nupvalues == 0) return nullptr;
			const TValue *record = &function->c.upvals[0];
			return ttislightuserdata(record) ? static_cast<const LuauContext::Binding *>(pvalue(record))
											 : nullptr;
		}

		const void *KeyAt(const void *frames, uint32_t level) {
			const Closure *function = FunctionAt(FrameAt(frames, level));
			if (function == nullptr) return nullptr;
			if (!function->isC) return function->l.p;
			if (const LuauContext::Binding *binding = BindingOf(function); binding != nullptr) return binding;
			return reinterpret_cast<const void *>(function->c.f);
		}

		uint32_t MarkAt(const void *frames, uint32_t level) {
			CallInfo *frame = FrameAt(frames, level);
			if (const uint32_t mark = FrameMark(frame); mark != 0) return mark;
			auto *state = static_cast<lua_State *>(const_cast<void *>(frames));
			return EnsureFrameMark(ContextOf(state), frame);
		}

		std::string_view SourceOf(const Proto *function) {
			return function->source != nullptr
					   ? AuthoredChunkName({getstr(function->source), function->source->len})
					   : std::string_view{};
		}

		FlameSymbol DescribeAt(const void *frames, uint32_t level) {
			const Closure *function = FunctionAt(FrameAt(frames, level));
			if (function == nullptr) return {"", "(unknown)", 0, FlameNodeKind::Function};
			if (function->isC) {
				if (const LuauContext::Binding *binding = BindingOf(function); binding != nullptr) {
					std::string_view name = binding->Name;
					constexpr std::string_view PREFIX = "binding.luau.";
					if (name.starts_with(PREFIX)) name.remove_prefix(PREFIX.size());
					return {"", std::string(name), 0, FlameNodeKind::Binding};
				}
				const TString *name = function->c.debugname;
				return {"", name != nullptr ? getstr(name) : "(library)", 0, FlameNodeKind::Binding};
			}
			const Proto *code = function->l.p;
			std::string name = code->debugname != nullptr ? getstr(code->debugname)
							   : code->is_vararg && code->nups == 0 && code->linedefined <= 1 ? "(chunk)"
																							  : "(anonymous)";
			return {std::string(SourceOf(code)), std::move(name), code->linedefined, FlameNodeKind::Function};
		}

		ProbeStack StackOf(lua_State *state) {
			return {
				.Thread = state,
				.Depth = static_cast<uint32_t>(state->ci - state->base_ci),
				.Frames = state,
				.Key = KeyAt,
				.Mark = MarkAt,
				.Describe = DescribeAt,
			};
		}

		// What the clock itself takes, in nanoseconds: the middle one of a few
		// dozen readings in a row, so that being descheduled in one is no matter.
		uint64_t ClockLatency() {
			static const uint64_t latency = [] {
				std::array<uint64_t, 65> gaps{};
				uint64_t last = core::Clock::Nanoseconds();
				for (uint64_t &gap : gaps) {
					const uint64_t now = core::Clock::Nanoseconds();
					gap = now - last;
					last = now;
				}
				std::ranges::nth_element(gaps, gaps.begin() + gaps.size() / 2);
				return gaps[gaps.size() / 2];
			}();
			return latency;
		}

		// Whether a reading opens a stretch of profiler work or closes it. The
		// clock is read on the outer side, so the rest of the reading is inside.
		enum class Edge : uint8_t { Start, End };

		ProbeReading Read(const lua_State *state, Edge edge) {
			ProbeReading reading;
			if (edge == Edge::Start) reading.Nanoseconds = core::Clock::Nanoseconds();
			const global_State *global = state->global;
			reading.LiveBytes = global->totalbytes - global->memcatbytes[CAPTURE_CATEGORY];
			if (const auto engine = core::ReadHeapThreadCounters()) {
				reading.EngineMeasured = true;
				reading.EngineAllocatedBytes = engine->AllocatedBytes;
				reading.EngineAllocations = engine->Allocations;
				reading.EngineReleasedBytes = engine->ReleasedBytes;
				reading.EngineReleases = engine->Releases;
			}
			if (edge == Edge::End) reading.Nanoseconds = core::Clock::Nanoseconds();
			return reading;
		}

		ScriptAllocationKind KindOf(int type) {
			switch (type) {
			case LUA_TTABLE:
				return ScriptAllocationKind::Table;
			case LUA_TSTRING:
				return ScriptAllocationKind::String;
			case LUA_TFUNCTION:
				return ScriptAllocationKind::Function;
			case LUA_TUSERDATA:
				return ScriptAllocationKind::Userdata;
			case LUA_TTHREAD:
				return ScriptAllocationKind::Thread;
			case LUA_TBUFFER:
				return ScriptAllocationKind::Buffer;
			default:
				return ScriptAllocationKind::Parts;
			}
		}

		// --- patching ------------------------------------------------------------

		// The first instruction of a line in one function, or -1.
		int FirstOf(const Proto *function, int line) {
			if (function->lineinfo == nullptr) return -1;
			for (int index = 0; index < function->sizecode; index++) {
				// The prologue moves arguments, before any local exists.
				if (OpAt(function, index) == LOP_PREPVARARGS) continue;
				if (luaG_getline(const_cast<Proto *>(function), index) == line) return index;
			}
			return -1;
		}

		// Whether the VM can break in a function. Native code has to be given up
		// first, which needs the backend.
		bool Patchable(const lua_State *state, const Proto *function) {
			return function->lineinfo != nullptr &&
				   (function->execdata == nullptr || state->global->ecb.disable != nullptr);
		}

		struct PatchWork {
			Proto *Function = nullptr;
			int Index = 0;
		};

		// Runs protected: the copy of the opcodes is a VM allocation and may be
		// refused.
		void PatchOne(lua_State *state, void *work) {
			auto &patch = *static_cast<PatchWork *>(work);
			Proto *function = patch.Function;
			if (function->debuginsn == nullptr) {
				uint8_t *copy = luaM_newarray(state, function->sizecode, uint8_t, function->memcat);
				for (int index = 0; index < function->sizecode; index++)
					copy[index] = static_cast<uint8_t>(LUAU_INSN_OP(function->code[index]));
				function->debuginsn = copy;
			}
			// Only the opcode byte moves; the VM reads the arguments from here.
			function->code[patch.Index] = (function->code[patch.Index] & ~0xffu) | LOP_BREAK;
			if (function->execdata != nullptr) state->global->ecb.disable(state, function);
		}

		void Restore(Proto *function) {
			if (function->debuginsn == nullptr) return;
			for (int index = 0; index < function->sizecode; index++)
				function->code[index] = (function->code[index] & ~0xffu) | function->debuginsn[index];
		}

		bool CollectFunction(void *into, lua_Page *, GCObject *object) {
			if (object->gch.tt == LUA_TPROTO)
				static_cast<std::vector<Proto *> *>(into)->push_back(gco2p(object));
			return false;
		}

		void CollectNested(Proto *function, std::vector<Proto *> &into) {
			into.push_back(function);
			for (int index = 0; index < function->sizep; index++)
				CollectNested(function->p[index], into);
		}

		// --- values ------------------------------------------------------------

		int Printed(lua_State *state) {
			luaL_tolstring(state, 1, nullptr);
			return 1;
		}

		void Bound(DebugLocal &value, std::string_view text) {
			value.Truncated = value.Truncated || text.size() > DebugLocal::MAXIMUM_TEXT;
			value.Value.assign(text.substr(0, DebugLocal::MAXIMUM_TEXT));
		}

		// The text `print` would show, without running any script code. A
		// `__tostring` written in Luau could change the world a replay expects.
		void RenderText(lua_State *state, int index, DebugLocal &value) {
			if (luaL_getmetafield(state, index, "__tostring") != 0) {
				const bool native = lua_iscfunction(state, -1) != 0;
				lua_pop(state, 1);
				if (!native) {
					value.Value = luaL_typename(state, index);
					return;
				}
			}
			lua_pushcclosurek(state, Printed, "tostring", 0, nullptr);
			lua_pushvalue(state, index);
			size_t length = 0;
			const char *text =
				lua_pcall(state, 1, 1, 0) == LUA_OK ? lua_tolstring(state, -1, &length) : nullptr;
			if (text != nullptr)
				Bound(value, {text, length});
			else
				value.Value = luaL_typename(state, index);
			lua_pop(state, 1);
		}

		void Render(lua_State *state, int index, int depth, size_t &budget, DebugLocal &value);

		// A table as its first entries, sorted by key so that two captures of one
		// table compare entry by entry.
		void RenderTable(lua_State *state, int index, int depth, size_t &budget, DebugLocal &value) {
			value.Kind = DebugValueKind::Table;
			if (depth >= DebugLocal::MAXIMUM_DEPTH || budget == 0 || lua_checkstack(state, 8) == 0) {
				value.Truncated = lua_rawiter(state, index, 0) >= 0;
				if (value.Truncated) lua_pop(state, 2);
				value.Value = value.Truncated ? "{...}" : "{}";
				return;
			}
			for (int at = 0; (at = lua_rawiter(state, index, at)) >= 0;) {
				if (value.Entries.size() >= DebugLocal::MAXIMUM_ENTRIES || budget == 0) {
					value.Truncated = true;
					lua_pop(state, 2);
					break;
				}
				DebugLocal &entry = value.Entries.emplace_back();
				Render(state, -1, depth + 1, budget, entry);
				lua_pop(state, 1);
				DebugLocal key;
				RenderText(state, lua_absindex(state, -1), key);
				entry.Name =
					lua_type(state, -1) == LUA_TSTRING ? std::move(key.Value) : "[" + key.Value + "]";
				lua_pop(state, 1);
			}
			std::stable_sort(
				value.Entries.begin(),
				value.Entries.end(),
				[](const DebugLocal &left, const DebugLocal &right) {
					const bool leftIndex = left.Name.starts_with('[');
					const bool rightIndex = right.Name.starts_with('[');
					if (leftIndex != rightIndex) return leftIndex;
					if (leftIndex && left.Name.size() != right.Name.size())
						return left.Name.size() < right.Name.size();
					return left.Name < right.Name;
				}
			);

			std::string text = "{";
			for (const DebugLocal &entry : value.Entries) {
				if (text.size() > DebugLocal::MAXIMUM_TEXT) break;
				if (text.size() > 1) text += ", ";
				if (!entry.Name.starts_with('[')) text += entry.Name + " = ";
				text += entry.Value;
			}
			if (!value.Truncated) {
				Bound(value, text + "}");
				return;
			}
			// The mark stays when the text is cut, so that a table with entries left
			// out does not read as one that only has long ones.
			const std::string_view mark = text.size() > 1 ? ", ...}" : "...}";
			value.Value = text.substr(0, DebugLocal::MAXIMUM_TEXT - mark.size());
			value.Value += mark;
		}

		// @param index Absolute or from the top; the stack is left as it was.
		void Render(lua_State *state, int index, int depth, size_t &budget, DebugLocal &value) {
			if (budget > 0) budget--;
			index = lua_absindex(state, index);
			switch (lua_type(state, index)) {
			case LUA_TNIL:
				value.Kind = DebugValueKind::Nil;
				value.Value = "nil";
				return;
			case LUA_TBOOLEAN:
				value.Kind = DebugValueKind::Boolean;
				value.Value = lua_toboolean(state, index) != 0 ? "true" : "false";
				return;
			case LUA_TNUMBER:
				value.Kind = DebugValueKind::Number;
				value.Number = lua_tonumber(state, index);
				RenderText(state, index, value);
				return;
			case LUA_TSTRING: {
				value.Kind = DebugValueKind::String;
				size_t length = 0;
				const char *text = lua_tolstring(state, index, &length);
				Bound(value, {text, length});
				return;
			}
			case LUA_TTABLE:
				RenderTable(state, index, depth, budget, value);
				return;
			case LUA_TFUNCTION:
				value.Kind = DebugValueKind::Function;
				RenderText(state, index, value);
				return;
			default:
				value.Kind = DebugValueKind::Other;
				RenderText(state, index, value);
				return;
			}
		}

		// Walks the stack into a hit record, innermost frame first.
		void CaptureStack(lua_State *state, DebugHit &hit) {
			const int depth = lua_stackdepth(state);
			size_t budget = MAXIMUM_CAPTURED_VALUES;

			for (int level = 0; level < depth; level++) {
				lua_Debug info;
				if (lua_getinfo(state, level, "sln", &info) == 0) continue;
				if (hit.Frames.size() >= DebugHit::MAXIMUM_FRAMES) {
					hit.FramesDropped++;
					continue;
				}

				DebugFrame &frame = hit.Frames.emplace_back();
				frame.Source = AuthoredChunkName(info.short_src);
				frame.Function = info.name != nullptr ? info.name : "";
				frame.Line = info.currentline;

				// Locals and arguments both, because a script author does not
				// distinguish them and the one being looked for is as often a
				// parameter as a `local`.
				for (int slot = 1; frame.Locals.size() < DebugFrame::MAXIMUM_VALUES; slot++) {
					const char *name = lua_getlocal(state, level, slot);
					if (name == nullptr) break;
					DebugLocal &local = frame.Locals.emplace_back();
					local.Name = name;
					Render(state, -1, 0, budget, local);
					lua_pop(state, 1);
				}

				// **The upvalues, which need the function itself on the stack.**
				// `lua_getinfo` with `f` pushes the running function; anything
				// that leaves it there leaks a stack slot per frame, so the pop
				// is unconditional.
				lua_Debug closure;
				if (lua_getinfo(state, level, "f", &closure) == 0) continue;
				for (int slot = 1; frame.Upvalues.size() < DebugFrame::MAXIMUM_VALUES; slot++) {
					const char *name = lua_getupvalue(state, -1, slot);
					if (name == nullptr) break;
					// An unnamed upvalue is one the compiler made, and
					// `lua_getupvalue` reports those as an empty string rather
					// than as null. Numbered, so a reader can tell two apart.
					DebugLocal &upvalue = frame.Upvalues.emplace_back();
					upvalue.Name = *name != '\0' ? name : "(upvalue " + std::to_string(slot) + ")";
					Render(state, -1, 0, budget, upvalue);
					lua_pop(state, 1);
				}
				lua_pop(state, 1);
			}
		}

		// Sends what a scope allocates on one thread to the capture category.
		class CaptureCategory {
		  public:
			explicit CaptureCategory(lua_State *state) : State(state), Before(state->activememcat) {
				state->activememcat = CAPTURE_CATEGORY;
			}
			~CaptureCategory() {
				State->activememcat = Before;
			}
			CaptureCategory(const CaptureCategory &) = delete;
			CaptureCategory &operator=(const CaptureCategory &) = delete;

		  private:
			lua_State *State;
			uint8_t Before;
		};

		LuauBreakpoints &BreaksOf(lua_State *state) {
			return *ContextOf(state).Breaks;
		}
	}

	std::string_view AuthoredChunkName(std::string_view name) {
		if (name.starts_with('=') || name.starts_with('@')) name.remove_prefix(1);
		for (const std::string_view suffix : {" [client]", " [server]", " [host]"}) {
			if (name.ends_with(suffix)) {
				name.remove_suffix(suffix.size());
				break;
			}
		}
		return name;
	}

	void SyncLuauBreakpoints(LuauContext &context) {
		if (context.Breakpoints == nullptr) return;
		if (context.Breaks == nullptr) {
			if (!context.Breakpoints->Armed()) return;
			context.Breaks = std::make_unique<LuauBreakpoints>(context.State);
		}
		context.Breaks->Sync();
	}

	// The clock and the heap read as a hook starts and as it ends, with nothing
	// the hook does measured or patched meanwhile.
	struct LuauBreakpoints::HookScope {
		HookScope(LuauBreakpoints &breaks, lua_State *state) : Breaks(breaks), State(state) {
			Breaks.Inside = true;
			Breaks.Profiler.Enter(Read(State, Edge::Start));
		}
		~HookScope() {
			Breaks.UpdateHooks();
			Breaks.Inside = false;
			Breaks.AllocatingThread = nullptr;
			Breaks.Profiler.Leave(Read(State, Edge::End));
		}
		HookScope(const HookScope &) = delete;
		HookScope &operator=(const HookScope &) = delete;

		LuauBreakpoints &Breaks;
		lua_State *State;
	};

	LuauBreakpoints::LuauBreakpoints(lua_State *main)
		: Main(main), Context(ContextOf(main)), Points(*Context.Breakpoints),
		  Profiler(Points, ClockLatency()) {
		lua_callbacks(main)->debugbreak = OnBreak;
	}

	LuauBreakpoints::~LuauBreakpoints() {
		CloseAll();
		RestoreLoaded();
		lua_callbacks(Main)->debugbreak = nullptr;
	}

	void LuauBreakpoints::CloseAll() {
		if (!Profiler.Active()) return;
		const HookScope hook(*this, Main);
		Profiler.CloseAll();
	}

	void LuauBreakpoints::Sync() {
		if (PatchedRevision == Points.Revision() || Inside) return;
		PatchLoaded();
		if (Profiler.Active()) {
			const HookScope hook(*this, Main);
			Profiler.CloseStale();
		}
	}

	std::vector<Proto *> LuauBreakpoints::RestoreLoaded() {
		std::vector<Proto *> functions;
		luaM_visitgco(Main, &functions, CollectFunction);
		for (Proto *function : functions)
			Restore(function);
		Sites.clear();
		return functions;
	}

	void LuauBreakpoints::PatchLoaded() {
		PatchedRevision = Points.Revision();
		const std::vector<Proto *> functions = RestoreLoaded();
		for (const Breakpoint &point : Points.Breakpoints())
			Points.SetPlaces(point.Id, 0);
		Complete = !Points.Armed() || Patch(functions);
	}

	bool LuauBreakpoints::Patch(std::span<Proto *const> functions) {
		struct Counted {
			uint32_t Starts = 0;
			uint32_t Ends = 0;
		};
		bool complete = true;
		for (const Breakpoint &point : Points.Breakpoints()) {
			Counted placed;
			bool named = false;
			for (Proto *function : functions) {
				if (!Patchable(Main, function) || !Debugger::Names(point, SourceOf(function))) continue;
				named = true;
				for (const bool ends : {false, true}) {
					if (ends && !point.IsSpan()) continue;
					const int index = FirstOf(function, ends ? point.EndLine : point.Line);
					if (index < 0) continue;
					PatchWork work{function, index};
					if (luaD_rawrunprotected(Main, PatchOne, &work) != LUA_OK) {
						ENGINE_WARN(
							"no script memory left to place a breakpoint on {}:{}", point.Source, point.Line
						);
						return true;
					}
					Sites[function->code + index].push_back({point.Id, ends});
					(ends ? placed.Ends : placed.Starts)++;
				}
			}
			if (placed.Starts > 0) Points.SetPlaces(point.Id, point.Places + placed.Starts);
			if (named && (placed.Starts == 0 || (point.IsSpan() && placed.Ends == 0))) complete = false;
		}
		return complete;
	}

	bool LuauBreakpoints::Bind(lua_State *thread) {
		// New code may reuse the address of code that was collected.
		Profiler.ForgetKeys();
		if (!Points.Armed() || lua_iscfunction(thread, -1) != 0) return true;
		if (Sites.size() > MAXIMUM_SITES) {
			PatchLoaded();
			return Complete;
		}
		const TValue *loaded = thread->top - 1;
		if (!ttisfunction(loaded)) return true;
		std::vector<Proto *> functions;
		CollectNested(clvalue(loaded)->l.p, functions);
		// An address here may still be listed for the code that held it before.
		for (const Proto *function : functions) {
			for (int index = 0; index < function->sizecode; index++)
				Sites.erase(function->code + index);
		}
		return Patch(functions);
	}

	uint32_t LuauBreakpoints::ThreadNumber(const lua_State *thread) {
		const auto [found, added] = ThreadNumbers.try_emplace(thread, LastThreadNumber + 1);
		if (added) LastThreadNumber++;
		return found->second;
	}

	void LuauBreakpoints::ThreadDropped(lua_State *thread) {
		ThreadNumbers.erase(thread);
		if (!Profiler.Active()) return;
		if (Inside) {
			Profiler.Dropped(thread);
			return;
		}
		const HookScope hook(*this, Main);
		Profiler.Dropped(thread);
	}

	void LuauBreakpoints::UpdateHooks() {
		if (Profiler.Active() == Hooked) return;
		Hooked = Profiler.Active();
		Context.Measuring = Hooked;
		lua_Callbacks *callbacks = lua_callbacks(Main);
		if (Hooked) {
			BaseInterrupt = callbacks->interrupt;
			callbacks->interrupt = OnInterrupt;
			callbacks->onallocate = OnAllocate;
			callbacks->onfree = OnFree;
			callbacks->preresume = OnResume;
			callbacks->postresume = OnSuspend;
			CollectorStarted = 0;
			StackMoving = false;
			return;
		}
		callbacks->interrupt = BaseInterrupt;
		callbacks->onallocate = nullptr;
		callbacks->onfree = nullptr;
		callbacks->preresume = nullptr;
		callbacks->postresume = nullptr;
	}

	// --- the callbacks -------------------------------------------------------

	void LuauBreakpoints::OnBreak(lua_State *state, lua_Debug *) {
		LuauBreakpoints &breaks = BreaksOf(state);
		// A capture never runs script code, and this keeps that true if a value's
		// native `__tostring` ever does.
		if (breaks.Inside || !breaks.Reach(state)) return;
		// An ordinary script error, which the host already knows how to report -
		// rather than a new state the runtime would have to learn to be in.
		lua_Debug here;
		lua_getinfo(state, 0, "sl", &here);
		const std::string source(AuthoredChunkName(here.short_src));
		luaL_errorL(state, "stopped at a breakpoint: %s:%d", source.c_str(), here.currentline);
	}

	bool LuauBreakpoints::Reach(lua_State *state) {
		// The VM has moved past the patched instruction for the callback.
		const auto site = Sites.find(state->ci->savedpc - 1);
		if (site == Sites.end()) return false;

		const HookScope hook(*this, state);
		const ProbeStack stack = StackOf(state);
		if (Profiler.Metering()) Profiler.Arrive(stack);

		// Spans end before anything starts, so one that begins where another
		// ends is not inside it.
		for (const Touch &touch : site->second) {
			if (touch.Ends) (void)Profiler.Finish(touch.Breakpoint, stack, IterationEnd::SpanEnd);
		}

		bool stops = false;
		std::vector<ProbeStart> starts;
		for (const Touch &touch : site->second) {
			if (touch.Ends) continue;
			Breakpoint *point = Points.FindMutable(touch.Breakpoint);
			if (point == nullptr || !point->Enabled) continue;
			point->Hits++;
			if (Has(point->Action, BreakAction::Profile))
				(void)Profiler.Finish(point->Id, stack, IterationEnd::NextHit);
			if (!point->Filter.Accepts(point->Hits)) continue;
			if (point->Action != BreakAction::Profile &&
				(Has(point->Action, BreakAction::Capture) || Has(point->Action, BreakAction::Stop))) {
				Capture(state, *point);
			}
			if (Has(point->Action, BreakAction::Profile)) starts.push_back(StartOf(state, *point));
			stops = stops || Has(point->Action, BreakAction::Stop);
		}
		for (const ProbeStart &start : starts)
			(void)Profiler.Begin(start, stack);
		return stops;
	}

	ProbeStart LuauBreakpoints::StartOf(lua_State *state, const Breakpoint &point) {
		return {
			.Breakpoint = point.Id,
			.HitIndex = point.Hits,
			.Tick = Context.World->Time().Tick,
			.Seconds = Points.RunSeconds(),
			.Thread = ThreadNumber(state),
			.Instance = ExecutionSource(state),
		};
	}

	void LuauBreakpoints::Capture(lua_State *state, Breakpoint &point) {
		if (++Captured[point.Id] > Debugger::MAXIMUM_CAPTURES_PER_BEAT) {
			Points.SkipCapture(point.Id);
			return;
		}
		const ProbeStart start = StartOf(state, point);
		DebugHit hit;
		hit.Source = SourceOf(clvalue(state->ci->func)->l.p);
		hit.Line = point.Line;
		hit.Instance = start.Instance;
		hit.HitIndex = start.HitIndex;
		hit.Tick = start.Tick;
		hit.Seconds = start.Seconds;
		hit.Thread = start.Thread;
		const CaptureCategory category(state);
		CaptureStack(state, hit);
		Points.Record(point.Id, std::move(hit));
	}

	void LuauBreakpoints::OnInterrupt(lua_State *state, int collector) {
		LuauBreakpoints &breaks = BreaksOf(state);
		// The last interval may close in here, which takes this callback away.
		void (*const base)(lua_State *, int) = breaks.BaseInterrupt;
		if (collector >= 0) {
			// The VM calls this once as a collector step starts and once as it
			// ends, in the middle of an allocation.
			if (!breaks.Inside) {
				const uint64_t now = core::Clock::Nanoseconds();
				if (breaks.CollectorStarted == 0) {
					breaks.CollectorStarted = now;
				} else {
					breaks.Profiler.Collected(now - breaks.CollectorStarted);
					breaks.CollectorStarted = 0;
				}
			}
		} else if (!breaks.Inside && breaks.Profiler.Metering()) {
			const HookScope hook(breaks, state);
			bool returning = false;
			if (isLua(state->ci)) {
				const Proto *function = state->ci->p;
				const auto index = static_cast<int>(state->ci->savedpc - function->code) - 1;
				returning = index >= 0 && OpAt(function, index) == LOP_RETURN;
			}
			breaks.Profiler.Safepoint(StackOf(state), returning);
		}
		base(state, collector);
	}

	void LuauBreakpoints::OnAllocate(
		lua_State *state, void *, size_t oldSize, size_t newSize, uint8_t category, int type, int
	) {
		LuauBreakpoints &breaks = BreaksOf(state);
		const bool moving = std::exchange(breaks.StackMoving, false);
		if (breaks.Inside || category == CAPTURE_CATEGORY) return;
		if (oldSize > 0 && newSize > 0) breaks.Profiler.Moved();
		if (newSize <= oldSize || !breaks.Profiler.Metering()) return;
		if (!moving && (breaks.AllocatingThread != state || breaks.AllocatingFrame != state->ci)) {
			// The function changed since the last allocation, so the call path is
			// brought up to date, outside the measurement.
			const ProbeReading before = Read(state, Edge::Start);
			breaks.Profiler.Settle(StackOf(state));
			breaks.AllocatingThread = state;
			breaks.AllocatingFrame = state->ci;
			breaks.Profiler.Allocated(newSize - oldSize, oldSize == 0, KindOf(type));
			breaks.Profiler.Discount(before, Read(state, Edge::End));
			return;
		}
		breaks.Profiler.Allocated(newSize - oldSize, oldSize == 0, KindOf(type));
	}

	void LuauBreakpoints::OnFree(lua_State *state, void *block) {
		LuauBreakpoints &breaks = BreaksOf(state);
		if (breaks.Inside) return;
		// The frames are read from these two blocks, and the VM still points at
		// the old ones while the allocation callback runs.
		breaks.StackMoving = block == state->base_ci || block == state->stack;
		if (breaks.Profiler.Metering()) breaks.Profiler.Released();
	}

	void LuauBreakpoints::OnResume(lua_State *state) {
		LuauBreakpoints &breaks = BreaksOf(state);
		if (breaks.Inside) return;
		const HookScope hook(breaks, state);
		breaks.Profiler.Resumed(state);
	}

	void LuauBreakpoints::OnSuspend(lua_State *state) {
		LuauBreakpoints &breaks = BreaksOf(state);
		if (breaks.Inside) return;
		const HookScope hook(breaks, state);
		const bool finished = state->status != LUA_YIELD && state->status != LUA_BREAK;
		breaks.Profiler.Suspended(state, finished, finished && state->status != LUA_OK);
	}

	void LuauBreakpoints::CallBegin(lua_State *state) {
		if (Inside || !Profiler.Metering()) return;
		const HookScope hook(*this, state);
		Profiler.Call(StackOf(state));
	}

	void LuauBreakpoints::CallEnd(lua_State *state) {
		if (Inside || !Profiler.Metering()) return;
		const HookScope hook(*this, state);
		Profiler.Leaving(StackOf(state));
	}

	namespace {
		// The stack without the library function the label came through, which is
		// on top and holds no label itself.
		ProbeStack CallerStack(lua_State *state) {
			ProbeStack stack = StackOf(state);
			if (stack.Depth > 1) stack.Depth--;
			return stack;
		}
	}

	void LuauBreakpoints::LabelBegin(lua_State *state, std::string_view label) {
		if (Inside || !Profiler.Metering()) return;
		const HookScope hook(*this, state);
		Profiler.LabelBegin(CallerStack(state), label);
	}

	void LuauBreakpoints::LabelEnd(lua_State *state) {
		if (Inside || !Profiler.Metering()) return;
		const HookScope hook(*this, state);
		Profiler.LabelEnd(CallerStack(state));
	}
}
