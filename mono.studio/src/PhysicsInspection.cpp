#include "PhysicsInspection.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyInspection.hpp>
#include <engine/physics/BreakReport.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/RigChecks.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>

namespace studio {
	using engine::ecs::Entity;

	namespace {
		using engine::core::CFrame;
		using engine::core::Vector3;

		// A force cap that does not hold anything back.
		constexpr float UNBOUNDED_FORCE = 1.0e9f;

		// How far two routes to one part may disagree and still be one pose.
		constexpr float CYCLE_DISTANCE = 1.0e-3f;
		constexpr float CYCLE_ANGLE = 1.0e-3f;

		// Lengths of what the overlay draws, in metres.
		constexpr float NORMAL_LENGTH = 0.4f;
		constexpr float MARK = 0.08f;
		constexpr float AXIS_LENGTH = 0.5f;
		constexpr float ARC_RADIUS = 0.6f;
		constexpr float IMPULSE_SCALE = 0.25f;

		constexpr uint32_t Colour(int red, int green, int blue, int alpha = 230) {
			return static_cast<uint32_t>(alpha) << 24 | static_cast<uint32_t>(blue) << 16 |
				   static_cast<uint32_t>(green) << 8 | static_cast<uint32_t>(red);
		}

		constexpr uint32_t CONTACT = Colour(255, 150, 40);
		constexpr uint32_t TRIGGER = Colour(60, 220, 255);
		constexpr uint32_t LIMIT = Colour(240, 90, 240);
		constexpr uint32_t JOINT = Colour(255, 255, 255);
		constexpr uint32_t IDLE = Colour(130, 130, 130);
		constexpr uint32_t BROKEN = Colour(255, 60, 60);
		constexpr uint32_t MASS = Colour(255, 230, 40);
		constexpr uint32_t AWAKE = Colour(80, 255, 120);
		constexpr uint32_t WHEEL = Colour(60, 200, 255);
		constexpr uint32_t LIMB = Colour(255, 200, 120);
		constexpr uint32_t IMPULSE = Colour(255, 255, 90);
		constexpr uint32_t ASSEMBLY = Colour(255, 120, 200);
		constexpr uint32_t SWEPT = Colour(255, 170, 60);
		constexpr uint32_t CONTINUOUS = Colour(255, 90, 40);
		constexpr uint32_t AXES[3] = {Colour(255, 70, 70), Colour(70, 255, 70), Colour(80, 130, 255)};

		// A stable colour for one sleeping set.
		uint32_t IslandColour(uint32_t island) {
			uint32_t mixed = island * 2654435761u;
			mixed ^= mixed >> 15;
			const int red = 90 + static_cast<int>(mixed & 0x7Fu);
			const int green = 90 + static_cast<int>((mixed >> 8) & 0x7Fu);
			const int blue = 140 + static_cast<int>((mixed >> 16) & 0x73u);
			return Colour(red, green, blue, 200);
		}

		Vector3 Unit(int axis) {
			return axis == 0 ? Vector3::XAxis : axis == 1 ? Vector3::YAxis : Vector3::ZAxis;
		}

		// The direction an angle about `axis` is measured from: the next axis
		// round.
		Vector3 Reference(int axis) {
			return Unit((axis + 1) % 3);
		}

		// What a joint carries, or nothing in a world no physics was prepared for,
		// which physics would report as an error.
		engine::physics::JointLoad LoadOf(const engine::ecs::Store &store, Entity joint) {
			if (store.Resource<engine::physics::PhysicsWorld>() == nullptr) return {};
			return engine::physics::JointLoadOf(store, joint);
		}

		bool Agrees(const CFrame &first, const CFrame &second) {
			if ((first.Position - second.Position).Magnitude() > CYCLE_DISTANCE) return false;
			const float same = std::abs(glm::dot(first.Rotation(), second.Rotation()));
			return 2.0f * std::acos(std::min(same, 1.0f)) <= CYCLE_ANGLE;
		}

