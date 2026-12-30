// Everything a JavaScript author reaches for once the property surface exists.
//
// **The second consumer for every binding, which is the point of having two
// VMs.** `JsBindings.cpp` is the property surface - `Instance.new`, accessors,
// `Enum`, `workspace` - and this is signals, the instance methods, `task`, the
// datatype vocabulary, the clock and the store services. Split because the two
// halves are reviewed differently and one file would have been four thousand
// lines.
//
// Nothing here decides an *order*. `SignalTable`, `ChangeQueue` and `TaskQueue`
// are the same types the Luau side uses, so which handler runs first, what a
// disconnect during a fire does and which tick a wait resumes on are answered
// once for both languages. What this file supplies is the callables and the
// spellings.
//
// ## The one genuinely different mechanism
//
// **A suspended script is a `Promise`, not a coroutine.** Luau has coroutines
// and JavaScript does not; what JavaScript has is `await`, and a promise
// resolved by the host at a barrier is exactly the same contract -
// `docs/retired/SCRIPT_CONCURRENCY.md` §1's "a script may only resume from something
// the barrier delivers in a deterministic order". `JS_ExecutePendingJob` is what
// makes that true rather than aspirational: the host drives the microtask
// queue, so a reaction runs at a point the engine picked. A JS engine without
// that API would have had to be rejected on rule 5 alone.

#include "JavaScriptRuntime.hpp"
#include "JsBindings.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/TweenInfo.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/gui/Video.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/Capabilities.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/CellState.hpp>
#include <engine/world/Postbox.hpp>

