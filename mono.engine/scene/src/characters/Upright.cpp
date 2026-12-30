#include <engine/scene/characters/Upright.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::scene {
	namespace {
		using core::CFrame;
		using core::Vector3;

		// Two directions whose half vector is shorter than this are opposite, and name no
		// shortest turn.
		constexpr float LEAST_HALF = 1.0e-3f;

		// How fast a character rights itself, in radians a second: a share of what is left
		// each second, between a slowest and a fastest.
		constexpr float RIGHTING_SHARE = 8.0f;
		constexpr float LEAST_RIGHTING = 0.5f;
		constexpr float MOST_RIGHTING = 7.0f;

		CFrame Turn(const Vector3 &axis, float cosine) {
			const float length =
				std::sqrt(axis.X * axis.X + axis.Y * axis.Y + axis.Z * axis.Z + cosine * cosine);
			CFrame turn;
			turn.QuaternionX = axis.X / length;
			turn.QuaternionY = axis.Y / length;
			turn.QuaternionZ = axis.Z / length;
			turn.QuaternionW = cosine / length;
			return turn;
		}

		// The shortest turn from `from` to `to`, both unit, about `spare` when they are
		// opposite.
		CFrame Between(const Vector3 &from, const Vector3 &to, const Vector3 &spare) {
			const Vector3 half = from + to;
			if (half.Magnitude() < LEAST_HALF) return Turn(spare, 0.0f);
			return Turn(from.Cross(to), 1.0f + from.Dot(to));
		}

		CFrame Turned(const CFrame &frame, const CFrame &turn) {
			const CFrame turned = turn * frame.RotationOnly();
			const Vector3 axis{turned.QuaternionX, turned.QuaternionY, turned.QuaternionZ};
			CFrame placed = Turn(axis, turned.QuaternionW);
			placed.Position = frame.Position;
			return placed;
		}
	}

	CFrame UprightOf(const Vector3 &up) {
		if (up == Vector3::YAxis) return {};
		return Between(Vector3::YAxis, up, Vector3::ZAxis);
	}

	float TiltFrom(const CFrame &frame, const Vector3 &up) {
		const Vector3 own = frame.UpVector();
		return std::atan2(own.Cross(up).Magnitude(), own.Dot(up));
	}

	CFrame Uprighted(const CFrame &frame, const Vector3 &up, float maximum) {
		const Vector3 own = frame.UpVector();
		const Vector3 across = own.Cross(up);
		const float side = across.Magnitude();
		const float along = own.Dot(up);
		if (along > 0.0f && side < LEAST_TILT && up != Vector3::YAxis) return frame;
		const float angle = std::atan2(side, along);
		if (angle <= maximum) return StoodUpright(frame, up);
		// Nearly upside down the shortest way is a rounding error's to choose.
		const Vector3 axis = along < 0.0f && side < LEAST_HALF ? frame.LookVector() : across / side;
		const float half = 0.5f * maximum;
		return Turned(frame, Turn(axis * std::sin(half), std::cos(half)));
	}

	float UprightingStep(float angle, float seconds) {
		return std::clamp(RIGHTING_SHARE * angle, LEAST_RIGHTING, MOST_RIGHTING) * std::max(seconds, 0.0f);
	}

	CFrame StoodUpright(const CFrame &frame, const Vector3 &up) {
		const CFrame stood = Turned(frame, Between(frame.UpVector(), up, frame.LookVector()));
		if (up != Vector3::YAxis) return stood;
		// A heading alone, so that a body back on level ground is upright to the bit.
		const Vector3 look = stood.LookVector();
		const Vector3 level{look.X, 0.0f, look.Z};
		const float yaw = level.Magnitude() > LEAST_HALF ? std::atan2(-look.X, -look.Z) : 0.0f;
		return CFrame(frame.Position) * CFrame::FromAxisAngle(Vector3::YAxis, yaw);
	}
}
