#include <engine/inputactions/Value.hpp>

#include <array>
#include <cmath>

namespace engine::inputactions {

	namespace {
		constexpr std::array<std::string_view, static_cast<size_t>(ValueKind::Count)> KIND_NAMES{
			"Boolean", "Scalar", "Vector2", "Vector3", "Pose"
		};
	}

	std::string_view Describe(ValueKind kind) {
		const auto index = static_cast<size_t>(kind);
		return index < KIND_NAMES.size() ? KIND_NAMES[index] : KIND_NAMES[0];
	}

	std::optional<ValueKind> ValueKindFromName(std::string_view name) {
		for (size_t index = 0; index < KIND_NAMES.size(); index++) {
			if (KIND_NAMES[index] == name) return static_cast<ValueKind>(index);
		}
		return std::nullopt;
	}

	ActionValue ActionValue::Of(bool value) {
		ActionValue result;
		result.Frame.Position.X = value ? 1.0f : 0.0f;
		return result;
	}

	ActionValue ActionValue::Of(float value) {
		ActionValue result;
		result.Kind = ValueKind::Scalar;
		result.Frame.Position.X = value;
		return result;
	}

	ActionValue ActionValue::Of(const core::Vector2 &value) {
		ActionValue result;
		result.Kind = ValueKind::Vector2;
		result.Frame.Position = {value.X, value.Y, 0.0f};
		return result;
	}

	ActionValue ActionValue::Of(const core::Vector3 &value) {
		ActionValue result;
		result.Kind = ValueKind::Vector3;
		result.Frame.Position = value;
		return result;
	}

	ActionValue ActionValue::Of(const core::CFrame &value) {
		ActionValue result;
		result.Kind = ValueKind::Pose;
		result.PositionValid = true;
		result.OrientationValid = true;
		result.Frame = value;
		return result;
	}

	ActionValue ActionValue::Neutral(ValueKind kind) {
		ActionValue result;
		result.Kind = kind;
		return result;
	}

	bool ActionValue::AsBoolean() const {
		return Magnitude() >= 0.5f;
	}

	float ActionValue::Magnitude() const {
		if (Kind == ValueKind::Pose) return PositionValid || OrientationValid ? 1.0f : 0.0f;
		return Frame.Position.Magnitude();
	}

	bool ActionValue::Finite() const {
		const core::Vector3 &at = Frame.Position;
		if (!std::isfinite(at.X) || !std::isfinite(at.Y) || !std::isfinite(at.Z)) return false;
		return std::isfinite(Frame.QuaternionX) && std::isfinite(Frame.QuaternionY) &&
			   std::isfinite(Frame.QuaternionZ) && std::isfinite(Frame.QuaternionW);
	}

	bool ActionValue::operator==(const ActionValue &other) const {
		return Kind == other.Kind && PositionValid == other.PositionValid &&
			   OrientationValid == other.OrientationValid && Frame.Position == other.Frame.Position &&
			   Frame.QuaternionX == other.Frame.QuaternionX && Frame.QuaternionY == other.Frame.QuaternionY &&
			   Frame.QuaternionZ == other.Frame.QuaternionZ && Frame.QuaternionW == other.Frame.QuaternionW;
	}
}
