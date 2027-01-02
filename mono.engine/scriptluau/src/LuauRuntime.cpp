#include "LuauRuntime.hpp"

#include "LuauBindings.hpp"
#include "LuauBreakpoints.hpp"
#include "LuauCode.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/AffordanceService.hpp>
#include <engine/script/ContactSignals.hpp>
#include <engine/script/DataScriptExecutor.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ParticleEvents.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/RequirePath.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/SkinContactEvents.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/script/VegetationService.hpp>
#include <engine/scriptluau/Runtime.hpp>

#include <Luau/Ast.h>
#include <Luau/BytecodeBuilder.h>
#include <Luau/CodeGen.h>
#include <Luau/Compiler.h>
#include <Luau/ParseResult.h>
#include <Luau/Parser.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#elif defined(_M_X64)
#include <intrin.h>
#endif
#include <filesystem>
#include <fstream>
#include <limits>
#include <luacode.h>
#include <luacodegen.h>
#include <lualib.h>
#include <sstream>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		// These globals expose live instance properties. Luau's import cache
		// otherwise freezes a non-nil property at chunk load time.
		const char *const *MutableInstanceGlobals() {
			static const std::vector<const char *> names = [] {
				std::vector<const char *> result{"workspace", "game", "script", "SoundService"};
				for (const auto phase : {ServiceAvailability::Always, ServiceAvailability::Studio}) {
					for (const auto &row : ServiceRows(phase)) {
						if (row.Surface != nullptr && !row.Surface().Properties.empty())
							result.push_back(row.Definition.Name);
					}
				}
				result.push_back(nullptr);
				return result;
			}();
			return names.data();
		}

		// Compile options for one chunk, `Run`'s and `require`'s alike.
		//
		// **Game, server and client chunks compile at level 1.** Level 2 inlines
		// small local functions, which then have no frame of their own: a
		// traceback and `debug.info` do not name them. A script that would rather
		// be fast asks for it with `--!optimize 2` in its first lines.
		//
		// A plugin chunk compiles at level 2, with type information for the native
		// backend and the `vector` library as a fast-path builtin. Plugins run in
		// Studio edit mode and never in a replayed world, so their bytecode is free
		// to differ.
		//
		// **A breakpoint compiles its chunk differently, and it has to.** At level
		// 1 the compiler folds constants and drops the instructions their lines
		// would have produced, so `local x = 1` is not a line execution ever
		// arrives at, and a breakpoint on it would sit there never firing while
		// the script plainly ran past it. Such a chunk compiles at level 0 with
		// full debug info. A chunk that is only measured keeps its level, since a
		// cost taken from slower code would be the wrong cost. Every other chunk
		// compiles as it always does.
		lua_CompileOptions ChunkOptions(const LuauContext &context, Debugger::ChunkNeeds needs) {
			lua_CompileOptions options = {};
			options.optimizationLevel = 1;
			options.debugLevel = 1;
			options.mutableGlobals = MutableInstanceGlobals();
			// `Vector3.new(x, y[, z])` with number arguments is the VM's vector
			// builtin, since a `Vector3` is a native vector: no call at all. Any
			// other argument list falls back to the real constructor, and the
			// builtin builds the same three floats, so a replay matches.
			options.vectorLib = "Vector3";
			options.vectorCtor = "new";
			// Read for `--!native` and `@native` code alone: an annotation tells the
			// backend the type it can count on.
			options.vectorType = "Vector3";
			if (context.PluginChunks) {
				options.optimizationLevel = 2;
				options.typeInfoLevel = 1;
				options.vectorLib = "vector";
				options.vectorCtor = "create";
				options.vectorType = "vector";
			}
			if (needs != Debugger::ChunkNeeds::Nothing) options.debugLevel = 2;
			if (needs == Debugger::ChunkNeeds::EveryLine) options.optimizationLevel = 0;
			return options;
		}

		// Bytecode for a chunk the debugger or the source profiler works in, or
		// nothing when it does not compile and `luau_compile` has the error.
		//
		// `--!optimize`, `--!native` and `@native` each set the compiler's level
		// over the one in `options`, and code that was inlined or folded has no
		// place for a breakpoint. So they are taken out of the parsed chunk.
		std::string CompileToBreak(std::string_view source, const lua_CompileOptions &options) {
			struct DropAttributes : Luau::AstVisitor {
				bool visit(Luau::AstExprFunction *function) override {
					function->attributes = {};
					return true;
				}
			} drop;
			Luau::Allocator allocator;
			Luau::AstNameTable names(allocator);
			Luau::ParseResult parsed = Luau::Parser::parse(source.data(), source.size(), names, allocator);
			if (!parsed.errors.empty()) return {};
			parsed.hotcomments.clear();
			parsed.root->visit(&drop);

			// The same struct under two names, as `luau_compile` treats it.
			Luau::CompileOptions same;
			static_assert(sizeof(same) == sizeof(options));
			std::memcpy(static_cast<void *>(&same), &options, sizeof(options));
			try {
				Luau::BytecodeBuilder builder;
				Luau::compileOrThrow(builder, parsed, names, same);
				return builder.getBytecode();
			} catch (const Luau::CompileError &) {
				return {};
			}
		}

		// What the debugger and the source profiler ask of one chunk.
		Debugger::ChunkNeeds NeedsOf(const LuauContext &context, std::string_view chunkName) {
			if (context.Profiler != nullptr && context.Profiler->Enabled())
				return Debugger::ChunkNeeds::EveryLine;
			return context.Breakpoints != nullptr ? context.Breakpoints->NeedsOf(AuthoredChunkName(chunkName))
												  : Debugger::ChunkNeeds::Nothing;
		}

		// The byte code of a chunk, compiled once for every runtime that asks with
		// the same needs. Null when the compiler has no memory left.
		//
		// The settings are all of what `ChunkOptions` and `CompileToBreak` read
		// besides the text: whose runtime it is and what the debugger wants.
		std::shared_ptr<const std::string>
		CodeOf(const LuauContext &context, std::string_view source, Debugger::ChunkNeeds needs) {
			const auto settings =
				static_cast<uint8_t>(static_cast<uint8_t>(needs) << 1 | (context.PluginChunks ? 1 : 0));
			return SharedLuauCode(source, settings, [&] {
				lua_CompileOptions options = ChunkOptions(context, needs);
				std::string bytecode;
				if (needs != Debugger::ChunkNeeds::Nothing) bytecode = CompileToBreak(source, options);
				if (!bytecode.empty()) return bytecode;
				size_t bytecodeSize = 0;
				char *compiled = luau_compile(source.data(), source.size(), &options, &bytecodeSize);
				if (compiled == nullptr) return bytecode;
				bytecode.assign(compiled, bytecodeSize);
				std::free(compiled);
				return bytecode;
			});
		}

		// Whether scripts here may become machine code.
		//
		// **The answer cannot change what a script does.** Native code gives the
		// bits bytecode gives (`patches/luau/native-code.patch`), so a server with
		// the backend and a client without it still build the same world.
		//
		// A client that is nothing else runs what a server it joined sent it, and a
		// data package is text from anywhere. Those two stay on the interpreter, so
		// a stranger's text never reaches the code generator.
		bool MayRunNative(const RuntimeLimits &limits, bool packageOnly) {
			const bool joined = limits.Role.Client && !limits.Role.Server && !limits.Role.Studio;
			return !joined && !packageOnly && luau_codegen_supported() != 0;
		}

		// The most machine code one runtime holds, which its memory limit does not
		// count. A chunk past it runs as bytecode.
		constexpr size_t NATIVE_BLOCK_BYTES = 4u * 1024u * 1024u;
		constexpr size_t NATIVE_TOTAL_BYTES = 64u * 1024u * 1024u;

		// Native code for the chunk just loaded at the top of `thread`, when
		// this runtime may have it and the chunk asked for it with `--!native`
		// or an `@native` function. Anything else stays bytecode.
		//
		// Skipped for a chunk the debugger or the source profiler works in: native
		// code does not single-step and holds no breakpoint.
		void CompileNative(
			LuauContext &context, lua_State *thread, std::string_view source, Debugger::ChunkNeeds needs
		) {
			if (!context.NativeCode || context.Package != nullptr || needs != Debugger::ChunkNeeds::Nothing)
				return;
			// Few scripts ask, so the backend is made for the first that may.
			if (source.find("native") == std::string_view::npos) return;
			ENGINE_PROFILE_CAT("compile native script code", core::ProfileCategory::Script);
			if (!context.NativeStarted) {
				Luau::CodeGen::create(thread, NATIVE_BLOCK_BYTES, NATIVE_TOTAL_BYTES, nullptr, nullptr);
				context.NativeStarted = true;
			}
			Luau::CodeGen::CompilationOptions options;
			options.flags = Luau::CodeGen::CodeGen_OnlyNativeModules;
			options.hooks = NativeVectorHooks();
			Luau::CodeGen::compile(thread, -1, options);
		}

		// Compiles `source` and leaves its function on top of `thread`, with the
		// breakpoints that name it in place.
		//
		// @param error Set when this answers `false`, which leaves nothing behind.
		bool LoadChunk(
			LuauContext &context,
			lua_State *thread,
			const std::string &chunkName,
			std::string_view source,
			Debugger::ChunkNeeds needs,
			std::string &error
		) {
			for (;;) {
				ENGINE_PROFILE_CAT("load script code", core::ProfileCategory::Script);
				const std::shared_ptr<const std::string> bytecode = CodeOf(context, source, needs);
				if (bytecode == nullptr) {
					error = "the compiler produced nothing";
					return false;
				}
				// The older code first, so `Bind` has only this chunk to place.
				SyncLuauBreakpoints(context);
				const int loaded =
					luau_load(thread, chunkName.c_str(), bytecode->data(), bytecode->size(), 0);
				if (loaded != 0) {
					// A compile error arrives as the loaded chunk's value.
					const char *message = ErrorText(thread, -1);
					error = message != nullptr ? message : "could not load the script";
					lua_pop(thread, 1);
					return false;
				}
				if (context.Breaks == nullptr || context.Breaks->Bind(thread) ||
					needs != Debugger::ChunkNeeds::Lines) {
					CompileNative(context, thread, source, needs);
					return true;
				}
				// The optimiser left no code on a measured line.
				needs = Debugger::ChunkNeeds::EveryLine;
				lua_pop(thread, 1);
			}
		}

		// Compiles and loads `source` for `Run` to clone, and keeps it under
		// `key`. Returns its registry ref, or `LUA_NOREF` with `error` set.
		//
		// **Loaded on a thread of its own, with no `script` global.** Luau
		// resolves a chunk's global reads at load time into the compiled
		// functions, so a chunk loaded on a run's thread would carry that
		// run's `script` into every clone. Here `script` resolves to nothing
		// at load, and each clone reads it from its own sandbox as it runs.
		// The cache holds a clone on the main state, so no sandbox outlives
		// its load. Bounded: past the limit it starts again, which costs a
		// recompile and nothing else.
		int LoadSharedChunk(
			lua_State *state,
			const std::string &chunkName,
			std::string_view source,
			std::string key,
			std::string &error
		) {
			constexpr size_t MAXIMUM_CHUNKS = 256;
			LuauContext &context = ContextOf(state);

			lua_State *loader = lua_newthread(state);
			luaL_sandboxthread(loader);
			if (!LoadChunk(context, loader, chunkName, source, Debugger::ChunkNeeds::Nothing, error)) {
				lua_pop(state, 1);
				return LUA_NOREF;
			}

			if (context.LoadedChunks.size() >= MAXIMUM_CHUNKS) {
				for (const auto &[text, reference] : context.LoadedChunks)
					lua_unref(state, reference);
				context.LoadedChunks.clear();
			}
			lua_xpush(loader, state, -1);
			lua_clonefunction(state, -1);
			const int reference = lua_ref(state, -1);
			lua_pop(state, 3);
			context.LoadedChunks.emplace(std::move(key), reference);
			return reference;
		}

		// What the VM is allowed to hold, how far it may run, and everything it
		// can reach.
		//
		// Carried in the state's userdata rather than in a static, so two
		// runtimes in one process have two of everything - which is what makes
		// "one runtime, one world" a property of the arrangement rather than a
		// rule somebody has to remember.
		struct Bounds {
			size_t MemoryLimit = 0;
			size_t MemoryHeld = 0;
			// Held bytes past which the next safepoint runs a full collection.
			// See `CollectUnderPressure`.
			size_t CollectAbove = SIZE_MAX;
			bool CollectPending = false;
			bool Collecting = false;
			uint64_t LiveBlocks = 0;
			size_t PeakMemoryHeld = 0;
			uint64_t GrowthBytes = 0;
			uint64_t GrowthOps = 0;
			bool GrowthCountersValid = true;
			uint64_t StepBudget = 0;

			// Only ever goes up, so a difference of two readings is what one
			// script cost. `StepsBase` is where the call now running started,
			// and the budget is the difference between the two.
			uint64_t StepsTaken = 0;
			uint64_t StepsBase = 0;

			// The profiler's last stack sample: thread, call depth and time.
			const lua_State *ProfileThread = nullptr;
			int ProfileDepth = -1;
			uint64_t ProfileSampled = 0;
			// Steps at an unchanged depth since the clock was last read.
			uint32_t ProfileSteps = 0;

			LuauContext Context;
		};

		Bounds &BoundsOf(lua_State *state) {
			return *static_cast<Bounds *>(lua_getthreaddata(lua_mainthread(state)));
		}

		// What a large allocation is charged against the step budget: about what
		// clearing or copying it costs.
		constexpr size_t CHARGED_ALLOCATION = 4096;
		constexpr size_t BYTES_PER_STEP = 64;

		// Luau's allocator hook, with a ceiling.
		//
		// Refusing an allocation is how a script is told it has run out; Luau
		// turns a null return into an ordinary script error, so the host sees a
		// failed `Run` rather than a `bad_alloc` from somewhere in the middle
		// of an interpreter.
		void *Allocate(void *context, void *pointer, size_t oldSize, size_t newSize) {
			auto *bounds = static_cast<Bounds *>(context);

			if (newSize == 0) {
				bounds->MemoryHeld -= oldSize;
				if (pointer != nullptr) {
					bounds->LiveBlocks--;
				}
				std::free(pointer);
				return nullptr;
			}

			const size_t held = bounds->MemoryHeld - oldSize + newSize;
			if (held > bounds->CollectAbove && !bounds->Collecting) {
				bounds->CollectPending = true;
			}
			if (bounds->MemoryLimit != 0 && held > bounds->MemoryLimit) {
				return nullptr;
			}

			const bool newBlock = pointer == nullptr;
			void *resized = std::realloc(pointer, newSize);
			if (resized == nullptr) {
				return nullptr;
			}

			bounds->MemoryHeld = held;
			if (newBlock) {
				bounds->LiveBlocks++;
			}
			bounds->PeakMemoryHeld = std::max(bounds->PeakMemoryHeld, held);
			// A megabyte asked for in one instruction is not one step of work.
			if (newSize > oldSize && newSize - oldSize >= CHARGED_ALLOCATION) {
				bounds->StepsTaken += (newSize - oldSize) / BYTES_PER_STEP;
			}
			if (newSize > oldSize && bounds->GrowthCountersValid) {
				const auto growth = static_cast<uint64_t>(newSize - oldSize);
				if (growth > std::numeric_limits<uint64_t>::max() - bounds->GrowthBytes ||
					bounds->GrowthOps == std::numeric_limits<uint64_t>::max()) {
					bounds->GrowthCountersValid = false;
				} else {
					bounds->GrowthBytes += growth;
					bounds->GrowthOps++;
				}
			}
			if (newSize > oldSize && bounds->Context.Profiler != nullptr) {
				bounds->Context.Profiler->RecordAllocation(newSize - oldSize);
			}
			return resized;
		}

		// Sets the held size that triggers the next pressure collection: three
		// quarters of the limit, or halfway from what is held now to the limit
		// when that is higher, so a heap that is mostly live does not collect
		// at every safepoint.
		void ArmPressureCollection(Bounds &bounds) {
			if (bounds.MemoryLimit == 0) {
				bounds.CollectAbove = SIZE_MAX;
				return;
			}
			const size_t quarters = bounds.MemoryLimit / 4u * 3u;
			const size_t halfway =
				bounds.MemoryHeld +
				(bounds.MemoryLimit - std::min(bounds.MemoryHeld, bounds.MemoryLimit)) / 2u;
			bounds.CollectAbove = std::max(quarters, halfway);
		}

		// Runs a full collection when the heap nears its limit.
		//
		// Luau's incremental collector lets the heap reach about twice the live
		// size before a cycle ends, so a script with 40 MB live would hit a
		// 64 MiB limit on garbage alone. The allocator only raises a flag: a
		// collection from inside an allocation can shrink the running thread's
		// stack under the interpreter's cached frame pointer. The interrupt is a
		// safepoint where the VM reloads that pointer, so the collection runs
		// here, before the allocation that would have been refused.
		void CollectUnderPressure(lua_State *state, Bounds &bounds) {
			bounds.CollectPending = false;
			bounds.Collecting = true;
			lua_gc(state, LUA_GCCOLLECT, 0);
			bounds.Collecting = false;
			ArmPressureCollection(bounds);
		}

		void RefuseOverspent(lua_State *state, const Bounds &bounds) {
			if (bounds.StepBudget != 0 && bounds.StepsTaken - bounds.StepsBase > bounds.StepBudget) {
				luaL_errorL(state, "script exceeded its step budget");
			}
		}

		// Called at loop back-edges, calls and returns.
		//
		// This is what bounds `while true do end`. It counts rather than reading
		// a clock deliberately: a wall-clock deadline makes whether a script
		// finished depend on how busy the machine was, and a recorded run would
		// then replay differently on a slower one - the desync rule 5 names.
		//
		// **Once tripped it stays tripped until the next call moves
		// `StepsBase`.** Zeroing the counter here was two bugs at once: a
		// `pcall` around the runaway caught the error and the loop that
		// followed got a whole fresh budget, so a script could run for as long
		// as it liked one trip at a time; and `StepsTaken` lost exactly the
		// script that had spent the most, which is the one a profile panel is
		// being read to find.
		void Interrupt(lua_State *state, int gc) {
			// Luau also calls this hook while assisting the collector. Counting that
			// work charges the host for VM maintenance, and raising from it can enter
			// the collector again while the error string is being built.
			if (gc >= 0) {
				return;
			}

			Bounds &bounds = BoundsOf(state);
			if (bounds.CollectPending) {
				CollectUnderPressure(state, bounds);
			}
			bounds.StepsTaken++;
			RefuseOverspent(state, bounds);
		}

		// Within one function the stack is the same until its depth changes, so a
		// step at an unchanged depth and thread samples at most this often. Every
		// call and return moves the depth, so each function is still sampled on
		// entry and elapsed time is still charged to the right leaf.
		constexpr uint64_t PROFILE_SAMPLE_NANOSECONDS = 20'000;
		constexpr uint32_t PROFILE_CLOCK_STEPS = 256;

		void SampleProfileStack(lua_State *state, ScriptProfiler &profiler, uint64_t now) {
			std::array<ScriptProfileFrame, 64> stack;
			const int depth = std::min(lua_stackdepth(state), static_cast<int>(stack.size()));
			size_t count = 0;
			for (int level = depth - 1; level >= 0; level--) {
				lua_Debug info;
				if (lua_getinfo(state, level, "sln", &info) == 0) {
					continue;
				}
				stack[count++] = ScriptProfileFrame{
					.Source = AuthoredChunkName(info.short_src),
					.Function = info.name != nullptr ? info.name : "",
					.Line = info.currentline,
				};
			}
			profiler.Sample(state, std::span<const ScriptProfileFrame>(stack.data(), count), now);
		}

		// Called after every instruction while the source profiler is on, and
		// never otherwise. Breakpoints do not use it; see `LuauBreakpoints.hpp`.
		void DebugStep(lua_State *state, lua_Debug *) {
			Bounds &bounds = BoundsOf(state);
			if (ScriptProfiler *profiler = bounds.Context.Profiler;
				profiler != nullptr && profiler->Enabled()) {
				const int depth = lua_stackdepth(state);
				const bool moved = state != bounds.ProfileThread || depth != bounds.ProfileDepth;
				// The clock itself costs more than a step, so a step that stays in
				// one function reads it only every so many steps.
				if (moved || ++bounds.ProfileSteps >= PROFILE_CLOCK_STEPS) {
					bounds.ProfileSteps = 0;
					const uint64_t now = core::Clock::Nanoseconds();
					if (moved || now - bounds.ProfileSampled >= PROFILE_SAMPLE_NANOSECONDS) {
						bounds.ProfileThread = state;
						bounds.ProfileDepth = depth;
						bounds.ProfileSampled = now;
						SampleProfileStack(state, *profiler, now);
					}
				}
			}
		}

		int Print(lua_State *state) {
			std::string line;
			const int count = lua_gettop(state);

			for (int index = 1; index <= count; index++) {
				if (index > 1) {
					line += '\t';
				}

				// `luaL_tolstring` honours `__tostring`, so an instance prints
				// its name and a Vector3 its components rather than an address.
				size_t length = 0;
				const char *text = luaL_tolstring(state, index, &length);
				line.append(text, length);
				lua_pop(state, 1);
			}

			ENGINE_INFO("[script] {}", line);
			return 0;
		}

		int PackageDeferred(lua_State *state) {
			luaL_errorL(state, "data-script packages may not schedule deferred work");
			return 0;
		}

		int PackageSeedStream(lua_State *state) {
			const auto *package = ContextOf(state).Package;
			if (package == nullptr) {
				luaL_errorL(state, "Package is unavailable");
				return 0;
			}
			const char *name = luaL_checkstring(state, 1);
			const std::string value = std::to_string(package->SeedStream(name));
			lua_pushlstring(state, value.data(), value.size());
			return 1;
		}

		int PackageAsset(lua_State *state) {
			const auto *package = ContextOf(state).Package;
			if (package == nullptr) {
				luaL_errorL(state, "Package is unavailable");
				return 0;
			}
			const char *path = luaL_checkstring(state, 1);
			const auto bytes = package->Asset(path);
			if (!bytes) {
				luaL_errorL(state, "Package asset is not declared");
				return 0;
			}
			lua_pushlstring(state, reinterpret_cast<const char *>(bytes->data()), bytes->size());
			return 1;
		}

		void PushPackageValue(lua_State *state, const DataScriptScalar &value) {
			switch (value.Type) {
			case DataScriptScalar::Kind::Boolean:
				lua_pushboolean(state, value.Boolean);
				break;
			case DataScriptScalar::Kind::Integer: {
				const std::string integer = std::to_string(value.Integer);
				lua_pushlstring(state, integer.data(), integer.size());
			} break;
			case DataScriptScalar::Kind::Number:
				lua_pushnumber(state, value.Number);
				break;
			case DataScriptScalar::Kind::String:
				lua_pushlstring(state, value.String.data(), value.String.size());
				break;
			}
		}

		void OpenDataPackage(lua_State *state) {
			const auto *context = ContextOf(state).Package;
			if (context == nullptr) return;
			lua_newtable(state);
			const std::string seed = std::to_string(context->Manifest().Seed);
			lua_pushlstring(state, seed.data(), seed.size());
			lua_setfield(state, -2, "seed");
			lua_newtable(state);
			for (const DataScriptParameter &parameter : context->Manifest().Parameters) {
				PushPackageValue(state, parameter.Value);
				lua_setfield(state, -2, parameter.Name.c_str());
			}
			lua_setreadonly(state, -1, 1);
			lua_setfield(state, -2, "parameters");
			lua_pushcfunction(state, PackageSeedStream, "seedStream");
			lua_setfield(state, -2, "seedStream");
			lua_pushcfunction(state, PackageAsset, "asset");
			lua_setfield(state, -2, "asset");
			lua_setreadonly(state, -1, 1);
			lua_setglobal(state, "Package");

			lua_newtable(state);
			for (const char *name : {"wait", "defer", "delay", "spawn"}) {
				lua_pushcfunction(state, PackageDeferred, name);
				lua_setfield(state, -2, name);
			}
			lua_setreadonly(state, -1, 1);
			lua_setglobal(state, "task");
		}

		// The libraries every script gets.
		//
		// Luau's **`os`** reads the machine's clock, and a script branching on
		// that produces a run that does not replay. `OpenClock` installs an `os`
		// of its own that reads the world's anchored clock instead, and `debug`,
		// which a data-script package does not get.
		void OpenSafeLibraries(lua_State *state) {
			static const luaL_Reg libraries[] = {
				{"", luaopen_base},
				{LUA_COLIBNAME, luaopen_coroutine},
				{LUA_TABLIBNAME, luaopen_table},
				{LUA_STRLIBNAME, luaopen_string},
				{LUA_MATHLIBNAME, luaopen_math},
				{LUA_BITLIBNAME, luaopen_bit32},
				{LUA_UTF8LIBNAME, luaopen_utf8},
				{LUA_BUFFERLIBNAME, luaopen_buffer},
				{LUA_VECLIBNAME, luaopen_vector},
			};

			for (const luaL_Reg &library : libraries) {
				lua_pushcfunction(state, library.func, nullptr);
				lua_pushstring(state, library.name);
				lua_call(state, 1, 0);
			}
		}

		// The string keys of the table at `index`, for `Runtime::Surface`.
		//
		// **A raw walk, so a table whose members come from an `__index`
		// function answers empty rather than answering wrongly.** That is the
		// honest result: `Enum` and every instance userdata resolve their
		// members in C++, and there is nothing there to enumerate. The editor
		// fills those from `ecs::EnumTable` and `ecs::Classes`, which actually
		// know.
		std::vector<std::string> TableMembers(lua_State *state, const int index) {
			std::vector<std::string> members;
			if (lua_type(state, index) != LUA_TTABLE) {
				return members;
			}

			// Absolute, because pushing the key below moves a negative one.
			const int table = lua_absindex(state, index);

			lua_pushnil(state);
			while (lua_next(state, table) != 0) {
				if (lua_type(state, -2) == LUA_TSTRING) {
					members.emplace_back(lua_tostring(state, -2));
				}
				lua_pop(state, 1);
			}
			return members;
		}
	}

	LuauContext &ContextOf(lua_State *state) {
		return BoundsOf(state).Context;
	}

	void GrantHostEntryBudget(lua_State *state) {
		BoundsOf(state).StepsBase = BoundsOf(state).StepsTaken;
	}

	std::string ExecutionChunkName(LuauContext &context, std::string_view name, HostRole role) {
		const std::string chunk =
			"=" + std::string(name) +
			(context.BareChunkNames ? ""
									: (role.Server ? (role.Client ? " [host]" : " [server]") : " [client]"));
		context.SourceRoles.insert_or_assign(chunk, role);
		return chunk;
	}

	LuauContext &UpvalueContext(lua_State *state) {
		return *static_cast<LuauContext *>(lua_tolightuserdata(state, lua_upvalueindex(2)));
	}

	namespace {
		// A host entry starts, and each breakpoint may capture its share again.
		void BeginBreakpointBeat(LuauContext &context) {
			SyncLuauBreakpoints(context);
			if (context.Breaks != nullptr) context.Breaks->BeginBeat();
		}
	}

	void PrepareProfiledResume(lua_State *state, lua_State *from) {
		LuauContext &context = ContextOf(state);
		++context.ResumeDepth;
		// The editor writes its breakpoints straight into the runtime's list.
		if (context.Breakpoints != nullptr && context.Breakpoints->Revision() != 0)
			SyncLuauBreakpoints(context);
		if (context.Profiler == nullptr || !context.Profiler->Enabled()) return;

		// A new execution samples its first step whatever the depth.
		BoundsOf(state).ProfileThread = nullptr;
		context.Profiler->Begin(state, core::Clock::Nanoseconds(), from);
		lua_singlestep(state, 1);
	}

	void FinishProfiledResume(lua_State *state, int status) {
		LuauContext &context = ContextOf(state);
		if (!context.Spans.Empty()) {
			FlushBindingRecords(context);
			context.Spans.CloseFrom(context.ResumeDepth);
		}
		if (context.ResumeDepth > 0) --context.ResumeDepth;
		if (context.Profiler == nullptr || !context.Profiler->Enabled()) return;

		lua_singlestep(state, 0);
		context.Profiler->End(state, core::Clock::Nanoseconds(), status == LUA_YIELD);
	}

	namespace {
		// A timestamp for the frame graph's binding records, in the units
		// `BindingTicksToNanoseconds` converts. The cycle counter where there is
		// one: two clock reads per call were most of what recording cost.
		uint64_t BindingTicks() {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
			return __rdtsc();
#else
			return core::Clock::Nanoseconds();
#endif
		}

		// Both clocks read once as the program loads, so the rate below is
		// measured over the whole run rather than over the first call.
		const struct {
			uint64_t Ticks = BindingTicks();
			uint64_t Nanoseconds = core::Clock::Nanoseconds();
		} BINDING_CLOCK_BASE;

		// Converts a sum of `BindingTicks` intervals to nanoseconds, by the
		// rate the counter and the clock have kept since the program loaded.
		uint64_t BindingTicksToNanoseconds(uint64_t ticks) {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
			const uint64_t elapsedTicks = BindingTicks() - BINDING_CLOCK_BASE.Ticks;
			const uint64_t elapsedNanoseconds = core::Clock::Nanoseconds() - BINDING_CLOCK_BASE.Nanoseconds;
			if (elapsedTicks == 0 || elapsedNanoseconds == 0) return 0;
			return static_cast<uint64_t>(
				static_cast<double>(ticks) * static_cast<double>(elapsedNanoseconds) /
				static_cast<double>(elapsedTicks)
			);
#else
			return ticks;
#endif
		}
	}

	namespace {
		// Calls a binding and records its time for the frame graph and the source
		// profiler, when either is on.
		int InvokeRecordedBinding(lua_State *state, LuauContext &context, LuauContext::Binding &binding) {
			const bool frameGraph = core::FrameGraph::RecordsOnThisThread();
			const bool sourceProfile = context.Profiler != nullptr && context.Profiler->Enabled();
			if (!frameGraph && !sourceProfile) {
				return binding.Function(state);
			}

			if (frameGraph && !binding.Pending) {
				binding.Pending = true;
				context.PendingBindings.push_back(&binding);
			}

			// The frame graph alone times every call up to `FULLY_TIMED` in a flush
			// and one in `SAMPLE_EVERY` after that, and the flush scales the timed
			// sum by the calls. Two counter reads cost a fifth of an instance
			// binding's time, and one called five thousand times a frame was
			// timed five thousand times to give one number.
			constexpr uint32_t FULLY_TIMED = 32;
			constexpr uint32_t SAMPLE_EVERY = 16;
			const uint32_t call = frameGraph ? binding.PendingCalls++ : 0;
			if (!sourceProfile && call >= FULLY_TIMED && call % SAMPLE_EVERY != 0)
				return binding.Function(state);

			// The source profiler wants each call in nanoseconds, so it pays for
			// the clock; the frame graph alone sums ticks and converts at the flush.
			const uint64_t started = sourceProfile ? core::Clock::Nanoseconds() : BindingTicks();
			const int results = binding.Function(state);
			const uint64_t elapsed = (sourceProfile ? core::Clock::Nanoseconds() : BindingTicks()) - started;
			if (frameGraph) {
				(sourceProfile ? binding.PendingNanoseconds : binding.PendingTicks) += elapsed;
				binding.TimedCalls++;
			}
			if (sourceProfile) {
				context.Profiler->RecordBinding(state, binding.Name, elapsed, lua_status(state) == LUA_YIELD);
			}
			return results;
		}
	}

	int InvokeProfiledBinding(lua_State *state) {
		auto *binding = static_cast<LuauContext::Binding *>(lua_tolightuserdata(state, lua_upvalueindex(1)));
		if (binding == nullptr || binding->Function == nullptr) {
			luaL_errorL(state, "script binding is unavailable");
			return 0;
		}

		LuauContext &context = ContextOf(state);
		if (context.Measuring) {
			// A raised error skips the second call, and the next safepoint finds
			// the binding gone from the stack.
			context.Breaks->CallBegin(state);
			const int results = InvokeRecordedBinding(state, context, *binding);
			if (context.Measuring) context.Breaks->CallEnd(state);
			return results;
		}
		return InvokeRecordedBinding(state, context, *binding);
	}

	namespace {
		// Flushes the binding records a runtime entry made as it returns, under
		// the span that called the entry.
		struct BindingRecordFlush {
			LuauContext &Context;
			~BindingRecordFlush() {
				FlushBindingRecords(Context);
			}
		};
	}

	void FlushBindingRecords(LuauContext &context) {
		for (LuauContext::Binding *binding : context.PendingBindings) {
			const uint64_t timed =
				binding->PendingNanoseconds + BindingTicksToNanoseconds(binding->PendingTicks);
			// A call that raised was counted and never timed.
			const uint64_t nanoseconds =
				binding->TimedCalls == 0 ? 0
				: binding->TimedCalls >= binding->PendingCalls
					? timed
					: static_cast<uint64_t>(
						  static_cast<double>(timed) * binding->PendingCalls / binding->TimedCalls
					  );
			const float milliseconds = static_cast<float>(nanoseconds) / 1'000'000.0f;
			core::FrameGraph::RecordNamed(
				"luau binding", binding->Name, core::ProfileCategory::Script, milliseconds
			);
			binding->PendingNanoseconds = 0;
			binding->PendingTicks = 0;
			binding->PendingCalls = 0;
			binding->TimedCalls = 0;
			binding->Pending = false;
		}
		context.PendingBindings.clear();
	}

	void SpendLuauSteps(lua_State *state, uint64_t steps) {
		if (steps == 0) return;
		Bounds &bounds = BoundsOf(state);
		// Held to what refuses the script, so no cost can carry the counter round.
		if (bounds.StepBudget != 0) steps = std::min(steps, bounds.StepBudget + 1);
		bounds.StepsTaken += steps;
		RefuseOverspent(state, bounds);
	}

	LuauRuntime::LuauRuntime(ecs::Store &store, const RuntimeLimits &limits) : Runtime(store, limits) {
		auto *bounds = new Bounds();
		bounds->MemoryLimit = limits.MemoryBytes;
		ArmPressureCollection(*bounds);
		bounds->StepBudget = limits.StepBudget;
		bounds->Context.RuntimeIdentity = Identity();
		bounds->Context.World = &Store;
		bounds->Context.Role = limits.Role;
		bounds->Context.Access = limits.EffectiveCapabilities();
		bounds->Context.DataCapture = limits.DataCapture;
		bounds->Context.NodeGraphSource = limits.NodeGraphs;
		bounds->Context.Compute = ComputeEndpoint();
		bounds->Context.DataLifecycle = limits.DataLifecycle;
		bounds->Context.Sockets.SetFactory(limits.WebSockets, limits.Role);
		bounds->Context.Requests.SetFactory(limits.HttpRequests, limits.Role);
		bounds->Context.Profiler = &ScriptProfile;
		bounds->Context.ModuleHost = limits.Modules;
		bounds->Context.BareChunkNames = limits.BareChunkNames;
		bounds->Context.FixedRole = limits.Origin == ScriptOrigin::Plugin;
		if (limits.Origin == ScriptOrigin::Plugin) bounds->Context.Clock.FollowBeats();
		bounds->Context.PluginChunks = limits.Origin == ScriptOrigin::Plugin;
		bounds->Context.NativeCode = MayRunNative(limits, IsPackageOnly());
		bounds->Context.LiveClock = limits.Origin == ScriptOrigin::Plugin;

		State = lua_newstate(Allocate, bounds);
		lua_setthreaddata(State, bounds);
		bounds->Context.State = State;

		OpenSafeLibraries(State);
		ChargeLuauBulkFunctions(State);

		// Luau seeds `math.random` from an address and the machine's clock, so a
		// script that drew from it would not replay.
		lua_getglobal(State, LUA_MATHLIBNAME);
		lua_getfield(State, -1, "randomseed");
		lua_pushinteger(State, static_cast<int>(RandomSeedOf(Store)));
		lua_call(State, 1, 0);
		lua_pop(State, 1);

		lua_pushcfunction(State, Print, "print");
		lua_setglobal(State, "print");

		// **`nil` as a global, because this is a Roblox-shaped API.** Luau
		// already has the keyword; what this adds is nothing, and that is the
		// point - the JavaScript side needs an alias for `null` and this side
		// needs no such thing, so the two surfaces differ by a line rather than
		// by a concept.

		OpenValues(State);
		OpenDatatypes(State);
		OpenEnums(State);
		OpenSignals(State);
		if (!IsPackageOnly()) {
			OpenScopes(State);
		}
		OpenInstances(State);
		OpenGame(State);
		OpenWorkspace(State, Store);
		if (!IsPackageOnly()) OpenSoundService(State);
		BindProceduralEndpoint();
		bounds->Context.Procedural = ProceduralEndpointForWorld();

		// **Before the services, because two of them produce one.**
		// `UserInputService`'s signals and a bound action's handler are both
		// handed an `InputObject`, and a metatable registered after the service
		// that hands one over would be looked up before it exists. The JavaScript
		// runtime installs its class in the same position and for this reason.
		OpenInputObject(State);

		// **Before the services too, and for `OpenInputObject`'s reason.**
		// `TweenService:Create` hands back a `Tween`, whose metatable is
		// registered here - a service installed first would be one whose method
		// looks up a metatable that does not exist yet. The JavaScript runtime
		// installs its class in the same position.
		OpenTweenHandle(State);
		OpenVirtualDeviceHandles(State);

		// **Every service this language binds, from the catalogue.** They used to
		// be a hand-written call list here, which is how "which services exist"
		// came to be two lists - this one and the JavaScript runtime's - that
		// drifted by four services with nothing in the build to say so. See
		// `ServiceCatalogue.hpp`.
		InstallLuauServices(State, ServiceAvailability::Always, bounds->Context.Access, IsPackageOnly());

		OpenQueries(State);

		// After `OpenInstances`, whose method table this adds the component
		// half of the ECS surface to.
		OpenEcs(State);
		OpenNodeGraph(State);
		OpenTask(State);
		OpenClock(State, IsPackageOnly());
		OpenBaseExtras(State);
		OpenMathLibrary(State);
		OpenPng(State);
		OpenGltf(State);
		OpenSpline(State);

		// **After every engine surface and before `OpenRequire`**, so a host
		// cannot replace one of the engine's globals by naming it - the table is
		// its own and `host.Thing` is the only way in.
		OpenHost(State);

		// **After `OpenBaseExtras`, which installs the refusal.** Overwriting it
		// here rather than deleting it there keeps a runtime that never calls this
		// refusing with a sentence rather than with a nil global.
		OpenRequire(State);

		lua_callbacks(State)->interrupt = Interrupt;
		lua_callbacks(State)->userthread = TrackLuauThread;

		// **The step callback is installed, single-step mode is not.** Luau only
		// calls this while stepping is enabled, and a resume enables it for
		// exactly as long as the source profiler is on.
		lua_callbacks(State)->debugstep = DebugStep;

		// Breakpoints are placed in the code itself, from the first one on.
		BoundsOf(State).Context.Breakpoints = &Breakpoints;
		BoundsOf(State).Context.BreakHost = &BreakHost;

		// **After that assignment and before the sandbox**, and the position is
		// forced from both sides. A studio service reads the pointer above to
		// decide whether to install itself at all, so it cannot run earlier; and
		// it writes a global, so it cannot run once the table is frozen. That is
		// the whole reason `ServiceAvailability` has a second value and the
		// catalogue is walked twice.
		InstallLuauServices(State, ServiceAvailability::Studio, bounds->Context.Access, IsPackageOnly());

		// Freezes the global table and the library tables. After this a script
		// can read `math.floor` and cannot replace it, so one script cannot
		// change the language the next one runs in.
		luaL_sandbox(State);
	}

	LuauRuntime::~LuauRuntime() {
		if (State == nullptr) {
			return;
		}

		auto *bounds = static_cast<Bounds *>(lua_getthreaddata(State));

		// **The store's change listeners go before the VM does.** They capture
		// `this` through the queue, and a store that outlives the runtime would
		// otherwise call into freed memory at its next barrier - which is the
		// ordinary case, because a world is destroyed after the scripts that
		// built it.
		if (bounds != nullptr) {
			bounds->Context.Changes.Detach(Store);
		}

		// **And the removal hook, for exactly the same reason.** It captures
		// this VM's `lua_State *`, and a store that outlived the runtime would
		// call into a closed state the next time anything was destroyed. The
		// tree list goes with it, which nobody would empty again.
		if (bounds != nullptr) {
			Store.ClearDescendantRemoving(&bounds->Context);
			Store.StopObservingTree(&bounds->Context);
		}

		// The hooks go before the VM frees everything through them.
		if (bounds != nullptr) {
			bounds->Context.Breaks.reset();
		}

		// Node graph objects hold callback references into this state.
		if (bounds != nullptr) {
			bounds->Context.NodeGraphs.reset();
		}

		lua_close(State);
		delete bounds;
	}

	template <class Work> bool LuauRuntime::Guarded(Work &&work) {
		bool ok = false;
		std::string failure = GuardLuauHost(State, [&] { ok = work(); });
		if (failure.empty()) return ok;
		Error = std::move(failure);
		return false;
	}

	Debugger LuauRuntime::TakeDebugger() {
		// The open intervals land in the debugger, and the code is whole again
		// before the list it was patched for goes.
		ContextOf(State).Breaks.reset();
		return Runtime::TakeDebugger();
	}

	bool LuauRuntime::NativeCode() const {
		return ContextOf(State).NativeCode;
	}

	bool LuauRuntime::Run(std::string_view source, std::string_view name) {
		return Guarded([&] { return RunChunk(source, name); });
	}

	bool LuauRuntime::RunChunk(std::string_view source, std::string_view name) {
		MarkWorldSwapUsed();
		ReapLuauSources(State);
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return false;
		}

		Error.clear();

		LuauContext &executionContext = ContextOf(State);
		HostRole role = executionContext.Role;
		if (executionContext.PendingScript != ecs::NULL_ENTITY && !executionContext.FixedRole) {
			const bool client =
				executionContext.World->IsA(executionContext.PendingScript, LocalScriptClass());
			role.Server = !client;
			role.Client = client;
		}

		// `=` tells Luau to use the name as-is rather than decorating it, so a
		// traceback reads as the path somebody can open.
		const std::string chunkName = ExecutionChunkName(executionContext, name, role);

		// **A chunk loaded before under the same name from the same text is
		// cloned rather than compiled.** The clone shares the compiled
		// functions and takes this run's sandbox as its environment, so a scene
		// that copies one script onto thousands of instances compiles it once
		// and runs one copy of its code. Not a chunk the debugger or the source
		// profiler works in, which compiles differently, nor a data package.
		const Debugger::ChunkNeeds needs = NeedsOf(executionContext, chunkName);
		int sharedChunk = LUA_NOREF;
		if (needs == Debugger::ChunkNeeds::Nothing && executionContext.Package == nullptr) {
			std::string key;
			key.reserve(chunkName.size() + 1 + source.size());
			key.append(chunkName).append(1, '\0').append(source);
			const auto found = executionContext.LoadedChunks.find(key);
			if (found != executionContext.LoadedChunks.end()) {
				sharedChunk = found->second;
			} else {
				sharedChunk = LoadSharedChunk(State, chunkName, source, std::move(key), Error);
				if (sharedChunk == LUA_NOREF) return false;
			}
		}

		// A sandboxed thread rather than the main one, so a script's globals are
		// its own: assigning a global in one chunk does not leak into the next.
		lua_State *thread = lua_newthread(State);
		luaL_sandboxthread(thread);
		executionContext.ThreadSources.insert_or_assign(thread, executionContext.PendingScript);
		OpenDataPackage(thread);

		// **`script` goes on the thread, after the sandbox.** The state's global
		// table is frozen and shared; the thread's is this chunk's alone, which
		// is exactly the scoping `script` needs - two scripts in one world each
		// see themselves and never each other.
		if (executionContext.PendingScript != ecs::NULL_ENTITY) {
			PushInstanceValue(thread, executionContext.PendingScript);
			lua_setglobal(thread, "script");
		}

		if (sharedChunk != LUA_NOREF) {
			lua_getref(thread, sharedChunk);
			lua_clonefunction(thread, -1);
			lua_remove(thread, -2);
		} else {
			if (!LoadChunk(executionContext, thread, chunkName, source, needs, Error)) {
				lua_pop(State, 1);
				return false;
			}
		}

		// A fresh budget for this chunk, and the counter keeps running. Moving
		// the mark rather than zeroing the count is what lets `RunWorldScripts`
		// subtract two readings and get what this script cost.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		BeginBreakpointBeat(ContextOf(State));

		executionContext.SpawnFailure.clear();
		const int status = lua_resume(thread, nullptr, 0);

		// Text run by a host has one caller waiting for one answer, so a spawned
		// failure is its failure too. A script in the world keeps running.
		if (executionContext.PendingScript == ecs::NULL_ENTITY && !executionContext.SpawnFailure.empty() &&
			(status == LUA_OK || status == LUA_YIELD)) {
			Error = std::exchange(executionContext.SpawnFailure, {});
			lua_pop(State, 1);
			return false;
		}

		// **A yield is legal now, and only from `task`.**
		//
		// `docs/retired/SCRIPT_CONCURRENCY.md` §1 permits a resume from a tick boundary,
		// a barrier delivery or a `Ticket` reply, and forbids everything else. A
		// thread that suspended through `task.wait` is registered for one of
		// those and something will come back for it. A thread that suspended any
		// other way found a route the sandbox did not intend, and finishing the
		// tick with it would be work crossing a tick boundary - which is exactly
		// what rule 5 forbids and what v0.5 refused outright.
		//
		// So the check is not "did it yield" but "will anything resume it", and
		// the answer is a lookup rather than a judgement.
		if (status == LUA_YIELD) {
			if (ThreadIsScheduled(ContextOf(State), thread)) {
				lua_pop(State, 1);
				return true;
			}

			Error = "the script yielded with nothing scheduled to resume it";
			lua_pop(State, 1);
			return false;
		}

		if (status != LUA_OK && status != LUA_BREAK) {
			const char *message = ErrorText(thread, -1);
			Error = message != nullptr ? message : "the script failed";

			// The traceback is what makes a script error actionable, and it has
			// to be read off the thread that failed before it is discarded.
			if (const std::string trace = ThreadTrace(thread); !trace.empty()) {
				Error += "\n";
				Error += trace;
			}

			lua_pop(State, 1);
			return false;
		}

		lua_pop(State, 1);
		return true;
	}

	DataScriptPackageRunResult LuauRuntime::RunDataScriptPackage(
		const DataScriptPackageContext &context, std::string_view source, std::string_view entry
	) {
		MarkWorldSwapUsed();
		if (!IsPackageOnly())
			return {
				.Terminal = DataScriptPackageRunResult::State::Failed,
				.Error = "data-script package execution requires a package-only runtime"
			};
		if (PackageUsed)
			return {
				.Terminal = DataScriptPackageRunResult::State::Failed,
				.Error = "data-script package runtimes are one-shot"
			};
		PackageUsed = true;
		LuauContext &bound = ContextOf(State);
		const ScriptCapabilities access = bound.Access;
		bound.Access = ScriptCapabilities::World;
		bound.Package = &context;
		struct ClearPackage final {
			LuauContext &Context;
			ScriptCapabilities Access;
			~ClearPackage() {
				Context.Package = nullptr;
				Context.Access = Access;
			}
		} clear{bound, access};
		const bool completed = Run(source, entry);
		const LuauContext &live = ContextOf(State);
		const bool terminal = completed && live.Tasks.Pending() == 0 && live.Waiters.Empty() &&
							  live.Signals.Empty() && live.Threads.empty() && live.PendingArguments.empty() &&
							  live.AwaitedTickets.empty() && live.AwaitedChildren.empty() &&
							  live.AwaitedEditableMeshes.empty() && live.AwaitedComputations.empty() &&
							  live.AwaitedHostCalls.empty() && live.Tweens.Count() == 0;
		return {
			.Terminal = terminal ? DataScriptPackageRunResult::State::Completed
								 : DataScriptPackageRunResult::State::Failed,
			.Error = terminal	 ? ""
					 : completed ? "data-script package retained deferred work"
								 : LastError()
		};
	}

	namespace {
		// What a module is called in an error: the host's chunk name when it
		// supplies one, else `fallback`, else the instance name.
		std::string ModuleLabel(LuauContext &context, ecs::Entity module, std::string_view fallback = {}) {
			if (context.ModuleHost.ChunkName) {
				std::string named = context.ModuleHost.ChunkName(module);
				if (!named.empty()) return named;
			}
			if (!fallback.empty()) return std::string(fallback);
			return std::string(InstanceNameOf(*context.World, module).Text());
		}

		// Pushes the `script` of the chunk whose code called `require`.
		//
		// The nearest Luau function on the call stack carries the environment
		// of the chunk it was compiled in, so a module function called from a
		// script in another folder still resolves against its own module. A
		// `require` reached only through C functions falls back to the
		// running thread's globals.
		void PushRequiringScript(lua_State *state) {
			lua_Debug frame{};
			for (int level = 1; lua_getinfo(state, level, "sf", &frame) != 0; ++level) {
				if (frame.what != nullptr && std::string_view(frame.what) == "C") {
					lua_pop(state, 1);
					continue;
				}
				lua_getfenv(state, -1);
				lua_remove(state, -2);
				if (lua_istable(state, -1)) {
					lua_getfield(state, -1, "script");
					lua_remove(state, -2);
					return;
				}
				lua_pop(state, 1);
				break;
			}
			lua_getglobal(state, "script");
		}

		// `require("./a")`: resolved relative to the `script` of the chunk that
		// contains the call, by the host's resolver when it has one (a plugin)
		// and otherwise over the game's tree.
		ecs::Entity ResolveRequirePath(lua_State *state, LuauContext &context, const char *path) {
			PushRequiringScript(state);
			void *held = lua_touserdatatagged(state, -1, TAG_INSTANCE);
			const ecs::Entity requirer = held != nullptr ? *static_cast<ecs::Entity *>(held) : ecs::Entity{};
			lua_pop(state, 1);
			if (requirer == ecs::NULL_ENTITY) {
				luaL_errorL(state, "require('%s') has no requiring script to be relative to", path);
			}
			ecs::Entity module;
			std::string error;
			const bool resolved = context.ModuleHost.Resolve
									  ? context.ModuleHost.Resolve(requirer, path, module, error)
									  : ResolveGameRequire(*context.World, requirer, path, module, error);
			if (!resolved) {
				luaL_errorL(state, "%s", error.c_str());
			}
			return module;
		}

		// The cached and the waiting modules of the side the caller runs on.
		struct ModuleTables {
			std::unordered_map<uint64_t, int> &Values;
			std::unordered_map<uint64_t, LuauContext::WaitingModule> &Waiting;
		};

		ModuleTables ModulesFor(LuauContext &context, const HostRole &role) {
			if (role.Client && !role.Server) return {context.ClientModules, context.WaitingClientModules};
			return {context.Modules, context.WaitingModules};
		}

		// Caches the one value a finished module left above `false`/`true` on
		// `thread`, and leaves `(ok, value or message)` there.
		void SettleModule(lua_State *thread, ModuleTables tables, ecs::Entity module) {
			LuauContext &context = ContextOf(thread);
			if (lua_toboolean(thread, 1) == 0) {
				if (lua_tostring(thread, 2) == nullptr) {
					lua_settop(thread, 1);
					lua_pushstring(thread, "the module raised");
				}
				return;
			}
			// Roblox requires exactly one value back. Nothing returned is the
			// mistake an author makes once, and it reads as `nil` three files
			// away unless it is refused here.
			if (lua_gettop(thread) < 2) {
				lua_settop(thread, 0);
				lua_pushboolean(thread, false);
				lua_pushfstring(
					thread,
					"'%s' returned nothing - a ModuleScript must return one value",
					InstanceNameOf(*context.World, module).Text().data()
				);
				return;
			}
			lua_settop(thread, 2);
			// Referenced before it is handed over, so the cache owns a value the
			// collector cannot take while a script is still holding it.
			tables.Values[module.Id] = lua_ref(thread, 2);
		}

		// What a module's thread ends for. The side is kept because the chunk's
		// frame, which `ExecutionRole` reads it from, is gone by then.
		struct ModuleRun {
			ecs::Entity Module;
			HostRole Role;
		};

		// The body of a module's thread: the chunk under a protected call, so
		// one that waited still reaches its requirers when it ends. Its upvalue
		// is the `ModuleRun`, and its argument is the chunk.
		int RunModule(lua_State *thread) {
			return lua_pcallyieldable(thread, 0, LUA_MULTRET, 0);
		}

		int ModuleEnded(lua_State *thread, int status) {
			// Everything on this frame is what the chunk returned, or its error.
			if (status != LUA_OK) {
				lua_insert(thread, 1);
				lua_settop(thread, 1);
			}
			lua_pushboolean(thread, status == LUA_OK);
			lua_insert(thread, 1);
			LuauContext &context = ContextOf(thread);
			const ModuleRun run =
				*static_cast<const ModuleRun *>(lua_touserdata(thread, lua_upvalueindex(1)));
			const ecs::Entity module = run.Module;
			const ModuleTables tables = ModulesFor(context, run.Role);
			SettleModule(thread, tables, module);

			const auto waiting = tables.Waiting.find(module.Id);
			if (waiting != tables.Waiting.end() && waiting->second.Thread == thread) {
				const std::vector<CallbackRef> requirers = std::move(waiting->second.Requirers);
				tables.Waiting.erase(waiting);
				for (const CallbackRef requirer : requirers) {
					if (!PushLuauValue(context.State, requirer)) {
						lua_pop(context.State, 1);
						continue;
					}
					lua_State *const blocked = lua_tothread(context.State, -1);
					lua_pop(context.State, 1);
					if (blocked == nullptr) continue;
					lua_rawcheckstack(blocked, 2);
					lua_pushvalue(thread, 1);
					lua_pushvalue(thread, 2);
					lua_xmove(thread, blocked, 2);
					ResumeLuauThreadLater(context, requirer, 2);
				}
			}
			return 2;
		}

		// Whether `thread` waiting for `module` would wait for itself, through
		// modules that each wait for the next.
		bool ModuleWaitCycles(
			const LuauContext &context, ModuleTables tables, lua_State *thread, uint64_t module
		) {
			for (size_t step = 0; step <= tables.Waiting.size(); step++) {
				const auto waiting = tables.Waiting.find(module);
				if (waiting == tables.Waiting.end()) return false;
				if (waiting->second.Thread == thread) return true;
				const auto next = context.ModuleWaits.find(waiting->second.Thread);
				if (next == context.ModuleWaits.end()) return false;
				module = next->second;
			}
			return false;
		}

		// Suspends the caller of `require` until a waiting module ends;
		// `RequireResumed` then answers it.
		int AwaitModule(lua_State *state, LuauContext &context, ModuleTables tables, ecs::Entity module) {
			if (ModuleWaitCycles(context, tables, state, module.Id)) {
				luaL_errorL(
					state, "require cycle: '%s' waits for this script", ModuleLabel(context, module).c_str()
				);
			}
			if (lua_isyieldable(state) == 0) {
				luaL_errorL(
					state,
					"'%s' is waiting and its caller cannot; require it from a place that may wait",
					ModuleLabel(context, module).c_str()
				);
			}
			tables.Waiting.at(module.Id).Requirers.push_back(RetainLuauThread(context, state));
			context.ModuleWaits.insert_or_assign(state, module.Id);
			return lua_yield(state, 0);
		}

		int RequireResumed(lua_State *state, int) {
			ContextOf(state).ModuleWaits.erase(state);
			// The answer is `(ok, value or message)`.
			if (lua_toboolean(state, -2) == 0) lua_error(state);
			return 1;
		}

		// `require(moduleScript)` or `require("./a")`. A path names an instance
		// in the same tree, so both forms share one cached value per module.
		int Require(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			if (context.Package != nullptr) {
				luaL_errorL(state, "data-script packages may not require modules");
			}

			ecs::Store &store = *context.World;
			ecs::Entity module;
			if (lua_type(state, 1) == LUA_TSTRING) {
				module = ResolveRequirePath(state, context, lua_tostring(state, 1));
			} else {
				void *value = lua_touserdatatagged(state, 1, TAG_INSTANCE);
				if (value == nullptr) {
					luaL_typeerrorL(state, 1, "ModuleScript");
				}
				module = *static_cast<ecs::Entity *>(value);
			}

			if (!InstanceAlive(store, module) || !InstanceIsA(store, module, ModuleScriptClass())) {
				// Named rather than nil, for `GetService`'s reason: a script that
				// gets nil back fails one line later, somewhere that says nothing
				// about the cause.
				luaL_errorL(state, "require expects a ModuleScript");
			}

			// **Already evaluated: hand back the same value.** Not a fresh copy -
			// two scripts requiring one module must see one table, or a module
			// used to share state silently shares nothing.
			const HostRole callerRole = ExecutionRole(state);
			const ModuleTables tables = ModulesFor(context, callerRole);
			if (const auto found = tables.Values.find(module.Id); found != tables.Values.end()) {
				lua_getref(state, found->second);
				return 1;
			}
			if (const auto waiting = tables.Waiting.find(module.Id); waiting != tables.Waiting.end()) {
				if (context.Threads.contains(waiting->second.Thread))
					return AwaitModule(state, context, tables, module);
				// What it waited for was dropped with the script that first
				// required it, so it starts again.
				tables.Waiting.erase(waiting);
			}

			// A cycle, named at both ends. Recursing instead would exhaust the C
			// stack and surface as a crash with no line number.
			for (const ecs::Entity loading : context.Loading) {
				if (loading == module) {
					const std::string required = ModuleLabel(context, module);
					const std::string requirer = context.Loading.empty()
													 ? std::string("?")
													 : ModuleLabel(context, context.Loading.back());
					luaL_errorL(
						state,
						"require cycle: '%s' requires '%s', which is already being required",
						requirer.c_str(),
						required.c_str()
					);
				}
			}

			// **Through the instance rather than the path**, so a module
			// required in a replica reads the `script::Program` row that
			// arrived. `require` is how a client's `LocalScript` reaches a
			// library, and the path alone finds nothing there.
			core::Name modulePath;
			std::string program;
			std::string error;
			if (!ReadProgram(store, module, modulePath, program, error)) {
				luaL_errorL(state, "%s", error.c_str());
			}

			// The same shape a `Script` gets: its own sandboxed thread, so a
			// module assigning a global does not leak into whoever required it.
			lua_State *thread = lua_newthread(state);
			luaL_sandboxthread(thread);

			PushInstanceValue(thread, module);
			lua_setglobal(thread, "script");

			const std::string chunkName =
				ExecutionChunkName(context, ModuleLabel(context, module, modulePath.Text()), callerRole);
			if (!LoadChunk(context, thread, chunkName, program, NeedsOf(context, chunkName), error))
				luaL_errorL(state, "%s", error.c_str());
			new (lua_newuserdata(thread, sizeof(ModuleRun))) ModuleRun{module, callerRole};
			lua_pushcclosurek(thread, RunModule, "module", 1, ModuleEnded);
			lua_insert(thread, -2);

			context.Loading.push_back(module);
			if (context.Profiler != nullptr && context.Profiler->Enabled()) {
				// A required module runs on its own Luau thread, but it is still
				// child work of the source leaf that called require.
				BoundsOf(thread).ProfileThread = nullptr;
				context.Profiler->Begin(thread, core::Clock::Nanoseconds(), state);
			}
			// From `state`, so a chain of modules spends one C stack and Luau
			// refuses it at its own depth limit.
			const int status = [&] {
				ENGINE_PROFILE_DYNAMIC(
					"run module", std::string_view(modulePath.Text()), core::ProfileCategory::Script
				);
				return lua_resume(thread, state, 1);
			}();
			context.Loading.pop_back();

			if (status == LUA_YIELD) {
				// The body waits, so whoever requires it waits too, and every
				// later `require` joins them until the one value exists.
				if (!ThreadIsScheduled(context, thread)) {
					luaL_errorL(
						state, "'%s' yielded with nothing to resume it", ModuleLabel(context, module).c_str()
					);
				}
				tables.Waiting[module.Id] = {thread, {}};
				return AwaitModule(state, context, tables, module);
			}
			if (status != LUA_OK) {
				const char *message = ErrorText(thread, -1);
				luaL_errorL(state, "%s", message != nullptr ? message : "the module raised");
			}
			const bool ok = lua_toboolean(thread, -2) != 0;
			lua_xmove(thread, state, 1);
			if (!ok) lua_error(state);
			return 1;
		}
	}

	void OpenRequire(lua_State *state) {
		LuauContext &context = ContextOf(state);

		lua_pushlightuserdata(state, &context);
		PushProfiledClosure(state, Require, "require", 1, RequireResumed);
		lua_setglobal(state, "require");
	}

	uint64_t LuauRuntime::StepsTaken() const {
		if (State == nullptr) {
			return 0;
		}
		return BoundsOf(State).StepsTaken;
	}

	VmMemorySnapshot LuauRuntime::MemorySnapshot() const {
		if (State == nullptr) {
			return {};
		}
		const Bounds &bounds = BoundsOf(State);
		VmMemorySnapshot snapshot;
		snapshot.Basis = VmMemoryBasis::RequestedBytes;
		snapshot.LiveBytes = bounds.MemoryHeld;
		snapshot.LiveBlocks = bounds.LiveBlocks;
		snapshot.PeakLiveBytes = bounds.PeakMemoryHeld;
		if (bounds.GrowthCountersValid) {
			snapshot.GrowthBytes = bounds.GrowthBytes;
			snapshot.GrowthOps = bounds.GrowthOps;
		}
		return snapshot;
	}

	void LuauRuntime::BeginMemoryWindow() {
		if (State != nullptr) {
			Bounds &bounds = BoundsOf(State);
			bounds.PeakMemoryHeld = bounds.MemoryHeld;
		}
	}

	bool LuauRuntime::RunInstance(ecs::Entity instance) {
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return false;
		}

		Error.clear();

		// **The active container** - `script::CodeSourceContainerSelector` says
		// which of an instance's programs is the one to run.
		if (!ActiveSourceOf(Store, instance).IsValid()) {
			// A script with no path is a no-op rather than an error: an author
			// makes the instance before choosing the file, and that is a legal
			// state.
			return true;
		}

		// **The world's `SourceCache`, then the row the authority sent, then the
		// filesystem**, through the one function that knows all three. A
		// studio's unsaved edit lives in that table, a game file's scripts
		// arrive in it, and a replica has neither - so a second resolver here
		// would be a second place to forget one of them, and the symptom would
		// be code that runs from one entry point and not another.
		core::Name path;
		std::string program;
		if (!ReadProgram(Store, instance, path, program, Error)) {
			return false;
		}

		// **`script` names the instance, and it is set before the chunk runs.**
		// That is the whole difference from `Run`: a chunk run this way can
		// reach its own parent and its own siblings, which is what makes a game
		// of many scripts possible rather than one file that builds a world.
		//
		// A plain global rather than an upvalue, because `luaL_sandboxthread`
		// gives each chunk its own global table - so one script's `script` is
		// invisible to the next, which is exactly the scoping an author expects.
		ContextOf(State).PendingScript = instance;

		std::string chunk(path.Text());
		if (const ModuleResolver &modules = ContextOf(State).ModuleHost; modules.ChunkName) {
			if (std::string named = modules.ChunkName(instance); !named.empty()) chunk = std::move(named);
		}
		const bool ok = Run(program, chunk);
		ContextOf(State).PendingScript = ecs::NULL_ENTITY;
		return ok;
	}

	void LuauRuntime::StopScript(ecs::Entity instance) {
		if (instance == ecs::NULL_ENTITY) return;
		StopLuauDevices(State, instance);
		ReapLuauSources(State, instance);
	}

	void LuauRuntime::CompileAhead(std::span<const std::string_view> programs) {
		const LuauContext &context = ContextOf(State);
		// A profiled runtime compiles its chunks another way. With no workers the
		// whole list would be compiled here, along with what nothing requires.
		if (programs.size() < 2 || parallel::Jobs::WorkerCount() == 0 ||
			(context.Profiler != nullptr && context.Profiler->Enabled()))
			return;
		ENGINE_PROFILE_CAT("compile world scripts", core::ProfileCategory::Script);
		parallel::Jobs::For(
			programs.size(),
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++)
					(void)CodeOf(context, programs[index], Debugger::ChunkNeeds::Nothing);
			},
			2
		);
	}

	void LuauRuntime::FireOriginMoved(const core::Vector3 &shift) {
		(void)Guarded([&] {
			OriginMoved(shift);
			return true;
		});
	}

	void LuauRuntime::OriginMoved(const core::Vector3 &shift) {
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		const ecs::Entity service = scene::WorldStreamingServiceOf(Store);
		if (!guard || !ContextOf(State).Signals.Connected(SignalKind::OriginMoved, service)) return;
		// Its own budget: a move is nobody's beat.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		PushVector3(State, shift);
		Error = FireSignal(State, SignalKind::OriginMoved, service, 1);
	}

	bool LuauRuntime::Heartbeat(float delta) {
		return Guarded([&] { return Beat(delta); });
	}

	bool LuauRuntime::Beat(float delta) {
		DeliverOriginMove();
		ReapLuauSources(State);
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return false;
		}

		// **One budget for the whole beat.** Every connection, every resumed
		// task and every delivery handler spends the same one, because a budget
		// refreshed per handler bounds no tick: a script gets as many of them as
		// it can arrange to be called.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		BeginBreakpointBeat(ContextOf(State));
		ContextOf(State).Clock.Beat(delta);
		ContextOf(State).LoggedFailures.clear();

		// **The order is the tick's own, and every step of it is a rule.**
		//
		//   1. deliveries - a message the barrier applied belongs to the tick
		//      that is starting, so a subscriber sees it before anything that
		//      beat moves. The alternative is a world reacting one tick late to
		//      something it already has.
		//   2. changes - what the *previous* barrier recorded, fanned out from
		//      components to property names. Before the beat, so a `.Changed`
		//      handler and a `Heartbeat` handler see the same world.
		//   3. tasks - resumes due at this tick, then everything deferred from
		//      the last beat.
		//   4. the beat itself.
		//
		// Each of the first three is one of §1's three legal resume sources, in
		// the order the barrier produced them.
		//
		// **A span each, because one span over all four answers nothing.** The
		// four do entirely different work - a bus drain, a signal fan-out, a
		// coroutine resume and a script's own beat - and they fail differently:
		// deliveries scale with traffic, changes with how much of the world
		// moved, tasks with how many are due, and the beat with what the game
		// wrote. A single `script heartbeat` bar that spikes says only that
		// something did, which is where this was before a spike had to be found
		// in `Mirrors-1-world` and nothing under it could be read.
		{
			// **Before everything, because what it produces is read after the
			// barrier rather than inside it.** The `script::Program` rows are
			// what a client is sent, and `replication::Authority::Publish` runs
			// once the tick is over - so a program edited between two ticks has
			// to be mirrored at the head of this one or a client waits a tick
			// for every save. It is also the cheapest thing in the beat: a
			// 64-bit compare unless somebody wrote to the cache.
			ENGINE_PROFILE_CAT("script source", core::ProfileCategory::Script);
			MirrorSourcePrograms(Store, Mirrored);
		}

		std::string firstError;
		{
			// Completion polling is nonblocking. Results are copied into the VM on
			// this owner thread before any script-visible events for the beat.
			ENGINE_PROFILE_CAT("script compute jobs", core::ProfileCategory::Script);
			firstError = PumpComputeJobs(State);
		}
		{
			// Editable-mesh work is prepared together, committed in ticket order on
			// this world thread, and only then handed back to scripts.
			ENGINE_PROFILE_CAT("script editable meshes", core::ProfileCategory::Script);
			const std::string editableMeshError = PumpEditableMeshJobs(State);
			if (firstError.empty()) {
				firstError = editableMeshError;
			}
		}
		{
			ENGINE_PROFILE_CAT("script deliveries", core::ProfileCategory::Script);
			const std::string deliveryError = PumpDeliveries(State, Store);
			if (firstError.empty()) {
				firstError = deliveryError;
			}
		}
		{
			// A host reply is a reply like a bus delivery: the host answered
			// between two beats, so its caller resumes at the head of this one.
			ENGINE_PROFILE_CAT("script host replies", core::ProfileCategory::Script);
			const std::string hostError = PumpHostCalls(State);
			if (firstError.empty()) {
				firstError = hostError;
			}
		}

		// Called as each step ends, inside that step's span, so the bindings
		// the step called are recorded under it.
		const auto note = [&](std::string message) {
			FlushBindingRecords(ContextOf(State));
			if (firstError.empty()) {
				firstError = std::move(message);
			}
		};
		{
			// The client matched these replies to requests it sent. Deliver them at
			// the barrier so a handler observes one settled world and may safely
			// write properties like every other script signal.
			std::vector<TeleportResult> results;
			results.swap(PendingTeleportResults);
			for (const TeleportResult &result : results) {
				lua_pushnumber(State, static_cast<double>(result.Id));
				PushEnumItem(
					State,
					core::Name("TeleportRequestDecision"),
					core::Name(TeleportRequestDecisionName(result.Decision))
				);
				lua_pushlstring(State, result.Message.data(), result.Message.size());
				note(FireSignal(State, SignalKind::TeleportResult, ecs::NULL_ENTITY, 3));
			}
			// An instance that may be missing reaches a handler as nil.
			const auto pushLive = [&](ecs::Entity instance) {
				if (Store.Alive(instance)) {
					PushInstanceValue(State, instance);
				} else {
					lua_pushnil(State);
				}
			};
			const auto *viewer = Store.Resource<scene::LocalPlayer>();
			const SignalTable &signals = ContextOf(State).Signals;
			const bool listening =
				signals.Count(SignalKind::TeleportInitFailed, ecs::NULL_ENTITY) != 0 ||
				(viewer != nullptr && signals.Count(SignalKind::PlayerTeleport, viewer->Instance) != 0);
			for (const TeleportNotice &notice : TakeTeleportSteps(listening)) {
				PushEnumItem(State, core::Name("TeleportState"), core::Name(TeleportStateName(notice.State)));
				lua_pushlstring(State, notice.Place.data(), notice.Place.size());
				lua_pushlstring(State, notice.Spawn.data(), notice.Spawn.size());
				note(FireSignal(State, SignalKind::PlayerTeleport, notice.Player, 3));
				if (notice.State != TeleportState::Failed) continue;
				PushInstanceValue(State, notice.Player);
				PushEnumItem(
					State, core::Name("TeleportResult"), core::Name(TeleportOutcomeName(notice.Outcome))
				);
				lua_pushlstring(State, notice.Message.data(), notice.Message.size());
				lua_pushlstring(State, notice.Place.data(), notice.Place.size());
				pushLive(notice.Options);
				note(FireSignal(State, SignalKind::TeleportInitFailed, ecs::NULL_ENTITY, 5));
			}
			const bool awaited = ContextOf(State).Signals.Count(
									 SignalKind::LocalPlayerArrivedFromTeleport, ecs::NULL_ENTITY
								 ) != 0;
			if (const auto join = TakeTeleportArrival(awaited); join.has_value()) {
				const auto *baggage = Store.Resource<TeleportBaggage>();
				const ecs::Entity gui = baggage == nullptr ? ecs::NULL_ENTITY : baggage->ArrivedGui;
				pushLive(gui);
				PushScriptValue(State, join->Data);
				note(FireSignal(State, SignalKind::LocalPlayerArrivedFromTeleport, ecs::NULL_ENTITY, 2));
			}
		}

		{
			// **The world's own timed work, before anything that reacts to it.**
			// A tween and a debris deadline are not resumes: nothing asked to be
			// called, and what they produce is a property write and a removal -
			// the same things a `Heartbeat` handler produces, arriving from the
			// clock instead of from a script.
			//
			// So they run at the head of the barrier, and everything after them
			// - a bound action, a `.Changed`, a tree signal, a resumed task, the
			// beat - sees one world in which this tick's motion has already
			// happened. After the beat instead, every script would read a value
			// one tick stale and an expired instance would outlive its deadline
			// by a tick as far as anything could tell.
			//
			// It also settles what a tween made *during* this barrier does: it
			// first advances on the next one, rather than part way through the
			// tick it was created in, because every creator runs after this
			// point.
			//
			// **Tweens before debris**, so an instance's last tick of motion
			// happens before it is taken away. The reverse is defensible and the
			// point is that it is stated: two queues drained in whichever order
			// the code happened to be written in is exactly the sort of thing a
			// recording depends on and nobody wrote down.
			ENGINE_PROFILE_CAT("script tweens", core::ProfileCategory::Script);
			note(PumpTweens(State, delta));
			PumpDebris(Store, ContextOf(State).Debris, ContextOf(State).Clock);
		}

		// Device samples before anything a player does this tick, so that a handler
		// of either sees the same committed values.
		note(PumpLuauDevices(State));

		// **Taken before a single handler runs, so the span cannot dangle**: a
		// `DeliverGuiEvents` arriving mid-pass could reallocate the live vector.
		std::vector<gui::GuiEvent> interfaceEvents;
		interfaceEvents.swap(PendingGuiEvents);
		const std::span<const gui::GuiEvent> interfaceSpan(interfaceEvents);
		const size_t presses = PressesBeforeInput(interfaceSpan);
		{
			// A press before the release this beat's input may hold for it.
			ENGINE_PROFILE_CAT("script gui presses", core::ProfileCategory::Script);
			note(PumpGuiEvents(State, interfaceSpan.first(presses)));
		}

		{
			// **Input first, and that ordering is the useful one.** A bound
			// action's handler writes properties, and those writes should reach
			// their listeners on *this* barrier rather than the next - so the pump
			// that produces writes runs before the pump that delivers them.
			//
			// The reverse order works and puts every scripted response a frame
			// late, which is the kind of latency nobody can find by reading a
			// handler.
			//
			// **It is handed this beat's interface events even though it
			// dispatches none of them**, which is what `gameProcessedEvent` is: a
			// click the 2D tree consumed has to arrive at `InputBegan` marked
			// rather than swallowed or passed as though nobody handled it. They
			// are only read here - `PumpGuiEvents` dispatches them, the presses
			// just above and the rest below.
			ENGINE_PROFILE_CAT("script input", core::ProfileCategory::Script);
			note(PumpInput(State, interfaceEvents));
		}
		{
			ENGINE_PROFILE_CAT("script input actions", core::ProfileCategory::Script);
			for (const InputActionNews &news :
				 TakeInputActionNews(Store, ContextOf(State).Signals, InputCursor)) {
				for (const ScriptValue &argument : news.Arguments)
					PushScriptValue(State, argument);
				note(FireSignal(
					State,
					SignalKind::InputAction,
					ecs::NULL_ENTITY,
					static_cast<int>(news.Arguments.size()),
					news.Signal
				));
			}
		}
		{
			ENGINE_PROFILE_CAT("script settings menu", core::ProfileCategory::Script);
			std::vector<core::Name> actions;
			actions.swap(PendingSettingsMenuActions);
			for (const core::Name &action : actions) {
				const std::string_view name = action.Text();
				lua_pushlstring(State, name.data(), name.size());
				note(FireSignal(State, SignalKind::SettingsMenuAction, ecs::NULL_ENTITY, 1, action));
			}
		}
		{
			// Collisions the particle step logged since the last barrier, with
			// the other things the previous tick recorded.
			ENGINE_PROFILE_CAT("script particle collisions", core::ProfileCategory::Script);
			for (const scene::ParticleCollision &collision :
				 TakeParticleCollisions(Store, ParticleCollisionCursor)) {
				PushScriptValue(State, ParticleCollisionPayload(collision));
				if (Store.Alive(collision.Hit)) {
					PushInstanceValue(State, collision.Hit);
					lua_setfield(State, -2, "Instance");
				}
				PushInstanceValue(State, collision.Field);
				lua_setfield(State, -2, "Field");
				note(FireSignal(State, SignalKind::ParticleCollision, collision.Field, 1));
			}
		}
		{
			// Contactors that began pressing a SkinContact, as the presenting side read them back.
			ENGINE_PROFILE_CAT("script skin contacts", core::ProfileCategory::Script);
			for (const scene::SkinContactTouch &touch : TakeSkinContactTouches(Store, SkinContactCursor)) {
				PushInstanceValue(State, touch.Contactor);
				note(FireSignal(State, SignalKind::Touched, touch.Contact, 1));
			}
		}
		{
			// What the physics step published since the last barrier: each part
			// hears of the other, then `PhysicsService` of the pair.
			ENGINE_PROFILE_CAT("script contacts", core::ProfileCategory::Script);
			const SignalTable &signals = ContextOf(State).Signals;
			for (const physics::ContactReport &report :
				 TakeContactReports(Store, signals, ContactReportCursor)) {
				if (const SignalKind kind = TouchSignal(report.Kind); kind != SignalKind::PhysicsContact) {
					for (const auto &[part, other] : {std::pair{report.A, report.B}, {report.B, report.A}}) {
						if (!signals.Connected(kind, part)) continue;
						PushInstanceValue(State, other);
						note(FireSignal(State, kind, part, 1));
					}
				}
				if (!signals.Connected(SignalKind::PhysicsContact, ecs::NULL_ENTITY)) continue;
				PushScriptValue(State, ContactReportPayload(report));
				PushInstanceValue(State, report.A);
				lua_setfield(State, -2, "Part0");
				PushInstanceValue(State, report.B);
				lua_setfield(State, -2, "Part1");
				note(FireSignal(
					State, SignalKind::PhysicsContact, ecs::NULL_ENTITY, 1, ContactSignalName(report.Kind)
				));
			}
			for (const BreakNews &news : TakeBreakNews(Store, signals, BreakCursor)) {
				PushScriptValue(State, news.Record);
				for (const auto &[name, instance] : news.Instances) {
					if (name == nullptr || !Store.Alive(instance)) continue;
					PushInstanceValue(State, instance);
					lua_setfield(State, -2, name);
				}
				note(FireSignal(State, SignalKind::PhysicsContact, ecs::NULL_ENTITY, 1, news.Signal));
			}
		}
		{
			// Interactions `AffordanceService:Interact` accepted since the last barrier.
			ENGINE_PROFILE_CAT("script affordance interactions", core::ProfileCategory::Script);
			for (const scene::AffordanceInteraction &interaction :
				 TakeAffordanceInteractions(Store, AffordanceInteractionCursor)) {
				PushScriptValue(State, AffordanceInteractionPayload(interaction));
				if (Store.Alive(interaction.Character)) {
					PushInstanceValue(State, interaction.Character);
					lua_setfield(State, -2, "Character");
				}
				note(FireSignal(State, SignalKind::AffordanceInteracted, interaction.Part, 1));
			}
		}
		{
			// Plants cleared, put back and grown since the last barrier.
			ENGINE_PROFILE_CAT("script vegetation events", core::ProfileCategory::Script);
			for (const vegetation::VegetationEvent &event :
				 vegetation::TakeVegetationEvents(Store, VegetationEventCursor)) {
				if (!Store.Alive(event.Layer)) continue;
				PushScriptValue(State, VegetationEventPayload(event));
				PushInstanceValue(State, event.Layer);
				lua_setfield(State, -2, "Layer");
				note(FireSignal(
					State, SignalKind::Vegetation, ecs::NULL_ENTITY, 1, VegetationSignalName(event.What)
				));
			}
		}
		{
			// Uses of held tools since the last barrier, in the order they began and ended.
			ENGINE_PROFILE_CAT("script tool uses", core::ProfileCategory::Script);
			for (const scene::ToolActivation &use : scene::TakeToolActivations(Store, ToolActivationCursor)) {
				const SignalKind kind = use.Active ? SignalKind::GuiActivated : SignalKind::ToolDeactivated;
				note(FireSignal(State, kind, use.Tool, 0));
			}
		}
		{
			// Chat entries logged since the last barrier: this host's own sends
			// as `SendingMessage`, everything else as `MessageReceived`.
			ENGINE_PROFILE_CAT("script text chat", core::ProfileCategory::Script);
			const ecs::Entity chat = scene::ChatServiceOf(Store);
			for (const TextChatMessage &message : TakeTextChatRecords(Store, TextChatCursor)) {
				if (chat == ecs::NULL_ENTITY) continue;
				PushScriptValue(State, TextChatMessagePayload(message));
				const SignalKind kind = message.Status == TextChatStatus::Sending
											? SignalKind::TextChatSendingMessage
											: SignalKind::TextChatMessageReceived;
				note(FireSignal(State, kind, chat, 1));
			}
		}
		{
			ENGINE_PROFILE_CAT("script changes", core::ProfileCategory::Script);
			note(PumpChanges(State));
		}
		{
			// **After the property changes and before the tasks**, which puts
			// it inside step 2 of the order above rather than beside it: both
			// are "what the previous barrier recorded", and a handler watching
			// a part's `Position` and its `AncestryChanged` should see one
			// world rather than two.
			ENGINE_PROFILE_CAT("script tree", core::ProfileCategory::Script);
			note(PumpTree(State));

			// **The tree's other listener, and the only one that is a resume.**
			// A `WaitForChild` wakes on the same arrival the signals above just
			// delivered, so it belongs inside this step rather than beside it -
			// and it goes second, because a signal every listener shares is a
			// worse thing to be one tick late with than one script's own wait.
			//
			// Its own span would say almost nothing: the pump does nothing at
			// all unless something is suspended, which is the ordinary state of
			// a world.
			note(PumpChildWaiters(State));
		}
		{
			// **After the tree, because a respawn is both.** A new character is
			// a `Model` parented into `Workspace` - which is a `ChildAdded` the
			// pump above delivers - and a link written onto the `Player`, which
			// is this one. A `CharacterAdded` handler indexing
			// `character.Humanoid` should find a world whose tree signals have
			// already agreed the model is there.
			ENGINE_PROFILE_CAT("script characters", core::ProfileCategory::Script);
			note(PumpCharacters(State, CharacterCursor));
		}
		{
			// The track clock's markers, loops and stops from the last tick,
			// after the tree so a handler finds the world those signals agreed on.
			ENGINE_PROFILE_CAT("script animation", core::ProfileCategory::Script);
			note(PumpAnimationEvents(State, AnimationEventCursor));
		}
		{
			ENGINE_PROFILE_CAT("script videos", core::ProfileCategory::Script);
			note(PumpVideoEvents(State, VideoEventCursor));
		}
		{
			ENGINE_PROFILE_CAT("script sounds", core::ProfileCategory::Script);
			note(PumpSoundEvents(State, SoundEventCursor));
		}
		{
			// The character step's state changes, beside the animation reports
			// they usually explain.
			ENGINE_PROFILE_CAT("script character states", core::ProfileCategory::Script);
			note(PumpCharacterStates(State, StateCursor));
		}
		{
			// Streaming cells that came and went, after the tree so a handler
			// finds the whole cell.
			ENGINE_PROFILE_CAT("script streaming", core::ProfileCategory::Script);
			note(PumpStreamingEvents(State, StreamingCursor));
		}
		{
			ENGINE_PROFILE_CAT("script terrain regions", core::ProfileCategory::Script);
			note(PumpTerrainRegions(State, TerrainRegionCursor));
		}
		{
			// Painted masks, after the tree so a handler finds the instance where
			// its tree signals already put it.
			ENGINE_PROFILE_CAT("script surface masks", core::ProfileCategory::Script);
			for (const scene::MaskChange &change : scene::TakeMaskChanges(Store, MaskChangeCursor)) {
				// A handler earlier in this loop may have destroyed it.
				if (change.Surface != ecs::NULL_ENTITY && Store.Alive(change.Surface)) {
					PushInstanceValue(State, change.Surface);
				} else {
					lua_pushnil(State);
				}
				note(FireSignal(State, SignalKind::SurfaceMaskChanged, ecs::NULL_ENTITY, 1, change.Mask));
			}
		}
		{
			// `CollectionService`'s tag edges, after the tree so a handler
			// finds the instance where its tree signals already put it.
			ENGINE_PROFILE_CAT("script tags", core::ProfileCategory::Script);
			for (const scene::TagChange &change : scene::TakeTagChanges(Store, TagChangeCursor)) {
				const std::string_view tag = change.Tag.Text();
				switch (change.Kind) {
				case scene::TagChangeKind::InstanceAdded:
				case scene::TagChangeKind::InstanceRemoved:
					// A handler earlier in this loop may have destroyed it.
					if (!Store.Alive(change.Instance)) break;
					PushInstanceValue(State, change.Instance);
					note(FireSignal(
						State,
						change.Kind == scene::TagChangeKind::InstanceAdded
							? SignalKind::CollectionInstanceAdded
							: SignalKind::CollectionInstanceRemoved,
						ecs::NULL_ENTITY,
						1,
						change.Tag
					));
					break;
				case scene::TagChangeKind::TagRegistered:
				case scene::TagChangeKind::TagReleased:
					lua_pushlstring(State, tag.data(), tag.size());
					note(FireSignal(
						State,
						change.Kind == scene::TagChangeKind::TagRegistered ? SignalKind::CollectionTagAdded
																		   : SignalKind::CollectionTagRemoved,
						ecs::NULL_ENTITY,
						1
					));
					break;
				}
			}
		}
		{
			// **Still inside step 2 - "what the previous barrier recorded" -
			// and last within it.** A pointer event is about an element whose
			// rectangle came from the last frame's layout, so it belongs with
			// the other things the world already settled rather than with the
			// beat that is about to move it.
			//
			// After the tree rather than before, because a click that reparents
			// something should see the world its `.Changed` and
			// `AncestryChanged` handlers already agreed on. Before the tasks,
			// because a handler here may `task.defer`, and a resume scheduled by
			// a click belongs to this tick rather than the next.
			ENGINE_PROFILE_CAT("script gui", core::ProfileCategory::Script);
			note(PumpGuiEvents(State, interfaceSpan.subspan(presses)));
		}
		{
			// RemoteEvent calls from the other end of the link. Each gets its own
			// step budget, so one caller's slow handler cannot spend another's. After
			// the interface, so in a world that is both ends a click and the request
			// it sends share a beat.
			ENGINE_PROFILE_CAT("script remote events", core::ProfileCategory::Script);
			const auto kindOf = [](bool toServer) {
				return toServer ? SignalKind::RemoteEvent : SignalKind::RemoteClientEvent;
			};
			const SignalTable &signals = ContextOf(State).Signals;
			const InvokeCallbacks &callbacks = ContextOf(State).Callbacks;
			for (const RemoteEventArrival &call :
				 TakeRemoteEvents(Store, Role(), [&](ecs::Entity event, bool toServer) {
					 return signals.Connected(kindOf(toServer), event) ||
							callbacks.Find(event, toServer ? InvokeKind::Server : InvokeKind::Client)
								.has_value();
				 })) {
				BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
				if (call.Kind == RemoteCallKind::Ask) {
					AnswerLuauQuestion(State, call);
					continue;
				}
				if (call.Kind != RemoteCallKind::Fire) {
					note(ResumeLuauAnswer(State, call));
					continue;
				}
				const int count = static_cast<int>(call.Arguments.Items.size()) + (call.ToServer ? 1 : 0);
				// Arguments come off the wire, so their count is the caller's choice.
				if (lua_checkstack(State, count + LUA_MINSTACK) == 0) continue;
				if (call.ToServer) PushInstanceValue(State, call.Sender);
				for (const ScriptValue &argument : call.Arguments.Items)
					PushScriptValue(State, argument);
				note(FireSignal(State, kindOf(call.ToServer), call.Event, count));
			}
		}
		{
			// What the sockets heard, after the players and before the tasks. Each
			// event gets its own step budget, as each RemoteEvent call does.
			ENGINE_PROFILE_CAT("script sockets", core::ProfileCategory::Script);
			WebSockets &sockets = ContextOf(State).Sockets;
			sockets.Begin(Store);
			WebSocketDelivery event;
			while (sockets.Next(Store, event)) {
				BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
				for (const ScriptValue &argument : event.Arguments)
					PushScriptValue(State, argument);
				note(FireSignal(State, event.Kind, event.Subject, static_cast<int>(event.Arguments.size())));
			}
			for (const ecs::Entity retired : sockets.TakeRetired(Store)) {
				ForgetSubtree(
					Store,
					ContextOf(State).Signals,
					ContextOf(State).Changes,
					retired,
					[this](CallbackRef reference) { ReleaseLuauValue(State, reference); }
				);
				Store.DestroyInstance(retired);
			}
		}
		{
			// The requests that ended, in the order they did, each with its own step
			// budget.
			ENGINE_PROFILE_CAT("script requests", core::ProfileCategory::Script);
			HttpDelivery delivery;
			while (ContextOf(State).Requests.Next(delivery)) {
				BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
				note(ResumeLuauRequest(State, delivery));
			}
		}
		{
			ENGINE_PROFILE_CAT("script tasks", core::ProfileCategory::Script);
			note(PumpTasks(State));
		}
		{
			ENGINE_PROFILE_CAT("script beat", core::ProfileCategory::Script);
			note(PumpHeartbeat(State, delta));
		}

		// **The collector, on the host's clock rather than on an allocation's.**
		//
		// Luau collects incrementally when a script allocates, which puts the
		// pause inside whichever `Vector3.new` happened to cross the threshold -
		// so it lands *inside* the beat's span and is invisible as itself. A
		// scene animating parts allocates hard: `Mirrors-1-world` builds two
		// vectors and two CFrames per caster per frame, which at 24 casters and
		// 60 Hz is thousands of objects a second, and the collector's cost shows
		// up as a beat that is occasionally slow for no reason the beat can
		// explain.
		//
		// Stepping it here does not stop the automatic collector - it means part
		// of the debt is paid where it can be seen and named. What it costs is
		// one span a tick.
		{
			ENGINE_PROFILE_CAT("script gc", core::ProfileCategory::Script);
			lua_gc(State, LUA_GCSTEP, 1);
		}

		note(std::exchange(ContextOf(State).SpawnFailure, {}));
		Error = firstError;
		ErrorLogged = !Error.empty() && ContextOf(State).LoggedFailures.contains(Error);
		ContextOf(State).LoggedFailures.clear();
		return Error.empty();
	}

	bool LuauRuntime::RenderStepped(float delta) {
		return Guarded([&] { return RenderBeat(delta); });
	}

	bool LuauRuntime::RenderBeat(float delta) {
		DeliverOriginMove();
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return false;
		}
		// Its own budget: a frame's handlers are not the tick's.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		BeginBreakpointBeat(ContextOf(State));
		ENGINE_PROFILE_CAT("script render stepped", core::ProfileCategory::Script);
		const scene::PlacingForPicture placing;
		Error = PumpRenderStepped(State, delta);
		FlushBindingRecords(ContextOf(State));
		return Error.empty();
	}

	void LuauRuntime::SetHost(HostSurface *host) {
		if (host != nullptr && !Can(ScriptCapabilities::PluginHost)) {
			Error = "script runtime lacks the 'plugin-host' capability";
			return;
		}

		// **Recorded on the context and the global rebuilt**, because
		// `OpenHost` reads `Names()` once: a host installed after a chunk had
		// already captured `host` would not see its replacement.
		ContextOf(State).Host = host;
		OpenHost(State);

		// A shared chunk resolved its globals when it was loaded, `host`
		// among them, so the ones loaded before this are loaded again.
		LuauContext &context = ContextOf(State);
		for (const auto &[text, reference] : context.LoadedChunks)
			lua_unref(State, reference);
		context.LoadedChunks.clear();
	}

	bool LuauRuntime::Invoke(HostCallback callback, HostArguments arguments) {
		return InvokeCallback(callback, arguments, nullptr);
	}

	bool LuauRuntime::Invoke(HostCallback callback, HostArguments arguments, HostValue &result) {
		return InvokeCallback(callback, arguments, &result);
	}

	bool LuauRuntime::InvokeCallback(HostCallback callback, HostArguments arguments, HostValue *result) {
		MarkWorldSwapUsed();
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return false;
		}

		// A host call is its own entry from its own frame rather than part of a
		// tick, so it gets its own budget - the same grant `Run` and `Heartbeat`
		// make, and for the same reason: the mark moves, the counter does not.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		// Without a result the handler runs as its own coroutine and may wait.
		return Guarded([&] { return CallHostCallback(State, callback, arguments, result); });
	}

	bool LuauRuntime::FireHostEvent(ecs::Entity subject, std::string_view event, HostArguments arguments) {
		MarkWorldSwapUsed();
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard || State == nullptr) {
			return false;
		}
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;
		return Guarded([&] {
			Error = engine::script::FireHostEvent(State, subject, event, arguments);
			return Error.empty();
		});
	}

	bool LuauRuntime::ResolveHostCall(uint64_t token, bool succeeded, HostValue value, std::string failure) {
		if (State == nullptr) return false;
		LuauContext &context = ContextOf(State);
		if (!context.AwaitedHostCalls.contains(token)) return false;
		context.HostResolutions.push_back(
			LuauContext::HostResolution{token, succeeded, std::move(value), std::move(failure)}
		);
		return true;
	}

	void LuauRuntime::Release(HostCallback callback) {
		ReleaseHostCallback(State, callback);
	}

	ScriptSurface LuauRuntime::Surface() const {
		Runtime::StackGuard guard(*this);
		const BindingRecordFlush flushBindings{ContextOf(State)};
		if (!guard) {
			return {};
		}

		ScriptSurface surface;
		if (State == nullptr) {
			return surface;
		}

		// **A host entry, so it gets its own budget** - the same grant `Run`,
		// `Heartbeat` and `Invoke` make. The walk below passes safepoints, and a
		// runtime whose last script blew its budget stays tripped until
		// something moves the mark: without this, opening the completion list
		// after a runaway script would hand back an empty one.
		BoundsOf(State).StepsBase = BoundsOf(State).StepsTaken;

		// **The globals table pushed as a value rather than walked through
		// `LUA_GLOBALSINDEX` directly.** `lua_next` wants a real stack slot; a
		// pseudo-index happens to work in this VM and is the sort of thing that
		// stops working quietly, and a completion list that silently empties is
		// indistinguishable from an engine with no API.
		lua_pushvalue(State, LUA_GLOBALSINDEX);

		lua_pushnil(State);
		while (lua_next(State, -2) != 0) {
			// Key at -2, value at -1. Only string keys are names a script could
			// write; anything else is somebody using the globals table as a map.
			if (lua_type(State, -2) == LUA_TSTRING) {
				VocabularyEntry entry;
				entry.Name = lua_tostring(State, -2);

				switch (lua_type(State, -1)) {
				case LUA_TFUNCTION:
					entry.Kind = NameKind::Function;
					break;
				case LUA_TTABLE:
					entry.Kind = NameKind::Container;
					entry.Members = TableMembers(State, -1);
					break;
				default:
					entry.Kind = NameKind::Value;
					break;
				}

				surface.Globals.push_back(std::move(entry));
			}

			// The value goes, the key stays for the next step.
			lua_pop(State, 1);
		}

		lua_pop(State, 1);

		// **The same registry table `OpenInstances` filled**, so a method added
		// there is offered here with nothing else changing - and the five
		// `LuauEcs` appends to it arrive for free, which a list of method names
		// kept anywhere else would have missed.
		lua_getfield(State, LUA_REGISTRYINDEX, "engine.instance.methods");
		surface.InstanceMembers = TableMembers(State, -1);
		lua_pop(State, 1);

		// The signals, which no Lua table holds. `LuauInstances.cpp` hands over
		// the table its `InstanceIndex` searches, and `engine.script.vocabulary`
		// checks each entry resolves.
		for (const std::string_view signal : LuauInstanceSignalNames()) {
			surface.InstanceMembers.emplace_back(signal);
		}

		return surface;
	}

	std::unique_ptr<Runtime> MakeLuauRuntime(ecs::Store &store, const RuntimeLimits &limits) {
		return std::make_unique<LuauRuntime>(store, limits);
	}
}
