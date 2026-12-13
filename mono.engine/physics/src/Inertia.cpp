#include "Inertia.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace engine::physics {

	namespace {
		// One component by index lets the three principal axes use the same
		// calculation without building a matrix.
		float Component(const core::Vector3 &vector, size_t index) {
			return index == 0 ? vector.X : (index == 1 ? vector.Y : vector.Z);
		}
	}

	core::Vector3 InverseInertiaOf(const scene::Collider &collider, float mass) {
		// Collider extents are half-extents. Reading them as full extents makes
		// every body four times harder to turn while looking like a tuning error.
		const float extentX = collider.Extent.X;
		const float extentY = collider.Extent.Y;
		const float extentZ = collider.Extent.Z;

		core::Vector3 inertia;
		switch (collider.Shape) {
		case scene::ShapeKind::Box:
			inertia = core::Vector3{
				mass * (extentY * extentY + extentZ * extentZ) / 3.0f,
				mass * (extentX * extentX + extentZ * extentZ) / 3.0f,
				mass * (extentX * extentX + extentY * extentY) / 3.0f,
			};
			break;

		case scene::ShapeKind::Sphere: {
			const float solid = 0.4f * mass * extentX * extentX;
			inertia = core::Vector3{solid, solid, solid};
			break;
		}

		case scene::ShapeKind::Cylinder: {
			// About the barrel it is a disc; across it, a disc plus a rod.
			const float across = mass * (3.0f * extentX * extentX + 4.0f * extentY * extentY) / 12.0f;
			inertia = core::Vector3{across, 0.5f * mass * extentX * extentX, across};
			break;
		}

		case scene::ShapeKind::Capsule: {
			const float radius = std::max(extentX, 0.0f);
			const float halfSegment = std::max(extentY, 0.0f);
			const float cylinderVolume = std::numbers::pi_v<float> * radius * radius * (2.0f * halfSegment);
			const float sphereVolume = (4.0f / 3.0f) * std::numbers::pi_v<float> * radius * radius * radius;
			const float totalVolume = cylinderVolume + sphereVolume;
			const float cylinderMass = totalVolume > 0.0f ? mass * cylinderVolume / totalVolume : 0.0f;
			const float sphereMass = mass - cylinderMass;
			const float radiusSquared = radius * radius;
			const float axial = 0.5f * cylinderMass * radiusSquared + 0.4f * sphereMass * radiusSquared;
			const float capCentroid = halfSegment + 3.0f * radius / 8.0f;
			const float across =
				cylinderMass * (3.0f * radiusSquared + 4.0f * halfSegment * halfSegment) / 12.0f +
				sphereMass * (83.0f * radiusSquared / 320.0f + capCentroid * capCentroid);
			inertia = core::Vector3{across, axial, across};
			break;
		}

		case scene::ShapeKind::Hull:
		case scene::ShapeKind::Mesh:
		case scene::ShapeKind::Compound:
			// Hull volume and mass already use the part extent. Its box tensor is
			// the stable approximation until baked hull integrals exist. Dynamic
			// mesh colliders use the same conservative authored extent. A compound
			// is here only until it is split; see `CompoundInertia`.
			inertia = core::Vector3{
				mass * (extentY * extentY + extentZ * extentZ) / 3.0f,
				mass * (extentX * extentX + extentZ * extentZ) / 3.0f,
				mass * (extentX * extentX + extentY * extentY) / 3.0f,
			};
			break;
		}

		return core::Vector3{
			inertia.X > 0.0f ? 1.0f / inertia.X : 0.0f,
			inertia.Y > 0.0f ? 1.0f / inertia.Y : 0.0f,
			inertia.Z > 0.0f ? 1.0f / inertia.Z : 0.0f,
		};
	}

	void InertiaTensor(const core::Vector3 &inverse, const core::CFrame &frame, float (&out)[6]) {
		const core::Vector3 axes[3] = {
			frame.RightVector(),
			frame.UpVector(),
			frame.VectorToWorldSpace(core::Vector3::ZAxis),
		};
		const float moments[3] = {1.0f / inverse.X, 1.0f / inverse.Y, 1.0f / inverse.Z};
		for (float &entry : out)
			entry = 0.0f;
		for (size_t axis = 0; axis < 3; axis++) {
			const core::Vector3 &a = axes[axis];
			const float m = moments[axis];
			out[0] += m * a.X * a.X;
			out[1] += m * a.Y * a.Y;
			out[2] += m * a.Z * a.Z;
			out[3] += m * a.X * a.Y;
			out[4] += m * a.X * a.Z;
			out[5] += m * a.Y * a.Z;
		}
	}

	void TurnTensor(const float (&inertia)[6], const core::CFrame &frame, float (&out)[6]) {
		const core::Vector3 axes[3] = {
			frame.RightVector(),
			frame.UpVector(),
			frame.VectorToWorldSpace(core::Vector3::ZAxis),
		};
		// Each row of the body tensor, carried to world axes.
		const core::Vector3 rows[3] = {
			axes[0] * inertia[0] + axes[1] * inertia[3] + axes[2] * inertia[4],
			axes[0] * inertia[3] + axes[1] * inertia[1] + axes[2] * inertia[5],
			axes[0] * inertia[4] + axes[1] * inertia[5] + axes[2] * inertia[2],
		};
		for (float &entry : out)
			entry = 0.0f;
		for (size_t axis = 0; axis < 3; axis++) {
			const core::Vector3 &a = axes[axis], &row = rows[axis];
			out[0] += a.X * row.X;
			out[1] += a.Y * row.Y;
			out[2] += a.Z * row.Z;
			out[3] += a.X * row.Y;
			out[4] += a.X * row.Z;
			out[5] += a.Y * row.Z;
		}
	}

	const collision::CompoundHull *
	CompoundOf(const scene::Collider &collider, const scene::CollisionShapes *shapes) {
		if (shapes == nullptr || collider.Shape != scene::ShapeKind::Compound) return nullptr;
		const collision::CompoundHull *compound = shapes->FindCompound(collider.Geometry);
		return compound != nullptr && compound->Mass.Volume > 0.0f ? compound : nullptr;
	}

	void CompoundInertia(const collision::CompoundHull &compound, float mass, float (&out)[6]) {
		const core::Vector3 &squared = compound.Mass.Squared, &products = compound.Mass.Products;
		out[0] = mass * (squared.Y + squared.Z);
		out[1] = mass * (squared.X + squared.Z);
		out[2] = mass * (squared.X + squared.Y);
		out[3] = -mass * products.X;
		out[4] = -mass * products.Y;
		out[5] = -mass * products.Z;
	}

	core::Vector3 TimesTensor(const float (&tensor)[6], const core::Vector3 &vector) {
		return core::Vector3{
			tensor[0] * vector.X + tensor[3] * vector.Y + tensor[4] * vector.Z,
			tensor[3] * vector.X + tensor[1] * vector.Y + tensor[5] * vector.Z,
			tensor[4] * vector.X + tensor[5] * vector.Y + tensor[2] * vector.Z,
		};
	}

	core::Vector3 AngularAcceleration(
		const std::array<core::Vector3, 3> &principalAxes,
		const core::Vector3 &inverseInertia,
		const core::Vector3 &torque
	) {
		core::Vector3 response;
		for (size_t index = 0; index < principalAxes.size(); index++) {
			const core::Vector3 &axis = principalAxes[index];
			response = response + axis * (Component(inverseInertia, index) * axis.Dot(torque));
		}
		return response;
	}
}
