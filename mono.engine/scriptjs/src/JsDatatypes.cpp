// The datatype vocabulary and the raycast query, in JavaScript.
//
// The twin of `LuauDatatypes.cpp` and `LuauQuery.cpp`, split off from
// `JsSurface.cpp` for the reason that file was split from `JsBindings.cpp`:
// these are value types and a query, and they are reviewed against
// `core/types/` and `physics::Raycast` rather than against the class table.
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
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/RainExposure.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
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

		JSValue UDim2New(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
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

					double at = 0.0;
					double amount = 0.0;
					JS_ToFloat64(context, &at, time);
					JS_ToFloat64(context, &amount, value);

					JS_FreeValue(context, time);
					JS_FreeValue(context, value);
					JS_FreeValue(context, entry);

					// Refused rather than dropped, for the reason the Luau side
					// gives: a sequence silently missing its last stop is a
					// gradient subtly wrong everywhere and obviously wrong
					// nowhere.
					if (!built.Add(NumberKeypoint{static_cast<float>(at), static_cast<float>(amount)})) {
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
		enum class TweenInfoField { Time, DelayTime, RepeatCount, Reverses };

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

		// --- raycasting ------------------------------------------------------
		//
		// The JavaScript twin of `LuauQuery.cpp`, against the same
		// `physics::Raycast` and the same exact shapes. `RaycastParams` filters
		// on a **collision group** rather than on a list of instances, for the
		// reason that file gives: the engine has a bit test where Roblox's
		// `FilterDescendantsInstances` would be a per-ray walk of a subtree.

		struct RaycastFilter {
			spatial::LayerMask Mask = spatial::LayerMask::All();

			// The most entities an overlap or a cast will report. See
			// `LuauQuery.cpp`, which carries why a cap is not optional here:
			// the engine writes into a span the caller owns, so somebody has to
			// choose its size and it cannot be the script.
			int MaxParts = 1024;
		};

		// The most a single query may be asked for, whatever `MaxParts` says.
		constexpr int MAX_QUERY_RESULTS = 65536;

		// The filter an optional trailing argument names, or the default one.
		//
		// **A value and not a pointer**, so a missing or wrong-typed argument is
		// the default filter rather than a branch at every call site. A params
		// object of the wrong class is the one case this cannot tell from an
		// omission, and it reads as an omission - the same reading the Luau half
		// gives an explicit `nil`.
		RaycastFilter FilterAt(JSContext *context, int argc, JSValueConst *argv, int index) {
			if (argc <= index || JS_IsNull(argv[index]) || JS_IsUndefined(argv[index])) {
				return RaycastFilter{};
			}
			const RaycastFilter *filter =
				Unwrap<RaycastFilter>(context, argv[index], JsOf(context).RaycastParamsClass);
			return filter == nullptr ? RaycastFilter{} : *filter;
		}

		JSValue RaycastParamsNew(JSContext *context, JSValueConst, int, JSValueConst *) {
			return Wrap(context, JsOf(context).RaycastParamsClass, RaycastFilter{});
		}

		JSValue RaycastParamsGet(JSContext *context, JSValueConst self) {
			const RaycastFilter *filter =
				Unwrap<RaycastFilter>(context, self, JsOf(context).RaycastParamsClass);
			if (filter == nullptr) {
				return JS_ThrowTypeError(context, "not a RaycastParams");
			}

			for (uint32_t index = 0; index < spatial::LayerMask::LAYER_COUNT; index++) {
				if ((filter->Mask.Bits & (1u << index)) != 0) {
					const std::string_view name =
						scene::CollisionGroupsOf(*JsOf(context).World).NameOf(index).Text();
					return JS_NewStringLen(context, name.data(), name.size());
				}
			}
			return JS_NewString(context, "");
		}

		JSValue RaycastParamsSet(JSContext *context, JSValueConst self, JSValueConst value) {
			RaycastFilter *filter = Unwrap<RaycastFilter>(context, self, JsOf(context).RaycastParamsClass);
			if (filter == nullptr) {
				return JS_ThrowTypeError(context, "not a RaycastParams");
			}

			const char *group = JS_ToCString(context, value);
			if (group == nullptr) {
				return JS_EXCEPTION;
			}

			const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(*JsOf(context).World);
			const uint32_t index = groups.IndexOf(core::Name(group));
			if (index == spatial::NO_GROUP) {
				// Refused rather than defaulted to everything: a typo that
				// quietly widened a filter is a ray that hits what it was told
				// to ignore.
				JSValue error = JS_ThrowTypeError(context, "'%s' is not a registered collision group", group);
				JS_FreeCString(context, group);
				return error;
			}

			JS_FreeCString(context, group);
			filter->Mask = groups.MaskFor(index);
			return JS_UNDEFINED;
		}

		JSValue RaycastParamsGetMax(JSContext *context, JSValueConst self) {
			const RaycastFilter *filter =
				Unwrap<RaycastFilter>(context, self, JsOf(context).RaycastParamsClass);
			if (filter == nullptr) {
				return JS_ThrowTypeError(context, "not a RaycastParams");
			}
			return JS_NewInt32(context, filter->MaxParts);
		}

		JSValue RaycastParamsSetMax(JSContext *context, JSValueConst self, JSValueConst value) {
			RaycastFilter *filter = Unwrap<RaycastFilter>(context, self, JsOf(context).RaycastParamsClass);
			if (filter == nullptr) {
				return JS_ThrowTypeError(context, "not a RaycastParams");
			}

			int32_t wanted = 0;
			if (JS_ToInt32(context, &wanted, value) != 0) {
				return JS_EXCEPTION;
			}

			// Refused rather than clamped to one, as the Luau half is: zero is
			// not a smaller query, it is one that can never report anything.
			if (wanted <= 0) {
				return JS_ThrowRangeError(context, "MaxParts must be at least 1, not %d", wanted);
			}

			filter->MaxParts = std::min(wanted, MAX_QUERY_RESULTS);
			return JS_UNDEFINED;
		}

		// One hit, as the object a script reads. Shared by both casters, because
		// a hit is a hit and two builders would stop agreeing the first time a
		// field was added to one.
		JSValue MakeHit(JSContext *context, const ecs::Store &world, const physics::ColliderHit &hit) {
			JSValue result = JS_NewObject(context);
			JS_SetPropertyStr(context, result, "Instance", MakeJsInstance(context, hit.Owner));
			JS_SetPropertyStr(context, result, "Position", MakeVector3(context, hit.Position));
			JS_SetPropertyStr(context, result, "Normal", MakeVector3(context, hit.Normal));
			JS_SetPropertyStr(context, result, "Distance", JS_NewFloat64(context, hit.Distance));

			// **`Material`, which this half did not set until v0.18 although the
			// generated `engine.d.ts` has always declared it.** A TypeScript
			// author reading `hit.Material` typechecked and got `undefined`, and
			// nothing anywhere said the two disagreed. The Luau half has always
			// set it; this is the two runtimes agreeing rather than a new field.
			//
			// It is the `Surface` name - what the part is like to touch - and
			// `LuauQuery.cpp` carries why that rather than the visual material.
			const auto *surface = world.Get<scene::Surface>(hit.Owner);
			const std::string_view material =
				surface == nullptr ? std::string_view{} : surface->Material.Text();

			// **The length is passed, so an empty name is an empty string.** An
			// invalid `core::Name` reads back a default `string_view` whose
			// pointer is null, and `JS_NewString` on one of those is a read
			// through it - a part with no surface is the common case, not the
			// edge one.
			JS_SetPropertyStr(
				context, result, "Material", JS_NewStringLen(context, material.data(), material.size())
			);

			JS_PreventExtensions(context, result);
			return result;
		}

		// The entities an overlap or a cast found, as a JavaScript array.
		//
		// An array of instances and not of hits: a volume test has no contact
		// point, so a result carrying `Position` would carry an invented one.
		JSValue MakeFound(JSContext *context, const std::vector<ecs::Entity> &found, size_t written) {
			JSValue array = JS_NewArray(context);
			for (size_t index = 0; index < written; index++) {
				JS_SetPropertyUint32(
					context, array, static_cast<uint32_t>(index), MakeJsInstance(context, found[index])
				);
			}
			return array;
		}

		// Origin and travel, split into the unit ray the engine wants.
		//
		// Three answers rather than two, because a caster has three outcomes and
		// collapsing any pair loses one: a bad argument is an exception, a
		// zero-length direction is an ordinary miss, and the rest is a ray.
		enum class RayParse { Failed, NoDirection, Ok };

		RayParse RayFrom(
			JSContext *context,
			int argc,
			JSValueConst *argv,
			core::Ray &ray,
			float &distance,
			const char *name
		) {
			if (argc < 2) {
				JS_ThrowTypeError(context, "%s needs an origin and a direction", name);
				return RayParse::Failed;
			}

			const core::Vector3 *origin = AsVector3(context, argv[0]);
			const core::Vector3 *travel = AsVector3(context, argv[1]);
			if (origin == nullptr || travel == nullptr) {
				JS_ThrowTypeError(context, "%s needs two Vector3s", name);
				return RayParse::Failed;
			}

			distance = travel->Magnitude();
			if (distance <= 0.0f) {
				return RayParse::NoDirection;
			}

			ray = core::Ray{*origin, *travel / distance};
			return RayParse::Ok;
		}

		// `workspace.Raycast(origin, direction, params)`
		//
		// The **direction carries the distance**, as Roblox's does:
		// `Raycast(origin, direction.mul(500))` is what an author writes, and
		// `core::Ray` needs a unit direction - so the split happens here rather
		// than being lost.
		JSValue WorkspaceRaycast(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			core::Ray ray;
			float distance = 0.0f;
			switch (RayFrom(context, argc, argv, ray, distance, "Raycast")) {
			case RayParse::Failed:
				return JS_EXCEPTION;
			case RayParse::NoDirection:
				return JS_NULL;
			case RayParse::Ok:
				break;
			}

			JsContext &bound = JsOf(context);
			const auto hit = physics::Raycast(
				*bound.World, ray, distance, {.Mask = FilterAt(context, argc, argv, 2).Mask}
			);

			// **Null, not a result carrying a flag.** A flag makes reading the
			// position out of a miss compile and produce a plausible number.
			if (!hit.has_value()) {
				return JS_NULL;
			}

			return MakeHit(context, *bound.World, *hit);
		}

		// `workspace.RaycastThroughPortals(origin, direction, params)`
		//
		// The JavaScript twin of the Luau method: kept for scripts written
		// against planar portals, and the same straight cast as `Raycast` with
		// the mask only.
		JSValue WorkspacePortalRaycast(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			core::Ray ray;
			float distance = 0.0f;
			switch (RayFrom(context, argc, argv, ray, distance, "RaycastThroughPortals")) {
			case RayParse::Failed:
				return JS_EXCEPTION;
			case RayParse::NoDirection:
				return JS_NULL;
			case RayParse::Ok:
				break;
			}

			JsContext &bound = JsOf(context);
			const auto hit = physics::Raycast(
				*bound.World, ray, distance, {.Mask = FilterAt(context, argc, argv, 2).Mask}
			);
			if (!hit.has_value()) {
				return JS_NULL;
			}
			return MakeHit(context, *bound.World, *hit);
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
			JS_SetPropertyStr(context, result, "EntryDistance", JS_NewFloat64(context, arm->EntryDistance));
			JS_SetPropertyStr(context, result, "Exits", JS_NewBool(context, arm->Exits));
			if (arm->Exits) {
				JS_SetPropertyStr(context, result, "ExitPosition", MakeVector3(context, arm->ExitPosition));
				JS_SetPropertyStr(context, result, "ExitDirection", MakeVector3(context, arm->ExitDirection));
				JS_SetPropertyStr(context, result, "ExitLength", JS_NewFloat64(context, arm->ExitLength));
			}
			if (arm->ExitWorld.IsValid()) {
				const std::string_view world = arm->ExitWorld.Text();
				JS_SetPropertyStr(
					context, result, "ExitWorld", JS_NewStringLen(context, world.data(), world.size())
				);
			}
			if (arm->FarDistance)
				JS_SetPropertyStr(context, result, "FarDistance", JS_NewFloat64(context, *arm->FarDistance));
			return result;
		}

		// `workspace.OverlapBox(centre, size, params)`
		//
		// Axis-aligned, and it takes a `Vector3` centre where Roblox's
		// `GetPartBoundsInBox` takes a `CFrame`, for the reason `LuauQuery.cpp`
		// gives: `physics::OverlapBox` tests an `AABB`, and accepting a rotation
		// nothing reads would be a query that reads as oriented and is not.
		//
		// `size` is the full extent, as a part's `Size` is.
		JSValue WorkspaceOverlapBox(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) {
				return JS_ThrowTypeError(context, "OverlapBox needs a centre and a size");
			}
			const core::Vector3 *centre = AsVector3(context, argv[0]);
			const core::Vector3 *size = AsVector3(context, argv[1]);
			if (centre == nullptr || size == nullptr) {
				return JS_ThrowTypeError(context, "OverlapBox needs two Vector3s");
			}

			const RaycastFilter filter = FilterAt(context, argc, argv, 2);
			const core::Vector3 half = *size * 0.5f;

			std::vector<ecs::Entity> found(static_cast<size_t>(filter.MaxParts));
			const spatial::QueryResult result = physics::OverlapBox(
				*JsOf(context).World, core::AABB{*centre - half, *centre + half}, filter.Mask, found
			);
			return MakeFound(context, found, result.Written);
		}

		// `workspace.OverlapSphere(centre, radius, params)` - Roblox's
		// `GetPartBoundsInRadius`, named for the engine because it is against the
		// exact shape rather than its bound.
		JSValue WorkspaceOverlapSphere(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			if (argc < 2) {
				return JS_ThrowTypeError(context, "OverlapSphere needs a centre and a radius");
			}
			const core::Vector3 *centre = AsVector3(context, argv[0]);
			if (centre == nullptr) {
				return JS_ThrowTypeError(context, "OverlapSphere needs a Vector3 centre");
			}

			double radius = 0.0;
			if (JS_ToFloat64(context, &radius, argv[1]) != 0) {
				return JS_EXCEPTION;
			}

			const RaycastFilter filter = FilterAt(context, argc, argv, 2);
			std::vector<ecs::Entity> found(static_cast<size_t>(filter.MaxParts));
			const spatial::QueryResult result = physics::OverlapSphere(
				*JsOf(context).World, *centre, static_cast<float>(radius), filter.Mask, found
			);
			return MakeFound(context, found, result.Written);
		}

		// The two casts, which are one engine function with two shapes. The
		// split is Roblox's and is here for its reason: a script has a size or it
		// has a radius, and a shape descriptor would be a type an author has to
		// build before asking a question.
		JSValue ShapeCastWith(
			JSContext *context, int argc, JSValueConst *argv, scene::ShapeKind kind, const char *name
		) {
			if (argc < 3) {
				return JS_ThrowTypeError(context, "%s needs a start, a size and a motion", name);
			}

			scene::Collider shape;
			shape.Shape = kind;
			core::CFrame from;

			if (kind == scene::ShapeKind::Box) {
				const core::CFrame *start = AsCFrame(context, argv[0]);
				const core::Vector3 *size = AsVector3(context, argv[1]);
				if (start == nullptr || size == nullptr) {
					return JS_ThrowTypeError(context, "BlockCast needs a CFrame and a Vector3");
				}
				from = *start;
				shape.Extent = *size * 0.5f;
			} else {
				// A sphere has no orientation to give, so this takes a position
				// and builds the frame rather than asking for a rotation nothing
				// reads.
				const core::Vector3 *start = AsVector3(context, argv[0]);
				if (start == nullptr) {
					return JS_ThrowTypeError(context, "SphereCast needs a Vector3 start");
				}
				double radius = 0.0;
				if (JS_ToFloat64(context, &radius, argv[1]) != 0) {
					return JS_EXCEPTION;
				}
				from = core::CFrame{*start};
				shape.Extent = core::Vector3{
					static_cast<float>(radius), static_cast<float>(radius), static_cast<float>(radius)
				};
			}

			const core::Vector3 *motion = AsVector3(context, argv[2]);
			if (motion == nullptr) {
				return JS_ThrowTypeError(context, "%s needs a Vector3 motion", name);
			}

			const RaycastFilter filter = FilterAt(context, argc, argv, 3);
			std::vector<ecs::Entity> found(static_cast<size_t>(filter.MaxParts));
			const spatial::QueryResult result =
				physics::ShapeCast(*JsOf(context).World, shape, from, *motion, filter.Mask, found);
			return MakeFound(context, found, result.Written);
		}

		JSValue WorkspaceBlockCast(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return ShapeCastWith(context, argc, argv, scene::ShapeKind::Box, "BlockCast");
		}

		JSValue WorkspaceSphereCast(JSContext *context, JSValueConst, int argc, JSValueConst *argv) {
			return ShapeCastWith(context, argc, argv, scene::ShapeKind::Sphere, "SphereCast");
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
				JS_CFUNC_DEF("Equals", 1, Vector2Equals),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, Vector2New)};
			Install<Vector2>(context, global, bound.Vector2Class, "Vector2", members, 8, constructors, 1);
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
			};
			static const JSCFunctionListEntry constructors[] = {
				JS_CFUNC_DEF("new", 4, UDim2New),
				JS_CFUNC_DEF("fromScale", 2, UDim2FromScale),
				JS_CFUNC_DEF("fromOffset", 2, UDim2FromOffset),
			};
			Install<UDim2>(context, global, bound.UDim2Class, "UDim2", members, 2, constructors, 3);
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
				JS_CFUNC_DEF("Evaluate", 1, NumberSequenceEvaluate)
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, NumberSequenceNew)};
			Install<NumberSequence>(
				context, global, bound.NumberSequenceClass, "NumberSequence", members, 1, constructors, 1
			);
		}
		{
			static const JSCFunctionListEntry members[] = {
				JS_CFUNC_DEF("Evaluate", 1, ColorSequenceEvaluate)
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 2, ColorSequenceNew)};
			Install<ColorSequence>(
				context, global, bound.ColorSequenceClass, "ColorSequence", members, 1, constructors, 1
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
				JS_CFUNC_DEF("Evaluate", 1, TweenInfoEvaluate),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 6, TweenInfoNew)};
			Install<TweenInfo>(
				context, global, bound.TweenInfoClass, "TweenInfo", members, 5, constructors, 1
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
				JS_CFUNC_DEF("NextInteger", 2, RandomNextInteger),
				JS_CFUNC_DEF("NextUnitVector2", 0, RandomNextUnitVector2),
				JS_CFUNC_DEF("NextUnitVector3", 0, RandomNextUnitVector3),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 1, RandomNew)};
			Install<RandomStream>(context, global, bound.RandomClass, "Random", members, 4, constructors, 1);
		}
	}

	void InstallJsQueries(JSContext *context, JSValueConst global, JSValueConst workspace) {
		JsContext &bound = JsOf(context);

		{
			static const JSCFunctionListEntry members[] = {
				JS_CGETSET_DEF("CollisionGroup", RaycastParamsGet, RaycastParamsSet),
				JS_CGETSET_DEF("MaxParts", RaycastParamsGetMax, RaycastParamsSetMax),
			};
			static const JSCFunctionListEntry constructors[] = {JS_CFUNC_DEF("new", 0, RaycastParamsNew)};
			Install<RaycastFilter>(
				context, global, bound.RaycastParamsClass, "RaycastParams", members, 2, constructors, 1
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
			{"Raycast", WorkspaceRaycast, 3},
			{"RaycastThroughPortals", WorkspacePortalRaycast, 3},
			{"GetWormholeArm", WorkspaceGetWormholeArm, 2},
			{"GetRainExposure", WorkspaceGetRainExposure, 1},
			{"OverlapBox", WorkspaceOverlapBox, 3},
			{"OverlapSphere", WorkspaceOverlapSphere, 3},
			{"BlockCast", WorkspaceBlockCast, 4},
			{"SphereCast", WorkspaceSphereCast, 4},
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
	}
}
