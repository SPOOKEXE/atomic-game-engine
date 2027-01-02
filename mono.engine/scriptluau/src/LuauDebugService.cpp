// `BreakpointService`, which is the debugger a script can drive.
//
// **A service rather than a host call, and that is what makes it worth
// having.** The editor's own panel writes into `Runtime::Debug()` directly; this
// is the same object reached from Luau, so a *tool* can arm a breakpoint the way
// a person would - which is the whole shape of "put a breakpoint on every line
// that writes this property" and the reason a debugger is worth scripting at
// all.
//
// **Only in a studio.** `RuntimeLimits::Role` says where a script is standing,
// and a shipped server has no business letting a game script take the values of
// another one: a capture copies every local it finds. The service is simply
// absent when the role is not a studio, so `game:GetService("BreakpointService")`
// fails the way an unknown service does rather than answering an object that
// refuses everything.
//
// **A plugin reaches the editor's breakpoints.** Its runtime is not the one the
// game runs in, so with a `BreakpointHost` every edit goes to the editor's list
// and its live runs as well, and every read covers them. Without one the service
// is about its own runtime alone.
//
// ## Two levels, and the split is real rather than decorative
//
// **The high level takes a script instance.** `SetBreakpoint(script, 12)` is
// what a tool has in its hand - it just walked the tree and found a
// `LuaSourceContainer` - and it resolves the instance's `Source` property to the
// chunk name the VM will report. A caller doing that itself would be
// reimplementing the one mapping that has to agree with the runtime.
//
// **The low level takes the chunk name.** `Arm("enemy.luau", 12)` is what the
// editor's panel and a test have: a path typed by a person, or one read out of a
// hit that has already happened. It is also the only form that can name a chunk
// no instance carries - a module required from a file, or a chunk run by
// `Runtime::Run` with a name of its own.
//
// Neither is a wrapper over the other's storage: both name the same place.

