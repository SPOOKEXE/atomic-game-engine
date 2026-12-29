#include "LuauBindings.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/script/LuauTags.hpp>

#include <array>
#include <cmath>
#include <lbuiltins.h>
#include <lgc.h>
#include <limits>
#include <lstate.h>
#include <ludata.h>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef luau_hasdirectform
#error "This is upstream's lbuiltins.h. The build has to put the one of mono.vendor/patches/luau first."
#endif

// The direct forms of the value types' functions.
//
// `a:Dot(b)` through a binding costs a call frame, an argument check and a push
// for each value, some 15 ns for work of 1. A direct form works on the VM's own
// stack slots instead, as `vector.dot` does. See `mono.vendor/patches/luau`.
//
// **A form answers exactly what its binding answers, or declines.** Both call the
// same function of `core`, so the forms below hold no arithmetic of their own. A
// form declines whatever is not the plain case: an argument that is missing, left
// over or of another type, several results, and every error. The binding then
// answers, or raises with its message.

namespace engine::script {
	namespace {
		using core::AABB;
		using core::CFrame;
		using core::Color3;
		using core::ColorSequence;
		using core::NumberSequence;
		using core::Ray;
		using core::Rect;
		using core::TweenInfo;
		using core::UDim;
		using core::UDim2;
		using core::Vector2;
		using core::Vector3;

		using DirectForm = luau_FastFunction;
		constexpr int DECLINED = -1;

		// The userdata tag of a value type.
		template <class T> constexpr int TAG_OF = -1;
		template <> constexpr int TAG_OF<AABB> = TAG_REGION3;
		template <> constexpr int TAG_OF<CFrame> = TAG_CFRAME;
		template <> constexpr int TAG_OF<Color3> = TAG_COLOR3;
		template <> constexpr int TAG_OF<ColorSequence> = TAG_COLOR_SEQUENCE;
		template <> constexpr int TAG_OF<NumberSequence> = TAG_NUMBER_SEQUENCE;
		template <> constexpr int TAG_OF<RandomStream> = TAG_RANDOM;
		template <> constexpr int TAG_OF<Ray> = TAG_RAY;
		template <> constexpr int TAG_OF<Rect> = TAG_RECT;
		template <> constexpr int TAG_OF<TweenInfo> = TAG_TWEEN_INFO;
		template <> constexpr int TAG_OF<UDim> = TAG_UDIM;
		template <> constexpr int TAG_OF<UDim2> = TAG_UDIM2;
		template <> constexpr int TAG_OF<Vector2> = TAG_VECTOR2;

		// Whether `value` is a `T` with nothing to convert.
		template <class T> bool Holds(const TValue *value) {
			if constexpr (std::is_same_v<T, float>) {
				return ttisnumber(value);
			} else if constexpr (std::is_same_v<T, int>) {
				if (!ttisnumber(value)) return false;
				const double number = nvalue(value);
				return number >= std::numeric_limits<int>::min() &&
					   number <= std::numeric_limits<int>::max() && number == std::trunc(number);
			} else if constexpr (std::is_same_v<T, Vector3>) {
				return ttisvector(value);
			} else {
				static_assert(TAG_OF<T> >= 0);
				return ttisuserdata(value) && uvalue(value)->tag == TAG_OF<T>;
			}
		}

		template <class T> decltype(auto) Read(TValue *value) {
			if constexpr (std::is_arithmetic_v<T>) {
				return static_cast<T>(nvalue(value));
			} else if constexpr (std::is_same_v<T, Vector3>) {
				const float *parts = vvalue(value);
				return Vector3{parts[0], parts[1], parts[2]};
			} else {
				return *reinterpret_cast<T *>(uvalue(value)->data);
			}
		}

		// Stores a result where the VM wants it. `CanWrite` was asked first.
		template <class T> void Write(lua_State *state, StkId result, const T &value) {
			if constexpr (std::is_same_v<T, bool>) {
				setbvalue(result, value);
			} else if constexpr (std::is_arithmetic_v<T>) {
				setnvalue(result, value);
			} else if constexpr (std::is_same_v<T, Vector3>) {
				setvvalue(state, result, value.X, value.Y, value.Z, 0.0f);
			} else {
				static_assert(std::is_trivially_destructible_v<T>);
				Udata *made = luaU_newudata(state, sizeof(T), TAG_OF<T>);
				made->metatable = state->global->udatamt[TAG_OF<T>];
				new (made->data) T(value);
				setuvalue(state, result, made);
			}
		}

