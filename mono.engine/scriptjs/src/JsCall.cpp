// `ScriptCall` in JavaScript's currency.
//
// The twin of `LuauCall.cpp`, and deliberately the same shape: one adapter, two
// trampolines - one for an instance method and one for a service's - and a table
// walked at install time, so a neutral method costs a row in its own file and
// nothing here.
//
// ## The one genuinely different mechanism
//
// **A refusal has to unwind, and QuickJS has no way to unwind.** Luau raises by
// throwing out of `luaL_errorL`, so a Luau method body can read an argument and
// never check; QuickJS reports an error by *returning* `JS_EXCEPTION`, which a
// shared method body cannot do because it returns nothing.
//
// So `Raise` records the error with the context in the ordinary way and then
// throws a private type that only the trampoline below catches, which is what
// makes `[[noreturn]]` true in both languages and lets one method body be
// written against it. Nothing escapes into QuickJS: the throw and the catch are
// both in C++ frames of this file, and the C function QuickJS actually called is
// the one doing the catching.
//
// @tier L9 · shared

#include "JsBindings.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Instance.hpp>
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

#include <cmath>
#include <cstdint>
#include <limits>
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

		// What `JsCall::Raise` throws, so the trampoline can tell a refusal it
		// made from a fault it did not.
		//
		// Carries nothing: the message is already on the context, where every
		// other JavaScript error in this module puts it.
		struct JsRaised {};

		// One stored attribute as the JavaScript value it holds.
		//
		// `JS_NULL` for a type with no form here, which cannot happen for a value
		// this binding stored and can for one a future build wrote - so it is a
		// fallback rather than an assert.
		//
		// **`Name` and `Enum` land as plain strings**, matching the Luau half:
		// neither is an `EnumItem`, because an attribute carries no enum name to
		// say which set a member belongs to.
		JSValue MakeJsAttribute(JSContext *context, const AttributeValue &value) {
			switch (value.Type) {
			case ecs::PropertyType::Bool:
				return JS_NewBool(context, value.Bool);
			case ecs::PropertyType::Int32:
				return JS_NewInt32(context, value.Int32);
			case ecs::PropertyType::Int64:
				return JS_NewFloat64(context, static_cast<double>(value.Int64));
			case ecs::PropertyType::Float:
				return JS_NewFloat64(context, value.Float);
			case ecs::PropertyType::Double:
				return JS_NewFloat64(context, value.Double);
			case ecs::PropertyType::Enum:
				if (EnumMember item; ReadEnumAttribute(value.Name, item))
					return MakeJsEnumItem(context, item.Enum, item.Member);
				[[fallthrough]];
			case ecs::PropertyType::Name:
				return JS_NewString(context, value.Name.Text().data());
			case ecs::PropertyType::String:
				return JS_NewStringLen(context, value.String.data(), value.String.size());
			case ecs::PropertyType::Vector3:
				return MakeVector3(context, value.Vector3);
			case ecs::PropertyType::Color3:
				return MakeColor3(context, value.Color3);
			case ecs::PropertyType::CFrame:
				return MakeCFrame(context, value.CFrame);
			case ecs::PropertyType::Vector2:
				return MakeVector2(context, value.Vector2);
			case ecs::PropertyType::UDim:
				return MakeUDim(context, value.UDim);
			case ecs::PropertyType::UDim2:
				return MakeUDim2(context, value.UDim2);
			case ecs::PropertyType::Rect:
				return MakeRect(context, value.Rect);
			case ecs::PropertyType::NumberRange:
				return MakeNumberRange(context, value.NumberRange);
			case ecs::PropertyType::NumberSequence:
				return MakeNumberSequence(context, value.NumberSequence);
			case ecs::PropertyType::ColorSequence:
				return MakeColorSequence(context, value.ColorSequence);
			case ecs::PropertyType::Reference:
			case ecs::PropertyType::Ray:
			case ecs::PropertyType::Opaque:
				break;
			}
			return JS_NULL;
		}

		// --- device handles --------------------------------------------------

		void FreeDeviceHandle(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<VirtualDeviceHandle *>(JS_GetAnyOpaque(value, &id));
		}

		// The handle an object carries, or null for any other value.
		const VirtualDeviceHandle *DeviceHandleOf(JSContext *context, JSValueConst value) {
			for (const auto kind :
				 {VirtualDeviceHandle::Kind::Definition, VirtualDeviceHandle::Kind::Device}) {
				const JSClassID id = JsOf(context).DeviceClasses[static_cast<size_t>(kind)];
				if (const void *held = JS_GetOpaque(value, id)) {
					return static_cast<const VirtualDeviceHandle *>(held);
				}
			}
			return nullptr;
		}

		JSValue MakeDeviceHandle(JSContext *context, const VirtualDeviceHandle &handle) {
			const JSClassID id = JsOf(context).DeviceClasses[static_cast<size_t>(handle.What)];
			JSValue object = JS_NewObjectClass(context, static_cast<int>(id));
			if (!JS_IsException(object)) JS_SetOpaque(object, new VirtualDeviceHandle(handle));
			return object;
		}

		// Freezes the tables of a value, which `value` describes.
		void FreezeTables(JSContext *context, JSValueConst object, const ScriptValue &value) {
			if (value.Tag != ValueTag::Map && value.Tag != ValueTag::Array) return;
			const auto under = [&](JSValue child, const ScriptValue &described) {
				FreezeTables(context, child, described);
				JS_FreeValue(context, child);
			};
			for (size_t index = 0; index < value.Items.size(); index++) {
				under(
					JS_GetPropertyUint32(context, object, static_cast<uint32_t>(index)), value.Items[index]
				);
			}
			for (const auto &[key, entry] : value.Entries)
				under(JS_GetPropertyStr(context, object, key.c_str()), entry);
			JS_FreezeObject(context, object);
		}

		JSValue MakeFrozen(JSContext *context, const ScriptValue &value) {
			JSValue object = FromScriptValue(context, value);
			FreezeTables(context, object, value);
			return object;
		}

		// One call, on a QuickJS argument vector.
		//
		// **`this` is the receiver and `argv` starts at the first argument**,
		// which is the whole of what differs from the Luau adapter's slot
		// arithmetic - and the reason the neutral methods count from zero.
		class JsCall final : public ScriptCall {
		  public:
			JsCall(JSContext *context, JSValueConst self, int argc, JSValueConst *argv)
				: Context(context), Argv(argv), Argc(argc < 0 ? 0u : static_cast<size_t>(argc)),
				  Self(JsEntityOf(context, self)) {}

			// The same call on a service, whose receiver stands for nothing.
			//
			// **A tag rather than a flag**, matching `LuauCall::OnService`: a
			// service method's `Subject()` is `NULL_ENTITY`, and asking
			// `JsEntityOf` about a plain object would answer that anyway - the
			// tag is what says it was meant.
			struct OnService {};

			JsCall(JSContext *context, OnService, int argc, JSValueConst *argv)
				: Context(context), Argv(argv), Argc(argc < 0 ? 0u : static_cast<size_t>(argc)),
				  Self(ecs::NULL_ENTITY) {}

			// The same call on a device handle, which the trampoline has checked.
			JsCall(JSContext *context, const VirtualDeviceHandle &handle, int argc, JSValueConst *argv)
				: Context(context), Argv(argv), Argc(argc < 0 ? 0u : static_cast<size_t>(argc)),
				  Self(
					  handle.What == VirtualDeviceHandle::Kind::Device ? ecs::Entity{handle.Id}
																	   : ecs::NULL_ENTITY
				  ),
				  DeviceHandle(handle) {}

			~JsCall() override {
				// Results the trampoline never took, because something raised
				// after they were set. Empty on the ordinary path, so this costs
				// nothing.
				for (JSValue &value : Results) {
					JS_FreeValue(Context, value);
				}
			}

			// Hands the result over.
			//
			// **`undefined` for nothing, the value itself for one, and an
			// `Array` for several.** A method with more than one answer is a Luau
			// shape - `ScriptCall` states the trade at the `Return` block - and an
			// array is what a JavaScript author destructures. Nothing packs a
			// single answer, so `GetPivot()` is a `CFrame` here exactly as it is
			// there.
			JSValue Take() {
				if (Results.empty()) {
					return JS_UNDEFINED;
				}

				if (Results.size() == 1) {
					const JSValue only = Results[0];
					Results.clear();
					return only;
				}

				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < Results.size(); index++) {
					DefineJsItem(Context, array, static_cast<uint32_t>(index), Results[index]);
				}
				Results.clear();
				return array;
			}

			ecs::Store &World() override {
				return *JsOf(Context).World;
			}

			uint64_t RuntimeIdentity() const override {
				return JsOf(Context).RuntimeIdentity;
			}

			ChangeQueue &Changes() override {
				return JsOf(Context).Changes;
			}

			ActionStack &Actions() override {
				return JsOf(Context).Actions;
			}

			RenderStepBindings &RenderSteps() override {
				return JsOf(Context).RenderSteps;
			}

			uint64_t NextGuid() override {
				return JsOf(Context).NextGuid++;
			}

			const HostRole &Role() const override {
				return JsExecutionRole(Context);
			}

			bool Can(ScriptCapabilities required) const override {
				return HasCapabilities(JsOf(Context).Access, required);
			}

			const std::shared_ptr<ComputeBridge> &Compute() const override {
				return JsOf(Context).Compute;
			}

			std::shared_ptr<ProceduralEndpoint> Procedural() override {
				return JsOf(Context).Package ? nullptr : JsOf(Context).Procedural;
			}

			const std::shared_ptr<DataCaptureBridge> &DataCapture() const override {
				return JsOf(Context).DataCapture;
			}

			const std::shared_ptr<DataLifecycleBridge> &DataLifecycle() const override {
				return JsOf(Context).DataLifecycle;
			}

			WebSockets &Sockets() override {
				if (JsOf(Context).Package != nullptr) Raise("data-script packages may not open sockets");
				return JsOf(Context).Sockets;
			}

			HttpRequests &Requests() override {
				if (JsOf(Context).Package != nullptr) Raise("data-script packages may not make requests");
				if (JsOf(Context).ReadOnlyDepth > 0) Raise("a read-only callback may not make requests");
				return JsOf(Context).Requests;
			}

			ecs::Entity Source() const override {
				return JsExecutionSource(Context);
			}

			TweenTable &Tweens() override {
				return JsOf(Context).Tweens;
			}

			DebrisQueue &Debris() override {
				return JsOf(Context).Debris;
			}

			TopicSubscriptions &Subscriptions() override {
				return JsOf(Context).Subscriptions;
			}

			ChildWaiters &Waiters() override {
				return JsOf(Context).Waiters;
			}

			const TaskClock &Clock() const override {
				return JsOf(Context).Clock;
			}

			ComputeJobs &Computations() override {
				return JsOf(Context).Computations;
			}

			NodeGraphLibrary &NodeGraphs() override {
				JsContext &bound = JsOf(Context);
				if (bound.NodeGraphs == nullptr) {
					JSContext *context = Context;
					bound.NodeGraphs = std::make_unique<NodeGraphLibrary>(
						[context](CallbackRef callback) { Release(context, callback); }, bound.NodeGraphSource
					);
				}
				return *bound.NodeGraphs;
			}

			bool InvokeCallback(
				CallbackRef callback,
				std::span<const ScriptValue> arguments,
				ScriptValue &result,
				std::string &error,
				bool readOnly
			) override {
				JSValueConst function = Held(Context, callback);
				if (!JS_IsFunction(Context, function)) {
					error = "the callback is gone";
					return false;
				}
				std::vector<JSValue> values;
				values.reserve(arguments.size());
				for (const ScriptValue &argument : arguments) {
					values.push_back(FromScriptValue(Context, argument));
				}
				JsContext &bound = JsOf(Context);
				if (readOnly) {
					bound.ReadOnlyDepth++;
				}
				JSValue answer =
					InvokeJsCallback(Context, callback, static_cast<int>(values.size()), values.data());
				if (readOnly) {
					bound.ReadOnlyDepth--;
				}
				for (JSValue value : values) {
					JS_FreeValue(Context, value);
				}
				if (JS_IsException(answer)) {
					JSValue thrown = JS_GetException(Context);
					const char *text = JS_ToCString(Context, thrown);
					error = text != nullptr ? text : "the callback threw";
					JS_FreeCString(Context, text);
					JS_FreeValue(Context, thrown);
					return false;
				}
				ValueRefusal why;
				const bool read = JS_IsUndefined(answer) || ToScriptValue(Context, answer, result, 0, why);
				JS_FreeValue(Context, answer);
				if (!read) {
					error = "the callback's answer is refused: " + Describe(why);
				}
				return read;
			}

			Entity Subject() const override {
				return Self;
			}

			bool IsNil(size_t index) const override {
				return index >= Argc || JS_IsNull(Argv[index]) || JS_IsUndefined(Argv[index]);
			}

			bool IsString(size_t index) const override {
				return index < Argc && JS_IsString(Argv[index]);
			}

			size_t Arguments() const override {
				return Argc;
			}

			bool ReadEnum(size_t index, Name enumName, Name &member) override {
				return index < Argc && ReadJsEnumValue(Context, Argv[index], enumName, member);
			}

			uint32_t ReadTouch(size_t index) override {
				const auto *report = index < Argc
										 ? static_cast<const InputReport *>(
											   JS_GetOpaque(Argv[index], JsOf(Context).InputObjectClass)
										   )
										 : nullptr;
				if (report == nullptr) Raise("expected an InputObject");
				return report->Contact;
			}

			std::string AsString(size_t index) override {
				// **A string or a number and nothing else**, which is what
				// `luaL_checklstring` accepts on the other side. Letting
				// `JS_ToCString` decide would turn `AddTag({})` into the tag
				// `"[object Object]"` where Luau raises - a wrong argument
				// answered in one language and refused in the other.
				if (index >= Argc || !(JS_IsString(Argv[index]) || JS_IsNumber(Argv[index]) ||
									   IsJsTraceback(Context, Argv[index]))) {
					Raise("expected a string");
				}

				size_t length = 0;
				const char *text = JS_ToCStringLen(Context, &length, Argv[index]);
				if (text == nullptr) {
					Raise("expected a string");
				}

				std::string value(text, length);
				JS_FreeCString(Context, text);
				return value;
			}

			std::string AsBoundedString(size_t index, size_t maximum) override {
				return BoundedText(index < Argc ? Argv[index] : JS_UNDEFINED, maximum);
			}

			std::vector<std::byte> AsBytes(size_t index, size_t maximum) override {
				return BytesOf(index < Argc ? Argv[index] : JS_UNDEFINED, maximum);
			}

			double AsNumber(size_t index) override {
				// **By exact type, matching `luaL_checknumber`'s refusal of a
				// table and deliberately *not* matching its acceptance of a
				// numeric string.** `JS_ToFloat64` would take `"5"` and would
				// also take `[]` as zero, which is the class of coercion
				// `AsString` already refuses one member up.
				double value = 0.0;
				if (index >= Argc || !JS_IsNumber(Argv[index]) ||
					JS_ToFloat64(Context, &value, Argv[index]) != 0) {
					Raise("expected a number");
				}
				return value;
			}

			bool OptionalBoolean(size_t index, bool fallback) override {
				// `JS_ToBool` and not a type check, which is this language's own
				// truthiness - see the interface for why the two are allowed to
				// disagree about `0` here.
				return IsNil(index) ? fallback : JS_ToBool(Context, Argv[index]) == 1;
			}

			core::CFrame AsCFrame(size_t index) override {
				// Qualified, because this member shares the free function's name.
				const core::CFrame *frame = index < Argc ? script::AsCFrame(Context, Argv[index]) : nullptr;
				if (frame == nullptr) {
					Raise("expected a CFrame");
				}
				return *frame;
			}

			const core::TweenInfo &AsTweenInfo(size_t index) override {
				// Qualified, because this member shares the free function's name.
				const core::TweenInfo *info =
					index < Argc ? script::AsTweenInfo(Context, Argv[index]) : nullptr;
				if (info == nullptr) {
					Raise("expected a TweenInfo");
				}
				return *info;
			}

			ecs::Entity AsInstance(size_t index) override {
				// **Checked rather than taken**, unlike `JsEntityOf` on its own:
				// that answers a null entity for anything at all, so a script
				// passing a string would have been reading whatever row zero is
				// rather than being told it passed the wrong thing. The Luau side
				// has always raised here and the two must agree.
				const ecs::Entity entity = index < Argc ? JsEntityOf(Context, Argv[index]) : ecs::NULL_ENTITY;
				if (entity == ecs::NULL_ENTITY) {
					Raise("expected an Instance");
				}
				return entity;
			}

			PlacementBatch ReadPlacements(size_t index) override {
				JsContext &bound = JsOf(Context);
				std::vector<ecs::Entity> &instances = bound.PlacementInstances;
				std::vector<core::CFrame> &frames = bound.PlacementFrames;
				instances.clear();
				frames.clear();

				if (index + 1 >= Argc) {
					Raise("expected two arrays");
				}

				// **Every value fetched is freed**, which is the half of this
				// the Luau adapter has no equivalent of: `JS_GetPropertyUint32`
				// hands back a reference and QuickJS counts them, so a walk that
				// dropped one leaks a part handle per element for the life of
				// the runtime.
				const auto lengthOf = [&](JSValueConst array) {
					JSValue held = JS_GetPropertyStr(Context, array, "length");
					uint32_t length = 0;
					JS_ToUint32(Context, &length, held);
					JS_FreeValue(Context, held);
					return length;
				};

				const uint32_t count = lengthOf(Argv[index]);
				const uint32_t placed = lengthOf(Argv[index + 1]);

				instances.reserve(count);
				frames.reserve(count);

				for (uint32_t at = 0; at < count; at++) {
					JSValue item = JS_GetPropertyUint32(Context, Argv[index], at);
					const ecs::Entity instance = JsEntityOf(Context, item);
					JS_FreeValue(Context, item);
					if (instance == ecs::NULL_ENTITY) {
						Raise("expected an Instance");
					}
					instances.push_back(instance);
				}

				for (uint32_t at = 0; at < placed; at++) {
					JSValue item = JS_GetPropertyUint32(Context, Argv[index + 1], at);
					const core::CFrame *frame = script::AsCFrame(Context, item);
					const core::CFrame copied = frame == nullptr ? core::CFrame{} : *frame;
					JS_FreeValue(Context, item);
					if (frame == nullptr) {
						Raise("expected a CFrame");
					}
					frames.push_back(copied);
				}

				return {instances, frames, count == placed};
			}

			void ReadEditableMeshGeometry(size_t index, scene::EditableMeshGeometry &geometry) override {
				geometry = {};
				if (index + 1 >= Argc || !JS_IsArray(Argv[index]) || !JS_IsArray(Argv[index + 1])) {
					Raise("EditableMesh:SetGeometry expects vertex and index arrays");
				}

				const auto lengthOf = [&](JSValueConst array) {
					JSValue held = JS_GetPropertyStr(Context, array, "length");
					uint32_t length = 0;
					JS_ToUint32(Context, &length, held);
					JS_FreeValue(Context, held);
					return length;
				};
				const auto absent = [](JSValueConst value) {
					return JS_IsUndefined(value) || JS_IsNull(value);
				};

				const uint32_t vertexCount = lengthOf(Argv[index]);
				geometry.Positions.reserve(vertexCount);
				geometry.Normals.reserve(vertexCount);
				geometry.UVs.reserve(vertexCount);
				geometry.Colours.reserve(vertexCount);
				geometry.Alphas.reserve(vertexCount);

				for (uint32_t at = 0; at < vertexCount; at++) {
					JSValue vertex = JS_GetPropertyUint32(Context, Argv[index], at);
					if (!JS_IsObject(vertex)) {
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertices must be records");
					}

					JSValue value = JS_GetPropertyStr(Context, vertex, "Position");
					const core::Vector3 *position = AsVector3(Context, value);
					if (position == nullptr) {
						JS_FreeValue(Context, value);
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertex Position must be a Vector3");
					}
					geometry.Positions.push_back(*position);
					JS_FreeValue(Context, value);

					value = JS_GetPropertyStr(Context, vertex, "Normal");
					if (absent(value)) {
						geometry.Normals.push_back(core::Vector3{0.0f, 1.0f, 0.0f});
					} else if (const core::Vector3 *normal = AsVector3(Context, value); normal != nullptr) {
						geometry.Normals.push_back(*normal);
					} else {
						JS_FreeValue(Context, value);
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertex Normal must be a Vector3");
					}
					JS_FreeValue(Context, value);

					value = JS_GetPropertyStr(Context, vertex, "UV");
					if (absent(value)) {
						geometry.UVs.push_back(core::Vector2{});
					} else if (const core::Vector2 *uv = AsVector2(Context, value); uv != nullptr) {
						geometry.UVs.push_back(*uv);
					} else {
						JS_FreeValue(Context, value);
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertex UV must be a Vector2");
					}
					JS_FreeValue(Context, value);

					value = JS_GetPropertyStr(Context, vertex, "Color");
					if (absent(value)) {
						geometry.Colours.push_back(core::Color3{1.0f, 1.0f, 1.0f});
					} else if (const core::Color3 *colour = AsColor3(Context, value); colour != nullptr) {
						geometry.Colours.push_back(*colour);
					} else {
						JS_FreeValue(Context, value);
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertex Color must be a Color3");
					}
					JS_FreeValue(Context, value);

					value = JS_GetPropertyStr(Context, vertex, "Alpha");
					double alpha = 0.0;
					if (!absent(value) &&
						(!JS_IsNumber(value) || JS_ToFloat64(Context, &alpha, value) != 0)) {
						JS_FreeValue(Context, value);
						JS_FreeValue(Context, vertex);
						Raise("EditableMesh vertex Alpha must be a number");
					}
					geometry.Alphas.push_back(static_cast<float>(alpha));
					JS_FreeValue(Context, value);

					const char *skinError = ReadVertexSkin(vertex, geometry, at, vertexCount);
					JS_FreeValue(Context, vertex);
					if (skinError != nullptr) {
						Raise(skinError);
					}
				}

				const uint32_t indexCount = lengthOf(Argv[index + 1]);
				geometry.Indices.reserve(indexCount);
				for (uint32_t at = 0; at < indexCount; at++) {
					JSValue held = JS_GetPropertyUint32(Context, Argv[index + 1], at);
					double value = 0.0;
					const bool valid = JS_IsNumber(held) && JS_ToFloat64(Context, &value, held) == 0 &&
									   std::isfinite(value) && value >= 0.0 && std::floor(value) == value &&
									   value <= static_cast<double>(std::numeric_limits<uint32_t>::max());
					JS_FreeValue(Context, held);
					if (!valid) {
						Raise("EditableMesh indices must be non-negative uint32 values");
					}
					geometry.Indices.push_back(static_cast<uint32_t>(value));
				}
			}

			// Reads up to four numbers of an array property into `out`, or returns
			// a refusal. Frees everything it fetched.
			const char *ReadInfluenceArray(JSValueConst array, float *out, uint32_t &count) {
				if (!JS_IsArray(array)) return "EditableMesh vertex Joints and Weights must be arrays";
				JSValue held = JS_GetPropertyStr(Context, array, "length");
				count = 0;
				JS_ToUint32(Context, &count, held);
				JS_FreeValue(Context, held);
				if (count > 4) return "EditableMesh vertex Joints and Weights hold at most four values";
				for (uint32_t at = 0; at < count; at++) {
					JSValue item = JS_GetPropertyUint32(Context, array, at);
					double value = 0.0;
					const bool number = JS_IsNumber(item) && JS_ToFloat64(Context, &value, item) == 0;
					JS_FreeValue(Context, item);
					if (!number) return "EditableMesh vertex Joints and Weights must hold numbers";
					out[at] = static_cast<float>(value);
				}
				return nullptr;
			}

			// The optional `Joints` and `Weights` of one vertex record. Any vertex
			// with a skin gives every vertex one. Returns a refusal or null.
			const char *ReadVertexSkin(
				JSValueConst vertex, scene::EditableMeshGeometry &geometry, uint32_t at, uint32_t vertexCount
			) {
				JSValue joints = JS_GetPropertyStr(Context, vertex, "Joints");
				JSValue weights = JS_GetPropertyStr(Context, vertex, "Weights");
				const bool hasJoints = !JS_IsUndefined(joints) && !JS_IsNull(joints);
				const bool hasWeights = !JS_IsUndefined(weights) && !JS_IsNull(weights);
				const char *error = nullptr;
				float jointValues[4]{};
				float weightValues[4]{};
				uint32_t jointCount = 0;
				uint32_t weightCount = 0;
				if (hasJoints != hasWeights) {
					error = "EditableMesh vertex Joints and Weights must be given together";
				} else if (hasJoints) {
					error = ReadInfluenceArray(joints, jointValues, jointCount);
					if (error == nullptr) error = ReadInfluenceArray(weights, weightValues, weightCount);
					if (error == nullptr && jointCount != weightCount)
						error = "EditableMesh vertex Joints and Weights must be the same length";
				}
				JS_FreeValue(Context, joints);
				JS_FreeValue(Context, weights);
				if (error != nullptr || !hasJoints) return error;
				if (geometry.Joints.empty()) {
					geometry.Joints.assign(vertexCount, scene::EditableJoints{});
					geometry.Weights.assign(vertexCount, scene::EditableWeights{});
				}
				for (uint32_t slot = 0; slot < jointCount; slot++) {
					if (!(jointValues[slot] >= 0.0f) || jointValues[slot] >= 65536.0f ||
						std::floor(jointValues[slot]) != jointValues[slot])
						return "EditableMesh vertex Joints must be palette slots";
					geometry.Joints[at][slot] = static_cast<uint16_t>(jointValues[slot]);
					geometry.Weights[at][slot] = weightValues[slot];
				}
				return nullptr;
			}

			RaycastParams *AsQueryParams(size_t index) override {
				if (index >= Argc || JS_IsNull(Argv[index]) || JS_IsUndefined(Argv[index])) return nullptr;
				RaycastParams *params = AsRaycastParams(Context, Argv[index]);
				if (params == nullptr) Raise("expected a RaycastParams");
				return params;
			}

			size_t ListLength(size_t index) override {
				if (index >= Argc || !JS_IsArray(Argv[index])) Raise("expected an array");
				JSValue held = JS_GetPropertyStr(Context, Argv[index], "length");
				uint32_t count = 0;
				JS_ToUint32(Context, &count, held);
				JS_FreeValue(Context, held);
				return count;
			}

			void ReadVectors(size_t index, std::vector<core::Vector3> &out) override {
				const size_t count = ListLength(index);
				out.clear();
				out.reserve(count);
				for (size_t at = 0; at < count; at++) {
					JSValue item = JS_GetPropertyUint32(Context, Argv[index], static_cast<uint32_t>(at));
					const core::Vector3 *vector = AsVector3(Context, item);
					const bool found = vector != nullptr;
					if (found) out.push_back(*vector);
					JS_FreeValue(Context, item);
					if (!found) Raise("expected an array of Vector3 values");
				}
			}

			void ReadFrames(size_t index, std::vector<core::CFrame> &out) override {
				const size_t count = ListLength(index);
				out.clear();
				out.reserve(count);
				for (size_t at = 0; at < count; at++) {
					JSValue item = JS_GetPropertyUint32(Context, Argv[index], static_cast<uint32_t>(at));
					// Qualified, because a member shares the free function's name.
					const core::CFrame *frame = script::AsCFrame(Context, item);
					const bool found = frame != nullptr;
					if (found) out.push_back(*frame);
					JS_FreeValue(Context, item);
					if (!found) Raise("expected an array of CFrame values");
				}
			}

			void ReadInstances(size_t index, std::vector<ecs::Entity> &out) override {
				out.clear();
				if (index >= Argc || !JS_IsArray(Argv[index])) {
					Raise("expected an array of Instances");
				}
				JSValue held = JS_GetPropertyStr(Context, Argv[index], "length");
				uint32_t count = 0;
				JS_ToUint32(Context, &count, held);
				JS_FreeValue(Context, held);
				out.reserve(count);
				for (uint32_t at = 0; at < count; at++) {
					JSValue item = JS_GetPropertyUint32(Context, Argv[index], at);
					const ecs::Entity instance = JsEntityOf(Context, item);
					JS_FreeValue(Context, item);
					if (instance == ecs::NULL_ENTITY) {
						Raise("expected an Instance");
					}
					out.push_back(instance);
				}
			}

			void ReadAttribute(size_t index, AttributeValue &out) override {
				out.Type = ecs::PropertyType::Opaque;
				if (index >= Argc) {
					return;
				}

				const JSValueConst value = Argv[index];

				// The scalars by exact type, matching the Luau adapter: a
				// numeric string is a string in both languages.
				if (JS_IsBool(value)) {
					out.Type = ecs::PropertyType::Bool;
					out.Bool = JS_ToBool(Context, value) == 1;
					return;
				}
				if (JS_IsNumber(value)) {
					// **A double and not an int, even for a whole number.**
					// JavaScript has one number type; guessing at an integer
					// would make a script that incremented an attribute change
					// its own type halfway.
					out.Type = ecs::PropertyType::Double;
					JS_ToFloat64(Context, &out.Double, value);
					return;
				}
				if (JS_IsString(value) || IsJsTraceback(Context, value)) {
					size_t length = 0;
					if (const char *text = JS_ToCStringLen(Context, &length, value); text != nullptr) {
						out.Type = ecs::PropertyType::String;
						out.String.assign(text, length);
						JS_FreeCString(Context, text);
					}
					return;
				}

				// **The datatypes by class id, in the order the vocabulary was
				// added.** A class check is exact - `Vector2` and `UDim` are both
				// two floats - so the order is legibility and not correctness.
				if (const core::Vector3 *held = AsVector3(Context, value); held != nullptr) {
					out.Type = ecs::PropertyType::Vector3;
					out.Vector3 = *held;
				} else if (const core::Color3 *colour = AsColor3(Context, value); colour != nullptr) {
					out.Type = ecs::PropertyType::Color3;
					out.Color3 = *colour;
				} else if (const core::CFrame *frame = script::AsCFrame(Context, value); frame != nullptr) {
					out.Type = ecs::PropertyType::CFrame;
					out.CFrame = *frame;
				} else if (const core::Vector2 *flat = AsVector2(Context, value); flat != nullptr) {
					out.Type = ecs::PropertyType::Vector2;
					out.Vector2 = *flat;
				} else if (const core::UDim *udim = AsUDim(Context, value); udim != nullptr) {
					out.Type = ecs::PropertyType::UDim;
					out.UDim = *udim;
				} else if (const core::UDim2 *udim2 = AsUDim2(Context, value); udim2 != nullptr) {
					out.Type = ecs::PropertyType::UDim2;
					out.UDim2 = *udim2;
				} else if (const core::Rect *rect = AsRect(Context, value); rect != nullptr) {
					out.Type = ecs::PropertyType::Rect;
					out.Rect = *rect;
				} else if (const core::NumberRange *range = AsNumberRange(Context, value); range != nullptr) {
					out.Type = ecs::PropertyType::NumberRange;
					out.NumberRange = *range;
				} else if (const core::NumberSequence *curve = AsNumberSequence(Context, value);
						   curve != nullptr) {
					out.Type = ecs::PropertyType::NumberSequence;
					out.NumberSequence = *curve;
				} else if (const core::ColorSequence *ramp = AsColorSequence(Context, value);
						   ramp != nullptr) {
					out.Type = ecs::PropertyType::ColorSequence;
					out.ColorSequence = *ramp;
				} else if (EnumMember item; ReadAnyJsEnumValue(Context, value, item)) {
					out.Type = ecs::PropertyType::Enum;
					out.Name = EnumAttributeOf(item);
				}
			}

			bool ReadValue(size_t index, ScriptValue &out, CodecStatus &why) override {
				// **The shared walker and never a second one** - see the Luau
				// adapter, which says why one table rule cannot be written twice.
				if (index >= Argc) {
					why = CodecStatus::Unsupported;
					return false;
				}
				return Answer(ToScriptValue(Context, Argv[index], out, 0, Begin()), why);
			}

			bool ReadBoundedValue(size_t index, ScriptValue &out, CodecStatus &why, size_t maximum) override {
				if (index >= Argc) {
					why = CodecStatus::Unsupported;
					return false;
				}
				ValueReadBudget budget{maximum};
				if (!budget.Charge(sizeof(ScriptValue))) {
					why = CodecStatus::TooLarge;
					return false;
				}
				ScriptValue candidate;
				if (!Answer(ToScriptValue(Context, Argv[index], candidate, 0, Begin(), &budget), why))
					return false;
				out = std::move(candidate);
				return true;
			}

			bool ReadField(
				size_t index, const char *field, ScriptValue &out, CodecStatus &why, size_t maximum
			) override {
				const HeldValue held{Context, FieldOf(index, field)};
				ValueReadBudget budget{maximum};
				return Answer(ToScriptValue(Context, held.Value, out, 0, Begin(), &budget), why);
			}

			std::vector<std::byte> ReadFieldBytes(size_t index, const char *field, size_t maximum) override {
				const HeldValue held{Context, FieldOf(index, field)};
				if (JS_IsUndefined(held.Value) || JS_IsNull(held.Value)) return {};
				if (!JS_IsString(held.Value)) return BytesOf(held.Value, maximum);
				const std::string text = BoundedText(held.Value, maximum);
				const auto bytes = std::as_bytes(std::span(text));
				return {bytes.begin(), bytes.end()};
			}

			bool ReadRemoteValue(size_t index, ScriptValue &out, CodecStatus &why) override {
				ValueReadBudget budget{REMOTE_VALUE_READ_BYTES, true};
				const JSValueConst value = index < Argc ? Argv[index] : JS_UNDEFINED;
				return Answer(ToScriptValue(Context, value, out, 0, Begin(), &budget), why);
			}

			void ReadFieldNames(size_t index, std::vector<std::string> &out) override {
				if (index >= Argc || !JS_IsObject(Argv[index])) {
					Raise("expected an object of named fields");
				}

				JSPropertyEnum *properties = nullptr;
				uint32_t count = 0;
				if (JS_GetOwnPropertyNames(
						Context, &properties, &count, Argv[index], JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY
					) != 0) {
					Raise("could not read the fields of this record");
				}

				// **Copied out and every atom freed before anything else runs.**
				// `JS_GetOwnPropertyNames` hands back reference-counted atoms, and
				// the caller reads a value per name - which may raise - so a walk
				// that held them would strand one per field it had taken.
				for (uint32_t next = 0; next < count; next++) {
					if (const char *text = JS_AtomToCString(Context, properties[next].atom);
						text != nullptr) {
						out.emplace_back(text);
						JS_FreeCString(Context, text);
					}
					JS_FreeAtom(Context, properties[next].atom);
				}
				js_free(Context, properties);
			}

			bool ReadFieldProperty(
				size_t index, const std::string &field, ecs::PropertyType type, Name enumName, void *out
			) override {
				JSValue value = JS_GetPropertyStr(Context, Argv[index], field.c_str());
				const bool read = FromJsValue(Context, value, type, enumName, out);
				JS_FreeValue(Context, value);
				return read;
			}

			bool ReadProperty(size_t index, ecs::PropertyType type, Name enumName, void *out) override {
				return index < Argc && FromJsValue(Context, Argv[index], type, enumName, out);
			}

			CallbackRef RetainCallback(size_t index) override {
				if (index >= Argc || !JS_IsFunction(Context, Argv[index])) {
					Raise("expected a function");
				}
				return Retain(Context, Argv[index]);
			}

			void ReleaseCallback(CallbackRef callback) override {
				Release(Context, callback);
			}

			HostCallback RetainHostCallback(size_t index) override {
				if (index >= Argc || !JS_IsFunction(Context, Argv[index])) {
					Raise("expected a function");
				}
				JsContext &bound = JsOf(Context);
				const HostCallback callback{++bound.NextHostCallback};
				bound.HostCallbacks.emplace(callback.Id, Retain(Context, Argv[index]));
				return callback;
			}

			void ReleaseHostCallback(HostCallback callback) override {
				ReleaseJsHostCallback(Context, callback);
			}

			void ConnectOnce(SignalKind kind, ecs::Entity subject, CallbackRef callback) override {
				SignalTable &signals = JsOf(Context).Signals;
				signals.MarkOnce(signals.Connect(kind, subject, callback));
			}

			std::string DispatchSignal(SignalKind kind, ecs::Entity subject) override {
				return FireJsSignal(Context, kind, subject, 0, nullptr);
			}

			std::string
			DispatchPointerSignal(SignalKind kind, ecs::Entity subject, float x, float y) override {
				JSValue arguments[2] = {JS_NewFloat64(Context, x), JS_NewFloat64(Context, y)};
				const std::string error = FireJsSignal(Context, kind, subject, 2, arguments);
				JS_FreeValue(Context, arguments[0]);
				JS_FreeValue(Context, arguments[1]);
				return error;
			}

			std::string
			DispatchInputSignal(SignalKind kind, ecs::Entity subject, const InputReport &report) override {
				JSValue argument = MakeJsInputObject(Context, report);
				const std::string error = FireJsSignal(Context, kind, subject, 1, &argument);
				JS_FreeValue(Context, argument);
				return error;
			}

			std::string DispatchDragSignal(
				SignalKind kind, ecs::Entity subject, float x, float y, float dx, float dy
			) override {
				JSValue arguments[4] = {
					JS_NewFloat64(Context, x),
					JS_NewFloat64(Context, y),
					JS_NewFloat64(Context, dx),
					JS_NewFloat64(Context, dy),
				};
				const std::string error = FireJsSignal(Context, kind, subject, 4, arguments);
				for (JSValue &argument : arguments) {
					JS_FreeValue(Context, argument);
				}
				return error;
			}

			std::string DispatchFocusLost(ecs::Entity subject, bool entered) override {
				JSValue argument = JS_NewBool(Context, entered ? 1 : 0);
				const std::string error =
					FireJsSignal(Context, SignalKind::GuiFocusLost, subject, 1, &argument);
				JS_FreeValue(Context, argument);
				return error;
			}

			void ReturnNil() override {
				// **`null` rather than `undefined`**, matching every other
				// JavaScript instance method: `FindFirstChild` answers `null` for
				// nothing found, and a method that answered `undefined` instead
				// would make `=== null` wrong for half the surface.
				Set(JS_NULL);
			}

			void ReturnBoolean(bool value) override {
				Set(JS_NewBool(Context, value));
			}

			void ReturnNumber(double value) override {
				Set(JS_NewFloat64(Context, value));
			}

			void ReturnString(std::string_view value) override {
				Set(JS_NewStringLen(Context, value.data(), value.size()));
			}

			void ReturnTuple(std::span<const std::string_view> values) override {
				ReturnStrings(values);
			}

			void ReturnBytes(std::span<const std::byte> value) override {
				const auto *data = reinterpret_cast<const uint8_t *>(value.data());
				Set(JS_NewArrayBufferCopy(Context, value.empty() ? nullptr : data, value.size()));
			}

			void ReturnRecord(const ScriptValue &fields, std::span<const NamedBytes> buffers) override {
				JSValue record = FromScriptValue(Context, fields);
				for (const NamedBytes &buffer : buffers) {
					const auto *data = reinterpret_cast<const uint8_t *>(buffer.Bytes.data());
					DefineJsField(
						Context,
						record,
						std::string(buffer.Name).c_str(),
						JS_NewArrayBufferCopy(
							Context, buffer.Bytes.empty() ? nullptr : data, buffer.Bytes.size()
						)
					);
				}
				Set(record);
			}

			void ReturnStrings(std::span<const std::string_view> values) override {
				// **A real `Array` and not an object with numeric keys**, which
				// is what the Luau half's one-based table means here: `map`,
				// `filter` and `length` are how a JavaScript author reads a list,
				// and none of them work on a plain object.
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < values.size(); index++) {
					DefineJsItem(
						Context,
						array,
						static_cast<uint32_t>(index),
						JS_NewStringLen(Context, values[index].data(), values[index].size())
					);
				}
				Set(array);
			}

			void ReturnInstances(std::span<const Entity> values) override {
				Set(MakeInstances(values));
			}

			void ReturnInstanceLists(std::span<const std::span<const Entity>> lists) override {
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < lists.size(); index++)
					DefineJsItem(Context, array, static_cast<uint32_t>(index), MakeInstances(lists[index]));
				Set(array);
			}

			void ReturnHit(const ScriptHit &hit) override {
				Set(hit.Instance == ecs::NULL_ENTITY ? JS_NULL : MakeHit(hit));
			}

			void ReturnHits(std::span<const ScriptHit> hits) override {
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < hits.size(); index++)
					DefineJsItem(
						Context,
						array,
						static_cast<uint32_t>(index),
						hits[index].Instance == ecs::NULL_ENTITY ? JS_FALSE : MakeHit(hits[index])
					);
				Set(array);
			}

			void ReturnValue(const ScriptValue &value) override {
				Set(FromScriptValue(Context, value));
			}

			void ReturnCFrame(const core::CFrame &value) override {
				Set(MakeCFrame(Context, value));
			}

			void ReturnVector3(const core::Vector3 &value) override {
				Set(MakeVector3(Context, value));
			}

			void ReturnVector2(const core::Vector2 &value) override {
				Set(MakeVector2(Context, value));
			}

			void ReturnVector2s(std::span<const core::Vector2> values) override {
				JSValue list = JS_NewArray(Context);
				for (uint32_t index = 0; index < values.size(); index++)
					DefineJsItem(Context, list, index, MakeVector2(Context, values[index]));
				Set(list);
			}

			void ReturnRay(const core::Ray &value) override {
				Set(MakeRay(Context, value));
			}

			void ReturnEnum(Name enumName, Name member) override {
				Set(MakeJsEnumItem(Context, enumName, member));
			}

			void ReturnEnums(Name enumName, std::span<const Name> members) override {
				// **A real `Array`**, for `ReturnStrings`' reason: `map`,
				// `filter` and `length` are how a JavaScript author reads a list.
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < members.size(); index++) {
					DefineJsItem(
						Context,
						array,
						static_cast<uint32_t>(index),
						MakeJsEnumItem(Context, enumName, members[index])
					);
				}
				Set(array);
			}

			void ReturnInputObjects(std::span<const InputReport> reports) override {
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < reports.size(); index++) {
					DefineJsItem(
						Context,
						array,
						static_cast<uint32_t>(index),
						MakeJsInputObject(Context, reports[index])
					);
				}
				Set(array);
			}

			void ReturnBoundAction(const BoundActionReport &report) override {
				Set(MakeBoundAction(report));
			}

			void ReturnBoundActions(std::span<const BoundActionReport> reports) override {
				// **Keyed by name rather than an array**, which is Roblox's shape
				// and the one a caller wants: the question this answers is "what
				// has claimed E", and the name is how anything is unbound
				// afterwards.
				JSValue object = JS_NewObject(Context);
				for (const BoundActionReport &report : reports) {
					DefineJsField(Context, object, std::string(report.Name).c_str(), MakeBoundAction(report));
				}
				Set(object);
			}

			void ReturnInstance(ecs::Entity value) override {
				const auto &role = Role();
				value = InstanceForScriptRead(World(), value, role.Client && !role.Server);
				if (world::IsArriving(World(), value)) value = ecs::NULL_ENTITY;
				// Nil for a null, which this language spells `null` - see the
				// interface. `MakeJsInstance` makes the same call.
				Set(MakeJsInstance(Context, value));
			}

			void ReturnAttribute(const AttributeValue &value) override {
				Set(MakeJsAttribute(Context, value));
			}

			void ReturnAttributes(std::span<const std::pair<Name, AttributeValue>> values) override {
				JSValue object = JS_NewObject(Context);
				for (const auto &entry : values) {
					JSValue held = MakeJsAttribute(Context, entry.second);
					if (JS_IsNull(held)) {
						// A value with no form here is left out rather than
						// stored as null, so `Object.keys` and Luau's `pairs`
						// answer the same set.
						JS_FreeValue(Context, held);
						continue;
					}
					DefineJsField(Context, object, entry.first.Text().data(), held);
				}
				Set(object);
			}

			void ReturnSignal(SignalKind kind, Name property) override {
				Set(MakeJsSignal(Context, kind, Self, property));
			}

			void ReturnTween(ecs::Entity tween) override {
				Set(MakeJsTween(Context, tween));
			}

			VirtualDeviceHandle Device() const override {
				return DeviceHandle;
			}

			VirtualDeviceHost &Devices() override {
				return JsOf(Context).Devices;
			}

			void ReturnDevice(const VirtualDeviceHandle &handle) override {
				Set(MakeDeviceHandle(Context, handle));
			}

			void ReturnDevices(std::span<const VirtualDeviceHandle> handles) override {
				JSValue array = JS_NewArray(Context);
				for (size_t index = 0; index < handles.size(); index++) {
					DefineJsItem(
						Context,
						array,
						static_cast<uint32_t>(index),
						MakeDeviceHandle(Context, handles[index])
					);
				}
				Set(array);
			}

			void ReturnFrozen(const ScriptValue &value) override {
				Set(MakeFrozen(Context, value));
			}

			void ReturnCallback(CallbackRef callback) override {
				Set(JS_DupValue(Context, Held(Context, callback)));
			}

			bool Listening(SignalKind kind, ecs::Entity subject) const override {
				return JsOf(Context).Signals.Connected(kind, subject);
			}

			std::string DispatchDevice(
				SignalKind kind,
				ecs::Entity subject,
				std::span<const VirtualDeviceArgument> arguments,
				ecs::Entity alive
			) override {
				std::vector<JSValue> values;
				values.reserve(arguments.size());
				for (const VirtualDeviceArgument &argument : arguments) {
					const auto *handle = std::get_if<VirtualDeviceHandle>(&argument);
					values.push_back(
						handle != nullptr ? MakeDeviceHandle(Context, *handle)
										  : MakeFrozen(Context, std::get<ScriptValue>(argument))
					);
				}
				std::string failed = FireJsSignal(
					Context, kind, subject, static_cast<int>(values.size()), values.data(), {}, alive
				);
				for (JSValue value : values)
					JS_FreeValue(Context, value);
				return failed;
			}

			void ForgetDevice(ecs::Entity device) override {
				std::vector<CallbackRef> released;
				JsOf(Context).Signals.DropSubject(device, VirtualDeviceSignals(), released);
				for (const CallbackRef reference : released)
					Release(Context, reference);
			}

			void ForgetSubject(ecs::Entity subject) override {
				std::vector<CallbackRef> released;
				JsOf(Context).Signals.DropSubject(subject, released);
				for (const CallbackRef reference : released) {
					Release(Context, reference);
				}
			}

			void Forget(ecs::Entity instance) override {
				JsContext &bound = JsOf(Context);
				JSContext *context = Context;
				ForgetSubtree(
					*bound.World, bound.Signals, bound.Changes, instance, [context](CallbackRef reference) {
						Release(context, reference);
					}
				);
			}

			void Await(uint64_t ticket) override {
				// **A promise rather than a suspended thread**, which is the
				// language's own idiom and the whole reason `Await` exists as one
				// member: `PumpJsDeliveries` resolves it with the same three
				// values the Luau barrier resumes a coroutine with.
				Suspend(JsOf(Context).AwaitedTickets, ticket);
			}

			void AwaitAnswer(uint64_t question) override {
				JSValue promise = JS_UNDEFINED;
				const JsContext::HostAwait await = MakeJsAwait(Context, promise);
				if (JS_IsException(promise)) throw JsRaised{};
				JsOf(Context).AwaitedAnswers.insert_or_assign(question, await);
				Set(promise);
			}

			void AwaitRequest(uint64_t request) override {
				JSValue promise = JS_UNDEFINED;
				const JsContext::HostAwait await = MakeJsAwait(Context, promise);
				if (JS_IsException(promise)) throw JsRaised{};
				JsOf(Context).AwaitedRequests.insert_or_assign(request, await);
				Set(promise);
			}

			void FireBindable() override {
				if (!FireJsBindable(Context, Self, static_cast<int>(Argc), Argv)) throw JsRaised{};
			}

			void InvokeBindable() override {
				const JSValue promise = InvokeJsBindable(Context, Self, static_cast<int>(Argc), Argv);
				if (JS_IsException(promise)) throw JsRaised{};
				Set(promise);
			}

			void AwaitChild(uint64_t waiter) override {
				// **The same promise under a different key**, resolved by
				// `PumpJsChildWaiters` with one instance or `null` - which is
				// what the Luau half resumes its coroutine with, so a script
				// reads the same answer in either language and only the syntax
				// for waiting on it differs.
				Suspend(JsOf(Context).AwaitedChildren, waiter);
			}

			void AwaitEditableMesh(scene::EditableMeshGeometry geometry) override {
				JsContext &bound = JsOf(Context);
				const uint64_t ticket = bound.EditableMeshes.Submit(*bound.World, Self, std::move(geometry));
				Suspend(bound.AwaitedEditableMeshes, ticket);
			}

			void AwaitCompute(uint64_t ticket) override {
				Suspend(JsOf(Context).AwaitedComputations, ticket);
			}

			[[noreturn]] void Raise(const char *message) override {
				// The value is discarded because the exception is on the context
				// now; the trampoline turns the throw below back into
				// `JS_EXCEPTION`.
				JS_FreeValue(Context, JS_ThrowTypeError(Context, "%s", message));
				throw JsRaised{};
			}

		  private:
			// A value this call owns, let go when the scope ends however it ends.
			struct HeldValue {
				JSContext *Context;
				JSValue Value;
				~HeldValue() {
					JS_FreeValue(Context, Value);
				}
			};

			// A record's field. A getter that throws raises.
			JSValue FieldOf(size_t index, const char *field) {
				if (index >= Argc || !JS_IsObject(Argv[index])) Raise("expected an object of named fields");
				const JSValue value = JS_GetPropertyStr(Context, Argv[index], field);
				if (JS_IsException(value)) throw JsRaised{};
				return value;
			}

			// A string as UTF-8, bounded before the copy.
			std::string BoundedText(JSValueConst value, size_t maximum) {
				if (!JS_IsString(value)) Raise("expected a string");
				const JSValue size = JS_GetPropertyStr(Context, value, "length");
				int64_t characters = 0;
				const int read = JS_ToInt64(Context, &characters, size);
				JS_FreeValue(Context, size);
				if (read < 0 || characters < 0 || static_cast<uint64_t>(characters) > maximum)
					Raise("string is too large");
				size_t length = 0;
				const char *text = JS_ToCStringLen(Context, &length, value);
				if (text == nullptr) Raise("expected a string");
				if (length > maximum) {
					JS_FreeCString(Context, text);
					Raise("string is too large");
				}
				std::string copy(text, length);
				JS_FreeCString(Context, text);
				return copy;
			}

			// The bytes of an `ArrayBuffer`, or those a typed array view covers, such
			// as the `Float32Array` an author fills.
			std::vector<std::byte> BytesOf(JSValueConst value, size_t maximum) {
				size_t length = 0;
				const uint8_t *data = nullptr;
				if (JS_IsArrayBuffer(value)) {
					data = JS_GetArrayBuffer(Context, &length, value);
				} else {
					size_t offset = 0;
					size_t viewLength = 0;
					size_t element = 0;
					JSValue backing = JS_GetTypedArrayBuffer(Context, value, &offset, &viewLength, &element);
					if (JS_IsException(backing)) {
						JS_FreeValue(Context, JS_GetException(Context));
						Raise("expected an ArrayBuffer or a typed array");
					}
					size_t backingLength = 0;
					const uint8_t *base = JS_GetArrayBuffer(Context, &backingLength, backing);
					JS_FreeValue(Context, backing);
					if (base == nullptr || offset + viewLength > backingLength)
						Raise("expected an ArrayBuffer or a typed array");
					data = base + offset;
					length = viewLength;
				}
				if (data == nullptr && length != 0) Raise("expected an ArrayBuffer");
				if (length > maximum) Raise("buffer is too large");
				if (length == 0) return {};
				const auto *first = reinterpret_cast<const std::byte *>(data);
				return std::vector<std::byte>(first, first + length);
			}

			JSValue MakeInstances(std::span<const Entity> values) {
				JSValue array = JS_NewArray(Context);
				uint32_t written = 0;
				const auto &role = Role();
				const bool client = role.Client && !role.Server;
				for (const Entity value : values) {
					if (!InstanceVisibleToScript(World(), value, client) || world::IsArriving(World(), value))
						continue;
					DefineJsItem(Context, array, written++, MakeJsInstance(Context, value));
				}
				return array;
			}

			// One hit, as the object a script reads. `Material` is always a
			// string, empty for a part nobody gave a surface.
			JSValue MakeHit(const ScriptHit &hit) {
				JSValue result = JS_NewObject(Context);
				DefineJsField(Context, result, "Instance", MakeJsInstance(Context, hit.Instance));
				DefineJsField(Context, result, "Position", MakeVector3(Context, hit.Position));
				DefineJsField(Context, result, "Normal", MakeVector3(Context, hit.Normal));
				DefineJsField(Context, result, "Distance", JS_NewFloat64(Context, hit.Distance));
				DefineJsField(
					Context,
					result,
					"Material",
					JS_NewStringLen(Context, hit.Material.data(), hit.Material.size())
				);
				DefineJsField(Context, result, "StartsInside", JS_NewBool(Context, hit.StartsInside));
				JS_PreventExtensions(Context, result);
				return result;
			}

			// Hands back a promise and keeps its resolver under `key`.
			//
			// **`insert_or_assign` rather than `emplace`**, for the Luau half's
			// reason: a chained call reuses the slot and the stale resolver would
			// leak.
			//
			// @param waiting Which table the resume will look in.
			// @param key     What that table keys this promise on.
			void Suspend(std::unordered_map<uint64_t, CallbackRef> &waiting, uint64_t key) {
				JSValue settle[2];
				JSValue promise = JS_NewPromiseCapability(Context, settle);
				if (JS_IsException(promise)) {
					// The exception is already on the context. Raising here would
					// replace it with a less specific one.
					throw JsRaised{};
				}

				waiting.insert_or_assign(key, Retain(Context, settle[0]));
				JS_FreeValue(Context, settle[0]);
				JS_FreeValue(Context, settle[1]);
				Set(promise);
			}

			// One action's record as a plain object.
			//
			// Roblox's fields. `title`, `description` and `image` are there once a script
			// has set them.
			JSValue MakeBoundAction(const BoundActionReport &report) {
				JSValue record = JS_NewObject(Context);

				JSValue keys = JS_NewArray(Context);
				for (size_t index = 0; index < report.Claims.size(); index++) {
					DefineJsItem(
						Context,
						keys,
						static_cast<uint32_t>(index),
						MakeJsEnumItem(Context, report.Claims[index].Enum, report.Claims[index].Member)
					);
				}

				DefineJsField(Context, record, "inputTypes", keys);
				DefineJsField(Context, record, "priorityLevel", JS_NewInt32(Context, report.Priority));
				DefineJsField(Context, record, "stackOrder", JS_NewInt32(Context, report.StackOrder));
				DefineJsField(
					Context, record, "createTouchButton", JS_NewBool(Context, report.CreateTouchButton)
				);
				const auto text = [&](const char *field, std::string_view value) {
					if (!value.empty())
						DefineJsField(
							Context, record, field, JS_NewStringLen(Context, value.data(), value.size())
						);
				};
				text("title", report.Title);
				text("description", report.Description);
				text("image", report.Image);
				return record;
			}

			void Set(JSValue value) {
				// **Appended rather than replacing**, so a method with more than
				// one answer keeps them all - see `Take`. Every method but
				// `SoundService::GetListener` calls this once, and one value is
				// handed back unpacked.
				Results.push_back(value);
			}

			JSContext *Context;
			JSValueConst *Argv;
			size_t Argc;
			Entity Self;
			VirtualDeviceHandle DeviceHandle;
			std::vector<JSValue> Results;
		};

		// The one C function every neutral method is installed as.
		//
		// The row is the magic number, which is QuickJS's own way of sharing one
		// implementation across a list of names.
		JSValue
		NeutralJsMethod(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const char *name = NeutralInstanceMethods()[static_cast<size_t>(magic)].Name;
			if (!ReadOnlyMethodName(name) && !JsWorldWritable(context, name)) return JS_EXCEPTION;
			JsCall call(context, self, argc, argv);

			try {
				// **The receiver is checked here rather than in every method**,
				// which is where the Luau adapter checks it too - a neutral method
				// body may assume `Subject()` names a real row.
				if (call.Subject() == ecs::NULL_ENTITY) {
					call.Raise("not an instance");
				}
				const auto &role = call.Role();
				const bool client = call.World().AdoptOnly() || (role.Client && !role.Server);
				if (!client && ecs::IsClientLocalInstance(call.World(), call.Subject()))
					call.Raise("client-owned instances are private to client execution");
				if (const std::string refusal = ShardCopyRefusal(call.World(), call.Subject(), name);
					!refusal.empty())
					call.Raise(refusal.c_str());
				InstanceMethodFor(call.World(), call.Subject(), static_cast<size_t>(magic)).Function(call);
			} catch (const JsRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				// **Nothing may unwind past here.** QuickJS is C, so an exception
				// escaping this frame would unwind through frames with no landing
				// pad. A fault that is not a refusal becomes an ordinary script
				// error rather than a process that ends without a line number.
				return JS_ThrowInternalError(context, "an instance method failed");
			}

			return call.Take();
		}

		// The one C function every neutral *service* method is installed as.
		//
		// **The magic indexes `JsContext::ServiceMethods` rather than one shared
		// table**, which is where this differs from the instance trampoline
		// above: there is one instance method table and each service has a table
		// of its own, so the rows are flattened into the context as they are
		// installed. The Luau twin puts the row's address on an upvalue instead -
		// `lua_pushcclosure` takes any number of values and
		// `JS_NewCFunctionMagic` takes one integer, which is the whole of the
		// difference.
		JSValue
		NeutralJsServiceMethod(JSContext *context, JSValueConst, int argc, JSValueConst *argv, int magic) {
			const char *name = JsOf(context).ServiceMethodNames[static_cast<size_t>(magic)];
			const bool readsOnly = JsOf(context).ServiceMethodReadsOnly[static_cast<size_t>(magic)];
			if (!readsOnly && !ReadOnlyMethodName(name) && !JsWorldWritable(context, name))
				return JS_EXCEPTION;
			JsCall call(context, JsCall::OnService{}, argc, argv);

			try {
				JsOf(context).ServiceMethods[static_cast<size_t>(magic)](call);
			} catch (const JsRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				// **Nothing may unwind past here**, for the reason the instance
				// trampoline gives: QuickJS is C and the frame below this one has
				// no landing pad.
				return JS_ThrowInternalError(context, "a service method failed");
			}

			return call.Take();
		}

		// The two C functions every neutral service *property* is installed as.
		//
		// **An accessor per name, which is the whole of why a property list had
		// to exist.** The Luau half can string-compare a field inside one
		// `__index`; `JS_DefinePropertyGetSet` registers a getter and a setter
		// against one atom, so the names are needed at install time and a
		// catch-all cannot supply them. There is no `Proxy` to fall back on -
		// `JsBindings.cpp` excludes it deliberately, because a script could wrap
		// an instance and intercept the property surface.
		//
		// The magic indexes `JsContext::ServiceProperties`, exactly as the
		// service method trampoline indexes `ServiceMethods` and for its reason:
		// `JS_NewCFunctionMagic` takes one integer where `lua_pushcclosure` takes
		// an address.
		JSValue NeutralJsServiceGet(JSContext *context, JSValueConst, int, JSValueConst *, int magic) {
			const JsServiceProperty &row = JsOf(context).ServiceProperties[static_cast<size_t>(magic)];

			JsCall call(context, JsCall::OnService{}, 0, nullptr);
			try {
				row.Row->Get(call);
			} catch (const JsRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				// **Nothing may unwind past here**, for the reason the two
				// trampolines above give: QuickJS is C and the frame below this
				// one has no landing pad.
				return JS_ThrowInternalError(context, "a service property failed");
			}

			return call.Take();
		}

		JSValue
		NeutralJsServiceSet(JSContext *context, JSValueConst, int argc, JSValueConst *argv, int magic) {
			const JsServiceProperty &row = JsOf(context).ServiceProperties[static_cast<size_t>(magic)];
			if (!JsWorldWritable(context, row.Row->Name)) return JS_EXCEPTION;

			JsCall call(context, JsCall::OnService{}, argc, argv);
			try {
				// **A read-only property refuses by name rather than silently
				// dropping the write**, which is what leaving the setter
				// undefined would do in sloppy mode. The Luau half says the same
				// sentence from `LuauServiceNewIndex`.
				if (row.Row->Set == nullptr) {
					const std::string message =
						std::string(row.Service) + "." + row.Row->Name + " is read-only";
					call.Raise(message.c_str());
				}
				row.Row->Set(call);
			} catch (const JsRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				return JS_ThrowInternalError(context, "a service property failed");
			}

			return JS_UNDEFINED;
		}
	}

	namespace {
		// A member of a device handle: its kind in the high part, its row in the low one.
		constexpr int DEVICE_ROW_BITS = 8;

		template <class Rows> const auto &DeviceRow(const Rows &rows, int magic) {
			return rows[static_cast<size_t>(magic & ((1 << DEVICE_ROW_BITS) - 1))];
		}

		VirtualDeviceHandle::Kind DeviceKind(int magic) {
			return static_cast<VirtualDeviceHandle::Kind>(magic >> DEVICE_ROW_BITS);
		}

		// Runs one member on a handle of the kind it belongs to.
		JSValue RunOnDevice(
			JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic, ScriptMethod body
		) {
			const VirtualDeviceHandle *handle = DeviceHandleOf(context, self);
			if (handle == nullptr || handle->What != DeviceKind(magic)) {
				return JS_ThrowTypeError(context, "not a virtual device");
			}
			// A copy, because the body may let go of the object that holds it.
			JsCall call(context, VirtualDeviceHandle(*handle), argc, argv);
			try {
				body(call);
			} catch (const JsRaised &) {
				return JS_EXCEPTION;
			} catch (...) {
				// Nothing may unwind into QuickJS, which is C.
				return JS_ThrowInternalError(context, "a virtual device member failed");
			}
			return call.Take();
		}

		JSValue DeviceMethod(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const ServiceMethod &row = DeviceRow(VirtualDeviceHandleMethods(DeviceKind(magic)), magic);
			if (!row.ReadsOnly && !JsWorldWritable(context, row.Name)) return JS_EXCEPTION;
			return RunOnDevice(context, self, argc, argv, magic, row.Function);
		}

		JSValue DeviceGet(JSContext *context, JSValueConst self, int magic) {
			const ServiceProperty &row = DeviceRow(VirtualDeviceHandleProperties(DeviceKind(magic)), magic);
			return RunOnDevice(context, self, 0, nullptr, magic, row.Get);
		}

		JSValue DeviceSet(JSContext *context, JSValueConst self, JSValueConst value, int magic) {
			const ServiceProperty &row = DeviceRow(VirtualDeviceHandleProperties(DeviceKind(magic)), magic);
			if (row.Set == nullptr) return JS_ThrowTypeError(context, "%s cannot be assigned", row.Name);
			if (!JsWorldWritable(context, row.Name)) return JS_EXCEPTION;
			const JSValue result = RunOnDevice(context, self, 1, &value, magic, row.Set);
			if (JS_IsException(result)) return result;
			JS_FreeValue(context, result);
			return JS_UNDEFINED;
		}

		// Whether two handles name one thing. `===` compares the two objects, and
		// every return builds a fresh one.
		JSValue DeviceEquals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const VirtualDeviceHandle *left = DeviceHandleOf(context, self);
			if (left == nullptr) return JS_ThrowTypeError(context, "not a virtual device");
			const VirtualDeviceHandle *right = argc > 0 ? DeviceHandleOf(context, argv[0]) : nullptr;
			return JS_NewBool(context, right != nullptr && *left == *right);
		}
	}

	void OpenJsVirtualDeviceHandles(JSContext *context) {
		JsContext &bound = JsOf(context);
		bound.Devices.Start(*bound.World);
		if (const auto *automation = bound.World->Resource<scene::AutomationState>())
			bound.AutomationStops = automation->Cancels();
		// Static, because the runtime keeps the pointers for as long as it lives.
		static JSClassDef definitions[] = {
			{},
			{"VirtualDeviceDefinition", FreeDeviceHandle, nullptr, nullptr, nullptr},
			{"VirtualDevice", FreeDeviceHandle, nullptr, nullptr, nullptr},
		};
		JSRuntime *runtime = JS_GetRuntime(context);
		for (const auto kind : {VirtualDeviceHandle::Kind::Definition, VirtualDeviceHandle::Kind::Device}) {
			const auto which = static_cast<size_t>(kind);
			JSClassID &id = JsOf(context).DeviceClasses[which];
			JS_NewClassID(runtime, &id);
			JS_NewClass(runtime, id, &definitions[which]);

			JSValue prototype = JS_NewObject(context);
			int magic = static_cast<int>(which) << DEVICE_ROW_BITS;
			for (const ServiceMethod &method : VirtualDeviceHandleMethods(kind)) {
				JS_SetPropertyStr(
					context,
					prototype,
					method.Name,
					JS_NewCFunctionMagic(
						context, DeviceMethod, method.Name, 1, JS_CFUNC_generic_magic, magic++
					)
				);
			}
			JS_SetPropertyStr(
				context, prototype, "Equals", JS_NewCFunction(context, DeviceEquals, "Equals", 1)
			);

			magic = static_cast<int>(which) << DEVICE_ROW_BITS;
			for (const ServiceProperty &property : VirtualDeviceHandleProperties(kind)) {
				JSCFunctionType getter{};
				getter.getter_magic = DeviceGet;
				JSCFunctionType setter{};
				setter.setter_magic = DeviceSet;
				const JSAtom name = JS_NewAtom(context, property.Name);
				JS_DefinePropertyGetSet(
					context,
					prototype,
					name,
					JS_NewCFunction2(context, getter.generic, property.Name, 0, JS_CFUNC_getter_magic, magic),
					JS_NewCFunction2(context, setter.generic, property.Name, 1, JS_CFUNC_setter_magic, magic),
					JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE
				);
				JS_FreeAtom(context, name);
				magic++;
			}
			JS_SetClassProto(context, id, prototype);
		}
	}

	std::string PumpJsDevices(JSContext *context) {
		JsCall call(context, JsCall::OnService{}, 0, nullptr);
		std::string error = PumpVirtualDevices(call);
		std::string stopped = PumpAutomation(call, JsOf(context).AutomationStops);
		return error.empty() ? stopped : error;
	}

	void StopJsDevices(JSContext *context, ecs::Entity script) {
		JsCall call(context, JsCall::OnService{}, 0, nullptr);
		StopVirtualDevices(call, script);
		StopAutomation(call, script);
	}

	void InstallJsNeutralMethods(JSContext *context, JSValueConst methods) {
		int row = 0;
		for (const InstanceMethod &method : NeutralInstanceMethods()) {
			JS_SetPropertyStr(
				context,
				methods,
				method.Name,
				JS_NewCFunctionMagic(context, NeutralJsMethod, method.Name, 1, JS_CFUNC_generic_magic, row++)
			);
		}
	}

	void InstallJsServiceMethods(
		JSContext *context, JSValueConst service, std::span<const ServiceMethod> methods
	) {
		std::vector<ScriptMethod> &rows = JsOf(context).ServiceMethods;
		std::vector<const char *> &names = JsOf(context).ServiceMethodNames;

		for (const ServiceMethod &method : methods) {
			const auto row = static_cast<int>(rows.size());
			rows.push_back(method.Function);
			names.push_back(method.Name);
			JsOf(context).ServiceMethodReadsOnly.push_back(method.ReadsOnly);

			JS_SetPropertyStr(
				context,
				service,
				method.Name,
				JS_NewCFunctionMagic(
					context, NeutralJsServiceMethod, method.Name, 1, JS_CFUNC_generic_magic, row
				)
			);
		}
	}

	void InstallJsGltf(JSContext *context, JSValueConst global) {
		JSValue gltf = JS_NewObject(context);
		InstallJsServiceMethods(context, gltf, GltfMethods());
		JS_FreezeObject(context, gltf);
		JS_SetPropertyStr(context, global, "Gltf", gltf);
	}

	void InstallJsServiceProperties(
		JSContext *context,
		JSValueConst service,
		const char *name,
		std::span<const ServiceProperty> properties
	) {
		std::vector<JsServiceProperty> &rows = JsOf(context).ServiceProperties;

		for (const ServiceProperty &property : properties) {
			const auto row = static_cast<int>(rows.size());

			// The row's address rather than a copy: a `ServiceProperty` lives in
			// a `static constexpr` array for the life of the program, exactly as
			// a `ServiceMethod` does. The service's name rides along because a
			// refusal has to say which service it is refusing for.
			rows.push_back({&property, name});

			JSValue getter = JS_NewCFunctionMagic(
				context, NeutralJsServiceGet, property.Name, 0, JS_CFUNC_generic_magic, row
			);
			JSValue setter = JS_NewCFunctionMagic(
				context, NeutralJsServiceSet, property.Name, 1, JS_CFUNC_generic_magic, row
			);

			// **The object stays a plain object, unlike the Luau half's
			// userdata.** An accessor runs on every read here, so there is no
			// `GETIMPORT` to defeat and nothing to tag - which is the asymmetry
			// `ServiceSurface::Properties` describes.
			const JSAtom atom = JS_NewAtom(context, property.Name);
			JS_DefinePropertyGetSet(context, service, atom, getter, setter, JS_PROP_C_W_E);
			JS_FreeAtom(context, atom);
		}
	}

	std::string PumpJsEditableMeshJobs(JSContext *context) {
		JsContext &bound = JsOf(context);
		bound.EditableMeshes.Run(*bound.World);

		std::string firstError;
		for (const EditableMeshJobs::Completion &completion : bound.EditableMeshes.Completions()) {
			const auto waiting = bound.AwaitedEditableMeshes.find(completion.Ticket);
			if (waiting == bound.AwaitedEditableMeshes.end()) {
				continue;
			}

			const CallbackRef resolver = waiting->second;
			bound.AwaitedEditableMeshes.erase(waiting);
			const bool accepted = completion.Result == scene::EditableMeshCommit::Applied ||
								  completion.Result == scene::EditableMeshCommit::Unchanged;
			JSValue argument = JS_NewBool(context, accepted);
			JSValue result = InvokeJsCallback(context, resolver, 1, &argument);
			JS_FreeValue(context, argument);
			if (JS_IsException(result) && firstError.empty()) {
				firstError = "a resumed EditableMesh.SetGeometry failed";
				JSValue thrown = JS_GetException(context);
				if (const char *message = JS_ToCString(context, thrown); message != nullptr) {
					firstError = message;
					JS_FreeCString(context, message);
				}
				JS_FreeValue(context, thrown);
			}
			JS_FreeValue(context, result);
			Release(context, resolver);
		}
		bound.EditableMeshes.ClearCompletions();
		return firstError;
	}

	std::string PumpJsComputeJobs(JSContext *context) {
		JsContext &bound = JsOf(context);
		bound.Computations.Poll();

		std::string firstError;
		for (const ComputeCompletion &completion : bound.Computations.Completions()) {
			const auto waiting = bound.AwaitedComputations.find(completion.Ticket);
			if (waiting == bound.AwaitedComputations.end()) {
				continue;
			}
			const CallbackRef resolver = waiting->second;
			bound.AwaitedComputations.erase(waiting);

			JSValue value = JS_NULL;
			if (completion.Error.empty()) {
				value = JS_NewArray(context);
				for (size_t index = 0; index < completion.Values.size(); index++) {
					DefineJsItem(
						context,
						value,
						static_cast<uint32_t>(index),
						JS_NewFloat64(context, completion.Values[index])
					);
				}
			} else if (firstError.empty()) {
				firstError = completion.Error;
			}

			JSValue result = InvokeJsCallback(context, resolver, 1, &value);
			JS_FreeValue(context, value);
			if (JS_IsException(result) && firstError.empty()) {
				firstError = "a resumed compute job failed";
			}
			JS_FreeValue(context, result);
			Release(context, resolver);
		}
		bound.Computations.ClearCompletions();
		return firstError;
	}
}