#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::Entity;
		using ecs::Store;
		using world::BusKind;
		using world::BusStatus;
		using world::Postbox;
		using world::Ticket;

		// --- small helpers ---------------------------------------------------

		double Number(JSContext *context, int argc, JSValueConst *argv, int index, double fallback = 0.0) {
			if (index >= argc) {
				return fallback;
			}

			double value = fallback;
			if (JS_ToFloat64(context, &value, argv[index]) != 0) {
				return fallback;
			}
			return value;
		}

		// One userdata of a plain value type.
		//
		// Every datatype below is trivially copyable and needs the same two
		// operations, so they are written once rather than eleven times. The
		// class id is what makes the check safe: `Vector2` and `UDim` are both
		// two floats, so a check on shape would pass for either.
		template <class T> JSValue Make(JSContext *context, JSClassID id, const T &value) {
			JSValue object = JS_NewObjectClass(context, static_cast<int>(id));
			if (JS_IsException(object)) {
				return object;
			}
			JS_SetOpaque(object, new T(value));
			return object;
		}

		template <class T> T *As(JSContext *context, JSValueConst value, JSClassID id) {
			auto *held = static_cast<T *>(JS_GetOpaque2(context, value, id));
			if (held == nullptr) {
				// The class check throws. Cleared, because most callers are
				// asking rather than asserting.
				JS_FreeValue(context, JS_GetException(context));
			}
			return held;
		}

		// The finaliser every value class shares.
		template <class T> void FreePayload(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<T *>(JS_GetAnyOpaque(value, &id));
		}

		std::string ExceptionOf(JSContext *context, const char *fallback) {
			JSValue thrown = JS_GetException(context);

			std::string message;
			if (const char *text = JS_ToCString(context, thrown); text != nullptr) {
				message = text;
				JS_FreeCString(context, text);
			}
			JS_FreeValue(context, thrown);
			return message.empty() ? fallback : message;
		}

		// --- signals ---------------------------------------------------------

		// What a signal object carries: which signal, and whose.
		//
		// Three fields and no list - the connections live in `SignalTable`, so
		// two scripts that reached the same signal by different routes hold the
		// same thing rather than two objects that behave alike.
		struct SignalPayload {
			SignalKind Kind = SignalKind::Heartbeat;
			Entity Subject;
			Name Property;
		};

		SignalPayload *AsSignal(JSContext *context, JSValueConst value) {
			return As<SignalPayload>(context, value, JsOf(context).SignalClass);
		}

		ConnectionId *AsConnection(JSContext *context, JSValueConst value) {
			return As<ConnectionId>(context, value, JsOf(context).ConnectionClass);
		}

		// Starts recording what a tree signal needs, on the first connection.
		//
		// **The same two mechanisms the Luau side installs, and neither is
		// optional here.** Four of the five are recorded and delivered at the
		// barrier, so the store has to be told to record; `DescendantRemoving`
		// is dispatched from inside the store before the removal, so the store
		// has to be given somewhere to dispatch to.
		//
		// Late rather than with the runtime, for the reason `.Changed` observes
		// late: the removal fan-out walks the leaving subtree and every
		// ancestor above it, and a world nobody asked must not pay for it.
		void WatchJsTreeFor(JSContext *context, SignalKind kind) {
			JsContext &bound = JsOf(context);

			if (kind == SignalKind::ChildAdded || kind == SignalKind::DescendantAdded ||
				kind == SignalKind::AncestryChanged) {
				bound.World->ObserveTree(&bound);
				return;
			}

			if (kind == SignalKind::PlayerAdded) {
				bound.World->ObserveTree(&bound);
				return;
			}

			// `ChildRemoved` is delivered at the barrier like the four above,
			// and also needs the removal hook below to note each leaving
			// instance's name, so a handler can read a destroyed child's `Name`.
			// The end of a contact may name a destroyed part for the same reason.
			if (kind == SignalKind::ChildRemoved || kind == SignalKind::TouchEnded ||
				kind == SignalKind::PhysicsContact) {
				bound.World->ObserveTree(&bound);
			} else if (kind == SignalKind::DescendantRemoving || kind == SignalKind::PlayerRemoving ||
					   kind == SignalKind::CharacterRemoving) {
				bound.RemovingSignals = true;
			} else {
				return;
			}
			if (bound.RemovingHooked) {
				return;
			}
			bound.RemovingHooked = true;

			ecs::Store *world = bound.World;
			bound.World->OnDescendantRemoving(
				[context, world](Entity ancestor, Entity leaving) {
					JsContext &hooked = JsOf(context);
					// Once per leaving instance, from its own parent, and only while
					// a tree pump will deliver and then drop the record.
					if (world->TreeObserved() && world->ParentOf(leaving) == ancestor) {
						hooked.Departed.Record(
							leaving, {InstanceNameOf(*world, leaving), InstanceClassOf(*world, leaving)}
						);
					}
					if (!hooked.RemovingSignals) {
						return;
					}

					JavaScriptRuntime *runtime = JsOf(context).OwnerRuntime;
					if (runtime == nullptr) {
						ENGINE_WARN("[script] DescendantRemoving has no owning JavaScript runtime");
						return;
					}
					JavaScriptRuntime::EntryGuard guard(*runtime);
					if (!guard) {
						ENGINE_WARN(
							"[script] a DescendantRemoving handler was refused: {}", runtime->LastError()
						);
						return;
					}

					JSValue subject = MakeJsInstance(context, leaving);

					// **Logged rather than returned**, because there is nowhere to
					// return it to: this runs underneath `Store::SetParent`, called
					// from wherever in the engine chose to move something. A
					// handler that throws must not take the reparent with it.
					const std::string failed =
						FireJsSignal(context, SignalKind::DescendantRemoving, ancestor, 1, &subject);
					if (!failed.empty()) {
						ENGINE_WARN("[script] a DescendantRemoving handler failed: {}", failed);
					}

					// `game` is above every service, and hears what leaves the tree.
					if (hooked.Signals.Count(SignalKind::DescendantRemoving, DATA_MODEL) != 0 &&
						IsGameService(*world, ancestor) &&
						!UnderDataModel(*world, world->RemovalDestination())) {
						const std::string gone =
							FireJsSignal(context, SignalKind::DescendantRemoving, DATA_MODEL, 1, &subject);
						if (!gone.empty()) {
							ENGINE_WARN("[script] a DescendantRemoving handler failed: {}", gone);
						}
					}

					// The Luau side's reason, unchanged: a character dies by being
					// destroyed, so the barrier would hand a handler a model it
					// cannot read a property off. `PlayerLosingCharacter` is what
					// makes this fire once rather than once per ancestor.
					if (const Entity losing = PlayerLosingCharacter(*world, ancestor, leaving);
						losing != ecs::NULL_ENTITY) {
						const std::string lost =
							FireJsSignal(context, SignalKind::CharacterRemoving, losing, 1, &subject);
						if (!lost.empty()) {
							ENGINE_WARN("[script] a CharacterRemoving handler failed: {}", lost);
						}
					}

					// The Luau side's reason, unchanged: `PlayerRemoving` rides
					// this hook because a game saving somebody's progress on the
					// way out needs the player still there to read.
					if (IsPlayerLeaving(*world, ancestor, leaving)) {
						const std::string left =
							FireJsSignal(context, SignalKind::PlayerRemoving, ancestor, 1, &subject);
						if (!left.empty()) {
							ENGINE_WARN("[script] a PlayerRemoving handler failed: {}", left);
						}
					}

					JS_FreeValue(context, subject);
				},
				&bound
			);
		}

		JSValue ConnectTo(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, bool once) {
			JsContext &bound = JsOf(context);

			SignalPayload *signal = AsSignal(context, self);
			if (signal == nullptr) {
				return JS_ThrowTypeError(context, "not a signal");
			}
			if (argc < 1 || !JS_IsFunction(context, argv[0])) {
				return JS_ThrowTypeError(context, "Connect needs a function");
			}

			// **`.Changed` starts observing on the first connection**, not when
			// the instance is made. Observing a component is an archetype move,
			// and paying it for every part in a scene because one of them might
			// be watched later is what makes a feature not worth having.
			if (signal->Kind == SignalKind::Changed || signal->Kind == SignalKind::PropertyChanged) {
				bound.Changes.Watch(*bound.World, signal->Subject, signal->Property);
			}
			WatchJsTreeFor(context, signal->Kind);
			if (IsGuiInputSignal(signal->Kind)) {
				const std::string warning = SignalCapabilityWarning(
					*bound.World, JsExecutionRole(context), signal->Kind, signal->Subject
				);
				if (!warning.empty() &&
					bound.CapabilityWarned.insert(static_cast<uint8_t>(signal->Kind)).second)
					ENGINE_WARN("[script] {}", warning);
			}

			const ConnectionId id = bound.Signals.Connect(
				signal->Kind, signal->Subject, Retain(context, argv[0]), signal->Property
			);
			if (once) {
				bound.Signals.MarkOnce(id);
			}
			return MakeJsConnection(context, id);
		}

		JSValue SignalConnect(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			return ConnectTo(context, self, argc, argv, false);
		}

		JSValue SignalOnce(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			return ConnectTo(context, self, argc, argv, true);
		}

		JSValue ConnectionDisconnect(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const ConnectionId *id = AsConnection(context, self);
			if (id == nullptr) {
				return JS_ThrowTypeError(context, "not a connection");
			}

			CallbackRef released = 0;
			if (JsOf(context).Signals.Disconnect(*id, released)) {
				// Released after the table has forgotten it, so a fire in
				// progress cannot reach a ref that no longer resolves.
				Release(context, released);
			}

			// Disconnecting twice is not an error, for the reason the Luau side
			// gives: a cleanup path runs whether or not something else already
			// ran, and making the ordinary case throw pushes every author into a
			// try/catch.
			return JS_UNDEFINED;
		}

		JSValue ConnectionConnected(JSContext *context, JSValueConst self) {
			const ConnectionId *id = AsConnection(context, self);
			if (id == nullptr) {
				return JS_ThrowTypeError(context, "not a connection");
			}
			return JS_NewBool(context, JsOf(context).Signals.Connected(*id));
		}

		// `a.Equals(b)` on a signal, because `===` on two objects is identity
		// and cannot be overloaded. Luau spells this `a == b` through `__eq`.
		JSValue SignalEquals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const SignalPayload *left = AsSignal(context, self);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "Equals needs a signal");
			}

			const SignalPayload *right = AsSignal(context, argv[0]);
			if (right == nullptr) {
				return JS_NewBool(context, 0);
			}
			return JS_NewBool(
				context,
				left->Kind == right->Kind && left->Subject == right->Subject &&
					left->Property == right->Property
			);
		}

		// --- the instance signals, and the methods that are no longer here ------
		//
		// **Twenty `JSCFunction`s stood here until v0.18 and every one of them had
		// a Luau twin.** They are `ScriptMethods.cpp`'s and `GuiMethods.cpp`'s
		// rows now, installed through `InstallJsNeutralMethods`, so what is left
		// in this file is the half a language genuinely decides: the signal
		// getters below, the codec bridge and the datatype vocabulary.
		//
		// A getter still checks its own receiver where a method no longer does -
		// `NeutralJsMethod` does that once for every row, and there is no
		// equivalent trampoline for a `JS_CGETSET_DEF`.

		Entity SelfEntity(JSContext *context, JSValueConst self) {
			return JsEntityOf(context, self);
		}

		bool IsJsRemoteEvent(JSContext *context, ecs::Entity instance) {
			return JsOf(context).World->IsA(instance, ecs::Classes::Find(Name("RemoteEvent")));
		}

		// `remote.OnServerEvent` and `remote.OnClientEvent`.
		template <SignalKind Kind> JSValue RemoteEventSignal(JSContext *context, JSValueConst self) {
			const auto &role = JsExecutionRole(context);
			const Entity instance = InstanceForScriptRead(
				*JsOf(context).World, SelfEntity(context, self), role.Client && !role.Server
			);
			if (!IsJsRemoteEvent(context, instance))
				return JS_ThrowTypeError(context, "this signal requires a RemoteEvent");
			return MakeJsSignal(context, Kind, instance);
		}

		// `instance.Changed` - a getter, because it takes no arguments and
		// Roblox spells it as a property.
		JSValue InstanceChanged(JSContext *context, JSValueConst self) {
			const Entity instance = SelfEntity(context, self);
			if (instance == ecs::NULL_ENTITY) {
				return JS_ThrowTypeError(context, "not an instance");
			}
			return MakeJsSignal(context, SignalKind::Changed, instance);
		}

		// The tree's own signals, as getters for the same reason `Changed` is
		// one: Roblox spells them as properties and they take no arguments.
		//
		// **One template rather than five near-copies.** Each differs only in
		// which kind it names, and five hand-written bodies is five places for
		// the null check to be forgotten.
		template <SignalKind Kind> JSValue InstanceTreeSignal(JSContext *context, JSValueConst self) {
			const Entity instance = SelfEntity(context, self);
			if (instance == ecs::NULL_ENTITY) {
				return JS_ThrowTypeError(context, "not an instance");
			}
			return MakeJsSignal(context, Kind, instance);
		}

		// --- task ------------------------------------------------------------

		// A promise, with its resolver kept for the barrier to call.
		//
		// `JS_NewPromiseCapability` hands back the promise and the two functions
		// that settle it. The resolver is retained through the same `CallbackRef`
		// machinery a connection uses, so `TaskQueue` - which knows nothing about
		// JavaScript - can name it.
		JSValue MakePendingPromise(JSContext *context, CallbackRef &resolver) {
			JSValue settle[2];
			JSValue promise = JS_NewPromiseCapability(context, settle);
			if (JS_IsException(promise)) {
				return promise;
			}

			resolver = Retain(context, settle[0]);
			JS_FreeValue(context, settle[0]);
			JS_FreeValue(context, settle[1]);
			return promise;
		}

		JSValue TaskWait(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const uint64_t ticks = bound.Clock.CountFor(*bound.World, Number(context, argc, argv, 0, 0.0));

			CallbackRef resolver = 0;
			JSValue promise = MakePendingPromise(context, resolver);
			if (JS_IsException(promise)) {
				return promise;
			}

			bound.Tasks.Delay(resolver, bound.Clock.Now(*bound.World) + ticks);
			bound.WaitTicks.insert_or_assign(resolver, ticks);
			return promise;
		}

		JSValue TaskSpawn(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1 || !JS_IsFunction(context, argv[0])) {
				return JS_ThrowTypeError(context, "task.spawn needs a function");
			}

			// **Synchronous up to the first suspension**, which is what Roblox's
			// `task.spawn` is. There is no thread to make: an async function
			// called here runs to its first `await` and returns a promise the
			// host's job queue will drive.
			JSValue result = JS_Call(context, argv[0], JS_UNDEFINED, argc - 1, argv + 1);
			if (JS_IsException(result)) {
				// A failure ends the spawned work and not the code that spawned it.
				JsContext &bound = JsOf(context);
				JSValue thrown = JS_GetException(context);
				std::string failure = ReportJsFailure(context, thrown);
				JS_FreeValue(context, thrown);
				if (bound.SpawnFailure.empty()) bound.SpawnFailure = std::move(failure);
				return JS_UNDEFINED;
			}
			return result;
		}

		JSValue TaskDefer(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1 || !JS_IsFunction(context, argv[0])) {
				return JS_ThrowTypeError(context, "task.defer needs a function");
			}

			JsContext &bound = JsOf(context);
			bound.Tasks.Defer(Retain(context, argv[0]));
			return JS_UNDEFINED;
		}

		JSValue TaskDelay(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2 || !JS_IsFunction(context, argv[1])) {
				return JS_ThrowTypeError(context, "task.delay needs a duration and a function");
			}

			JsContext &bound = JsOf(context);
			const uint64_t ticks = bound.Clock.CountFor(*bound.World, Number(context, argc, argv, 0, 0.0));

			const CallbackRef reference = Retain(context, argv[1]);
			bound.Tasks.Delay(reference, bound.Clock.Now(*bound.World) + ticks);
			return JS_NewInt32(context, reference);
		}

		// `task.cancel(handle)` - the integer `task.delay` returned.
		//
		// **A number rather than a thread object**, because JavaScript has no
		// thread to hand back. Luau returns the coroutine; here the handle is
		// the same integer the queue is keyed on, which is the honest shape
		// rather than a wrapper object that would only ever hold it.
		JSValue TaskCancel(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1) {
				return JS_ThrowTypeError(context, "task.cancel needs a handle");
			}

			int32_t handle = 0;
			if (JS_ToInt32(context, &handle, argv[0]) != 0) {
				return JS_EXCEPTION;
			}

			JsContext &bound = JsOf(context);
			const bool cancelled = bound.Tasks.Cancel(handle);
			if (cancelled) {
				bound.WaitTicks.erase(handle);
				Release(context, handle);
			}
			return JS_NewBool(context, cancelled);
		}

		// --- the clock -------------------------------------------------------

		JSValue ClockTime(JSContext *context, JSValueConst, int, JSValueConst *) {
			return JS_NewFloat64(context, JsOf(context).Clock.Elapsed(*JsOf(context).World));
		}

		JSValue ClockTick(JSContext *context, JSValueConst, int, JSValueConst *) {
			return JS_NewFloat64(context, static_cast<double>(JsOf(context).World->Time().Tick));
		}

		// --- os and DateTime -------------------------------------------------
		//
		// The same values `LuauHost.cpp` hands a Luau script: the world's
		// anchored real time plus simulated time, and one timer sample per
		// tick. `DateTime.hpp` has the calendar.

		int64_t NowMillis(JSContext *context) {
			const JsContext &bound = JsOf(context);
			return static_cast<int64_t>(std::llround(UnixNow(*bound.World, bound.Clock) * 1000.0));
		}

		JSValue MathRandom(JSContext *context, JSValueConst, int, JSValueConst *) {
			JsContext &bound = JsOf(context);
			return JS_NewFloat64(
				context, core::Random::Float(bound.RandomDraws++, RandomSeedOf(*bound.World))
			);
		}

		int64_t LocalOffsetMillis(JSContext *context) {
			const JsContext &bound = JsOf(context);
			return static_cast<int64_t>(UtcOffsetNow(*bound.World, bound.Clock)) * 1000;
		}

		JSValue MakeDateTime(JSContext *context, int64_t millis) {
			if (!datetime::InRange(millis)) {
				return JS_ThrowRangeError(
					context, "DateTime is out of range: it holds the years 1400 through 9999"
				);
			}
			JSValue object = JS_NewObjectClass(context, static_cast<int>(JsOf(context).DateTimeClass));
			if (JS_IsException(object)) return object;
			JS_SetOpaque(object, new int64_t(millis));
			return object;
		}

		const int64_t *DateTimeOf(JSContext *context, JSValueConst value) {
			auto *held = static_cast<const int64_t *>(JS_GetOpaque(value, JsOf(context).DateTimeClass));
			return held;
		}

		void FreeDateTime(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<int64_t *>(JS_GetAnyOpaque(value, &id));
		}

		std::string
		StringArgument(JSContext *context, int argc, JSValueConst *argv, int index, const char *fallback) {
			if (index >= argc || JS_IsUndefined(argv[index])) return fallback;
			const char *text = JS_ToCString(context, argv[index]);
			if (text == nullptr) return fallback;
			std::string copy(text);
			JS_FreeCString(context, text);
			return copy;
		}

		int64_t CivilArguments(JSContext *context, int argc, JSValueConst *argv) {
			const auto field = [&](int index, double fallback) {
				return static_cast<int64_t>(Number(context, argc, argv, index, fallback));
			};
			return datetime::FromCivil(
				field(0, 1970), field(1, 1), field(2, 1), field(3, 0), field(4, 0), field(5, 0), field(6, 0)
			);
		}

		JSValue DateTimeNow(JSContext *context, JSValueConst, int, JSValueConst *) {
			return MakeDateTime(context, NowMillis(context));
		}

		JSValue DateTimeFromSimulated(JSContext *context, JSValueConst, int, JSValueConst *) {
			const JsContext &bound = JsOf(context);
			return MakeDateTime(
				context, static_cast<int64_t>(std::llround(bound.Clock.Elapsed(*bound.World) * 1000.0))
			);
		}

		JSValue DateTimeFromUnix(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeDateTime(
				context, static_cast<int64_t>(std::llround(Number(context, argc, argv, 0, 0.0) * 1000.0))
			);
		}

		JSValue DateTimeFromUnixMillis(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeDateTime(
				context, static_cast<int64_t>(std::llround(Number(context, argc, argv, 0, 0.0)))
			);
		}

		JSValue DateTimeFromUniversal(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeDateTime(context, CivilArguments(context, argc, argv));
		}

		JSValue DateTimeFromLocal(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeDateTime(context, CivilArguments(context, argc, argv) - LocalOffsetMillis(context));
		}

		// `undefined` on text that is not an ISO 8601 date, where Luau gets `nil`.
		JSValue DateTimeFromIso(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const std::optional<int64_t> millis =
				datetime::ParseIso(StringArgument(context, argc, argv, 0, ""));
			return millis ? MakeDateTime(context, *millis) : JS_UNDEFINED;
		}

		JSValue PartsObject(JSContext *context, int64_t millis) {
			const datetime::Civil civil = datetime::ToCivil(millis);
			JSValue object = JS_NewObject(context);
			JS_SetPropertyStr(
				context, object, "Year", JS_NewFloat64(context, static_cast<double>(civil.Year))
			);
			JS_SetPropertyStr(context, object, "Month", JS_NewInt32(context, civil.Month));
			JS_SetPropertyStr(context, object, "Day", JS_NewInt32(context, civil.Day));
			JS_SetPropertyStr(context, object, "Hour", JS_NewInt32(context, civil.Hour));
			JS_SetPropertyStr(context, object, "Minute", JS_NewInt32(context, civil.Minute));
			JS_SetPropertyStr(context, object, "Second", JS_NewInt32(context, civil.Second));
			JS_SetPropertyStr(context, object, "Millisecond", JS_NewInt32(context, civil.Millisecond));
			return object;
		}

		// Which `DateTime` method a `JS_CFUNC_MAGIC_DEF` row stands for. QuickJS
		// hands the row's `magic` back as an int, so the enum names it at both
		// ends: the member table below and the switch in `DateTimeMember`.
		enum class DateTimeMethod {
			ToUniversal,
			ToLocal,
			ToIso,
			FormatUniversal,
			FormatLocal,
			Equals,
			ValueOf,
		};

		// Which `DateTime` getter a `JS_CGETSET_MAGIC_DEF` row stands for.
		enum class DateTimeField {
			UnixSeconds,
			UnixMillis,
		};

		// One `DateTime` method, by `magic`: the methods share the receiver check.
		JSValue
		DateTimeMember(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const int64_t *held = DateTimeOf(context, self);
			if (held == nullptr) return JS_ThrowTypeError(context, "not a DateTime");
			const int64_t millis = *held;
			switch (static_cast<DateTimeMethod>(magic)) {
			case DateTimeMethod::ToUniversal:
				return PartsObject(context, millis);
			case DateTimeMethod::ToLocal:
				return PartsObject(context, millis + LocalOffsetMillis(context));
			case DateTimeMethod::ToIso:
				return JS_NewString(context, datetime::ToIso(millis).c_str());
			case DateTimeMethod::FormatUniversal:
				return JS_NewString(
					context, datetime::Format(millis, StringArgument(context, argc, argv, 0, "")).c_str()
				);
			case DateTimeMethod::FormatLocal:
				return JS_NewString(
					context,
					datetime::Format(
						millis + LocalOffsetMillis(context), StringArgument(context, argc, argv, 0, "")
					)
						.c_str()
				);
			case DateTimeMethod::Equals: {
				const int64_t *other = argc > 0 ? DateTimeOf(context, argv[0]) : nullptr;
				return JS_NewBool(context, other != nullptr && *other == millis);
			}
			case DateTimeMethod::ValueOf:
				// `valueOf`, so `<` and `>` compare two dates.
				return JS_NewFloat64(context, static_cast<double>(millis));
			}
			return JS_ThrowInternalError(context, "unknown DateTime method %d", magic);
		}

		JSValue DateTimeGet(JSContext *context, JSValueConst self, int magic) {
			const int64_t *held = DateTimeOf(context, self);
			if (held == nullptr) return JS_ThrowTypeError(context, "not a DateTime");
			return JS_NewFloat64(
				context,
				static_cast<double>(
					static_cast<DateTimeField>(magic) == DateTimeField::UnixSeconds
						? datetime::FloorSeconds(*held)
						: *held
				)
			);
		}

		JSValue OsClock(JSContext *context, JSValueConst, int, JSValueConst *) {
			JsContext &bound = JsOf(context);
			return JS_NewFloat64(context, bound.Reads.Next(ClockNow(*bound.World, bound.Clock)));
		}

		// `os.time(table?)`, a date table read as UTC, as in Luau.
		JSValue OsTime(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1 || JS_IsUndefined(argv[0]) || JS_IsNull(argv[0])) {
				return JS_NewFloat64(
					context, static_cast<double>(datetime::FloorSeconds(NowMillis(context)))
				);
			}
			int64_t fields[6] = {};
			const struct {
				const char *Name;
				std::optional<int64_t> Fallback;
			} NAMES[] = {
				{"year", std::nullopt},
				{"month", std::nullopt},
				{"day", std::nullopt},
				{"hour", 12},
				{"min", 0},
				{"sec", 0}
			};
			for (size_t index = 0; index < 6; index++) {
				JSValue value = JS_GetPropertyStr(context, argv[0], NAMES[index].Name);
				double number = 0.0;
				if (JS_IsNumber(value) && JS_ToFloat64(context, &number, value) == 0) {
					fields[index] = static_cast<int64_t>(number);
				} else if (NAMES[index].Fallback) {
					fields[index] = *NAMES[index].Fallback;
				} else {
					JS_FreeValue(context, value);
					return JS_ThrowTypeError(context, "field '%s' missing in date table", NAMES[index].Name);
				}
				JS_FreeValue(context, value);
			}
			const int64_t millis =
				datetime::FromCivil(fields[0], fields[1], fields[2], fields[3], fields[4], fields[5], 0);
			if (!datetime::InRange(millis)) return JS_UNDEFINED;
			return JS_NewFloat64(context, static_cast<double>(datetime::FloorSeconds(millis)));
		}

		JSValue OsDate(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			std::string format = StringArgument(context, argc, argv, 0, "%c");
			const int64_t millis = argc < 2 || JS_IsUndefined(argv[1])
									   ? NowMillis(context)
									   : static_cast<int64_t>(Number(context, argc, argv, 1, 0.0)) * 1000;
			int32_t offset = static_cast<int32_t>(LocalOffsetMillis(context) / 1000);
			if (!format.empty() && format.front() == '!') {
				format.erase(0, 1);
				offset = 0;
			}
			const int64_t shifted = millis + static_cast<int64_t>(offset) * 1000;
			if (format.starts_with("*t")) {
				const datetime::Civil civil = datetime::ToCivil(shifted);
				JSValue object = JS_NewObject(context);
				JS_SetPropertyStr(
					context, object, "year", JS_NewFloat64(context, static_cast<double>(civil.Year))
				);
				JS_SetPropertyStr(context, object, "month", JS_NewInt32(context, civil.Month));
				JS_SetPropertyStr(context, object, "day", JS_NewInt32(context, civil.Day));
				JS_SetPropertyStr(context, object, "hour", JS_NewInt32(context, civil.Hour));
				JS_SetPropertyStr(context, object, "min", JS_NewInt32(context, civil.Minute));
				JS_SetPropertyStr(context, object, "sec", JS_NewInt32(context, civil.Second));
				JS_SetPropertyStr(context, object, "wday", JS_NewInt32(context, civil.Weekday + 1));
				JS_SetPropertyStr(context, object, "yday", JS_NewInt32(context, civil.YearDay));
				JS_SetPropertyStr(context, object, "isdst", JS_FALSE);
				return object;
			}
			std::string error;
			const std::string text = datetime::StrFTime(shifted, format, offset, error);
			if (!error.empty()) return JS_ThrowTypeError(context, "os.date: %s", error.c_str());
			return JS_NewStringLen(context, text.data(), text.size());
		}

		JSValue OsDifftime(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return JS_NewFloat64(
				context, Number(context, argc, argv, 0, 0.0) - Number(context, argc, argv, 1, 0.0)
			);
		}

		void InstallDateTime(JSContext *context, JSValueConst global) {
			JsContext &bound = JsOf(context);
			JSRuntime *runtime = JS_GetRuntime(context);
			JSClassDef definition{};
			definition.class_name = "DateTime";
			definition.finalizer = FreeDateTime;
			JS_NewClassID(runtime, &bound.DateTimeClass);
			JS_NewClass(runtime, bound.DateTimeClass, &definition);

			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF(
					"UnixTimestamp", DateTimeGet, nullptr, static_cast<int>(DateTimeField::UnixSeconds)
				),
				JS_CGETSET_MAGIC_DEF(
					"UnixTimestampMillis", DateTimeGet, nullptr, static_cast<int>(DateTimeField::UnixMillis)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToUniversalTime", 0, DateTimeMember, static_cast<int>(DateTimeMethod::ToUniversal)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToLocalTime", 0, DateTimeMember, static_cast<int>(DateTimeMethod::ToLocal)
				),
				JS_CFUNC_MAGIC_DEF("ToIsoDate", 0, DateTimeMember, static_cast<int>(DateTimeMethod::ToIso)),
				JS_CFUNC_MAGIC_DEF("toString", 0, DateTimeMember, static_cast<int>(DateTimeMethod::ToIso)),
				JS_CFUNC_MAGIC_DEF(
					"FormatUniversalTime",
					2,
					DateTimeMember,
					static_cast<int>(DateTimeMethod::FormatUniversal)
				),
				JS_CFUNC_MAGIC_DEF(
					"FormatLocalTime", 2, DateTimeMember, static_cast<int>(DateTimeMethod::FormatLocal)
				),
				JS_CFUNC_MAGIC_DEF("Equals", 1, DateTimeMember, static_cast<int>(DateTimeMethod::Equals)),
				JS_CFUNC_MAGIC_DEF("valueOf", 0, DateTimeMember, static_cast<int>(DateTimeMethod::ValueOf)),
			};
			JSValue proto = JS_NewObject(context);
			JS_SetPropertyFunctionList(context, proto, members, static_cast<int>(std::size(members)));
			JS_SetClassProto(context, bound.DateTimeClass, proto);

			// `GetUTCNow` is this engine's sugar for `now`.
			static const JSCFunctionListEntry constructors[] = {
				JS_CFUNC_DEF("now", 0, DateTimeNow),
				JS_CFUNC_DEF("GetUTCNow", 0, DateTimeNow),
				JS_CFUNC_DEF("fromSimulated", 0, DateTimeFromSimulated),
				JS_CFUNC_DEF("fromUnixTimestamp", 1, DateTimeFromUnix),
				JS_CFUNC_DEF("fromUnixTimestampMillis", 1, DateTimeFromUnixMillis),
				JS_CFUNC_DEF("fromUniversalTime", 7, DateTimeFromUniversal),
				JS_CFUNC_DEF("fromLocalTime", 7, DateTimeFromLocal),
				JS_CFUNC_DEF("fromIsoDate", 1, DateTimeFromIso),
			};
			JSValue table = JS_NewObject(context);
			JS_SetPropertyFunctionList(
				context, table, constructors, static_cast<int>(std::size(constructors))
			);
			JS_PreventExtensions(context, table);
			JS_SetPropertyStr(context, global, "DateTime", table);

			static const JSCFunctionListEntry os[] = {
				JS_CFUNC_DEF("clock", 0, OsClock),
				JS_CFUNC_DEF("time", 1, OsTime),
				JS_CFUNC_DEF("date", 2, OsDate),
				JS_CFUNC_DEF("difftime", 2, OsDifftime),
			};
			JSValue library = JS_NewObject(context);
			JS_SetPropertyFunctionList(context, library, os, static_cast<int>(std::size(os)));
			JS_PreventExtensions(context, library);
			JS_SetPropertyStr(context, global, "os", library);

			// The built-in draws from the machine's clock, so it does not replay.
			JSValue math = JS_GetPropertyStr(context, global, "Math");
			JS_SetPropertyStr(context, math, "random", JS_NewCFunction(context, MathRandom, "random", 0));
			JS_FreeValue(context, math);
		}

		// --- debug and Error.stack -------------------------------------------

		// `debug.profilebegin(label)`, the Luau one's twin. Every callback shares
		// one JavaScript stack, so the host entry alone says whose span it is.
		JSValue DebugProfileBegin(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			size_t length = 0;
			const char *label = argc > 0 ? JS_ToCStringLen(context, &length, argv[0]) : nullptr;
			if (label == nullptr)
				return argc > 0 ? JS_EXCEPTION : JS_ThrowTypeError(context, "needs a label");
			JsContext &bound = JsOf(context);
			const bool opened = bound.Spans.Begin({label, length}, nullptr, bound.CallDepth);
			JS_FreeCString(context, label);
			return opened ? JS_UNDEFINED
						  : JS_ThrowRangeError(
								context, "debug.profilebegin: too many labels are open; call debug.profileend"
							);
		}

		JSValue DebugProfileEnd(JSContext *context, JSValueConst, int, JSValueConst *) {
			JsContext &bound = JsOf(context);
			bound.Spans.End(nullptr, bound.CallDepth);
			return JS_UNDEFINED;
		}

		// `error.stack`, with script paths where QuickJS has the compiled name.
		// `data[0]` is the built-in getter.
		JSValue
		ErrorStack(JSContext *context, JSValueConst self, int, JSValueConst *, int, JSValueConst *data) {
			JSValue stack = JS_Call(context, data[0], self, 0, nullptr);
			if (!JS_IsString(stack)) return stack;
			const char *text = JS_ToCString(context, stack);
			JS_FreeValue(context, stack);
			if (text == nullptr) return JS_EXCEPTION;
			const std::string named = NameJsSources(context, text);
			JS_FreeCString(context, text);
			return JS_NewStringLen(context, named.data(), named.size());
		}

		void InstallDebug(JSContext *context, JSValueConst global) {
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("profilebegin", 1, DebugProfileBegin),
				JS_CFUNC_DEF("profileend", 0, DebugProfileEnd),
			};
			JSValue table = JS_NewObject(context);
			JS_SetPropertyFunctionList(context, table, members, static_cast<int>(std::size(members)));
			InstallJsTraceback(context, global, table);
			JS_PreventExtensions(context, table);
			JS_SetPropertyStr(context, global, "debug", table);

			JSValue constructor = JS_GetPropertyStr(context, global, "Error");
			JSValue prototype = JS_GetPropertyStr(context, constructor, "prototype");
			const JSAtom name = JS_NewAtom(context, "stack");
			JSPropertyDescriptor builtin{};
			if (JS_GetOwnProperty(context, &builtin, prototype, name) == 1) {
				JSValueConst data[] = {builtin.getter};
				JS_DefinePropertyGetSet(
					context,
					prototype,
					name,
					JS_NewCFunctionData(context, ErrorStack, 0, 0, 1, data),
					builtin.setter,
					JS_PROP_CONFIGURABLE
				);
				JS_FreeValue(context, builtin.getter);
				JS_FreeValue(context, builtin.value);
			}
			JS_FreeAtom(context, name);
			JS_FreeValue(context, prototype);
			JS_FreeValue(context, constructor);
		}

		// --- typeOf and warn -------------------------------------------------

		// A value's type as `typeOf` spells it, or "table" for any other object.
		const char *TypeNameOf(JSContext *context, JSValueConst value) {
			JsContext &bound = JsOf(context);
			const struct {
				JSClassID Class;
				const char *Name;
			} CLASSES[] = {
				{bound.InstanceClass, "Instance"},
				{bound.Vector3Class, "Vector3"},
				{bound.Color3Class, "Color3"},
				{bound.CFrameClass, "CFrame"},
				{bound.Vector2Class, "Vector2"},
				{bound.UDimClass, "UDim"},
				{bound.UDim2Class, "UDim2"},
				{bound.RectClass, "Rect"},
				{bound.Region3Class, "Region3"},
				{bound.NumberRangeClass, "NumberRange"},
				{bound.NumberSequenceClass, "NumberSequence"},
				{bound.ColorSequenceClass, "ColorSequence"},
				{bound.NumberKeypointClass, "NumberSequenceKeypoint"},
				{bound.ColorKeypointClass, "ColorSequenceKeypoint"},
				{bound.TweenInfoClass, "TweenInfo"},
				{bound.RayClass, "Ray"},
				{bound.RandomClass, "Random"},
				{bound.SplineClass, "Spline"},
				{bound.SignalClass, "RBXScriptSignal"},
				{bound.ConnectionClass, "RBXScriptConnection"},
				{bound.EnumItemClass, "EnumItem"},
				{bound.RaycastParamsClass, "RaycastParams"},
				{bound.DateTimeClass, "DateTime"},
				{bound.TracebackClass, "Traceback"},
			};

			for (const auto &entry : CLASSES) {
				if (JS_GetOpaque(value, entry.Class) != nullptr) {
					return entry.Name;
				}
			}

			if (JS_IsNull(value) || JS_IsUndefined(value)) {
				return "nil";
			}
			if (JS_IsBool(value)) {
				return "boolean";
			}
			if (JS_IsNumber(value)) {
				return "number";
			}
			if (JS_IsString(value)) {
				return "string";
			}
			if (JS_IsFunction(context, value)) {
				return "function";
			}
			if (JS_IsSymbol(value)) return "symbol";
			if (JS_IsBigInt(value)) return "bigint";
			if (JS_IsArrayBuffer(value) || JS_GetTypedArrayType(value) >= 0) return "buffer";
			return "table";
		}

		// `typeOf(value)` - **not `typeof`**, which is a JavaScript keyword and
		// cannot be rebound. Luau's is an ordinary global reading a `__type`
		// metafield; this is a function, and the difference is the language's.
		JSValue TypeOf(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return JS_NewString(context, argc < 1 ? "nil" : TypeNameOf(context, argv[0]));
		}

		JSValue Warn(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			std::string line;
			for (int index = 0; index < argc; index++) {
				if (index > 0) {
					line += ' ';
				}
				if (const char *text = JS_ToCString(context, argv[index]); text != nullptr) {
					line += text;
					JS_FreeCString(context, text);
				}
			}

			ENGINE_WARN("[script] {}", line);
			return JS_UNDEFINED;
		}

	}

	// --- the codec bridge, in full -------------------------------------------

	namespace {
		bool CodecReadStringFits(JSContext *context, JSValueConst value, const ValueReadBudget *budget) {
			if (!budget) return true;
			const auto size = JS_GetPropertyStr(context, value, "length");
			int64_t characters = 0;
			const auto status = JS_ToInt64(context, &characters, size);
			JS_FreeValue(context, size);
			return status >= 0 && characters >= 0 &&
				   static_cast<uint64_t>(characters) <= budget->LongestString &&
				   static_cast<uint64_t>(characters) < budget->Remaining / 2;
		}
		// An `ArrayBuffer`, or the bytes a typed array covers.
		bool BytesToScriptValue(
			JSContext *context,
			JSValueConst value,
			ScriptValue &out,
			ValueRefusal &why,
			ValueReadBudget *budget
		) {
			size_t offset = 0;
			size_t size = 0;
			size_t whole = 0;
			const uint8_t *bytes = nullptr;
			if (JS_IsArrayBuffer(value)) {
				bytes = JS_GetArrayBuffer(context, &whole, value);
				size = whole;
			} else {
				size_t element = 0;
				const JSValue backing = JS_GetTypedArrayBuffer(context, value, &offset, &size, &element);
				if (!JS_IsException(backing)) bytes = JS_GetArrayBuffer(context, &whole, backing);
				JS_FreeValue(context, backing);
			}
			if (bytes == nullptr) JS_FreeValue(context, JS_GetException(context));
			if (offset + size > whole) return why.Unsupported("detached buffer");
			if (size > CODEC_MAX_BYTES || (budget && !budget->Charge(size + 1)))
				return why.Because(CodecStatus::TooLarge);
			out = ScriptValue{ValueTag::Buffer};
			if (size > 0) out.Text.assign(reinterpret_cast<const char *>(bytes + offset), size);
			return true;
		}
		bool ArrayToScriptValue(
			JSContext *context,
			JSValueConst value,
			ScriptValue &out,
			uint32_t depth,
			ValueRefusal &why,
			ValueReadBudget *budget
		) {
			out = ScriptValue{ValueTag::Array};

			JSValue lengthValue = JS_GetPropertyStr(context, value, "length");
			uint32_t length = 0;
			JS_ToUint32(context, &length, lengthValue);
			JS_FreeValue(context, lengthValue);

			if (budget && !budget->Charge(length, sizeof(ScriptValue))) {
				return why.Because(CodecStatus::TooLarge);
			}
			out.Items.resize(length);
			for (uint32_t index = 0; index < length; index++) {
				JSValue item = JS_GetPropertyUint32(context, value, index);
				const bool ok = ToScriptValue(context, item, out.Items[index], depth + 1, why, budget);
				JS_FreeValue(context, item);
				if (!ok) {
					why.Under(static_cast<size_t>(index));
					return false;
				}
			}
			return true;
		}

		bool ObjectToScriptValue(
			JSContext *context,
			JSValueConst value,
			ScriptValue &out,
			uint32_t depth,
			ValueRefusal &why,
			ValueReadBudget *budget
		) {
			out = ScriptValue{ValueTag::Map};

			JSPropertyEnum *properties = nullptr;
			uint32_t count = 0;
			if (JS_GetOwnPropertyNames(
					context, &properties, &count, value, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY
				) != 0) {
				return why.Because(CodecStatus::Unsupported);
			}

			bool ok = !budget || budget->Charge(count, sizeof(std::pair<std::string, ScriptValue>));
			if (!ok) why.Because(CodecStatus::TooLarge);
			if (budget && ok) out.Entries.reserve(count);
			for (uint32_t index = 0; index < count && ok; index++) {
				JSValue key = JS_AtomToString(context, properties[index].atom);
				size_t length = 0;
				const bool fits = CodecReadStringFits(context, key, budget);
				const char *text = fits ? JS_ToCStringLen(context, &length, key) : nullptr;
				if (!fits || (budget && (length > budget->LongestString || !budget->Charge(length + 1, 2)))) {
					ok = why.Because(CodecStatus::TooLarge);
				}

				if (!ok || text == nullptr) {
					if (ok) ok = why.Because(CodecStatus::Unsupported);
					JS_FreeCString(context, text);
					JS_FreeValue(context, key);
					break;
				}
				JSValue held = JS_GetProperty(context, value, properties[index].atom);

				ScriptValue child;
				ok = ToScriptValue(context, held, child, depth + 1, why, budget);
				if (!ok) {
					why.Under(std::string_view(text, length));
				} else {
					out.Entries.emplace_back(std::string(text, length), std::move(child));
				}

				JS_FreeCString(context, text);
				JS_FreeValue(context, held);
				JS_FreeValue(context, key);
			}

			for (uint32_t index = 0; index < count; index++) {
				JS_FreeAtom(context, properties[index].atom);
			}
			js_free(context, properties);
			return ok;
		}
	}

	bool ToScriptValue(
		JSContext *context,
		JSValueConst value,
		ScriptValue &out,
		uint32_t depth,
		ValueRefusal &why,
		ValueReadBudget *budget
	) {
		if (depth > CODEC_MAX_DEPTH) {
			// **Depth is how a cycle is caught here**, rather than a visited
			// set as on the Luau side. QuickJS has no cheap identity map for
			// objects reachable from C, and a cyclic object cannot nest past the
			// limit without hitting it first - so the refusal arrives, with a
			// less specific name than `Cyclic`. Stated rather than hidden: the
			// status a script sees for a self-referencing object is `TooDeep`.
			return why.Because(CodecStatus::TooDeep);
		}
		if (budget == nullptr) {
			ValueReadBudget local{LOCAL_VALUE_READ_BYTES, false, LOCAL_VALUE_READ_BYTES};
			return ToScriptValue(context, value, out, depth, why, &local);
		}

		if (JS_IsNull(value) || JS_IsUndefined(value)) {
			out = ScriptValue{ValueTag::Nil};
			return true;
		}
		// A Traceback crosses as its text.
		if (IsJsTraceback(context, value)) {
			const JSValue text = JS_ToString(context, value);
			const bool read = ToScriptValue(context, text, out, depth, why, budget);
			JS_FreeValue(context, text);
			return read;
		}
		if (JS_IsBool(value)) {
			out = ScriptValue{JS_ToBool(context, value) == 1 ? ValueTag::True : ValueTag::False};
			out.Boolean = JS_ToBool(context, value) == 1;
			return true;
		}
		if (JS_IsNumber(value)) {
			out = ScriptValue{ValueTag::Number};
			JS_ToFloat64(context, &out.Number, value);
			return true;
		}
		if (JS_IsString(value)) {
			if (!CodecReadStringFits(context, value, budget)) {
				return why.Because(CodecStatus::TooLarge);
			}
			size_t length = 0;
			const char *text = JS_ToCStringLen(context, &length, value);
			if (text == nullptr) {
				return why.Because(CodecStatus::Unsupported);
			}

			if (budget && (length > budget->LongestString || !budget->Charge(length + 1, 2))) {
				JS_FreeCString(context, text);
				return why.Because(CodecStatus::TooLarge);
			}
			out = ScriptValue{ValueTag::String};
			out.Text.assign(text, length);
			JS_FreeCString(context, text);
			return true;
		}

		if (const core::Vector3 *vector = AsVector3(context, value); vector != nullptr) {
			out = ScriptValue{ValueTag::Vector3};
			out.Vector = *vector;
			return true;
		}
		if (const core::Color3 *colour = AsColor3(context, value); colour != nullptr) {
			out = ScriptValue{ValueTag::Color3};
			out.Colour = *colour;
			return true;
		}
		if (const core::CFrame *frame = AsCFrame(context, value); frame != nullptr) {
			out = ScriptValue{ValueTag::CFrame};
			out.Frame = *frame;
			return true;
		}

		if (const int64_t *millis = DateTimeOf(context, value)) {
			out = ScriptValue{ValueTag::DateTime};
			out.Number = static_cast<double>(*millis);
			return true;
		}
		if (budget && JS_IsObject(value) && budget->Remaining < sizeof(DataValue))
			return why.Because(CodecStatus::TooLarge);
		if (ReadDataValue(context, value, out)) {
			// Each datatype costs its own allocation beside its node.
			if (budget) budget->Charge(sizeof(DataValue));
			return true;
		}

		if (JS_IsArray(value) != 0) {
			return ArrayToScriptValue(context, value, out, depth, why, budget);
		}
		if (JS_IsException(value)) {
			// A getter that threw while the object was read.
			JS_FreeValue(context, JS_GetException(context));
			return why.Unsupported("exception");
		}
		const char *type = TypeNameOf(context, value);
		if (std::string_view(type) == "buffer") return BytesToScriptValue(context, value, out, why, budget);
		if (const Entity held = JsEntityOf(context, value);
			held != ecs::NULL_ENTITY && budget && budget->Instances) {
			out = ScriptValue{ValueTag::Instance};
			out.Instance = held;
			return true;
		}
		if (std::string_view(type) != "table") return why.Unsupported(type);

		// Only an object written as one is a record. A `Map`, a `Date` or one of
		// the engine's own handles has no keys to read, so it would arrive empty.
		const JSValue plain = JS_NewObject(context);
		const bool record = JS_GetClassID(value) == JS_GetClassID(plain);
		JS_FreeValue(context, plain);
		return record ? ObjectToScriptValue(context, value, out, depth, why, budget)
					  : why.Unsupported("object");
	}

	JSValue FromScriptValue(JSContext *context, const ScriptValue &value) {
		switch (value.Tag) {
		case ValueTag::Nil:
			return JS_NULL;
		case ValueTag::False:
		case ValueTag::True:
			return JS_NewBool(context, value.Boolean);
		case ValueTag::Number:
			return JS_NewFloat64(context, value.Number);
		case ValueTag::String:
			return JS_NewStringLen(context, value.Text.data(), value.Text.size());
		case ValueTag::Array: {
			JSValue array = JS_NewArray(context);
			for (size_t index = 0; index < value.Items.size(); index++) {
				DefineJsItem(
					context, array, static_cast<uint32_t>(index), FromScriptValue(context, value.Items[index])
				);
			}
			return array;
		}
		case ValueTag::Map: {
			JSValue object = JS_NewObject(context);
			for (const auto &entry : value.Entries) {
				// Defined rather than set, so a sender's `__proto__` is a field and
				// not the object's prototype.
				const JSAtom key = JS_NewAtomLen(context, entry.first.data(), entry.first.size());
				JS_DefinePropertyValue(
					context, object, key, FromScriptValue(context, entry.second), JS_PROP_C_W_E
				);
				JS_FreeAtom(context, key);
			}
			return object;
		}
		case ValueTag::Vector3:
			return MakeVector3(context, value.Vector);
		case ValueTag::Color3:
			return MakeColor3(context, value.Colour);
		case ValueTag::CFrame:
			return MakeCFrame(context, value.Frame);
		case ValueTag::Instance:
			return MakeJsInstance(context, value.Instance);
		case ValueTag::DateTime:
			return MakeDateTime(context, static_cast<int64_t>(value.Number));
		case ValueTag::Buffer:
			return JS_NewArrayBufferCopy(
				context, reinterpret_cast<const uint8_t *>(value.Text.data()), value.Text.size()
			);
		default:
			return value.Data != nullptr ? MakeDataValue(context, *value.Data) : JS_NULL;
		}
	}

	// --- the pumps ------------------------------------------------------------

	std::string FireJsSignal(
		JSContext *context,
		SignalKind kind,
		Entity subject,
		int count,
		JSValueConst *arguments,
		Name property,
		Entity arriving
	) {
		JsContext &bound = JsOf(context);

		std::string firstError;
		std::vector<ConnectionId> spent;

		bound.Signals.Fire(kind, subject, [&](const Connection &connection) {
			// An invalid filter fires everything, which is what a kind with one
			// meaning wants; a valid one is a channel or a property name.
			if (property.IsValid() && connection.Property != property) {
				return;
			}
			if (arriving != ecs::NULL_ENTITY && !bound.World->Alive(arriving)) return;
			// A script in a cell that rests hears nothing until it runs again,
			// but for a move of the origin, which what it keeps has to follow.
			if (const auto slot = static_cast<size_t>(connection.Callback);
				kind != SignalKind::OriginMoved && slot < bound.Callables.size() &&
				bound.World->Has<scene::Suspended>(bound.Callables[slot].Source))
				return;

			JSValue result = InvokeJsCallback(context, connection.Callback, count, arguments);

			// **Every connection runs even when one throws**, and the first
			// error is what the host hears about. A handler that threw once
			// would otherwise silently stop everything registered after it, and
			// the symptom - half a scene animating - points nowhere near the
			// cause.
			if (JS_IsException(result)) {
				JSValue thrown = JS_GetException(context);
				std::string message = ReportJsFailure(context, thrown);
				JS_FreeValue(context, thrown);
				if (firstError.empty()) {
					firstError = std::move(message);
				}
			}
			JS_FreeValue(context, result);

			if (connection.Once) {
				spent.push_back(connection.Id);
			}
		});

		// Retired after the fire rather than inside it, so a `Once` handler that
		// connected another one does not have its list compacted under the walk.
		for (const ConnectionId id : spent) {
			CallbackRef released = 0;
			if (bound.Signals.Disconnect(id, released)) {
				Release(context, released);
			}
		}
		return firstError;
	}

	std::string PumpJsChanges(JSContext *context) {
		JsContext &bound = JsOf(context);
		if (bound.World != nullptr) bound.Changes.Poll(*bound.World);
		if (bound.Changes.Empty()) {
			return {};
		}

		std::string firstError;
		bound.Changes.Drain([&](Entity instance, Name property) {
			// A signal with no connection is skipped before its argument is built:
			// most queued changes have no listener of either kind.
			if (bound.Signals.Connected(SignalKind::Changed, instance)) {
				JSValue name = JS_NewString(context, property.Text().data());
				const std::string changed = FireJsSignal(context, SignalKind::Changed, instance, 1, &name);
				if (firstError.empty()) {
					firstError = changed;
				}
				JS_FreeValue(context, name);
			}
			if (!bound.Signals.Connected(SignalKind::PropertyChanged, instance)) return;

			// `GetPropertyChangedSignal` takes no argument and fires only for
			// its own name, which is Roblox's split and the reason it exists -
			// a handler that cares about one property should not be called for
			// every other one and made to filter.
			bound.Signals.Fire(SignalKind::PropertyChanged, instance, [&](const Connection &connection) {
				if (connection.Property != property) {
					return;
				}

				JSValue result = InvokeJsCallback(context, connection.Callback, 0, nullptr);
				if (JS_IsException(result)) {
					const std::string message = ExceptionOf(context, "a property listener failed");
					if (firstError.empty()) {
						firstError = message;
					}
				}
				JS_FreeValue(context, result);
			});
		});
		return firstError;
	}

	std::string PumpJsTree(JSContext *context) {
		JsContext &bound = JsOf(context);
		if (!bound.World->TreeObserved()) {
			return {};
		}

		// **Taken, not read.** A handler may reparent something, and a swap
		// leaves the store's list empty before the first one runs - so the move
		// it makes belongs to the next delivery instead of being appended to
		// the list being walked.
		std::vector<ecs::TreeChange> changes;
		bound.World->TakeTreeChanges(changes, &bound);

		// The names recorded so far stay readable until this delivery ends.
		bound.Departed.Begin();
		struct FinishDeparted {
			DepartedInstances &Departed;
			~FinishDeparted() {
				Departed.Finish();
			}
		} finish{bound.Departed};

		if (changes.empty()) {
			return {};
		}

		std::string firstError;
		const auto note = [&](std::string message) {
			if (firstError.empty() && !message.empty()) {
				firstError = std::move(message);
			}
		};

		// One argument for three of the four signals, freed once per use rather
		// than once per fire - `MakeJsInstance` mints an object per call, and
		// leaking one per reparent is a leak per reparent.
		const auto fire = [&](SignalKind kind, Entity subject, Entity argument) {
			JSValue value = MakeJsInstance(context, argument);
			const Entity arriving = kind == SignalKind::ChildRemoved ? ecs::NULL_ENTITY : argument;
			note(FireJsSignal(context, kind, subject, 1, &value, {}, arriving));
			JS_FreeValue(context, value);
		};

		for (const ecs::TreeChange &change : changes) {
			if (change.From != ecs::NULL_ENTITY) {
				fire(SignalKind::ChildRemoved, change.From, change.Instance);
			}

			if (change.To != ecs::NULL_ENTITY && ArrivalReachesScripts(*bound.World, change.Instance)) {
				fire(SignalKind::ChildAdded, change.To, change.Instance);

				// The Luau pump's reason, unchanged: a player joining *is* a
				// reparent, so this is that arrival filtered rather than a
				// second recording of the same fact.
				if (HasPlayerJoined(*bound.World, change.To, change.Instance)) {
					fire(SignalKind::PlayerAdded, change.To, change.Instance);
				}

				// `DescendantAdded` is every ancestor's, not just the new
				// parent's - that is the whole difference between it and
				// `ChildAdded`. It stops at the first ancestor the old parent
				// shares, which already had it.
				for (Entity above = change.To; above != ecs::NULL_ENTITY;
					 above = InstanceParentOf(*bound.World, above)) {
					if (change.From != ecs::NULL_ENTITY && bound.World->IsDescendantOf(change.From, above)) {
						break;
					}
					fire(SignalKind::DescendantAdded, above, change.Instance);
				}

				// `game` is above every root, and hears what enters the tree.
				if (bound.Signals.Count(SignalKind::DescendantAdded, DATA_MODEL) != 0 &&
					!UnderDataModel(*bound.World, change.From) &&
					UnderDataModel(*bound.World, change.Instance)) {
					fire(SignalKind::DescendantAdded, DATA_MODEL, change.Instance);
				}
			}

			// **The instance and everything under it**, because an ancestry
			// change is inherited: moving a model changes the ancestry of every
			// part in it, and a script watching a part has no way to know its
			// model moved otherwise.
			const auto ancestry = [&](Entity subject) {
				JSValue arguments[2] = {
					MakeJsInstance(context, subject),
					MakeJsInstance(context, InstanceParentOf(*bound.World, subject)),
				};
				note(FireJsSignal(context, SignalKind::AncestryChanged, subject, 2, arguments));
				JS_FreeValue(context, arguments[0]);
				JS_FreeValue(context, arguments[1]);
			};

			ancestry(change.Instance);
			EachDescendant(*bound.World, change.Instance, ancestry);
		}

		return firstError;
	}

	std::string PumpJsChildWaiters(JSContext *context) {
		JsContext &bound = JsOf(context);
		if (bound.Waiters.Empty()) {
			return {};
		}

		std::vector<ChildWaiters::Resumption> ready;
		bound.Waiters.Advance(*bound.World, bound.Clock.Now(*bound.World), ready);

		std::string firstError;
		for (const ChildWaiters::Resumption &resumption : ready) {
			const auto waiting = bound.AwaitedChildren.find(resumption.Waiter);
			if (waiting == bound.AwaitedChildren.end()) {
				continue;
			}

			const CallbackRef resolver = waiting->second;
			bound.AwaitedChildren.erase(waiting);

			// **`null` and not `undefined` for a wait that ran out**, which is
			// what every other lookup on this surface answers with - see
			// `ReturnInstance`. A promise resolving to `undefined` would read as
			// one nobody gave a value to.
			JSValue child = resumption.Met ? JS_NewBool(context, *resumption.Met)
							: resumption.Child == ecs::NULL_ENTITY
								? JS_NULL
								: MakeJsInstance(context, resumption.Child);

			// **Taken off the context whether or not it is reported**, which is
			// what `ExceptionOf` does: a pending exception left there would
			// surface in whatever this VM did next, a long way from the resume
			// that threw.
			JSValue result = InvokeJsCallback(context, resolver, 1, &child);
			if (JS_IsException(result)) {
				const std::string message = ExceptionOf(context, "a resumed WaitForChild failed");
				if (firstError.empty()) {
					firstError = message;
				}
			}

			JS_FreeValue(context, result);
			JS_FreeValue(context, child);
			Release(context, resolver);
		}

		return firstError;
	}

	std::string PumpJsCharacters(JSContext *context, uint64_t &cursor) {
		JsContext &bound = JsOf(context);

		std::vector<scene::CharacterChange> changes;
		scene::TakeCharacterChanges(*bound.World, cursor, changes);
		if (changes.empty()) {
			return {};
		}

		std::string firstError;
		for (const scene::CharacterChange &change : changes) {
			// **A model that has gone is not reported here**, which is the Luau
			// pump's rule and the reason the two halves are disjoint: a
			// destroyed body already fired `CharacterRemoving` synchronously
			// with the instance still readable. A roster change carries no model
			// to its handler and fires either way.
			if (change.Kind == scene::CharacterChangeKind::Roster) {
				const std::string failed =
					FireJsSignal(context, SignalKind::CharacterRosterChanged, change.Player, 0, nullptr);
				if (firstError.empty() && !failed.empty()) {
					firstError = failed;
				}
				continue;
			}
			if (!InstanceAlive(*bound.World, change.Character)) {
				continue;
			}

			// Freed per fire, for `PumpJsTree`'s reason: `MakeJsInstance` mints
			// an object per call, and leaking one per respawn is a leak per
			// respawn.
			JSValue value = MakeJsInstance(context, change.Character);
			const std::string failed = FireJsSignal(
				context,
				change.Kind == scene::CharacterChangeKind::Added ? SignalKind::CharacterAdded
																 : SignalKind::CharacterRemoving,
				change.Player,
				1,
				&value
			);
			JS_FreeValue(context, value);

			if (firstError.empty() && !failed.empty()) {
				firstError = failed;
			}
		}
		return firstError;
	}

	std::string PumpJsAnimationEvents(JSContext *context, uint64_t &cursor) {
		JsContext &bound = JsOf(context);
		const std::vector<scene::AnimationEvent> events = scene::TakeAnimationEvents(*bound.World, cursor);

		std::string firstError;
		for (const scene::AnimationEvent &event : events) {
			// The Luau pump's rule: a handler may have destroyed the track.
			if (!InstanceAlive(*bound.World, event.Track)) {
				continue;
			}
			std::string failed;
			switch (event.Kind) {
			case scene::AnimationEventKind::MarkerReached: {
				const std::string_view name = event.Marker.Text();
				JSValue argument = JS_NewStringLen(context, name.data(), name.size());
				failed = FireJsSignal(
					context, SignalKind::AnimationMarkerReached, event.Track, 1, &argument, event.Marker
				);
				JS_FreeValue(context, argument);
				break;
			}
			case scene::AnimationEventKind::DidLoop:
				failed = FireJsSignal(context, SignalKind::AnimationDidLoop, event.Track, 0, nullptr);
				break;
			case scene::AnimationEventKind::Stopped:
				failed = FireJsSignal(context, SignalKind::AnimationStopped, event.Track, 0, nullptr);
				break;
			}
			if (firstError.empty() && !failed.empty()) {
				firstError = std::move(failed);
			}
		}
		return firstError;
	}

	std::string PumpJsVideoEvents(JSContext *context, uint64_t &cursor) {
		JsContext &bound = JsOf(context);
		std::string firstError;
		for (const gui::VideoEvent &event : gui::TakeVideoEvents(*bound.World, cursor)) {
			// The Luau pump's rule: a handler may have destroyed the element.
			if (!InstanceAlive(*bound.World, event.Instance)) {
				continue;
			}
			const std::string_view video = event.Video.Text();
			JSValue argument = JS_NewStringLen(context, video.data(), video.size());
			std::string failed =
				FireJsSignal(context, VideoSignalOf(event.Kind), event.Instance, 1, &argument);
			JS_FreeValue(context, argument);
			if (firstError.empty() && !failed.empty()) {
				firstError = std::move(failed);
			}
		}
		return firstError;
	}

	std::string PumpJsSoundEvents(JSContext *context, uint64_t &cursor) {
		JsContext &bound = JsOf(context);
		std::string firstError;
		for (const scene::SoundEvent &event : scene::TakeSoundEvents(*bound.World, cursor)) {
			if (!InstanceAlive(*bound.World, event.Instance)) continue;
			const std::string_view clip =
				event.SoundId.IsValid() ? event.SoundId.Text() : std::string_view("");
			JSValue arguments[] = {
				JS_NewStringLen(context, clip.data(), clip.size()),
				JS_NewFloat64(context, static_cast<double>(event.Loops))
			};
			const int count = event.Kind == scene::SoundEventKind::DidLoop ? 2 : 1;
			std::string failed =
				FireJsSignal(context, SoundSignalOf(event.Kind), event.Instance, count, arguments);
			JS_FreeValue(context, arguments[0]);
			JS_FreeValue(context, arguments[1]);
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		}
		return firstError;
	}

	std::string PumpJsCharacterStates(JSContext *context, scene::CharacterStateCursor &cursor) {
		JsContext &bound = JsOf(context);
		const std::vector<scene::CharacterStateEvent> events =
			scene::TakeCharacterStateEvents(*bound.World, cursor);

		std::string firstError;
		const auto note = [&](std::string failed) {
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		};
		const auto fire = [&](SignalKind kind, ecs::Entity subject, JSValue argument) {
			note(FireJsSignal(context, kind, subject, 1, &argument));
			JS_FreeValue(context, argument);
		};
		for (const scene::CharacterStateEvent &event : events) {
			// The Luau pump's rule: a handler may have destroyed the humanoid.
			if (!InstanceAlive(*bound.World, event.Humanoid)) continue;
			const CharacterStateSignals signals = CharacterStateSignalsOf(event);
			const std::string_view from = event.From.IsValid() ? event.From.Text() : std::string_view("");
			const std::string_view to = event.To.Text();
			JSValue names[2] = {
				JS_NewStringLen(context, from.data(), from.size()),
				JS_NewStringLen(context, to.data(), to.size())
			};
			note(FireJsSignal(context, SignalKind::HumanoidStateChanged, event.Humanoid, 2, names));
			JS_FreeValue(context, names[0]);
			JS_FreeValue(context, names[1]);
			if (signals.LeftJumping) fire(SignalKind::HumanoidJumping, event.Humanoid, JS_FALSE);
			if (signals.LeftFreefall) fire(SignalKind::HumanoidFreeFalling, event.Humanoid, JS_FALSE);
			if (signals.LeftPlatformStand)
				fire(SignalKind::HumanoidPlatformStanding, event.Humanoid, JS_FALSE);
			if (signals.Died)
				note(FireJsSignal(context, SignalKind::HumanoidDied, event.Humanoid, 0, nullptr));
			if (signals.EnteredJumping) fire(SignalKind::HumanoidJumping, event.Humanoid, JS_TRUE);
			if (signals.EnteredFreefall) fire(SignalKind::HumanoidFreeFalling, event.Humanoid, JS_TRUE);
			if (signals.EnteredPlatformStand)
				fire(SignalKind::HumanoidPlatformStanding, event.Humanoid, JS_TRUE);
			if (signals.Running)
				fire(
					SignalKind::HumanoidRunning, event.Humanoid, JS_NewFloat64(context, signals.RunningSpeed)
				);
		}
		return firstError;
	}

	std::string PumpJsStreamingEvents(JSContext *context, scene::StreamingEventCursor &cursor) {
		JsContext &bound = JsOf(context);
		const scene::StreamingNews news = scene::TakeStreamingNews(*bound.World, cursor);
		const std::string place(scene::StreamedPlaceOf(*bound.World));
		std::string firstError;
		const auto fire = [&](SignalKind kind, int count, JSValue *arguments) {
			const ecs::Entity service = scene::WorldStreamingServiceOf(*bound.World);
			std::string failed = FireJsSignal(context, kind, service, count, arguments);
			for (int index = 0; index < count; index++)
				JS_FreeValue(context, arguments[index]);
			if (firstError.empty() && !failed.empty()) firstError = std::move(failed);
		};
		for (const scene::StreamingEvent &event : news.Events) {
			if (const auto kind = RegionSignalOf(event.Kind)) {
				const bool aboutPlayer = event.Player != ecs::NULL_ENTITY;
				const auto made = [&](ecs::Entity about) {
					return InstanceAlive(*bound.World, about) ? MakeJsInstance(context, about) : JS_NULL;
				};
				JSValue named[2] = {made(aboutPlayer ? event.Player : event.Region), JS_NULL};
				if (aboutPlayer) named[1] = made(event.Region);
				fire(*kind, aboutPlayer ? 2 : 1, named);
				continue;
			}
			const std::string cell = world::CellNameOf(place, event.Coordinate);
			if (event.Kind == scene::StreamingEventKind::Suspended ||
				event.Kind == scene::StreamingEventKind::Resumed) {
				const bool resumed = event.Kind == scene::StreamingEventKind::Resumed;
				JSValue about[2] = {
					JS_NewStringLen(context, cell.data(), cell.size()),
					JS_NewFloat64(context, scene::SecondsAway(*bound.World, event))
				};
				fire(resumed ? SignalKind::CellResumed : SignalKind::CellSuspended, resumed ? 2 : 1, about);
				continue;
			}
			const bool refused = event.Kind == scene::StreamingEventKind::Failed;
			JSValue arguments[2] = {
				JS_NewStringLen(context, cell.data(), cell.size()),
				refused ? JS_NewString(context, world::Describe(event.Failure))
						: JS_NewFloat64(context, static_cast<double>(event.Revision)),
			};
			fire(
				refused												 ? SignalKind::CellFailed
				: event.Kind == scene::StreamingEventKind::Activated ? SignalKind::CellActivated
																	 : SignalKind::CellDeactivated,
				2,
				arguments
			);
		}
		if (news.UnderPressure) {
			JSValue active = JS_NewBool(context, *news.UnderPressure);
			fire(SignalKind::BudgetPressureChanged, 1, &active);
		}
		return firstError;
	}

	std::string PumpJsTerrainRegions(JSContext *context, uint64_t &cursor) {
		const ecs::Store &store = *JsOf(context).World;
		std::string firstError;
		std::vector<scene::TerrainRegionKey> changed;
		scene::TakeTerrainRegionChanges(store, cursor, changed);
		const ecs::Entity terrain = scene::TerrainInstanceOf(store);
		if (!JsOf(context).Signals.Connected(SignalKind::TerrainRegionChanged, terrain)) return firstError;
		for (const scene::TerrainRegionKey &key : changed) {
			const std::string name = scene::TerrainRegionName(key);
			JSValue argument = JS_NewStringLen(context, name.data(), name.size());
			std::string failed =
				FireJsSignal(context, SignalKind::TerrainRegionChanged, terrain, 1, &argument);
			JS_FreeValue(context, argument);
			if (firstError.empty()) firstError = std::move(failed);
		}
		return firstError;
	}

	std::string PumpJsGuiEvents(JSContext *context, std::span<const gui::GuiEvent> events) {
		if (events.empty()) {
			return {};
		}

		JsContext &bound = JsOf(context);

		std::string firstError;
		const auto note = [&](std::string message) {
			if (firstError.empty()) {
				firstError = std::move(message);
			}
		};

		const auto fireInput = [&](SignalKind kind, const gui::GuiEvent &event) {
			JSValue argument =
				MakeJsInputObject(context, GuiReport(event, bound.World->Resource<scene::InputState>()));
			note(FireJsSignal(context, kind, event.Instance, 1, &argument));
			JS_FreeValue(context, argument);
		};

		for (const gui::GuiEvent &event : events) {
			// The Luau pump's reason, unchanged: a handler earlier in this loop
			// may have destroyed what a later one is about, and a close button
			// is the ordinary case rather than an edge one.
			if (!InstanceAlive(*bound.World, event.Instance)) {
				continue;
			}

			switch (event.Kind) {
			case gui::EventKind::MouseEnter:
			case gui::EventKind::MouseLeave:
			case gui::EventKind::MouseMoved: {
				const SignalKind kind = event.Kind == gui::EventKind::MouseEnter ? SignalKind::GuiMouseEnter
										: event.Kind == gui::EventKind::MouseLeave
											? SignalKind::GuiMouseLeave
											: SignalKind::GuiMouseMoved;

				JSValue arguments[2] = {
					JS_NewFloat64(context, static_cast<double>(event.Position.X)),
					JS_NewFloat64(context, static_cast<double>(event.Position.Y)),
				};
				note(FireJsSignal(context, kind, event.Instance, 2, arguments));
				JS_FreeValue(context, arguments[0]);
				JS_FreeValue(context, arguments[1]);
				if (event.Kind == gui::EventKind::MouseMoved) {
					fireInput(SignalKind::GuiInputChanged, event);
				}
				break;
			}

			case gui::EventKind::Scrolled:
				fireInput(SignalKind::GuiInputChanged, event);
				break;

			case gui::EventKind::InputBegan:
				fireInput(SignalKind::GuiInputBegan, event);
				note(FireJsSignal(context, SignalKind::GuiMouseButton1Down, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::InputEnded:
				fireInput(SignalKind::GuiInputEnded, event);
				note(FireJsSignal(context, SignalKind::GuiMouseButton1Up, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::MouseButton2Began:
				fireInput(SignalKind::GuiInputBegan, event);
				note(FireJsSignal(context, SignalKind::GuiMouseButton2Down, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::MouseButton2Ended:
				fireInput(SignalKind::GuiInputEnded, event);
				note(FireJsSignal(context, SignalKind::GuiMouseButton2Up, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::MouseButton2Activated:
				note(FireJsSignal(context, SignalKind::GuiMouseButton2Click, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::MouseButton1Changed:
			case gui::EventKind::MouseButton2Changed: {
				const SignalKind kind = event.Kind == gui::EventKind::MouseButton1Changed
											? SignalKind::GuiMouseButton1Changed
											: SignalKind::GuiMouseButton2Changed;
				JSValue arguments[2] = {
					JS_NewFloat64(context, static_cast<double>(event.Position.X)),
					JS_NewFloat64(context, static_cast<double>(event.Position.Y)),
				};
				note(FireJsSignal(context, kind, event.Instance, 2, arguments));
				JS_FreeValue(context, arguments[0]);
				JS_FreeValue(context, arguments[1]);
				break;
			}

			case gui::EventKind::Activated:
				note(FireJsSignal(context, SignalKind::GuiActivated, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::Focused:
				note(FireJsSignal(context, SignalKind::GuiFocused, event.Instance, 0, nullptr));
				break;

			case gui::EventKind::DragBegan:
			case gui::EventKind::DragContinue:
			case gui::EventKind::DragEnded: {
				const SignalKind kind = event.Kind == gui::EventKind::DragBegan ? SignalKind::GuiDragBegan
										: event.Kind == gui::EventKind::DragContinue
											? SignalKind::GuiDragContinue
											: SignalKind::GuiDragEnded;
				JSValue arguments[4]{
					JS_NewFloat64(context, event.Position.X),
					JS_NewFloat64(context, event.Position.Y),
					JS_NewFloat64(context, event.Local.X),
					JS_NewFloat64(context, event.Local.Y),
				};
				note(FireJsSignal(context, kind, event.Instance, 4, arguments));
				break;
			}

			case gui::EventKind::NodeInsertRequested: {
				// The Luau pump's six: node position, pointer, the port or null,
				// then the wire whose `+` was pressed or null.
				JSValue arguments[6]{
					JS_NewFloat64(context, event.Local.X),
					JS_NewFloat64(context, event.Local.Y),
					JS_NewFloat64(context, event.Position.X),
					JS_NewFloat64(context, event.Position.Y),
					event.Port != ecs::NULL_ENTITY && InstanceAlive(*bound.World, event.Port)
						? MakeJsInstance(context, event.Port)
						: JS_NULL,
					event.Link != ecs::NULL_ENTITY && InstanceAlive(*bound.World, event.Link)
						? MakeJsInstance(context, event.Link)
						: JS_NULL,
				};
				note(FireJsSignal(context, SignalKind::GuiNodeInsertRequested, event.Instance, 6, arguments));
				JS_FreeValue(context, arguments[4]);
				JS_FreeValue(context, arguments[5]);
				break;
			}

			case gui::EventKind::FocusReleased: {
				// The Luau pump's `enterPressed`, off the event for the reason
				// `SignalKind::GuiFocusLost` gives.
				JSValue entered = JS_NewBool(context, event.Entered ? 1 : 0);
				note(FireJsSignal(context, SignalKind::GuiFocusLost, event.Instance, 1, &entered));
				JS_FreeValue(context, entered);
				break;
			}
			}
		}

		return firstError;
	}

	std::string PumpJsTasks(JSContext *context) {
		JsContext &bound = JsOf(context);
		std::string firstError;

		const auto resume = [&](CallbackRef reference) {
			// A `task.wait` resolves its promise with how long it waited; a
			// `task.defer` or `task.delay` is a plain call.
			const auto waited = bound.WaitTicks.find(reference);
			const bool isWait = waited != bound.WaitTicks.end();

			JSValue argument = JS_UNDEFINED;
			if (isWait) {
				argument = JS_NewFloat64(context, bound.Clock.SecondsOf(*bound.World, waited->second));
				bound.WaitTicks.erase(waited);
			}

			JSValue result = InvokeJsCallback(context, reference, isWait ? 1 : 0, &argument);
			if (JS_IsException(result)) {
				const std::string message = ExceptionOf(context, "a resumed task failed");
				if (firstError.empty()) {
					firstError = message;
				}
			}

			JS_FreeValue(context, result);
			JS_FreeValue(context, argument);
			Release(context, reference);
		};

		// Delayed work first, then deferred - the same order the Luau side
		// uses, so a world scripted in either language sees one sequence.
		if (bound.Tasks.Holds() || scene::AnythingRests(*bound.World))
			bound.Tasks.Hold(bound.Clock.Now(*bound.World), [&](CallbackRef reference) {
				const auto slot = static_cast<size_t>(reference);
				return slot < bound.Callables.size() &&
					   bound.World->Has<scene::Suspended>(bound.Callables[slot].Source);
			});
		bound.Tasks.Advance(bound.Clock.Now(*bound.World), resume);
		bound.Tasks.DrainDeferred(resume);
		return firstError;
	}

	JSValue MakeJsSignal(JSContext *context, SignalKind kind, Entity subject, Name property) {
		return Make(context, JsOf(context).SignalClass, SignalPayload{kind, subject, property});
	}

	JSValue MakeJsConnection(JSContext *context, ConnectionId id) {
		return Make(context, JsOf(context).ConnectionClass, id);
	}

	// --- installation ---------------------------------------------------------

	namespace {
		// One class id, its finaliser and its prototype, in one line at the call
		// site. Eleven datatypes would otherwise be eleven copies of six lines.
		template <class T>
		void InstallClass(
			JSContext *context,
			JSClassID &id,
			const char *name,
			const JSCFunctionListEntry *members,
			int count
		) {
			// **Static per instantiation, and that is why `T` is the template
			// parameter rather than a runtime argument.** `JSClassDef` holds a
			// function pointer the runtime keeps, so it has to outlive this
			// call; a local would dangle and a shared one could only hold one
			// finaliser.
			static JSClassDef definition = {name, FreePayload<T>, nullptr, nullptr, nullptr};
			definition.class_name = name;

			JSRuntime *runtime = JS_GetRuntime(context);
			JS_NewClassID(runtime, &id);
			JS_NewClass(runtime, id, &definition);

			JSValue proto = JS_NewObject(context);
			if (members != nullptr && count > 0) {
				JS_SetPropertyFunctionList(context, proto, members, count);
			}
			JS_SetClassProto(context, id, proto);
		}
	}

	void InstallJsRemoteEventMembers(JSContext *context, JSValueConst prototype) {
		static const JSCFunctionListEntry entries[] = {
			JS_CGETSET_DEF("OnServerEvent", RemoteEventSignal<SignalKind::RemoteEvent>, nullptr),
			JS_CGETSET_DEF("OnClientEvent", RemoteEventSignal<SignalKind::RemoteClientEvent>, nullptr),
		};
		JS_SetPropertyFunctionList(context, prototype, entries, static_cast<int>(std::size(entries)));
	}

	void InstallJsSoundMembers(JSContext *context, JSValueConst prototype) {
		static const JSCFunctionListEntry MEMBERS[] = {
			JS_CGETSET_DEF("Loaded", InstanceTreeSignal<SignalKind::SoundLoaded>, nullptr),
			JS_CGETSET_DEF("Played", InstanceTreeSignal<SignalKind::SoundPlayed>, nullptr),
			JS_CGETSET_DEF("Paused", InstanceTreeSignal<SignalKind::SoundPaused>, nullptr),
			JS_CGETSET_DEF("Resumed", InstanceTreeSignal<SignalKind::SoundResumed>, nullptr),
			JS_CGETSET_DEF("Stopped", InstanceTreeSignal<SignalKind::SoundStopped>, nullptr),
			JS_CGETSET_DEF("DidLoop", InstanceTreeSignal<SignalKind::SoundDidLoop>, nullptr),
			JS_CGETSET_DEF("Ended", InstanceTreeSignal<SignalKind::SoundEnded>, nullptr),
		};
		JS_SetPropertyFunctionList(
			context, prototype, MEMBERS, static_cast<int>(sizeof(MEMBERS) / sizeof(MEMBERS[0]))
		);
	}

	void InstallJsWebSocketMembers(JSContext *context, JSValueConst prototype, ecs::Entity sample) {
		static const JSCFunctionListEntry SOCKET[] = {
			JS_CGETSET_DEF("Opened", InstanceTreeSignal<SignalKind::WebSocketOpened>, nullptr),
			JS_CGETSET_DEF(
				"MessageReceived", InstanceTreeSignal<SignalKind::WebSocketMessageReceived>, nullptr
			),
			JS_CGETSET_DEF("Closed", InstanceTreeSignal<SignalKind::WebSocketClosed>, nullptr),
			JS_CGETSET_DEF("Error", InstanceTreeSignal<SignalKind::WebSocketError>, nullptr),
		};
		static const JSCFunctionListEntry SERVER[] = {
			JS_CGETSET_DEF(
				"ClientConnected", InstanceTreeSignal<SignalKind::WebSocketClientConnected>, nullptr
			),
		};
		const ecs::Store &store = *JsOf(context).World;
		if (store.IsA(sample, ecs::Classes::Find(core::Name("WebSocket"))))
			JS_SetPropertyFunctionList(context, prototype, SOCKET, static_cast<int>(std::size(SOCKET)));
		if (store.IsA(sample, ecs::Classes::Find(core::Name("WebSocketServer"))))
			JS_SetPropertyFunctionList(context, prototype, SERVER, static_cast<int>(std::size(SERVER)));
	}

	void InstallJsVideoFrameMembers(JSContext *context, JSValueConst prototype) {
		static const JSCFunctionListEntry entries[] = {
			JS_CGETSET_DEF("Loaded", InstanceTreeSignal<SignalKind::VideoLoaded>, nullptr),
			JS_CGETSET_DEF("Played", InstanceTreeSignal<SignalKind::VideoPlayed>, nullptr),
			JS_CGETSET_DEF("Paused", InstanceTreeSignal<SignalKind::VideoPaused>, nullptr),
			JS_CGETSET_DEF("DidLoop", InstanceTreeSignal<SignalKind::VideoDidLoop>, nullptr),
			JS_CGETSET_DEF("Ended", InstanceTreeSignal<SignalKind::VideoEnded>, nullptr),
		};
		JS_SetPropertyFunctionList(context, prototype, entries, static_cast<int>(std::size(entries)));
	}

	void InstallJsInstanceMethods(JSContext *context) {
		JsContext &bound = JsOf(context);
		JSValue global = JS_GetGlobalObject(context);

		JSValue methods = JS_NewObject(context);
		static const JSCFunctionListEntry entries[] = {
			JS_CGETSET_DEF("Changed", InstanceChanged, nullptr),
			JS_CGETSET_DEF("ChildAdded", InstanceTreeSignal<SignalKind::ChildAdded>, nullptr),
			JS_CGETSET_DEF("ChildRemoved", InstanceTreeSignal<SignalKind::ChildRemoved>, nullptr),
			JS_CGETSET_DEF("DescendantAdded", InstanceTreeSignal<SignalKind::DescendantAdded>, nullptr),
			JS_CGETSET_DEF("DescendantRemoving", InstanceTreeSignal<SignalKind::DescendantRemoving>, nullptr),
			JS_CGETSET_DEF("AncestryChanged", InstanceTreeSignal<SignalKind::AncestryChanged>, nullptr),
			JS_CGETSET_DEF("PlayerAdded", InstanceTreeSignal<SignalKind::PlayerAdded>, nullptr),
			JS_CGETSET_DEF("PlayerRemoving", InstanceTreeSignal<SignalKind::PlayerRemoving>, nullptr),
			JS_CGETSET_DEF("CharacterAdded", InstanceTreeSignal<SignalKind::CharacterAdded>, nullptr),
			JS_CGETSET_DEF("CharacterRemoving", InstanceTreeSignal<SignalKind::CharacterRemoving>, nullptr),
			JS_CGETSET_DEF(
				"CharacterRosterChanged", InstanceTreeSignal<SignalKind::CharacterRosterChanged>, nullptr
			),
			JS_CGETSET_DEF("OnTeleport", InstanceTreeSignal<SignalKind::PlayerTeleport>, nullptr),
			JS_CGETSET_DEF("OnParticleCollision", InstanceTreeSignal<SignalKind::ParticleCollision>, nullptr),
			JS_CGETSET_DEF("Interacted", InstanceTreeSignal<SignalKind::AffordanceInteracted>, nullptr),
			JS_CGETSET_DEF("Touched", InstanceTreeSignal<SignalKind::Touched>, nullptr),
			JS_CGETSET_DEF("TouchEnded", InstanceTreeSignal<SignalKind::TouchEnded>, nullptr),
			// A humanoid's state signals, fired by the character-state pump.
			JS_CGETSET_DEF("StateChanged", InstanceTreeSignal<SignalKind::HumanoidStateChanged>, nullptr),
			JS_CGETSET_DEF("Died", InstanceTreeSignal<SignalKind::HumanoidDied>, nullptr),
			JS_CGETSET_DEF("Jumping", InstanceTreeSignal<SignalKind::HumanoidJumping>, nullptr),
			JS_CGETSET_DEF("FreeFalling", InstanceTreeSignal<SignalKind::HumanoidFreeFalling>, nullptr),
			JS_CGETSET_DEF(
				"PlatformStanding", InstanceTreeSignal<SignalKind::HumanoidPlatformStanding>, nullptr
			),
			JS_CGETSET_DEF("Running", InstanceTreeSignal<SignalKind::HumanoidRunning>, nullptr),
			// `WorldStreamingService`'s.
			JS_CGETSET_DEF("CellActivated", InstanceTreeSignal<SignalKind::CellActivated>, nullptr),
			JS_CGETSET_DEF("CellDeactivated", InstanceTreeSignal<SignalKind::CellDeactivated>, nullptr),
			JS_CGETSET_DEF("CellFailed", InstanceTreeSignal<SignalKind::CellFailed>, nullptr),
			JS_CGETSET_DEF("CellSuspended", InstanceTreeSignal<SignalKind::CellSuspended>, nullptr),
			JS_CGETSET_DEF("CellResumed", InstanceTreeSignal<SignalKind::CellResumed>, nullptr),
			JS_CGETSET_DEF("OriginMoved", InstanceTreeSignal<SignalKind::OriginMoved>, nullptr),
			JS_CGETSET_DEF(
				"PlayerEnteredRegion", InstanceTreeSignal<SignalKind::PlayerEnteredRegion>, nullptr
			),
			JS_CGETSET_DEF("PlayerLeftRegion", InstanceTreeSignal<SignalKind::PlayerLeftRegion>, nullptr),
			JS_CGETSET_DEF("RegionReady", InstanceTreeSignal<SignalKind::RegionReady>, nullptr),
			JS_CGETSET_DEF("RegionLeaving", InstanceTreeSignal<SignalKind::RegionLeaving>, nullptr),
			// `Terrain`'s.
			JS_CGETSET_DEF("RegionChanged", InstanceTreeSignal<SignalKind::TerrainRegionChanged>, nullptr),
			JS_CGETSET_DEF(
				"BudgetPressureChanged", InstanceTreeSignal<SignalKind::BudgetPressureChanged>, nullptr
			),
			// A track's two, fired on the track by the animation pump.
			JS_CGETSET_DEF("DidLoop", InstanceTreeSignal<SignalKind::AnimationDidLoop>, nullptr),
			JS_CGETSET_DEF("Stopped", InstanceTreeSignal<SignalKind::AnimationStopped>, nullptr),
			// `ChatService`'s two, fired on that instance.
			JS_CGETSET_DEF(
				"MessageReceived", InstanceTreeSignal<SignalKind::TextChatMessageReceived>, nullptr
			),
			JS_CGETSET_DEF("SendingMessage", InstanceTreeSignal<SignalKind::TextChatSendingMessage>, nullptr),

			// The 2D tree's input. Same template, because a gui signal is a
			// handle onto `SignalTable` exactly as a tree signal is - what
			// differs is only who records it, and that is the pump's business
			// rather than this getter's.
			JS_CGETSET_DEF("Activated", InstanceTreeSignal<SignalKind::GuiActivated>, nullptr),
			// A `Tool`'s other half; its `Activated` is the line above.
			JS_CGETSET_DEF("Deactivated", InstanceTreeSignal<SignalKind::ToolDeactivated>, nullptr),

			// **Roblox's second name for the same event, and one kind under
			// both.** The primary router and `VirtualLeftClick` both produce one
			// activation, so `Activated` and `MouseButton1Click` share a list.
			// `LuauInstances.cpp` says the same from the Luau side.
			JS_CGETSET_DEF("MouseButton1Click", InstanceTreeSignal<SignalKind::GuiActivated>, nullptr),
			JS_CGETSET_DEF("MouseButton1Down", InstanceTreeSignal<SignalKind::GuiMouseButton1Down>, nullptr),
			JS_CGETSET_DEF("MouseButton1Up", InstanceTreeSignal<SignalKind::GuiMouseButton1Up>, nullptr),
			JS_CGETSET_DEF("OnMouse1Down", InstanceTreeSignal<SignalKind::GuiMouseButton1Down>, nullptr),
			JS_CGETSET_DEF("OnMouse1Up", InstanceTreeSignal<SignalKind::GuiMouseButton1Up>, nullptr),
			JS_CGETSET_DEF(
				"OnMouse1Changed", InstanceTreeSignal<SignalKind::GuiMouseButton1Changed>, nullptr
			),
			JS_CGETSET_DEF(
				"MouseButton2Click", InstanceTreeSignal<SignalKind::GuiMouseButton2Click>, nullptr
			),
			JS_CGETSET_DEF("MouseButton2Down", InstanceTreeSignal<SignalKind::GuiMouseButton2Down>, nullptr),
			JS_CGETSET_DEF("MouseButton2Up", InstanceTreeSignal<SignalKind::GuiMouseButton2Up>, nullptr),
			JS_CGETSET_DEF("OnMouse2Down", InstanceTreeSignal<SignalKind::GuiMouseButton2Down>, nullptr),
			JS_CGETSET_DEF("OnMouse2Up", InstanceTreeSignal<SignalKind::GuiMouseButton2Up>, nullptr),
			JS_CGETSET_DEF(
				"OnMouse2Changed", InstanceTreeSignal<SignalKind::GuiMouseButton2Changed>, nullptr
			),

			JS_CGETSET_DEF("InputBegan", InstanceTreeSignal<SignalKind::GuiInputBegan>, nullptr),
			JS_CGETSET_DEF("InputChanged", InstanceTreeSignal<SignalKind::GuiInputChanged>, nullptr),
			JS_CGETSET_DEF("InputEnded", InstanceTreeSignal<SignalKind::GuiInputEnded>, nullptr),
			JS_CGETSET_DEF("MouseEnter", InstanceTreeSignal<SignalKind::GuiMouseEnter>, nullptr),
			JS_CGETSET_DEF("MouseLeave", InstanceTreeSignal<SignalKind::GuiMouseLeave>, nullptr),
			JS_CGETSET_DEF("MouseMoved", InstanceTreeSignal<SignalKind::GuiMouseMoved>, nullptr),

			// A `UIDragDetector`'s three. `LuauInstances.cpp` says why they sit
			// on every instance rather than on one class.
			JS_CGETSET_DEF("DragStart", InstanceTreeSignal<SignalKind::GuiDragBegan>, nullptr),
			JS_CGETSET_DEF("DragContinue", InstanceTreeSignal<SignalKind::GuiDragContinue>, nullptr),
			JS_CGETSET_DEF("DragEnd", InstanceTreeSignal<SignalKind::GuiDragEnded>, nullptr),
			// A `NodeCanvas`'s request for an insert menu, inert anywhere else.
			JS_CGETSET_DEF(
				"InsertRequested", InstanceTreeSignal<SignalKind::GuiNodeInsertRequested>, nullptr
			),

			// A `TextBox`'s pair. On every instance and inert anywhere else, for
			// the reason the six above are - `LuauInstances.cpp` says the same
			// from the other VM.
			JS_CGETSET_DEF("Focused", InstanceTreeSignal<SignalKind::GuiFocused>, nullptr),
			JS_CGETSET_DEF("FocusLost", InstanceTreeSignal<SignalKind::GuiFocusLost>, nullptr),
		};
		// **`std::size`, not a number somebody has to remember.** This read
		// `10` while the list held sixteen, so the last six - including
		// `IsDescendantOf`, `GetPropertyChangedSignal` and `Changed` - were
		// simply not installed. Nothing warned: a method that is not there
		// is `undefined`, and `undefined` only fails at the call site, in
		// whatever script reaches it first.
		//
		// The list is signals only now, and the scar is worth keeping because the
		// list can grow again: a getter added below without this being a `size_t`
		// of the array would fail exactly the same way.
		JS_SetPropertyFunctionList(context, methods, entries, static_cast<int>(std::size(entries)));

		// **Every method, written once for both languages.** There is no
		// hand-written JavaScript instance method left - the twenty that stood
		// beside this list until v0.18 are rows in `ScriptMethods.cpp` and
		// `GuiMethods.cpp` and land here through one trampoline. A row added there
		// is reachable from both VMs in the same commit, which is what the drift
		// above cost when it was two lists. See `ScriptCall.hpp`.
		InstallJsNeutralMethods(context, methods);

		// Held in the context so `PrototypeFor` can put every class
		// prototype behind it, and so it is freed with everything else.
		bound.Owned.push_back(JS_DupValue(context, methods));
		JS_SetPropertyStr(context, global, "__instanceMethods", methods);

		JS_FreeValue(context, global);
	}

	void OpenJsSurface(JSContext *context) {
		JsContext &bound = JsOf(context);
		JSValue global = JS_GetGlobalObject(context);

		// The two enums this vocabulary needs. Shared with the Luau surface and
		// with the bindings generator rather than listed again here: process-wide
		// registration takes a second declaration as agreement, which is what
		// kept the duplicate invisible until a third caller needed the same list.
		RegisterDatatypeEnums();

		// --- signals ---
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("Connect", 1, SignalConnect),
				JS_CFUNC_DEF("Once", 1, SignalOnce),
				JS_CFUNC_DEF("Equals", 1, SignalEquals),
			};
			InstallClass<SignalPayload>(context, bound.SignalClass, "RBXScriptSignal", members, 3);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("Disconnect", 0, ConnectionDisconnect),
				JS_CGETSET_DEF("Connected", ConnectionConnected, nullptr),
			};
			InstallClass<ConnectionId>(context, bound.ConnectionClass, "RBXScriptConnection", members, 2);
		}

		// --- task ---
		{
			JSValue table = JS_NewObject(context);
			JS_SetPropertyStr(context, table, "wait", JS_NewCFunction(context, TaskWait, "wait", 1));
			JS_SetPropertyStr(context, table, "spawn", JS_NewCFunction(context, TaskSpawn, "spawn", 1));
			JS_SetPropertyStr(context, table, "defer", JS_NewCFunction(context, TaskDefer, "defer", 1));
			JS_SetPropertyStr(context, table, "delay", JS_NewCFunction(context, TaskDelay, "delay", 2));
			JS_SetPropertyStr(context, table, "cancel", JS_NewCFunction(context, TaskCancel, "cancel", 1));
			JS_PreventExtensions(context, table);
			JS_SetPropertyStr(context, global, "task", table);
		}

		// --- the clock ---
		JS_SetPropertyStr(context, global, "time", JS_NewCFunction(context, ClockTime, "time", 0));
		JS_SetPropertyStr(
			context, global, "elapsedTime", JS_NewCFunction(context, ClockTime, "elapsedTime", 0)
		);
		JS_SetPropertyStr(context, global, "tick", JS_NewCFunction(context, ClockTick, "tick", 0));
		InstallDateTime(context, global);
		InstallDebug(context, global);

		JS_SetPropertyStr(context, global, "typeOf", JS_NewCFunction(context, TypeOf, "typeOf", 1));
		JS_SetPropertyStr(context, global, "warn", JS_NewCFunction(context, Warn, "warn", 1));

		InstallJsDatatypes(context, global);
		InstallJsMathLibrary(context, global);
		InstallJsPng(context, global);
		InstallJsGltf(context, global);
		InstallJsSpline(context, global);

		// **Before the services, because one of them produces it.** A bound
		// action's handler is handed an `InputObject`, and a class registered
		// after the service that hands one over would be a class id of zero at
		// the first press - the same ordering `LuauRuntime` keeps for the Luau
		// metatable, and `UserInputService`'s three input signals hand one over too.
		InstallJsInputObject(context);

		// **Beside it and for its reason**: `TweenService.Create` hands back a
		// `Tween`, and a class registered after the service that answers with one
		// would be a class id of zero at the first call.
		OpenJsTweenHandle(context);
		OpenJsVirtualDeviceHandles(context);

		// **The services, from the catalogue.** `ServiceCatalogue.hpp` carries
		// the argument: which services exist is one fact and it was two lists,
		// so Luau bound nine and this language bound five with nothing in the
		// build to say so.
		//
		// **Here rather than in `OpenJsBindings`, because this is the later of
		// the two halves and every class a service hands back is registered by
		// now.** No service is installed anywhere else: since v0.16 every one of
		// them is a `ServiceSurface` the catalogue builds, and this walk is the
		// only place this language builds one.
		InstallJsServices(context, global, ServiceAvailability::Always, JsOf(context).Access);
		InstallJsServices(context, global, ServiceAvailability::Studio, JsOf(context).Access);

		// After `InstallJsInstanceMethods`, which `OpenJsBindings` ran - this
		// adds the component half of the ECS surface to the table it built.
		InstallJsEcs(context, global);

		// After the services, whose NodeGraphService the prelude wraps.
		InstallJsNodeGraph(context, global);

		JS_FreeValue(context, global);
	}
}