		// Whether a `T` can be made here. A collection cannot run without a call
		// frame, so when one is due the binding makes the value and runs it.
		template <class T> bool CanWrite(lua_State *state) {
			if constexpr (std::is_arithmetic_v<T> || std::is_same_v<T, Vector3>) {
				return true;
			} else {
				return state->global->udatamt[TAG_OF<T>] != nullptr && !luaC_needsGC(state);
			}
		}

		template <class T> struct Unwrapped {
			using Type = T;
		};
		template <class T> struct Unwrapped<std::optional<T>> {
			using Type = T;
		};

		template <auto WORK, class Result, class... Arguments, size_t... Index>
		int Apply(
			Result (*)(Arguments...),
			std::index_sequence<Index...>,
			lua_State *state,
			StkId result,
			TValue *first,
			StkId rest
		) {
			using Value = typename Unwrapped<Result>::Type;
			// The VM hands the first argument apart from the others.
			const auto at = [&](size_t index) { return index == 0 ? first : rest + (index - 1); };
			if (!(Holds<std::remove_cvref_t<Arguments>>(at(Index)) && ...)) return DECLINED;
			if (!CanWrite<Value>(state)) return DECLINED;
			const Result made = WORK(Read<std::remove_cvref_t<Arguments>>(at(Index))...);
			if constexpr (std::is_same_v<Value, Result>) {
				Write(state, result, made);
			} else {
				if (!made.has_value()) return DECLINED;
				Write(state, result, *made);
			}
			return 1;
		}

		template <class Result, class... Arguments> constexpr auto Places(Result (*)(Arguments...)) {
			return std::index_sequence_for<Arguments...>();
		}

		// The direct form of plain functions over the value types: the first one
		// whose parameters the arguments fit answers. A function that returns an
		// empty optional declines.
		template <auto... WORK>
		int Direct(
			lua_State *state, StkId result, TValue *first, int resultCount, StkId rest, int argumentCount
		) {
			if (resultCount > 1) return DECLINED;
			int written = DECLINED;
			const auto attempt = [&]<auto ONE>() {
				constexpr auto PLACES = Places(ONE);
				if (argumentCount != static_cast<int>(PLACES.size())) return false;
				written = Apply<ONE>(ONE, PLACES, state, result, first, rest);
				return written != DECLINED;
			};
			(void)(attempt.template operator()<WORK>() || ...);
			return written;
		}

		struct NamedForm {
			std::string_view Type;
			std::string_view Name;
			DirectForm Form;
		};

