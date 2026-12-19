// See `RigidWorld.hpp`.

#include "RigidWorld.hpp"

#include <algorithm>
#include <cmath>

namespace complexsims {

	// The engine's `physics::InverseInertiaOf` for a solid sphere or box,
	// which is also what the cloth solver turns a pushed shape by.
	Vector3 Body::InverseInertia() const {
		if (Mass <= 0.0f) return {};
		if (Shape == BodyShape::Sphere) {
			const float about = 2.5f / (Mass * std::max(Half.X * Half.X, 1e-12f));
			return {about, about, about};
		}
		auto about = [&](float a, float b) { return 3.0f / (Mass * std::max(a * a + b * b, 1e-12f)); };
		return {about(Half.Y, Half.Z), about(Half.Z, Half.X), about(Half.X, Half.Y)};
	}

	namespace {
		// How far below the ground the lowest point of `body` is (0 if above).
		float Below(const Body &body, float ground) {
			if (body.Shape == BodyShape::Sphere)
				return std::max(0.0f, ground - (body.Position.Y - body.Half.X));
			const CFrame frame = body.Frame();
			float lowest = body.Position.Y;
			for (int corner = 0; corner < 8; ++corner) {
				const Vector3 local(
					corner & 1 ? body.Half.X : -body.Half.X,
					corner & 2 ? body.Half.Y : -body.Half.Y,
					corner & 4 ? body.Half.Z : -body.Half.Z
				);
				lowest = std::min(lowest, frame.PointToWorldSpace(local).Y);
			}
			return std::max(0.0f, ground - lowest);
		}
	}

	void RigidWorld::Step(float dt) {
		for (Body &body : Bodies) {
			if (body.Anchored) continue;
			body.Velocity = body.Velocity + Gravity * dt;
			body.Position = body.Position + body.Velocity * dt;
			const Vector3 &w = body.AngularVelocity;
			if (w.MagnitudeSquared() > 0.0f) {
				const glm::quat spin(0.0f, w.X, w.Y, w.Z);
				body.Orientation = glm::normalize(body.Orientation + (spin * body.Orientation) * (0.5f * dt));
			}
			if (!Ground) continue;
			const float depth = Below(body, *Ground);
			if (depth <= 0.0f) continue;
			body.Position.Y += depth;
			const float into = std::max(0.0f, -body.Velocity.Y);
			body.Velocity.Y = std::max(body.Velocity.Y, 0.0f);
			// Friction takes at most mu times the speed the ground stopped.
			const Vector3 slide(body.Velocity.X, 0.0f, body.Velocity.Z);
			const float speed = slide.Magnitude();
			if (speed > 0.0f) {
				const float keep = std::max(0.0f, speed - GroundFriction * into) / speed;
				body.Velocity.X *= keep;
				body.Velocity.Z *= keep;
			}
			// No contact torque: a resting body's spin is rubbed off instead.
			body.AngularVelocity = body.AngularVelocity * std::exp(-10.0f * dt);
		}
	}
}
