#include "JsBindings.hpp"

#include "JsContext.hpp"
#include "SourceMap.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/DataModel.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ShardCopies.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::script {

	// The entity an instance object stands for.
	//
	// Free rather than file-local because `JsSurface.cpp` binds `:Destroy` and
	// friends, and every one of them starts here.
	ecs::Entity JsEntityOf(JSContext *context, JSValueConst object) {
		auto &bound = JsOf(context);
		// `game` is a plain object behind the instance methods.
		if (JS_IsObject(object) && JS_IsStrictEqual(context, object, bound.Game)) return DATA_MODEL;
		void *opaque = JS_GetOpaque2(context, object, bound.InstanceClass);
		if (opaque == nullptr) {
			// The class check throws when the object is of another class.
			// Cleared: a caller asking "is this an instance" is entitled to a
			// no rather than a pending exception.
			JS_FreeValue(context, JS_GetException(context));
			return ecs::NULL_ENTITY;
		}
		// Only the builtin follows the service arriving or being replaced in a replica.
		if (JS_IsStrictEqual(context, object, bound.Workspace)) return scene::WorkspaceOf(*bound.World);
		if (JS_IsStrictEqual(context, object, bound.SoundService)) return scene::SoundServiceOf(*bound.World);
		return *static_cast<ecs::Entity *>(opaque);
	}

	namespace {
		using core::Name;
		using ecs::Entity;
		JSValue PrototypeFor(JSContext *context, ecs::ClassId id, Entity sample);
		using ecs::PropertyDescriptor;
		using ecs::PropertyType;
		using ecs::Store;

		// --- value types -----------------------------------------------------

		template <class T> JSValue MakeValue(JSContext *context, JSClassID id, const T &value) {
			JSValue object = JS_NewObjectClass(context, static_cast<int>(id));
			if (JS_IsException(object)) {
				return object;
			}
			JS_SetOpaque(object, new T(value));
			return object;
		}

		template <class T> T *ValueOf(JSContext *context, JSValueConst object, JSClassID id) {
			return static_cast<T *>(JS_GetOpaque2(context, object, id));
		}

	}

	// --- the pieces the runtime needs ---------------------------------------

	JSValue MakeVector3(JSContext *context, const core::Vector3 &value) {
		return MakeValue(context, JsOf(context).Vector3Class, value);
	}

	JSValue MakeColor3(JSContext *context, const core::Color3 &value) {
		return MakeValue(context, JsOf(context).Color3Class, value);
	}

	JSValue MakeCFrame(JSContext *context, const core::CFrame &value) {
		return MakeValue(context, JsOf(context).CFrameClass, value);
	}

	core::Vector3 *AsVector3(JSContext *context, JSValueConst value) {
		return ValueOf<core::Vector3>(context, value, JsOf(context).Vector3Class);
	}

	core::Color3 *AsColor3(JSContext *context, JSValueConst value) {
		return ValueOf<core::Color3>(context, value, JsOf(context).Color3Class);
	}

	core::CFrame *AsCFrame(JSContext *context, JSValueConst value) {
		return ValueOf<core::CFrame>(context, value, JsOf(context).CFrameClass);
	}

	// The four `gui` is authored in. `JsDatatypes.cpp` already installs all
	// four constructors and their class ids; what was missing was the pair that
	// carries a property's bytes across, which is why a `UDim2` could be built
	// in a script and not assigned to anything.
	//
	// The class id is the check, exactly as the Luau tag is: `Vector2` and
	// `UDim` are both two floats, and `JS_GetOpaque2` against the wrong id
	// returns null rather than reinterpreting the pair.

	JSValue MakeVector2(JSContext *context, const core::Vector2 &value) {
		return MakeValue(context, JsOf(context).Vector2Class, value);
	}

	JSValue MakeRay(JSContext *context, const core::Ray &value) {
		return MakeValue(context, JsOf(context).RayClass, value);
	}

	JSValue MakeUDim(JSContext *context, const core::UDim &value) {
		return MakeValue(context, JsOf(context).UDimClass, value);
	}

	JSValue MakeUDim2(JSContext *context, const core::UDim2 &value) {
		return MakeValue(context, JsOf(context).UDim2Class, value);
	}

	JSValue MakeRect(JSContext *context, const core::Rect &value) {
		return MakeValue(context, JsOf(context).RectClass, value);
	}

	core::Vector2 *AsVector2(JSContext *context, JSValueConst value) {
		return ValueOf<core::Vector2>(context, value, JsOf(context).Vector2Class);
	}

	core::UDim *AsUDim(JSContext *context, JSValueConst value) {
		return ValueOf<core::UDim>(context, value, JsOf(context).UDimClass);
	}

	core::UDim2 *AsUDim2(JSContext *context, JSValueConst value) {
		return ValueOf<core::UDim2>(context, value, JsOf(context).UDim2Class);
	}

	core::Rect *AsRect(JSContext *context, JSValueConst value) {
		return ValueOf<core::Rect>(context, value, JsOf(context).RectClass);
	}

	core::TweenInfo *AsTweenInfo(JSContext *context, JSValueConst value) {
		return ValueOf<core::TweenInfo>(context, value, JsOf(context).TweenInfoClass);
	}

	// The three `effects` is authored in, and the same gap again: `JsDatatypes.cpp`
	// has installed the constructors and the class ids since v0.6, and what was
	// missing was the pair that carries a property's bytes - which is why a
	// `NumberSequence` could be built in a script and assigned to nothing.
	//
	// **`MakeValue` allocates and copies, and here that is a 408-byte copy** where
	// every other type on this page is sixteen. Acceptable for the same reason the
	// Luau side's is: this is the path a caller reached through a *name*, once per
	// property access, and never the path a draw list walks.

	JSValue MakeNumberRange(JSContext *context, const core::NumberRange &value) {
		return MakeValue(context, JsOf(context).NumberRangeClass, value);
	}

	JSValue MakeNumberSequence(JSContext *context, const core::NumberSequence &value) {
		return MakeValue(context, JsOf(context).NumberSequenceClass, value);
	}

	JSValue MakeColorSequence(JSContext *context, const core::ColorSequence &value) {
		return MakeValue(context, JsOf(context).ColorSequenceClass, value);
	}

	core::NumberRange *AsNumberRange(JSContext *context, JSValueConst value) {
		return ValueOf<core::NumberRange>(context, value, JsOf(context).NumberRangeClass);
	}

	core::NumberSequence *AsNumberSequence(JSContext *context, JSValueConst value) {
		return ValueOf<core::NumberSequence>(context, value, JsOf(context).NumberSequenceClass);
	}

	core::ColorSequence *AsColorSequence(JSContext *context, JSValueConst value) {
		return ValueOf<core::ColorSequence>(context, value, JsOf(context).ColorSequenceClass);
	}

	namespace {
		JSValue MakeEnumItem(JSContext *context, const Name &enumName, const Name &member);
		bool ReadEnumValueImpl(JSContext *context, JSValueConst value, const Name &enumName, Name &out);

		// --- marshalling -----------------------------------------------------
		//
		// **A switch over `PropertyType` and nothing else**, exactly as the Luau
		// side is. No property is named in either file, which is what makes one
		// property declaration reach both languages.

	}

	JSValue ToJsValue(JSContext *context, PropertyType type, core::Name enumName, const void *bytes) {
		switch (type) {
		case PropertyType::Bool:
			return JS_NewBool(context, *static_cast<const bool *>(bytes));
		case PropertyType::Float:
			return JS_NewFloat64(context, *static_cast<const float *>(bytes));
		case PropertyType::Double:
			return JS_NewFloat64(context, *static_cast<const double *>(bytes));
		case PropertyType::Int32:
			return JS_NewInt32(context, *static_cast<const int32_t *>(bytes));
		case PropertyType::Int64:
			return JS_NewInt64(context, *static_cast<const int64_t *>(bytes));
		case PropertyType::Name:
			// Text, never the interned id - the number means a different
			// string in the next process.
			return static_cast<const Name *>(bytes)->IsValid()
					   ? JS_NewString(context, static_cast<const Name *>(bytes)->Text().data())
					   : JS_NULL;
		case PropertyType::String:
			// **Never reached, and refused rather than handled**, exactly as
			// the Luau side refuses it: the caller takes a `std::string`
			// down its own path before it gets here, and these `bytes` are
			// uninitialised storage. Throwing makes a future caller that
			// forgot the branch fail loudly instead of corrupting a heap.
			return JS_ThrowTypeError(context, "a string property is read through its own path");
		case PropertyType::Enum:
			// An `EnumItem`, not a string - the same value the Luau side
			// hands back, so a property declared once behaves the same in
			// both languages. The storage is an interned `Name` either way;
			// what the type buys is that a wrong member is refused.
			return MakeEnumItem(context, enumName, *static_cast<const Name *>(bytes));
		case PropertyType::Vector3:
			return MakeVector3(context, *static_cast<const core::Vector3 *>(bytes));
		case PropertyType::Color3:
			return MakeColor3(context, *static_cast<const core::Color3 *>(bytes));
		case PropertyType::CFrame:
			return MakeCFrame(context, *static_cast<const core::CFrame *>(bytes));
		case PropertyType::Vector2:
			return MakeVector2(context, *static_cast<const core::Vector2 *>(bytes));
		case PropertyType::UDim:
			return MakeUDim(context, *static_cast<const core::UDim *>(bytes));
		case PropertyType::UDim2:
			return MakeUDim2(context, *static_cast<const core::UDim2 *>(bytes));
		case PropertyType::Rect:
			return MakeRect(context, *static_cast<const core::Rect *>(bytes));
		case PropertyType::NumberRange:
			return MakeNumberRange(context, *static_cast<const core::NumberRange *>(bytes));
		case PropertyType::NumberSequence:
			return MakeNumberSequence(context, *static_cast<const core::NumberSequence *>(bytes));
		case PropertyType::ColorSequence:
			return MakeColorSequence(context, *static_cast<const core::ColorSequence *>(bytes));
		case PropertyType::Ray:
			return MakeDataValue(context, *static_cast<const core::Ray *>(bytes));
		case PropertyType::Reference: {
			// **Null, and it means nil rather than "a root".** This handed
			// back `workspace` before v0.7, because `workspace` *was* the
			// world and a root therefore belonged to it. `workspace` is now
			// the `Workspace` instance, so having no parent is an ordinary
			// state a script can produce and read back - and an instance in
			// that state is drawn by nothing and listed by nothing. The Luau
			// side says the same thing in `PushValue`; one property
			// declaration, two languages, one answer.
			const Entity referenced = *static_cast<const Entity *>(bytes);
			if (referenced == ecs::NULL_ENTITY) {
				return JS_NULL;
			}

			// **The stored object for the Workspace and SoundService, not a fresh
			// one.**
			// `MakeJsInstance` mints a new JS object per call, and
			// JavaScript's `===` is object identity with no `__eq` to
			// override - so `part.Parent === workspace` would be false for
			// the one comparison every script makes. Luau has no such
			// problem: its `Instance` metatable carries `__eq` and compares
			// entities.
			//
			// Narrow on purpose. This does not give instances identity in
			// general - `child.Parent === model` is still false - and
			// pretending otherwise would need every live instance interned
			// in the context. What it does is keep the one object a script
			// is handed as a global comparable with itself.
			if (JsContext &bound = JsOf(context); referenced == JsEntityOf(context, bound.Workspace)) {
				return JS_DupValue(context, bound.Workspace);
			} else if (referenced == scene::SoundServiceOf(*bound.World)) {
				return JS_DupValue(context, bound.SoundService);
			}
			return MakeJsInstance(context, referenced);
		}
		case PropertyType::Opaque:
			break;
		}
		// **The type rather than the property's name**, because the second
		// caller has no property: an ECS component field carries exactly these
		// values and is not one.
		return JS_ThrowTypeError(context, "a %s has no script representation", ecs::Describe(type));
	}

	bool
	FromJsValue(JSContext *context, JSValueConst value, PropertyType type, core::Name enumName, void *out) {
		switch (type) {
		case PropertyType::Bool:
			*static_cast<bool *>(out) = JS_ToBool(context, value) == 1;
			return true;
		case PropertyType::Float: {
			double number = 0.0;
			if (JS_ToFloat64(context, &number, value) != 0) {
				return false;
			}
			*static_cast<float *>(out) = static_cast<float>(number);
			return true;
		}
		case PropertyType::Double:
			return JS_ToFloat64(context, static_cast<double *>(out), value) == 0;
		case PropertyType::Int32:
			return JS_ToInt32(context, static_cast<int32_t *>(out), value) == 0;
		case PropertyType::Int64:
			return JS_ToInt64(context, static_cast<int64_t *>(out), value) == 0;
		case PropertyType::String:
			// Refused here for `ToJs`'s reason; the caller's own branch is
			// what actually serves this type.
			return false;
		case PropertyType::Name: {
			// Null resets an optional interned name. Luau accepts nil at the same
			// boundary, so a value read as absent can be written back unchanged.
			if (JS_IsNull(value) || JS_IsUndefined(value)) {
				*static_cast<Name *>(out) = Name{};
				return true;
			}
			const char *text = JS_ToCString(context, value);
			if (text == nullptr) {
				return false;
			}
			*static_cast<Name *>(out) = Name(text);
			JS_FreeCString(context, text);
			return true;
		}
		case PropertyType::Enum:
			// A string is accepted as well as an `EnumItem`, because
			// `part.AlphaMode = "Transparency"` is what a migrating script
			// already contains. A member of the *wrong* enum is refused,
			// which is the error a bare string could never have caught.
			return ReadEnumValueImpl(context, value, enumName, *static_cast<Name *>(out));
		case PropertyType::Vector3: {
			const core::Vector3 *vector = AsVector3(context, value);
			if (vector == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = *vector;
			return true;
		}
		case PropertyType::Color3: {
			const core::Color3 *colour = AsColor3(context, value);
			if (colour == nullptr) {
				return false;
			}
			*static_cast<core::Color3 *>(out) = *colour;
			return true;
		}
		case PropertyType::CFrame: {
			const core::CFrame *frame = AsCFrame(context, value);
			if (frame == nullptr) {
				return false;
			}
			*static_cast<core::CFrame *>(out) = *frame;
			return true;
		}
		case PropertyType::Vector2: {
			const core::Vector2 *vector = AsVector2(context, value);
			if (vector == nullptr) {
				return false;
			}
			*static_cast<core::Vector2 *>(out) = *vector;
			return true;
		}
		case PropertyType::UDim: {
			const core::UDim *length = AsUDim(context, value);
			if (length == nullptr) {
				return false;
			}
			*static_cast<core::UDim *>(out) = *length;
			return true;
		}
		case PropertyType::UDim2: {
			const core::UDim2 *size = AsUDim2(context, value);
			if (size == nullptr) {
				return false;
			}
			*static_cast<core::UDim2 *>(out) = *size;
			return true;
		}
		case PropertyType::Rect: {
			const core::Rect *rect = AsRect(context, value);
			if (rect == nullptr) {
				return false;
			}
			*static_cast<core::Rect *>(out) = *rect;
			return true;
		}
		case PropertyType::NumberRange: {
			const core::NumberRange *range = AsNumberRange(context, value);
			if (range == nullptr) {
				return false;
			}
			*static_cast<core::NumberRange *>(out) = *range;
			return true;
		}
		case PropertyType::NumberSequence: {
			const core::NumberSequence *curve = AsNumberSequence(context, value);
			if (curve == nullptr) {
				return false;
			}
			*static_cast<core::NumberSequence *>(out) = *curve;
			return true;
		}
		case PropertyType::ColorSequence: {
			const core::ColorSequence *gradient = AsColorSequence(context, value);
			if (gradient == nullptr) {
				return false;
			}
			*static_cast<core::ColorSequence *>(out) = *gradient;
			return true;
		}
		case PropertyType::Ray: {
			ScriptValue read;
			const core::Ray *ray = ReadDataValue(context, value, read) ? read.As<core::Ray>() : nullptr;
			if (ray == nullptr) return false;
			*static_cast<core::Ray *>(out) = *ray;
			return true;
		}
		case PropertyType::Reference: {
			// An instance arrives as its object; `null` detaches, which is
			// what Roblox's `Parent = nil` means. The builtin resolves the current
			// service through the same instance conversion used by methods.
			if (JS_IsNull(value) || JS_IsUndefined(value)) {
				*static_cast<Entity *>(out) = ecs::NULL_ENTITY;
				return true;
			}

			const Entity named = JsEntityOf(context, value);
			if (named != DATA_MODEL &&
				JS_GetOpaque2(context, value, JsOf(context).InstanceClass) == nullptr) {
				return false;
			}
			*static_cast<Entity *>(out) = named;
			return true;
		}
		case PropertyType::Opaque:
			break;
		}
		return false;
	}

	namespace {

		// --- instances -------------------------------------------------------

		// QuickJS stores callback magic as uint16_t and promotes it to int.
		// Reserve its maximum for ordinals that require the original name lookup.
		constexpr int UNBOUND_PROPERTY = std::numeric_limits<uint16_t>::max();

		// False with a pending exception when this runtime was not granted what a
		// property needs.
		bool JsPropertyAccess(JSContext *context, const PropertyDescriptor &property) {
			const ScriptCapabilities needed = PropertyCapabilities(property);
			if (HasCapabilities(JsOf(context).Access, needed)) return true;
			const std::string_view capability = CapabilityName(needed);
			JS_ThrowTypeError(
				context,
				"'%s' requires the '%.*s' script capability",
				property.Name.Text().data(),
				static_cast<int>(capability.size()),
				capability.data()
			);
			return false;
		}

		// A prototype's ordinal is only a hint: late declarations can move it,
		// and an accessor can be borrowed by an instance of another class.
		const PropertyDescriptor *
		BoundProperty(const Store &store, Entity instance, const char *name, int ordinal) {
			if (ordinal >= 0 && ordinal < UNBOUND_PROPERTY) {
				const auto index = static_cast<size_t>(ordinal);
				const auto properties = store.PropertiesOf(instance);
				if (index < properties.size() && properties[index].Spelling == name) {
					return properties[index].Scriptable ? &properties[index] : nullptr;
				}
			}
			return ScriptableProperty(store, instance, name);
		}

		// Each accessor keeps the original JS name and a bounded ordinal hint.
		// The descriptor always comes from the current receiver's merged schema.
		JSValue PropertyGet(
			JSContext *context, JSValueConst self, int, JSValueConst *, int ordinal, JSValueConst *data
		) {
			JsContext &bound = JsOf(context);
			const Entity instance = JsEntityOf(context, self);
			if (instance == ecs::NULL_ENTITY) {
				return JS_ThrowTypeError(context, "not an instance");
			}

			// A destroyed instance has a nil parent for good, and keeps its
			// name until its removal is delivered. See `DepartedInstances`.
			if (!bound.World->Alive(instance)) {
				const char *field = JS_ToCString(context, data[0]);
				const std::string_view wanted = field != nullptr ? field : "";
				JSValue answer = JS_UNDEFINED;
				if (wanted == "Parent") {
					answer = JS_NULL;
				} else if (const DepartedInstance *departed = bound.Departed.Find(instance);
						   departed != nullptr && wanted == "Name") {
					const std::string_view text = departed->Name.Text();
					answer = JS_NewStringLen(context, text.data(), text.size());
				}
				JS_FreeCString(context, field);
				if (!JS_IsUndefined(answer)) return answer;
			}

			const char *name = JS_ToCString(context, data[0]);
			// Null at the memory cap.
			if (name == nullptr) return JS_EXCEPTION;
			const PropertyDescriptor *property = BoundProperty(*bound.World, instance, name, ordinal);
			JS_FreeCString(context, name);
			const auto &execution = JsExecutionRole(context);
			const bool client = execution.Client && !execution.Server;

			if (property == nullptr) {
				return JS_ThrowTypeError(context, "no such property");
			}

			if (!JsPropertyAccess(context, *property)) return JS_EXCEPTION;

			// **The one type that cannot ride the shared byte buffer**, and the
			// Luau side takes the same exception for the same reason: a
			// `PropertyType::String` getter *assigns* into its destination, and
			// assigning a `std::string` into uninitialised bytes is undefined
			// behaviour rather than a fast path. So it gets a real object.
			if (property->Type == PropertyType::String) {
				std::string text;
				if (!ReadInstanceProperty(*bound.World, instance, *property, &text, sizeof(text), client)) {
					return JS_ThrowTypeError(context, "could not read '%s'", property->Name.Text().data());
				}
				return JS_NewStringLen(context, text.data(), text.size());
			}

			alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
			if (property->Size > sizeof(bytes) ||
				!ReadInstanceProperty(*bound.World, instance, *property, bytes, property->Size, client)) {
				return JS_ThrowTypeError(context, "could not read '%s'", property->Name.Text().data());
			}
			return ToJsValue(context, property->Type, property->EnumName, bytes);
		}

		JSValue PropertySet(
			JSContext *context,
			JSValueConst self,
			int argc,
			JSValueConst *argv,
			int ordinal,
			JSValueConst *data
		) {
			if (!JsWorldWritable(context, "property assignment")) return JS_EXCEPTION;
			JsContext &bound = JsOf(context);
			const Entity instance = JsEntityOf(context, self);
			if (instance == ecs::NULL_ENTITY || argc < 1) {
				return JS_ThrowTypeError(context, "not an instance");
			}

			const char *name = JS_ToCString(context, data[0]);
			// Nothing is left of a destroyed instance to change, so a late write
			// is dropped. Putting it back in the tree is refused. The Luau half
			// says why.
			if (!bound.World->Alive(instance)) {
				const bool parent = name != nullptr && std::string_view(name) == "Parent";
				JS_FreeCString(context, name);
				if (!parent || JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])) return JS_UNDEFINED;
				return JS_ThrowTypeError(context, "a destroyed instance cannot be given a Parent");
			}
			// Null at the memory cap.
			if (name == nullptr) return JS_EXCEPTION;
			const PropertyDescriptor *property = BoundProperty(*bound.World, instance, name, ordinal);
			JS_FreeCString(context, name);

			if (property == nullptr) {
				return JS_ThrowTypeError(context, "no such property");
			}
			if (!property->Writable) {
				return JS_ThrowTypeError(context, "'%s' is read-only", property->Name.Text().data());
			}
			if (!JsPropertyAccess(context, *property)) return JS_EXCEPTION;
			if (const std::string refusal = ShardCopyRefusal(*bound.World, instance); !refusal.empty())
				return JS_ThrowTypeError(context, "%s", refusal.c_str());

			// The write half of the same exception - see the getter above.
			if (property->Type == PropertyType::String) {
				size_t length = 0;
				const char *text = JS_ToCStringLen(context, &length, argv[0]);
				if (text == nullptr) {
					return JS_ThrowTypeError(
						context, "'%s' cannot take that value", property->Name.Text().data()
					);
				}

				const std::string value(text, length);
				JS_FreeCString(context, text);

				const HostRole &execution = JsExecutionRole(context);
				if (!WriteInstanceProperty(
						*bound.World,
						instance,
						*property,
						&value,
						sizeof(value),
						execution.Client && !execution.Server
					)) {
					return JS_ThrowTypeError(context, "could not set '%s'", property->Name.Text().data());
				}
				return JS_UNDEFINED;
			}

			alignas(16) unsigned char bytes[WIDEST_PROPERTY] = {};
			if (property->Size > sizeof(bytes) ||
				!FromJsValue(context, argv[0], property->Type, property->EnumName, bytes)) {
				return JS_ThrowTypeError(
					context, "'%s' cannot take that value", property->Name.Text().data()
				);
			}

			// Refused loudly. A replica rejecting the write is the case that
			// matters: a script author cannot tell "rejected" from "applied and
			// overwritten by the next delta" without being told.
			const HostRole &execution = JsExecutionRole(context);
			if (!WriteInstanceProperty(
					*bound.World,
					instance,
					*property,
					bytes,
					property->Size,
					execution.Client && !execution.Server
				)) {
				return JS_ThrowTypeError(context, "could not set '%s'", property->Name.Text().data());
			}
			return JS_UNDEFINED;
		}

		// `Source`, the program text: PluginSecurity, as in Roblox.
		JSValue SourceGet(JSContext *context, JSValueConst self, int, JSValueConst *) {
			JsContext &bound = JsOf(context);
			if (!HasCapabilities(bound.Access, ScriptCapabilities::PluginHost)) {
				return JS_ThrowTypeError(context, "%s", SOURCE_NEEDS_PLUGIN);
			}
			std::string text;
			std::string error;
			if (!ReadScriptSourceText(*bound.World, JsEntityOf(context, self), text, error)) {
				return JS_ThrowTypeError(context, "%s", error.c_str());
			}
			return JS_NewStringLen(context, text.data(), text.size());
		}

		JSValue SourceSet(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			if (!HasCapabilities(bound.Access, ScriptCapabilities::PluginHost)) {
				return JS_ThrowTypeError(context, "%s", SOURCE_NEEDS_PLUGIN);
			}
			size_t length = 0;
			const char *text = argc > 0 ? JS_ToCStringLen(context, &length, argv[0]) : nullptr;
			if (text == nullptr) return JS_ThrowTypeError(context, "Source takes a string");
			const std::string value(text, length);
			JS_FreeCString(context, text);
			std::string error;
			if (!WriteScriptSourceText(*bound.World, JsEntityOf(context, self), value, error)) {
				return JS_ThrowTypeError(context, "%s", error.c_str());
			}
			return JS_UNDEFINED;
		}

		// The prototype for one ECS class, built once and cached.
		JSValue PrototypeFor(JSContext *context, ecs::ClassId id, Entity sample) {
			JsContext &bound = JsOf(context);

			const auto cached = bound.Prototypes.find(id.Index);
			if (cached != bound.Prototypes.end()) {
				return JS_DupValue(context, cached->second);
			}

			// **Behind the shared method prototype**, so `part.Destroy()`
			// resolves up the chain rather than being copied onto every class.
			// Installed by `OpenJsSurface`, which runs after this file's own
			// `Open` - so a prototype built before it falls back to a plain
			// object rather than failing.
			JSValue global = JS_GetGlobalObject(context);
			JSValue methods = JS_GetPropertyStr(context, global, "__instanceMethods");
			JS_FreeValue(context, global);

			JSValue proto =
				JS_IsObject(methods) ? JS_NewObjectProto(context, methods) : JS_NewObject(context);
			JS_FreeValue(context, methods);
			if (bound.World->IsA(sample, ecs::Classes::Find(Name("RemoteEvent"))))
				InstallJsRemoteEventMembers(context, proto);
			InstallJsCallbackMembers(context, proto, sample);
			if (bound.World->IsA(sample, ecs::Classes::Find(Name("VideoFrame"))))
				InstallJsVideoFrameMembers(context, proto);
			if (bound.World->IsA(sample, ecs::Classes::Find(Name("Sound"))))
				InstallJsSoundMembers(context, proto);
			InstallJsWebSocketMembers(context, proto, sample);

			const auto properties = sample == ecs::NULL_ENTITY && id.IsValid()
										? ecs::Classes::Describe(id).Properties
										: bound.World->PropertiesOf(sample);
			for (size_t index = 0; index < properties.size(); index++) {
				const PropertyDescriptor &property = properties[index];
				if (!property.Scriptable) continue;
				JSValue name = JS_NewString(context, property.Name.Text().data());
				const int ordinal = index < static_cast<size_t>(UNBOUND_PROPERTY) ? static_cast<int>(index)
																				  : UNBOUND_PROPERTY;
				JSValue getter = JS_NewCFunctionData(context, PropertyGet, 0, ordinal, 1, &name);
				JSValue setter = JS_NewCFunctionData(context, PropertySet, 1, ordinal, 1, &name);

				const JSAtom atom = JS_NewAtom(context, property.Name.Text().data());
				JS_DefinePropertyGetSet(context, proto, atom, getter, setter, JS_PROP_C_W_E);
				JS_FreeAtom(context, atom);
				JS_FreeValue(context, name);
			}

			if (const ecs::ClassId container = ecs::Classes::Find(Name("LuaSourceContainer"));
				container.IsValid() && id.IsValid() && ecs::Classes::IsA(id, container)) {
				const JSAtom atom = JS_NewAtom(context, "Source");
				JS_DefinePropertyGetSet(
					context,
					proto,
					atom,
					JS_NewCFunction(context, SourceGet, "Source", 0),
					JS_NewCFunction(context, SourceSet, "Source", 1),
					JS_PROP_C_W_E
				);
				JS_FreeAtom(context, atom);
			}

			InstallJsHostMembers(context, proto, id);

			bound.Prototypes.emplace(id.Index, JS_DupValue(context, proto));
			bound.Owned.push_back(JS_DupValue(context, proto));
			return proto;
		}

		// --- enums -----------------------------------------------------------
		//
		// **`Enum` is a getter on the global rather than a table built at
		// open.** A game registers its own materials at load time, so a table
		// snapshotted when the VM opened would have missed every one of them -
		// and the Luau side solves this with an `__index` metamethod, which
		// JavaScript has no equivalent of without `Proxy`. `Proxy` is
		// deliberately excluded (a script could wrap an instance and intercept
		// the property surface), so a getter that rebuilds from the registry is
		// what remains. It costs a walk of the enum table per access to `Enum`,
		// which is a setup-time operation.

		// One member of one enum: two interned names and nothing else.
		//
		// No `Value`, exactly as the Luau side has none: **the number is not the
		// format**, and an author who reads one will eventually write it into a
		// save file.
		struct EnumItemPayload {
			Name Enum;
			Name Member;
		};

		// Which `EnumItemGet` row a `magic` value stands for.
		enum class EnumItemField { Name, EnumType };

		JSValue EnumItemGet(JSContext *context, JSValueConst self, int magic) {
			const auto *item =
				static_cast<EnumItemPayload *>(JS_GetOpaque2(context, self, JsOf(context).EnumItemClass));
			if (item == nullptr) {
				return JS_ThrowTypeError(context, "not an EnumItem");
			}
			return JS_NewString(
				context,
				(static_cast<EnumItemField>(magic) == EnumItemField::Name ? item->Member : item->Enum)
					.Text()
					.data()
			);
		}

		JSValue EnumItemToString(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const auto *item =
				static_cast<EnumItemPayload *>(JS_GetOpaque2(context, self, JsOf(context).EnumItemClass));
			if (item == nullptr) {
				return JS_ThrowTypeError(context, "not an EnumItem");
			}

			const std::string text =
				std::string("Enum.") + item->Enum.Text().data() + "." + item->Member.Text().data();
			return JS_NewString(context, text.c_str());
		}

		// `a.Equals(b)`, the spelling every other datatype has. Each member is
		// one object per runtime, so `===` answers the same.
		JSValue EnumItemEquals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const auto *left =
				static_cast<EnumItemPayload *>(JS_GetOpaque2(context, self, bound.EnumItemClass));
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "Equals needs an EnumItem");
			}

			const auto *right =
				static_cast<EnumItemPayload *>(JS_GetOpaque2(context, argv[0], bound.EnumItemClass));
			if (right == nullptr) {
				JS_FreeValue(context, JS_GetException(context));
				return JS_NewBool(context, 0);
			}
			return JS_NewBool(context, left->Enum == right->Enum && left->Member == right->Member);
		}

		JSValue MakeEnumItem(JSContext *context, const Name &enumName, const Name &member) {
			JsContext &bound = JsOf(context);
			const uint64_t key = (static_cast<uint64_t>(enumName.Id()) << 32) | member.Id();
			if (const auto held = bound.EnumItems.find(key); held != bound.EnumItems.end())
				return JS_DupValue(context, held->second);

			JSValue object = JS_NewObjectClass(context, static_cast<int>(bound.EnumItemClass));
			if (JS_IsException(object)) {
				return object;
			}

			JS_SetOpaque(object, new EnumItemPayload{enumName, member});
			JS_PreventExtensions(context, object);
			bound.EnumItems.emplace(key, JS_DupValue(context, object));
			return object;
		}

		bool ReadEnumValueImpl(JSContext *context, JSValueConst value, const Name &enumName, Name &out) {
			JsContext &bound = JsOf(context);

			if (auto *item =
					static_cast<EnumItemPayload *>(JS_GetOpaque2(context, value, bound.EnumItemClass));
				item != nullptr) {
				if (item->Enum != enumName) {
					return false;
				}
				out = item->Member;
				return true;
			}

			// The class check above throws when the object is of another class.
			// Cleared, because a bare string is a legitimate second form rather
			// than a failure.
			JS_FreeValue(context, JS_GetException(context));

			// A number is not a member name, and `JS_ToCString` would spell it as one.
			if (!JS_IsString(value)) return false;
			const char *text = JS_ToCString(context, value);
			if (text == nullptr) {
				return false;
			}
			out = Name(text);
			JS_FreeCString(context, text);
			return true;
		}

		// `Enum` - rebuilt from the registry on every read.
		JSValue EnumGet(JSContext *context, JSValueConst) {
			JSValue table = JS_NewObject(context);

			for (const Name enumName : ecs::EnumTable::Names()) {
				JSValue set = JS_NewObject(context);
				for (const Name member : ecs::EnumTable::MembersOf(enumName)) {
					JS_SetPropertyStr(
						context, set, member.Text().data(), MakeEnumItem(context, enumName, member)
					);
				}

				// Sealed, so a script cannot add a member that no property would
				// ever accept - the storage checks against `EnumTable`, and a
				// value only userland knew about would be refused on write with
				// nothing explaining where it came from.
				JS_PreventExtensions(context, set);
				JS_SetPropertyStr(context, table, enumName.Text().data(), set);
			}

			JS_PreventExtensions(context, table);
			return table;
		}

		JSValue
		InstanceNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv, int, JSValueConst *data) {
			if (!JsWorldWritable(context, "Instance.new")) return JS_EXCEPTION;
			JsContext &bound = JsOf(context);
			if (argc < 1) {
				return JS_ThrowTypeError(context, "Instance.new needs a class name");
			}

			const char *className = JS_ToCString(context, argv[0]);
			if (className == nullptr) {
				return JS_EXCEPTION;
			}

			Entity parent = ecs::NULL_ENTITY;
			if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
				parent = JsEntityOf(context, argv[1]);
				if (parent == ecs::NULL_ENTITY) {
					JS_FreeCString(context, className);
					return JS_ThrowTypeError(context, "Instance.new parent must be an instance");
				}
			}
			const HostRole &execution = JsExecutionRole(context);
			const bool clientExecution =
				JS_ToBool(context, data[0]) > 0 || (execution.Client && !execution.Server);
			const InstanceCreateResult created =
				CreateScriptInstance(*bound.World, className, parent, clientExecution);
			if (created.Failure == InstanceCreateFailure::UnknownClass) {
				JSValue error = JS_ThrowTypeError(context, "'%s' is not a registered class", className);
				JS_FreeCString(context, className);
				return error;
			}
			if (created.Failure == InstanceCreateFailure::NotCreatable) {
				JSValue error = JS_ThrowTypeError(context, "'%s' is not a creatable class", className);
				JS_FreeCString(context, className);
				return error;
			}
			JS_FreeCString(context, className);

			if (created.Failure == InstanceCreateFailure::StoreRefused) {
				return JS_ThrowTypeError(context, "could not create the instance");
			}
			if (created.Failure == InstanceCreateFailure::ParentRefused) {
				const std::string refusal = ShardCopyRefusal(*bound.World, parent);
				return JS_ThrowTypeError(
					context, "%s", refusal.empty() ? "could not parent the new instance" : refusal.c_str()
				);
			}

			// **The second argument, which Roblox has and v0.5 did not.**
			// `Instance.new('Part', workspace)` is one call rather than two, and
			// the difference is not only brevity: a part created and parented in
			// one statement is never briefly an orphan, so nothing that walks
			// the tree can observe the half-built state.
			//
			// Omitting it leaves the instance parented to nothing, which is now
			// a real state: fully formed, drawn by nothing, reached by no walk
			// of the tree until a script says where it goes.
			const ecs::ClassId id = InstanceClassOf(*bound.World, created.Instance);
			JSValue proto = PrototypeFor(context, id, created.Instance);
			JSValue object = JS_NewObjectProtoClass(context, proto, static_cast<int>(bound.InstanceClass));
			JS_FreeValue(context, proto);

			if (JS_IsException(object)) {
				return object;
			}
			JS_SetOpaque(object, new Entity(created.Instance));

			// Sealed, so a script cannot add a field of its own. An instance is
			// an entity and its properties are what the class table declares -
			// a JavaScript object that quietly accepted `part.Transparency`
			// would be a second, invisible place for state to live, which is
			// exactly the "no scripting-only view" rule.
			JS_PreventExtensions(context, object);
			return object;
		}

		// --- constructors ----------------------------------------------------

		JSValue Vector3New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			double x = 0.0;
			double y = 0.0;
			double z = 0.0;
			if (argc > 0) {
				JS_ToFloat64(context, &x, argv[0]);
			}
			if (argc > 1) {
				JS_ToFloat64(context, &y, argv[1]);
			}
			if (argc > 2) {
				JS_ToFloat64(context, &z, argv[2]);
			}
			return MakeVector3(
				context, core::Vector3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)}
			);
		}

		// `Vector3.FromNormalId(Enum.NormalId.Top)` and `Vector3.FromAxis(Enum.Axis.Y)`.
		//
		// Capitalised because Roblox capitalises these two and not `new`, and
		// the mapping is `script::DirectionOfNormalId`, which the Luau surface
		// calls as well - one answer about which way `Front` points rather than
		// two that agree until one of them is edited.
		JSValue Vector3FromNormalId(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			core::Name member;
			core::Vector3 direction;

			if (argc < 1 || !ReadJsEnumValue(context, argv[0], core::Name("NormalId"), member) ||
				!DirectionOfNormalId(member, direction)) {
				return JS_ThrowTypeError(context, "FromNormalId needs an Enum.NormalId");
			}
			return MakeVector3(context, direction);
		}

		JSValue Vector3FromAxis(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			core::Name member;
			core::Vector3 direction;

			if (argc < 1 || !ReadJsEnumValue(context, argv[0], core::Name("Axis"), member) ||
				!DirectionOfAxis(member, direction)) {
				return JS_ThrowTypeError(context, "FromAxis needs an Enum.Axis");
			}
			return MakeVector3(context, direction);
		}

		JSValue Color3FromRgb(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			double r = 0.0;
			double g = 0.0;
			double b = 0.0;
			if (argc > 0) {
				JS_ToFloat64(context, &r, argv[0]);
			}
			if (argc > 1) {
				JS_ToFloat64(context, &g, argv[1]);
			}
			if (argc > 2) {
				JS_ToFloat64(context, &b, argv[2]);
			}
			return MakeColor3(
				context,
				core::Color3::FromLinear(
					static_cast<float>(r / 255.0),
					static_cast<float>(g / 255.0),
					static_cast<float>(b / 255.0)
				)
			);
		}

		// A number argument, or a default. Every constructor below reads its
		// arguments this way, so a missing one is a zero rather than a throw -
		// which is what `CFrame.new()` with nothing at all already relied on.
		float NumberAt(JSContext *context, int argc, JSValueConst *argv, int index, double fallback = 0.0) {
			double value = fallback;
			if (argc > index) {
				JS_ToFloat64(context, &value, argv[index]);
			}
			return static_cast<float>(value);
		}

		JSValue CFrameNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			// A `Vector3` or three numbers, for the reason the Luau side gives.
			if (argc > 0) {
				if (const core::Vector3 *position = AsVector3(context, argv[0]); position != nullptr) {
					return MakeCFrame(context, core::CFrame{*position});
				}
			}

			double x = 0.0;
			double y = 0.0;
			double z = 0.0;
			if (argc > 0) {
				JS_ToFloat64(context, &x, argv[0]);
			}
			if (argc > 1) {
				JS_ToFloat64(context, &y, argv[1]);
			}
			if (argc > 2) {
				JS_ToFloat64(context, &z, argv[2]);
			}
			const core::Vector3 position{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};

			// **Twelve tested before seven**, because `>= 7` matches a
			// twelve-argument call too: the rotation matrix form would otherwise
			// read its first four numbers as a quaternion and produce a frame
			// nothing complained about. Same ordering as the Luau half.
			if (argc >= 12) {
				const auto at = [&](int index) {
					double value = 0.0;
					JS_ToFloat64(context, &value, argv[index]);
					return static_cast<float>(value);
				};
				// Row-major, as `GetComponents` reports them, so the columns
				// `FromMatrix` wants are the strided reads here.
				return MakeCFrame(
					context,
					core::CFrame::FromMatrix(
						position, core::Vector3{at(3), at(6), at(9)}, core::Vector3{at(4), at(7), at(10)}
					)
				);
			}

			if (argc >= 7) {
				core::CFrame frame;
				frame.Position = position;
				frame.QuaternionX = NumberAt(context, argc, argv, 3);
				frame.QuaternionY = NumberAt(context, argc, argv, 4);
				frame.QuaternionZ = NumberAt(context, argc, argv, 5);
				frame.QuaternionW = NumberAt(context, argc, argv, 6, 1.0);

				// Normalised on the way in: a caller writing four numbers by hand
				// almost never writes a unit quaternion, and every function on
				// this type expects one.
				return MakeCFrame(context, frame.Orthonormalize());
			}

			return MakeCFrame(context, core::CFrame{position});
		}
		// `CFrame.Angles` and `CFrame.fromEulerAnglesXYZ`, which are one Roblox
		// function. **X, then Y, then Z** - see `core::CFrame::Angles` for the
		// v0.18 correction and what the wrong order cost.
		JSValue CFrameEulerXYZ(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeCFrame(
				context,
				core::CFrame::FromEulerAnglesXYZ(
					NumberAt(context, argc, argv, 0),
					NumberAt(context, argc, argv, 1),
					NumberAt(context, argc, argv, 2)
				)
			);
		}

		// `CFrame.fromEulerAnglesYXZ` and `CFrame.fromOrientation`, the order
		// `BasePart.Orientation` round-trips through.
		JSValue CFrameEulerYXZ(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return MakeCFrame(
				context,
				core::CFrame::Angles(
					NumberAt(context, argc, argv, 0),
					NumberAt(context, argc, argv, 1),
					NumberAt(context, argc, argv, 2)
				)
			);
		}

		JSValue CFrameFromAxisAngle(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Vector3 *axis = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			if (axis == nullptr) {
				return JS_ThrowTypeError(context, "fromAxisAngle needs a Vector3 axis");
			}
			return MakeCFrame(context, core::CFrame::FromAxisAngle(*axis, NumberAt(context, argc, argv, 1)));
		}

		// The fourth argument is accepted and ignored, as Roblox's is optional:
		// the third basis vector is determined by the first two, and honouring a
		// caller's disagreeing one would be honouring a basis that is not a
		// rotation.
		JSValue CFrameFromMatrix(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Vector3 *position = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			const core::Vector3 *right = argc > 1 ? AsVector3(context, argv[1]) : nullptr;
			const core::Vector3 *up = argc > 2 ? AsVector3(context, argv[2]) : nullptr;
			if (position == nullptr || right == nullptr || up == nullptr) {
				return JS_ThrowTypeError(context, "fromMatrix needs three Vector3s");
			}
			return MakeCFrame(context, core::CFrame::FromMatrix(*position, *right, *up));
		}

		JSValue CFrameFromRotationBetween(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Vector3 *from = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			const core::Vector3 *to = argc > 1 ? AsVector3(context, argv[1]) : nullptr;
			if (from == nullptr || to == nullptr) {
				return JS_ThrowTypeError(context, "fromRotationBetweenVectors needs two Vector3s");
			}
			return MakeCFrame(context, core::CFrame::FromRotationBetweenVectors(*from, *to));
		}

		JSValue CFrameLookAlong(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Vector3 *at = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			const core::Vector3 *direction = argc > 1 ? AsVector3(context, argv[1]) : nullptr;
			if (at == nullptr || direction == nullptr) {
				return JS_ThrowTypeError(context, "lookAlong needs an at and a direction");
			}
			const core::Vector3 *up = argc > 2 ? AsVector3(context, argv[2]) : nullptr;
			// Turned at zero, since far out `at + direction` is `at`.
			core::CFrame frame =
				core::CFrame::LookAt({}, *direction, up != nullptr ? *up : core::Vector3::YAxis);
			frame.Position = *at;
			return MakeCFrame(context, frame);
		}

		// `CFrame.lookAt(from, to, up)` - see the Luau side for why a camera
		// needs it and what its absence cost.
		JSValue CFrameLookAt(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) {
				return JS_ThrowTypeError(context, "lookAt needs a from and a to");
			}

			const core::Vector3 *from = AsVector3(context, argv[0]);
			const core::Vector3 *to = AsVector3(context, argv[1]);
			if (from == nullptr || to == nullptr) {
				return JS_ThrowTypeError(context, "lookAt needs two Vector3s");
			}

			const core::Vector3 *up = argc > 2 ? AsVector3(context, argv[2]) : nullptr;
			return MakeCFrame(
				context, core::CFrame::LookAt(*from, *to, up != nullptr ? *up : core::Vector3::YAxis)
			);
		}

		// **A method rather than an operator**, because JavaScript has no
		// operator overloading. `a.mul(b)` is the honest spelling: Luau writes
		// `a * b` because Luau can, and neither language is being made to
		// pretend it is the other.
		JSValue CFrameMul(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::CFrame *left = AsCFrame(context, self);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "mul needs a CFrame");
			}

			if (const core::Vector3 *point = AsVector3(context, argv[0]); point != nullptr) {
				return MakeVector3(context, left->PointToWorldSpace(*point));
			}

			const core::CFrame *right = AsCFrame(context, argv[0]);
			if (right == nullptr) {
				return JS_ThrowTypeError(context, "mul needs a CFrame or a Vector3");
			}
			return MakeCFrame(context, *left * *right);
		}

		// `CFrame.add(v)` and `CFrame.sub(v)`, which Luau spells `+` and `-`.
		//
		// **Translation only, and that is the distinction from `mul`.**
		// `frame.mul(CFrame.new(offset))` moves by the offset expressed in the
		// frame's own space; this moves by it in world space. The two agree only
		// for an unrotated frame.
		JSValue CFrameOffset(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int sign) {
			const core::CFrame *frame = AsCFrame(context, self);
			const core::Vector3 *offset = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			if (frame == nullptr || offset == nullptr) {
				return JS_ThrowTypeError(context, "expected a Vector3");
			}

			core::CFrame moved = *frame;
			moved.Position = sign > 0 ? frame->Position + *offset : frame->Position - *offset;
			return MakeCFrame(context, moved);
		}

		JSValue CFrameAdd(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			return CFrameOffset(context, self, argc, argv, 1);
		}

		JSValue CFrameSub(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			return CFrameOffset(context, self, argc, argv, -1);
		}

		// The read-only members, told apart by the magic tag rather than by
		// eleven near-identical getters. `XVector` and `YVector` reuse
		// `RightVector` and `UpVector`.
		enum class CFrameField { Position, X, Y, Z, Rotation, RightVector, UpVector, LookVector, ZVector };

		JSValue CFrameGet(JSContext *context, JSValueConst self, int magic) {
			const core::CFrame *value = AsCFrame(context, self);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a CFrame");
			}

			switch (static_cast<CFrameField>(magic)) {
			case CFrameField::Position:
				return MakeVector3(context, value->Position);
			case CFrameField::X:
				return JS_NewFloat64(context, value->Position.X);
			case CFrameField::Y:
				return JS_NewFloat64(context, value->Position.Y);
			case CFrameField::Z:
				return JS_NewFloat64(context, value->Position.Z);
			case CFrameField::Rotation:
				return MakeCFrame(context, value->RotationOnly());
			case CFrameField::RightVector:
				return MakeVector3(context, value->RightVector());
			case CFrameField::UpVector:
				return MakeVector3(context, value->UpVector());
			case CFrameField::LookVector:
				return MakeVector3(context, value->LookVector());
			case CFrameField::ZVector:
				// Roblox's `ZVector` is +Z where `LookVector` is -Z. Both are
				// offered so a script reading all three basis columns does not
				// have to know which one to negate.
				return MakeVector3(context, value->ZVector());
			}
			return JS_UNDEFINED;
		}

		// A frame-in, frame-out method, chosen by magic for the same reason. The
		// first two take no second frame.
		enum class CFrameFrameMethod {
			Inverse,
			Orthonormalize,
			ToWorldSpace,
			ToObjectSpace,
			Lerp,
			AngleBetween,
			FuzzyEq,
		};

		JSValue
		CFrameFrameOp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const core::CFrame *frame = AsCFrame(context, self);
			if (frame == nullptr) {
				return JS_ThrowTypeError(context, "not a CFrame");
			}

			const auto method = static_cast<CFrameFrameMethod>(magic);
			if (method == CFrameFrameMethod::Inverse) return MakeCFrame(context, frame->Inverse());
			if (method == CFrameFrameMethod::Orthonormalize) {
				return MakeCFrame(context, frame->Orthonormalize());
			}

			const core::CFrame *other = argc > 0 ? AsCFrame(context, argv[0]) : nullptr;
			if (other == nullptr) {
				return JS_ThrowTypeError(context, "expected a CFrame");
			}

			switch (method) {
			case CFrameFrameMethod::ToWorldSpace:
				return MakeCFrame(context, frame->ToWorldSpace(*other));
			case CFrameFrameMethod::ToObjectSpace:
				return MakeCFrame(context, frame->ToObjectSpace(*other));
			case CFrameFrameMethod::Lerp:
				// Roblox's `Lerp` is constant angular speed, so this is `Lerp`
				// and not the cheaper `NLerp` the C++ interpolator uses.
				return MakeCFrame(context, frame->Lerp(*other, NumberAt(context, argc, argv, 1)));
			case CFrameFrameMethod::AngleBetween:
				return JS_NewFloat64(context, frame->AngleBetween(*other));
			case CFrameFrameMethod::FuzzyEq: {
				// Roblox's default epsilon, named on both sides so the two
				// runtimes cannot drift apart on it.
				constexpr double DEFAULT_EPSILON = 1.0e-5;
				const float epsilon = NumberAt(context, argc, argv, 1, DEFAULT_EPSILON);
				return JS_NewBool(context, frame->FuzzyEq(*other, epsilon) ? 1 : 0);
			}
			case CFrameFrameMethod::Inverse:
			case CFrameFrameMethod::Orthonormalize:
				break;
			}
			return JS_UNDEFINED;
		}

		// A point-or-vector conversion, chosen by magic.
		enum class CFramePointMethod {
			PointToWorldSpace,
			PointToObjectSpace,
			VectorToWorldSpace,
			VectorToObjectSpace,
		};

		JSValue
		CFramePointOp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const core::CFrame *frame = AsCFrame(context, self);
			const core::Vector3 *point = argc > 0 ? AsVector3(context, argv[0]) : nullptr;
			if (frame == nullptr || point == nullptr) {
				return JS_ThrowTypeError(context, "expected a Vector3");
			}

			switch (static_cast<CFramePointMethod>(magic)) {
			case CFramePointMethod::PointToWorldSpace:
				return MakeVector3(context, frame->PointToWorldSpace(*point));
			case CFramePointMethod::PointToObjectSpace:
				return MakeVector3(context, frame->PointToObjectSpace(*point));
			case CFramePointMethod::VectorToWorldSpace:
				return MakeVector3(context, frame->VectorToWorldSpace(*point));
			case CFramePointMethod::VectorToObjectSpace:
				return MakeVector3(context, frame->VectorToObjectSpace(*point));
			}
			return JS_UNDEFINED;
		}

		// **An array, where Luau returns twelve values.** JavaScript has no
		// multiple return, so the honest spelling is the one the language has -
		// the same choice `mul` makes against Luau's `*`.
		JSValue CFrameComponents(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const core::CFrame *frame = AsCFrame(context, self);
			if (frame == nullptr) {
				return JS_ThrowTypeError(context, "not a CFrame");
			}

			const std::array<float, 12> parts = frame->GetComponents();
			JSValue array = JS_NewArray(context);
			for (uint32_t index = 0; index < parts.size(); index++) {
				DefineJsItem(context, array, index, JS_NewFloat64(context, parts[index]));
			}
			return array;
		}

		// Which `CFrameToAngles` row a `magic` value stands for.
		enum class CFrameAngles { EulerXYZ, EulerYXZ };

		// The three-angle decompositions, likewise as arrays.
		JSValue CFrameToAngles(JSContext *context, JSValueConst self, int, JSValueConst *, int magic) {
			const core::CFrame *frame = AsCFrame(context, self);
			if (frame == nullptr) {
				return JS_ThrowTypeError(context, "not a CFrame");
			}

			const core::Vector3 angles = static_cast<CFrameAngles>(magic) == CFrameAngles::EulerXYZ
											 ? frame->ToEulerAnglesXYZ()
											 : frame->ToAngles();
			JSValue array = JS_NewArray(context);
			DefineJsItem(context, array, 0, JS_NewFloat64(context, angles.X));
			DefineJsItem(context, array, 1, JS_NewFloat64(context, angles.Y));
			DefineJsItem(context, array, 2, JS_NewFloat64(context, angles.Z));
			return array;
		}

		// `[axis, angle]`, for the reason the two above are arrays.
		JSValue CFrameToAxisAngle(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const core::CFrame *frame = AsCFrame(context, self);
			if (frame == nullptr) {
				return JS_ThrowTypeError(context, "not a CFrame");
			}

			core::Vector3 axis;
			float angle = 0.0f;
			frame->ToAxisAngle(axis, angle);

			JSValue array = JS_NewArray(context);
			DefineJsItem(context, array, 0, MakeVector3(context, axis));
			DefineJsItem(context, array, 1, JS_NewFloat64(context, angle));
			return array;
		}

		JSValue TextOf(JSContext *context, std::string_view text) {
			return JS_NewStringLen(context, text.empty() ? "" : text.data(), text.size());
		}

		JSValue GameJobId(JSContext *context, JSValueConst) {
			return TextOf(context, ServerInstanceOf(*JsOf(context).World));
		}

		JSValue GamePlaceId(JSContext *context, JSValueConst) {
			return TextOf(context, SplitInstanceName(ServerInstanceOf(*JsOf(context).World)).Place);
		}

		JSValue GamePrivateServerId(JSContext *context, JSValueConst) {
			return TextOf(context, SplitInstanceName(ServerInstanceOf(*JsOf(context).World)).PrivateServer);
		}

		JSValue GetService(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1) {
				return JS_ThrowTypeError(context, "GetService needs a name");
			}

			const char *name = JS_ToCString(context, argv[0]);
			if (name == nullptr) return JS_EXCEPTION;
			if (std::string_view(name) == "Workspace") {
				JS_FreeCString(context, name);
				return JS_DupValue(context, JsOf(context).Workspace);
			}
			JSValue global = JS_GetGlobalObject(context);
			JSValue service = JS_GetPropertyStr(context, global, name);
			JS_FreeValue(context, global);

			if (JS_IsUndefined(service)) {
				JS_FreeValue(context, service);

				// **Then the tree, which the Luau half has always done and this
				// one did not.** `Players`, `StarterGui` and the rest are
				// ordinary instances `InstallServices` puts at the root, so
				// looking them up by name is looking them up the way everything
				// else in the world is looked up.
				//
				// Without this the two languages disagreed about what a service
				// *is*: a Luau script reached `StarterGui` and a JavaScript one
				// was told the engine does not provide it - which is the parity
				// the roadmap's gate exists to refuse, and it was found by the
				// first TypeScript panel that tried to parent a `ScreenGui`.
				// Studio's plugin tree is a plugin's alone, as in the Luau half.
				if (std::string_view(name) == "PluginGuiService" &&
					!HasCapabilities(JsOf(context).Access, ScriptCapabilities::PluginHost)) {
					JS_FreeCString(context, name);
					return JS_ThrowTypeError(
						context, "'PluginGuiService' requires the 'plugin-host' script capability"
					);
				}
				const ecs::Entity found = JsOf(context).World->FindFirstRoot(name);
				if (found != ecs::NULL_ENTITY) {
					JS_FreeCString(context, name);
					return MakeJsInstance(context, found);
				}

				// **Which refusal, from the catalogue**, for the reason the Luau
				// half gives: a service the *other* language binds is a different
				// failure from one the engine does not have. Every surface service
				// is in both languages since v0.16, so the narrow sentence is now
				// `BreakpointService`'s alone - which is a debugger feature this
				// language does not have rather than a binding nobody wrote.
				const ServiceDefinition *known = FindService(name);
				if (known != nullptr && !Permits(*known, JsOf(context).Access)) {
					const std::string_view capability = CapabilityName(known->RequiredCapabilities);
					JSValue error = JS_ThrowTypeError(
						context,
						"'%s' requires the '%.*s' script capability",
						name,
						static_cast<int>(capability.size()),
						capability.data()
					);
					JS_FreeCString(context, name);
					return error;
				}
				const bool elsewhere =
					known != nullptr && !Binds(known->Languages, ServiceLanguages::JavaScript);

				JSValue error =
					elsewhere
						? JS_ThrowTypeError(context, "'%s' is not bound for JavaScript in this engine", name)
						: JS_ThrowTypeError(context, "'%s' is not a service this engine provides", name);
				JS_FreeCString(context, name);
				return error;
			}

			JS_FreeCString(context, name);
			return service;
		}

		JSValue Color3New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			double r = 0.0;
			double g = 0.0;
			double b = 0.0;
			if (argc > 0) {
				JS_ToFloat64(context, &r, argv[0]);
			}
			if (argc > 1) {
				JS_ToFloat64(context, &g, argv[1]);
			}
			if (argc > 2) {
				JS_ToFloat64(context, &b, argv[2]);
			}
			return MakeColor3(
				context,
				core::Color3::FromLinear(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b))
			);
		}

		// MessagingService.PublishAsync(topic, message)
		//
		// The only way out of a world, for the reason the Luau side gives:
		// a script holds one `Store` and no binding hands it another.
		JSValue Print(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			std::string line;
			for (int index = 0; index < argc; index++) {
				if (index > 0) {
					line += ' ';
				}
				const char *text = JS_ToCString(context, argv[index]);
				if (text != nullptr) {
					line += text;
					JS_FreeCString(context, text);
				}
			}
			ENGINE_INFO("[script] {}", line);
			return JS_UNDEFINED;
		}

		// Accessors for the value types, by field name. `magic` is the
		// component's `Axis`, which indexes the member table.
		enum class Axis { X, Y, Z };

		JSValue Vector3Get(JSContext *context, JSValueConst self, int magic) {
			static constexpr float core::Vector3::*AXES[] = {
				&core::Vector3::X, &core::Vector3::Y, &core::Vector3::Z
			};
			const core::Vector3 *value = AsVector3(context, self);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Vector3");
			}
			return JS_NewFloat64(context, value->*AXES[magic]);
		}

		// **Arithmetic as methods, because JavaScript has no operator
		// overloading.** Luau writes `a + b` through `__add`; this is the same
		// operation under the name the language leaves available, and it is the
		// `a.mul(b)` situation `CFrame` already had. Without these a JavaScript
		// author cannot move a part relative to where it is, which is most of
		// what a scene script does.
		JSValue Vector3Add(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "add needs a Vector3");
			}
			return MakeVector3(context, *left + *right);
		}

		JSValue Vector3Sub(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "sub needs a Vector3");
			}
			return MakeVector3(context, *left - *right);
		}

		JSValue Vector3Mul(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "mul needs a number or a Vector3");
			}

			// Component-wise against another vector, matching Roblox - and not
			// a dot product, which is the confusion `Vector3::operator*`
			// already carries a comment about.
			if (const core::Vector3 *right = AsVector3(context, argv[0]); right != nullptr) {
				return MakeVector3(context, *left * *right);
			}

			// Cleared for `Vector3Divide`'s reason: the failed class check left
			// an exception behind, and a scalar is not a failure.
			JS_FreeValue(context, JS_GetException(context));

			double scalar = 1.0;
			JS_ToFloat64(context, &scalar, argv[0]);
			return MakeVector3(context, *left * static_cast<float>(scalar));
		}

		JSValue Vector3Equals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			return JS_NewBool(context, left != nullptr && right != nullptr && *left == *right);
		}

		// Which `Vector3Derived` row a `magic` value stands for.
		enum class Vector3Derivation { Magnitude, Unit };

		JSValue Vector3Derived(JSContext *context, JSValueConst self, int magic) {
			const core::Vector3 *value = AsVector3(context, self);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Vector3");
			}

			if (static_cast<Vector3Derivation>(magic) == Vector3Derivation::Magnitude) {
				return JS_NewFloat64(context, value->Magnitude());
			}

			// **Refused, and this used to hand back the zero vector.** A zero
			// vector has no direction; `core::Vector3::Unit` answers `Zero` so
			// that C++ callers get no NaN, and the Luau surface throws instead
			// so an author is told rather than quietly given a direction that
			// points nowhere. Two languages over one engine that answered
			// differently about `Vector3.zero.Unit` was the worse of the three
			// options, and the JavaScript half was the one nothing tested.
			if (value->Magnitude() <= 0.0f) {
				return JS_ThrowRangeError(context, "the zero vector has no Unit");
			}
			return MakeVector3(context, value->Unit());
		}

		// The component-wise unaries and the negation JavaScript has no operator
		// for. One function with a selector rather than five that differ by a
		// single call, which is what `JS_CFUNC_MAGIC_DEF` is for.
		enum class VectorUnary {
			Abs = 0,
			Ceil,
			Floor,
			Sign,
			Negate,
		};

		JSValue Vector3Unary(JSContext *context, JSValueConst self, int, JSValueConst *, int magic) {
			const core::Vector3 *value = AsVector3(context, self);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Vector3");
			}

			switch (static_cast<VectorUnary>(magic)) {
			case VectorUnary::Abs:
				return MakeVector3(context, value->Abs());
			case VectorUnary::Ceil:
				return MakeVector3(context, value->Ceil());
			case VectorUnary::Floor:
				return MakeVector3(context, value->Floor());
			case VectorUnary::Sign:
				return MakeVector3(context, value->Sign());
			case VectorUnary::Negate:
				break;
			}
			return MakeVector3(context, -*value);
		}

		// The three that take one vector and answer one. The name comes back out
		// of the selector so the type error says which method was called - a
		// shared "needs a Vector3" would be the least useful half of the message.
		enum class VectorPair {
			Cross = 0,
			Max,
			Min,
		};

		JSValue Vector3Pair(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			static const char *const NAMES[] = {"Cross", "Max", "Min"};

			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "%s needs a Vector3", NAMES[magic]);
			}

			switch (static_cast<VectorPair>(magic)) {
			case VectorPair::Cross:
				return MakeVector3(context, left->Cross(*right));
			case VectorPair::Max:
				return MakeVector3(context, left->Max(*right));
			case VectorPair::Min:
				break;
			}
			return MakeVector3(context, left->Min(*right));
		}

		// Which `Vector3Divide` row a `magic` value stands for.
		enum class Vector3Division { Divide, FloorDivide };

		// `div` and `idiv`, which Luau spells `/` and `//`.
		//
		// The vector is the receiver, so there is no `2 / v` to refuse the way
		// the Luau side has to - a method call has a side.
		JSValue
		Vector3Divide(JSContext *context, JSValueConst self, int argc, JSValueConst *argv, int magic) {
			const core::Vector3 *left = AsVector3(context, self);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(
					context,
					"%s needs a number or a Vector3",
					static_cast<Vector3Division>(magic) == Vector3Division::Divide ? "div" : "idiv"
				);
			}

			core::Vector3 quotient;
			if (const core::Vector3 *right = AsVector3(context, argv[0]); right != nullptr) {
				quotient = *left / *right;
			} else {
				// `AsVector3` throws when the argument is of another class, and
				// a number is a legitimate second form rather than a failure -
				// so the exception is cleared before it can surface on whatever
				// the VM does next. `ReadEnumValueImpl` does the same.
				JS_FreeValue(context, JS_GetException(context));

				double scalar = 1.0;
				JS_ToFloat64(context, &scalar, argv[0]);
				quotient = *left / static_cast<float>(scalar);
			}

			return MakeVector3(
				context,
				static_cast<Vector3Division>(magic) == Vector3Division::Divide ? quotient : quotient.Floor()
			);
		}

		JSValue Vector3Dot(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "Dot needs a Vector3");
			}
			return JS_NewFloat64(context, left->Dot(*right));
		}

		// The axis is optional and decides the sign, exactly as it does in Luau.
		JSValue Vector3Angle(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "Angle needs a Vector3");
			}

			if (const core::Vector3 *axis = argc > 1 ? AsVector3(context, argv[1]) : nullptr;
				axis != nullptr) {
				return JS_NewFloat64(context, left->Angle(*right, *axis));
			}

			// `AsVector3` threw when the second argument was some other object,
			// and an omitted axis is the ordinary call rather than a mistake.
			JS_FreeValue(context, JS_GetException(context));
			return JS_NewFloat64(context, left->Angle(*right));
		}

		JSValue Vector3FuzzyEq(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *right = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "FuzzyEq needs a Vector3");
			}

			// The default epsilon stays in `core::Vector3::FuzzyEq`, so the two
			// languages cannot be told apart by how close is close enough.
			if (argc < 2 || JS_IsUndefined(argv[1])) {
				return JS_NewBool(context, left->FuzzyEq(*right));
			}

			double epsilon = 0.0;
			if (JS_ToFloat64(context, &epsilon, argv[1]) != 0) {
				return JS_EXCEPTION;
			}
			return JS_NewBool(context, left->FuzzyEq(*right, static_cast<float>(epsilon)));
		}

		JSValue Vector3Lerp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Vector3 *left = AsVector3(context, self);
			const core::Vector3 *goal = argc > 0 ? AsVector3(context, argv[0]) : nullptr;

			if (left == nullptr || goal == nullptr || argc < 2) {
				return JS_ThrowTypeError(context, "Lerp needs a Vector3 and a number");
			}

			double alpha = 0.0;
			if (JS_ToFloat64(context, &alpha, argv[1]) != 0) {
				return JS_EXCEPTION;
			}
			return MakeVector3(context, left->Lerp(*goal, static_cast<float>(alpha)));
		}

		JSValue Color3Equals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Color3 *left = AsColor3(context, self);
			const core::Color3 *right = argc > 0 ? AsColor3(context, argv[0]) : nullptr;

			return JS_NewBool(
				context,
				left != nullptr && right != nullptr && left->R == right->R && left->G == right->G &&
					left->B == right->B
			);
		}

		JSValue Color3FromHsv(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			double channels[3] = {0.0, 0.0, 0.0};
			for (int i = 0; i < 3; i++) {
				if (argc <= i || JS_ToFloat64(context, &channels[i], argv[i]) < 0) {
					return JS_ThrowTypeError(context, "Color3.fromHSV needs a hue, a saturation and a value");
				}
			}
			return MakeColor3(
				context,
				core::Color3::FromHSV(
					static_cast<float>(channels[0]),
					static_cast<float>(channels[1]),
					static_cast<float>(channels[2])
				)
			);
		}

		JSValue Color3FromHex(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const char *text = argc > 0 && JS_IsString(argv[0]) ? JS_ToCString(context, argv[0]) : nullptr;
			if (text == nullptr) {
				return JS_ThrowTypeError(context, "Color3.fromHex needs a string");
			}
			core::Color3 value;
			const bool read = core::Color3::FromHex(text, value);
			JS_FreeCString(context, text);
			if (!read) {
				return JS_ThrowTypeError(context, "Color3.fromHex: not rrggbb or rgb");
			}
			return MakeColor3(context, value);
		}

		// `[hue, saturation, value]`, for `Color3.toHSV(c)` and `c.ToHSV()`.
		JSValue Color3HsvArray(JSContext *context, const core::Color3 *colour) {
			if (colour == nullptr) {
				return JS_ThrowTypeError(context, "not a Color3");
			}
			float hue = 0.0f, saturation = 0.0f, value = 0.0f;
			colour->ToHSV(hue, saturation, value);
			JSValue array = JS_NewArray(context);
			DefineJsItem(context, array, 0, JS_NewFloat64(context, hue));
			DefineJsItem(context, array, 1, JS_NewFloat64(context, saturation));
			DefineJsItem(context, array, 2, JS_NewFloat64(context, value));
			return array;
		}

		JSValue Color3ToHsvStatic(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Color3HsvArray(context, argc > 0 ? AsColor3(context, argv[0]) : nullptr);
		}

		JSValue Color3ToHsv(JSContext *context, JSValueConst self, int, JSValueConst *) {
			return Color3HsvArray(context, AsColor3(context, self));
		}

		JSValue Color3ToHex(JSContext *context, JSValueConst self, int, JSValueConst *) {
			const core::Color3 *colour = AsColor3(context, self);
			if (colour == nullptr) {
				return JS_ThrowTypeError(context, "not a Color3");
			}
			const std::string text = colour->ToHex();
			return JS_NewStringLen(context, text.data(), text.size());
		}

		JSValue Color3Lerp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const core::Color3 *left = AsColor3(context, self);
			const core::Color3 *goal = argc > 0 ? AsColor3(context, argv[0]) : nullptr;
			double alpha = 0.0;
			if (left == nullptr || goal == nullptr || argc < 2 ||
				JS_ToFloat64(context, &alpha, argv[1]) < 0) {
				return JS_ThrowTypeError(context, "Lerp needs a Color3 and an alpha");
			}
			return MakeColor3(context, left->Lerp(*goal, static_cast<float>(alpha)));
		}

		// `magic` is the channel's `Axis`: R, G, B in that order.
		JSValue Color3Get(JSContext *context, JSValueConst self, int magic) {
			static constexpr float core::Color3::*CHANNELS[] = {
				&core::Color3::R, &core::Color3::G, &core::Color3::B
			};
			const core::Color3 *value = AsColor3(context, self);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Color3");
			}
			return JS_NewFloat64(context, value->*CHANNELS[magic]);
		}

	}

	bool ReadJsEnumValue(JSContext *context, JSValueConst value, core::Name enumName, core::Name &out) {
		return ReadEnumValueImpl(context, value, enumName, out);
	}

	JsContext &JsOf(JSContext *context) {
		return *static_cast<JsContext *>(JS_GetContextOpaque(context));
	}

	std::string
	RegisterJsSource(JSContext *context, std::string_view name, const HostRole &role, ecs::Entity source) {
		const unsigned side =
			unsigned(role.Server) | (unsigned(role.Client) << 1) | (unsigned(role.Studio) << 2);
		std::string compiled = "atomic-script://" + std::to_string(side) + "/" + std::to_string(source.Id) +
							   "/" + std::string(name);
		const JSAtom atom = JS_NewAtomLen(context, compiled.data(), compiled.size());
		auto &bound = JsOf(context);
		if (bound.SourceOrigins.contains(atom))
			JS_FreeAtom(context, atom);
		else
			bound.SourceOrigins.emplace(
				atom, JsContext::SourceOrigin{role, std::string(name), compiled, source}
			);
		bound.HasClientSource |= role.Client && !role.Server;
		return compiled;
	}

	std::string NameJsSources(JSContext *context, std::string text) {
		for (const auto &[atom, origin] : JsOf(context).SourceOrigins) {
			size_t position = 0;
			while ((position = text.find(origin.CompiledName, position)) != std::string::npos) {
				text.replace(position, origin.CompiledName.size(), origin.OriginalName);
				position += origin.OriginalName.size();
			}
		}

		// **The frames name what the author wrote, when a map says what that
		// was.** A `.ts` scene is transpiled before it ever reaches this VM, so
		// every line number QuickJS knows is a line in generated JavaScript.
		// `MapStackFrames` rewrites the ones it can and leaves the rest alone.
		//
		// Only a file this VM is running is looked for: one the host ran by name,
		// or one an instance may be read from.
		return MapStackFrames(text, [context](std::string_view file) -> std::filesystem::path {
			const JsContext &bound = JsOf(context);
			for (const auto &[atom, origin] : bound.SourceOrigins) {
				if (origin.OriginalName != file) continue;
				if (origin.Source == ecs::NULL_ENTITY) return file;
				return bound.World != nullptr ? ProgramFile(*bound.World, file) : std::filesystem::path{};
			}
			return {};
		});
	}

	namespace {
		const JsContext::SourceOrigin *ExecutingJsSource(JSContext *context) {
			auto &bound = JsOf(context);
			for (int depth = 0; depth < int(Runtime::StackGuard::MAX_DEPTH); ++depth) {
				const JSAtom atom = JS_GetScriptOrModuleName(context, depth);
				if (atom == JS_ATOM_NULL) continue;
				const auto found = bound.SourceOrigins.find(atom);
				JS_FreeAtom(context, atom);
				if (found != bound.SourceOrigins.end()) return &found->second;
			}
			return nullptr;
		}
	}

	const HostRole &JsExecutionRole(JSContext *context) {
		if (const auto *source = ExecutingJsSource(context)) return source->Role;
		auto &bound = JsOf(context);
		// Dynamic functions without a tracked parent cannot acquire server authority
		// in a VM which also runs client source.
		return bound.HasClientSource ? bound.ClientFallback : bound.Role;
	}

	ecs::Entity JsExecutionSource(JSContext *context) {
		const auto *origin = ExecutingJsSource(context);
		return origin != nullptr ? origin->Source : JsOf(context).RetainingSource;
	}

	JSValue MakeJsInstanceConstructor(JSContext *context, bool clientExecution) {
		JSValue table = JS_NewObject(context);
		JSValue side = JS_NewBool(context, clientExecution);
		JS_DefinePropertyValueStr(
			context,
			table,
			"new",
			JS_NewCFunctionData(context, InstanceNew, 1, 0, 1, &side),
			JS_PROP_ENUMERABLE
		);
		JS_PreventExtensions(context, table);
		return table;
	}

	CallbackRef Retain(JSContext *context, JSValueConst value) {
		JsContext &bound = JsOf(context);
		const ecs::Entity source = JsExecutionSource(context);

		// A recycled slot when there is one. Without this a game that connects
		// and disconnects every frame grows `Callables` by one index per frame
		// for the life of the world - which is not a leak of the *values*, but
		// is an unbounded vector nobody would think to look at.
		if (!bound.FreeRefs.empty()) {
			const CallbackRef reference = bound.FreeRefs.back();
			bound.FreeRefs.pop_back();
			auto &callable = bound.Callables[static_cast<size_t>(reference)];
			callable.Value = JS_DupValue(context, value);
			callable.Source = source;
			++callable.Generation;
			return reference;
		}

		bound.Callables.push_back({JS_DupValue(context, value), source, 1});
		return static_cast<CallbackRef>(bound.Callables.size() - 1);
	}

	void Release(JSContext *context, CallbackRef reference) {
		JsContext &bound = JsOf(context);
		const auto slot = static_cast<size_t>(reference);

		if (slot >= bound.Callables.size() || JS_IsUndefined(bound.Callables[slot].Value)) {
			return;
		}

		JS_FreeValue(context, bound.Callables[slot].Value);
		bound.Callables[slot].Value = JS_UNDEFINED;
		bound.Callables[slot].Source = ecs::NULL_ENTITY;
		bound.FreeRefs.push_back(reference);
	}

	JSValueConst Held(JSContext *context, CallbackRef reference) {
		JsContext &bound = JsOf(context);
		const auto slot = static_cast<size_t>(reference);

		return slot < bound.Callables.size() ? bound.Callables[slot].Value : JS_UNDEFINED;
	}

	bool JsCallbackAlive(JSContext *context, CallbackRef reference) {
		const auto &bound = JsOf(context);
		const auto slot = static_cast<size_t>(reference);
		if (slot >= bound.Callables.size() || JS_IsUndefined(bound.Callables[slot].Value)) return false;
		const auto source = bound.Callables[slot].Source;
		return source == ecs::NULL_ENTITY || bound.World->Alive(source);
	}

	uint64_t JsCallbackGeneration(JSContext *context, CallbackRef reference) {
		return JsCallbackAlive(context, reference)
				   ? JsOf(context).Callables[static_cast<size_t>(reference)].Generation
				   : 0;
	}

	JSValue InvokeJsCallback(JSContext *context, CallbackRef reference, int count, JSValueConst *arguments) {
		// A previous listener may have destroyed this Script during the same pump.
		if (!JsCallbackAlive(context, reference)) return JS_UNDEFINED;
		// A callback may disconnect its last registration while its bytecode is running.
		const JSValue function = JS_DupValue(context, Held(context, reference));
		JsContext &bound = JsOf(context);
		bound.CallDepth++;
		const JSValue result = JS_Call(context, function, JS_UNDEFINED, count, arguments);
		bound.Spans.CloseFrom(bound.CallDepth);
		bound.CallDepth--;
		JS_FreeValue(context, function);
		return result;
	}

	void ReapJsScripts(JSContext *context, ecs::Entity stopped) {
		auto &bound = JsOf(context);
		// Destroying an instance moves the layout, so a reap at the same
		// layout finds no dead source and a burst of starts skips the walk.
		const uint64_t identity = bound.World->Identity();
		const uint64_t layout = bound.World->LayoutRevision();
		if (stopped == ecs::NULL_ENTITY && bound.ReapedIdentity == identity && bound.ReapedLayout == layout)
			return;
		bound.ReapedIdentity = identity;
		bound.ReapedLayout = layout;
		const auto gone = [&](ecs::Entity source) {
			return source != ecs::NULL_ENTITY && (source == stopped || !bound.World->Alive(source));
		};
		bound.Sockets.CloseOwned(*bound.World, gone);
		bound.Requests.CancelOwned(gone);
		for (size_t slot = 0; slot < bound.Callables.size(); ++slot) {
			const auto callable = bound.Callables[slot];
			if (JS_IsUndefined(callable.Value) || callable.Source == ecs::NULL_ENTITY ||
				(callable.Source != stopped && bound.World->Alive(callable.Source)))
				continue;
			const auto reference = static_cast<CallbackRef>(slot);
			DropJsInvocations(context, callable.Source);
			bound.InvokeHandlers.DropCallback(reference);
			std::erase_if(bound.AwaitedAnswers, [&](const auto &entry) {
				if (entry.second.Resolve != reference && entry.second.Reject != reference) return false;
				ForgetRemoteQuestion(*bound.World, entry.first);
				return true;
			});
			std::erase_if(bound.AwaitedRequests, [reference](const auto &entry) {
				return entry.second.Resolve == reference || entry.second.Reject == reference;
			});
			bound.Signals.DropCallback(reference);
			bound.Tasks.Cancel(reference);
			bound.Actions.DropCallback(reference);
			bound.Devices.DropCallback(reference);
			bound.Subscriptions.DropCallback(reference);
			bound.Scopes.DropCallback(static_cast<uint64_t>(reference));
			bound.WaitTicks.erase(reference);
			std::erase_if(bound.AwaitedTickets, [reference](const auto &entry) {
				return entry.second == reference;
			});
			std::erase_if(bound.AwaitedHostCalls, [reference](const auto &entry) {
				return entry.second.Resolve == reference || entry.second.Reject == reference;
			});
			std::erase_if(bound.AwaitedChildren, [&](const auto &entry) {
				if (entry.second != reference) return false;
				bound.Waiters.Cancel(entry.first);
				return true;
			});
			std::erase_if(bound.AwaitedEditableMeshes, [reference](const auto &entry) {
				return entry.second == reference;
			});
			std::erase_if(bound.AwaitedComputations, [reference](const auto &entry) {
				return entry.second == reference;
			});
			std::erase_if(bound.HostCallbacks, [reference](const auto &entry) {
				return entry.second == reference;
			});
			Release(context, reference);
		}
		for (auto source = bound.SourceOrigins.begin(); source != bound.SourceOrigins.end();) {
			if (source->second.Source == ecs::NULL_ENTITY || bound.World->Alive(source->second.Source)) {
				++source;
				continue;
			}
			JS_FreeAtom(context, source->first);
			source = bound.SourceOrigins.erase(source);
		}
	}

	// One instance object for an entity, prototype and all.
	//
	// Shared by `Instance.new`, by `workspace` and by every `Reference`
	// property that hands one back - three call sites that had grown three
	// copies of the same six lines before this existed.
	JSValue MakeJsInstance(JSContext *context, Entity instance) {
		JsContext &bound = JsOf(context);
		if (instance == ecs::NULL_ENTITY) {
			return JS_NULL;
		}
		if (instance == DATA_MODEL) return JS_DupValue(context, bound.Game);

		// **Alive, not "has a class", and the difference arrived with v0.12.**
		// This used to refuse anything `ClassOf` could not name, which conflated
		// two things: a handle naming nothing, and an entity that is simply not
		// an instance of a registered class. The second is an ordinary state -
		// `World.CreateEntity()` produces one - and refusing it meant the ECS
		// surface handed back `null` for every entity it created.
		//
		// A dead handle is still `null`, which is the check that was doing the
		// real work: an object standing for a row that no longer exists would
		// answer every question with a plausible default.
		//
		// `PrototypeFor` needs no case for it. An invalid class has no
		// properties, so it builds the one prototype carrying the shared methods
		// and nothing else, and caches it under the invalid id - which is what a
		// classless entity's members are.
		//
		// The one dead handle that is not `null` is an instance whose removal
		// is still being delivered: a `ChildRemoved` handler reads the child's
		// `Name`, as in Roblox. See `DepartedInstances`.
		ecs::ClassId classId;
		if (InstanceAlive(*bound.World, instance)) {
			classId = InstanceClassOf(*bound.World, instance);
		} else if (const DepartedInstance *departed = bound.Departed.Find(instance)) {
			classId = departed->Class;
		} else {
			return JS_NULL;
		}

		JSValue proto = PrototypeFor(context, classId, instance);
		JSValue object = JS_NewObjectProtoClass(context, proto, static_cast<int>(bound.InstanceClass));
		JS_FreeValue(context, proto);

		if (JS_IsException(object)) {
			return object;
		}

		JS_SetOpaque(object, new Entity(instance));
		JS_PreventExtensions(context, object);
		return object;
	}

	namespace {
		// `workspace.CurrentCamera`, and the JavaScript half of `LuauCamera.cpp`.
		//
		// **It was missing, and missing in the worst available way.** The Luau
		// side special-cases this pair in `InstanceIndex`/`InstanceNewIndex`
		// because the property projects onto no component - it is a *resource*,
		// `scene::ActiveCamera`, holding which eye the renderer resolves. Nothing
		// did that here, and the world object is sealed with
		// `JS_PreventExtensions` before it reaches a script, so
		// `workspace.CurrentCamera = view` did not add a property, did not throw
		// outside strict mode, and did not aim the camera.
		// `Mirrors-1-world.ts` has been writing it since it
		// was ported from the Luau file.
		//
		// Installed on the world object rather than on a prototype, for the
		// reason `Raycast` is: only the Workspace answers it, and offering it on
		// a `Folder` would be offering an answer that means nothing.
		JSValue CurrentCameraGet(JSContext *context, JSValueConst) {
			ecs::Store &store = *JsOf(context).World;
			const HostRole &role = JsExecutionRole(context);
			const bool client = role.Client && !role.Server;

			const auto *active = store.Resource<scene::ActiveCamera>();
			if (active == nullptr || active->Entity == ecs::NULL_ENTITY ||
				!InstanceVisibleToScript(store, active->Entity, client)) {
				// A detached or invisible camera reads as null. Furnished worlds
				// create their default camera before scripts run.
				return JS_NULL;
			}

			return MakeJsInstance(context, active->Entity);
		}

		JSValue CurrentCameraSet(JSContext *context, JSValueConst, JSValueConst value) {
			ecs::Store &store = *JsOf(context).World;
			const HostRole &role = JsExecutionRole(context);
			if (!role.Client || role.Server) {
				return JS_ThrowTypeError(context, "CurrentCamera belongs to the local client");
			}

			// The aspect ratio is the *consumer's* - a window wrote it - so it
			// survives a camera change. Read first and kept, exactly as
			// `SetCurrentCamera` does; clearing it would make the next resolved
			// frame use a ratio of one and stretch every view.
			scene::ActiveCamera active;
			if (const auto *existing = store.Resource<scene::ActiveCamera>(); existing != nullptr) {
				active = *existing;
			}

			// `null` and `undefined` both detach. Detaching is a real operation:
			// a script tearing down a cutscene camera wants the world to have
			// none rather than to keep pointing at a row it is about to destroy.
			if (JS_IsNull(value) || JS_IsUndefined(value)) {
				active.Entity = ecs::NULL_ENTITY;
				store.SetResource(active);
				return JS_UNDEFINED;
			}

			const Entity camera = JsEntityOf(context, value);

			// Refused when the instance carries no `Camera`, rather than accepted
			// and then skipped by every consumer: each resolves its own matrices
			// from the row this names and gives up on a row with no lens, so the
			// symptom would be a view that stopped following anything with
			// nothing reporting why.
			if (camera == ecs::NULL_ENTITY || store.Get<scene::Camera>(camera) == nullptr) {
				return JS_ThrowTypeError(context, "CurrentCamera must be an instance carrying a Camera");
			}

			active.Entity = camera;
			store.SetResource(active);
			return JS_UNDEFINED;
		}
	}

	bool ReadAnyJsEnumValue(JSContext *context, JSValueConst value, EnumMember &out) {
		const auto *item =
			static_cast<const EnumItemPayload *>(JS_GetOpaque(value, JsOf(context).EnumItemClass));
		if (item == nullptr) return false;
		out = {item->Enum, item->Member};
		return true;
	}

	JSValue MakeJsEnumItem(JSContext *context, core::Name enumName, core::Name member) {
		// **A wrapper rather than a move, because the class id, the payload and
		// the finaliser are all this translation unit's.** What is outside is one
		// caller - the input pump, which hands a bound action's handler
		// `Enum.UserInputState.Begin` - and a second way to build an `EnumItem`
		// is exactly the kind of duplicate `ReadEnumValueImpl` already exists to
		// avoid on the way in.
		return MakeEnumItem(context, enumName, member);
	}

	void
	OpenJsBindings(JSContext *context, ecs::Store &store, const HostRole &role, ScriptCapabilities access) {
		auto *bound = new JsContext();
		bound->World = &store;
		bound->Role = role;
		bound->ClientFallback.Studio = role.Studio;
		bound->Access = access;
		bound->Js = context;
		JS_SetContextOpaque(context, bound);

		// **Before anything builds a prototype.** `PrototypeFor` chains every
		// class prototype behind `__instanceMethods` and caches what it builds,
		// so a prototype made before that object existed kept a plain one for
		// the life of the VM - which is what left the `workspace` global below
		// with no `IsA`, no `GetChildren` and no signals.
		InstallJsInstanceMethods(context);

		JSRuntime *runtime = JS_GetRuntime(context);

		// Classes exist so an object of the wrong kind is caught by the VM
		// rather than by a cast that happens to line up - `Vector3` and
		// `Color3` are three floats each.
		static const JSClassDef instanceClass = {
			"Instance",
			[](JSRuntime *, JSValue value) {
				JSClassID id = 0;
				delete static_cast<Entity *>(JS_GetAnyOpaque(value, &id));
			},
			nullptr,
			nullptr,
			nullptr
		};
		// **`JS_GetAnyOpaque`, not `JS_GetOpaque(value, 0)`** - and that was a
		// real leak rather than a style point. A finalizer cannot capture, so
		// it has no way to name the class id it was registered under, and
		// `JS_GetOpaque` returns null whenever the id does not match. Passing
		// zero therefore freed nothing: every `Vector3` a script constructed
		// leaked its payload, silently, because the object itself was collected
		// correctly and only the twelve bytes behind it were not.
		static const JSClassDef vectorClass = {
			"Vector3",
			[](JSRuntime *, JSValue value) {
				JSClassID id = 0;
				delete static_cast<core::Vector3 *>(JS_GetAnyOpaque(value, &id));
			},
			nullptr,
			nullptr,
			nullptr
		};
		static const JSClassDef colourClass = {
			"Color3",
			[](JSRuntime *, JSValue value) {
				JSClassID id = 0;
				delete static_cast<core::Color3 *>(JS_GetAnyOpaque(value, &id));
			},
			nullptr,
			nullptr,
			nullptr
		};
		static const JSClassDef frameClass = {
			"CFrame",
			[](JSRuntime *, JSValue value) {
				JSClassID id = 0;
				delete static_cast<core::CFrame *>(JS_GetAnyOpaque(value, &id));
			},
			nullptr,
			nullptr,
			nullptr
		};

		static const JSClassDef enumItemClass = {
			"EnumItem",
			[](JSRuntime *, JSValue value) {
				JSClassID id = 0;
				delete static_cast<EnumItemPayload *>(JS_GetAnyOpaque(value, &id));
			},
			nullptr,
			nullptr,
			nullptr
		};

		JS_NewClassID(runtime, &bound->EnumItemClass);
		JS_NewClass(runtime, bound->EnumItemClass, &enumItemClass);

		JS_NewClassID(runtime, &bound->InstanceClass);
		JS_NewClassID(runtime, &bound->Vector3Class);
		JS_NewClassID(runtime, &bound->Color3Class);
		JS_NewClassID(runtime, &bound->CFrameClass);

		JS_NewClass(runtime, bound->InstanceClass, &instanceClass);
		JS_NewClass(runtime, bound->Vector3Class, &vectorClass);
		JS_NewClass(runtime, bound->Color3Class, &colourClass);
		JS_NewClass(runtime, bound->CFrameClass, &frameClass);

		JSValue global = JS_GetGlobalObject(context);

		// Vector3
		{
			JSValue proto = JS_NewObject(context);
			static const JSCFunctionListEntry fields[] = {
				JS_CGETSET_MAGIC_DEF("X", Vector3Get, nullptr, static_cast<int>(Axis::X)),
				JS_CGETSET_MAGIC_DEF("Y", Vector3Get, nullptr, static_cast<int>(Axis::Y)),
				JS_CGETSET_MAGIC_DEF("Z", Vector3Get, nullptr, static_cast<int>(Axis::Z)),
				JS_CGETSET_MAGIC_DEF(
					"Magnitude", Vector3Derived, nullptr, static_cast<int>(Vector3Derivation::Magnitude)
				),
				JS_CGETSET_MAGIC_DEF(
					"Unit", Vector3Derived, nullptr, static_cast<int>(Vector3Derivation::Unit)
				),
				JS_CFUNC_DEF("add", 1, Vector3Add),
				JS_CFUNC_DEF("sub", 1, Vector3Sub),
				JS_CFUNC_DEF("mul", 1, Vector3Mul),
				JS_CFUNC_MAGIC_DEF("div", 1, Vector3Divide, static_cast<int>(Vector3Division::Divide)),
				JS_CFUNC_MAGIC_DEF("idiv", 1, Vector3Divide, static_cast<int>(Vector3Division::FloorDivide)),
				JS_CFUNC_MAGIC_DEF("neg", 0, Vector3Unary, static_cast<int>(VectorUnary::Negate)),
				JS_CFUNC_DEF("Equals", 1, Vector3Equals),
				JS_CFUNC_MAGIC_DEF("Abs", 0, Vector3Unary, static_cast<int>(VectorUnary::Abs)),
				JS_CFUNC_MAGIC_DEF("Ceil", 0, Vector3Unary, static_cast<int>(VectorUnary::Ceil)),
				JS_CFUNC_MAGIC_DEF("Floor", 0, Vector3Unary, static_cast<int>(VectorUnary::Floor)),
				JS_CFUNC_MAGIC_DEF("Sign", 0, Vector3Unary, static_cast<int>(VectorUnary::Sign)),
				JS_CFUNC_MAGIC_DEF("Cross", 1, Vector3Pair, static_cast<int>(VectorPair::Cross)),
				JS_CFUNC_MAGIC_DEF("Max", 1, Vector3Pair, static_cast<int>(VectorPair::Max)),
				JS_CFUNC_MAGIC_DEF("Min", 1, Vector3Pair, static_cast<int>(VectorPair::Min)),
				JS_CFUNC_DEF("Dot", 1, Vector3Dot),
				JS_CFUNC_DEF("Angle", 2, Vector3Angle),
				JS_CFUNC_DEF("FuzzyEq", 2, Vector3FuzzyEq),
				JS_CFUNC_DEF("Lerp", 2, Vector3Lerp),
			};

			// **`std::size` rather than the count written out again.** The list
			// was nine entries and the literal `9` beside it, which is the kind
			// of pair that stops agreeing the moment somebody appends a method -
			// and the failure is a method that silently does not exist.
			JS_SetPropertyFunctionList(context, proto, fields, static_cast<int>(std::size(fields)));
			JS_SetClassProto(context, bound->Vector3Class, proto);

			JSValue table = JS_NewObject(context);
			JS_SetPropertyStr(context, table, "new", JS_NewCFunction(context, Vector3New, "new", 3));
			JS_SetPropertyStr(
				context,
				table,
				"FromNormalId",
				JS_NewCFunction(context, Vector3FromNormalId, "FromNormalId", 1)
			);
			JS_SetPropertyStr(
				context, table, "FromAxis", JS_NewCFunction(context, Vector3FromAxis, "FromAxis", 1)
			);

			// **The same five constants the Luau surface carries, spelled the same
			// way.** Two bindings over one engine is exactly the drift a declared
			// property prevents for components, and there is no such mechanism for
			// a library constant - so the only thing keeping `Vector3.zero`
			// meaning the same in both languages is that both are written here and
			// in `LuauValues.cpp` from `core::Vector3`'s own members.
			//
			// Lowercase, because Roblox's are. `LuauValues.cpp` carries the argument.
			JS_SetPropertyStr(context, table, "zero", MakeVector3(context, core::Vector3::Zero));
			JS_SetPropertyStr(context, table, "one", MakeVector3(context, core::Vector3::One));
			JS_SetPropertyStr(context, table, "xAxis", MakeVector3(context, core::Vector3::XAxis));
			JS_SetPropertyStr(context, table, "yAxis", MakeVector3(context, core::Vector3::YAxis));
			JS_SetPropertyStr(context, table, "zAxis", MakeVector3(context, core::Vector3::ZAxis));
			JS_SetPropertyStr(context, global, "Vector3", table);
		}

		// Color3
		{
			JSValue proto = JS_NewObject(context);
			static const JSCFunctionListEntry fields[] = {
				JS_CGETSET_MAGIC_DEF("R", Color3Get, nullptr, static_cast<int>(Axis::X)),
				JS_CGETSET_MAGIC_DEF("G", Color3Get, nullptr, static_cast<int>(Axis::Y)),
				JS_CGETSET_MAGIC_DEF("B", Color3Get, nullptr, static_cast<int>(Axis::Z)),
				JS_CFUNC_DEF("Equals", 1, Color3Equals),
				JS_CFUNC_DEF("ToHSV", 0, Color3ToHsv),
				JS_CFUNC_DEF("ToHex", 0, Color3ToHex),
				JS_CFUNC_DEF("Lerp", 2, Color3Lerp),
			};
			JS_SetPropertyFunctionList(context, proto, fields, std::size(fields));
			JS_SetClassProto(context, bound->Color3Class, proto);

			JSValue table = JS_NewObject(context);
			JS_SetPropertyStr(context, table, "new", JS_NewCFunction(context, Color3New, "new", 3));
			JS_SetPropertyStr(
				context, table, "fromRGB", JS_NewCFunction(context, Color3FromRgb, "fromRGB", 3)
			);
			JS_SetPropertyStr(
				context, table, "fromHSV", JS_NewCFunction(context, Color3FromHsv, "fromHSV", 3)
			);
			JS_SetPropertyStr(
				context, table, "fromHex", JS_NewCFunction(context, Color3FromHex, "fromHex", 1)
			);
			JS_SetPropertyStr(
				context, table, "toHSV", JS_NewCFunction(context, Color3ToHsvStatic, "toHSV", 1)
			);
			JS_SetPropertyStr(context, global, "Color3", table);
		}

		// CFrame
		{
			JSValue proto = JS_NewObject(context);
			JS_SetPropertyStr(context, proto, "mul", JS_NewCFunction(context, CFrameMul, "mul", 1));

			// Each row's magic is an enumerator of `CFrameField`,
			// `CFrameFrameMethod` or `CFramePointMethod`, the selectors the
			// switches in those getters read.
			static const JSCFunctionListEntry fields[] = {
				JS_CGETSET_MAGIC_DEF("Position", CFrameGet, nullptr, static_cast<int>(CFrameField::Position)),
				JS_CGETSET_MAGIC_DEF("X", CFrameGet, nullptr, static_cast<int>(CFrameField::X)),
				JS_CGETSET_MAGIC_DEF("Y", CFrameGet, nullptr, static_cast<int>(CFrameField::Y)),
				JS_CGETSET_MAGIC_DEF("Z", CFrameGet, nullptr, static_cast<int>(CFrameField::Z)),
				JS_CGETSET_MAGIC_DEF("Rotation", CFrameGet, nullptr, static_cast<int>(CFrameField::Rotation)),
				JS_CGETSET_MAGIC_DEF(
					"RightVector", CFrameGet, nullptr, static_cast<int>(CFrameField::RightVector)
				),
				JS_CGETSET_MAGIC_DEF(
					"XVector", CFrameGet, nullptr, static_cast<int>(CFrameField::RightVector)
				),
				JS_CGETSET_MAGIC_DEF("UpVector", CFrameGet, nullptr, static_cast<int>(CFrameField::UpVector)),
				JS_CGETSET_MAGIC_DEF("YVector", CFrameGet, nullptr, static_cast<int>(CFrameField::UpVector)),
				JS_CGETSET_MAGIC_DEF(
					"LookVector", CFrameGet, nullptr, static_cast<int>(CFrameField::LookVector)
				),
				JS_CGETSET_MAGIC_DEF("ZVector", CFrameGet, nullptr, static_cast<int>(CFrameField::ZVector)),

				JS_CFUNC_MAGIC_DEF("Inverse", 0, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::Inverse)),
				JS_CFUNC_MAGIC_DEF(
					"Orthonormalize", 0, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::Orthonormalize)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToWorldSpace", 1, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::ToWorldSpace)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToObjectSpace", 1, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::ToObjectSpace)
				),
				JS_CFUNC_MAGIC_DEF("Lerp", 2, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::Lerp)),
				JS_CFUNC_MAGIC_DEF(
					"AngleBetween", 1, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::AngleBetween)
				),
				JS_CFUNC_MAGIC_DEF("FuzzyEq", 2, CFrameFrameOp, static_cast<int>(CFrameFrameMethod::FuzzyEq)),

				JS_CFUNC_MAGIC_DEF(
					"PointToWorldSpace",
					1,
					CFramePointOp,
					static_cast<int>(CFramePointMethod::PointToWorldSpace)
				),
				JS_CFUNC_MAGIC_DEF(
					"PointToObjectSpace",
					1,
					CFramePointOp,
					static_cast<int>(CFramePointMethod::PointToObjectSpace)
				),
				JS_CFUNC_MAGIC_DEF(
					"VectorToWorldSpace",
					1,
					CFramePointOp,
					static_cast<int>(CFramePointMethod::VectorToWorldSpace)
				),
				JS_CFUNC_MAGIC_DEF(
					"VectorToObjectSpace",
					1,
					CFramePointOp,
					static_cast<int>(CFramePointMethod::VectorToObjectSpace)
				),

				JS_CFUNC_MAGIC_DEF(
					"ToEulerAnglesXYZ", 0, CFrameToAngles, static_cast<int>(CFrameAngles::EulerXYZ)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToEulerAnglesYXZ", 0, CFrameToAngles, static_cast<int>(CFrameAngles::EulerYXZ)
				),
				JS_CFUNC_MAGIC_DEF(
					"ToOrientation", 0, CFrameToAngles, static_cast<int>(CFrameAngles::EulerYXZ)
				),

				JS_CFUNC_DEF("GetComponents", 0, CFrameComponents),
				JS_CFUNC_DEF("components", 0, CFrameComponents),
				JS_CFUNC_DEF("ToAxisAngle", 0, CFrameToAxisAngle),
				JS_CFUNC_DEF("add", 1, CFrameAdd),
				JS_CFUNC_DEF("sub", 1, CFrameSub),
			};
			JS_SetPropertyFunctionList(context, proto, fields, static_cast<int>(std::size(fields)));
			JS_SetClassProto(context, bound->CFrameClass, proto);

			JSValue table = JS_NewObject(context);
			const struct {
				const char *Name;
				JSCFunction *Function;
				int Arity;
			} constructors[] = {
				{"new", CFrameNew, 3},

				// **`Angles` is X-Y-Z from v0.18**, which is what Roblox means
				// by it. It was bound to the Y-X-Z composition, so a pasted
				// script turned the wrong way whenever it named two axes at
				// once. That one is still here under Roblox's two names for it.
				{"Angles", CFrameEulerXYZ, 3},
				{"fromEulerAnglesXYZ", CFrameEulerXYZ, 3},
				{"fromEulerAnglesYXZ", CFrameEulerYXZ, 3},
				{"fromOrientation", CFrameEulerYXZ, 3},

				{"lookAt", CFrameLookAt, 3},
				{"lookAlong", CFrameLookAlong, 3},
				{"fromAxisAngle", CFrameFromAxisAngle, 2},
				{"fromMatrix", CFrameFromMatrix, 4},
				{"fromRotationBetweenVectors", CFrameFromRotationBetween, 2},
			};
			for (const auto &entry : constructors) {
				JS_SetPropertyStr(
					context,
					table,
					entry.Name,
					JS_NewCFunction(context, entry.Function, entry.Name, entry.Arity)
				);
			}

			// `CFrame.identity`, a value rather than a function. Roblox has it,
			// and it does not read the same as `CFrame.new()`: one says "no
			// transform", the other says "one I am about to fill in".
			JS_SetPropertyStr(context, table, "identity", MakeCFrame(context, core::CFrame()));

			JS_SetPropertyStr(context, global, "CFrame", table);
		}

		// Before anything constructs a `Postbox` - see `ServiceCatalogue.cpp` for what
		// happens otherwise, which is an abort in an unrelated test.
		world::RegisterMailboxTypes();

		// **No services here any more.** They are installed from the catalogue in
		// `OpenJsSurface`, which is the later of this language's two install
		// halves - see `ServiceCatalogue.hpp`. `world::RegisterMailboxTypes()`
		// above stays, because it must run before anything constructs a
		// `Postbox` and that is earlier than either walk.

		// `nil`, because this is a Roblox-shaped API and a Roblox author writes
		// `part.Parent = nil`. An alias for `null` rather than a third empty
		// value: JavaScript already has two and a third would be a footgun
		// wearing a familiar name.
		JS_SetPropertyStr(context, global, "nil", JS_NULL);

		// game
		{
			JSValue table = JS_NewObject(context);
			JS_SetPropertyStr(
				context, table, "GetService", JS_NewCFunction(context, GetService, "GetService", 1)
			);

			// Which server this script is standing on - see the Luau side for why
			// a world's name is what `JobId` answers with. Getters, because a
			// client learns the name of the world it mirrors when it is admitted.
			static const JSCFunctionListEntry identity[] = {
				JS_CGETSET_DEF("JobId", GameJobId, nullptr),
				JS_CGETSET_DEF("PlaceId", GamePlaceId, nullptr),
				JS_CGETSET_DEF("PrivateServerId", GamePrivateServerId, nullptr),
			};
			JS_SetPropertyFunctionList(context, table, identity, 3);
			// Behind its own members, what any instance answers. Each reads `game`
			// as `DATA_MODEL`.
			JSValue methods = JS_GetPropertyStr(context, global, "__instanceMethods");
			(void)JS_SetPrototype(context, table, methods);
			JS_FreeValue(context, methods);
			JS_DefinePropertyValueStr(context, table, "Parent", JS_NULL, JS_PROP_ENUMERABLE);
			JS_DefinePropertyValueStr(
				context, table, "Name", JS_NewString(context, DATA_MODEL_NAME), JS_PROP_ENUMERABLE
			);
			JS_DefinePropertyValueStr(
				context, table, "ClassName", JS_NewString(context, DATA_MODEL_CLASS), JS_PROP_ENUMERABLE
			);

			bound->Game = JS_DupValue(context, table);
			JS_SetPropertyStr(context, global, "game", table);
		}

		// EnumItem's prototype, and `Enum` as a getter.
		{
			JSValue proto = JS_NewObject(context);
			static const JSCFunctionListEntry fields[] = {
				JS_CGETSET_MAGIC_DEF("Name", EnumItemGet, nullptr, static_cast<int>(EnumItemField::Name)),
				JS_CGETSET_MAGIC_DEF(
					"EnumType", EnumItemGet, nullptr, static_cast<int>(EnumItemField::EnumType)
				),
			};
			JS_SetPropertyFunctionList(context, proto, fields, 2);
			JS_SetPropertyStr(
				context, proto, "Equals", JS_NewCFunction(context, EnumItemEquals, "Equals", 1)
			);
			JS_SetPropertyStr(
				context, proto, "toString", JS_NewCFunction(context, EnumItemToString, "toString", 0)
			);
			JS_SetClassProto(context, bound->EnumItemClass, proto);

			// A **getter**, not a value, and the cast is how QuickJS spells one:
			// `JS_CFUNC_getter` takes `(ctx, this)` rather than the generic
			// argc/argv form, so the pointer is reinterpreted at registration
			// exactly as the header's own `JS_CGETSET_DEF` macro does.
			const JSAtom name = JS_NewAtom(context, "Enum");
			JS_DefinePropertyGetSet(
				context,
				global,
				name,
				JS_NewCFunction2(
					context,
					reinterpret_cast<JSCFunction *>(reinterpret_cast<void *>(EnumGet)),
					"Enum",
					0,
					JS_CFUNC_getter,
					0
				),
				JS_UNDEFINED,
				JS_PROP_CONFIGURABLE
			);
			JS_FreeAtom(context, name);
		}

		// Instance
		JS_SetPropertyStr(
			context, global, "Instance", MakeJsInstanceConstructor(context, role.Client && !role.Server)
		);

		// workspace - **this world's `Workspace` service**, and until v0.7 it
		// was a plain object standing for the world itself. `LuauBindings.hpp`
		// carries the whole reason the two were collapsed; the short version is
		// that a world now has a real `Workspace` instance, keeping both meant
		// two answers to "what is in the scene", and the renderer listened to
		// neither.
		{
			// Idempotent, and here so that a world always has one. A replica is
			// not asked at all - see the Luau `OpenWorkspace`, which does the
			// same for the same reason.
			Entity workspace = store.AdoptOnly() ? scene::WorkspaceOf(store) : scene::InstallServices(store);
			if (workspace == ecs::NULL_ENTITY) {
				workspace = scene::WorkspaceOf(store);
			}

			// Built out rather than through `MakeJsInstance`, which seals the
			// object before returning it - and this one takes `Raycast` first.
			// Everything else about it is an ordinary instance: same class,
			// same prototype, same opaque entity, so `IsA`, `GetChildren` and
			// every declared property arrive through the chain rather than
			// being listed again here.
			// Class registration does not furnish a replica. Its builtin must still
			// expose instance methods before the first authoritative scene arrives.
			(void)scene::ServiceClass();
			const auto id = ecs::Classes::Find(Name("Workspace"));
			JSValue proto = PrototypeFor(context, id, workspace);
			JSValue world = JS_NewObjectProtoClass(context, proto, static_cast<int>(bound->InstanceClass));
			JS_FreeValue(context, proto);
			JS_SetOpaque(world, new Entity(workspace));

			// **Before the seal**, because a sealed object cannot take a method
			// - nor an accessor, which is what made `CurrentCamera`'s absence
			// silent rather than loud.
			InstallJsQueries(context, global, world);

			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_DEF("CurrentCamera", CurrentCameraGet, CurrentCameraSet),
			};
			JS_SetPropertyFunctionList(context, world, members, 1);

			JS_PreventExtensions(context, world);

			bound->Workspace = JS_DupValue(context, world);
			JSValue game = JS_GetPropertyStr(context, global, "game");
			JS_DefinePropertyValueStr(context, game, "Workspace", JS_DupValue(context, world), 0);
			JS_FreeValue(context, game);
			JS_SetPropertyStr(context, global, "workspace", world);
		}

		// SoundService, the world's instance of that class. Built here rather than
		// on first use so `GetService` finds one object, and in a replica before
		// its services arrive.
		{
			const Entity service = scene::SoundServiceOf(store);
			JSValue proto = PrototypeFor(context, ecs::Classes::Find(Name("SoundService")), service);
			JSValue object = JS_NewObjectProtoClass(context, proto, static_cast<int>(bound->InstanceClass));
			JS_FreeValue(context, proto);
			JS_SetOpaque(object, new Entity(service));
			JS_PreventExtensions(context, object);
			bound->SoundService = JS_DupValue(context, object);
			JS_SetPropertyStr(context, global, "SoundService", object);
		}

		JS_SetPropertyStr(context, global, "print", JS_NewCFunction(context, Print, "print", 1));

		JS_FreeValue(context, global);
	}

	void CloseJsBindings(JSContext *context) {
		auto *bound = static_cast<JsContext *>(JS_GetContextOpaque(context));
		if (bound == nullptr) {
			return;
		}

		for (JSValue &held : bound->Owned) {
			JS_FreeValue(context, held);
		}
		for (auto &entry : bound->Prototypes) {
			JS_FreeValue(context, entry.second);
		}
		for (const auto &[contact, finger] : bound->TouchObjects)
			JS_FreeValue(context, finger);
		for (const auto &[key, item] : bound->EnumItems)
			JS_FreeValue(context, item);
		for (const auto &[source, origin] : bound->SourceOrigins)
			JS_FreeAtom(context, source);
		JS_FreeValue(context, bound->Workspace);
		JS_FreeValue(context, bound->SoundService);
		JS_FreeValue(context, bound->Game);

		// **The store's change listeners go before the VM does.** They capture
		// the queue, and a store that outlives the runtime would otherwise call
		// into freed memory at its next barrier - which is the ordinary case,
		// because a world is destroyed after the scripts that built it.
		if (bound->World != nullptr) {
			bound->Changes.Detach(*bound->World);
		}

		// Every retained callable, whatever holds its reference. One loop
		// because `Callables` is where they all actually live; the tables above
		// hold integers into it.
		for (auto &callable : bound->Callables) {
			JS_FreeValue(context, callable.Value);
		}

		JS_SetContextOpaque(context, nullptr);
		delete bound;
	}

	std::string PumpJsHeartbeat(JSContext *context, float delta) {
		JSValue argument = JS_NewFloat64(context, delta);
		const std::string failure =
			FireJsSignal(context, SignalKind::Heartbeat, ecs::NULL_ENTITY, 1, &argument);
		JS_FreeValue(context, argument);
		return failure;
	}

	std::string PumpJsRenderStepped(JSContext *context, float delta) {
		std::string firstError;
		// Copied first: a bound function may bind or unbind. One that threw is
		// reported and the frame goes on, as `PumpRenderStepped` does.
		const std::span<const RenderStepBinding> entries = JsOf(context).RenderSteps.Entries();
		const std::vector<RenderStepBinding> bound(entries.begin(), entries.end());
		for (const RenderStepBinding &binding : bound) {
			if (!JsCallbackAlive(context, binding.Callback)) continue;
			JSValue step = JS_NewFloat64(context, delta);
			JSValue result = InvokeJsCallback(context, binding.Callback, 1, &step);
			if (JS_IsException(result)) {
				JSValue thrown = JS_GetException(context);
				std::string failure = ReportJsFailure(context, thrown);
				JS_FreeValue(context, thrown);
				if (firstError.empty()) firstError = std::move(failure);
			}
			JS_FreeValue(context, result);
			JS_FreeValue(context, step);
		}
		JSValue argument = JS_NewFloat64(context, delta);
		const std::string failure =
			FireJsSignal(context, SignalKind::RenderStepped, ecs::NULL_ENTITY, 1, &argument);
		JS_FreeValue(context, argument);
		return firstError.empty() ? failure : firstError;
	}

	std::string PumpJsDeliveries(JSContext *context, ecs::Store &store) {
		auto *bound = static_cast<JsContext *>(JS_GetContextOpaque(context));
		if (bound == nullptr) {
			return {};
		}

		const world::Postbox box(store);
		const auto deliveries = box.Deliveries();
		if (deliveries.empty()) {
			return {};
		}

		std::string firstError;

		for (const world::Delivery &delivery : deliveries) {
			// **A reply first**, because a suspended script is waiting on it and
			// a subscriber is not. Both are barrier deliveries and both are legal
			// resume sources; the order is stated so a world whose script both
			// published and awaited sees them the same way twice.
			if (delivery.Reply.Expected()) {
				const auto waiting = bound->AwaitedTickets.find(delivery.Reply.Value);
				if (waiting == bound->AwaitedTickets.end()) {
					continue;
				}

				const CallbackRef resolver = waiting->second;
				bound->AwaitedTickets.erase(waiting);

				// `{ Value, Status, Version }` in one object, because a promise
				// resolves with a single value. §5's rule is that each refusal
				// has to be something a script can see, so the status rides
				// beside the value rather than being swallowed.
				JSValue reply = JS_NewObject(context);

				JSValue value = JS_NULL;
				if (delivery.Status == world::BusStatus::Ok && !delivery.Payload.empty()) {
					ScriptValue decoded;
					if (Decode(delivery.Payload, decoded) == CodecStatus::Ok) {
						value = FromScriptValue(context, decoded);
					}
				}

				JS_SetPropertyStr(context, reply, "Value", value);
				JS_SetPropertyStr(
					context, reply, "Status", JS_NewString(context, DescribeStatus(delivery.Status))
				);
				JS_SetPropertyStr(
					context, reply, "Version", JS_NewFloat64(context, static_cast<double>(delivery.Version))
				);

				JSValue result = InvokeJsCallback(context, resolver, 1, &reply);
				if (JS_IsException(result)) {
					JSValue thrown = JS_GetException(context);
					if (firstError.empty()) {
						if (const char *text = JS_ToCString(context, thrown); text != nullptr) {
							firstError = text;
							JS_FreeCString(context, text);
						}
					}
					JS_FreeValue(context, thrown);
				}

				JS_FreeValue(context, result);
				JS_FreeValue(context, reply);
				Release(context, resolver);
				continue;
			}

			// **A channel message goes to the channel's own connections**, which
			// is one `SignalKind` with no subject filtered by name - the trick
			// `getPropertyChangedSignal` and `getAttributeChangedSignal` are
			// already on. Without the filter every listener in this world would
			// hear every channel it had opened, which is the traffic separation
			// `CrossWorldService` exists to provide.
			//
			// **Absent until v0.16, which is why the service could not be bound
			// here.** `CrossWorldService` is described once now and both
			// languages install it; a channel signal this pump never fired would
			// have been a signal that exists and is silent, which reads as a
			// broken engine rather than an unfinished one.
			if (delivery.Bus == world::BusKind::Channel) {
				JSValue arguments[2];

				ScriptValue decoded;
				arguments[0] = Decode(delivery.Payload, decoded) == CodecStatus::Ok
								   ? FromScriptValue(context, decoded)
								   : JS_NULL;

				// **The sender's name, second, which is what makes a channel a
				// channel.** A topic subscriber is told which topic; a channel
				// receiver already knows the channel - it named it to get this
				// handle - and what it cannot know is who to answer.
				const std::string_view from = delivery.From.Text();
				arguments[1] = JS_NewStringLen(context, from.data(), from.size());

				std::string failure = FireJsSignal(
					context, SignalKind::CrossWorldMessage, ecs::NULL_ENTITY, 2, arguments, delivery.Key
				);
				if (!failure.empty() && firstError.empty()) {
					firstError = std::move(failure);
				}

				JS_FreeValue(context, arguments[0]);
				JS_FreeValue(context, arguments[1]);
				continue;
			}

			if (delivery.Bus != world::BusKind::Messaging || bound->Subscriptions.Empty()) {
				continue;
			}

			// **From `TopicSubscriptions` rather than a map of this file's**,
			// which is the same list `MessagingService.SubscribeAsync` writes in
			// either language. What stays this file's is the lines that *call*
			// one.
			const std::string_view topic = delivery.Key.Text();
			const std::span<const CallbackRef> listeners = bound->Subscriptions.Listeners(topic);
			if (listeners.empty()) {
				continue;
			}

			JSValue arguments[2];

			// **Decoded through the shared codec**, so a table published from
			// Luau arrives as an object here. v0.5 handed over a raw string
			// because the codec did not exist.
			ScriptValue decoded;
			arguments[0] = Decode(delivery.Payload, decoded) == CodecStatus::Ok
							   ? FromScriptValue(context, decoded)
							   : JS_NULL;
			arguments[1] = JS_NewStringLen(context, topic.data(), topic.size());

			for (const CallbackRef callback : listeners) {
				JSValue result = InvokeJsCallback(context, callback, 2, arguments);
				if (JS_IsException(result)) {
					JSValue thrown = JS_GetException(context);
					if (firstError.empty()) {
						if (const char *text = JS_ToCString(context, thrown); text != nullptr) {
							firstError = text;
							JS_FreeCString(context, text);
						}
					}
					JS_FreeValue(context, thrown);
				}
				JS_FreeValue(context, result);
			}

			JS_FreeValue(context, arguments[0]);
			JS_FreeValue(context, arguments[1]);
		}
		return firstError;
	}
}