		// Called with a colon.
		constexpr NamedForm METHODS[] = {
			{"Vector3", "Abs", Direct<+[](Vector3 v) { return v.Abs(); }>},
			{"Vector3", "Ceil", Direct<+[](Vector3 v) { return v.Ceil(); }>},
			{"Vector3", "Floor", Direct<+[](Vector3 v) { return v.Floor(); }>},
			{"Vector3", "Sign", Direct<+[](Vector3 v) { return v.Sign(); }>},
			{"Vector3", "Cross", Direct<+[](Vector3 v, Vector3 w) { return v.Cross(w); }>},
			{"Vector3", "Dot", Direct<+[](Vector3 v, Vector3 w) { return v.Dot(w); }>},
			{"Vector3",
			 "Angle",
			 Direct<
				 +[](Vector3 v, Vector3 w) { return v.Angle(w); },
				 +[](Vector3 v, Vector3 w, Vector3 axis) { return v.Angle(w, axis); }>},
			{"Vector3",
			 "FuzzyEq",
			 Direct<
				 +[](Vector3 v, Vector3 w) { return v.FuzzyEq(w); },
				 +[](Vector3 v, Vector3 w, float epsilon) { return v.FuzzyEq(w, epsilon); }>},
			{"Vector3", "Lerp", Direct<+[](Vector3 v, Vector3 w, float alpha) { return v.Lerp(w, alpha); }>},
			{"Vector3", "Max", Direct<+[](Vector3 v, Vector3 w) { return v.Max(w); }>},
			{"Vector3", "Min", Direct<+[](Vector3 v, Vector3 w) { return v.Min(w); }>},

			{"Vector2", "Dot", Direct<+[](const Vector2 &v, const Vector2 &w) { return v.Dot(w); }>},
			{"Vector2",
			 "Lerp",
			 Direct<+[](const Vector2 &v, const Vector2 &w, float alpha) { return v.Lerp(w, alpha); }>},

			{"Color3",
			 "Lerp",
			 Direct<+[](const Color3 &c, const Color3 &d, float alpha) { return c.Lerp(d, alpha); }>},

			{"CFrame", "Inverse", Direct<+[](const CFrame &f) { return f.Inverse(); }>},
			{"CFrame", "Orthonormalize", Direct<+[](const CFrame &f) { return f.Orthonormalize(); }>},
			{"CFrame",
			 "Lerp",
			 Direct<+[](const CFrame &f, const CFrame &g, float alpha) { return f.Lerp(g, alpha); }>},
			{"CFrame",
			 "ToWorldSpace",
			 Direct<+[](const CFrame &f, const CFrame &g) { return f.ToWorldSpace(g); }>},
			{"CFrame",
			 "ToObjectSpace",
			 Direct<+[](const CFrame &f, const CFrame &g) { return f.ToObjectSpace(g); }>},
			{"CFrame",
			 "PointToWorldSpace",
			 Direct<+[](const CFrame &f, Vector3 v) { return f.PointToWorldSpace(v); }>},
			{"CFrame",
			 "PointToObjectSpace",
			 Direct<+[](const CFrame &f, Vector3 v) { return f.PointToObjectSpace(v); }>},
			{"CFrame",
			 "VectorToWorldSpace",
			 Direct<+[](const CFrame &f, Vector3 v) { return f.VectorToWorldSpace(v); }>},
			{"CFrame",
			 "VectorToObjectSpace",
			 Direct<+[](const CFrame &f, Vector3 v) { return f.VectorToObjectSpace(v); }>},
			{"CFrame",
			 "AngleBetween",
			 Direct<+[](const CFrame &f, const CFrame &g) { return f.AngleBetween(g); }>},

			{"UDim2",
			 "Lerp",
			 Direct<+[](const UDim2 &u, const UDim2 &v, float alpha) { return u.Lerp(v, alpha); }>},

			{"NumberSequence",
			 "Evaluate",
			 Direct<+[](const NumberSequence &s, float time) { return s.Evaluate(time); }>},
			{"ColorSequence",
			 "Evaluate",
			 Direct<+[](const ColorSequence &s, float time) { return s.Evaluate(time); }>},
			{"TweenInfo",
			 "Evaluate",
			 Direct<+[](const TweenInfo &info, float alpha) { return info.Evaluate(alpha); }>},
			{"Ray", "PointAt", Direct<+[](const Ray &ray, float distance) { return ray.PointAt(distance); }>},

			{"Random",
			 "NextNumber",
			 Direct<
				 +[](RandomStream &stream) { return stream.Number(); },
				 +[](RandomStream &stream, float low, float high) { return stream.Number(low, high); }>},
			{"Random", "NextInteger", Direct<+[](RandomStream &stream, int low, int high) {
				 return high < low ? std::nullopt : std::optional<int>(stream.Integer(low, high));
			 }>},
			{"Random", "NextUnitVector2", Direct<+[](RandomStream &stream) { return stream.UnitVector2(); }>},
			{"Random", "NextUnitVector3", Direct<+[](RandomStream &stream) { return stream.UnitVector3(); }>},
		};