		// Welds and legacy joints that close a loop at another pose than the
		// rest of the loop holds. A `WeldConstraint` holds the pose its parts
		// have, so only a `JointInstance` can disagree before play.
		void FindRigidCycles(engine::ecs::Store &store, const std::function<void(Entity, std::string)> &add) {
			struct Edge {
				Entity Owner, A, B;
				CFrame AToB;
			};
			std::vector<Edge> edges;
			store.Each<const engine::scene::JointInstance>([&](Entity owner,
															   const engine::scene::JointInstance &joint) {
				if (joint.Enabled && store.Alive(joint.Part0) && store.Alive(joint.Part1) &&
					joint.Part0 != joint.Part1)
					edges.push_back({owner, joint.Part0, joint.Part1, joint.C0 * joint.C1.Inverse()});
			});
			if (edges.empty()) return;
			store.Each<const engine::scene::WeldConstraint>([&](Entity owner,
																const engine::scene::WeldConstraint &weld) {
				const auto *first =
					store.Alive(weld.Part0) ? store.Get<engine::scene::Transform>(weld.Part0) : nullptr;
				const auto *second =
					store.Alive(weld.Part1) ? store.Get<engine::scene::Transform>(weld.Part1) : nullptr;
				if (weld.Enabled && first != nullptr && second != nullptr && weld.Part0 != weld.Part1)
					edges.push_back(
						{owner, weld.Part0, weld.Part1, first->Frame.ToObjectSpace(second->Frame)}
					);
			});
			std::sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) {
				return a.Owner.Id < b.Owner.Id;
			});
			std::vector<Entity> parts;
			for (const Edge &edge : edges) {
				parts.push_back(edge.A);
				parts.push_back(edge.B);
			}
			std::sort(parts.begin(), parts.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
			parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
			const auto index = [&](Entity part) {
				return static_cast<size_t>(
					std::lower_bound(
						parts.begin(), parts.end(), part, [](Entity a, Entity b) { return a.Id < b.Id; }
					) -
					parts.begin()
				);
			};
			std::vector<std::vector<size_t>> links(parts.size());
			for (size_t at = 0; at < edges.size(); at++) {
				links[index(edges[at].A)].push_back(at);
				links[index(edges[at].B)].push_back(at);
			}
			std::vector<std::optional<CFrame>> placed(parts.size());
			std::vector<uint8_t> used(edges.size(), 0);
			for (size_t first = 0; first < parts.size(); first++) {
				if (placed[first]) continue;
				placed[first] = CFrame{};
				std::vector<size_t> queue{first};
				for (size_t at = 0; at < queue.size(); at++) {
					const size_t node = queue[at];
					for (const size_t link : links[node]) {
						if (used[link] != 0) continue;
						used[link] = 1;
						const Edge &edge = edges[link];
						const bool forward = index(edge.A) == node;
						const size_t other = forward ? index(edge.B) : index(edge.A);
						const CFrame frame = *placed[node] * (forward ? edge.AToB : edge.AToB.Inverse());
						if (!placed[other]) {
							placed[other] = frame;
							queue.push_back(other);
						} else if (!Agrees(*placed[other], frame)) {
							add(edge.Owner,
								"closes a loop of welds at another pose than the loop holds; physics turns "
								"the loop off");
						}
					}
				}
			}
		}
	}

	std::vector<ContactRow> InspectContacts(const engine::ecs::Store &store, size_t limit, size_t &total) {
		std::vector<ContactRow> rows;
		total = 0;
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		if (world == nullptr) return rows;
		const auto manifolds = world->Manifolds();
		total = manifolds.size();
		std::vector<engine::physics::ContactPush> pushes =
			engine::physics::InspectContactPushes(*world, limit);
		rows.reserve(pushes.size());
		for (size_t index = 0; index < pushes.size(); index++) {
			const engine::physics::ContactManifold &manifold = manifolds[index];
			ContactRow row{manifold.A, manifold.B, manifold.Normal, manifold.PointCount};
			row.Trigger = manifold.Trigger;
			row.Push = pushes[index];
			for (uint8_t at = 0; at < manifold.PointCount; at++)
				row.Depth = std::max(row.Depth, manifold.Points[at].Penetration);
			rows.push_back(row);
		}
		return rows;
	}

	std::vector<JointRow> InspectJoints(engine::ecs::Store &store) {
		std::vector<JointRow> rows;
		store.Each<const engine::scene::Constraint>([&](Entity owner,
														const engine::scene::Constraint &joint) {
			const engine::physics::JointLoad load = LoadOf(store, owner);
			rows.push_back(
				{owner,
				 false,
				 joint.Enabled,
				 load.Active,
				 joint.Broken,
				 load.Force,
				 load.Torque,
				 joint.BreakForce,
				 joint.BreakTorque}
			);
		});
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		store.Each<const engine::scene::WeldConstraint>([&](Entity owner,
															const engine::scene::WeldConstraint &weld) {
			JointRow row{owner, true, weld.Enabled};
			row.Active = world != nullptr && weld.Enabled && world->RigidlyConnected(weld.Part0, weld.Part1);
			rows.push_back(row);
		});
		std::sort(rows.begin(), rows.end(), [](const JointRow &a, const JointRow &b) {
			return a.Joint.Id < b.Joint.Id;
		});
		return rows;
	}

	DestructionView InspectDestruction(engine::ecs::Store &store) {
		DestructionView view;
		if (const auto *limits = store.Resource<engine::scene::DestructionLimits>()) view.Limits = *limits;
		if (const auto *state = store.Resource<engine::scene::DestructionState>()) view.State = *state;
		view.DroppedReports = engine::physics::DroppedBreakReports(store);
		view.FallenPieces = store.CountMatching<const engine::scene::FallenPiece>();
		store.Each<const engine::scene::BreakGroup>([&](Entity group, const engine::scene::BreakGroup &) {
			BreakGroupRow row{group};
			store.EachDescendant(group, [&](Entity instance) {
				if (store.Has<engine::scene::WeldConstraint>(instance))
					row.Links++;
				else if (store.Has<engine::scene::FallenPiece>(instance))
					row.Fallen++;
				else if (store.Has<engine::scene::Collider>(instance))
					row.Standing++;
			});
			view.Groups.push_back(row);
		});
		std::sort(view.Groups.begin(), view.Groups.end(), [](const BreakGroupRow &a, const BreakGroupRow &b) {
			return a.Group.Id < b.Group.Id;
		});
		return view;
	}

	std::vector<PhysicsProblem> ValidatePhysics(engine::ecs::Store &store) {
		std::vector<PhysicsProblem> problems;
		const auto add = [&](Entity instance, std::string text) {
			problems.push_back({instance, std::move(text)});
		};

		store.Each<const engine::scene::Constraint>([&](Entity owner,
														const engine::scene::Constraint &joint) {
			Entity first, second;
			if (joint.Attachment0 == engine::ecs::NULL_ENTITY)
				add(owner, "has no Attachment0");
			else if (!engine::scene::JointBodies(store, joint, first, second))
				add(owner, "an attachment is not on a part");
			constexpr const char *AXIS_NAMES[] = {"X", "Y", "Z"};
			for (size_t axis = 0; axis < engine::scene::CONSTRAINT_AXES; axis++) {
				if (joint.Linear[axis] == engine::scene::ConstraintMotion::Limited &&
					!(joint.LinearLower[axis] <= joint.LinearUpper[axis]))
					add(owner,
						std::string("linear limit on ") + AXIS_NAMES[axis] +
							" has its lower end above the upper");
				if (joint.Angular[axis] == engine::scene::ConstraintMotion::Limited &&
					!(joint.AngularLower[axis] <= joint.AngularUpper[axis]))
					add(owner,
						std::string("angular limit on ") + AXIS_NAMES[axis] +
							" has its lower end above the upper");
			}
			const auto capped = [](float cap) { return std::isfinite(cap) && cap < UNBOUNDED_FORCE; };
			if (joint.LinearActuator != engine::scene::ConstraintActuator::None && !capped(joint.MaxForce))
				add(owner, "linear actuator has no force cap");
			if (joint.AngularActuator != engine::scene::ConstraintActuator::None && !capped(joint.MaxTorque))
				add(owner, "angular actuator has no torque cap");
		});

		store.Each<const engine::scene::WeldConstraint>([&](Entity owner,
															const engine::scene::WeldConstraint &weld) {
			if (weld.Part0 == engine::ecs::NULL_ENTITY || weld.Part1 == engine::ecs::NULL_ENTITY ||
				!store.Alive(weld.Part0) || !store.Alive(weld.Part1))
				add(owner, "weld is missing a part");
			else if (weld.Part0 == weld.Part1)
				add(owner, "weld joins a part to itself");
		});

		FindRigidCycles(store, add);

		// What continuous collision does not sweep: a moving triangle mesh, and a
		// hull whose name finds no baked shape. Both are swept as their bounds.
		const engine::scene::CollisionShapes *shapes = engine::scene::CollisionShapesOf(store);
		store.Query<const engine::scene::Collider, const engine::scene::RigidBody>()
			.With<engine::scene::Simulated>()
			.Each([&](Entity part,
					  const engine::scene::Collider &collider,
					  const engine::scene::RigidBody &body) {
				if (body.Detection == engine::scene::CollisionDetection::Discrete) return;
				using engine::scene::ShapeKind;
				const bool unbaked =
					(collider.Shape == ShapeKind::Hull &&
					 (shapes == nullptr || shapes->FindHull(collider.Geometry) == nullptr)) ||
					(collider.Shape == ShapeKind::Compound &&
					 (shapes == nullptr || shapes->FindCompound(collider.Geometry) == nullptr));
				if (collider.Shape == ShapeKind::Mesh)
					add(part,
						"a moving mesh is swept as its bounds; use a hull or set CollisionDetection to "
						"Discrete");
				else if (unbaked)
					add(part, "its hull is not baked, so it is swept as its bounds");
			});

		// Vehicles and ragdolls ask physics, which makes them.
		for (auto &problem : engine::physics::CheckVehicles(store))
			add(problem.Instance, std::move(problem.Text));
		for (auto &problem : engine::physics::CheckRagdolls(store))
			add(problem.Instance, std::move(problem.Text));

		store.Each<const engine::scene::BreakLimits>([&](Entity part,
														 const engine::scene::BreakLimits &limits) {
			if (!std::isfinite(limits.Impulse) || !std::isfinite(limits.Stress) ||
				!std::isfinite(limits.StressSeconds) || limits.Impulse < 0.0f || limits.Stress < 0.0f ||
				limits.StressSeconds < 0.0f)
				add(part, "break limits are negative or not finite");
		});

		const DestructionView destruction = InspectDestruction(store);
		for (const BreakGroupRow &group : destruction.Groups) {
			if (group.Standing + group.Fallen > destruction.Limits.GroupPieces)
				add(group.Group,
					"has " + std::to_string(group.Standing + group.Fallen) + " pieces, over the world's " +
						std::to_string(destruction.Limits.GroupPieces) + "; it will not break");
			if (group.Links > destruction.Limits.GroupLinks)
				add(group.Group,
					"has " + std::to_string(group.Links) + " links, over the world's " +
						std::to_string(destruction.Limits.GroupLinks) + "; it will not break");
		}

		if (engine::scene::CollisionGroupsOf(store).Count() >= 32)
			add(engine::ecs::NULL_ENTITY, "all 32 collision groups are taken");

		std::stable_sort(
			problems.begin(), problems.end(), [](const PhysicsProblem &a, const PhysicsProblem &b) {
				return a.Instance.Id < b.Instance.Id;
			}
		);
		return problems;
	}

	std::vector<OverlayLine> PhysicsOverlayLines(
		engine::ecs::Store &store,
		const PhysicsOverlayWants &wants,
		const Vector3 &eye,
		float reach,
		size_t limit
	) {
		std::vector<OverlayLine> lines;
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		const auto near = [&](const Vector3 &at) { return (at - eye).Magnitude() <= reach; };
		const auto line = [&](const Vector3 &from, const Vector3 &to, uint32_t colour) {
			if (lines.size() < limit) lines.push_back({from, to, colour});
		};
		const auto cross = [&](const Vector3 &at, float size, uint32_t colour) {
			for (int axis = 0; axis < 3; axis++)
				line(at - Unit(axis) * size, at + Unit(axis) * size, colour);
		};

		if (wants.Contacts && world != nullptr)
			for (const engine::physics::ContactManifold &manifold : world->Manifolds())
				for (uint8_t at = 0; at < manifold.PointCount; at++) {
					const Vector3 point = manifold.Points[at].Position;
					if (!near(point)) continue;
					const uint32_t colour = manifold.Trigger ? TRIGGER : CONTACT;
					cross(point, MARK, colour);
					line(point, point + manifold.Normal * NORMAL_LENGTH, colour);
				}

		if (wants.Joints) {
			store.Each<const engine::scene::Constraint>([&](Entity owner,
															const engine::scene::Constraint &joint) {
				if (joint.Attachment0 == engine::ecs::NULL_ENTITY || !store.Alive(joint.Attachment0)) return;
				const CFrame frame = engine::scene::ResolveAttachment(store, joint.Attachment0);
				if (!near(frame.Position)) return;
				const engine::physics::JointLoad load = LoadOf(store, owner);
				const uint32_t state = joint.Broken ? BROKEN : load.Active ? JOINT : IDLE;
				if (joint.Attachment1 != engine::ecs::NULL_ENTITY && store.Alive(joint.Attachment1))
					line(
						frame.Position,
						engine::scene::ResolveAttachment(store, joint.Attachment1).Position,
						state
					);
				for (int axis = 0; axis < 3; axis++)
					line(
						frame.Position,
						frame.Position + frame.VectorToWorldSpace(Unit(axis)) * AXIS_LENGTH,
						AXES[axis]
					);
				for (int axis = 0; axis < 3; axis++) {
					if (joint.Linear[axis] == engine::scene::ConstraintMotion::Limited) {
						const Vector3 along = frame.VectorToWorldSpace(Unit(axis));
						line(
							frame.Position + along * joint.LinearLower[axis],
							frame.Position + along * joint.LinearUpper[axis],
							LIMIT
						);
					}
					if (joint.Angular[axis] == engine::scene::ConstraintMotion::Limited) {
						constexpr int STEPS = 12;
						const float lower = joint.AngularLower[axis], upper = joint.AngularUpper[axis];
						const auto at = [&](float angle) {
							return frame.Position + frame.VectorToWorldSpace(
														CFrame::FromAxisAngle(Unit(axis), angle)
															.VectorToWorldSpace(Reference(axis))
													) * ARC_RADIUS;
						};
						line(frame.Position, at(lower), LIMIT);
						line(frame.Position, at(upper), LIMIT);
						for (int step = 0; step < STEPS; step++)
							line(
								at(lower + (upper - lower) * step / STEPS),
								at(lower + (upper - lower) * (step + 1) / STEPS),
								LIMIT
							);
					}
				}
			});
			store.Each<const engine::scene::WeldConstraint>([&](Entity,
																const engine::scene::WeldConstraint &weld) {
				const auto *first =
					store.Alive(weld.Part0) ? store.Get<engine::scene::Transform>(weld.Part0) : nullptr;
				const auto *second =
					store.Alive(weld.Part1) ? store.Get<engine::scene::Transform>(weld.Part1) : nullptr;
				if (first == nullptr || second == nullptr || !near(first->Frame.Position)) return;
				line(first->Frame.Position, second->Frame.Position, weld.Enabled ? JOINT : IDLE);
			});
		}

		// Each wheel down to where it touches, with the ground's normal there, or a
		// short grey stub in the air.
		if (wants.Vehicles)
			for (const engine::physics::WheelRow &row : engine::physics::InspectWheels(store)) {
				const auto *joint = store.Get<engine::scene::Constraint>(row.Joint);
				Entity chassis, wheel;
				if (joint == nullptr || !engine::scene::JointBodies(store, *joint, chassis, wheel) ||
					!store.Alive(wheel))
					continue;
				const Vector3 centre = store.Get<engine::scene::Transform>(wheel)->Frame.Position;
				if (!near(centre)) continue;
				const auto *state = store.Get<engine::scene::WheelState>(row.Joint);
				if (row.Ground == engine::ecs::NULL_ENTITY || state == nullptr) {
					line(centre, centre - Unit(1) * AXIS_LENGTH, IDLE);
					continue;
				}
				line(centre, state->ContactPoint, row.Vehicle == engine::ecs::NULL_ENTITY ? IDLE : WHEEL);
				line(state->ContactPoint, state->ContactPoint + state->ContactNormal * NORMAL_LENGTH, WHEEL);
			}

		// The limbs a standing character would go limp into, and the turns each
		// joint allows about its three axes.
		if (wants.Ragdolls)
			store.Each<const engine::scene::RagdollController>(
				[&](Entity controller, const engine::scene::RagdollController &row) {
					if (row.Limp) return;
					const std::vector<engine::physics::LimbPreview> limbs =
						engine::physics::PreviewRagdoll(store, controller);
					if (limbs.empty() || !near(limbs.front().Frame.Position)) return;
					for (size_t index = 0; index < limbs.size(); index++) {
						const engine::physics::LimbPreview &limb = limbs[index];
						const Vector3 half = limb.Size * 0.5f;
						Vector3 corners[8];
						for (int at = 0; at < 8; at++)
							corners[at] = limb.Frame.PointToWorldSpace(
								{(at & 1) ? half.X : -half.X,
								 (at & 2) ? half.Y : -half.Y,
								 (at & 4) ? half.Z : -half.Z}
							);
						for (int at = 0; at < 8; at++)
							for (int bit = 1; bit < 8; bit <<= 1)
								if ((at & bit) == 0) line(corners[at], corners[at | bit], LIMB);
						if (index == 0) continue;
						const CFrame &frame = limb.Joint;
						const float lower[3] = {limb.LowerAngles.X, limb.LowerAngles.Y, limb.LowerAngles.Z};
						const float upper[3] = {limb.UpperAngles.X, limb.UpperAngles.Y, limb.UpperAngles.Z};
						for (int axis = 0; axis < 3; axis++) {
							constexpr int STEPS = 12;
							constexpr float RADIANS = 3.14159265f / 180.0f;
							const float from = lower[axis] * RADIANS, to = upper[axis] * RADIANS;
							const auto at = [&](float angle) {
								return frame.Position + frame.VectorToWorldSpace(
															CFrame::FromAxisAngle(Unit(axis), angle)
																.VectorToWorldSpace(Reference(axis))
														) * ARC_RADIUS;
							};
							line(frame.Position, at(from), AXES[axis]);
							line(frame.Position, at(to), AXES[axis]);
							for (int step = 0; step < STEPS; step++)
								line(
									at(from + (to - from) * step / STEPS),
									at(from + (to - from) * (step + 1) / STEPS),
									AXES[axis]
								);
						}
					}
				}
			);

		if (wants.Mass || wants.Inertia || wants.Assemblies)
			for (const engine::physics::BodyMass &body : engine::physics::InspectBodyMasses(store)) {
				if (!near(body.Centre)) continue;
				if (wants.Mass) cross(body.Centre, body.Parts > 1 ? 0.25f : 0.15f, MASS);
				if (wants.Assemblies && body.Parts > 1)
					cross(store.Get<engine::scene::Transform>(body.Root)->Frame.Position, 0.3f, ASSEMBLY);
				// The radius of gyration about each world axis, sqrt(I / m).
				if (!wants.Inertia || !body.Turns) continue;
				for (int axis = 0; axis < 3; axis++) {
					const float radius = std::sqrt(std::max(body.Inertia[axis], 0.0f) / body.Mass);
					if (std::isfinite(radius))
						line(
							body.Centre - Unit(axis) * radius, body.Centre + Unit(axis) * radius, AXES[axis]
						);
				}
			}

		if (wants.Impulses && world != nullptr) {
			const auto manifolds = world->Manifolds();
			const std::vector<engine::physics::ContactPush> pushes =
				engine::physics::InspectContactPushes(*world, manifolds.size());
			for (size_t at = 0; at < pushes.size() && lines.size() < limit; at++)
				for (uint8_t index = 0; index < manifolds[at].PointCount; index++) {
					const Vector3 point = manifolds[at].Points[index].Position;
					const Vector3 push = pushes[at].Points[index];
					const float size = push.Magnitude();
					if (!near(point) || !(size > 0.0f) || !std::isfinite(size)) continue;
					line(point, point + push * (std::log10(1.0f + size) * IMPULSE_SCALE / size), IMPULSE);
				}
		}

		// A part's collider box, when it lies within reach.
		const auto outline = [&](Entity part, uint32_t colour) {
			const auto *placed = store.Alive(part) ? store.Get<engine::scene::Transform>(part) : nullptr;
			const auto *shape = placed == nullptr ? nullptr : store.Get<engine::scene::Collider>(part);
			if (shape == nullptr || !near(placed->Frame.Position)) return;
			Vector3 corners[8];
			for (int at = 0; at < 8; at++)
				corners[at] = placed->Frame.PointToWorldSpace(
					{(at & 1) ? shape->Extent.X : -shape->Extent.X,
					 (at & 2) ? shape->Extent.Y : -shape->Extent.Y,
					 (at & 4) ? shape->Extent.Z : -shape->Extent.Z}
				);
			for (int at = 0; at < 8; at++)
				for (int bit = 1; bit < 8; bit <<= 1)
					if ((at & bit) == 0) line(corners[at], corners[at | bit], colour);
		};

		if (wants.Sleep && world != nullptr) {
			for (const engine::physics::RestingBody &body : world->RestingBodies())
				outline(body.Owner, AWAKE);
			for (const engine::physics::RestingBody &body : world->Sleepers())
				if (body.Owner != engine::ecs::NULL_ENTITY) outline(body.Owner, IslandColour(body.Island));
		}

		if (wants.Assemblies && world != nullptr)
			store.Query<const engine::scene::Transform>().With<engine::scene::Simulated>().Each(
				[&](Entity part, const engine::scene::Transform &placed) {
					if (!near(placed.Frame.Position)) return;
					const Entity root = world->RigidAssemblyRoot(part);
					if (root == engine::ecs::NULL_ENTITY || root == part) return;
					if (const auto *top =
							store.Alive(root) ? store.Get<engine::scene::Transform>(root) : nullptr)
						line(placed.Frame.Position, top->Frame.Position, ASSEMBLY);
				}
			);

		if (wants.Continuous)
			store.Query<const engine::scene::RigidBody>().With<engine::scene::Simulated>().Each(
				[&](Entity part, const engine::scene::RigidBody &body) {
					if (body.Detection != engine::scene::CollisionDetection::Discrete)
						outline(
							part,
							body.Detection == engine::scene::CollisionDetection::Continuous ? CONTINUOUS
																							: SWEPT
						);
				}
			);

		if (wants.Triggers)
			store.Each<const engine::scene::Collider>([&](Entity part, const engine::scene::Collider &shape) {
				if (shape.Trigger) outline(part, TRIGGER);
			});

		if (wants.Owners)
			store.Query<const engine::scene::Collider>().With<engine::scene::Simulated>().Each(
				[&](Entity part, const engine::scene::Collider &) {
					const Entity owner = engine::scene::NetworkOwnerOf(store, part);
					outline(
						part,
						owner == engine::ecs::NULL_ENTITY
							? IDLE
							: IslandColour(static_cast<uint32_t>(owner.Id ^ (owner.Id >> 32)))
					);
				}
			);
		return lines;
	}

	std::vector<OverlayLabel> PhysicsOverlayLabels(
		const engine::ecs::Store &store,
		const PhysicsOverlayWants &wants,
		const Vector3 &eye,
		float reach,
		size_t limit
	) {
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		if (!wants.Impulses || world == nullptr) return {};
		const auto manifolds = world->Manifolds();
		const std::vector<engine::physics::ContactPush> pushes =
			engine::physics::InspectContactPushes(*world, manifolds.size());
		std::vector<std::pair<float, size_t>> nearest;
		for (size_t at = 0; at < manifolds.size(); at++) {
			if (manifolds[at].PointCount == 0) continue;
			const float away = (manifolds[at].Points[0].Position - eye).Magnitude();
			if (away <= reach) nearest.emplace_back(away, at);
		}
		const size_t kept = std::min(limit, nearest.size());
		std::partial_sort(nearest.begin(), nearest.begin() + static_cast<ptrdiff_t>(kept), nearest.end());
		std::vector<OverlayLabel> labels;
		labels.reserve(kept);
		const auto name = [](engine::core::Name material) {
			return material.IsValid() ? std::string(material.Text()) : std::string("no material");
		};
		for (size_t index = 0; index < kept; index++) {
			const engine::physics::ContactManifold &manifold = manifolds[nearest[index].second];
			const engine::physics::ContactPush &push = pushes[nearest[index].second];
			Vector3 middle;
			for (uint8_t at = 0; at < manifold.PointCount; at++)
				middle =
					middle + manifold.Points[at].Position * (1.0f / static_cast<float>(manifold.PointCount));
			char numbers[64];
			std::snprintf(
				numbers, sizeof(numbers), "  %.2f N s  friction %.2f", push.Normal, push.DynamicFriction
			);
			labels.push_back(
				{middle,
				 name(push.MaterialA) + " / " + name(push.MaterialB) +
					 (manifold.Trigger ? std::string("  trigger") : std::string(numbers))}
			);
		}
		return labels;
	}

	namespace {
		// Where the target and speed handles sit, so they stay clear of the
		// limit handles, and how far they move per unit.
		constexpr float TARGET_RADIUS = 0.85f;
		constexpr float SPEED_OFFSET = 0.3f;
		constexpr float SPEED_SCALE = 0.1f;
		constexpr float BREAK_BASE = 0.3f;
		constexpr float BREAK_SCALE = 0.15f;
		// The most a break handle reaches: 10^9 newtons.
		constexpr float BREAK_DECADES = 9.0f;
		constexpr float HALF_TURN = 3.14159265f;

		// Whether an axis is pulled towards `Target`.
		bool Driven(const engine::scene::Constraint &joint, bool angular, int axis) {
			const engine::scene::ConstraintMotion motion = angular ? joint.Angular[axis] : joint.Linear[axis];
			if (motion == engine::scene::ConstraintMotion::Locked) return false;
			const engine::scene::ConstraintActuator actuator =
				angular ? joint.AngularActuator : joint.LinearActuator;
			return joint.Stiffness > 0.0f ||
				   (axis == 0 && actuator == engine::scene::ConstraintActuator::Servo);
		}

		// The turn of `Target` about X, from where it takes Y.
		float TargetTurn(const engine::scene::Constraint &joint) {
			const Vector3 turned = joint.Target.VectorToWorldSpace(Vector3::YAxis);
			return std::atan2(turned.Z, turned.Y);
		}
	}

	std::vector<ConstraintHandle>
	ConstraintHandles(const engine::scene::Constraint &joint, const CFrame &frame) {
		using engine::scene::ConstraintActuator;
		using engine::scene::ConstraintMotion;
		std::vector<ConstraintHandle> handles;
		const Vector3 x = frame.VectorToWorldSpace(Unit(0));
		const Vector3 y = frame.VectorToWorldSpace(Unit(1));
		const Vector3 z = frame.VectorToWorldSpace(Unit(2));
		for (uint8_t axis = 0; axis < 3; axis++) {
			if (joint.Linear[axis] == ConstraintMotion::Limited) {
				const Vector3 along = frame.VectorToWorldSpace(Unit(axis));
				for (const bool upper : {false, true}) {
					const float value = upper ? joint.LinearUpper[axis] : joint.LinearLower[axis];
					handles.push_back(
						{HandleKind::Limit, axis, false, upper, frame.Position + along * value, along, value}
					);
				}
			}
			if (joint.Angular[axis] == ConstraintMotion::Limited)
				for (const bool upper : {false, true}) {
					const float value = upper ? joint.AngularUpper[axis] : joint.AngularLower[axis];
					const CFrame turn = CFrame::FromAxisAngle(Unit(axis), value);
					const Vector3 out = frame.VectorToWorldSpace(turn.VectorToWorldSpace(Reference(axis)));
					const Vector3 round = frame.VectorToWorldSpace(Unit(axis)).Cross(out);
					// One radian of the limit moves the handle `ARC_RADIUS` metres.
					handles.push_back(
						{HandleKind::Limit,
						 axis,
						 true,
						 upper,
						 frame.Position + out * ARC_RADIUS,
						 round * ARC_RADIUS,
						 value}
					);
				}
		}
		const float offsets[3] = {joint.Target.Position.X, joint.Target.Position.Y, joint.Target.Position.Z};
		for (uint8_t axis = 0; axis < 3; axis++)
			if (Driven(joint, false, axis)) {
				const Vector3 along = frame.VectorToWorldSpace(Unit(axis));
				handles.push_back(
					{HandleKind::Target,
					 axis,
					 false,
					 false,
					 frame.Position + along * offsets[axis],
					 along,
					 offsets[axis]}
				);
			}
		if (Driven(joint, true, 0)) {
			const float angle = TargetTurn(joint);
			const Vector3 out = y * std::cos(angle) + z * std::sin(angle);
			handles.push_back(
				{HandleKind::Target,
				 0,
				 true,
				 false,
				 frame.Position + out * TARGET_RADIUS,
				 x.Cross(out) * TARGET_RADIUS,
				 angle}
			);
		}
		if (joint.LinearActuator != ConstraintActuator::None && joint.Linear[0] != ConstraintMotion::Locked)
			handles.push_back(
				{HandleKind::Speed,
				 0,
				 false,
				 false,
				 frame.Position + z * SPEED_OFFSET + x * (joint.LinearVelocity * SPEED_SCALE),
				 x * SPEED_SCALE,
				 joint.LinearVelocity}
			);
		if (joint.AngularActuator != ConstraintActuator::None && joint.Angular[0] != ConstraintMotion::Locked)
			handles.push_back(
				{HandleKind::Speed,
				 0,
				 true,
				 false,
				 frame.Position - z * SPEED_OFFSET + y * (joint.AngularVelocity * SPEED_SCALE),
				 y * SPEED_SCALE,
				 joint.AngularVelocity}
			);
		for (const bool torque : {false, true}) {
			const float load = std::max(torque ? joint.BreakTorque : joint.BreakForce, 0.0f);
			const float value = std::isfinite(load) ? std::log10(1.0f + load) : BREAK_DECADES;
			const Vector3 down = (torque ? z : y) * -1.0f;
			handles.push_back(
				{torque ? HandleKind::BreakTorque : HandleKind::BreakForce,
				 0,
				 torque,
				 false,
				 frame.Position + down * (BREAK_BASE + value * BREAK_SCALE),
				 down * BREAK_SCALE,
				 value}
			);
		}
		return handles;
	}

	float HandleDragDelta(float along, float unit) {
		return std::abs(unit) < 1.0f ? 0.0f : along / unit;
	}

	std::optional<engine::scene::Constraint>
	WithHandle(const engine::scene::Constraint &joint, const ConstraintHandle &handle, float value) {
		if (!std::isfinite(value) || handle.Axis >= 3) return std::nullopt;
		engine::scene::Constraint edited = joint;
		switch (handle.Kind) {
		case HandleKind::Limit: {
			float *lower = handle.Angular ? edited.AngularLower : edited.LinearLower;
			float *upper = handle.Angular ? edited.AngularUpper : edited.LinearUpper;
			if (handle.Angular) value = std::clamp(value, -HALF_TURN, HALF_TURN);
			if (handle.Upper)
				upper[handle.Axis] = std::max(value, lower[handle.Axis]);
			else
				lower[handle.Axis] = std::min(value, upper[handle.Axis]);
			break;
		}
		case HandleKind::Target:
			if (handle.Angular) {
				edited.Target = CFrame(joint.Target.Position) *
								CFrame::FromAxisAngle(Unit(0), std::clamp(value, -HALF_TURN, HALF_TURN));
			} else {
				Vector3 &at = edited.Target.Position;
				at = Vector3{
					handle.Axis == 0 ? value : at.X,
					handle.Axis == 1 ? value : at.Y,
					handle.Axis == 2 ? value : at.Z
				};
			}
			break;
		case HandleKind::Speed:
			(handle.Angular ? edited.AngularVelocity : edited.LinearVelocity) = value;
			break;
		case HandleKind::BreakForce:
		case HandleKind::BreakTorque: {
			const float load = std::pow(10.0f, std::clamp(value, 0.0f, BREAK_DECADES)) - 1.0f;
			(handle.Kind == HandleKind::BreakTorque ? edited.BreakTorque : edited.BreakForce) =
				std::max(load, 0.0f);
			break;
		}
		}
		return edited;
	}

	std::vector<AttachmentHandle> AttachmentHandles(const CFrame &world) {
		std::vector<AttachmentHandle> handles;
		for (uint8_t axis = 0; axis < 3; axis++) {
			const Vector3 along = world.VectorToWorldSpace(Unit(axis));
			handles.push_back({axis, false, world.Position + along * AXIS_LENGTH, along});
			// The ring's point on the next axis round, moving towards the one after.
			const Vector3 out = world.VectorToWorldSpace(Reference(axis));
			handles.push_back({axis, true, world.Position + out * ARC_RADIUS, along.Cross(out) * ARC_RADIUS});
		}
		return handles;
	}

	std::optional<CFrame> MovedAttachment(const CFrame &local, const AttachmentHandle &handle, float amount) {
		if (!std::isfinite(amount) || handle.Axis >= 3) return std::nullopt;
		if (!handle.Turn) {
			const Vector3 along = local.VectorToWorldSpace(Unit(handle.Axis));
			return CFrame(local.Position + along * amount, local.Rotation());
		}
		return local * CFrame::FromAxisAngle(Unit(handle.Axis), amount);
	}

	std::vector<Entity>
	ConnectParts(engine::ecs::Store &store, Entity first, Entity second, engine::ecs::ClassId klass) {
		using engine::ecs::Classes;
		const engine::ecs::ClassId constraint = Classes::Find(engine::core::Name("Constraint"));
		const engine::ecs::ClassId weld = Classes::Find(engine::core::Name("WeldConstraint"));
		const bool welds = klass.IsValid() && klass == weld;
		if (first == second || !store.Alive(first) || !store.Alive(second) || !klass.IsValid() ||
			!(welds || (constraint.IsValid() && Classes::IsA(klass, constraint))))
			return {};
		const auto *one = store.Get<engine::scene::Transform>(first);
		const auto *two = store.Get<engine::scene::Transform>(second);
		if (one == nullptr || two == nullptr) return {};
		const CFrame firstFrame = one->Frame, secondFrame = two->Frame;
		const std::string_view name = Classes::Describe(klass).Name.Text();

		std::vector<Entity> made;
		Entity joint;
		if (welds) {
			joint = store.CreateInstance(klass, name);
			store.Set(joint, engine::scene::WeldConstraint{first, second});
		} else {
			const CFrame middle((firstFrame.Position + secondFrame.Position) * 0.5f);
			Entity points[2];
			for (int side = 0; side < 2; side++) {
				const Entity part = side == 0 ? first : second;
				const CFrame &frame = side == 0 ? firstFrame : secondFrame;
				points[side] = store.CreateInstance(engine::scene::AttachmentClass(), "Attachment");
				engine::scene::Attachment point;
				point.Frame = frame.Inverse() * middle;
				point.WorldFrame = middle;
				store.Set(points[side], point);
				store.SetParent(points[side], part);
				made.push_back(points[side]);
			}
			joint = store.CreateInstance(klass, name);
			engine::scene::Constraint held = *store.Get<engine::scene::Constraint>(joint);
			held.Attachment0 = points[0];
			held.Attachment1 = points[1];
			store.Set(joint, held);
		}
		store.SetParent(joint, first);
		made.push_back(joint);
		return made;
	}
}