#include "LuauBindings.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/script/BreakHistory.hpp>
#include <engine/script/BreakpointHost.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <lualib.h>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::Entity;

		// The debugger this VM writes into, or an error saying there is none.
		//
		// **Null is a real state rather than an impossible one.** A runtime
		// built without one - every game runtime - reaches this only because
		// the service was installed, and the service is only installed in a
		// studio; so this is the belt to the role's braces and it says which of
		// the two failed.
		Debugger &CheckDebugger(lua_State *state) {
			Debugger *breakpoints = UpvalueContext(state).Breakpoints;
			if (breakpoints == nullptr) {
				luaL_errorL(state, "this runtime has no debugger");
			}
			return *breakpoints;
		}

		// The chunk name an argument names, however it was given.
		//
		// **A string is taken as it is and an instance is resolved.** That is
		// the whole of the two levels: a tool holds an instance and the editor
		// holds a path, and making one of them convert first would put the
		// mapping in two places.
		std::string SourceOf(lua_State *state, int index) {
			// **`lua_type`, not `lua_isstring`.** The second answers true for a
			// *number* too, because Lua coerces one - so `SetBreakpoint(7, 1)`
			// armed a breakpoint on a chunk called "7" and reported success. A
			// caller who got the argument order wrong is the likeliest way to
			// write that, and silently accepting it is a breakpoint that never
			// fires with nothing saying why.
			if (lua_type(state, index) == LUA_TSTRING) {
				size_t length = 0;
				const char *text = lua_tolstring(state, index, &length);
				return std::string(text, length);
			}

			void *value = lua_touserdatatagged(state, index, TAG_INSTANCE);
			if (value == nullptr) {
				luaL_typeerrorL(state, index, "Instance or string");
			}

			const Entity instance = *static_cast<Entity *>(value);
			const ecs::Store &store = *UpvalueContext(state).World;

			// `Source` is the path a `LuaSourceContainer` was loaded from, which
			// is exactly what the VM reports as the chunk name. This privileged
			// debugger path deliberately bypasses `InstanceShim`: ordinary scripts
			// must not discover this non-scriptable authoring property.
			Name path;
			if (!store.GetProperty(instance, Name("Source"), &path, sizeof(path))) {
				luaL_errorL(state, "that instance is not a script");
			}

			const std::string_view text = path.Text();
			if (text.empty()) {
				luaL_errorL(state, "that script names no source");
			}
			return std::string(text);
		}

		// The 1-based line an argument names.
		int LineOf(lua_State *state, int index) {
			const int line = static_cast<int>(luaL_checkinteger(state, index));
			if (line < 1) {
				// **Refused rather than clamped**, because a zero is almost
				// always an off-by-one in the caller and a breakpoint silently
				// moved to line one would fire somewhere nobody asked for.
				luaL_errorL(state, "a line number starts at 1, not %d", line);
			}
			return line;
		}

		// The editor this runtime speaks for, or null.
		BreakpointHost *HostOf(lua_State *state) {
			BreakpointHost *const *host = UpvalueContext(state).BreakHost;
			return host != nullptr ? *host : nullptr;
		}

		// Every debugger a read covers: the editor's runs, then this runtime's own.
		std::vector<DebugRun> RunsOf(lua_State *state) {
			std::vector<DebugRun> runs;
			if (const BreakpointHost *host = HostOf(state); host != nullptr) runs = host->Runs();
			runs.push_back(
				{std::string(UpvalueContext(state).World->Name()), 0, false, &CheckDebugger(state)}
			);
			return runs;
		}

		// The breakpoints a tool lists: the editor's when there is one.
		const Debugger &ListOf(lua_State *state) {
			BreakpointHost *host = HostOf(state);
			return host != nullptr ? host->List() : CheckDebugger(state);
		}

		// The place the arguments of a method name: a script or a path, a line and
		// the end line of a span.
		struct Place {
			std::string Source;
			int Line = 0;
			int EndLine = 0;
		};

		Place PlaceOf(lua_State *state, int endIndex = 4) {
			Place place{SourceOf(state, 2), LineOf(state, 3), 0};
			if (!lua_isnoneornil(state, endIndex)) place.EndLine = LineOf(state, endIndex);
			return place;
		}

		// A whole number out of an options table, or `absent` when it is not there.
		uint64_t CountOption(lua_State *state, int options, const char *name, uint64_t absent) {
			lua_getfield(state, options, name);
			uint64_t value = absent;
			if (!lua_isnil(state, -1)) {
				const double given = lua_tonumber(state, -1);
				if (lua_type(state, -1) != LUA_TNUMBER || !(given >= 0.0 && given <= 9007199254740992.0) ||
					given != std::floor(given)) {
					luaL_errorL(state, "%s must be a whole number that is not negative", name);
				}
				value = static_cast<uint64_t>(given);
			}
			lua_pop(state, 1);
			return value;
		}

		bool FlagOption(lua_State *state, int options, const char *name, bool absent) {
			lua_getfield(state, options, name);
			if (!lua_isnil(state, -1) && !lua_isboolean(state, -1))
				luaL_errorL(state, "%s must be a boolean", name);
			const bool value = lua_isnil(state, -1) ? absent : lua_toboolean(state, -1) != 0;
			lua_pop(state, 1);
			return value;
		}

		// Refuses a misspelt option, which would otherwise do nothing in silence.
		void CheckOptions(lua_State *state, int options) {
			static constexpr std::string_view KNOWN[] = {
				"Capture", "Stop", "Profile", "Enabled", "Skip", "Every", "Limit"
			};
			lua_pushnil(state);
			while (lua_next(state, options) != 0) {
				lua_pop(state, 1);
				size_t length = 0;
				const char *name =
					lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &length) : nullptr;
				if (name == nullptr ||
					std::ranges::find(KNOWN, std::string_view(name, length)) == std::end(KNOWN))
					luaL_errorL(state, "'%s' is not a breakpoint option", name != nullptr ? name : "?");
			}
		}

		// Reads an options table into a breakpoint.
		void ReadOptions(lua_State *state, int options, Breakpoint &point) {
			luaL_checktype(state, options, LUA_TTABLE);
			CheckOptions(state, options);
			const bool stop = FlagOption(state, options, "Stop", false);
			const bool profile = FlagOption(state, options, "Profile", point.IsSpan());
			// **Capture unless something else was asked for**, so a table that
			// only sets a filter still records.
			const bool capture = FlagOption(state, options, "Capture", !stop && !profile);
			point.Action = (stop ? BreakAction::Stop : BreakAction::None) |
						   (profile ? BreakAction::Profile : BreakAction::None) |
						   (capture ? BreakAction::Capture : BreakAction::None);
			if (point.Action == BreakAction::None)
				luaL_errorL(state, "a breakpoint needs one of Capture, Stop and Profile");
			point.Enabled = FlagOption(state, options, "Enabled", true);
			point.Filter.Skip = CountOption(state, options, "Skip", 0);
			point.Filter.Every = CountOption(state, options, "Every", 1);
			point.Filter.Limit = CountOption(state, options, "Limit", 0);
			if (point.Filter.Every == 0) luaL_errorL(state, "Every must be at least 1");
		}

		// Adds a breakpoint everywhere this service reaches.
		//
		// **An error rather than a breakpoint that never fires.** A tool that armed
		// one on a TypeScript file and got silence would read it as the debugger
		// being broken; the refusal names the language and the entry that says
		// what closing it would take.
		void AddPoint(lua_State *state, const Breakpoint &point) {
			Debugger &own = CheckDebugger(state);
			if (const std::string_view refused = BreakpointsRefused(point.Source); !refused.empty()) {
				luaL_errorL(
					state, "cannot break in '%s': %s", point.Source.c_str(), std::string(refused).c_str()
				);
			}
			BreakpointHost *host = HostOf(state);
			const bool listed = host == nullptr || host->Add(point);
			if (!own.Add(point) || !listed) {
				luaL_errorL(
					state,
					"no room for another breakpoint: %d is the most",
					static_cast<int>(Debugger::MAXIMUM_BREAKPOINTS)
				);
			}
		}

		// `BreakpointService:SetBreakpoint(scriptOrPath, line, stopOrOptions?)`
		int SetBreakpoint(lua_State *state) {
			Breakpoint point;
			point.Source = SourceOf(state, 2);
			point.Line = LineOf(state, 3);

			// **Capture unless asked otherwise**, which is the safe default: a
			// breakpoint that stopped by surprise would end the script a tool
			// was in the middle of walking.
			if (lua_istable(state, 4))
				ReadOptions(state, 4, point);
			else if (lua_toboolean(state, 4) != 0)
				point.Action = BreakAction::Stop;

			AddPoint(state, point);
			return 0;
		}

		// `BreakpointService:SetSpan(scriptOrPath, startLine, endLine, options?)`
		int SetSpan(lua_State *state) {
			Breakpoint point;
			point.Source = SourceOf(state, 2);
			point.Line = LineOf(state, 3);
			point.EndLine = LineOf(state, 4);
			point.Action = BreakAction::Profile;
			if (point.EndLine == point.Line) luaL_errorL(state, "a span needs two different lines");
			if (!lua_isnoneornil(state, 5)) {
				ReadOptions(state, 5, point);
				if (!Has(point.Action, BreakAction::Profile)) luaL_errorL(state, "a span always profiles");
			}
			AddPoint(state, point);
			return 0;
		}

		// `BreakpointService:RemoveBreakpoint(scriptOrPath, line, endLine?)`
		int RemoveBreakpoint(lua_State *state) {
			Debugger &own = CheckDebugger(state);
			const Place place = PlaceOf(state);
			bool found = own.Remove(place.Source, place.Line, place.EndLine);
			if (BreakpointHost *host = HostOf(state); host != nullptr)
				found = host->Remove(place.Source, place.Line, place.EndLine) || found;
			lua_pushboolean(state, found);
			return 1;
		}

		// `BreakpointService:SetEnabled(scriptOrPath, line, enabled, endLine?)`
		int SetEnabled(lua_State *state) {
			Debugger &own = CheckDebugger(state);
			const Place place = PlaceOf(state, 5);
			const bool enabled = lua_toboolean(state, 4) != 0;
			bool found = own.Enable(place.Source, place.Line, enabled, place.EndLine);
			if (BreakpointHost *host = HostOf(state); host != nullptr)
				found = host->Enable(place.Source, place.Line, enabled, place.EndLine) || found;
			lua_pushboolean(state, found);
			return 1;
		}

		// `BreakpointService:ClearBreakpoints()`
		int ClearBreakpoints(lua_State *state) {
			CheckDebugger(state).Clear();
			if (BreakpointHost *host = HostOf(state); host != nullptr) host->Clear();
			return 0;
		}

		// --- writing fields of the table on top of the stack ---------------------

		void Field(lua_State *state, const char *name, std::string_view text) {
			lua_pushlstring(state, text.data(), text.size());
			lua_setfield(state, -2, name);
		}

		void Field(lua_State *state, const char *name, double number) {
			lua_pushnumber(state, number);
			lua_setfield(state, -2, name);
		}

		void Count(lua_State *state, const char *name, uint64_t number) {
			Field(state, name, static_cast<double>(number));
		}

		void Flag(lua_State *state, const char *name, bool value) {
			lua_pushboolean(state, value);
			lua_setfield(state, -2, name);
		}

		// `BreakpointService:GetBreakpoints()`
		//
		// One table per breakpoint, in the order they were added - which is the
		// order the editor's list draws them in, so a tool and a person are
		// looking at the same thing in the same sequence.
		int GetBreakpoints(lua_State *state) {
			const std::vector<DebugRun> runs = RunsOf(state);
			lua_newtable(state);
			int index = 0;

			for (const Breakpoint &point : ListOf(state).Breakpoints()) {
				uint64_t hits = 0;
				uint64_t places = 0;
				for (const DebugRun &run : runs) {
					if (run.Ended) continue;
					const Breakpoint *live = run.Debug->Find(point.Source, point.Line, point.EndLine);
					if (live == nullptr) continue;
					hits += live->Hits;
					places += live->Places;
				}

				lua_newtable(state);
				Field(state, "Source", point.Source);
				Count(state, "Line", static_cast<uint64_t>(point.Line));
				if (point.IsSpan()) Count(state, "EndLine", static_cast<uint64_t>(point.EndLine));
				Flag(state, "Enabled", point.Enabled);
				Flag(state, "Stops", Has(point.Action, BreakAction::Stop));
				Flag(state, "Captures", point.Action != BreakAction::Profile);
				Flag(state, "Profiles", Has(point.Action, BreakAction::Profile));
				Count(state, "Skip", point.Filter.Skip);
				Count(state, "Every", point.Filter.Every);
				Count(state, "Limit", point.Filter.Limit);
				Count(state, "Hits", hits);
				Count(state, "Places", places);
				lua_rawseti(state, -2, ++index);
			}
			return 1;
		}

		const char *KindName(DebugValueKind kind) {
			switch (kind) {
			case DebugValueKind::Nil:
				return "nil";
			case DebugValueKind::Boolean:
				return "boolean";
			case DebugValueKind::Number:
				return "number";
			case DebugValueKind::String:
				return "string";
			case DebugValueKind::Table:
				return "table";
			case DebugValueKind::Function:
				return "function";
			case DebugValueKind::Other:
				break;
			}
			return "other";
		}

		// A list of captured values as a table. `Name` and `Value` are text;
		// `Number` and `Entries` are there for the kinds that have them.
		void PushValues(lua_State *state, const std::vector<DebugLocal> &values) {
			luaL_checkstack(state, 6, "captured values");
			lua_createtable(state, static_cast<int>(values.size()), 0);
			int at = 0;
			for (const DebugLocal &value : values) {
				lua_newtable(state);
				Field(state, "Name", value.Name);
				Field(state, "Value", value.Value);
				Field(state, "Kind", std::string_view(KindName(value.Kind)));
				if (value.Kind == DebugValueKind::Number) Field(state, "Number", value.Number);
				if (value.Truncated) Flag(state, "Truncated", true);
				if (!value.Entries.empty()) {
					PushValues(state, value.Entries);
					lua_setfield(state, -2, "Entries");
				}
				lua_rawseti(state, -2, ++at);
			}
		}

		// One captured frame as a table.
		void PushFrame(lua_State *state, const DebugFrame &frame) {
			lua_newtable(state);
			Field(state, "Source", frame.Source);
			Field(state, "Function", frame.Function);
			Field(state, "Line", frame.Line);

			// **Locals and upvalues as two lists, not one.** A local is a value
			// this frame made and an upvalue is one it captured; merging them
			// would lose the distinction that makes the second worth capturing.
			PushValues(state, frame.Locals);
			lua_setfield(state, -2, "Locals");
			PushValues(state, frame.Upvalues);
			lua_setfield(state, -2, "Upvalues");
		}

		// The fields a capture and a measured iteration share.
		//
		// `Script` is there only for this runtime's own hits: another world's
		// instance means nothing here.
		void PushOrigin(
			lua_State *state,
			uint64_t hit,
			uint64_t tick,
			double seconds,
			uint32_t thread,
			Entity instance,
			bool own
		) {
			Count(state, "Hit", hit);
			Count(state, "Tick", tick);
			Field(state, "Time", seconds);
			Count(state, "Thread", thread);
			if (own && instance != ecs::NULL_ENTITY) {
				PushInstanceValue(state, instance);
				lua_setfield(state, -2, "Script");
			}
		}

		// One capture as a table.
		void PushHit(lua_State *state, const DebugHit &hit, bool own) {
			lua_newtable(state);
			Field(state, "Source", hit.Source);
			Field(state, "Line", hit.Line);
			PushOrigin(state, hit.HitIndex, hit.Tick, hit.Seconds, hit.Thread, hit.Instance, own);
			lua_createtable(state, static_cast<int>(hit.Frames.size()), 0);
			int frame = 0;
			for (const DebugFrame &record : hit.Frames) {
				PushFrame(state, record);
				lua_rawseti(state, -2, ++frame);
			}
			lua_setfield(state, -2, "Frames");
		}

		// `BreakpointService:GetHits()`
		//
		// The newest captures of every breakpoint, oldest first. `GetHistory` has
		// everything one breakpoint kept.
		int GetHits(lua_State *state) {
			const Debugger &own = CheckDebugger(state);
			lua_newtable(state);
			int index = 0;
			for (const DebugRun &run : RunsOf(state)) {
				for (const DebugHit *hit : run.Debug->Latest()) {
					PushHit(state, *hit, run.Debug == &own);
					lua_rawseti(state, -2, ++index);
				}
			}
			return 1;
		}

		// Pushes one table per run that has a history at a place, filled in by
		// `push(run, point, history)`.
		template <class Push> int PushRuns(lua_State *state, const Place &place, const Push &push) {
			lua_newtable(state);
			int index = 0;
			for (const DebugRun &run : RunsOf(state)) {
				const Breakpoint *point = run.Debug->Find(place.Source, place.Line, place.EndLine);
				const BreakHistory *history = point != nullptr ? run.Debug->HistoryOf(point->Id) : nullptr;
				if (history == nullptr) continue;
				lua_newtable(state);
				Field(state, "World", run.World);
				Flag(state, "Ended", run.Ended);
				Count(state, "Hits", point->Hits);
				push(run, *history);
				lua_rawseti(state, -2, ++index);
			}
			return 1;
		}

		// `BreakpointService:GetHistory(scriptOrPath, line, endLine?)`
		//
		// One entry per run. Each iteration is a hit with `Changed`, the names in
		// the innermost frame that differ from the iteration before it.
		int GetHistory(lua_State *state) {
			const Debugger &own = CheckDebugger(state);
			return PushRuns(state, PlaceOf(state), [&](const DebugRun &run, const BreakHistory &history) {
				Count(state, "Dropped", history.CapturesDropped);
				Count(state, "Skipped", history.CapturesSkipped);
				const HistoryTable table = TabulateHistory(history, DebugFrame::MAXIMUM_VALUES * 2);
				lua_createtable(state, static_cast<int>(table.Rows.size()), 0);
				for (size_t row = 0; row < table.Rows.size(); row++) {
					PushHit(state, *table.Rows[row], run.Debug == &own);
					lua_newtable(state);
					int changed = 0;
					for (size_t column = 0; column < table.Columns.size(); column++) {
						if (!table.At(row, column).Changed) continue;
						const std::string &name = table.Columns[column].Name;
						lua_pushlstring(state, name.data(), name.size());
						lua_rawseti(state, -2, ++changed);
					}
					lua_setfield(state, -2, "Changed");
					lua_rawseti(state, -2, static_cast<int>(row) + 1);
				}
				lua_setfield(state, -2, "Iterations");
			});
		}

		void PushCost(lua_State *state, const IterationCost &cost) {
			for (size_t index = 0; index < static_cast<size_t>(CostMetric::Count); index++) {
				const auto metric = static_cast<CostMetric>(index);
				// Absent rather than zero in a build that cannot measure it.
				if (CostMeasured(cost, metric))
					Field(state, DescribeMetric(metric).Name.data(), CostOf(cost, metric));
			}
		}

		void PushIteration(lua_State *state, const ProfiledIteration &iteration, bool own) {
			lua_newtable(state);
			Count(state, "Index", iteration.Index);
			PushOrigin(
				state,
				iteration.HitIndex,
				iteration.Tick,
				iteration.Seconds,
				iteration.Thread,
				iteration.Instance,
				own
			);
			Field(state, "End", IterationEndName(iteration.End));
			Flag(state, "Nested", iteration.Nested);
			PushCost(state, iteration.Cost);
		}

		// `BreakpointService:GetProfile(scriptOrPath, line, endLine?)`
		//
		// One entry per run: the kept iterations, the worst one, and a summary by
		// metric over all of them.
		int GetProfile(lua_State *state) {
			const Debugger &own = CheckDebugger(state);
			return PushRuns(state, PlaceOf(state), [&](const DebugRun &run, const BreakHistory &history) {
				const bool mine = run.Debug == &own;
				Count(state, "Count", history.Totals.Iterations);
				Count(state, "Nested", history.Totals.Nested);
				Count(state, "Dropped", history.ProfilesDropped);
				Count(state, "Refused", history.Totals.Refused);

				lua_createtable(state, static_cast<int>(history.Profiles.size()), 0);
				int index = 0;
				for (const ProfiledIteration &iteration : history.Profiles) {
					PushIteration(state, iteration, mine);
					lua_rawseti(state, -2, ++index);
				}
				lua_setfield(state, -2, "Iterations");
				if (history.Worst) {
					PushIteration(state, *history.Worst, mine);
					lua_setfield(state, -2, "Worst");
				}

				lua_newtable(state);
				for (const ProfileRow &row : SummariseProfile(history)) {
					if (!row.Measured) continue;
					lua_newtable(state);
					Field(state, "Total", row.Total);
					Field(state, "Mean", row.Mean);
					Field(state, "Min", row.Minimum);
					Field(state, "Max", row.Maximum);
					Field(state, "P95", row.Percentile95);
					lua_setfield(state, -2, DescribeMetric(row.Metric).Name.data());
				}
				lua_setfield(state, -2, "Totals");
			});
		}

		void PushFlame(lua_State *state, const FlameTree &tree, const FlameSymbols &symbols) {
			const std::vector<uint64_t> times = tree.InclusiveNanoseconds();
			const std::vector<uint64_t> bytes = tree.InclusiveBytes();
			lua_createtable(state, static_cast<int>(tree.Nodes.size()), 0);
			for (size_t index = 0; index < tree.Nodes.size(); index++) {
				const FlameNode &node = tree.Nodes[index];
				const FlameSymbol &symbol = symbols.At(node.Symbol);
				lua_newtable(state);
				Field(state, "Name", symbol.Function);
				Field(state, "Source", symbol.Source);
				Field(state, "Line", symbol.Line);
				Field(
					state,
					"Kind",
					std::string_view(
						symbol.Kind == FlameNodeKind::Function	? "function"
						: symbol.Kind == FlameNodeKind::Binding ? "binding"
																: "span"
					)
				);
				// Counted from one, as the list is. A root has none.
				if (node.Parent != UINT32_MAX) Count(state, "Parent", node.Parent + 1);
				Count(state, "Calls", node.Calls);
				Count(state, "SelfNanoseconds", node.SelfNanoseconds);
				Count(state, "TotalNanoseconds", times[index]);
				Count(state, "SelfAllocatedBytes", node.SelfAllocatedBytes);
				Count(state, "TotalAllocatedBytes", bytes[index]);
				Count(state, "SelfAllocations", node.SelfAllocations);
				lua_rawseti(state, -2, static_cast<int>(index) + 1);
			}
		}

		// `BreakpointService:GetFlame(scriptOrPath, line, endLine?, iteration?)`
		//
		// One entry per run, each with `Nodes`: the call tree of one iteration by
		// its `Index`, or of all of them together when none is named. A run that
		// no longer keeps the iteration is left out.
		int GetFlame(lua_State *state) {
			(void)CheckDebugger(state);
			const Place place = PlaceOf(state);
			const bool merged = lua_isnoneornil(state, 5);
			const double wanted = merged ? 0.0 : luaL_checknumber(state, 5);

			lua_newtable(state);
			int at = 0;
			for (const DebugRun &run : RunsOf(state)) {
				const Breakpoint *point = run.Debug->Find(place.Source, place.Line, place.EndLine);
				const BreakHistory *history = point != nullptr ? run.Debug->HistoryOf(point->Id) : nullptr;
				if (history == nullptr || history->Totals.Iterations == 0) continue;
				const FlameTree *tree = merged ? &history->Merged : nullptr;
				for (const ProfiledIteration &iteration : history->Profiles) {
					if (!merged && static_cast<double>(iteration.Index) == wanted) tree = &iteration.Flame;
				}
				if (tree == nullptr && history->Worst && static_cast<double>(history->Worst->Index) == wanted)
					tree = &history->Worst->Flame;
				if (tree == nullptr) continue;
				lua_newtable(state);
				Field(state, "World", run.World);
				Flag(state, "Ended", run.Ended);
				PushFlame(state, *tree, run.Debug->Symbols());
				lua_setfield(state, -2, "Nodes");
				lua_rawseti(state, -2, ++at);
			}
			return 1;
		}

		// `BreakpointService:ClearHits()`
		int ClearHits(lua_State *state) {
			CheckDebugger(state).ClearHits();
			if (BreakpointHost *host = HostOf(state); host != nullptr) host->ClearHits();
			return 0;
		}

		// `BreakpointService:IsArmed()`
		//
		// Whether any breakpoint is switched on, so a tool that arms some in a
		// loop can check that it disarmed them again.
		int IsArmed(lua_State *state) {
			lua_pushboolean(state, CheckDebugger(state).Armed() || ListOf(state).Armed());
			return 1;
		}
	}

	void OpenBreakpointService(lua_State *state) {
		LuauContext &context = ContextOf(state);

		// **Absent rather than refusing**, so `game:GetService` fails the way it
		// does for any service this engine does not provide. A service that
		// existed and answered "not in a game" to everything would be a surface
		// somebody writes against and then finds does nothing where it matters.
		if (!context.Role.Studio || context.Breakpoints == nullptr) {
			return;
		}

		static constexpr LuauServiceMethod METHODS[] = {
			// The high level: a script instance and a line.
			{"SetBreakpoint", SetBreakpoint},
			{"SetSpan", SetSpan},
			{"RemoveBreakpoint", RemoveBreakpoint},
			{"SetEnabled", SetEnabled},
			{"ClearBreakpoints", ClearBreakpoints},
			{"GetBreakpoints", GetBreakpoints},

			// The low level: what was caught, and whether anything is armed.
			{"GetHits", GetHits},
			{"GetHistory", GetHistory},
			{"GetProfile", GetProfile},
			{"GetFlame", GetFlame},
			{"ClearHits", ClearHits},
			{"IsArmed", IsArmed},
		};

		// A global, which is what makes `game:GetService("BreakpointService")`
		// find it - that function resolves a service by looking one up, and
		// every other surface service is the same shape for the same reason.
		ServiceSurface surface;
		surface.Name = "BreakpointService";
		surface.LuauMethods = METHODS;

		InstallService(state, surface);
	}
}
