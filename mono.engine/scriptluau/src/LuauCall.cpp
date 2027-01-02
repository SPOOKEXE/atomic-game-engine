// `ScriptCall` in Luau's currency.
//
// **One of the two files that has met a VM on behalf of the neutral methods.**
// Everything in `ScriptMethods.cpp` and in the five neutral service files is
// written against the interface; this is what a stack slot, a tagged userdata and
// a raised error look like on this side, and `JsCall.cpp` is the same thing said
// in the other language.
//
// **Two trampolines rather than one closure per method**, and they differ only
// in where the row comes from. An instance method's table is one table, so its
// closure carries a row *index*; a service has a table of its own, so its closure
// carries the row's *address* - which is safe because a `ServiceMethod` lives in
// a `static constexpr` array for the life of the program. Adding a method of
// either kind costs a row in its own file and nothing here.
//
// **Neither checks the same thing.** An instance method may assume `Subject()`
// names a real row, because the receiver is checked in the adapter's
// constructor; a service method's receiver is its own table and is not checked
// at all, because there is nothing useful to say about it.
//
// **`LuauServiceIndex` and `LuauServiceNewIndex` are a third and a fourth**,
// added when a service property became data. They are here for the trampolines'
// reason rather than beside `InstallService`: a getter and a setter are
// `ScriptMethod`s, so reaching one means building a `LuauCall`, and this file is
// where the neutral layer meets the VM. What is different about them is that the
// key sits in the slot the first argument would - see `DropPropertyKey`.
//
// @tier L9 · shared

#include "LuauBindings.hpp"

