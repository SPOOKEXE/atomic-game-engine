#pragma once

// The typed value a control produces and an action holds.
//
// Text is not a value kind on purpose: composed text stays on the focused text
// path, and a string here would be unbounded per-frame state.
//
// @tier L8 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

namespace engine::inputactions {

	// What shape a value has. Scripts and files use the names, never the number.
	//
	// @since v0.28
	enum class ValueKind : uint8_t {
		// A button or a thresholded interaction.
		Boolean,
		// A trigger, a throttle or one axis.
		Scalar,
		// A stick, a pointer position or pointer motion.
		Vector2,
		// A spatial control.
		Vector3,
		// A tracked position and orientation, each with its own validity.
		Pose,
		// Not a kind. The count.
		Count,
	};

	// The name a kind has in files and scripts.
	std::string_view Describe(ValueKind kind);

	// The kind a name spells, or nothing.
	std::optional<ValueKind> ValueKindFromName(std::string_view name);

	// One typed value. Trivially copyable, so a transition ring holds it.
	//
	// @since v0.28
	struct ActionValue {
		// The kind that says which members mean something.
		ValueKind Kind = ValueKind::Boolean;

		// Whether a `Pose` knows its position and its orientation. A pose with
		// neither is a lost source and reads as inactive.
		//@{
		bool PositionValid = false;
		bool OrientationValid = false;
		//@}

		// The components, in `Frame.Position`: X alone for a `Boolean` (0 or 1) and
		// a `Scalar`. The rotation is a `Pose`'s only.
		core::CFrame Frame;

		// Builders, one a kind.
		//@{
		static ActionValue Of(bool value);
		static ActionValue Of(float value);
		static ActionValue Of(const core::Vector2 &value);
		static ActionValue Of(const core::Vector3 &value);
		static ActionValue Of(const core::CFrame &value);
		//@}

		// The neutral value of a kind: false, zero, or an invalid pose.
		static ActionValue Neutral(ValueKind kind);

		// Readers. Each answers for any kind, through the components.
		//@{
		bool AsBoolean() const;
		float AsScalar() const {
			return Frame.Position.X;
		}
		core::Vector2 AsVector2() const {
			return {Frame.Position.X, Frame.Position.Y};
		}
		const core::Vector3 &AsVector3() const {
			return Frame.Position;
		}
		//@}

		// How far from neutral the value is: the length of the components, or one
		// for a pose with a valid part.
		float Magnitude() const;

		// Whether every component is a finite number.
		bool Finite() const;

		// Component-wise equality, validity flags included.
		bool operator==(const ActionValue &other) const;
	};
}
