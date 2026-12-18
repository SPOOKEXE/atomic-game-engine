#include "LuauBindings.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/script/Datatypes.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <lualib.h>
#include <numbers>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using core::CFrame;
		using core::Color3;
		using core::Vector3;

		// --- methods of a value type -----------------------------------------
		//
		// **Held in one table in the registry rather than pushed as a fresh
		// closure per lookup.** `v:Dot(other)` or `frame:Inverse()` in a loop
		// would otherwise allocate a C closure on every call, and vector maths is
		// exactly the thing scripts do in loops. `OpenValues` builds each table
		// once, under a registry key of its type.

		void OpenMethods(lua_State *state, const char *table, const luaL_Reg *methods) {
			lua_newtable(state);
			RegisterProfiledFunctions(state, methods);
			lua_setfield(state, LUA_REGISTRYINDEX, table);
		}

		// Pushes the method `name`, or nothing when the type has none. The caller
		// raises then, so `frame:Inverze()` is an error with a line number instead
		// of "attempt to call a nil value".
		bool PushMethod(lua_State *state, const char *table, const char *name) {
			lua_getfield(state, LUA_REGISTRYINDEX, table);
			lua_getfield(state, -1, name);
			lua_remove(state, -2);
			if (!lua_isnil(state, -1)) return true;
			lua_pop(state, 1);
			return false;
		}

		// --- Vector3 ---------------------------------------------------------

		int Vector3New(lua_State *state) {
			const auto x = static_cast<float>(luaL_optnumber(state, 1, 0.0));
			const auto y = static_cast<float>(luaL_optnumber(state, 2, 0.0));
			const auto z = static_cast<float>(luaL_optnumber(state, 3, 0.0));

			*PushVector3(state) = Vector3{x, y, z};
			return 1;
		}

		// `Vector3.FromNormalId(Enum.NormalId.Top)` - a face of a box as the
		// direction it points.
		//
		// **Capitalised, because Roblox capitalises these two and not `new`.**
		// It reads as an inconsistency and is one, but it is Roblox's, and a
		// second spelling of one constructor is the duplicate `AGENTS.md` calls
		// the most expensive kind of debt.
		//
		// The face-to-direction mapping is `script::DirectionOfNormalId`, shared
		// with the JavaScript surface so the two cannot drift.
		int Vector3FromNormalId(lua_State *state) {
			core::Name member;
			Vector3 direction;

			if (!ReadEnumValue(state, 1, core::Name("NormalId"), member) ||
				!DirectionOfNormalId(member, direction)) {
				luaL_errorL(state, "FromNormalId needs an Enum.NormalId");
			}

			*PushVector3(state) = direction;
			return 1;
		}

		// `Vector3.FromAxis(Enum.Axis.Y)`.
		int Vector3FromAxis(lua_State *state) {
			core::Name member;
			Vector3 direction;

			if (!ReadEnumValue(state, 1, core::Name("Axis"), member) || !DirectionOfAxis(member, direction)) {
				luaL_errorL(state, "FromAxis needs an Enum.Axis");
			}

			*PushVector3(state) = direction;
			return 1;
		}

		// --- the methods a script calls with a colon -------------------------
		//
		// The vector is argument one, because `v:Dot(other)` passes it there.
		// Each one is `core::Vector3`'s own arithmetic and none of it is
		// implemented here: the JavaScript surface calls the same functions, so
		// the two languages cannot answer differently about the same vector.

		int Vector3Abs(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Abs();
			return 1;
		}

		int Vector3Ceil(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Ceil();
			return 1;
		}

		int Vector3Floor(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Floor();
			return 1;
		}

		int Vector3Sign(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Sign();
			return 1;
		}

		int Vector3Cross(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Cross(CheckVector3(state, 2));
			return 1;
		}

		int Vector3Dot(lua_State *state) {
			lua_pushnumber(state, CheckVector3(state, 1).Dot(CheckVector3(state, 2)));
			return 1;
		}

		// `v:Angle(other)` is unsigned, from zero to pi. `v:Angle(other, axis)`
		// is signed by which side of `axis` the turn goes, which is what a
		// steering routine actually needs - the unsigned form cannot tell left
		// from right.
		int Vector3Angle(lua_State *state) {
			const Vector3 self = CheckVector3(state, 1);
			const Vector3 other = CheckVector3(state, 2);

			if (lua_touserdatatagged(state, 3, TAG_VECTOR3) != nullptr) {
				lua_pushnumber(state, self.Angle(other, CheckVector3(state, 3)));
				return 1;
			}

			lua_pushnumber(state, self.Angle(other));
			return 1;
		}

		// The epsilon is left to `core::Vector3::FuzzyEq` when a script omits
		// it, rather than repeated here: a default written down twice is a
		// default that means two things the first time one of them moves.
		int Vector3FuzzyEq(lua_State *state) {
			const Vector3 self = CheckVector3(state, 1);
			const Vector3 other = CheckVector3(state, 2);

			if (lua_isnoneornil(state, 3)) {
				lua_pushboolean(state, self.FuzzyEq(other));
				return 1;
			}

			lua_pushboolean(state, self.FuzzyEq(other, static_cast<float>(luaL_checknumber(state, 3))));
			return 1;
		}

		int Vector3Lerp(lua_State *state) {
			const Vector3 self = CheckVector3(state, 1);
			const Vector3 goal = CheckVector3(state, 2);
			const auto alpha = static_cast<float>(luaL_checknumber(state, 3));

			*PushVector3(state) = self.Lerp(goal, alpha);
			return 1;
		}

		int Vector3Max(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Max(CheckVector3(state, 2));
			return 1;
		}

		int Vector3Min(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1).Min(CheckVector3(state, 2));
			return 1;
		}

		const luaL_Reg VECTOR3_METHODS[] = {
			{"Abs", Vector3Abs},
			{"Ceil", Vector3Ceil},
			{"Floor", Vector3Floor},
			{"Sign", Vector3Sign},
			{"Cross", Vector3Cross},
			{"Dot", Vector3Dot},
			{"Angle", Vector3Angle},
			{"FuzzyEq", Vector3FuzzyEq},
			{"Lerp", Vector3Lerp},
			{"Max", Vector3Max},
			{"Min", Vector3Min},
			{nullptr, nullptr},
		};
		constexpr const char *VECTOR3_METHOD_TABLE = "engine.vector3.methods";

		int Vector3Index(lua_State *state) {
			const Vector3 &value = CheckVector3(state, 1);
			const char *field = luaL_checkstring(state, 2);

			// Roblox spells these upper case and a script author will type them
			// that way. Lower case is accepted too rather than being a silent
			// nil, because `v.x` is what every Lua habit reaches for first.
			// Single-character names only, so `v.Xyz` is an error, not `v.X`.
			switch (field[1] == '\0' ? field[0] : '\0') {
			case 'X':
			case 'x':
				lua_pushnumber(state, value.X);
				return 1;
			case 'Y':
			case 'y':
				lua_pushnumber(state, value.Y);
				return 1;
			case 'Z':
			case 'z':
				lua_pushnumber(state, value.Z);
				return 1;
			default:
				break;
			}

			// **`Magnitude` and `Unit`, which the declarations have always
			// promised and this never delivered.** `engine.d.luau` carries both
			// on `Vector3`, `Vector2` implements both, and a script reaching for
			// `direction.Unit` got "Vector3 has no member 'Unit'" at run time
			// after typechecking clean. `bindings-check` cannot see it: it
			// compares the declarations against the *class table*, and a value
			// type's members are in neither.
			if (std::strcmp(field, "Magnitude") == 0) {
				lua_pushnumber(state, value.Magnitude());
				return 1;
			}

			if (std::strcmp(field, "Unit") == 0) {
				// A zero vector has no direction, and normalising one gives
				// three NaNs that propagate into a transform and surface as
				// geometry vanishing somewhere else entirely. Named here.
				if (value.Magnitude() <= 0.0f) {
					luaL_errorL(state, "the zero vector has no Unit");
				}
				*PushVector3(state) = value.Unit();
				return 1;
			}

			if (PushMethod(state, VECTOR3_METHOD_TABLE, field)) return 1;

			luaL_errorL(state, "Vector3 has no member '%s'", field);
		}

		int Vector3ToString(lua_State *state) {
			const Vector3 &value = CheckVector3(state, 1);
			lua_pushfstring(state, "%f, %f, %f", value.X, value.Y, value.Z);
			return 1;
		}

		// --- Color3 ----------------------------------------------------------

		int Color3New(lua_State *state) {
			const auto r = static_cast<float>(luaL_optnumber(state, 1, 0.0));
			const auto g = static_cast<float>(luaL_optnumber(state, 2, 0.0));
			const auto b = static_cast<float>(luaL_optnumber(state, 3, 0.0));

			*PushColor3(state) = Color3::FromLinear(r, g, b);
			return 1;
		}

		// 0-255, the way an author reads a colour off a palette. Roblox has both
		// and `fromRGB` is the one that appears in real code.
		int Color3FromRgb(lua_State *state) {
			const auto r = static_cast<float>(luaL_optnumber(state, 1, 0.0));
			const auto g = static_cast<float>(luaL_optnumber(state, 2, 0.0));
			const auto b = static_cast<float>(luaL_optnumber(state, 3, 0.0));

			*PushColor3(state) = Color3::FromLinear(r / 255.0f, g / 255.0f, b / 255.0f);
			return 1;
		}

		// Hue, saturation and value in `[0, 1]`, stored as is like `fromRGB`.
		int Color3FromHsv(lua_State *state) {
			*PushColor3(state) = Color3::FromHSV(
				static_cast<float>(luaL_checknumber(state, 1)),
				static_cast<float>(luaL_checknumber(state, 2)),
				static_cast<float>(luaL_checknumber(state, 3))
			);
			return 1;
		}

		int Color3FromHex(lua_State *state) {
			const char *text = luaL_checkstring(state, 1);
			Color3 value;
			if (!Color3::FromHex(text, value)) {
				luaL_errorL(state, "Color3.fromHex: '%s' is not rrggbb or rgb", text);
			}
			*PushColor3(state) = value;
			return 1;
		}

		// Both `Color3.toHSV(c)` and `c:ToHSV()`: three numbers.
		int Color3ToHsv(lua_State *state) {
			float hue = 0.0f, saturation = 0.0f, value = 0.0f;
			CheckColor3(state, 1).ToHSV(hue, saturation, value);
			lua_pushnumber(state, hue);
			lua_pushnumber(state, saturation);
			lua_pushnumber(state, value);
			return 3;
		}

		int Color3ToHex(lua_State *state) {
			const std::string text = CheckColor3(state, 1).ToHex();
			lua_pushlstring(state, text.data(), text.size());
			return 1;
		}

		int Color3Lerp(lua_State *state) {
			const Color3 self = CheckColor3(state, 1);
			const Color3 goal = CheckColor3(state, 2);
			*PushColor3(state) = self.Lerp(goal, static_cast<float>(luaL_checknumber(state, 3)));
			return 1;
		}

		const luaL_Reg COLOR3_METHODS[] = {
			{"ToHSV", Color3ToHsv},
			{"ToHex", Color3ToHex},
			{"Lerp", Color3Lerp},
			{nullptr, nullptr},
		};
		constexpr const char *COLOR3_METHOD_TABLE = "engine.color3.methods";

		int Color3Index(lua_State *state) {
			const Color3 &value = CheckColor3(state, 1);
			const char *field = luaL_checkstring(state, 2);

			// Single-character names only, so `c.Red` is an error, not `c.R`.
			switch (field[1] == '\0' ? field[0] : '\0') {
			case 'R':
			case 'r':
				lua_pushnumber(state, value.R);
				return 1;
			case 'G':
			case 'g':
				lua_pushnumber(state, value.G);
				return 1;
			case 'B':
			case 'b':
				lua_pushnumber(state, value.B);
				return 1;
			default:
				break;
			}

			if (PushMethod(state, COLOR3_METHOD_TABLE, field)) return 1;

			luaL_errorL(state, "Color3 has no member '%s'", field);
		}

		// --- CFrame ----------------------------------------------------------

		int CFrameNew(lua_State *state) {
			// **A `Vector3` or three numbers, because Roblox takes both.** An
			// author holding a position writes `CFrame.new(position)` far more
			// often than they unpack it, and a binding that only took numbers
			// made every such line a type error naming the wrong argument.
			if (lua_touserdatatagged(state, 1, TAG_VECTOR3) != nullptr) {
				const Vector3 position = CheckVector3(state, 1);
				*PushCFrame(state) = CFrame{position};
				return 1;
			}

			const auto x = static_cast<float>(luaL_optnumber(state, 1, 0.0));
			const auto y = static_cast<float>(luaL_optnumber(state, 2, 0.0));
			const auto z = static_cast<float>(luaL_optnumber(state, 3, 0.0));
			const Vector3 position{x, y, z};

			// **Roblox's other two arities, told apart by how many numbers
			// arrived.** Seven is a position and a quaternion; twelve is a
			// position and a row-major rotation matrix. Counting arguments
			// rather than asking for a mode is what Roblox does, and a script
			// that serialised a CFrame with `GetComponents` hands the twelve
			// straight back here.
			// **Twelve tested before seven**, because `>= 7` matches a
			// twelve-argument call too and would swallow it: the rotation matrix
			// form would silently read its first four numbers as a quaternion
			// and produce a frame nothing complained about.
			const int given = lua_gettop(state);

			if (given >= 12) {
				// Row-major, as `GetComponents` reports them, so the columns
				// `FromMatrix` wants are the strided reads below.
				const auto at = [state](int index) {
					return static_cast<float>(luaL_checknumber(state, index));
				};
				*PushCFrame(state) = CFrame::FromMatrix(
					position, Vector3{at(4), at(7), at(10)}, Vector3{at(5), at(8), at(11)}
				);
				return 1;
			}

			if (given >= 7) {
				const auto qx = static_cast<float>(luaL_checknumber(state, 4));
				const auto qy = static_cast<float>(luaL_checknumber(state, 5));
				const auto qz = static_cast<float>(luaL_checknumber(state, 6));
				const auto qw = static_cast<float>(luaL_checknumber(state, 7));

				CFrame frame;
				frame.Position = position;
				frame.QuaternionX = qx;
				frame.QuaternionY = qy;
				frame.QuaternionZ = qz;
				frame.QuaternionW = qw;

				// **Normalised on the way in.** A caller writing four numbers by
				// hand almost never writes a unit quaternion, and every function
				// on this type documents that it expects one - an unnormalised
				// rotation silently scales whatever it transforms.
				*PushCFrame(state) = frame.Orthonormalize();
				return 1;
			}

			*PushCFrame(state) = CFrame{position};
			return 1;
		}

		// **Radians, because Roblox's `CFrame.Angles` is radians** - and the
		// `Orientation` property is degrees, because Roblox's is degrees.
		//
		// That looks like an inconsistency and it is Roblox's, reproduced
		// deliberately. An author's fingers already type `CFrame.Angles(0,
		// math.rad(90), 0)`; a binding that quietly took degrees here would
		// turn every one of those into a rotation 57 times too small, and the
		// scene would look wrong rather than fail.
		// `CFrame.Angles(rx, ry, rz)` and `CFrame.fromEulerAnglesXYZ(rx, ry, rz)`.
		//
		// **X, then Y, then Z, which is what these two names mean in Roblox and
		// is not what this bound until v0.18.** It called `CFrame::Angles`,
		// which composes Y-X-Z - Roblox's `fromOrientation` - so a script pasted
		// from Roblox turned the wrong way whenever it named two axes at once.
		// One axis at a time is identical under either order, which is why it
		// went unnoticed.
		int CFrameEulerXYZ(lua_State *state) {
			const auto rx = static_cast<float>(luaL_checknumber(state, 1));
			const auto ry = static_cast<float>(luaL_checknumber(state, 2));
			const auto rz = static_cast<float>(luaL_checknumber(state, 3));

			*PushCFrame(state) = CFrame::FromEulerAnglesXYZ(rx, ry, rz);
			return 1;
		}

		// `CFrame.fromEulerAnglesYXZ` and `CFrame.fromOrientation`, which Roblox
		// spells two ways for one function. This is the order `BasePart.
		// Orientation` round-trips through, in Roblox and here.
		int CFrameEulerYXZ(lua_State *state) {
			const auto rx = static_cast<float>(luaL_checknumber(state, 1));
			const auto ry = static_cast<float>(luaL_checknumber(state, 2));
			const auto rz = static_cast<float>(luaL_checknumber(state, 3));

			*PushCFrame(state) = CFrame::Angles(rx, ry, rz);
			return 1;
		}

		int CFrameFromAxisAngle(lua_State *state) {
			const Vector3 axis = CheckVector3(state, 1);
			const auto angle = static_cast<float>(luaL_checknumber(state, 2));

			*PushCFrame(state) = CFrame::FromAxisAngle(axis, angle);
			return 1;
		}

		// `CFrame.fromMatrix(position, vX, vY, vZ)`.
		//
		// The fourth argument is accepted and ignored, as Roblox's is optional:
		// a third basis vector is fully determined by the first two, and honouring
		// a caller's disagreeing one would be honouring a basis that is not a
		// rotation. `CFrame::FromMatrix` derives it.
		int CFrameFromMatrix(lua_State *state) {
			const Vector3 position = CheckVector3(state, 1);
			const Vector3 right = CheckVector3(state, 2);
			const Vector3 up = CheckVector3(state, 3);

			*PushCFrame(state) = CFrame::FromMatrix(position, right, up);
			return 1;
		}

		int CFrameFromRotationBetween(lua_State *state) {
			const Vector3 from = CheckVector3(state, 1);
			const Vector3 to = CheckVector3(state, 2);

			*PushCFrame(state) = CFrame::FromRotationBetweenVectors(from, to);
			return 1;
		}

		// `CFrame.lookAlong(at, direction, up)` - `lookAt` given a direction
		// rather than a target, which is the form a caller holding a velocity
		// already has.
		int CFrameLookAlong(lua_State *state) {
			const Vector3 at = CheckVector3(state, 1);
			const Vector3 direction = CheckVector3(state, 2);
			const Vector3 up = lua_touserdatatagged(state, 3, TAG_VECTOR3) != nullptr ? CheckVector3(state, 3)
																					  : Vector3::YAxis;

			*PushCFrame(state) = CFrame::LookAt(at, at + direction, up);
			return 1;
		}

		// `CFrame.lookAt(from, to, up)` - Roblox's, and the one a camera needs.
		//
		// **Without it a camera can only be placed, not aimed.** `CFrame.new`
		// carries identity rotation, which in this engine's convention looks
		// down -Z - so a camera positioned behind a mirror to reflect it faced
		// away from the mirror and rendered empty space. That was a real bug in
		// `Mirrors-1-world.luau`, and it is the sort a binding gap produces:
		// the script was correct about *where* and had no way to say *which
		// way*.
		int CFrameLookAt(lua_State *state) {
			const Vector3 from = CheckVector3(state, 1);
			const Vector3 to = CheckVector3(state, 2);

			const Vector3 up = lua_touserdatatagged(state, 3, TAG_VECTOR3) != nullptr ? CheckVector3(state, 3)
																					  : Vector3::YAxis;

			*PushCFrame(state) = CFrame::LookAt(from, to, up);
			return 1;
		}

		// `a * b`, which is how a Roblox author composes a transform: an orbit
		// is `CFrame.Angles(0, angle, 0) * CFrame.new(radius, 0, 0)` and a spin
		// is `part.CFrame *= CFrame.Angles(...)`. Without this the idiom that
		// every rotation tutorial opens with does not exist.
		int CFrameMultiply(lua_State *state) {
			const CFrame &left = CheckCFrame(state, 1);

			// `CFrame * Vector3` transforms a point into the frame's space,
			// which is the other half of the same idiom.
			if (lua_touserdatatagged(state, 2, TAG_VECTOR3) != nullptr) {
				*PushVector3(state) = left.PointToWorldSpace(CheckVector3(state, 2));
				return 1;
			}

			*PushCFrame(state) = left * CheckCFrame(state, 2);
			return 1;
		}

		// `CFrame + Vector3` and `CFrame - Vector3`, which Roblox has and which
		// move a frame without turning it.
		//
		// **Translation only, and that is the distinction from `*`.** `frame *
		// CFrame.new(offset)` moves by the offset expressed in the frame's own
		// space; this moves by it in world space. The two agree only for an
		// unrotated frame, which is exactly the case a test would use if nobody
		// had thought about it.
		int CFrameAdd(lua_State *state) {
			const CFrame &frame = CheckCFrame(state, 1);
			CFrame moved = frame;
			moved.Position = frame.Position + CheckVector3(state, 2);

			*PushCFrame(state) = moved;
			return 1;
		}

		int CFrameSubtract(lua_State *state) {
			const CFrame &frame = CheckCFrame(state, 1);
			CFrame moved = frame;
			moved.Position = frame.Position - CheckVector3(state, 2);

			*PushCFrame(state) = moved;
			return 1;
		}

		// --- CFrame methods ---------------------------------------------------

		int CFrameInverse(lua_State *state) {
			*PushCFrame(state) = CheckCFrame(state, 1).Inverse();
			return 1;
		}

		int CFrameOrthonormalize(lua_State *state) {
			*PushCFrame(state) = CheckCFrame(state, 1).Orthonormalize();
			return 1;
		}

		int CFrameLerpMethod(lua_State *state) {
			const CFrame &from = CheckCFrame(state, 1);
			const CFrame &to = CheckCFrame(state, 2);
			const auto alpha = static_cast<float>(luaL_checknumber(state, 3));

			// `Lerp` and not `NLerp`, because Roblox's is constant angular speed
			// and a script asking to interpolate over a second wants that. The
			// cheap one is for the interpolator between two ticks, which is C++.
			*PushCFrame(state) = from.Lerp(to, alpha);
			return 1;
		}

		int CFrameToWorldSpaceMethod(lua_State *state) {
			*PushCFrame(state) = CheckCFrame(state, 1).ToWorldSpace(CheckCFrame(state, 2));
			return 1;
		}

		int CFrameToObjectSpaceMethod(lua_State *state) {
			*PushCFrame(state) = CheckCFrame(state, 1).ToObjectSpace(CheckCFrame(state, 2));
			return 1;
		}

		int CFramePointToWorld(lua_State *state) {
			*PushVector3(state) = CheckCFrame(state, 1).PointToWorldSpace(CheckVector3(state, 2));
			return 1;
		}

		int CFramePointToObject(lua_State *state) {
			*PushVector3(state) = CheckCFrame(state, 1).PointToObjectSpace(CheckVector3(state, 2));
			return 1;
		}

		int CFrameVectorToWorld(lua_State *state) {
			*PushVector3(state) = CheckCFrame(state, 1).VectorToWorldSpace(CheckVector3(state, 2));
			return 1;
		}

		int CFrameVectorToObject(lua_State *state) {
			*PushVector3(state) = CheckCFrame(state, 1).VectorToObjectSpace(CheckVector3(state, 2));
			return 1;
		}

		// Twelve return values, as Roblox's does. Not a table: the call site is
		// `local x, y, z, r00 = frame:GetComponents()`, and a table would be an
		// allocation plus twelve index operations to reach the same numbers.
		int CFrameGetComponents(lua_State *state) {
			const std::array<float, 12> parts = CheckCFrame(state, 1).GetComponents();
			for (const float part : parts) {
				lua_pushnumber(state, part);
			}
			return static_cast<int>(parts.size());
		}

		int CFrameToEulerXYZ(lua_State *state) {
			const Vector3 angles = CheckCFrame(state, 1).ToEulerAnglesXYZ();
			lua_pushnumber(state, angles.X);
			lua_pushnumber(state, angles.Y);
			lua_pushnumber(state, angles.Z);
			return 3;
		}

		// `ToEulerAnglesYXZ` and `ToOrientation`, one function under two Roblox
		// names. This is the order `BasePart.Orientation` uses.
		int CFrameToEulerYXZ(lua_State *state) {
			const Vector3 angles = CheckCFrame(state, 1).ToAngles();
			lua_pushnumber(state, angles.X);
			lua_pushnumber(state, angles.Y);
			lua_pushnumber(state, angles.Z);
			return 3;
		}

		int CFrameToAxisAngleMethod(lua_State *state) {
			Vector3 axis;
			float angle = 0.0f;
			CheckCFrame(state, 1).ToAxisAngle(axis, angle);

			*PushVector3(state) = axis;
			lua_pushnumber(state, angle);
			return 2;
		}

		int CFrameFuzzyEqMethod(lua_State *state) {
			const CFrame &frame = CheckCFrame(state, 1);
			const CFrame &other = CheckCFrame(state, 2);

			// Roblox's default epsilon. Named rather than spelled inline so the
			// two runtimes cannot drift apart on it.
			constexpr float DEFAULT_EPSILON = 1.0e-5f;
			const auto epsilon = static_cast<float>(luaL_optnumber(state, 3, DEFAULT_EPSILON));

			lua_pushboolean(state, frame.FuzzyEq(other, epsilon) ? 1 : 0);
			return 1;
		}

		int CFrameAngleBetweenMethod(lua_State *state) {
			lua_pushnumber(state, CheckCFrame(state, 1).AngleBetween(CheckCFrame(state, 2)));
			return 1;
		}

		const luaL_Reg CFRAME_METHODS[] = {
			{"Inverse", CFrameInverse},
			{"Orthonormalize", CFrameOrthonormalize},
			{"Lerp", CFrameLerpMethod},
			{"ToWorldSpace", CFrameToWorldSpaceMethod},
			{"ToObjectSpace", CFrameToObjectSpaceMethod},
			{"PointToWorldSpace", CFramePointToWorld},
			{"PointToObjectSpace", CFramePointToObject},
			{"VectorToWorldSpace", CFrameVectorToWorld},
			{"VectorToObjectSpace", CFrameVectorToObject},
			{"GetComponents", CFrameGetComponents},
			// Roblox's lower-case alias for the same twelve numbers.
			{"components", CFrameGetComponents},
			{"ToEulerAnglesXYZ", CFrameToEulerXYZ},
			{"ToEulerAnglesYXZ", CFrameToEulerYXZ},
			{"ToOrientation", CFrameToEulerYXZ},
			{"ToAxisAngle", CFrameToAxisAngleMethod},
			{"FuzzyEq", CFrameFuzzyEqMethod},
			{"AngleBetween", CFrameAngleBetweenMethod},
			{nullptr, nullptr},
		};

		constexpr const char *CFRAME_METHOD_TABLE = "engine.cframe.methods";

		// The fields `CFrameIndex` answers before it looks for a method.
		enum class CFrameField { Position, Rotation, X, Y, Z, RightVector, UpVector, LookVector, ZVector };

		struct CFrameMember {
			std::string_view Name;
			CFrameField Field;
		};

		// Sorted by name for `std::ranges::lower_bound`. `p` beside `Position`
		// and lower-case axes for the reason `Vector3` accepts `x`: they are the
		// spellings a long-standing Roblox habit reaches for, and a silent nil
		// is a worse answer than an alias.
		//
		// **Six names for three columns, because Roblox has six.**
		// `RightVector`/`UpVector` and `XVector`/`YVector` are the same
		// directions under two spellings; `LookVector` and `ZVector` are the
		// pair that differ, one being the negation of the other.
		constexpr CFrameMember CFRAME_FIELDS[] = {
			{"LookVector", CFrameField::LookVector},
			{"Position", CFrameField::Position},
			{"RightVector", CFrameField::RightVector},
			{"Rotation", CFrameField::Rotation},
			{"UpVector", CFrameField::UpVector},
			{"X", CFrameField::X},
			{"XVector", CFrameField::RightVector},
			{"Y", CFrameField::Y},
			{"YVector", CFrameField::UpVector},
			{"Z", CFrameField::Z},
			{"ZVector", CFrameField::ZVector},
			{"p", CFrameField::Position},
			{"x", CFrameField::X},
			{"y", CFrameField::Y},
			{"z", CFrameField::Z},
		};

		static_assert(
			std::ranges::is_sorted(CFRAME_FIELDS, {}, &CFrameMember::Name),
			"CFRAME_FIELDS must stay sorted by name"
		);

		// Pushes one field of `value`.
		void PushCFrameField(lua_State *state, const CFrame &value, CFrameField field) {
			switch (field) {
			case CFrameField::Position:
				*PushVector3(state) = value.Position;
				return;
			case CFrameField::Rotation:
				*PushCFrame(state) = value.RotationOnly();
				return;
			case CFrameField::X:
				lua_pushnumber(state, value.Position.X);
				return;
			case CFrameField::Y:
				lua_pushnumber(state, value.Position.Y);
				return;
			case CFrameField::Z:
				lua_pushnumber(state, value.Position.Z);
				return;
			case CFrameField::RightVector:
				*PushVector3(state) = value.RightVector();
				return;
			case CFrameField::UpVector:
				*PushVector3(state) = value.UpVector();
				return;
			case CFrameField::LookVector:
				*PushVector3(state) = value.LookVector();
				return;
			case CFrameField::ZVector:
				*PushVector3(state) = value.ZVector();
				return;
			}
		}

		int CFrameIndex(lua_State *state) {
			const CFrame &value = CheckCFrame(state, 1);
			const char *field = luaL_checkstring(state, 2);
			const std::string_view name(field);

			const auto found = std::ranges::lower_bound(CFRAME_FIELDS, name, {}, &CFrameMember::Name);
			if (found != std::end(CFRAME_FIELDS) && found->Name == name) {
				PushCFrameField(state, value, found->Field);
				return 1;
			}

			if (PushMethod(state, CFRAME_METHOD_TABLE, field)) return 1;

			luaL_errorL(state, "CFrame has no member '%s'", field);
		}

		// **Value equality, not identity.** `Vector3.new(1, 2, 3) ==
		// Vector3.new(1, 2, 3)` is true in Roblox and was false here, because
		// two userdata are two objects - so every comparison an author wrote
		// against a constructed value silently failed. Roblox's semantics are
		// what a script expects, and a value type whose equality is identity is
		// not a value type.
		int Vector3Equal(lua_State *state) {
			lua_pushboolean(state, CheckVector3(state, 1) == CheckVector3(state, 2));
			return 1;
		}

		int Color3Equal(lua_State *state) {
			const Color3 &left = CheckColor3(state, 1);
			const Color3 &right = CheckColor3(state, 2);
			lua_pushboolean(state, left.R == right.R && left.G == right.G && left.B == right.B);
			return 1;
		}

		// Exact, component by component. **No epsilon**, and that is the honest
		// choice: two frames built by different arithmetic are not the same
		// frame, and a comparison that pretended otherwise would hide drift
		// rather than reveal it. An author who wants a tolerance writes one.
		int CFrameEqual(lua_State *state) {
			const CFrame &left = CheckCFrame(state, 1);
			const CFrame &right = CheckCFrame(state, 2);
			lua_pushboolean(
				state,
				left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
					left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
					left.QuaternionW == right.QuaternionW
			);
			return 1;
		}

		int Vector3Add(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1) + CheckVector3(state, 2);
			return 1;
		}

		int Vector3Sub(lua_State *state) {
			*PushVector3(state) = CheckVector3(state, 1) - CheckVector3(state, 2);
			return 1;
		}

		int Vector3Mul(lua_State *state) {
			if (lua_isnumber(state, 2)) {
				*PushVector3(state) = CheckVector3(state, 1) * static_cast<float>(lua_tonumber(state, 2));
				return 1;
			}
			if (lua_isnumber(state, 1)) {
				*PushVector3(state) = CheckVector3(state, 2) * static_cast<float>(lua_tonumber(state, 1));
				return 1;
			}
			*PushVector3(state) = CheckVector3(state, 1) * CheckVector3(state, 2);
			return 1;
		}

		int Vector3Unm(lua_State *state) {
			*PushVector3(state) = -CheckVector3(state, 1);
			return 1;
		}

		// **The vector has to be on the left, and that is not an oversight.**
		// Luau calls `__div` whichever operand carried the metatable, so `2 / v`
		// arrives here too - and Roblox's operator table has no `number /
		// Vector3` row. Answering one would be inventing arithmetic rather than
		// matching it, so `CheckVector3` refuses the first argument and names the
		// type. `2 * v` is different: Roblox does define it, and `Vector3Mul`
		// handles it.
		int Vector3Div(lua_State *state) {
			const Vector3 left = CheckVector3(state, 1);

			if (lua_isnumber(state, 2)) {
				*PushVector3(state) = left / static_cast<float>(lua_tonumber(state, 2));
				return 1;
			}

			*PushVector3(state) = left / CheckVector3(state, 2);
			return 1;
		}

		// `//`, which floors each quotient - the same thing Luau's `//` does to
		// two numbers, applied per component.
		int Vector3Idiv(lua_State *state) {
			const Vector3 left = CheckVector3(state, 1);

			if (lua_isnumber(state, 2)) {
				*PushVector3(state) = (left / static_cast<float>(lua_tonumber(state, 2))).Floor();
				return 1;
			}

			*PushVector3(state) = (left / CheckVector3(state, 2)).Floor();
			return 1;
		}

		// --- what the VM reaches without `__index` ---------------------------
		//
		// `v:Dot(w)` through `__index` was two C calls and two string hashes:
		// `__index` found the method in a registry table and handed back a
		// closure the VM then called. The VM numbers a string with an atom the
		// runtime chooses, and calls a tag's `__namecall` handler with it
		// directly, so a method is one array read. Only method names get an
		// atom (see `MethodAtom`); every other string keeps the plain path.

		// Every method name, numbered, and each value type's function per number.
		struct MethodAtomTable {
			std::unordered_map<std::string_view, int16_t> Atoms;
			std::vector<std::string_view> Names;
			std::vector<lua_CFunction> Vector3, Color3, CFrame;
		};

		const MethodAtomTable &MethodAtoms() {
			static const MethodAtomTable table = [] {
				MethodAtomTable made;
				const auto number = [&made](std::string_view name) {
					const auto [found, added] =
						made.Atoms.try_emplace(name, static_cast<int16_t>(made.Names.size()));
					if (added) made.Names.push_back(name);
					return static_cast<size_t>(found->second);
				};
				const auto values = [&number](const luaL_Reg *methods, std::vector<lua_CFunction> &into) {
					for (const luaL_Reg *entry = methods; entry->name != nullptr; entry++) {
						const size_t slot = number(entry->name);
						if (into.size() <= slot) into.resize(slot + 1, nullptr);
						into[slot] = entry->func;
					}
				};
				values(VECTOR3_METHODS, made.Vector3);
				values(COLOR3_METHODS, made.Color3);
				values(CFRAME_METHODS, made.CFrame);
				for (const InstanceMethod &method : NeutralInstanceMethods())
					number(method.Name);
				for (const EcsInstanceMethodDescriptor &method : EcsInstanceMethods())
					number(method.Name);
				return made;
			}();
			return table;
		}

		// Calls the method a namecall names on the value at index one. A name
		// that is no method of this type goes through `__index` and is called,
		// which is what the VM does when a metatable has no `__namecall`, so
		// `v:Magnitude()` still fails as calling a number.
		int CallValueMethod(lua_State *state, const std::vector<lua_CFunction> &methods) {
			int atom = -1;
			const char *name = lua_namecallatom(state, &atom);
			if (name == nullptr) luaL_errorL(state, "a method call needs a name");
			if (atom >= 0 && static_cast<size_t>(atom) < methods.size() && methods[static_cast<size_t>(atom)])
				return methods[static_cast<size_t>(atom)](state);
			const int count = lua_gettop(state);
			lua_getfield(state, 1, name);
			lua_insert(state, 1);
			lua_call(state, count, LUA_MULTRET);
			return lua_gettop(state);
		}

		int Vector3Namecall(lua_State *state) {
			return CallValueMethod(state, MethodAtoms().Vector3);
		}
		int Color3Namecall(lua_State *state) {
			return CallValueMethod(state, MethodAtoms().Color3);
		}
		int CFrameNamecall(lua_State *state) {
			return CallValueMethod(state, MethodAtoms().CFrame);
		}

		// The VM's direct entry for a namecall whose name has an atom. It has
		// already put the receiver and arguments where `__namecall` finds them.
		template <lua_CFunction NAMECALL> int DirectNamecall(lua_State *state, void *, int, uint16_t *, int) {
			return NAMECALL(state);
		}

		// Number fields the VM reads with no call at all: `p.X` in a loop over
		// thousands of points was a C call per read.
		template <class T, float T::*MEMBER> void DirectField(void *data, void *result) {
			lua_userdatadirectfield_setnumber(result, static_cast<const T *>(data)->*MEMBER);
		}

		void Vector3DirectMagnitude(void *data, void *result) {
			lua_userdatadirectfield_setnumber(result, static_cast<const Vector3 *>(data)->Magnitude());
		}

		void CFrameDirectX(void *data, void *result) {
			lua_userdatadirectfield_setnumber(result, static_cast<const CFrame *>(data)->Position.X);
		}
		void CFrameDirectY(void *data, void *result) {
			lua_userdatadirectfield_setnumber(result, static_cast<const CFrame *>(data)->Position.Y);
		}
		void CFrameDirectZ(void *data, void *result) {
			lua_userdatadirectfield_setnumber(result, static_cast<const CFrame *>(data)->Position.Z);
		}

		// Gives a type's metatable to its tag, its `__namecall`, and the direct
		// entries above. The fields must answer exactly what `__index` answers
		// for the same names, since the VM asks them first.
		void InstallDirectAccess(
			lua_State *state,
			const char *name,
			int tag,
			lua_CFunction namecall,
			lua_UserdataDirectNamecall direct,
			std::initializer_list<std::pair<const char *, lua_UserdataDirectFieldGet>> fields
		) {
			luaL_getmetatable(state, name);
			PushUnprofiledFunction(state, namecall, "__namecall");
			lua_setfield(state, -2, "__namecall");
			lua_getuserdatametatable(state, tag);
			const bool known = lua_istable(state, -1);
			lua_pop(state, 1);
			if (known) {
				lua_pop(state, 1);
			} else {
				lua_setuserdatametatable(state, tag);
			}
			lua_registeruserdatadirectaccess(state, tag, nullptr, nullptr, direct);
			for (const auto &[field, get] : fields)
				lua_registeruserdatadirectfieldget(state, tag, field, get);
		}

		// Registers one value type: a metatable carrying `__index` and a global
		// table carrying the constructors.
		void InstallValueType(
			lua_State *state,
			const char *name,
			lua_CFunction index,
			lua_CFunction toString,
			const luaL_Reg *constructors,
			lua_CFunction multiply = nullptr,
			lua_CFunction equal = nullptr,
			lua_CFunction add = nullptr,
			lua_CFunction subtract = nullptr,
			lua_CFunction negate = nullptr,
			lua_CFunction divide = nullptr,
			lua_CFunction floorDivide = nullptr
		) {
			luaL_newmetatable(state, name);

			PushUnprofiledFunction(state, index, "__index");
			lua_setfield(state, -2, "__index");

			// **What `typeof` actually reads.** Luau's `typeof` is a fastcall
			// builtin, so a global of that name is never consulted - the VM
			// reaches `luaB_typeof` directly, and that function returns this
			// field when a metatable carries one. One string beside the type's
			// own name, rather than a table of userdata tags somewhere else.
			lua_pushstring(state, name);
			lua_setfield(state, -2, "__type");

			const struct {
				const char *Field;
				lua_CFunction Function;
			} METAMETHODS[] = {
				{"__eq", equal},
				{"__add", add},
				{"__sub", subtract},
				{"__unm", negate},
				{"__div", divide},
				{"__idiv", floorDivide},
			};

			for (const auto &entry : METAMETHODS) {
				if (entry.Function != nullptr) {
					PushUnprofiledFunction(state, entry.Function, entry.Field);
					lua_setfield(state, -2, entry.Field);
				}
			}

			if (multiply != nullptr) {
				PushUnprofiledFunction(state, multiply, "__mul");
				lua_setfield(state, -2, "__mul");
			}

			if (toString != nullptr) {
				PushUnprofiledFunction(state, toString, "__tostring");
				lua_setfield(state, -2, "__tostring");
			}

			// A metatable a script can reach is a metatable a script can
			// rewrite, and then every value of that type changes underneath
			// everything else holding one.
			lua_pushstring(state, name);
			lua_setfield(state, -2, "__metatable");

			lua_pop(state, 1);

			lua_newtable(state);
			RegisterProfiledFunctions(state, constructors);
			lua_setglobal(state, name);
		}
	}

	int16_t MethodAtom(lua_State *, const char *text, size_t length) {
		const auto &atoms = MethodAtoms().Atoms;
		const auto found = atoms.find(std::string_view(text, length));
		return found != atoms.end() ? found->second : -1;
	}

	std::string_view MethodAtomName(int atom) {
		const auto &names = MethodAtoms().Names;
		return atom >= 0 && static_cast<size_t>(atom) < names.size() ? names[static_cast<size_t>(atom)]
																	 : std::string_view();
	}

	size_t MethodAtomCount() {
		return MethodAtoms().Names.size();
	}

	void *NewTypedUserdata(lua_State *state, size_t bytes, int tag, const char *metatable) {
		lua_getuserdatametatable(state, tag);
		const bool known = lua_istable(state, -1);
		lua_pop(state, 1);
		if (!known) {
			luaL_getmetatable(state, metatable);
			if (!lua_istable(state, -1)) {
				// Not installed yet: the value has no metatable, as a registry
				// miss always meant, and nothing is remembered for the tag.
				lua_pop(state, 1);
				return lua_newuserdatatagged(state, bytes, tag);
			}
			lua_setuserdatametatable(state, tag);
		}
		return lua_newuserdatataggedwithmetatable(state, bytes, tag);
	}

	core::Vector3 *PushVector3(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::Vector3), TAG_VECTOR3, "Vector3");
		auto *value = new (memory) core::Vector3();
		return value;
	}

	core::Color3 *PushColor3(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::Color3), TAG_COLOR3, "Color3");
		auto *value = new (memory) core::Color3();
		return value;
	}

	core::CFrame *PushCFrame(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::CFrame), TAG_CFRAME, "CFrame");
		auto *value = new (memory) core::CFrame();
		return value;
	}

	core::Vector3 &CheckVector3(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_VECTOR3);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "Vector3");
		}
		return *static_cast<core::Vector3 *>(value);
	}

	core::Color3 &CheckColor3(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_COLOR3);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "Color3");
		}
		return *static_cast<core::Color3 *>(value);
	}

	core::CFrame &CheckCFrame(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_CFRAME);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "CFrame");
		}
		return *static_cast<core::CFrame *>(value);
	}

	// --- the four the 2D tree is authored in ---------------------------------
	//
	// **The metatables are `LuauDatatypes.cpp`'s and only the accessors are
	// here**, which is the same split the three above already have: that file
	// owns what a `UDim2` *is* to a script, and this one owns handing a
	// property's bytes across. Two definitions of the metatable would be two
	// answers to `typeof(value)`.
	//
	// The tag is what makes the check safe rather than the size. `Vector2`,
	// `UDim` and the two halves of a `UDim2` are all pairs of floats, so a check
	// on shape would accept any of them for any other - and `frame.Position =
	// Vector2.new(0, 0)` would silently mean an offset of zero at scale zero.

	core::Vector2 *PushVector2(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::Vector2), TAG_VECTOR2, "Vector2");
		auto *value = new (memory) core::Vector2();
		return value;
	}

	core::Ray *PushRay(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::Ray), TAG_RAY, "Ray");
		return new (memory) core::Ray();
	}

	core::UDim *PushUDim(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::UDim), TAG_UDIM, "UDim");
		auto *value = new (memory) core::UDim();
		return value;
	}

	core::UDim2 *PushUDim2(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::UDim2), TAG_UDIM2, "UDim2");
		auto *value = new (memory) core::UDim2();
		return value;
	}

	core::Rect *PushRect(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::Rect), TAG_RECT, "Rect");
		auto *value = new (memory) core::Rect();
		return value;
	}

	core::Vector2 &CheckVector2Value(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_VECTOR2);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "Vector2");
		}
		return *static_cast<core::Vector2 *>(value);
	}

	core::UDim &CheckUDim(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_UDIM);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "UDim");
		}
		return *static_cast<core::UDim *>(value);
	}

	core::UDim2 &CheckUDim2(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_UDIM2);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "UDim2");
		}
		return *static_cast<core::UDim2 *>(value);
	}

	core::Rect &CheckRect(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_RECT);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "Rect");
		}
		return *static_cast<core::Rect *>(value);
	}

	// **Here rather than in `TweenService.cpp`, where it used to be a
	// file-local.** `LuauCall::AsTweenInfo` is the second caller, and a checker
	// written twice is the shape `CheckVector2Value`'s comment already regrets
	// one entry up.
	core::TweenInfo &CheckTweenInfoValue(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_TWEEN_INFO);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "TweenInfo");
		}
		return *static_cast<core::TweenInfo *>(value);
	}

	// --- the three a curve is authored in ------------------------------------
	//
	// **Accessors only, for the reason the four above give**: `LuauDatatypes.cpp`
	// owns what a `NumberSequence` *is* to a script, and this file owns handing a
	// property's bytes across. Two definitions of the metatable would be two
	// answers to `typeof(value)`.
	//
	// **These three are the first values here that are not a handful of floats.**
	// A `ColorSequence` is 408 bytes, so `lua_newuserdatatagged` allocates that
	// much per push - which is why the property path reads into a stack buffer
	// once and pushes once, rather than pushing a temporary per keypoint the way
	// the `Keypoints` getter does. The getter is a script asking for the stops;
	// this is a property read, and it happens on every `.Changed` fan-out.

	core::NumberRange *PushNumberRange(lua_State *state) {
		void *memory = NewTypedUserdata(state, sizeof(core::NumberRange), TAG_NUMBER_RANGE, "NumberRange");
		auto *value = new (memory) core::NumberRange();
		return value;
	}

	core::NumberSequence *PushNumberSequence(lua_State *state) {
		void *memory =
			NewTypedUserdata(state, sizeof(core::NumberSequence), TAG_NUMBER_SEQUENCE, "NumberSequence");
		auto *value = new (memory) core::NumberSequence();
		return value;
	}

	core::ColorSequence *PushColorSequence(lua_State *state) {
		void *memory =
			NewTypedUserdata(state, sizeof(core::ColorSequence), TAG_COLOR_SEQUENCE, "ColorSequence");
		auto *value = new (memory) core::ColorSequence();
		return value;
	}

	core::NumberRange &CheckNumberRange(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_NUMBER_RANGE);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "NumberRange");
		}
		return *static_cast<core::NumberRange *>(value);
	}

	core::NumberSequence &CheckNumberSequence(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_NUMBER_SEQUENCE);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "NumberSequence");
		}
		return *static_cast<core::NumberSequence *>(value);
	}

	core::ColorSequence &CheckColorSequence(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_COLOR_SEQUENCE);
		if (value == nullptr) {
			luaL_typeerrorL(state, index, "ColorSequence");
		}
		return *static_cast<core::ColorSequence *>(value);
	}

	namespace {
		// Puts a constant vector on a constructor table that `InstallValueType` has just
		// set as a global.
		//
		// **A field on the global table rather than a case in `Vector3Index`**,
		// and the difference is which side of the dot it is on. `Vector3Index`
		// answers `someVector.X` - a member of a *value* - and Roblox's `zero` and
		// `one` are members of the *library*, the same shelf `Vector3.new` sits on.
		// Putting them in the index would make `part.Position.zero` answer, which
		// is a member nobody wrote.
		//
		// Pushed as an ordinary userdata, so it carries the same metatable and the
		// same tag as anything `Vector3.new` returns - a constant that failed
		// `CheckVector3` would be a constant no property could be assigned from.
		//
		// **A fresh copy per read is not what this gives**, and that is worth
		// stating because it looks like a hazard and is not: `Vector3` has no
		// mutating member and no field a script can assign, so the one userdata
		// behind `Vector3.zero` cannot be written through. `InstallValueType` seals the
		// metatable for the same class of reason.
		void SetVectorConstant(
			lua_State *state, const char *global, const char *field, const core::Vector3 &value
		) {
			lua_getglobal(state, global);
			*PushVector3(state) = value;
			lua_setfield(state, -2, field);
			lua_pop(state, 1);
		}
	}

	void OpenValues(lua_State *state) {
		static const luaL_Reg vectorConstructors[] = {
			{"new", Vector3New},
			{"FromNormalId", Vector3FromNormalId},
			{"FromAxis", Vector3FromAxis},
			{nullptr, nullptr}
		};
		static const luaL_Reg colorConstructors[] = {
			{"new", Color3New},
			{"fromRGB", Color3FromRgb},
			{"fromHSV", Color3FromHsv},
			{"fromHex", Color3FromHex},
			{"toHSV", Color3ToHsv},
			{nullptr, nullptr}
		};
		static const luaL_Reg frameConstructors[] = {
			{"new", CFrameNew},

			// **`Angles` is X-Y-Z, which is what Roblox means by it.** Until
			// v0.18 this name was bound to `CFrame::Angles`, the Y-X-Z
			// composition, so a pasted script turned the wrong way whenever it
			// named two axes at once. The Y-X-Z one is still here under the two
			// names Roblox gives it.
			{"Angles", CFrameEulerXYZ},
			{"fromEulerAnglesXYZ", CFrameEulerXYZ},
			{"fromEulerAnglesYXZ", CFrameEulerYXZ},
			{"fromOrientation", CFrameEulerYXZ},

			{"lookAt", CFrameLookAt},
			{"lookAlong", CFrameLookAlong},
			{"fromAxisAngle", CFrameFromAxisAngle},
			{"fromMatrix", CFrameFromMatrix},
			{"fromRotationBetweenVectors", CFrameFromRotationBetween},
			{nullptr, nullptr}
		};

		InstallValueType(
			state,
			"Vector3",
			Vector3Index,
			Vector3ToString,
			vectorConstructors,
			Vector3Mul,
			Vector3Equal,
			Vector3Add,
			Vector3Sub,
			Vector3Unm,
			Vector3Div,
			Vector3Idiv
		);
		InstallValueType(state, "Color3", Color3Index, nullptr, colorConstructors, nullptr, Color3Equal);
		// Before anything can index a value of these types.
		OpenMethods(state, VECTOR3_METHOD_TABLE, VECTOR3_METHODS);
		OpenMethods(state, COLOR3_METHOD_TABLE, COLOR3_METHODS);
		OpenMethods(state, CFRAME_METHOD_TABLE, CFRAME_METHODS);

		InstallValueType(
			state,
			"CFrame",
			CFrameIndex,
			nullptr,
			frameConstructors,
			CFrameMultiply,
			CFrameEqual,
			CFrameAdd,
			CFrameSubtract
		);

		// `CFrame.identity`, a value on the constructor table rather than a
		// function. Roblox has it, and `CFrame.new()` is not the same thing to
		// read: one says "no transform" and the other says "a transform I am
		// about to fill in".
		lua_getglobal(state, "CFrame");
		*PushCFrame(state) = CFrame();
		lua_setfield(state, -2, "identity");
		lua_pop(state, 1);

		// **Lowercase, because Roblox's are.** Every other member of this
		// vocabulary is capitalised and these five are not, which reads as a
		// mistake until you try to run a script written elsewhere. The rule
		// `scene/Part.cpp` states for the class tree is the rule here: a second
		// spelling of one constant is the duplicate `AGENTS.md` calls the most
		// expensive kind of debt, and `Vector3.Zero` would be exactly that.
		//
		// After both `InstallValueType` calls, because the global table they set is what
		// these attach to.
		SetVectorConstant(state, "Vector3", "zero", core::Vector3::Zero);
		SetVectorConstant(state, "Vector3", "one", core::Vector3::One);
		SetVectorConstant(state, "Vector3", "xAxis", core::Vector3::XAxis);
		SetVectorConstant(state, "Vector3", "yAxis", core::Vector3::YAxis);
		SetVectorConstant(state, "Vector3", "zAxis", core::Vector3::ZAxis);

		// Before any script loads: the VM numbers a chunk's names as it loads it.
		lua_callbacks(state)->useratom = MethodAtom;
		InstallDirectAccess(
			state,
			"Vector3",
			TAG_VECTOR3,
			Vector3Namecall,
			DirectNamecall<Vector3Namecall>,
			{
				{"X", DirectField<Vector3, &Vector3::X>},
				{"x", DirectField<Vector3, &Vector3::X>},
				{"Y", DirectField<Vector3, &Vector3::Y>},
				{"y", DirectField<Vector3, &Vector3::Y>},
				{"Z", DirectField<Vector3, &Vector3::Z>},
				{"z", DirectField<Vector3, &Vector3::Z>},
				{"Magnitude", Vector3DirectMagnitude},
			}
		);
		InstallDirectAccess(
			state,
			"Color3",
			TAG_COLOR3,
			Color3Namecall,
			DirectNamecall<Color3Namecall>,
			{
				{"R", DirectField<Color3, &Color3::R>},
				{"r", DirectField<Color3, &Color3::R>},
				{"G", DirectField<Color3, &Color3::G>},
				{"g", DirectField<Color3, &Color3::G>},
				{"B", DirectField<Color3, &Color3::B>},
				{"b", DirectField<Color3, &Color3::B>},
			}
		);
		InstallDirectAccess(
			state,
			"CFrame",
			TAG_CFRAME,
			CFrameNamecall,
			DirectNamecall<CFrameNamecall>,
			{
				{"X", CFrameDirectX},
				{"x", CFrameDirectX},
				{"Y", CFrameDirectY},
				{"y", CFrameDirectY},
				{"Z", CFrameDirectZ},
				{"z", CFrameDirectZ},
			}
		);
	}

}
