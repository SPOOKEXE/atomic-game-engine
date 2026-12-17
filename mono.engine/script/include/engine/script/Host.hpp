#pragma once

// The one way a program offers a script something the engine does not.
//
// **A script's vocabulary is the world, and a tool's is the program.** Every
// surface in this module so far - `Instance`, `workspace`, `World`, the
// datatypes - is about the scene, because that is what a *game* script talks
// about. An editor tool talks about the editor: a toolbar, a button, a docked
// panel, the file a script instance was loaded from. None of that is a world,
// and none of it can be added here, because this module does not know what an
// editor is and must not learn.
//
// So a host installs its own names, through one seam:
//
//     host.CreateToolbar("My Tools")            -- Luau, in a plugin
//        -> HostSurface::Call("CreateToolbar", ...)   -- C++, in the editor
//
// ## Why this is a value tree and not a `lua_State`
//
// `script/AGENTS.md`'s first rule is that no VM type appears in a public header,
// so a host cannot be handed a state to push onto. What crosses instead is
// `HostValue` - the same shape the bus codec uses, plus the two things an
// in-process call can carry that a wire cannot:
//
// - **An `Instance`.** A handle is meaningless outside the world holding it,
//   which is exactly why `ScriptValue` refuses one and why this accepts one: a
//   host call is inside one process against one store, and an editor asking
//   "what is selected" has to be able to answer with instances.
// - **A `Callback`.** A button's handler lives in the plugin's VM and the press
//   happens in the host's frame, so something has to name a function across
//   that gap. `HostCallback` is an opaque id; the reference it stands for never
//   leaves this module.
//
// **It is deliberately not `ScriptValue` widened.** That type is what crosses a
// world boundary, where rule 3 says everything is a copy and a handle means
// nothing - adding an instance tag to it would make the wrong thing expressible
// on a bus. Two types is the correct answer here, and the duplication is a
// dozen fields rather than a mechanism.
//
// ## What a host must hold to
//
// **Every call runs on the thread that beat the runtime**, inside the host's own
// frame, because that is where `Runtime::Heartbeat` was called from. A host that
// answered from another thread would be writing a world it does not own, which
// `ecs::Store` aborts on.
//
// **A refusal is a message, not a crash.** `Call` returns `false` and fills
// `failure`, and the script sees an ordinary error naming it. A host that
// aborted would take the editor down with a plugin's typo.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::script {

	struct ScriptValue;

	// What a `HostValue` carries.
	//
	// @since v0.12
	enum class HostTag : uint8_t {
		Nil,
		Boolean,
		Number,
		String,
		Array,
		Map,

		// An entity in the world this runtime was built against.
		Instance,

		// A function in the script's VM, named across the gap. See
		// `HostCallback`.
		Callback,

		Vector3,
		Color3,
		CFrame,

		// Raw bytes in `Text`: a Luau `buffer`, or a JavaScript `Uint8Array`
		// or `ArrayBuffer`. Answered to JavaScript as a `Uint8Array`.
		//
		// @since v0.26.1
		Buffer,

		// Any other value a `ScriptValue` holds, such as a `UDim2` in teleport
		// data. Only a host answers one.
		Data,
	};

	// A function in a script's VM that a host may call later.
	//
	// **An opaque id, because the reference is the module's.** What this stands
	// for is a registry ref, which is a VM concept and stays behind
	// `Runtime::Invoke`. A host holds the number, calls it when a button is
	// pressed, and releases it when the button goes away.
	//
	// **A host that never releases leaks a closure for the life of the
	// runtime**, which is a plugin's whole session - survivable, and still worth
	// releasing, because a panel that is opened and closed a hundred times
	// should not hold a hundred handlers.
	//
	// @since v0.12
	struct HostCallback {
		// Zero for a value that names no function.
		uint64_t Id = 0;

		// Whether this names a function.
		//
		// @return `true` when it came from a script.
		bool Valid() const {
			return Id != 0;
		}

		// Compares ids, so a host can find the entry it stored.
		//
		// @param other The callback to compare.
		// @return `true` when both name the same function.
		bool operator==(const HostCallback &other) const {
			return Id == other.Id;
		}
	};

	// One value crossing between a script and its host.
	//
	// @since v0.12
	struct HostValue {
		// Which of the fields below carries the value.
		HostTag Tag = HostTag::Nil;

		// Set for `Boolean`.
		bool Boolean = false;

		// Set for `Number`. A double, always: both languages hold one.
		double Number = 0.0;

		// Set for `String` and `Buffer`. Bytes rather than characters.
		std::string Text;

		// Set for `Array`, in order.
		//
		// **An empty Luau table arrives here rather than as a `Map`.** `{}` is
		// the same value either way and the binding has to pick one; a host
		// expecting a map finds no entries under either tag, where a host
		// expecting a list would get a tag it refuses. See `LuauHostCalls.cpp`.
		std::vector<HostValue> Items;

		// Set for `Map`, in the order the script's table was walked.
		//
		// **Not sorted, unlike `ScriptValue`'s.** That type sorts because it is
		// about to be hashed into a wire format two machines have to agree on;
		// this one is consumed in the same process by the host that asked for
		// it, and imposing an order would cost a sort on every call to make a
		// guarantee nobody here needs.
		std::vector<std::pair<std::string, HostValue>> Entries;

		// Set for an `Array` answered as several return values. Luau receives
		// the items as a tuple (`local can, name = Service:Get()`); JavaScript
		// has no multiple returns and receives the array. Only read on the
		// top-level result of a call.
		bool Spread = false;

		// Set for `Instance`.
		ecs::Entity Instance;

		// Set for `Callback`.
		HostCallback Callback;

		// Set for `Vector3`, `Color3` and `CFrame` respectively.
		//@{
		core::Vector3 Vector;
		core::Color3 Colour;
		core::CFrame Frame;
		//@}

		// Set for `Data`.
		std::shared_ptr<const ScriptValue> Data;

		// Constructs nil.
		HostValue() = default;

		// Constructs a value of one tag with everything else defaulted.
		//
		// @param tag Which kind of value.
		explicit HostValue(HostTag tag) : Tag(tag) {}

		// --- the shapes a host reads, so every reader is not a switch ---------
		//
		// A host answers questions like "the second argument, as a string, or
		// empty". Written once here rather than at every call site, because the
		// alternative is thirty copies of a tag test and one of them forgetting.

		// This value's text, or empty when it is not a string.
		//
		// @return The text.
		std::string_view AsText() const {
			return Tag == HostTag::String ? std::string_view(Text) : std::string_view{};
		}

		// This value's number, or a fallback when it is not one.
		//
		// @param fallback What to answer for a value of another tag.
		// @return The number.
		double AsNumber(double fallback = 0.0) const {
			return Tag == HostTag::Number ? Number : fallback;
		}

		// This value's truth. A nil or a false is false and everything else is
		// true, which is Luau's own rule.
		//
		// @return Whether the value is truthy.
		bool AsBoolean() const {
			return Tag != HostTag::Nil && (Tag != HostTag::Boolean || Boolean);
		}

		// This value's instance, or `NULL_ENTITY`.
		//
		// @return The entity.
		ecs::Entity AsInstance() const {
			return Tag == HostTag::Instance ? Instance : ecs::Entity{};
		}

		// Builders, so a host answering a call reads as what it answers.
		//@{
		static HostValue Of(bool value);
		static HostValue Of(double value);
		static HostValue Of(std::string_view value);
		static HostValue Of(ecs::Entity value);
		static HostValue Bytes(std::string bytes);
		static HostValue List(std::vector<HostValue> items);
		static HostValue Tuple(std::vector<HostValue> items);
		//@}
	};

	// A stable, human-readable name for a tag.
	//
	// **So a host's refusal can say what it was given.** "expects an array of
	// Instances, and item 2 is a string" is a message somebody can act on where
	// "bad argument" is not, and every host would otherwise write this switch
	// itself.
	//
	// @param tag The tag to name.
	// @return A view valid for the lifetime of the process.
	// @since v0.12
	const char *Describe(HostTag tag);

	// Whether a service member is an event rather than a method.
	//
	// A member named `On` plus an uppercase letter (`ChangeHistoryService.OnUndo`)
	// or ending in `Changed` (`Selection.SelectionChanged`) is installed as a
	// Roblox-style signal: `OnUndo:Connect(f)` and
	// `OnUndo:Once(f)` return a connection with `Disconnect`, many handlers may
	// be connected, and calling the member directly still forwards to the host.
	// The host itself sees one call carrying one dispatching handler.
	//
	// @param member The part of a dotted host name after the dot.
	// @return Whether both adapters install it as a signal.
	// @since v0.25
	bool IsHostSignal(std::string_view member);

	// One argument list, as a host receives it.
	using HostArguments = std::span<const HostValue>;

	// What a program offers the scripts it runs.
	//
	// **One method, because the alternative is a vtable per feature.** A host
	// that grew a virtual per name would need this module recompiled every time
	// it added one, which is the coupling the seam exists to remove: the editor
	// adds `CreateDockWidget` and `script` does not change.
	//
	// @since v0.12
	class HostSurface {
	  public:
		virtual ~HostSurface() = default;

		HostSurface(const HostSurface &) = delete;
		HostSurface &operator=(const HostSurface &) = delete;
		HostSurface(HostSurface &&) = delete;
		HostSurface &operator=(HostSurface &&) = delete;

		// Answers one call from a script.
		//
		// **Runs on the thread that beat the runtime**, inside the host's frame,
		// so it may touch the world the runtime was built against and nothing
		// else.
		//
		// @param name      What the script called.
		// @param arguments What it passed, in order.
		// @param result    Filled in on success. Left nil for a call that
		//                  answers nothing.
		// @param failure   Filled in on refusal, in the words a script author
		//                  should read.
		// @return `false` to raise a script error naming `failure`.
		virtual bool
		Call(std::string_view name, HostArguments arguments, HostValue &result, std::string &failure) = 0;

		// Every name this host answers.
		//
		// **Used to build the global rather than to document it**, so a name the
		// host does not list is one a script cannot call - which turns a typo
		// into "no such member" at the call site instead of a refusal from
		// inside the host.
		//
		// @return The callable names.
		virtual std::vector<std::string> Names() const = 0;

		// What the table of those names is called in a script.
		//
		// **So a host's API reads as its own rather than as plumbing.** An
		// editor's is `plugin`, and `plugin.CreateToolbar(...)` is what a person
		// who has written a Roblox plugin expects - where `host.CreateToolbar`
		// would read as an implementation detail leaking into a surface.
		//
		// One table and one name, not several: a host that wanted two
		// vocabularies would be two hosts.
		//
		// @return The global's name.
		virtual std::string_view GlobalName() const {
			return "host";
		}

		// The instance the global names instead of a table, or `NULL_ENTITY`.
		//
		// A Studio plugin's `plugin` is its `Plugin` instance, so `plugin.Name`,
		// `plugin.Parent` and `plugin:CreateToolbar(...)` all work. The flat
		// names stay reachable as members of that one instance, so code
		// written against the table keeps running. Luau only; JavaScript keeps
		// the table.
		//
		// @return The instance, or `NULL_ENTITY` for a table global.
		// @since v0.26
		virtual ecs::Entity GlobalInstance() const {
			return {};
		}

		// --- instance members ------------------------------------------------
		//
		// **A name starting with `@` is a member of a class**, answered by the
		// host for every instance of that class or a subclass:
		//
		// | Name | Script form | Call arguments |
		// |---|---|---|
		// | `@Plugin:CreateToolbar` | `plugin:CreateToolbar(name)` | instance, then the rest |
		// | `@PluginToolbarButton.Enabled` | `button.Enabled`, `button.Enabled = v` | instance, plus the
		// value on a write | | `@PluginToolbarButton!Click` | `button.Click:Connect(f)` | none; the host
		// fires it |
		//
		// Events are ordinary `RBXScriptSignal`s keyed by instance and event
		// name, fired through `Runtime::FireHostEvent`. These names never become
		// globals or service tables.

		// --- services ---------------------------------------------------------
		//
		// **A name with a dot in it is a service**, and the part before the dot
		// is its global. `Selection.Get` becomes `Selection:Get()`, which
		// `game:GetService("Selection")` then finds for free - that function
		// resolves a service by looking up a global of the same name, so a host
		// offering one needs nothing added to it.
		//
		// **Roblox's own split, and the reason to keep it.** A selection is a
		// thing the editor *has*, so it is reached the way every other service
		// is; a host's flat table is what the *caller* is doing. A host that put
		// everything on one table would be readable and would also be teaching a
		// plugin author a second vocabulary for an idea they already have.
		//
		// **Both call forms work.** `Selection:Get()` passes the service table
		// as the first argument and `Selection.Get()` does not; the binding
		// drops it only when it is *that service's own* table, so a method whose
		// first real argument is a table does not lose it.

		// --- suspension ------------------------------------------------------
		//
		// **A host that cannot answer yet suspends the caller instead of
		// refusing.** The editor's history is the case: asked from inside one of
		// the editor's own callbacks, an undo would replay commands under the
		// frame that is still drawing the plugin that asked. The host remembers
		// the request, suspends the caller here, runs it at its own safe point and
		// answers through `Runtime::ResolveHostCall`. The caller resumes at that
		// runtime's next heartbeat, which is a host reply the barrier delivers
		// like every other resume source.
		//
		// A binding opens each call with `BeginCall`, saying whether the calling
		// thread can wait, and closes it with `EndCall`. Calls nest, because a host
		// call may run a script callback that calls the host again.

		// What a binding saves around one `Call`.
		struct CallState {
			// Whether the calling thread can wait.
			bool Suspendable = false;
			// The token the host suspended the caller on, or zero.
			uint64_t Token = 0;
		};

		// Whether the call being answered may suspend its caller.
		//
		// @return `false` outside a call, and for a caller that cannot wait: a
		//         Luau callback the host needs a return value from, for one.
		bool CanSuspend() const {
			return Current.Suspendable;
		}

		// Suspends the caller once this `Call` returns `true`.
		//
		// @param token Nonzero, and unique among this host's unresolved calls.
		// @return `false` when the caller cannot wait; the host must answer now.
		bool SuspendCaller(uint64_t token) {
			if (!Current.Suspendable || token == 0) return false;
			Current.Token = token;
			return true;
		}

		// Opens one call. Binding side.
		//
		// @param suspendable Whether the calling thread can wait.
		// @return The enclosing call's state, for `EndCall`.
		CallState BeginCall(bool suspendable) {
			const CallState previous = Current;
			Current = CallState{suspendable, 0};
			return previous;
		}

		// Closes one call and restores the enclosing one. Binding side.
		//
		// @param previous What `BeginCall` returned.
		// @return The token to suspend the caller on, or zero to answer now.
		uint64_t EndCall(CallState previous) {
			const uint64_t token = Current.Token;
			Current = previous;
			return token;
		}

	  protected:
		HostSurface() = default;

	  private:
		CallState Current;
	};
}
