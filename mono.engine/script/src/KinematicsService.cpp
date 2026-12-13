// `KinematicsService`: forward and inverse kinematics in both languages. The
// solvers are `Kinematics.hpp`'s; this file reads `Vector3`, `CFrame` and
// arrays of them, and hands back tables.
//
//   Forward(base, locals) -> { CFrame }
//   ToLocal(base, worlds) -> { CFrame }
//   TwoBone(root, mid, tip, target, pole?) -> { Mid, Tip, Reached }
//   Fabrik(joints, target, options?) -> { Joints, Error, Iterations }
//   Ccd(base, locals, target, options?) -> { Locals, Error, Iterations }
//   Aim(worlds, joints) -> { CFrame }
//
// options = { Iterations?, Tolerance?, Pole?: Vector3, MaxBend?: { number } }

#include <engine/core/math/Kinematics.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <string>

namespace engine::script {

	namespace {
		namespace kin = core::math::kinematics;
		using core::CFrame;
		using core::Vector3;

		// The chains a script may hand in; far past any skeleton.
		constexpr size_t MAXIMUM_JOINTS = 4096;

		ScriptValue Argument(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, value, why)) call.Raise(Describe(why));
			return value;
		}

		[[noreturn]] void Wrong(ScriptCall &call, size_t index, const char *expected) {
			call.Raise(("argument " + std::to_string(index + 1) + " must be " + expected).c_str());
			// Raise does not return; this tells the compiler so through the
			// string temporary above.
			std::abort();
		}

		Vector3 VectorArgument(ScriptCall &call, size_t index) {
			const ScriptValue value = Argument(call, index);
			if (value.Tag != ValueTag::Vector3) Wrong(call, index, "a Vector3");
			return value.Vector;
		}

		CFrame FrameArgument(ScriptCall &call, size_t index) {
			const ScriptValue value = Argument(call, index);
			if (value.Tag != ValueTag::CFrame) Wrong(call, index, "a CFrame");
			return value.Frame;
		}

		// An array of one tag; an empty table reads as an empty array.
		template <typename T>
		std::vector<T> ListArgument(
			ScriptCall &call, size_t index, ValueTag tag, T ScriptValue::*field, const char *expected
		) {
			const ScriptValue value = Argument(call, index);
			std::vector<T> out;
			if (value.Tag == ValueTag::Map && value.Entries.empty()) return out;
			if (value.Tag != ValueTag::Array || value.Items.size() > MAXIMUM_JOINTS)
				Wrong(call, index, expected);
			out.reserve(value.Items.size());
			for (const ScriptValue &item : value.Items) {
				if (item.Tag != tag) Wrong(call, index, expected);
				out.push_back(item.*field);
			}
			return out;
		}

		std::vector<Vector3> Vectors(ScriptCall &call, size_t index) {
			return ListArgument(call, index, ValueTag::Vector3, &ScriptValue::Vector, "an array of Vector3");
		}

		std::vector<CFrame> Frames(ScriptCall &call, size_t index) {
			return ListArgument(call, index, ValueTag::CFrame, &ScriptValue::Frame, "an array of CFrame");
		}

		kin::ChainOptions Options(ScriptCall &call, size_t index) {
			kin::ChainOptions options;
			if (call.IsNil(index)) return options;
			const ScriptValue value = Argument(call, index);
			if (value.Tag != ValueTag::Map) Wrong(call, index, "an options table");
			for (const auto &[key, entry] : value.Entries) {
				if (key == "Iterations" && entry.Tag == ValueTag::Number)
					options.Iterations = int(std::clamp(entry.Number, 1.0, 1000.0));
				else if (key == "Tolerance" && entry.Tag == ValueTag::Number)
					options.Tolerance = float(entry.Number);
				else if (key == "Pole" && entry.Tag == ValueTag::Vector3)
					options.Pole = entry.Vector;
				else if (key == "MaxBend" && entry.Tag == ValueTag::Array) {
					for (const ScriptValue &angle : entry.Items)
						options.MaxBend.push_back(
							angle.Tag == ValueTag::Number ? float(angle.Number) : -1.0f
						);
				} else
					call.Raise(("options." + key + " is not an option or has the wrong type").c_str());
			}
			return options;
		}

		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		ScriptValue OfVectors(const std::vector<Vector3> &values) {
			ScriptValue out(ValueTag::Array);
			for (const Vector3 &value : values) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = value;
				out.Items.push_back(std::move(item));
			}
			return out;
		}

		ScriptValue OfFrames(const std::vector<CFrame> &values) {
			ScriptValue out(ValueTag::Array);
			for (const CFrame &value : values) {
				ScriptValue item(ValueTag::CFrame);
				item.Frame = value;
				out.Items.push_back(std::move(item));
			}
			return out;
		}

		void Forward(ScriptCall &call) {
			call.ReturnValue(OfFrames(kin::Forward(FrameArgument(call, 0), Frames(call, 1))));
		}

		void ToLocal(ScriptCall &call) {
			call.ReturnValue(OfFrames(kin::ToLocal(FrameArgument(call, 0), Frames(call, 1))));
		}

		void TwoBone(ScriptCall &call) {
			std::optional<Vector3> pole;
			if (!call.IsNil(4)) pole = VectorArgument(call, 4);
			const kin::TwoBoneResult result = kin::TwoBone(
				VectorArgument(call, 0),
				VectorArgument(call, 1),
				VectorArgument(call, 2),
				VectorArgument(call, 3),
				pole
			);
			ScriptValue out(ValueTag::Map);
			ScriptValue mid(ValueTag::Vector3), tip(ValueTag::Vector3);
			mid.Vector = result.Mid;
			tip.Vector = result.Tip;
			out.Entries.emplace_back("Mid", std::move(mid));
			out.Entries.emplace_back("Tip", std::move(tip));
			ScriptValue reached(result.Reached ? ValueTag::True : ValueTag::False);
			reached.Boolean = result.Reached;
			out.Entries.emplace_back("Reached", std::move(reached));
			call.ReturnValue(out);
		}

		void Fabrik(ScriptCall &call) {
			const kin::FabrikResult result =
				kin::Fabrik(Vectors(call, 0), VectorArgument(call, 1), Options(call, 2));
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Joints", OfVectors(result.Joints));
			out.Entries.emplace_back("Error", Number(result.Error));
			out.Entries.emplace_back("Iterations", Number(result.Iterations));
			call.ReturnValue(out);
		}

		void Ccd(ScriptCall &call) {
			const kin::CcdResult result =
				kin::Ccd(FrameArgument(call, 0), Frames(call, 1), VectorArgument(call, 2), Options(call, 3));
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Locals", OfFrames(result.Locals));
			out.Entries.emplace_back("Error", Number(result.Error));
			out.Entries.emplace_back("Iterations", Number(result.Iterations));
			call.ReturnValue(out);
		}

		void Aim(ScriptCall &call) {
			call.ReturnValue(OfFrames(kin::Aim(Frames(call, 0), Vectors(call, 1))));
		}

		// All computed from their arguments alone.
		constexpr std::array<ServiceMethod, 6> KINEMATICS_METHODS{{
			{"Forward", Forward, true},
			{"ToLocal", ToLocal, true},
			{"TwoBone", TwoBone, true},
			{"Fabrik", Fabrik, true},
			{"Ccd", Ccd, true},
			{"Aim", Aim, true},
		}};
	}

	const ServiceSurface &KinematicsServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "KinematicsService";
			surface.Methods = KINEMATICS_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