		// Read with a dot. A number or vector a userdata holds is not here: it is a
		// `DirectFields` entry, which the VM reads with no metamethod at all.
		constexpr NamedForm FIELDS[] = {
			{"Vector3", "Magnitude", Direct<+[](Vector3 v) { return v.Magnitude(); }>},
			// The zero vector has no `Unit`, and the binding says so.
			{"Vector3", "Unit", Direct<+[](Vector3 v) {
				 return v.Magnitude() <= 0.0f ? std::nullopt : std::optional<Vector3>(v.Unit());
			 }>},
			{"Vector2", "Unit", Direct<+[](const Vector2 &v) { return v.Unit(); }>},
			{"CFrame", "Rotation", Direct<+[](const CFrame &f) { return f.RotationOnly(); }>},
			{"UDim2", "X", Direct<+[](const UDim2 &u) { return u.X; }>},
			{"UDim2", "Width", Direct<+[](const UDim2 &u) { return u.X; }>},
			{"UDim2", "Y", Direct<+[](const UDim2 &u) { return u.Y; }>},
			{"UDim2", "Height", Direct<+[](const UDim2 &u) { return u.Y; }>},
			{"Rect", "Min", Direct<+[](const Rect &r) { return r.Min; }>},
			{"Rect", "Max", Direct<+[](const Rect &r) { return r.Max; }>},
			{"Region3", "CFrame", Direct<+[](const AABB &box) { return CFrame{box.Centre()}; }>},
		};

		constexpr auto LOOK_AT =
			+[](Vector3 from, Vector3 to) { return CFrame::LookAt(from, to, Vector3::YAxis); };
		constexpr auto LOOK_AT_UP =
			+[](Vector3 from, Vector3 to, Vector3 up) { return CFrame::LookAt(from, to, up); };
		constexpr auto LOOK_ALONG =
			+[](Vector3 at, Vector3 way) { return CFrame::LookAt(at, at + way, Vector3::YAxis); };
		constexpr auto LOOK_ALONG_UP =
			+[](Vector3 at, Vector3 way, Vector3 up) { return CFrame::LookAt(at, at + way, up); };
		constexpr auto EULER_XYZ =
			+[](float x, float y, float z) { return CFrame::FromEulerAnglesXYZ(x, y, z); };
		constexpr auto EULER_YXZ = +[](float x, float y, float z) { return CFrame::Angles(x, y, z); };