#include <engine/core/FindName.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/script/AutomationService.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ShardCopies.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/script/WorldQueries.hpp>
#include <engine/world/Postbox.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <lualib.h>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using core::Name;
		using ecs::AttributeValue;
		using ecs::Entity;

		// Turns a Luau value into an attribute, by what it is rather than by what
		// a descriptor said it should be.
		//
		// **Userdata is checked by tag, in the order the vocabulary was added.** A
		// tag check is exact - `Vector2` and `UDim` are both two floats and only
		// the tag tells them apart - so the order here is legibility and not
		// correctness.
		//
		// **The scalars are checked by exact type and not by `lua_isnumber`.**
		// That predicate is true for a numeric *string*, so `SetAttribute("n",
		// "5")` used to store a `Double` where JavaScript stores a `String` and
		// where Roblox stores a string - a silent divergence between the two VMs
		// in the one method whose whole job is to hold what an author gave it.
		//
		// Fills `value` in place, so a call reads no whole `AttributeValue` copy.
		// Leaves `Opaque` for anything with no attribute form, which the caller
		// turns into a refusal.
		void ReadLuauAttribute(lua_State *state, int index, AttributeValue &value) {
			value.Type = ecs::PropertyType::Opaque;

			(void)ReplaceTraceback(state, index);
			switch (lua_type(state, index)) {
			case LUA_TBOOLEAN:
				value.Type = ecs::PropertyType::Bool;
				value.Bool = lua_toboolean(state, index) != 0;
				return;
			case LUA_TNUMBER:
				// **A double and not an int, even for a whole number.** Luau has
				// one number type; guessing at an integer here would make
				// `SetAttribute("n", 1)` read back as an `Int32` and
				// `SetAttribute("n", 1.5)` as a `Double`, so a script that
				// incremented an attribute would change its own type halfway.
				value.Type = ecs::PropertyType::Double;
				value.Double = lua_tonumber(state, index);
				return;
			case LUA_TSTRING: {
				// **`String` and never `Name`.** An attribute's value is something
				// a game computes - a title, a state, a message - and `core::Name`
				// is a registry that never releases. `ecs::PropertyType::String`
				// carries the whole argument, and this is the surface it was added
				// for.
				size_t length = 0;
				const char *text = lua_tolstring(state, index, &length);
				value.Type = ecs::PropertyType::String;
				value.String.assign(text, length);
				return;
			}
			default:
				break;
			}

			if (lua_isvector(state, index)) {
				value.Type = ecs::PropertyType::Vector3;
				value.Vector3 = CheckVector3(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_COLOR3) != nullptr) {
				value.Type = ecs::PropertyType::Color3;
				value.Color3 = CheckColor3(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_CFRAME) != nullptr) {
				value.Type = ecs::PropertyType::CFrame;
				value.CFrame = CheckCFrame(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_VECTOR2) != nullptr) {
				value.Type = ecs::PropertyType::Vector2;
				value.Vector2 = CheckVector2Value(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_UDIM) != nullptr) {
				value.Type = ecs::PropertyType::UDim;
				value.UDim = CheckUDim(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_UDIM2) != nullptr) {
				value.Type = ecs::PropertyType::UDim2;
				value.UDim2 = CheckUDim2(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_RECT) != nullptr) {
				value.Type = ecs::PropertyType::Rect;
				value.Rect = CheckRect(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_NUMBER_RANGE) != nullptr) {
				value.Type = ecs::PropertyType::NumberRange;
				value.NumberRange = CheckNumberRange(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_NUMBER_SEQUENCE) != nullptr) {
				value.Type = ecs::PropertyType::NumberSequence;
				value.NumberSequence = CheckNumberSequence(state, index);
			} else if (lua_touserdatatagged(state, index, TAG_COLOR_SEQUENCE) != nullptr) {
				value.Type = ecs::PropertyType::ColorSequence;
				value.ColorSequence = CheckColorSequence(state, index);
			} else if (EnumMember item; ReadAnyEnumValue(state, index, item.Enum, item.Member)) {
				value.Type = ecs::PropertyType::Enum;
				value.Name = EnumAttributeOf(item);
			}
		}

		// Pushes a stored attribute.
		//
		// Returns `false` for a type with no Luau form, which cannot happen for a
		// value this binding stored and can for one a future build wrote - so it
		// is a refusal rather than an assert.
		bool PushLuauAttribute(lua_State *state, const AttributeValue &value) {
			switch (value.Type) {
			case ecs::PropertyType::Bool:
				lua_pushboolean(state, value.Bool);
				return true;
			case ecs::PropertyType::Int32:
				lua_pushinteger(state, value.Int32);
				return true;
			case ecs::PropertyType::Int64:
				lua_pushnumber(state, static_cast<double>(value.Int64));
				return true;
			case ecs::PropertyType::Float:
				lua_pushnumber(state, value.Float);
				return true;
			case ecs::PropertyType::Double:
				lua_pushnumber(state, value.Double);
				return true;
			case ecs::PropertyType::Enum:
				if (EnumMember item; ReadEnumAttribute(value.Name, item)) {
					PushEnumItem(state, item.Enum, item.Member);
					return true;
				}
				[[fallthrough]];
			case ecs::PropertyType::Name:
				lua_pushstring(state, value.Name.Text().data());
				return true;
			case ecs::PropertyType::String:
				lua_pushlstring(state, value.String.data(), value.String.size());
				return true;
			case ecs::PropertyType::Vector3:
				PushVector3(state, value.Vector3);
				return true;
			case ecs::PropertyType::Color3:
				*PushColor3(state) = value.Color3;
				return true;
			case ecs::PropertyType::CFrame:
				*PushCFrame(state) = value.CFrame;
				return true;
			case ecs::PropertyType::Vector2:
				*PushVector2(state) = value.Vector2;
				return true;
			case ecs::PropertyType::UDim:
				*PushUDim(state) = value.UDim;
				return true;
			case ecs::PropertyType::UDim2:
				*PushUDim2(state) = value.UDim2;
				return true;
			case ecs::PropertyType::Rect:
				*PushRect(state) = value.Rect;
				return true;
			case ecs::PropertyType::NumberRange:
				*PushNumberRange(state) = value.NumberRange;
				return true;
			case ecs::PropertyType::NumberSequence:
				*PushNumberSequence(state) = value.NumberSequence;
				return true;
			case ecs::PropertyType::ColorSequence:
				*PushColorSequence(state) = value.ColorSequence;
				return true;
			case ecs::PropertyType::Reference:
			case ecs::PropertyType::Ray:
			case ecs::PropertyType::Opaque:
				break;
			}
			return false;
		}

		// Names passed to methods as strings, remembered by the address of the
		// Luau string. Luau interns its strings, so a script calling
		// `GetAttribute("Phase")` every tick passes the same string each time and
		// skips the registry lookup. The address is only a hint, since a
		// collected string's address can come back holding other text, so a hit
		// also compares the bytes. Thread local because a VM runs on one thread
		// at a time while worlds may tick on different workers.
		struct NameMemo {
			static constexpr size_t SLOTS = 256;
			static constexpr size_t LONGEST = 47;

			struct Entry {
				const char *Text = nullptr;
				uint32_t Length = 0;
				Name Interned;
				std::array<char, LONGEST> Bytes{};
			};
			std::array<Entry, SLOTS> Entries{};
		};

		// The name of a Luau string's bytes: interned when `intern` is set, and
		// otherwise the one it already has, or an invalid name.
		Name NameOfLuauString(const char *text, size_t length, bool intern) {
			const std::string_view view(text, length);
			if (length > NameMemo::LONGEST) return intern ? Name(view) : core::FindName(view);
			thread_local NameMemo memo;
			const auto address = reinterpret_cast<uintptr_t>(text);
			NameMemo::Entry &entry = memo.Entries[((address >> 4) ^ (address >> 12)) % NameMemo::SLOTS];
			if (entry.Text == text && entry.Length == length &&
				std::memcmp(entry.Bytes.data(), text, length) == 0)
				return entry.Interned;
			const Name interned = intern ? Name(view) : core::FindName(view);
			// Not remembered: the next writer of this text gives it a name.
			if (!interned.IsValid()) return interned;
			entry.Text = text;
			entry.Length = static_cast<uint32_t>(length);
			entry.Interned = interned;
			std::memcpy(entry.Bytes.data(), text, length);
			return interned;
		}

		// --- device handles --------------------------------------------------

		constexpr const char *DEVICE_TYPES[] = {"", "VirtualDeviceDefinition", "VirtualDevice"};
		constexpr const char *DEVICE_METHOD_KEYS[] = {
			"", "engine.devicedefinition.methods", "engine.device.methods"
		};

		const VirtualDeviceHandle &CheckDeviceHandle(lua_State *state, int index) {
			void *value = lua_touserdatatagged(state, index, TAG_VIRTUAL_DEVICE);
			if (value == nullptr) luaL_typeerrorL(state, index, "VirtualDevice");
			return *static_cast<const VirtualDeviceHandle *>(value);
		}

		void PushDeviceHandle(lua_State *state, const VirtualDeviceHandle &handle) {
			void *memory = lua_newuserdatatagged(state, sizeof(VirtualDeviceHandle), TAG_VIRTUAL_DEVICE);
			new (memory) VirtualDeviceHandle(handle);
			luaL_getmetatable(state, DEVICE_TYPES[static_cast<size_t>(handle.What)]);
			lua_setmetatable(state, -2);
		}

		// Makes a table and every table inside it read only. Anything else is left alone.
		void FreezeTables(lua_State *state, int index) {
			if (!lua_istable(state, index)) return;
			lua_rawcheckstack(state, 4);
			lua_pushnil(state);
			while (lua_next(state, index) != 0) {
				FreezeTables(state, lua_gettop(state));
				lua_pop(state, 1);
			}
			lua_setreadonly(state, index, 1);
		}

		// One call, on the Luau stack.
		//
		// **`self` is slot one and the first argument is slot two**, which is what
		// `Slot` below is for: a neutral method counts from the first thing the
		// author wrote, and only this file knows the receiver takes a slot.
		class LuauCall final : public ScriptCall {
		  public:
			// **The receiver is checked in the constructor**, so a method body
			// never sees a call that is not on an instance. `CheckInstanceArgument`
			// raises for anything else, which unwinds out of here before the
			// object exists.
			explicit LuauCall(lua_State *state)
				: State(state), Context(UpvalueContext(state)), Self(CheckInstanceArgument(state, RECEIVER)),
				  Execution(ExecutionRole(state)) {
				if (!(Execution.Client && !Execution.Server) && !Context.World->AdoptOnly() &&
					ecs::IsClientLocalInstance(*Context.World, Self))
					Raise("server scripts cannot access client-local instances");
			}

			// The same call on a service, whose receiver is its own table.
			//
			// **A tag rather than a flag**, so the two are told apart at the call
			// site: a service method's `Subject()` is `NULL_ENTITY` and nothing
			// checks slot one, because `ContentService:GetMeshes()` passes a
			// table there and `ContentService.GetMeshes()` passes nothing - and
			// neither is a mistake this layer can report better than the method
			// reading its first argument will.
			struct OnService {};

			LuauCall(lua_State *state, OnService)
				: State(state), Context(UpvalueContext(state)), Self(ecs::NULL_ENTITY),
				  Execution(ExecutionRole(state)) {}

			// The same call on a device handle, which slot one has to be.
			struct OnDevice {};

			LuauCall(lua_State *state, OnDevice)
				: State(state), Context(UpvalueContext(state)), Self(ecs::NULL_ENTITY),
				  Execution(ExecutionRole(state)), DeviceHandle(CheckDeviceHandle(state, RECEIVER)) {
				if (DeviceHandle.What == VirtualDeviceHandle::Kind::Device) Self = Entity{DeviceHandle.Id};
			}

			// A call nobody made, for a pump that works through this interface.
			struct InPump {};

			LuauCall(lua_State *state, InPump)
				: State(state), Context(ContextOf(state)), Self(ecs::NULL_ENTITY),
				  Execution(ExecutionRole(state)) {}

			// How many values the method left on the stack.
			int Results() const {
				return Pushed;
			}

			ecs::Store &World() override {
				return *Context.World;
			}

			uint64_t RuntimeIdentity() const override {
				return Context.RuntimeIdentity;
			}

			ChangeQueue &Changes() override {
				return Context.Changes;
			}

			ActionStack &Actions() override {
				return Context.Actions;
			}

			RenderStepBindings &RenderSteps() override {
				return Context.RenderSteps;
			}

			uint64_t NextGuid() override {
				return Context.NextGuid++;
			}

			const HostRole &Role() const override {
				return Execution;
			}

			bool Can(ScriptCapabilities required) const override {
				return HasCapabilities(Context.Access, required);
			}

			const std::shared_ptr<ComputeBridge> &Compute() const override {
				return Context.Compute;
			}

			std::shared_ptr<ProceduralEndpoint> Procedural() override {
				return Context.Package ? nullptr : Context.Procedural;
			}

			const std::shared_ptr<DataCaptureBridge> &DataCapture() const override {
				return Context.DataCapture;
			}

			const std::shared_ptr<DataLifecycleBridge> &DataLifecycle() const override {
				return Context.DataLifecycle;
			}

			WebSockets &Sockets() override {
				if (Context.Package != nullptr) Raise("data-script packages may not open sockets");
				return Context.Sockets;
			}

			HttpRequests &Requests() override {
				if (Context.Package != nullptr) Raise("data-script packages may not make requests");
				if (Context.ReadOnlyDepth > 0) Raise("a read-only callback may not make requests");
				RequireSuspendable(State);
				return Context.Requests;
			}

			ecs::Entity Source() const override {
				return ExecutionSource(State);
			}

			TweenTable &Tweens() override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not create tweens");
				}
				return Context.Tweens;
			}

			DebrisQueue &Debris() override {
				return Context.Debris;
			}

			TopicSubscriptions &Subscriptions() override {
				return Context.Subscriptions;
			}

			ChildWaiters &Waiters() override {
				return Context.Waiters;
			}

			const TaskClock &Clock() const override {
				return Context.Clock;
			}

			ComputeJobs &Computations() override {
				return Context.Computations;
			}

			NodeGraphLibrary &NodeGraphs() override {
				if (Context.NodeGraphs == nullptr) {
					lua_State *main = Context.State;
					Context.NodeGraphs = std::make_unique<NodeGraphLibrary>(
						[main](CallbackRef callback) { ReleaseLuauValue(main, callback); },
						Context.NodeGraphSource
					);
				}
				return *Context.NodeGraphs;
			}

			bool InvokeCallback(
				CallbackRef callback,
				std::span<const ScriptValue> arguments,
				ScriptValue &result,
				std::string &error,
				bool readOnly
			) override {
				lua_rawcheckstack(State, static_cast<int>(arguments.size()) + 2);
				if (!PushLuauValue(State, callback) || !lua_isfunction(State, -1)) {
					lua_settop(State, lua_gettop(State) - 1);
					error = "the callback is gone";
					return false;
				}
				for (const ScriptValue &argument : arguments) {
					PushScriptValue(State, argument);
				}
				// pcall rather than call: an error here is the node's failure, not this call's.
				if (readOnly) {
					Context.ReadOnlyDepth++;
				}
				const int status = CallLuauValue(State, static_cast<int>(arguments.size()), 1, 0);
				if (readOnly) {
					Context.ReadOnlyDepth--;
				}
				if (status != LUA_OK) {
					const char *message = ErrorText(State, -1);
					error = message != nullptr ? message : "the callback raised";
					lua_pop(State, 1);
					return false;
				}
				ValueRefusal why;
				const bool read = ReadScriptValue(State, lua_gettop(State), result, 0, why);
				lua_pop(State, 1);
				if (!read) {
					error = "the callback's answer is refused: " + Describe(why);
				}
				return read;
			}

			Entity Subject() const override {
				return Self;
			}

			// Whether the method suspended the thread rather than answering.
			//
			// **Read by both trampolines and by nothing else.** `lua_yield` takes
			// its results from the stack top at the moment the C function returns,
			// so the yield has to *be* the return - see `Await`. The service
			// trampoline has asked since the store services suspended; the
			// instance one asks because `WaitForChild` does.
			bool Suspended() const {
				return Yielded;
			}

			bool IsNil(size_t index) const override {
				return lua_isnoneornil(State, Slot(index));
			}

			bool IsString(size_t index) const override {
				return lua_type(State, Slot(index)) == LUA_TSTRING;
			}

			size_t Arguments() const override {
				// The receiver's slot is not an argument, and a stack shorter
				// than it cannot happen - the trampolines are what put the
				// receiver there.
				const int top = lua_gettop(State);
				return top <= RECEIVER ? 0u : static_cast<size_t>(top - RECEIVER);
			}

			bool ReadEnum(size_t index, Name enumName, Name &member) override {
				return ReadEnumValue(State, Slot(index), enumName, member);
			}

			uint32_t ReadTouch(size_t index) override {
				const auto *report = static_cast<const InputReport *>(
					lua_touserdatatagged(State, Slot(index), TAG_INPUT_OBJECT)
				);
				if (report == nullptr) Raise("expected an InputObject");
				return report->Contact;
			}

			std::string AsString(size_t index) override {
				(void)ReplaceTraceback(State, Slot(index));
				size_t length = 0;
				const char *text = luaL_checklstring(State, Slot(index), &length);

				// `luaL_checklstring` rather than `luaL_checkstring`, so an
				// embedded zero in a string a script built survives instead of
				// truncating the value at it.
				return std::string(text, length);
			}

			Name AsName(size_t index) override {
				(void)ReplaceTraceback(State, Slot(index));
				size_t length = 0;
				const char *text = luaL_checklstring(State, Slot(index), &length);
				return NameOfLuauString(text, length, true);
			}

			Name AsKnownName(size_t index) override {
				(void)ReplaceTraceback(State, Slot(index));
				size_t length = 0;
				const char *text = luaL_checklstring(State, Slot(index), &length);
				return NameOfLuauString(text, length, false);
			}

			std::string AsBoundedString(size_t index, size_t maximum) override {
				if (lua_type(State, Slot(index)) != LUA_TSTRING) Raise("expected a string");
				size_t length = 0;
				const char *text = luaL_checklstring(State, Slot(index), &length);
				if (length > maximum) Raise("string is too large");
				return std::string(text, length);
			}

			std::vector<std::byte> AsBytes(size_t index, size_t maximum) override {
				size_t length = 0;
				const void *data = luaL_checkbuffer(State, Slot(index), &length);
				if (length > maximum) {
					Raise("buffer is too large");
				}
				if (length == 0) {
					return {};
				}
				const auto *first = static_cast<const std::byte *>(data);
				return std::vector<std::byte>(first, first + length);
			}

			double AsNumber(size_t index) override {
				// **By exact type and not `luaL_checknumber`, which accepts a
				// numeric *string*.** That leniency is Lua's and the JavaScript
				// adapter has no equivalent - `JS_IsNumber` is false for `"5"` -
				// so leaving it in place would mean `BindActionAtPriority(...,
				// "5", ...)` binding at priority five in one language and
				// throwing in the other. The same call, twice, with two answers.
				//
				// This is `ReadLuauAttribute`'s rule one door along, and for its
				// reason: that reader stopped using `lua_isnumber` when
				// `SetAttribute("n", "5")` was found storing a number where
				// JavaScript and Roblox both store a string.
				if (lua_type(State, Slot(index)) != LUA_TNUMBER) {
					luaL_typeerrorL(State, Slot(index), "number");
				}
				return lua_tonumber(State, Slot(index));
			}

			bool OptionalBoolean(size_t index, bool fallback) override {
				// `lua_toboolean` and not a type check, which is Luau's own
				// truthiness - see the interface for why the two languages are
				// allowed to disagree about `0` here.
				return lua_isnoneornil(State, Slot(index)) ? fallback
														   : lua_toboolean(State, Slot(index)) != 0;
			}

			core::CFrame AsCFrame(size_t index) override {
				return CheckCFrame(State, Slot(index));
			}

			const core::TweenInfo &AsTweenInfo(size_t index) override {
				return CheckTweenInfoValue(State, Slot(index));
			}

			ecs::Entity AsInstance(size_t index) override {
				return CheckInstanceArgument(State, Slot(index));
			}

			PlacementBatch ReadPlacements(size_t index) override {
				std::vector<ecs::Entity> &instances = Context.PlacementInstances;
				std::vector<core::CFrame> &frames = Context.PlacementFrames;
				instances.clear();
				frames.clear();

				const int parts = Slot(index);
				const int placements = Slot(index + 1);
				luaL_checktype(State, parts, LUA_TTABLE);
				luaL_checktype(State, placements, LUA_TTABLE);

				// **`lua_objlen` and an integer walk, not `lua_next`.** These are
				// arrays and the two have to line up by position, so the order
				// the walk visits them in is the whole meaning of the argument -
				// and `lua_next` offers no order at all. It also lets the two
				// lengths be compared before anything is read.
				const int count = static_cast<int>(lua_objlen(State, parts));
				const int placed = static_cast<int>(lua_objlen(State, placements));

				frames.reserve(static_cast<size_t>(count));
				ReadInstanceArrayArgument(State, parts, instances);

				for (int at = 1; at <= placed; at++) {
					lua_rawgeti(State, placements, at);
					const core::CFrame frame = CheckCFrame(State, -1);
					lua_pop(State, 1);
					frames.push_back(frame);
				}

				return {instances, frames, count == placed};
			}

			void ReadEditableMeshGeometry(size_t index, scene::EditableMeshGeometry &geometry) override {
				geometry = {};
				const int vertices = Slot(index);
				const int indices = Slot(index + 1);
				luaL_checktype(State, vertices, LUA_TTABLE);
				luaL_checktype(State, indices, LUA_TTABLE);

				const size_t vertexCount = lua_objlen(State, vertices);
				geometry.Positions.reserve(vertexCount);
				geometry.Normals.reserve(vertexCount);
				geometry.UVs.reserve(vertexCount);
				geometry.Colours.reserve(vertexCount);
				geometry.Alphas.reserve(vertexCount);

				for (size_t at = 1; at <= vertexCount; at++) {
					lua_rawgeti(State, vertices, static_cast<int>(at));
					luaL_checktype(State, -1, LUA_TTABLE);

					lua_getfield(State, -1, "Position");
					geometry.Positions.push_back(CheckVector3(State, -1));
					lua_pop(State, 1);

					lua_getfield(State, -1, "Normal");
					geometry.Normals.push_back(
						lua_isnoneornil(State, -1) ? core::Vector3{0.0f, 1.0f, 0.0f} : CheckVector3(State, -1)
					);
					lua_pop(State, 1);

					lua_getfield(State, -1, "UV");
					geometry.UVs.push_back(
						lua_isnoneornil(State, -1) ? core::Vector2{} : CheckVector2Value(State, -1)
					);
					lua_pop(State, 1);

					lua_getfield(State, -1, "Color");
					geometry.Colours.push_back(
						lua_isnoneornil(State, -1) ? core::Color3{1.0f, 1.0f, 1.0f} : CheckColor3(State, -1)
					);
					lua_pop(State, 1);

					lua_getfield(State, -1, "Alpha");
					if (!lua_isnoneornil(State, -1) && lua_type(State, -1) != LUA_TNUMBER) {
						Raise("EditableMesh vertex Alpha must be a number");
					}
					geometry.Alphas.push_back(
						lua_isnoneornil(State, -1) ? 0.0f : static_cast<float>(lua_tonumber(State, -1))
					);
					lua_pop(State, 1);

					ReadVertexSkin(geometry, at - 1, vertexCount);
					lua_pop(State, 1);
				}

				const size_t indexCount = lua_objlen(State, indices);
				geometry.Indices.reserve(indexCount);
				for (size_t at = 1; at <= indexCount; at++) {
					lua_rawgeti(State, indices, static_cast<int>(at));
					if (lua_type(State, -1) != LUA_TNUMBER) {
						Raise("EditableMesh indices must be numbers");
					}
					const double value = lua_tonumber(State, -1);
					if (!std::isfinite(value) || value < 0.0 || std::floor(value) != value ||
						value > static_cast<double>(std::numeric_limits<uint32_t>::max())) {
						Raise("EditableMesh indices must be non-negative uint32 values");
					}
					geometry.Indices.push_back(static_cast<uint32_t>(value));
					lua_pop(State, 1);
				}
			}

			// Reads up to four numbers from the array at `slot` into `out`.
			size_t ReadInfluenceArray(int slot, float *out) {
				luaL_checktype(State, slot, LUA_TTABLE);
				const size_t count = lua_objlen(State, slot);
				if (count > 4) {
					Raise("EditableMesh vertex Joints and Weights hold at most four values");
				}
				for (size_t at = 1; at <= count; at++) {
					lua_rawgeti(State, slot, static_cast<int>(at));
					if (lua_type(State, -1) != LUA_TNUMBER) {
						Raise("EditableMesh vertex Joints and Weights must hold numbers");
					}
					out[at - 1] = static_cast<float>(lua_tonumber(State, -1));
					lua_pop(State, 1);
				}
				return count;
			}

			// The optional `Joints` and `Weights` of the vertex record on top of
			// the stack. Any vertex with a skin gives every vertex one.
			void ReadVertexSkin(scene::EditableMeshGeometry &geometry, size_t vertex, size_t vertexCount) {
				lua_getfield(State, -1, "Joints");
				lua_getfield(State, -2, "Weights");
				const bool hasJoints = !lua_isnoneornil(State, -2);
				const bool hasWeights = !lua_isnoneornil(State, -1);
				if (hasJoints != hasWeights) {
					Raise("EditableMesh vertex Joints and Weights must be given together");
				}
				if (hasJoints) {
					float joints[4]{};
					float weights[4]{};
					const size_t jointCount = ReadInfluenceArray(lua_absindex(State, -2), joints);
					const size_t weightCount = ReadInfluenceArray(lua_absindex(State, -1), weights);
					if (jointCount != weightCount) {
						Raise("EditableMesh vertex Joints and Weights must be the same length");
					}
					if (geometry.Joints.empty()) {
						geometry.Joints.assign(vertexCount, scene::EditableJoints{});
						geometry.Weights.assign(vertexCount, scene::EditableWeights{});
					}
					for (size_t slot = 0; slot < jointCount; slot++) {
						if (!(joints[slot] >= 0.0f) || joints[slot] >= 65536.0f ||
							std::floor(joints[slot]) != joints[slot]) {
							Raise("EditableMesh vertex Joints must be palette slots");
						}
						geometry.Joints[vertex][slot] = static_cast<uint16_t>(joints[slot]);
						geometry.Weights[vertex][slot] = weights[slot];
					}
				}
				lua_pop(State, 2);
			}

			RaycastParams *AsQueryParams(size_t index) override {
				const int slot = Slot(index);
				return lua_isnoneornil(State, slot) ? nullptr : &CheckRaycastParams(State, slot);
			}

			size_t ListLength(size_t index) override {
				luaL_checktype(State, Slot(index), LUA_TTABLE);
				return static_cast<size_t>(lua_objlen(State, Slot(index)));
			}

			void ReadVectors(size_t index, std::vector<core::Vector3> &out) override {
				const size_t count = ListLength(index);
				out.clear();
				out.reserve(count);
				for (size_t at = 1; at <= count; at++) {
					lua_rawgeti(State, Slot(index), static_cast<int>(at));
					out.push_back(CheckVector3(State, -1));
					lua_pop(State, 1);
				}
			}

			void ReadFrames(size_t index, std::vector<core::CFrame> &out) override {
				const size_t count = ListLength(index);
				out.clear();
				out.reserve(count);
				for (size_t at = 1; at <= count; at++) {
					lua_rawgeti(State, Slot(index), static_cast<int>(at));
					out.push_back(CheckCFrame(State, -1));
					lua_pop(State, 1);
				}
			}

			void ReadInstances(size_t index, std::vector<ecs::Entity> &out) override {
				out.clear();
				const int list = Slot(index);
				luaL_checktype(State, list, LUA_TTABLE);
				ReadInstanceArrayArgument(State, list, out);
			}

			void ReturnRecord(const ScriptValue &fields, std::span<const NamedBytes> buffers) override {
				PushScriptValue(State, fields);
				for (const NamedBytes &buffer : buffers) {
					void *destination = lua_newbuffer(State, buffer.Bytes.size());
					if (!buffer.Bytes.empty()) {
						std::memcpy(destination, buffer.Bytes.data(), buffer.Bytes.size());
					}
					lua_setfield(State, -2, std::string(buffer.Name).c_str());
				}
				Pushed++;
			}

			void ReadAttribute(size_t index, AttributeValue &out) override {
				ReadLuauAttribute(State, Slot(index), out);
			}

			bool ReadValue(size_t index, ScriptValue &out, CodecStatus &why) override {
				// **The shared walker and never a second one.** `Codec.hpp`
				// decides which tables are arrays, what a cycle is and what a key
				// becomes, so a value published on a bus and a value written as
				// JSON are one shape rather than two that agree until somebody
				// edits one.
				return Answer(ReadScriptValue(State, Slot(index), out, 0, Begin()), why);
			}

			bool ReadBoundedValue(size_t index, ScriptValue &out, CodecStatus &why, size_t maximum) override {
				ValueReadBudget budget{maximum};
				if (!budget.Charge(sizeof(ScriptValue))) {
					why = CodecStatus::TooLarge;
					return false;
				}
				ScriptValue candidate;
				if (!Answer(ReadScriptValue(State, Slot(index), candidate, 0, Begin(), &budget), why))
					return false;
				out = std::move(candidate);
				return true;
			}

			bool ReadField(
				size_t index, const char *field, ScriptValue &out, CodecStatus &why, size_t maximum
			) override {
				luaL_checktype(State, Slot(index), LUA_TTABLE);
				lua_rawgetfield(State, Slot(index), field);
				ValueReadBudget budget{maximum};
				const bool read =
					Answer(ReadScriptValue(State, lua_gettop(State), out, 0, Begin(), &budget), why);
				lua_pop(State, 1);
				return read;
			}

			std::vector<std::byte> ReadFieldBytes(size_t index, const char *field, size_t maximum) override {
				luaL_checktype(State, Slot(index), LUA_TTABLE);
				lua_rawgetfield(State, Slot(index), field);
				size_t length = 0;
				const void *data = nullptr;
				if (lua_type(State, -1) == LUA_TSTRING)
					data = lua_tolstring(State, -1, &length);
				else if (lua_isbuffer(State, -1))
					data = lua_tobuffer(State, -1, &length);
				else if (!lua_isnil(State, -1))
					Raise("expected a string or a buffer");
				if (length > maximum) Raise("string or buffer is too large");
				const auto *first = static_cast<const std::byte *>(data);
				std::vector<std::byte> bytes(first, first + length);
				lua_pop(State, 1);
				return bytes;
			}

			bool ReadRemoteValue(size_t index, ScriptValue &out, CodecStatus &why) override {
				ValueReadBudget budget{REMOTE_VALUE_READ_BYTES, true};
				return Answer(ReadScriptValue(State, Slot(index), out, 0, Begin(), &budget), why);
			}

			void ReadFieldNames(size_t index, std::vector<std::string> &out) override {
				const int table = Slot(index);
				luaL_checktype(State, table, LUA_TTABLE);

				// **The key is tested rather than converted.** `lua_tostring` on a
				// number key rewrites the value on the stack, which is exactly
				// what `lua_next` is documented to break on - a record with a
				// numeric key would otherwise end the walk somewhere arbitrary.
				lua_pushnil(State);
				while (lua_next(State, table) != 0) {
					if (lua_type(State, -2) != LUA_TSTRING) {
						// The value and the key both go, so the stack is clean
						// before the raise unwinds out of here.
						lua_pop(State, 2);
						Raise("every field of this record is named by a string");
					}

					size_t length = 0;
					const char *text = lua_tolstring(State, -2, &length);
					out.emplace_back(text, length);
					lua_pop(State, 1);
				}
			}

			bool ReadFieldProperty(
				size_t index, const std::string &field, ecs::PropertyType type, Name enumName, void *out
			) override {
				lua_getfield(State, Slot(index), field.c_str());

				// An absolute index, because `ReadPropertyValue` pushes for some
				// types and a relative one would be wrong the moment it did.
				const bool read = ReadPropertyValue(State, lua_gettop(State), type, enumName, out);
				lua_pop(State, 1);
				return read;
			}

			bool ReadProperty(size_t index, ecs::PropertyType type, Name enumName, void *out) override {
				return ReadPropertyValue(State, Slot(index), type, enumName, out);
			}

			CallbackRef RetainCallback(size_t index) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not retain callbacks");
				}
				luaL_checktype(State, Slot(index), LUA_TFUNCTION);

				lua_pushvalue(State, Slot(index));
				const int reference = RetainLuauValue(State, -1);
				lua_pop(State, 1);
				return reference;
			}

			void ReleaseCallback(CallbackRef callback) override {
				ReleaseLuauValue(State, callback);
			}

			HostCallback RetainHostCallback(size_t index) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not register host callbacks");
				}
				luaL_checktype(State, Slot(index), LUA_TFUNCTION);

				lua_pushvalue(State, Slot(index));
				const int reference = RetainLuauValue(State, -1);
				lua_pop(State, 1);
				const HostCallback callback{++Context.NextHostCallback};
				Context.HostCallbacks.emplace(callback.Id, reference);
				return callback;
			}

			void ReleaseHostCallback(HostCallback callback) override {
				const auto found = Context.HostCallbacks.find(callback.Id);
				if (found == Context.HostCallbacks.end()) {
					return;
				}
				ReleaseLuauValue(State, found->second);
				Context.HostCallbacks.erase(found);
			}

			void ConnectOnce(SignalKind kind, ecs::Entity subject, CallbackRef callback) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not retain callbacks");
				}
				Context.Signals.MarkOnce(Context.Signals.Connect(kind, subject, callback));
			}

			std::string DispatchSignal(SignalKind kind, ecs::Entity subject) override {
				return FireSignal(State, kind, subject, 0);
			}

			std::string
			DispatchPointerSignal(SignalKind kind, ecs::Entity subject, float x, float y) override {
				lua_pushnumber(State, x);
				lua_pushnumber(State, y);
				return FireSignal(State, kind, subject, 2);
			}

			std::string
			DispatchInputSignal(SignalKind kind, ecs::Entity subject, const InputReport &report) override {
				PushInputObject(State, report);
				return FireSignal(State, kind, subject, 1);
			}

			std::string DispatchDragSignal(
				SignalKind kind, ecs::Entity subject, float x, float y, float dx, float dy
			) override {
				lua_pushnumber(State, x);
				lua_pushnumber(State, y);
				lua_pushnumber(State, dx);
				lua_pushnumber(State, dy);
				return FireSignal(State, kind, subject, 4);
			}

			std::string DispatchFocusLost(ecs::Entity subject, bool entered) override {
				lua_pushboolean(State, entered ? 1 : 0);
				return FireSignal(State, SignalKind::GuiFocusLost, subject, 1);
			}

			void ReturnNil() override {
				lua_pushnil(State);
				Pushed++;
			}

			void ReturnBoolean(bool value) override {
				lua_pushboolean(State, value ? 1 : 0);
				Pushed++;
			}

			void ReturnNumber(double value) override {
				lua_pushnumber(State, value);
				Pushed++;
			}

			void ReturnString(std::string_view value) override {
				// Length-carrying, so a byte string a script built keeps its
				// zeroes instead of truncating at the first one.
				//
				// **Never a null pointer, even for a length of zero.**
				// `lua_pushlstring` traps on one rather than treating it as
				// empty, and a default-constructed `string_view` is exactly that
				// - which is what an invalid `core::Name::Text()` hands back.
				lua_pushlstring(State, value.empty() ? "" : value.data(), value.size());
				Pushed++;
			}

			void ReturnTuple(std::span<const std::string_view> values) override {
				for (const std::string_view value : values)
					ReturnString(value);
			}

			void ReturnBytes(std::span<const std::byte> value) override {
				void *destination = lua_newbuffer(State, value.size());
				if (!value.empty()) {
					std::memcpy(destination, value.data(), value.size());
				}
				Pushed++;
			}

			void ReturnStrings(std::span<const std::string_view> values) override {
				lua_createtable(State, static_cast<int>(values.size()), 0);
				for (size_t index = 0; index < values.size(); index++) {
					const std::string_view text = values[index];
					lua_pushlstring(State, text.empty() ? "" : text.data(), text.size());
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnInstances(std::span<const Entity> values) override {
				PushInstances(values);
				Pushed++;
			}

			void ReturnInstanceLists(std::span<const std::span<const Entity>> lists) override {
				lua_createtable(State, static_cast<int>(lists.size()), 0);
				for (size_t index = 0; index < lists.size(); index++) {
					PushInstances(lists[index]);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnHit(const ScriptHit &hit) override {
				if (hit.Instance == ecs::NULL_ENTITY)
					lua_pushnil(State);
				else
					PushHit(hit);
				Pushed++;
			}

			void ReturnHits(std::span<const ScriptHit> hits) override {
				lua_createtable(State, static_cast<int>(hits.size()), 0);
				for (size_t index = 0; index < hits.size(); index++) {
					if (hits[index].Instance == ecs::NULL_ENTITY)
						lua_pushboolean(State, 0);
					else
						PushHit(hits[index]);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnValue(const ScriptValue &value) override {
				PushScriptValue(State, value);
				Pushed++;
			}

			void ReturnCFrame(const core::CFrame &value) override {
				*PushCFrame(State) = value;
				Pushed++;
			}

			void ReturnVector3(const core::Vector3 &value) override {
				PushVector3(State, value);
				Pushed++;
			}

			void ReturnVector2(const core::Vector2 &value) override {
				*PushVector2(State) = value;
				Pushed++;
			}

			void ReturnVector2s(std::span<const core::Vector2> values) override {
				for (const core::Vector2 &value : values)
					ReturnVector2(value);
			}

			void ReturnRay(const core::Ray &value) override {
				*PushRay(State) = value;
				Pushed++;
			}

			void ReturnEnum(Name enumName, Name member) override {
				PushEnumItem(State, enumName, member);
				Pushed++;
			}

			void ReturnEnums(Name enumName, std::span<const Name> members) override {
				lua_createtable(State, static_cast<int>(members.size()), 0);
				for (size_t index = 0; index < members.size(); index++) {
					PushEnumItem(State, enumName, members[index]);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnInputObjects(std::span<const InputReport> reports) override {
				lua_createtable(State, static_cast<int>(reports.size()), 0);
				for (size_t index = 0; index < reports.size(); index++) {
					PushInputObject(State, reports[index]);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnBoundAction(const BoundActionReport &report) override {
				PushBoundAction(report);
				Pushed++;
			}

			void ReturnBoundActions(std::span<const BoundActionReport> reports) override {
				// **Keyed by name rather than an array**, which is Roblox's shape
				// and the one a caller wants: the question this answers is "what
				// has claimed E", and the name is how anything is unbound
				// afterwards.
				lua_createtable(State, 0, static_cast<int>(reports.size()));
				for (const BoundActionReport &report : reports) {
					PushBoundAction(report);
					lua_setfield(State, -2, std::string(report.Name).c_str());
				}
				Pushed++;
			}

			void ReturnInstance(ecs::Entity value) override {
				value = InstanceForScriptRead(*Context.World, value, Execution.Client && !Execution.Server);
				if (world::IsArriving(*Context.World, value)) value = ecs::NULL_ENTITY;
				// **Nil for a null, and `PushInstanceValue` does not do that.**
				// It is the raw pusher: it makes a userdata whatever it is
				// handed, so a null entity came out as an instance handle to
				// nothing and `if player then` was true for a player who does
				// not exist. `LuauInstances.cpp` has always had a separate
				// `PushFound` for exactly this, and every Luau lookup uses it -
				// which is precisely why the first version of this line looked
				// right and was not.
				//
				// Caught by the parity case: JavaScript's `MakeJsInstance`
				// answers `JS_NULL` for a null and the two languages disagreed.
				if (value == ecs::NULL_ENTITY) {
					lua_pushnil(State);
				} else {
					PushInstanceValue(State, value);
				}
				Pushed++;
			}

			void ReturnAttribute(const AttributeValue &value) override {
				if (!PushLuauAttribute(State, value)) {
					lua_pushnil(State);
				}
				Pushed++;
			}

			void ReturnAttributes(std::span<const std::pair<Name, AttributeValue>> values) override {
				lua_newtable(State);
				for (const auto &entry : values) {
					if (!PushLuauAttribute(State, entry.second)) {
						continue;
					}
					lua_setfield(State, -2, entry.first.Text().data());
				}
				Pushed++;
			}

			void ReturnSignal(SignalKind kind, Name property) override {
				PushSignal(State, kind, Self, property);
				Pushed++;
			}

			void ReturnTween(ecs::Entity tween) override {
				PushTween(State, tween);
				Pushed++;
			}

			VirtualDeviceHandle Device() const override {
				return DeviceHandle;
			}

			VirtualDeviceHost &Devices() override {
				return Context.Devices;
			}

			void ReturnDevice(const VirtualDeviceHandle &handle) override {
				PushDeviceHandle(State, handle);
				Pushed++;
			}

			void ReturnDevices(std::span<const VirtualDeviceHandle> handles) override {
				lua_createtable(State, static_cast<int>(handles.size()), 0);
				for (size_t index = 0; index < handles.size(); index++) {
					PushDeviceHandle(State, handles[index]);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				Pushed++;
			}

			void ReturnFrozen(const ScriptValue &value) override {
				PushScriptValue(State, value);
				FreezeTables(State, lua_gettop(State));
				Pushed++;
			}

			void ReturnCallback(CallbackRef callback) override {
				PushLuauValue(State, callback);
				// `PushLuauValue` expects a call to follow, and none does.
				Context.InvocationSources.erase(State);
				Pushed++;
			}

			bool Listening(SignalKind kind, ecs::Entity subject) const override {
				return Context.Signals.Connected(kind, subject);
			}

			std::string DispatchDevice(
				SignalKind kind,
				ecs::Entity subject,
				std::span<const VirtualDeviceArgument> arguments,
				ecs::Entity alive
			) override {
				lua_rawcheckstack(State, static_cast<int>(arguments.size()) + 4);
				for (const VirtualDeviceArgument &argument : arguments) {
					if (const auto *handle = std::get_if<VirtualDeviceHandle>(&argument)) {
						PushDeviceHandle(State, *handle);
						continue;
					}
					PushScriptValue(State, std::get<ScriptValue>(argument));
					FreezeTables(State, lua_gettop(State));
				}
				return FireSignal(State, kind, subject, static_cast<int>(arguments.size()), {}, alive);
			}

			void ForgetDevice(ecs::Entity device) override {
				std::vector<CallbackRef> released;
				Context.Signals.DropSubject(device, VirtualDeviceSignals(), released);
				for (const CallbackRef reference : released)
					ReleaseLuauValue(State, reference);
			}

			void ForgetSubject(ecs::Entity subject) override {
				std::vector<CallbackRef> released;
				Context.Signals.DropSubject(subject, released);
				for (const CallbackRef reference : released) {
					ReleaseLuauValue(State, reference);
				}
			}

			void Forget(ecs::Entity instance) override {
				lua_State *state = State;
				ForgetSubtree(
					*Context.World,
					Context.Signals,
					Context.Changes,
					instance,
					[state](CallbackRef reference) { ReleaseLuauValue(state, reference); }
				);
			}

			void Await(uint64_t ticket) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not suspend");
				}
				Suspend(Context.AwaitedTickets, ticket);
			}

			void AwaitAnswer(uint64_t question) override {
				if (Context.Package != nullptr) Raise("data-script packages may not suspend");
				Suspend(Context.AwaitedAnswers, question);
			}

			void AwaitRequest(uint64_t request) override {
				Suspend(Context.AwaitedRequests, request);
			}

			void FireBindable() override {
				FireLuauBindable(State, Self);
			}

			void InvokeBindable() override {
				const int results = InvokeLuauBindable(State, Self);
				Yielded = results < 0;
				Pushed = std::max(results, 0);
			}

			void AwaitChild(uint64_t waiter) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not suspend");
				}
				// **The same suspension under a different key, which is the whole
				// of what a second resume source costs this adapter.** What
				// differs is only who comes back for the thread -
				// `PumpChildWaiters` rather than `PumpDeliveries` - and what it
				// resumes with.
				Suspend(Context.AwaitedChildren, waiter);
			}

			void AwaitEditableMesh(scene::EditableMeshGeometry geometry) override {
				if (Context.Package != nullptr) {
					// A package is one atomic boundary with no later barrier to
					// resume it, so its mesh commits before the call returns.
					const scene::EditableMeshCommit result =
						scene::ReplaceEditableMesh(*Context.World, Self, std::move(geometry));
					ReturnBoolean(
						result == scene::EditableMeshCommit::Applied ||
						result == scene::EditableMeshCommit::Unchanged
					);
					return;
				}
				RequireSuspendable(State);
				const uint64_t ticket =
					Context.EditableMeshes.Submit(*Context.World, Self, std::move(geometry));
				Suspend(Context.AwaitedEditableMeshes, ticket);
			}

			void AwaitCompute(uint64_t ticket) override {
				if (Context.Package != nullptr) {
					Raise("data-script packages may not suspend");
				}
				Suspend(Context.AwaitedComputations, ticket);
			}

			[[noreturn]] void Raise(const char *message) override {
				// `"%s"` rather than the message as the format, because a message
				// this file did not write may contain a percent and `luaL_errorL`
				// would read it as a conversion.
				luaL_errorL(State, "%s", message);
			}

		  private:
			void PushInstances(std::span<const Entity> values) {
				lua_createtable(State, static_cast<int>(values.size()), 0);
				int written = 0;
				const bool client = Execution.Client && !Execution.Server;
				for (const Entity value : values) {
					if (!InstanceVisibleToScript(*Context.World, value, client) ||
						world::IsArriving(*Context.World, value))
						continue;
					PushInstanceValue(State, value);
					lua_rawseti(State, -2, ++written);
				}
			}

			// One hit, as the table a script reads once and drops.
			void PushHit(const ScriptHit &hit) {
				lua_createtable(State, 0, 6);
				PushInstanceValue(State, hit.Instance);
				lua_setfield(State, -2, "Instance");
				PushVector3(State, hit.Position);
				lua_setfield(State, -2, "Position");
				PushVector3(State, hit.Normal);
				lua_setfield(State, -2, "Normal");
				lua_pushnumber(State, hit.Distance);
				lua_setfield(State, -2, "Distance");
				// Always present: a part nobody gave a surface reads back an empty
				// string. Luau asserts on the null pointer an empty view holds.
				lua_pushlstring(State, hit.Material.empty() ? "" : hit.Material.data(), hit.Material.size());
				lua_setfield(State, -2, "Material");
				lua_pushboolean(State, hit.StartsInside);
				lua_setfield(State, -2, "StartsInside");
			}

			// Parks the running thread until something keyed on `key` comes back
			// for it.
			//
			// **The thread is kept alive by a registry ref**, because nothing else
			// holds a suspended coroutine: the script that started it has returned
			// into this call and the barrier is what resumes it.
			//
			// **`insert_or_assign`, not `emplace`.** A resumed script that
			// suspends again does so on the same thread, and `emplace` would keep
			// the *old* reference - so the fresh one would leak and the next
			// resume would find a thread nothing was holding.
			//
			// @param waiting Which table the resume will look in.
			// @param key     What that table keys this thread on.
			void Suspend(std::unordered_map<uint64_t, lua_State *> &waiting, uint64_t key) {
				RequireSuspendable(State);
				lua_pushthread(State);
				const CallbackRef reference = RetainLuauValue(State, -1);
				lua_pop(State, 1);

				Context.Threads.insert_or_assign(State, reference);
				waiting.insert_or_assign(key, State);
				Yielded = true;
			}

			// One action's record, left on the stack.
			//
			// Roblox's fields. `title`, `description` and `image` are there once a script
			// has set them.
			void PushBoundAction(const BoundActionReport &report) {
				lua_createtable(State, 0, 4);

				lua_createtable(State, static_cast<int>(report.Claims.size()), 0);
				for (size_t index = 0; index < report.Claims.size(); index++) {
					PushEnumItem(State, report.Claims[index].Enum, report.Claims[index].Member);
					lua_rawseti(State, -2, static_cast<int>(index) + 1);
				}
				lua_setfield(State, -2, "inputTypes");

				lua_pushinteger(State, report.Priority);
				lua_setfield(State, -2, "priorityLevel");

				lua_pushinteger(State, report.StackOrder);
				lua_setfield(State, -2, "stackOrder");

				lua_pushboolean(State, report.CreateTouchButton ? 1 : 0);
				lua_setfield(State, -2, "createTouchButton");

				const auto text = [this](const char *field, std::string_view value) {
					if (value.empty()) return;
					lua_pushlstring(State, value.data(), value.size());
					lua_setfield(State, -2, field);
				};
				text("title", report.Title);
				text("description", report.Description);
				text("image", report.Image);
			}

			// Where the receiver sits, and therefore where the arguments start.
			static constexpr int RECEIVER = 1;

			int Slot(size_t index) const {
				return static_cast<int>(index) + RECEIVER + 1;
			}

			lua_State *State;
			LuauContext &Context;
			Entity Self;
			HostRole Execution;
			VirtualDeviceHandle DeviceHandle;
			int Pushed = 0;
			bool Yielded = false;
		};

		// The one bound function every neutral method is installed as.
		//
		// Upvalue 1 is the context, which is what `UpvalueContext` reads and what
		// every other bound function in this module carries. Upvalue 2 is the row.
		int NeutralLuauMethod(lua_State *state) {
			const int row = static_cast<int>(lua_tointeger(state, lua_upvalueindex(3)));
			const char *name = NeutralInstanceMethods()[static_cast<size_t>(row)].Name;
			// The name test only matters inside a read-only pass, so it waits for one.
			if (ContextOf(state).ReadOnlyDepth > 0 && !ReadOnlyMethodName(name))
				RequireWorldWritable(state, name);

			LuauCall call(state);
			if (const std::string refusal = ShardCopyRefusal(call.World(), call.Subject(), name);
				!refusal.empty())
				call.Raise(refusal.c_str());
			InstanceMethodFor(call.World(), call.Subject(), static_cast<size_t>(row)).Function(call);

			// **A yield is the return and cannot be anything else**, which is the
			// service trampoline's rule arriving here with the first instance
			// method that suspends. `WaitForChild` is the only caller; every other
			// row leaves this false, and a method that answered *and* suspended
			// would be a bug this branch hides rather than one it makes.
			if (call.Suspended()) {
				return lua_yield(state, 0);
			}
			return call.Results();
		}

		// The one bound function every neutral *service* method is installed as.
		//
		// **Upvalue 2 is the row itself rather than an index into a table**,
		// which is where this differs from the instance trampoline above and
		// from `JsCall.cpp`'s: there is one instance method table and a service
		// has one of its own, so an index would need a table to index into and
		// that table would be state. A `ServiceMethod` row lives in a
		// `static constexpr` array for the life of the program, so a light
		// userdata pointing at one is a pointer that cannot dangle.
		int NeutralLuauServiceMethod(lua_State *state) {
			const auto *row =
				static_cast<const ServiceMethod *>(lua_tolightuserdata(state, lua_upvalueindex(3)));

			if (ContextOf(state).ReadOnlyDepth > 0 && !row->ReadsOnly && !ReadOnlyMethodName(row->Name))
				RequireWorldWritable(state, row->Name);

			LuauCall call(state, LuauCall::OnService{});
			row->Function(call);

			// **A yield is the return and cannot be anything else.** `lua_yield`
			// takes the results from the stack top as it is called and hands back
			// the sentinel a C function must return, so the branch is here rather
			// than inside `Await` - which returns to a method body that then
			// returns to this line. The store services are the callers; every
			// other method leaves this false.
			if (call.Suspended()) {
				return lua_yield(state, 0);
			}
			return call.Results();
		}

		// The same for a function on a plain global, called with a dot: an empty
		// receiver takes the slot a service's own table would.
		int NeutralLuauFunction(lua_State *state) {
			lua_pushnil(state);
			lua_insert(state, 1);
			return NeutralLuauServiceMethod(state);
		}

		// The service a metamethod's second upvalue names.
		//
		// A light userdata for `NeutralLuauServiceMethod`'s reason one row up: a
		// `ServiceSurface` handed to `InstallService` has static storage duration,
		// so its address is a pointer that cannot dangle.
		const ServiceSurface &UpvalueSurface(lua_State *state) {
			return *static_cast<const ServiceSurface *>(lua_tolightuserdata(state, lua_upvalueindex(3)));
		}

		// The row one field names, or null.
		//
		// A linear walk, because the longest list is nine and a service property
		// is read by a script rather than by a loop over a scene.
		const ServiceProperty *PropertyNamed(const ServiceSurface &surface, const char *field) {
			for (const ServiceProperty &property : surface.Properties) {
				if (std::strcmp(property.Name, field) == 0) {
					return &property;
				}
			}
			return nullptr;
		}

		// Leaves the receiver and the arguments where `LuauCall` expects them.
		//
		// **The key is not an argument, and a metamethod puts it in slot two** -
		// which is where the first argument lives. Dropping it makes a getter's
		// call a zero-argument one and a setter's a one-argument one, so a
		// `ServiceProperty` reads argument **zero** the way every other neutral
		// body does rather than counting past a slot only this path has.
		//
		// **After the row is found and never before**: the string `field` points
		// into is on that slot, and removing it drops the last reference.
		void DropPropertyKey(lua_State *state) {
			lua_remove(state, 2);
		}
	}

	namespace {
		int DeviceMethod(lua_State *state) {
			const auto *row =
				static_cast<const ServiceMethod *>(lua_tolightuserdata(state, lua_upvalueindex(3)));
			if (ContextOf(state).ReadOnlyDepth > 0 && !row->ReadsOnly) RequireWorldWritable(state, row->Name);
			LuauCall call(state, LuauCall::OnDevice{});
			row->Function(call);
			return call.Results();
		}

		const ServiceProperty *DeviceProperty(const VirtualDeviceHandle &handle, const char *field) {
			for (const ServiceProperty &property : VirtualDeviceHandleProperties(handle.What)) {
				if (std::strcmp(property.Name, field) == 0) return &property;
			}
			return nullptr;
		}

		int DeviceIndex(lua_State *state) {
			const VirtualDeviceHandle handle = CheckDeviceHandle(state, 1);
			const char *field = luaL_checkstring(state, 2);
			if (const ServiceProperty *property = DeviceProperty(handle, field)) {
				DropPropertyKey(state);
				LuauCall call(state, LuauCall::OnDevice{});
				property->Get(call);
				return call.Results();
			}
			const auto kind = static_cast<size_t>(handle.What);
			lua_getfield(state, LUA_REGISTRYINDEX, DEVICE_METHOD_KEYS[kind]);
			lua_pushvalue(state, 2);
			lua_rawget(state, -2);
			if (lua_isnil(state, -1)) luaL_errorL(state, "%s has no member '%s'", DEVICE_TYPES[kind], field);
			return 1;
		}

		int DeviceNewIndex(lua_State *state) {
			const VirtualDeviceHandle handle = CheckDeviceHandle(state, 1);
			const char *field = luaL_checkstring(state, 2);
			const ServiceProperty *property = DeviceProperty(handle, field);
			if (property == nullptr || property->Set == nullptr) {
				luaL_errorL(
					state, "%s.%s cannot be assigned", DEVICE_TYPES[static_cast<size_t>(handle.What)], field
				);
			}
			DropPropertyKey(state);
			LuauCall call(state, LuauCall::OnDevice{});
			property->Set(call);
			return 0;
		}

		int DeviceToString(lua_State *state) {
			lua_pushstring(state, DEVICE_TYPES[static_cast<size_t>(CheckDeviceHandle(state, 1).What)]);
			return 1;
		}

		// Two handles to one device are equal, whether or not either may write.
		int DeviceEqual(lua_State *state) {
			lua_pushboolean(state, CheckDeviceHandle(state, 1) == CheckDeviceHandle(state, 2) ? 1 : 0);
			return 1;
		}
	}

	void OpenVirtualDeviceHandles(lua_State *state) {
		LuauContext &context = ContextOf(state);
		context.Devices.Start(*context.World);
		if (const auto *automation = context.World->Resource<scene::AutomationState>())
			context.AutomationStops = automation->Cancels();
		for (const auto kind : {VirtualDeviceHandle::Kind::Definition, VirtualDeviceHandle::Kind::Device}) {
			const auto which = static_cast<size_t>(kind);
			lua_newtable(state);
			for (const ServiceMethod &method : VirtualDeviceHandleMethods(kind)) {
				lua_pushlightuserdata(state, &context);
				lua_pushlightuserdata(state, const_cast<ServiceMethod *>(&method));
				lua_pushcclosure(state, DeviceMethod, method.Name, 2);
				lua_setfield(state, -2, method.Name);
			}
			lua_setfield(state, LUA_REGISTRYINDEX, DEVICE_METHOD_KEYS[which]);

			luaL_newmetatable(state, DEVICE_TYPES[which]);
			const auto install = [&](lua_CFunction function, const char *name) {
				lua_pushlightuserdata(state, &context);
				lua_pushcclosure(state, function, name, 1);
				lua_setfield(state, -2, name);
			};
			install(DeviceIndex, "__index");
			install(DeviceNewIndex, "__newindex");
			install(DeviceToString, "__tostring");
			install(DeviceEqual, "__eq");
			lua_pushstring(state, DEVICE_TYPES[which]);
			lua_setfield(state, -2, "__metatable");
			lua_pushstring(state, DEVICE_TYPES[which]);
			lua_setfield(state, -2, "__type");
			lua_pop(state, 1);
		}
	}

	std::string PumpLuauDevices(lua_State *state) {
		LuauCall call(state, LuauCall::InPump{});
		std::string error = PumpVirtualDevices(call);
		std::string stopped = PumpAutomation(call, ContextOf(state).AutomationStops);
		return error.empty() ? stopped : error;
	}

	void StopLuauDevices(lua_State *state, ecs::Entity script) {
		LuauCall call(state, LuauCall::InPump{});
		StopVirtualDevices(call, script);
		StopAutomation(call, script);
	}

	int LuauServiceIndex(lua_State *state) {
		const ServiceSurface &surface = UpvalueSurface(state);
		const char *field = luaL_checkstring(state, 2);

		if (const ServiceProperty *property = PropertyNamed(surface, field); property != nullptr) {
			DropPropertyKey(state);

			LuauCall call(state, LuauCall::OnService{});
			property->Get(call);
			return call.Results();
		}

		// The methods and the signals, from the shared table.
		//
		// **A userdata has no fields**, so `InstallService` stashes the table it
		// built - signals first, then methods - in the registry under
		// `MethodsKey`, and this reads it back. One key on the surface, two
		// readers, so the install and the lookup cannot name different ones.
		lua_getfield(state, LUA_REGISTRYINDEX, surface.MethodsKey);
		lua_pushvalue(state, 2);
		lua_rawget(state, -2);
		if (!lua_isnil(state, -1)) {
			return 1;
		}

		// **Raised rather than nil, which is the one place a userdata service is
		// stricter than a table one.** `__index` has to answer something for a
		// name nothing declares, and nil would make every typo silent.
		luaL_errorL(state, "%s has no member '%s'", surface.Name, field);
	}

	int LuauServiceNewIndex(lua_State *state) {
		const ServiceSurface &surface = UpvalueSurface(state);
		const char *field = luaL_checkstring(state, 2);

		// **One message for "no such member" and for "not writable"**, because
		// the two are the same fact from a script's side: this name cannot be
		// assigned. Naming the service as well as the field is what tells a
		// misspelling from a genuinely read-only property.
		RequireWorldWritable(state, field);
		const ServiceProperty *property = PropertyNamed(surface, field);
		if (property == nullptr || property->Set == nullptr) {
			luaL_errorL(state, "%s.%s is read-only", surface.Name, field);
		}

		DropPropertyKey(state);

		LuauCall call(state, LuauCall::OnService{});
		property->Set(call);
		return 0;
	}

	void InstallLuauServiceMethods(lua_State *state, std::span<const ServiceMethod> methods) {
		LuauContext &context = ContextOf(state);

		for (const ServiceMethod &method : methods) {
			// **The context as upvalue 1, on every method, without exception** -
			// `InstallService` states why, and this loop is bound by the same
			// rule because `UpvalueContext` reads index 1 either way.
			lua_pushlightuserdata(state, &context);
			lua_pushlightuserdata(state, const_cast<ServiceMethod *>(&method));
			lua_pushcclosure(state, NeutralLuauServiceMethod, method.Name, 2);
			lua_setfield(state, -2, method.Name);
		}
	}

	void OpenGltf(lua_State *state) {
		LuauContext &context = ContextOf(state);
		const std::span<const ServiceMethod> methods = GltfMethods();

		lua_createtable(state, 0, int(methods.size()));
		for (const ServiceMethod &method : methods) {
			lua_pushlightuserdata(state, &context);
			lua_pushlightuserdata(state, const_cast<ServiceMethod *>(&method));
			lua_pushcclosure(state, NeutralLuauFunction, method.Name, 2);
			lua_setfield(state, -2, method.Name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "Gltf");
	}

	void InstallLuauNeutralMethods(lua_State *state) {
		LuauContext &context = ContextOf(state);

		// Into the table `OpenInstances` built, rather than a second one: the
		// editor's vocabulary walks that registry entry, so a neutral method is
		// offered in the script editor with nothing else changing.
		lua_getfield(state, LUA_REGISTRYINDEX, "engine.instance.methods");

		int row = 0;
		for (const InstanceMethod &method : NeutralInstanceMethods()) {
			lua_pushlightuserdata(state, &context);
			lua_pushinteger(state, row++);
			lua_pushcclosure(state, NeutralLuauMethod, method.Name, 2);
			lua_setfield(state, -2, method.Name);
		}

		lua_pop(state, 1);
	}

	std::string PumpEditableMeshJobs(lua_State *state) {
		LuauContext &context = ContextOf(state);
		context.EditableMeshes.Run(*context.World);
		if (context.EditableMeshes.Completions().empty()) return {};

		// What the waiting scripts do until they wait again. A generator builds its next
		// mesh here, so this is mostly script time and not the mesh's.
		ENGINE_PROFILE_CAT("script editable mesh resumes", core::ProfileCategory::Script);
		std::string firstError;
		for (const EditableMeshJobs::Completion &completion : context.EditableMeshes.Completions()) {
			const auto waiting = context.AwaitedEditableMeshes.find(completion.Ticket);
			if (waiting == context.AwaitedEditableMeshes.end()) {
				continue;
			}

			lua_State *thread = waiting->second;
			context.AwaitedEditableMeshes.erase(waiting);
			const auto held = context.Threads.find(thread);
			if (held == context.Threads.end()) {
				continue;
			}
			const CallbackRef reference = held->second;
			context.Threads.erase(held);

			const bool accepted = completion.Result == scene::EditableMeshCommit::Applied ||
								  completion.Result == scene::EditableMeshCommit::Unchanged;
			lua_pushboolean(thread, accepted ? 1 : 0);
			const int status = lua_resume(thread, nullptr, 1);
			if (status != LUA_OK && status != LUA_YIELD) {
				std::string failure = ReportFailedThread(thread, "a resumed EditableMesh:SetGeometry failed");
				if (firstError.empty()) firstError = std::move(failure);
			}
			ReleaseLuauValue(state, reference);
		}
		context.EditableMeshes.ClearCompletions();
		FlushBindingRecords(context);
		return firstError;
	}

	std::string PumpComputeJobs(lua_State *state) {
		LuauContext &context = ContextOf(state);
		context.Computations.Poll();

		std::string firstError;
		for (const ComputeCompletion &completion : context.Computations.Completions()) {
			const auto waiting = context.AwaitedComputations.find(completion.Ticket);
			if (waiting == context.AwaitedComputations.end()) {
				continue;
			}

			lua_State *thread = waiting->second;
			context.AwaitedComputations.erase(waiting);
			const auto held = context.Threads.find(thread);
			if (held == context.Threads.end()) {
				continue;
			}
			const CallbackRef reference = held->second;
			context.Threads.erase(held);

			if (completion.Error.empty()) {
				lua_createtable(thread, static_cast<int>(completion.Values.size()), 0);
				for (size_t index = 0; index < completion.Values.size(); index++) {
					lua_pushnumber(thread, completion.Values[index]);
					lua_rawseti(thread, -2, static_cast<int>(index) + 1);
				}
			} else {
				lua_pushnil(thread);
				firstError = completion.Error;
			}
			const int status = lua_resume(thread, nullptr, 1);
			if (status != LUA_OK && status != LUA_YIELD) {
				std::string failure = ReportFailedThread(thread, "a resumed compute job failed");
				if (firstError.empty()) firstError = std::move(failure);
			}
			ReleaseLuauValue(state, reference);
		}
		context.Computations.ClearCompletions();
		return firstError;
	}
}
