// The datatype vocabulary and the raycast query, in JavaScript.
//
// The twin of `LuauDatatypes.cpp` and `LuauQuery.cpp`, split off from
// `JsSurface.cpp` for the reason that file was split from `JsBindings.cpp`:
// these are value types and a query's filter, and they are reviewed against
// `core/types/` rather than against the class table.
//
// **The two store services used to be here too, and are not any more.** They are
// `ServiceSurface`s in `BusServices.cpp` now - one description both languages
// install - which is what `ScriptCall::Await` was added for: the promise this
// file used to build is what the JavaScript adapter answers a suspension with.
//
// **Every type here is the same C++ value the Luau side wraps.** `Region3` is a
// `core::AABB` and `Ray` a `core::Ray`, because the engine already had both;
// `Random` is a counter over `core::Random`, because that generator is indexed
// rather than streamed. Two bindings over one set of types is the whole reason
// "identical bytes from both VMs" is achievable at all.

#include "JsBindings.hpp"

#include <engine/core/Random.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/TweenInfo.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/RainExposure.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/WorldQueries.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using core::AABB;
		using core::ColorKeypoint;
		using core::ColorSequence;
		using core::EasingDirection;
		using core::EasingStyle;
		using core::NumberKeypoint;
		using core::NumberRange;
		using core::NumberSequence;
		using core::Ray;
		using core::Rect;
		using core::TweenInfo;
		using core::UDim;
		using core::UDim2;
		using core::Vector2;

		double Arg(JSContext *context, int argc, JSValueConst *argv, int index, double fallback = 0.0) {
			if (index >= argc) {
				return fallback;
			}

			double value = fallback;
			if (JS_ToFloat64(context, &value, argv[index]) != 0) {
				return fallback;
			}
			return value;
		}

		float Real(JSContext *context, int argc, JSValueConst *argv, int index, double fallback = 0.0) {
			return static_cast<float>(Arg(context, argc, argv, index, fallback));
		}

		template <class T> JSValue Wrap(JSContext *context, JSClassID id, const T &value) {
			JSValue object = JS_NewObjectClass(context, static_cast<int>(id));
			if (JS_IsException(object)) {
				return object;
			}
			JS_SetOpaque(object, new T(value));
			return object;
		}

		template <class T> T *Unwrap(JSContext *context, JSValueConst value, JSClassID id) {
			auto *held = static_cast<T *>(JS_GetOpaque2(context, value, id));
			if (held == nullptr) {
				JS_FreeValue(context, JS_GetException(context));
			}
			return held;
		}

		template <class T> void Free(JSRuntime *, JSValue value) {
			JSClassID id = 0;
			delete static_cast<T *>(JS_GetAnyOpaque(value, &id));
		}

		// --- Vector2 ---------------------------------------------------------

		// Which `Vector2` getter a `JS_CGETSET_MAGIC_DEF` row stands for.
		enum class Vector2Field { X, Y, Magnitude };

		JSValue Vector2Get(JSContext *context, JSValueConst self, int magic) {
			const Vector2 *value = Unwrap<Vector2>(context, self, JsOf(context).Vector2Class);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Vector2");
			}

			switch (static_cast<Vector2Field>(magic)) {
			case Vector2Field::X:
				return JS_NewFloat64(context, value->X);
			case Vector2Field::Y:
				return JS_NewFloat64(context, value->Y);
			case Vector2Field::Magnitude:
				return JS_NewFloat64(context, value->Magnitude());
			}
			return JS_UNDEFINED;
		}

		JSValue Vector2Unit(JSContext *context, JSValueConst self) {
			const Vector2 *value = Unwrap<Vector2>(context, self, JsOf(context).Vector2Class);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Vector2");
			}
			return Wrap(context, JsOf(context).Vector2Class, value->Unit());
		}

		// `a.add(b)`, `a.mul(2)` - **methods, because JavaScript has no operator
		// overloading**. Luau writes `a + b` because Luau can, and neither
		// language is made to pretend it is the other.
		JSValue Vector2Add(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			const Vector2 *right = argc > 0 ? Unwrap<Vector2>(context, argv[0], bound.Vector2Class) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "add needs a Vector2");
			}
			return Wrap(context, bound.Vector2Class, *left + *right);
		}

		JSValue Vector2Sub(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			const Vector2 *right = argc > 0 ? Unwrap<Vector2>(context, argv[0], bound.Vector2Class) : nullptr;

			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "sub needs a Vector2");
			}
			return Wrap(context, bound.Vector2Class, *left - *right);
		}

		JSValue Vector2Mul(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "mul needs a number or a Vector2");
			}

			if (const Vector2 *right = Unwrap<Vector2>(context, argv[0], bound.Vector2Class);
				right != nullptr) {
				return Wrap(context, bound.Vector2Class, *left * *right);
			}
			return Wrap(context, bound.Vector2Class, *left * Real(context, argc, argv, 0, 1.0));
		}

		JSValue Vector2Equals(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			const Vector2 *right = argc > 0 ? Unwrap<Vector2>(context, argv[0], bound.Vector2Class) : nullptr;

			return JS_NewBool(context, left != nullptr && right != nullptr && *left == *right);
		}

		JSValue Vector2Div(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			if (left == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "div needs a number");
			}
			return Wrap(context, bound.Vector2Class, *left / Real(context, argc, argv, 0, 1.0));
		}

		JSValue Vector2Dot(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			const Vector2 *right = argc > 0 ? Unwrap<Vector2>(context, argv[0], bound.Vector2Class) : nullptr;
			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "Dot needs a Vector2");
			}
			return JS_NewFloat64(context, left->Dot(*right));
		}

		JSValue Vector2Lerp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const Vector2 *left = Unwrap<Vector2>(context, self, bound.Vector2Class);
			const Vector2 *right = argc > 0 ? Unwrap<Vector2>(context, argv[0], bound.Vector2Class) : nullptr;
			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "Lerp needs a Vector2");
			}
			return Wrap(context, bound.Vector2Class, left->Lerp(*right, Real(context, argc, argv, 1)));
		}

		// `Vector2.zero`, `one`, `xAxis` and `yAxis`, by `magic`.
		JSValue Vector2Constant(JSContext *context, JSValueConst, int magic) {
			const Vector2 values[] = {Vector2::Zero, Vector2::One, Vector2::XAxis, Vector2::YAxis};
			return Wrap(context, JsOf(context).Vector2Class, values[magic]);
		}

		JSValue Vector2New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Wrap(
				context,
				JsOf(context).Vector2Class,
				Vector2{Real(context, argc, argv, 0), Real(context, argc, argv, 1)}
			);
		}

		// --- UDim and UDim2 --------------------------------------------------

		// Which `UDimGet` row a `magic` value stands for.
		enum class UDimField { Scale, Offset };

		JSValue UDimGet(JSContext *context, JSValueConst self, int magic) {
			const UDim *value = Unwrap<UDim>(context, self, JsOf(context).UDimClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a UDim");
			}
			return JS_NewFloat64(
				context, static_cast<UDimField>(magic) == UDimField::Scale ? value->Scale : value->Offset
			);
		}

		JSValue UDimNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Wrap(
				context,
				JsOf(context).UDimClass,
				UDim{Real(context, argc, argv, 0), Real(context, argc, argv, 1)}
			);
		}

		// Which `UDim2Get` row a `magic` value stands for.
		enum class UDim2Field { X, Y };

		JSValue UDim2Get(JSContext *context, JSValueConst self, int magic) {
			JsContext &bound = JsOf(context);
			const UDim2 *value = Unwrap<UDim2>(context, self, bound.UDim2Class);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a UDim2");
			}
			return Wrap(
				context,
				bound.UDimClass,
				static_cast<UDim2Field>(magic) == UDim2Field::X ? value->X : value->Y
			);
		}

		JSValue UDim2Lerp(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);
			const UDim2 *left = Unwrap<UDim2>(context, self, bound.UDim2Class);
			const UDim2 *right = argc > 0 ? Unwrap<UDim2>(context, argv[0], bound.UDim2Class) : nullptr;
			if (left == nullptr || right == nullptr) {
				return JS_ThrowTypeError(context, "Lerp needs a UDim2");
			}
			return Wrap(context, bound.UDim2Class, left->Lerp(*right, Real(context, argc, argv, 1)));
		}

		JSValue UDim2New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			// Two `UDim`s or four numbers, as the Luau side takes.
			JsContext &bound = JsOf(context);
			if (argc > 1) {
				const UDim *x = Unwrap<UDim>(context, argv[0], bound.UDimClass);
				const UDim *y = Unwrap<UDim>(context, argv[1], bound.UDimClass);
				if (x != nullptr && y != nullptr) return Wrap(context, bound.UDim2Class, UDim2{*x, *y});
			}
			return Wrap(
				context,
				JsOf(context).UDim2Class,
				UDim2{
					Real(context, argc, argv, 0),
					Real(context, argc, argv, 1),
					Real(context, argc, argv, 2),
					Real(context, argc, argv, 3)
				}
			);
		}

		JSValue UDim2FromScale(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Wrap(
				context,
				JsOf(context).UDim2Class,
				UDim2{Real(context, argc, argv, 0), 0.0f, Real(context, argc, argv, 1), 0.0f}
			);
		}

		JSValue UDim2FromOffset(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Wrap(
				context,
				JsOf(context).UDim2Class,
				UDim2{0.0f, Real(context, argc, argv, 0), 0.0f, Real(context, argc, argv, 1)}
			);
		}

		// --- Rect ------------------------------------------------------------

		// Which `Rect` getter a `JS_CGETSET_MAGIC_DEF` row stands for.
		enum class RectField { Min, Max, Width, Height };

		JSValue RectGet(JSContext *context, JSValueConst self, int magic) {
			JsContext &bound = JsOf(context);
			const Rect *value = Unwrap<Rect>(context, self, bound.RectClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Rect");
			}

			switch (static_cast<RectField>(magic)) {
			case RectField::Min:
				return Wrap(context, bound.Vector2Class, value->Min);
			case RectField::Max:
				return Wrap(context, bound.Vector2Class, value->Max);
			case RectField::Width:
				return JS_NewFloat64(context, value->Width());
			case RectField::Height:
				return JS_NewFloat64(context, value->Height());
			}
			return JS_UNDEFINED;
		}

		JSValue RectNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			JsContext &bound = JsOf(context);

			// Two corners or four numbers, both of which Roblox accepts.
			if (argc > 0) {
				if (const Vector2 *min = Unwrap<Vector2>(context, argv[0], bound.Vector2Class);
					min != nullptr && argc > 1) {
					if (const Vector2 *max = Unwrap<Vector2>(context, argv[1], bound.Vector2Class);
						max != nullptr) {
						return Wrap(context, bound.RectClass, Rect{*min, *max});
					}
				}
			}

			return Wrap(
				context,
				bound.RectClass,
				Rect{
					Real(context, argc, argv, 0),
					Real(context, argc, argv, 1),
					Real(context, argc, argv, 2),
					Real(context, argc, argv, 3)
				}
			);
		}

		// --- Region3 ---------------------------------------------------------

		// Which `Region3Get` row a `magic` value stands for.
		enum class Region3Field { CFrame, Size };

		JSValue Region3Get(JSContext *context, JSValueConst self, int magic) {
			const AABB *value = Unwrap<AABB>(context, self, JsOf(context).Region3Class);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Region3");
			}

			if (static_cast<Region3Field>(magic) == Region3Field::CFrame) {
				// The centre with no rotation. An axis-aligned box has none, and
				// Roblox's `Region3.CFrame` is the same identity-rotation frame.
				return MakeCFrame(context, core::CFrame{value->Centre()});
			}
			return MakeVector3(context, value->Size());
		}

		JSValue Region3New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) {
				return JS_ThrowTypeError(context, "Region3.new needs two corners");
			}

			const core::Vector3 *min = AsVector3(context, argv[0]);
			const core::Vector3 *max = AsVector3(context, argv[1]);
			if (min == nullptr || max == nullptr) {
				return JS_ThrowTypeError(context, "Region3.new needs two Vector3s");
			}
			return Wrap(context, JsOf(context).Region3Class, AABB{*min, *max});
		}

		// --- NumberRange -----------------------------------------------------

		// Which `NumberRangeGet` row a `magic` value stands for.
		enum class NumberRangeField { Min, Max };

		JSValue NumberRangeGet(JSContext *context, JSValueConst self, int magic) {
			const NumberRange *value = Unwrap<NumberRange>(context, self, JsOf(context).NumberRangeClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a NumberRange");
			}
			return JS_NewFloat64(
				context,
				static_cast<NumberRangeField>(magic) == NumberRangeField::Min ? value->Minimum
																			  : value->Maximum
			);
		}

		JSValue NumberRangeNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const float minimum = Real(context, argc, argv, 0);
			const float maximum = argc > 1 ? Real(context, argc, argv, 1) : minimum;

			return Wrap(context, JsOf(context).NumberRangeClass, NumberRange{minimum, maximum});
		}

		// --- the sequences ---------------------------------------------------

		// A list's keypoint, when it is one of the two classes rather than an array.
		template <class T> const T *AsKeypoint(JSValueConst value, JSClassID id) {
			return static_cast<const T *>(JS_GetOpaque(value, id));
		}

		// Which keypoint getter a `JS_CGETSET_MAGIC_DEF` row stands for.
		enum class KeypointField { Time, Value, Envelope };

		JSValue NumberKeypointGet(JSContext *context, JSValueConst self, int magic) {
			const auto *value = AsKeypoint<NumberKeypoint>(self, JsOf(context).NumberKeypointClass);
			if (value == nullptr) return JS_ThrowTypeError(context, "not a NumberSequenceKeypoint");
			switch (static_cast<KeypointField>(magic)) {
			case KeypointField::Time:
				return JS_NewFloat64(context, value->Time);
			case KeypointField::Value:
				return JS_NewFloat64(context, value->Value);
			case KeypointField::Envelope:
				return JS_NewFloat64(context, value->Envelope);
			}
			return JS_UNDEFINED;
		}

		JSValue NumberKeypointNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return Wrap(
				context,
				JsOf(context).NumberKeypointClass,
				NumberKeypoint{
					Real(context, argc, argv, 0), Real(context, argc, argv, 1), Real(context, argc, argv, 2)
				}
			);
		}

		JSValue ColorKeypointGet(JSContext *context, JSValueConst self, int magic) {
			const auto *value = AsKeypoint<ColorKeypoint>(self, JsOf(context).ColorKeypointClass);
			if (value == nullptr) return JS_ThrowTypeError(context, "not a ColorSequenceKeypoint");
			return static_cast<KeypointField>(magic) == KeypointField::Time
					   ? JS_NewFloat64(context, value->Time)
					   : MakeColor3(context, value->Value);
		}

		JSValue ColorKeypointNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Color3 *colour = argc > 1 ? AsColor3(context, argv[1]) : nullptr;
			if (colour == nullptr)
				return JS_ThrowTypeError(context, "ColorSequenceKeypoint.new needs a time and a Color3");
			return Wrap(
				context,
				JsOf(context).ColorKeypointClass,
				ColorKeypoint{Real(context, argc, argv, 0), *colour}
			);
		}

		// `sequence.Keypoints`, as an array of keypoint objects.
		template <class Sequence>
		JSValue KeypointsOf(JSContext *context, const Sequence *sequence, JSClassID keypoint) {
			if (sequence == nullptr) return JS_ThrowTypeError(context, "not a sequence");
			JSValue list = JS_NewArray(context);
			for (uint32_t index = 0; index < sequence->Count; index++)
				DefineJsItem(context, list, index, Wrap(context, keypoint, sequence->Keypoints[index]));
			return list;
		}

		JSValue NumberSequenceKeypoints(JSContext *context, JSValueConst self) {
			const JsContext &bound = JsOf(context);
			return KeypointsOf(
				context,
				Unwrap<NumberSequence>(context, self, bound.NumberSequenceClass),
				bound.NumberKeypointClass
			);
		}

		JSValue ColorSequenceKeypoints(JSContext *context, JSValueConst self) {
			const JsContext &bound = JsOf(context);
			return KeypointsOf(
				context,
				Unwrap<ColorSequence>(context, self, bound.ColorSequenceClass),
				bound.ColorKeypointClass
			);
		}

		JSValue NumberSequenceEvaluate(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const NumberSequence *value =
				Unwrap<NumberSequence>(context, self, JsOf(context).NumberSequenceClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a NumberSequence");
			}
			return JS_NewFloat64(context, value->Evaluate(Real(context, argc, argv, 0)));
		}

		JSValue NumberSequenceNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			NumberSequence built;

			if (argc > 0 && JS_IsArray(argv[0])) {
				JSValue lengthValue = JS_GetPropertyStr(context, argv[0], "length");
				uint32_t length = 0;
				JS_ToUint32(context, &length, lengthValue);
				JS_FreeValue(context, lengthValue);

				for (uint32_t index = 0; index < length; index++) {
					JSValue entry = JS_GetPropertyUint32(context, argv[0], index);
					JSValue time = JS_GetPropertyUint32(context, entry, 0);
					JSValue value = JS_GetPropertyUint32(context, entry, 1);
					JSValue envelope = JS_GetPropertyUint32(context, entry, 2);

					double at = 0.0;
					double amount = 0.0;
					double band = 0.0;
					JS_ToFloat64(context, &at, time);
					JS_ToFloat64(context, &amount, value);
					if (!JS_IsUndefined(envelope)) JS_ToFloat64(context, &band, envelope);

					NumberKeypoint keypoint{
						static_cast<float>(at), static_cast<float>(amount), static_cast<float>(band)
					};
					if (const auto *held =
							AsKeypoint<NumberKeypoint>(entry, JsOf(context).NumberKeypointClass))
						keypoint = *held;

					JS_FreeValue(context, time);
					JS_FreeValue(context, value);
					JS_FreeValue(context, envelope);
					JS_FreeValue(context, entry);

					// Refused rather than dropped, for the reason the Luau side
					// gives: a sequence silently missing its last stop is a
					// gradient subtly wrong everywhere and obviously wrong
					// nowhere.
					if (!built.Add(keypoint)) {
						return JS_ThrowTypeError(
							context, "NumberSequence: more than %u keypoints", core::SEQUENCE_CAPACITY
						);
					}
				}
			} else {
				const float from = Real(context, argc, argv, 0);
				built = argc > 1 ? NumberSequence{from, Real(context, argc, argv, 1)} : NumberSequence{from};
			}

			return Wrap(context, JsOf(context).NumberSequenceClass, built);
		}

		JSValue ColorSequenceEvaluate(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const ColorSequence *value =
				Unwrap<ColorSequence>(context, self, JsOf(context).ColorSequenceClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a ColorSequence");
			}
			return MakeColor3(context, value->Evaluate(Real(context, argc, argv, 0)));
		}

		JSValue ColorSequenceNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 1) {
				return JS_ThrowTypeError(context, "ColorSequence.new needs a colour");
			}

			if (JS_IsArray(argv[0])) {
				JSValue lengthValue = JS_GetPropertyStr(context, argv[0], "length");
				uint32_t length = 0;
				JS_ToUint32(context, &length, lengthValue);
				JS_FreeValue(context, lengthValue);

				ColorSequence listed;
				for (uint32_t index = 0; index < length; index++) {
					JSValue entry = JS_GetPropertyUint32(context, argv[0], index);
					ColorKeypoint keypoint;
					bool read = true;
					if (const auto *held =
							AsKeypoint<ColorKeypoint>(entry, JsOf(context).ColorKeypointClass)) {
						keypoint = *held;
					} else {
						JSValue time = JS_GetPropertyUint32(context, entry, 0);
						JSValue value = JS_GetPropertyUint32(context, entry, 1);
						double at = 0.0;
						const core::Color3 *colour = AsColor3(context, value);
						read = JS_ToFloat64(context, &at, time) == 0 && colour != nullptr;
						if (read) keypoint = {static_cast<float>(at), *colour};
						JS_FreeValue(context, time);
						JS_FreeValue(context, value);
					}
					JS_FreeValue(context, entry);
					if (!read)
						return JS_ThrowTypeError(
							context,
							"ColorSequence.new: keypoint %u is not a ColorSequenceKeypoint or a "
							"[time, Color3] array",
							index
						);
					if (!listed.Add(keypoint))
						return JS_ThrowTypeError(
							context, "ColorSequence: more than %u keypoints", core::SEQUENCE_CAPACITY
						);
				}
				return Wrap(context, JsOf(context).ColorSequenceClass, listed);
			}

			const core::Color3 *from = AsColor3(context, argv[0]);
			if (from == nullptr) {
				return JS_ThrowTypeError(context, "ColorSequence.new needs a Color3");
			}

			ColorSequence built{*from};
			if (argc > 1) {
				if (const core::Color3 *to = AsColor3(context, argv[1]); to != nullptr) {
					built = ColorSequence{*from, *to};
				}
			}
			return Wrap(context, JsOf(context).ColorSequenceClass, built);
		}

		// --- TweenInfo -------------------------------------------------------

		// Which `TweenInfo` getter a `JS_CGETSET_MAGIC_DEF` row stands for.
		enum class TweenInfoField { Time, DelayTime, RepeatCount, Reverses, EasingStyle, EasingDirection };

		JSValue TweenInfoGet(JSContext *context, JSValueConst self, int magic) {
			const TweenInfo *value = Unwrap<TweenInfo>(context, self, JsOf(context).TweenInfoClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a TweenInfo");
			}

			switch (static_cast<TweenInfoField>(magic)) {
			case TweenInfoField::Time:
				return JS_NewFloat64(context, value->Time);
			case TweenInfoField::DelayTime:
				return JS_NewFloat64(context, value->DelayTime);
			case TweenInfoField::RepeatCount:
				return JS_NewInt32(context, value->RepeatCount);
			case TweenInfoField::Reverses:
				return JS_NewBool(context, value->Reverses);
			case TweenInfoField::EasingStyle:
				return MakeJsEnumItem(
					context, core::Name("EasingStyle"), core::Name(core::Describe(value->Style))
				);
			case TweenInfoField::EasingDirection:
				return MakeJsEnumItem(
					context, core::Name("EasingDirection"), core::Name(core::Describe(value->Direction))
				);
			}
			return JS_UNDEFINED;
		}

		JSValue TweenInfoEvaluate(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const TweenInfo *value = Unwrap<TweenInfo>(context, self, JsOf(context).TweenInfoClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a TweenInfo");
			}
			return JS_NewFloat64(context, value->Evaluate(Real(context, argc, argv, 0)));
		}

		JSValue TweenInfoNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			TweenInfo built;
			built.Time = static_cast<float>(Arg(context, argc, argv, 0, 1.0));

			core::Name style;
			if (argc > 1 && ReadJsEnumValue(context, argv[1], core::Name("EasingStyle"), style)) {
				built.Style = EasingStyleOf(style);
			}

			core::Name direction;
			if (argc > 2 && ReadJsEnumValue(context, argv[2], core::Name("EasingDirection"), direction)) {
				built.Direction = EasingDirectionOf(direction);
			}

			built.RepeatCount = static_cast<int32_t>(Arg(context, argc, argv, 3, 0.0));
			built.Reverses = argc > 4 && JS_ToBool(context, argv[4]) == 1;
			built.DelayTime = static_cast<float>(Arg(context, argc, argv, 5, 0.0));

			return Wrap(context, JsOf(context).TweenInfoClass, built);
		}

		// --- Ray -------------------------------------------------------------

		// Which `RayGet` row a `magic` value stands for.
		enum class RayField { Origin, Direction };

		JSValue RayGet(JSContext *context, JSValueConst self, int magic) {
			const Ray *value = Unwrap<Ray>(context, self, JsOf(context).RayClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Ray");
			}
			return MakeVector3(
				context, static_cast<RayField>(magic) == RayField::Origin ? value->Origin : value->Direction
			);
		}

		JSValue RayPointAt(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			const Ray *value = Unwrap<Ray>(context, self, JsOf(context).RayClass);
			if (value == nullptr) {
				return JS_ThrowTypeError(context, "not a Ray");
			}
			return MakeVector3(context, value->PointAt(Real(context, argc, argv, 0)));
		}

		JSValue RayNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) {
				return JS_ThrowTypeError(context, "Ray.new needs an origin and a direction");
			}

			const core::Vector3 *origin = AsVector3(context, argv[0]);
			const core::Vector3 *direction = AsVector3(context, argv[1]);
			if (origin == nullptr || direction == nullptr) {
				return JS_ThrowTypeError(context, "Ray.new needs two Vector3s");
			}

			// **Normalised on the way in.** `core::Ray::Direction` must be unit
			// length and Roblox's need not be, so the conversion happens here
			// rather than leaving every query to report distances at the wrong
			// scale.
			return Wrap(context, JsOf(context).RayClass, Ray{*origin, direction->Unit()});
		}

		// --- Random ----------------------------------------------------------
		//
		// The counter over `core::Random` the Luau side uses, for the same
		// reason: that generator is indexed rather than streamed, so the seed is
		// the salt and the draw number is the index. A script's sequence is a
		// pure function of its seed and how many values it has taken.

		struct RandomStream {
			uint32_t Seed = 0;
			uint32_t Drawn = 0;
		};

		JSValue RandomNext(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			RandomStream *stream = Unwrap<RandomStream>(context, self, JsOf(context).RandomClass);
			if (stream == nullptr) {
				return JS_ThrowTypeError(context, "not a Random");
			}

			const float value = core::Random::Float(stream->Drawn++, stream->Seed);
			if (argc < 2) {
				return JS_NewFloat64(context, value);
			}

			const float minimum = Real(context, argc, argv, 0);
			const float maximum = Real(context, argc, argv, 1);
			return JS_NewFloat64(context, minimum + value * (maximum - minimum));
		}

		// The same numbers as so many calls of `NextNumber`, as an ArrayBuffer of 32-bit floats.
		JSValue RandomNextNumbers(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			RandomStream *stream = Unwrap<RandomStream>(context, self, JsOf(context).RandomClass);
			if (stream == nullptr || argc < 1) {
				return JS_ThrowTypeError(context, "NextNumbers needs a count");
			}
			const double count = Arg(context, argc, argv, 0);
			if (!(count >= 0.0 && count <= MAXIMUM_RANDOM_NUMBERS)) {
				return JS_ThrowRangeError(
					context, "NextNumbers: the count must be from 0 to %d", MAXIMUM_RANDOM_NUMBERS
				);
			}

			std::vector<float> values(static_cast<size_t>(count));
			for (float &value : values)
				value = core::Random::Float(stream->Drawn++, stream->Seed);
			return JS_NewArrayBufferCopy(
				context, reinterpret_cast<const uint8_t *>(values.data()), values.size() * sizeof(float)
			);
		}

		JSValue RandomNextInteger(JSContext *context, JSValueConst self, int argc, JSValueConst *argv) {
			RandomStream *stream = Unwrap<RandomStream>(context, self, JsOf(context).RandomClass);
			if (stream == nullptr || argc < 2) {
				return JS_ThrowTypeError(context, "NextInteger needs a minimum and a maximum");
			}

			const auto minimum = static_cast<int64_t>(Arg(context, argc, argv, 0));
			const auto maximum = static_cast<int64_t>(Arg(context, argc, argv, 1));
			if (maximum < minimum) {
				return JS_ThrowTypeError(context, "NextInteger: the maximum is below the minimum");
			}

			// Inclusive of both ends, which is Roblox's contract. `Float` is
			// half-open, so the span is `max - min + 1`.
			const uint64_t span = static_cast<uint64_t>(maximum - minimum) + 1;
			const float value = core::Random::Float(stream->Drawn++, stream->Seed);
			const auto offset = static_cast<uint64_t>(static_cast<double>(value) * static_cast<double>(span));

			return JS_NewInt64(context, minimum + static_cast<int64_t>(offset < span ? offset : span - 1));
		}

		JSValue RandomNextUnitVector2(JSContext *context, JSValueConst self, int, JSValueConst *) {
			RandomStream *stream = Unwrap<RandomStream>(context, self, JsOf(context).RandomClass);
			if (stream == nullptr) {
				return JS_ThrowTypeError(context, "not a Random");
			}

			constexpr float TAU = 6.28318530717958647692f;
			const float angle = core::Random::Float(stream->Drawn++, stream->Seed) * TAU;
			return Wrap(context, JsOf(context).Vector2Class, Vector2{std::cos(angle), std::sin(angle)});
		}

		JSValue RandomNextUnitVector3(JSContext *context, JSValueConst self, int, JSValueConst *) {
			RandomStream *stream = Unwrap<RandomStream>(context, self, JsOf(context).RandomClass);
			if (stream == nullptr) {
				return JS_ThrowTypeError(context, "not a Random");
			}

			constexpr float TAU = 6.28318530717958647692f;
			// Uniform height and azimuth avoid pole clustering, while always
			// consuming two draws preserves the stream's deterministic order.
			const float z = core::Random::Float(stream->Drawn++, stream->Seed) * 2.0f - 1.0f;
			const float angle = core::Random::Float(stream->Drawn++, stream->Seed) * TAU;
			const float radius = std::sqrt(1.0f - z * z);
			return Wrap(
				context,
				JsOf(context).Vector3Class,
				core::Vector3{radius * std::cos(angle), radius * std::sin(angle), z}
			);
		}

		JSValue RandomNew(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			RandomStream stream;
			stream.Seed = static_cast<uint32_t>(Arg(context, argc, argv, 0, 0.0));
			return Wrap(context, JsOf(context).RandomClass, stream);
		}

		// --- world queries ---------------------------------------------------
		//
		// `RaycastParams`, whose members `WorldQueries.cpp` reads and writes for
		// both VMs. The queries themselves are its `WorkspaceQueryMethods`.

		JSValue RaycastParamsNew(JSContext *context, JSValueConst, int, JSValueConst *) {
			return Wrap(context, JsOf(context).RaycastParamsClass, RaycastParams{});
		}

		// One getter and one setter for every row of `QUERY_FIELDS`.
		JSValue RaycastParamsGet(JSContext *context, JSValueConst self, int field) {
			const RaycastParams *params = AsRaycastParams(context, self);
			if (params == nullptr) return JS_ThrowTypeError(context, "not a RaycastParams");
			return FromScriptValue(context, ReadQueryField(*params, QUERY_FIELDS[field]));
		}

		JSValue RaycastParamsSet(JSContext *context, JSValueConst self, JSValueConst value, int field) {
			RaycastParams *params = AsRaycastParams(context, self);
			if (params == nullptr) return JS_ThrowTypeError(context, "not a RaycastParams");
			if (!JS_IsNumber(value) && !JS_IsString(value) && !JS_IsBool(value))
				return JS_ThrowTypeError(context, "RaycastParams.%s cannot hold that", QUERY_FIELDS[field]);
			ScriptValue read;
			ValueRefusal why;
			if (!ToScriptValue(context, value, read, 0, why)) return JS_EXCEPTION;
			const std::string refused =
				WriteQueryField(*JsOf(context).World, *params, QUERY_FIELDS[field], read);
			if (!refused.empty()) return JS_ThrowTypeError(context, "%s", refused.c_str());
			return JS_UNDEFINED;
		}

		JSValue RaycastParamsGetFilter(JSContext *context, JSValueConst self) {
			const RaycastParams *params = AsRaycastParams(context, self);
			if (params == nullptr) return JS_ThrowTypeError(context, "not a RaycastParams");
			JSValue array = JS_NewArray(context);
			for (size_t at = 0; at < params->Filtered.size(); at++)
				DefineJsItem(
					context, array, static_cast<uint32_t>(at), MakeJsInstance(context, params->Filtered[at])
				);
			return array;
		}

		JSValue RaycastParamsSetFilter(JSContext *context, JSValueConst self, JSValueConst value) {
			RaycastParams *params = AsRaycastParams(context, self);
			if (params == nullptr) return JS_ThrowTypeError(context, "not a RaycastParams");
			if (!JS_IsArray(value)) return JS_ThrowTypeError(context, "expected an array of Instances");
			JSValue held = JS_GetPropertyStr(context, value, "length");
			uint32_t count = 0;
			JS_ToUint32(context, &count, held);
			JS_FreeValue(context, held);
			if (count > physics::MAXIMUM_QUERY_SET)
				return JS_ThrowRangeError(
					context,
					"FilterDescendantsInstances names at most %zu instances",
					physics::MAXIMUM_QUERY_SET
				);
			std::vector<ecs::Entity> listed;
			listed.reserve(count);
			for (uint32_t at = 0; at < count; at++) {
				JSValue item = JS_GetPropertyUint32(context, value, at);
				const ecs::Entity instance = JsEntityOf(context, item);
				JS_FreeValue(context, item);
				if (instance == ecs::NULL_ENTITY)
					return JS_ThrowTypeError(context, "expected an array of Instances");
				listed.push_back(instance);
			}
			params->Filtered = std::move(listed);
			return JS_UNDEFINED;
		}

		// `workspace.GetRainExposure(position)`: the JavaScript twin of the
		// Luau method, 1 in the open and 0 under a roof.
		JSValue WorkspaceGetRainExposure(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			const core::Vector3 *position = argc < 1 ? nullptr : AsVector3(context, argv[0]);
			if (position == nullptr) return JS_ThrowTypeError(context, "GetRainExposure needs a Vector3");
			return JS_NewFloat64(context, script::RainExposureAt(*JsOf(context).World, *position));
		}

		// `workspace.GetWormholeArm(origin, direction)`
		//
		// The JavaScript twin of the Luau method: an object with
		// `EntryDistance`, `Exits`, and when it exits `ExitPosition`,
		// `ExitDirection` and `ExitLength`, plus `ExitWorld` and `FarDistance`
		// for an arm leaving into another world, or null when the arm enters
		// no mouth.
		JSValue WorkspaceGetWormholeArm(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) return JS_ThrowTypeError(context, "GetWormholeArm needs an origin and a direction");
			const core::Vector3 *origin = AsVector3(context, argv[0]);
			const core::Vector3 *travel = AsVector3(context, argv[1]);
			if (origin == nullptr || travel == nullptr)
				return JS_ThrowTypeError(context, "GetWormholeArm needs two Vector3s");
			const auto arm = physics::AskWormholeArm(*JsOf(context).World, *origin, *origin + *travel);
			if (!arm.has_value()) return JS_NULL;
			JSValue result = JS_NewObject(context);
			DefineJsField(context, result, "EntryDistance", JS_NewFloat64(context, arm->EntryDistance));
			DefineJsField(context, result, "Exits", JS_NewBool(context, arm->Exits));
			if (arm->Exits) {
				DefineJsField(context, result, "ExitPosition", MakeVector3(context, arm->ExitPosition));
				DefineJsField(context, result, "ExitDirection", MakeVector3(context, arm->ExitDirection));
				DefineJsField(context, result, "ExitLength", JS_NewFloat64(context, arm->ExitLength));
			}
			if (arm->ExitWorld.IsValid()) {
				const std::string_view world = arm->ExitWorld.Text();
				DefineJsField(
					context, result, "ExitWorld", JS_NewStringLen(context, world.data(), world.size())
				);
			}
			if (arm->FarDistance)
				DefineJsField(context, result, "FarDistance", JS_NewFloat64(context, *arm->FarDistance));
			return result;
		}

		template <class T>
		void Install(
			JSContext *context,
			JSValueConst global,
			JSClassID &id,
			const char *name,
			const JSCFunctionListEntry *members,
			int count,
			const JSCFunctionListEntry *constructors,
			int constructorCount
		) {
			static JSClassDef definition = {name, Free<T>, nullptr, nullptr, nullptr};
			definition.class_name = name;

			JSRuntime *runtime = JS_GetRuntime(context);
			JS_NewClassID(runtime, &id);
			JS_NewClass(runtime, id, &definition);

			JSValue proto = JS_NewObject(context);
			if (count > 0) {
				JS_SetPropertyFunctionList(context, proto, members, count);
			}
			JS_SetClassProto(context, id, proto);

			JSValue table = JS_NewObject(context);
			JS_SetPropertyFunctionList(context, table, constructors, constructorCount);
			JS_PreventExtensions(context, table);
			JS_SetPropertyStr(context, global, name, table);
		}
	}

	namespace {
		// `workspace.GetServerTimeNow()` - the authority's Unix seconds, as in
		// `LuauQuery.cpp`.
		JSValue WorkspaceGetServerTimeNow(JSContext *context, JSValueConst, int, JSValueConst *) {
			const JsContext &bound = JsOf(context);
			return JS_NewFloat64(context, UnixNow(*bound.World, bound.Clock));
		}
	}

	void InstallJsDatatypes(JSContext *context, JSValueConst global) {
		JsContext &bound = JsOf(context);

		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("X", Vector2Get, nullptr, static_cast<int>(Vector2Field::X)),
				JS_CGETSET_MAGIC_DEF("Y", Vector2Get, nullptr, static_cast<int>(Vector2Field::Y)),
				JS_CGETSET_MAGIC_DEF(
					"Magnitude", Vector2Get, nullptr, static_cast<int>(Vector2Field::Magnitude)
				),
				JS_CGETSET_DEF("Unit", Vector2Unit, nullptr),
				JS_CFUNC_DEF("add", 1, Vector2Add),
				JS_CFUNC_DEF("sub", 1, Vector2Sub),
				JS_CFUNC_DEF("mul", 1, Vector2Mul),
				JS_CFUNC_DEF("div", 1, Vector2Div),
				JS_CFUNC_DEF("Dot", 1, Vector2Dot),
				JS_CFUNC_DEF("Lerp", 2, Vector2Lerp),
				JS_CFUNC_DEF("Equals", 1, Vector2Equals),
			};
			static const JSCFunctionListEntry constructors[] = {
				JS_CFUNC_DEF("new", 2, Vector2New),
				JS_CGETSET_MAGIC_DEF("zero", Vector2Constant, nullptr, 0),
				JS_CGETSET_MAGIC_DEF("one", Vector2Constant, nullptr, 1),
				JS_CGETSET_MAGIC_DEF("xAxis", Vector2Constant, nullptr, 2),
				JS_CGETSET_MAGIC_DEF("yAxis", Vector2Constant, nullptr, 3),
			};
			Install<Vector2>(
				context,
				global,
				bound.Vector2Class,
				"Vector2",
				members,
				static_cast<int>(std::size(members)),
				constructors,
				static_cast<int>(std::size(constructors))
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("Scale", UDimGet, nullptr, static_cast<int>(UDimField::Scale)),
				JS_CGETSET_MAGIC_DEF("Offset", UDimGet, nullptr, static_cast<int>(UDimField::Offset)),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, UDimNew)};
			Install<UDim>(context, global, bound.UDimClass, "UDim", members, 2, constructors, 1);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("X", UDim2Get, nullptr, static_cast<int>(UDim2Field::X)),
				JS_CGETSET_MAGIC_DEF("Y", UDim2Get, nullptr, static_cast<int>(UDim2Field::Y)),
				JS_CFUNC_DEF("Lerp", 2, UDim2Lerp),
			};
			static const JSCFunctionListEntry constructors[] = {
				JS_CFUNC_DEF("new", 4, UDim2New),
				JS_CFUNC_DEF("fromScale", 2, UDim2FromScale),
				JS_CFUNC_DEF("fromOffset", 2, UDim2FromOffset),
			};
			Install<UDim2>(context, global, bound.UDim2Class, "UDim2", members, 3, constructors, 3);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("Min", RectGet, nullptr, static_cast<int>(RectField::Min)),
				JS_CGETSET_MAGIC_DEF("Max", RectGet, nullptr, static_cast<int>(RectField::Max)),
				JS_CGETSET_MAGIC_DEF("Width", RectGet, nullptr, static_cast<int>(RectField::Width)),
				JS_CGETSET_MAGIC_DEF("Height", RectGet, nullptr, static_cast<int>(RectField::Height)),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 4, RectNew)};
			Install<Rect>(context, global, bound.RectClass, "Rect", members, 4, constructors, 1);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("CFrame", Region3Get, nullptr, static_cast<int>(Region3Field::CFrame)),
				JS_CGETSET_MAGIC_DEF("Size", Region3Get, nullptr, static_cast<int>(Region3Field::Size)),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, Region3New)};
			Install<AABB>(context, global, bound.Region3Class, "Region3", members, 2, constructors, 1);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("Min", NumberRangeGet, nullptr, static_cast<int>(NumberRangeField::Min)),
				JS_CGETSET_MAGIC_DEF("Max", NumberRangeGet, nullptr, static_cast<int>(NumberRangeField::Max)),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, NumberRangeNew)};
			Install<NumberRange>(
				context, global, bound.NumberRangeClass, "NumberRange", members, 2, constructors, 1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("Evaluate", 1, NumberSequenceEvaluate),
				JS_CGETSET_DEF("Keypoints", NumberSequenceKeypoints, nullptr),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, NumberSequenceNew)};
			Install<NumberSequence>(
				context, global, bound.NumberSequenceClass, "NumberSequence", members, 2, constructors, 1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("Evaluate", 1, ColorSequenceEvaluate),
				JS_CGETSET_DEF("Keypoints", ColorSequenceKeypoints, nullptr),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, ColorSequenceNew)};
			Install<ColorSequence>(
				context, global, bound.ColorSequenceClass, "ColorSequence", members, 2, constructors, 1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF(
					"Time", NumberKeypointGet, nullptr, static_cast<int>(KeypointField::Time)
				),
				JS_CGETSET_MAGIC_DEF(
					"Value", NumberKeypointGet, nullptr, static_cast<int>(KeypointField::Value)
				),
				JS_CGETSET_MAGIC_DEF(
					"Envelope", NumberKeypointGet, nullptr, static_cast<int>(KeypointField::Envelope)
				),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 3, NumberKeypointNew)};
			Install<NumberKeypoint>(
				context,
				global,
				bound.NumberKeypointClass,
				"NumberSequenceKeypoint",
				members,
				3,
				constructors,
				1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF(
					"Time", ColorKeypointGet, nullptr, static_cast<int>(KeypointField::Time)
				),
				JS_CGETSET_MAGIC_DEF(
					"Value", ColorKeypointGet, nullptr, static_cast<int>(KeypointField::Value)
				),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, ColorKeypointNew)};
			Install<ColorKeypoint>(
				context,
				global,
				bound.ColorKeypointClass,
				"ColorSequenceKeypoint",
				members,
				2,
				constructors,
				1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("Time", TweenInfoGet, nullptr, static_cast<int>(TweenInfoField::Time)),
				JS_CGETSET_MAGIC_DEF(
					"DelayTime", TweenInfoGet, nullptr, static_cast<int>(TweenInfoField::DelayTime)
				),
				JS_CGETSET_MAGIC_DEF(
					"RepeatCount", TweenInfoGet, nullptr, static_cast<int>(TweenInfoField::RepeatCount)
				),
				JS_CGETSET_MAGIC_DEF(
					"Reverses", TweenInfoGet, nullptr, static_cast<int>(TweenInfoField::Reverses)
				),
				JS_CGETSET_MAGIC_DEF(
					"EasingStyle", TweenInfoGet, nullptr, static_cast<int>(TweenInfoField::EasingStyle)
				),
				JS_CGETSET_MAGIC_DEF(
					"EasingDirection",
					TweenInfoGet,
					nullptr,
					static_cast<int>(TweenInfoField::EasingDirection)
				),
				JS_CFUNC_DEF("Evaluate", 1, TweenInfoEvaluate),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 6, TweenInfoNew)};
			Install<TweenInfo>(
				context, global, bound.TweenInfoClass, "TweenInfo", members, 7, constructors, 1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF("Origin", RayGet, nullptr, static_cast<int>(RayField::Origin)),
				JS_CGETSET_MAGIC_DEF("Direction", RayGet, nullptr, static_cast<int>(RayField::Direction)),
				JS_CFUNC_DEF("PointAt", 1, RayPointAt),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, RayNew)};
			Install<Ray>(context, global, bound.RayClass, "Ray", members, 3, constructors, 1);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("NextNumber", 2, RandomNext),
				JS_CFUNC_DEF("NextNumbers", 1, RandomNextNumbers),
				JS_CFUNC_DEF("NextInteger", 2, RandomNextInteger),
				JS_CFUNC_DEF("NextUnitVector2", 0, RandomNextUnitVector2),
				JS_CFUNC_DEF("NextUnitVector3", 0, RandomNextUnitVector3),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 1, RandomNew)};
			Install<RandomStream>(context, global, bound.RandomClass, "Random", members, 5, constructors, 1);
		}
	}

	bool ReadDataValue(JSContext *context, JSValueConst value, ScriptValue &out) {
		const JsContext &bound = JsOf(context);
		const auto read = [&]<class T>(std::type_identity<T>, JSClassID id) {
			const void *held = JS_GetOpaque(value, id);
			if (held != nullptr) out = ScriptValue::Of(*static_cast<const T *>(held));
			return held != nullptr;
		};
		if (EnumMember item; ReadAnyJsEnumValue(context, value, item)) {
			out = ScriptValue::Of(item);
			return true;
		}
		return read(std::type_identity<Vector2>(), bound.Vector2Class) ||
			   read(std::type_identity<UDim>(), bound.UDimClass) ||
			   read(std::type_identity<UDim2>(), bound.UDim2Class) ||
			   read(std::type_identity<Rect>(), bound.RectClass) ||
			   read(std::type_identity<AABB>(), bound.Region3Class) ||
			   read(std::type_identity<Ray>(), bound.RayClass) ||
			   read(std::type_identity<NumberRange>(), bound.NumberRangeClass) ||
			   read(std::type_identity<NumberKeypoint>(), bound.NumberKeypointClass) ||
			   read(std::type_identity<ColorKeypoint>(), bound.ColorKeypointClass) ||
			   read(std::type_identity<NumberSequence>(), bound.NumberSequenceClass) ||
			   read(std::type_identity<ColorSequence>(), bound.ColorSequenceClass) ||
			   read(std::type_identity<TweenInfo>(), bound.TweenInfoClass);
	}

	JSValue MakeDataValue(JSContext *context, const DataValue &value) {
		const JsContext &bound = JsOf(context);
		return std::visit(
			[&]<class T>(const T &held) -> JSValue {
				if constexpr (std::is_same_v<T, EnumMember>)
					return MakeJsEnumItem(context, held.Enum, held.Member);
				else if constexpr (std::is_same_v<T, Vector2>)
					return Wrap(context, bound.Vector2Class, held);
				else if constexpr (std::is_same_v<T, UDim>)
					return Wrap(context, bound.UDimClass, held);
				else if constexpr (std::is_same_v<T, UDim2>)
					return Wrap(context, bound.UDim2Class, held);
				else if constexpr (std::is_same_v<T, Rect>)
					return Wrap(context, bound.RectClass, held);
				else if constexpr (std::is_same_v<T, AABB>)
					return Wrap(context, bound.Region3Class, held);
				else if constexpr (std::is_same_v<T, Ray>)
					return Wrap(context, bound.RayClass, held);
				else if constexpr (std::is_same_v<T, NumberRange>)
					return Wrap(context, bound.NumberRangeClass, held);
				else if constexpr (std::is_same_v<T, NumberKeypoint>)
					return Wrap(context, bound.NumberKeypointClass, held);
				else if constexpr (std::is_same_v<T, ColorKeypoint>)
					return Wrap(context, bound.ColorKeypointClass, held);
				else if constexpr (std::is_same_v<T, NumberSequence>)
					return Wrap(context, bound.NumberSequenceClass, held);
				else if constexpr (std::is_same_v<T, ColorSequence>)
					return Wrap(context, bound.ColorSequenceClass, held);
				else {
					static_assert(std::is_same_v<T, TweenInfo>);
					return Wrap(context, bound.TweenInfoClass, held);
				}
			},
			value
		);
	}

	RaycastParams *AsRaycastParams(JSContext *context, JSValueConst value) {
		return Unwrap<RaycastParams>(context, value, JsOf(context).RaycastParamsClass);
	}

	void InstallJsQueries(JSContext *context, JSValueConst global, JSValueConst workspace) {
		JsContext &bound = JsOf(context);

		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[0], RaycastParamsGet, RaycastParamsSet, 0),
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[1], RaycastParamsGet, RaycastParamsSet, 1),
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[2], RaycastParamsGet, RaycastParamsSet, 2),
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[3], RaycastParamsGet, RaycastParamsSet, 3),
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[4], RaycastParamsGet, RaycastParamsSet, 4),
				JS_CGETSET_MAGIC_DEF(QUERY_FIELDS[5], RaycastParamsGet, RaycastParamsSet, 5),
				JS_CGETSET_DEF(QUERY_FILTER_FIELD, RaycastParamsGetFilter, RaycastParamsSetFilter),
			};
			static_assert(std::size(QUERY_FIELDS) == 6);
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 0, RaycastParamsNew)};
			Install<RaycastParams>(
				context,
				global,
				bound.RaycastParamsClass,
				"RaycastParams",
				members,
				static_cast<int>(std::size(members)),
				constructors,
				1
			);
		}

		// On the world, because `workspace.Raycast` is where Roblox puts it - a
		// query is against a world and not against a part.
		//
		// One table, one row per method, one loop - the shape `LuauQuery.cpp`
		// uses for the same methods, so that adding one is a row in both files and
		// cannot be the one that forgets to install itself.
		const struct {
			const char *Name;
			JSCFunction *Function;
			int Arity;
		} queries[] = {
			{"GetWormholeArm", WorkspaceGetWormholeArm, 2},
			{"GetRainExposure", WorkspaceGetRainExposure, 1},
			{"GetServerTimeNow", WorkspaceGetServerTimeNow, 0},
		};

		for (const auto &query : queries) {
			JS_SetPropertyStr(
				context,
				workspace,
				query.Name,
				JS_NewCFunction(context, query.Function, query.Name, query.Arity)
			);
		}
		InstallJsServiceMethods(context, workspace, WorkspaceQueryMethods());
	}
}