		// Constructors, on the type's own table, and metamethods.
		constexpr NamedForm FUNCTIONS[] = {
			{"Vector3", "__idiv", Direct<+[](Vector3 v, Vector3 w) { return (v / w).Floor(); }>},

			{"Vector2", "new", Direct<+[](float x, float y) { return Vector2{x, y}; }>},
			{"Vector2", "__add", Direct<+[](const Vector2 &v, const Vector2 &w) { return v + w; }>},
			{"Vector2", "__sub", Direct<+[](const Vector2 &v, const Vector2 &w) { return v - w; }>},
			{"Vector2",
			 "__mul",
			 Direct<
				 +[](const Vector2 &v, float scale) { return v * scale; },
				 +[](float scale, const Vector2 &v) { return v * scale; },
				 +[](const Vector2 &v, const Vector2 &w) { return v * w; }>},
			{"Vector2", "__div", Direct<+[](const Vector2 &v, float scale) { return v / scale; }>},
			{"Vector2", "__unm", Direct<+[](const Vector2 &v) { return -v; }>},
			{"Vector2", "__eq", Direct<+[](const Vector2 &v, const Vector2 &w) { return v == w; }>},

			{"Color3", "new", Direct<+[](float r, float g, float b) { return Color3::FromLinear(r, g, b); }>},
			{"Color3", "fromRGB", Direct<+[](float r, float g, float b) {
				 return Color3::FromLinear(r / 255.0f, g / 255.0f, b / 255.0f);
			 }>},
			{"Color3",
			 "fromHSV",
			 Direct<+[](float h, float s, float v) { return Color3::FromHSV(h, s, v); }>},
			{"Color3", "__eq", Direct<+[](const Color3 &c, const Color3 &d) {
				 return c.R == d.R && c.G == d.G && c.B == d.B;
			 }>},

			{"CFrame",
			 "new",
			 Direct<
				 +[](Vector3 at) { return CFrame{at}; },
				 +[](float x, float y, float z) { return CFrame{Vector3{x, y, z}}; }>},
			{"CFrame", "Angles", Direct<EULER_XYZ>},
			{"CFrame", "fromEulerAnglesXYZ", Direct<EULER_XYZ>},
			{"CFrame", "fromEulerAnglesYXZ", Direct<EULER_YXZ>},
			{"CFrame", "fromOrientation", Direct<EULER_YXZ>},
			{"CFrame", "lookAt", Direct<LOOK_AT, LOOK_AT_UP>},
			{"CFrame", "lookAlong", Direct<LOOK_ALONG, LOOK_ALONG_UP>},
			{"CFrame",
			 "fromAxisAngle",
			 Direct<+[](Vector3 axis, float angle) { return CFrame::FromAxisAngle(axis, angle); }>},
			// The fourth argument is ignored, as the binding ignores it.
			{"CFrame",
			 "fromMatrix",
			 Direct<
				 +[](Vector3 at, Vector3 right, Vector3 up) { return CFrame::FromMatrix(at, right, up); },
				 +[](Vector3 at, Vector3 right, Vector3 up, Vector3) {
					 return CFrame::FromMatrix(at, right, up);
				 }>},
			{"CFrame",
			 "fromRotationBetweenVectors",
			 Direct<+[](Vector3 from, Vector3 to) { return CFrame::FromRotationBetweenVectors(from, to); }>},
			{"CFrame",
			 "__mul",
			 Direct<
				 +[](const CFrame &f, const CFrame &g) { return f * g; },
				 +[](const CFrame &f, Vector3 v) { return f.PointToWorldSpace(v); }>},
			{"CFrame", "__add", Direct<+[](const CFrame &f, Vector3 v) {
				 CFrame moved = f;
				 moved.Position = f.Position + v;
				 return moved;
			 }>},
			{"CFrame", "__sub", Direct<+[](const CFrame &f, Vector3 v) {
				 CFrame moved = f;
				 moved.Position = f.Position - v;
				 return moved;
			 }>},

			{"UDim", "new", Direct<+[](float scale, float offset) { return UDim{scale, offset}; }>},
			{"UDim", "__eq", Direct<+[](const UDim &u, const UDim &v) { return u == v; }>},
			{"UDim2",
			 "new",
			 Direct<
				 +[](float xScale, float xOffset, float yScale, float yOffset) {
					 return UDim2{xScale, xOffset, yScale, yOffset};
				 },
				 +[](const UDim &x, const UDim &y) { return UDim2{x, y}; }>},
			{"UDim2", "fromScale", Direct<+[](float x, float y) { return UDim2{x, 0.0f, y, 0.0f}; }>},
			{"UDim2", "fromOffset", Direct<+[](float x, float y) { return UDim2{0.0f, x, 0.0f, y}; }>},
			{"UDim2", "__add", Direct<+[](const UDim2 &u, const UDim2 &v) { return u + v; }>},
			{"UDim2", "__sub", Direct<+[](const UDim2 &u, const UDim2 &v) { return u - v; }>},
			{"UDim2", "__eq", Direct<+[](const UDim2 &u, const UDim2 &v) { return u == v; }>},

			{"Rect",
			 "new",
			 Direct<
				 +[](const Vector2 &low, const Vector2 &high) { return Rect{low, high}; },
				 +[](float left, float top, float right, float bottom) {
					 return Rect{left, top, right, bottom};
				 }>},
			{"Rect", "__eq", Direct<+[](const Rect &r, const Rect &s) { return r == s; }>},
			{"Region3", "new", Direct<+[](Vector3 low, Vector3 high) { return AABB{low, high}; }>},
			{"Ray", "new", Direct<+[](Vector3 from, Vector3 way) { return Ray{from, way.Unit()}; }>},
		};

		// Every vector shares one type, which has no tag.
		constexpr size_t VECTOR_SLOT = LUA_UTAG_LIMIT;

