#include "LuauRuntime.hpp"

#include <Luau/CodeGenOptions.h>
#include <Luau/IrBuilder.h>
#include <lua.h>
#include <luacode.h>
#include <string_view>

// The members of a `Vector3` that native code computes in place.
//
// Without these, `a:Dot(b)` in native code leaves it twice, once to find the
// method and once to call it, and takes longer than in the interpreter. They
// apply where the backend knows the value is a vector: an annotated parameter, or
// the result of vector arithmetic. Any other member takes the ordinary way.
//
// **Each emits the arithmetic of `core::Vector3`, in the same order**, since the
// answers have to be the bits bytecode gives. `engine.scripthost.nativescripts`
// compares them. `Abs` is left out for that: the engine keeps a negative zero and
// the CPU's instruction does not.

namespace engine::script {
	namespace {
		using Luau::CodeGen::IrBuilder;
		using Luau::CodeGen::IrCmd;
		using Luau::CodeGen::IrCondition;
		using Luau::CodeGen::IrOp;

		static_assert(LUA_VECTOR_SIZE == 3);

		// A frame has at most 255 registers, so the VM counts them in a byte.
		IrOp Register(IrBuilder &build, int reg) {
			return build.vmReg(static_cast<uint8_t>(reg));
		}

		IrOp Load(IrBuilder &build, int reg) {
			return build.inst(IrCmd::LOAD_TVALUE, Register(build, reg), build.constInt(0));
		}

		void StoreVector(IrBuilder &build, int reg, IrOp value) {
			build.inst(IrCmd::STORE_TVALUE, Register(build, reg), build.inst(IrCmd::TAG_VECTOR, value));
		}

		void StoreFloat(IrBuilder &build, int reg, IrOp value) {
			build.inst(IrCmd::STORE_DOUBLE, Register(build, reg), build.inst(IrCmd::FLOAT_TO_NUM, value));
			build.inst(IrCmd::STORE_TAG, Register(build, reg), build.constTag(LUA_TNUMBER));
		}

		// Not `DOT_VEC`, which adds a zero of its own and so loses a negative one.
		IrOp Dot(IrBuilder &build, IrOp a, IrOp b) {
			const IrOp products = build.inst(IrCmd::MUL_VEC, a, b);
			const IrOp x = build.inst(IrCmd::EXTRACT_VEC, products, build.constInt(0));
			const IrOp y = build.inst(IrCmd::EXTRACT_VEC, products, build.constInt(1));
			const IrOp z = build.inst(IrCmd::EXTRACT_VEC, products, build.constInt(2));
			return build.inst(IrCmd::ADD_FLOAT, build.inst(IrCmd::ADD_FLOAT, x, y), z);
		}

		void Cross(IrBuilder &build, int result, int left, int right) {
			const auto axis = [&](int reg, int index) {
				return build.inst(IrCmd::LOAD_FLOAT, Register(build, reg), build.constInt(index * 4));
			};
			const IrOp a[] = {axis(left, 0), axis(left, 1), axis(left, 2)};
			const IrOp b[] = {axis(right, 0), axis(right, 1), axis(right, 2)};
			const auto component = [&](int first, int second) {
				return build.inst(
					IrCmd::SUB_FLOAT,
					build.inst(IrCmd::MUL_FLOAT, a[first], b[second]),
					build.inst(IrCmd::MUL_FLOAT, a[second], b[first])
				);
			};
			const IrOp x = component(1, 2);
			const IrOp y = component(2, 0);
			const IrOp z = component(0, 1);
			build.inst(IrCmd::STORE_VECTOR, Register(build, result), x, y, z);
			build.inst(IrCmd::STORE_TAG, Register(build, result), build.constTag(LUA_TVECTOR));
		}

		uint8_t FieldType(const char *member, size_t length) {
			const std::string_view name(member, length);
			if (name == "Magnitude") return LBC_TYPE_NUMBER;
			if (name == "Unit") return LBC_TYPE_VECTOR;
			return LBC_TYPE_ANY;
		}

		uint8_t MethodType(const char *member, size_t length) {
			const std::string_view name(member, length);
			if (name == "Dot") return LBC_TYPE_NUMBER;
			if (name == "Cross" || name == "Lerp" || name == "Min" || name == "Max") return LBC_TYPE_VECTOR;
			return LBC_TYPE_ANY;
		}

		bool Field(IrBuilder &build, const char *member, size_t length, int result, int source, int at) {
			const std::string_view name(member, length);
			if (name != "Magnitude" && name != "Unit") return false;
			const IrOp value = Load(build, source);
			const IrOp size = build.inst(IrCmd::SQRT_FLOAT, Dot(build, value, value));
			if (name == "Magnitude") {
				StoreFloat(build, result, size);
				return true;
			}
			// The zero vector has no `Unit`. The interpreter takes the line again
			// from here and raises the binding's error.
			build.inst(
				IrCmd::CHECK_CMP_NUM,
				build.inst(IrCmd::FLOAT_TO_NUM, size),
				build.constDouble(0.0),
				build.cond(IrCondition::NotLessEqual),
				build.vmExit(uint32_t(at))
			);
			StoreVector(
				build, result, build.inst(IrCmd::DIV_VEC, value, build.inst(IrCmd::FLOAT_TO_VEC, size))
			);
			return true;
		}

		// `frame` is the register of the call: its result goes there, and the
		// arguments after the vector itself start two above it.
		bool Method(
			IrBuilder &build,
			const char *member,
			size_t length,
			int frame,
			int source,
			int count,
			int results,
			int at
		) {
			const std::string_view name(member, length);
			const bool lerp = name == "Lerp";
			if (MethodType(member, length) == LBC_TYPE_ANY || count != (lerp ? 3 : 2) || results > 1)
				return false;
			const int other = frame + 2;
			build.loadAndCheckTag(Register(build, other), LUA_TVECTOR, build.vmExit(uint32_t(at)));
			if (lerp)
				build.loadAndCheckTag(Register(build, frame + 3), LUA_TNUMBER, build.vmExit(uint32_t(at)));

			if (name == "Cross") {
				Cross(build, frame, source, other);
			} else {
				const IrOp a = Load(build, source);
				const IrOp b = Load(build, other);
				if (name == "Dot") {
					StoreFloat(build, frame, Dot(build, a, b));
				} else if (lerp) {
					const IrOp amount = build.inst(IrCmd::LOAD_DOUBLE, Register(build, frame + 3));
					const IrOp scale =
						build.inst(IrCmd::FLOAT_TO_VEC, build.inst(IrCmd::NUM_TO_FLOAT, amount));
					const IrOp way = build.inst(IrCmd::MUL_VEC, build.inst(IrCmd::SUB_VEC, b, a), scale);
					StoreVector(build, frame, build.inst(IrCmd::ADD_VEC, a, way));
				} else {
					StoreVector(
						build, frame, build.inst(name == "Min" ? IrCmd::MIN_VEC : IrCmd::MAX_VEC, a, b)
					);
				}
			}
			// A caller that takes every result reads their number from the stack.
			if (results == LUA_MULTRET)
				build.inst(IrCmd::ADJUST_STACK_TO_REG, Register(build, frame), build.constInt(1));
			return true;
		}
	}

	Luau::CodeGen::HostIrHooks NativeVectorHooks() {
		Luau::CodeGen::HostIrHooks hooks;
		hooks.vectorAccessBytecodeType = FieldType;
		hooks.vectorNamecallBytecodeType = MethodType;
		hooks.vectorAccess = Field;
		hooks.vectorNamecall = Method;
		return hooks;
	}
}