		size_t SlotOf(std::string_view type) {
			constexpr std::pair<std::string_view, size_t> SLOTS[] = {
				{"Vector3", VECTOR_SLOT},
				{"Vector2", TAG_VECTOR2},
				{"Color3", TAG_COLOR3},
				{"CFrame", TAG_CFRAME},
				{"UDim2", TAG_UDIM2},
				{"Rect", TAG_RECT},
				{"Region3", TAG_REGION3},
				{"NumberSequence", TAG_NUMBER_SEQUENCE},
				{"ColorSequence", TAG_COLOR_SEQUENCE},
				{"TweenInfo", TAG_TWEEN_INFO},
				{"Ray", TAG_RAY},
				{"Random", TAG_RANDOM},
			};
			for (const auto &[name, slot] : SLOTS)
				if (name == type) return slot;
			return VECTOR_SLOT + 1;
		}

		// Forms by type and then by the number `MethodAtom` gave the name.
		using MemberForms = std::array<std::vector<DirectForm>, VECTOR_SLOT + 1>;

		MemberForms ByAtom(std::span<const NamedForm> named) {
			MemberForms forms;
			for (const NamedForm &entry : named) {
				const auto atom =
					static_cast<size_t>(MethodAtom(nullptr, entry.Name.data(), entry.Name.size()));
				std::vector<DirectForm> &type = forms.at(SlotOf(entry.Type));
				if (type.size() <= atom) type.resize(atom + 1, nullptr);
				type.at(atom) = entry.Form;
			}
			return forms;
		}

		// The form of the member `name` of `self`, or null.
		DirectForm FormOf(const MemberForms &forms, const TValue *self, const TString *name) {
			size_t slot = VECTOR_SLOT;
			if (ttisuserdata(self)) {
				slot = uvalue(self)->tag;
				if (slot >= LUA_UTAG_LIMIT) return nullptr;
			} else if (!ttisvector(self)) {
				return nullptr;
			}
			// A string made as a script runs has no number until it is asked for.
			const std::vector<DirectForm> &type = forms[slot];
			return name->atom >= 0 && static_cast<size_t>(name->atom) < type.size()
					   ? type[static_cast<size_t>(name->atom)]
					   : nullptr;
		}

		// `__namecall`: the VM left the method's name in the state.
		int DirectNamecall(
			lua_State *state, StkId result, TValue *first, int resultCount, StkId rest, int argumentCount
		) {
			static const MemberForms FORMS = ByAtom(METHODS);
			if (argumentCount < 1 || state->namecall == nullptr) return DECLINED;
			const DirectForm form = FormOf(FORMS, first, state->namecall);
			return form != nullptr ? form(state, result, first, resultCount, rest, argumentCount) : DECLINED;
		}

		// `__index`: the name is the second argument, and the form takes the value.
		int DirectIndex(
			lua_State *state, StkId result, TValue *first, int resultCount, StkId rest, int argumentCount
		) {
			static const MemberForms FORMS = ByAtom(FIELDS);
			if (argumentCount != 2 || !ttisstring(rest)) return DECLINED;
			const DirectForm form = FormOf(FORMS, first, tsvalue(rest));
			return form != nullptr ? form(state, result, first, resultCount, rest, 1) : DECLINED;
		}

		DirectForm FunctionForm(std::string_view type, std::string_view name) {
			if (name == "__namecall") return DirectNamecall;
			if (name == "__index") return DirectIndex;
			for (const NamedForm &entry : FUNCTIONS)
				if (entry.Type == type && entry.Name == name) return entry.Form;
			return nullptr;
		}
	}

	std::vector<std::string_view> DirectMemberNames() {
		std::vector<std::string_view> names;
		for (const NamedForm &entry : METHODS)
			names.push_back(entry.Name);
		for (const NamedForm &entry : FIELDS)
			names.push_back(entry.Name);
		return names;
	}

	void PushValueFunction(
		lua_State *state, const char *type, lua_CFunction function, const char *name, bool profiled
	) {
		const DirectForm form = FunctionForm(type, name);
		if (form != nullptr) lua_pushlightuserdata(state, reinterpret_cast<void *>(form));
		const int upvalues = form != nullptr ? 1 : 0;
		if (profiled) {
			PushProfiledClosure(state, function, name, upvalues);
		} else {
			lua_pushcclosurek(state, function, name, upvalues, nullptr);
		}
		if (form != nullptr) luau_setdirectform(clvalue(state->top - 1));
	}
}
