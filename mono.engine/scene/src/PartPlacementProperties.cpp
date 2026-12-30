// Property descriptors for placement, physics, transparency, the humanoid root
// part and the camera: CFrame, Position, Size, Mass, CollisionGroup and the rest.

#include "PartInternal.hpp"

#include <engine/scene/Interpolation.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/content/FittedShapes.hpp>

#include <cstring>

namespace engine::scene::part_detail {

	// Position: the translation of `Transform`, with the rotation kept.
	//
	// The read-modify-write is the entire point. An offset-shaped setter
	// would write twelve bytes over the front of a `CFrame` and leave a
	// quaternion that no longer matches - which is exactly what a member
	// pointer cannot express and why this is a conversion.
	// Writes a placement.
	//
	// **`PreviousTransform` is deliberately *not* written here, and that is
	// a decision this function exists to record.** The obvious reading is
	// that an authored write is a teleport and should move the frame it is
	// interpolated from - and it was written that way first. It is wrong:
	// `examples/Rings.luau` and every scripted animation in this engine set
	// `CFrame` once per tick and rely on the draw list interpolating between
	// ticks, which is what buys smooth motion at 300 frames a second over a
	// 60 Hz simulation. Clearing the previous frame on every write turns all
	// of it into stepped motion at the tick rate.
	//
	// `client.scene.tick`'s "rendering interpolates between the last two
	// ticks" is the case that caught it, and it is the case that matters.
	//
	// **The editor's problem was a different one and is fixed where it
	// belongs.** A world nothing ticks never runs `capture-previous` -
	// that is a `PreSimulation` system and `World::Present` runs
	// `PreRender` alone - so its `PreviousTransform` is wherever each part
	// was created. The fix is to present such a world at alpha *one*,
	// because there is no next tick to draw towards.
	//
	// **Which world that is cannot be read off `WorldState`**, and getting
	// that wrong put the bug back for the whole of Edit mode: the studio
	// leaves every world `Active` while ticking none of them, so a state
	// test said "interpolate" and every part drew at the origin.
	// `studio::PresentationAlpha` combines the two halves.
	//
	// The one exception is a render step, see `PlacingForPicture`: what it
	// writes is for the picture being made and not for a tick.
	//
	// @param store    The world.
	// @param instance The entity.
	// @param frame    Where it now is.
	bool PlaceInstance(ecs::Store &store, ecs::Entity instance, const core::CFrame &frame) {
		const Transform *stands = store.Get<Transform>(instance);
		if (stands == nullptr) return false;
		// A script that holds a part where it already is does not have the part's
		// bounds, contacts, rows and shadows worked out again.
		if (std::memcmp(&stands->Frame, &frame, sizeof(frame)) != 0)
			store.GetMutable<Transform>(instance)->Frame = frame;
		if (PlacingForPicture::Open()) {
			if (auto *previous = store.GetMutable<PreviousTransform>(instance)) previous->Frame = frame;
		}
		return true;
	}

	// CFrame: the placement itself.
	//
	// A `Computed` over a field a member pointer could reach, which is the
	// one case in this file where that is not a smell - see `PlaceInstance`.
	PropertyDescriptor CFrameProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CFrame");
		property.Type = PropertyType::CFrame;
		property.Size = sizeof(core::CFrame);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Transform>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Transform *transform = store.Get<Transform>(instance);
			if (transform == nullptr) {
				return false;
			}
			*static_cast<core::CFrame *>(out) = transform->Frame;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return PlaceInstance(store, instance, *static_cast<const core::CFrame *>(value));
		};

		return property;
	}

	PropertyDescriptor PositionProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Position");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Transform>()});
		property.Writes = property.Reads;
		// A view of `CFrame`, which documents already carry. Older
		// documents that wrote it still load.
		property.DocumentWritable = false;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Transform *transform = store.Get<Transform>(instance);
			if (transform == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = transform->Frame.Position;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const Transform *transform = store.Get<Transform>(instance);
			if (transform == nullptr) {
				return false;
			}
			core::CFrame frame = transform->Frame;
			frame.Position = *static_cast<const core::Vector3 *>(value);
			PlaceInstance(store, instance, frame);
			return true;
		};

		return property;
	}

	// Orientation: the rotation of `Transform`, as intrinsic Y-X-Z turns.
	//
	// **Degrees, because Roblox's `.Orientation` is degrees** and this is
	// Roblox's surface - a script that works there should read the same
	// number here. `CFrame::Angles` keeps radians because that is the
	// engine's API in the engine's unit, so the factor lives here, in one
	// place, in both directions. A getter in degrees against a setter in
	// radians is a 57x error that looks like nothing until something spins.
	PropertyDescriptor OrientationProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Orientation");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Transform>()});
		property.Writes = property.Reads;
		// A view of `CFrame`, which documents already carry. Older
		// documents that wrote it still load.
		property.DocumentWritable = false;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Transform *transform = store.Get<Transform>(instance);
			if (transform == nullptr) {
				return false;
			}
			const core::Vector3 radians = transform->Frame.ToAngles();
			*static_cast<core::Vector3 *>(out) = radians * DEGREES_PER_RADIAN;
			return true;
		};

		// Position kept, for the same reason Position keeps the rotation.
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const Transform *transform = store.Get<Transform>(instance);
			if (transform == nullptr) {
				return false;
			}
			const core::Vector3 degrees = *static_cast<const core::Vector3 *>(value);
			core::CFrame frame = core::CFrame::Angles(
				degrees.X * RADIANS_PER_DEGREE, degrees.Y * RADIANS_PER_DEGREE, degrees.Z * RADIANS_PER_DEGREE
			);

			frame.Position = transform->Frame.Position;
			PlaceInstance(store, instance, frame);
			return true;
		};

		return property;
	}

	// Size: the full extent, where the storage keeps half of one.
	//
	// **Writes two components, and that is a correctness requirement rather
	// than a convenience.** `MakePart` sets `Bounds::HalfExtent` and
	// `Collider::Extent` from one number; a setter that moved only the
	// first would leave a part drawn at one size and collided at another,
	// and nothing would report it. `Writes` naming both is what tells the
	// manifest, and v0.6's `.Changed`, that this is what happened.
	PropertyDescriptor PartSizeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Size");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Bounds>()});
		property.Writes =
			&ecs::ComponentSet::Intern({ecs::Components::Of<Bounds>(), ecs::Components::Of<Collider>()});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Bounds *bounds = store.Get<Bounds>(instance);
			if (bounds == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = bounds->HalfExtent * 2.0f;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const Bounds *held = store.Get<Bounds>(instance);
			if (held == nullptr) {
				return false;
			}

			// Halved once, here, for the reason `MakePart` gives: halving
			// in two places is where the two eventually disagree by a
			// factor of two.
			const core::Vector3 half = *static_cast<const core::Vector3 *>(value) * 0.5f;

			// A size the part already has is no write: a marked `Collider`
			// makes the static index look at the part again.
			//
			// `Collider` is absent on something that is drawn and not
			// collided, which is legal - so this is not a failure.
			const Collider *shape = store.Get<Collider>(instance);
			const bool resized = !(held->HalfExtent == half);
			if (shape != nullptr && !(shape->Extent == half))
				store.GetMutable<Collider>(instance)->Extent = half;
			if (resized) store.GetMutable<Bounds>(instance)->HalfExtent = half;
			return true;
		};

		return property;
	}

	// CanCollide: the inverse of `Collider::Trigger`.
	//
	// **Not the layer mask**, which was the first mapping tried and is
	// lossy: clearing a mask to say "no" and restoring `All()` to say "yes"
	// destroys whatever the game had configured, so `part.CanCollide =
	// false` followed by `true` silently widens what it hits. `Trigger`
	// means "report the contact and apply no impulse", which is what
	// Roblox's `CanCollide = false` does - a part still fires `Touched`.
	PropertyDescriptor CanCollideProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CanCollide");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Collider *collider = store.Get<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}
			*static_cast<bool *>(out) = !collider->Trigger;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const Collider *held = store.Get<Collider>(instance);
			if (held == nullptr) {
				return false;
			}
			const bool trigger = !*static_cast<const bool *>(value);
			if (held->Trigger != trigger) store.GetMutable<Collider>(instance)->Trigger = trigger;
			return true;
		};

		return property;
	}

	// CanTouch: the inverse of `Collider::TouchDisabled`, stored inverted
	// so older raw saves keep reporting touches. See that field.
	PropertyDescriptor CanTouchProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CanTouch");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Collider *collider = store.Get<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}
			*static_cast<bool *>(out) = !collider->TouchDisabled;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Collider *collider = store.GetMutable<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}
			collider->TouchDisabled = !*static_cast<const bool *>(value);
			return true;
		};

		return property;
	}

	// Mass: what the part weighs, and it is read-only for the reason
	// Roblox's is.
	//
	// **Derived, so there is nothing to write it to.** A part with
	// `CustomPhysicalProperties` weighs its density times its volume, and a
	// part without one weighs whatever `RigidBody::Mass` says - `MassOf` is
	// the rule and the solver asks the same function. Offering a setter
	// would mean deciding which of the two inputs an assignment moves, and
	// both answers are wrong: writing density makes a resize change what was
	// just set, and writing `RigidBody::Mass` makes it silently disagree
	// with the density beside it.
	//
	// An anchored part has no `RigidBody` and answers zero, which is what
	// the solver reads as immovable - the honest number for a thing the
	// world may not move.
	PropertyDescriptor MassProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Mass");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Reads = &ecs::ComponentSet::Intern({
			ecs::Components::Of<RigidBody>(),
			ecs::Components::Of<Collider>(),
			ecs::Components::Of<PhysicsProperties>(),

			// Named because the answer depends on it: an anchored part
			// weighs zero here, and `.Changed` on `Mass` has to fire when a
			// part is anchored or let go.
			ecs::Components::Of<Simulated>(),
		});

		// **The empty set rather than nothing at all.** A read-only
		// property writes no component, and saying so with an interned
		// empty set is what lets a caller walk `Writes` without first
		// asking whether it is there - which is what per-instance
		// `.Changed` does for every property at once.
		property.Writes = &ecs::ComponentSet::Intern({});

		// **Declared rather than implied by the missing setter.** A panel
		// greys a row on this flag and a script's assignment is refused by
		// it; leaving it true with no `Set` would be a property that reads
		// as editable and silently does nothing.
		property.Writable = false;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const RigidBody *body = store.Get<RigidBody>(instance);
			const Collider *collider = store.Get<Collider>(instance);

			// **Anchored still weighs zero**, which is what the solver reads
			// as immovable and the honest number for a thing the world may
			// not move. The test is `Simulated` rather than a missing
			// `RigidBody` because a part now keeps its body while anchored -
			// the number it would weigh is still there and is still not the
			// answer to this question.
			//
			// A *sleeping* part still reports its real mass, which is the
			// right answer: it is a body that happens to be resting, and the
			// panel should not blink to zero when a crate settles.
			if (body == nullptr || collider == nullptr || !store.Has<Simulated>(instance)) {
				*static_cast<float *>(out) = 0.0f;
				return true;
			}
			*static_cast<float *>(out) = MassOf(
				*collider, *body, store.Get<PhysicsProperties>(instance), ColliderShapes(store), instance
			);
			return true;
		};

		// No `Set`. A descriptor with none is read-only, which is what a
		// panel greys out and what a script's assignment is refused by.
		return property;
	}

	// Anchored: whether the world may move it - and the one property that
	// is not stored anywhere.
	//
	// **This is the Roblox name and it is the negation of what the engine
	// stores.** The engine's tag is `scene::Simulated` and its presence
	// means the world may move it, so `Anchored` is `!Has<Simulated>`.
	// **This function is the only place that inversion is spelled**, which
	// is the whole reason the shim is a property descriptor rather than a
	// rename: a second `!` somewhere else is a part that reads as anchored
	// and falls.
	//
	// **Presence, not a flag**, and since v0.15 the presence it decides is a
	// tag's rather than `RigidBody`'s. A static part carries no tag and no
	// `Motion`, so it sits in a different archetype and the dynamic queries
	// name the tag positively. What changed at v0.15 is that it keeps its
	// `RigidBody`, so the mass and the drag an author typed are still there
	// when the part is let go again; what changed at v0.18 is which way
	// round the tag reads.
	//
	// Reading it is therefore a component test and writing it is an
	// archetype move - which is what `PropertyKind::Structural` exists to
	// announce, so a caller knows this one defers where the others do not.
	PropertyDescriptor AnchoredProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Anchored");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Simulated>()});
		property.Writes =
			&ecs::ComponentSet::Intern({ecs::Components::Of<Simulated>(), ecs::Components::Of<Motion>()});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			*static_cast<bool *>(out) = !store.Has<Simulated>(instance);
			return true;
		};

		// Deferred by the store when this runs inside iteration, which is
		// the whole reason the kind is declared rather than inferred: a
		// structural change applied inline would move the row out from
		// under the loop walking it.
		//
		// **`RigidBody` is not touched either way.** Removing it here was
		// the bug: it is the author's numbers, and anchoring a part to move
		// it and unanchoring it again should not reset its mass.
		//
		// **`Motion` moves with the tag rather than being left to the
		// solver.** Unanchoring has to hand back a `Motion` or the part is
		// indistinguishable from a sleeping one and waits for a contact that
		// may never come; anchoring has to take it away or the integrator
		// keeps moving something the author just declared immovable.
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			if (*static_cast<const bool *>(value)) {
				store.Remove<Simulated>(instance);
				store.Remove<Motion>(instance);
			} else {
				store.Set(instance, Simulated{});
				store.Set(instance, Motion{});
			}
			return true;
		};

		return property;
	}

	// Kinematic: whether a script or animation moves this part.
	//
	// A kinematic body has `Motion`, so the broad phase keeps its proxy out of
	// the static index, and `Simulated`, so it keeps the engine's established
	// awake-body archetype. `RigidBody::Kind` is the ownership boundary: the
	// solver gives it infinite mass and never writes a contact velocity back.
	// This is the right state for a moving platform, scripted projectile, or
	// editor gizmo. It can contact bodies and answer queries without forcing a
	// static-index rebuild after each script position write.
	//
	// `Anchored` is deliberately false in this state. That property is only
	// the inverse of `Simulated`; its one meaning must stay intact while
	// `Kinematic` names the separate question of who moves the body.
	PropertyDescriptor KinematicProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Kinematic");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern(
			{ecs::Components::Of<Simulated>(),
			 ecs::Components::Of<Motion>(),
			 ecs::Components::Of<RigidBody>()}
		);
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const RigidBody *body = store.Get<RigidBody>(instance);
			*static_cast<bool *>(out) = body != nullptr && store.Has<Simulated>(instance) &&
										store.Has<Motion>(instance) && body->Kind == BodyKind::Kinematic;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			RigidBody *body = store.GetMutable<RigidBody>(instance);
			if (body == nullptr) {
				return false;
			}
			if (*static_cast<const bool *>(value)) {
				// Changing ownership starts with no velocity. A script can explicitly
				// set one afterwards when it wants the integrator to advance it.
				body->Kind = BodyKind::Kinematic;
				store.Set(instance, Simulated{});
				store.Set(instance, Motion{});
			} else if (body->Kind == BodyKind::Kinematic) {
				body->Kind = BodyKind::Dynamic;
			}
			return true;
		};

		return property;
	}

	// CollisionGroup: a name over `Collider::Layer`.
	//
	// A **name** crosses, never the index: which bit a group holds depends on
	// the order this world registered its groups in. `scene/CollisionGroups.hpp`
	// is the world's table. The empty name is a part in no group, such as a
	// character's limb: it meets nothing, and it has to survive a save.
	PropertyDescriptor CollisionGroupProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CollisionGroup");
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Collider *collider = store.Get<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}

			*static_cast<core::Name *>(out) = CollisionGroupOf(store, *collider);
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const auto name = *static_cast<const core::Name *>(value);
			if (!name.IsValid()) {
				Collider *collider = store.GetMutable<Collider>(instance);
				if (collider == nullptr) {
					return false;
				}
				collider->Layer = spatial::LayerMask::None();
				collider->Mask = spatial::LayerMask::None();
				return true;
			}

			const spatial::CollisionGroups &groups = CollisionGroupsOf(store);
			if (groups.IndexOf(name) == spatial::NO_GROUP) {
				// Refused rather than defaulted. A typo that silently put a
				// part in `Default` would be a collision bug nobody could
				// see from the script that caused it - and the name is the
				// half a script author can act on.
				ENGINE_WARN("'{}' is not a registered collision group; the part is unchanged", name.Text());
				return false;
			}

			Collider *collider = store.GetMutable<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}

			return SetCollisionGroup(groups, *collider, name) == CollisionGroupStatus::Ok;
		};

		// An instance document names the group of each part but carries no
		// matrix, so a group this world lacks is registered before the strict
		// setter above runs.
		property.PrepareDocument = [](ecs::Store &store, const void *value) -> bool {
			const auto name = *static_cast<const core::Name *>(value);
			return !name.IsValid() || RegisterCollisionGroup(store, name.Text()) == CollisionGroupStatus::Ok;
		};
		return property;
	}

	// LocalTransparency: read-only through the property table, for
	// `scene::LocalTransparency`'s own reason.
	//
	// **Written through `scene::SetLocalTransparency` instead**, which is
	// not gated by `Store::AdoptOnly` the way `Store::SetProperty` is - see
	// that function's header. A script still reads `part.LocalTransparency`
	// like any other property; it calls a method to change it, the same
	// shape `Instance:SetAttribute` already asks an author to accept.
	PropertyDescriptor LocalTransparencyProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("LocalTransparency");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Computed;

		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LocalTransparency>()});
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			// A part that arrived over the wire has no row until this viewer fades it.
			*static_cast<float *>(out) = LocalTransparencyOf(store, instance);
			return true;
		};

		return property;
	}

	PropertyDescriptor HumanoidRootPartProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("RootPart");
		property.Type = PropertyType::Reference;
		property.Kind = PropertyKind::Computed;
		property.Size = sizeof(ecs::Entity);
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			*static_cast<ecs::Entity *>(out) =
				store.Alive(humanoid->RootPart) ? humanoid->RootPart : ecs::NULL_ENTITY;
			return true;
		};
		property.GetStoredReference = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) return false;
			*static_cast<ecs::Entity *>(out) = humanoid->RootPart;
			return true;
		};
		property.PrepareStoredReference =
			[](ecs::Store &store, ecs::Entity instance, ecs::Entity target) -> ecs::Entity * {
			if (target != ecs::NULL_ENTITY && !store.Has<Transform>(target)) return nullptr;
			Humanoid *humanoid = store.GetMutable<Humanoid>(instance);
			return humanoid == nullptr ? nullptr : &humanoid->RootPart;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const ecs::Entity root = *static_cast<const ecs::Entity *>(value);
			if (root != ecs::NULL_ENTITY && !store.Has<Transform>(root)) {
				return false;
			}
			Humanoid *humanoid = store.GetMutableImmediate<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			humanoid->RootPart = root;
			return true;
		};
		return property;
	}

	bool RestoreCameraSubject(ecs::Store &store, ecs::Entity camera, const void *value) {
		const ecs::Entity target = *static_cast<const ecs::Entity *>(value);
		if (target != ecs::NULL_ENTITY && !store.Has<Humanoid>(target) && !store.Has<Transform>(target)) {
			return false;
		}
		CameraSubject *selection = store.GetMutable<CameraSubject>(camera);
		if (selection == nullptr) {
			return false;
		}
		selection->Target = target;
		return true;
	}

	// Each camera owns its target, including before it becomes current.
	PropertyDescriptor CameraSubjectProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CameraSubject");
		property.PredictedWritable = true;
		property.Type = PropertyType::Reference;
		property.Nullable = true;
		property.Kind = PropertyKind::Computed;
		property.Size = sizeof(ecs::Entity);
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CameraSubject>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
			const CameraSubject *selection = store.Get<CameraSubject>(camera);
			if (selection == nullptr) {
				return false;
			}
			*static_cast<ecs::Entity *>(out) =
				store.Alive(selection->Target) ? selection->Target : ecs::NULL_ENTITY;
			return true;
		};
		property.GetStoredReference = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
			const CameraSubject *selection = store.Get<CameraSubject>(camera);
			if (selection == nullptr) return false;
			*static_cast<ecs::Entity *>(out) = selection->Target;
			return true;
		};
		property.PrepareStoredReference =
			[](ecs::Store &store, ecs::Entity camera, ecs::Entity target) -> ecs::Entity * {
			if (target != ecs::NULL_ENTITY && !store.Has<Humanoid>(target) && !store.Has<Transform>(target))
				return nullptr;
			CameraSubject *selection = store.GetMutable<CameraSubject>(camera);
			return selection == nullptr ? nullptr : &selection->Target;
		};
		property.RestoreReference = RestoreCameraSubject;
		property.Set = [](ecs::Store &store, ecs::Entity camera, const void *value) -> bool {
			if (!RestoreCameraSubject(store, camera, value)) {
				return false;
			}
			store.GetMutable<CameraSubject>(camera)->Automatic = false;
			return true;
		};
		return property;
	}

	// `Camera.CameraSubjectAutomatic`: whether the local player's character
	// supplies `CameraSubject`. The camera script sets the subject and then
	// sets this back, so it is writable on a client's own camera.
	PropertyDescriptor CameraSubjectAutomaticProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CameraSubjectAutomatic");
		property.PredictedWritable = true;
		property.Type = PropertyType::Bool;
		property.Kind = PropertyKind::Computed;
		property.Size = sizeof(bool);
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CameraSubject>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
			const CameraSubject *selection = store.Get<CameraSubject>(camera);
			if (selection == nullptr) return false;
			*static_cast<bool *>(out) = selection->Automatic;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity camera, const void *value) -> bool {
			if (!store.Has<CameraSubject>(camera)) return false;
			const bool automatic = *static_cast<const bool *>(value);
			if (store.Get<CameraSubject>(camera)->Automatic != automatic)
				store.GetMutable<CameraSubject>(camera)->Automatic = automatic;
			return true;
		};
		return property;
	}

	namespace {
		// One stored enum of a camera, read by name.
		template <auto Member> PropertyDescriptor CameraEnumProperty(const char *name, const char *members) {
			static const core::Name MEMBERS(members);
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.PredictedWritable = true;
			property.Type = PropertyType::Enum;
			property.EnumName = MEMBERS;
			property.Kind = PropertyKind::Computed;
			property.Size = sizeof(core::Name);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Camera>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
				const Camera *lens = store.Get<Camera>(camera);
				if (lens == nullptr) return false;
				const core::Name member =
					ecs::EnumTable::MemberAt(MEMBERS, static_cast<size_t>(lens->*Member));
				if (!member.IsValid()) return false;
				*static_cast<core::Name *>(out) = member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity camera, const void *value) -> bool {
				size_t ordinal = 0;
				if (!store.Has<Camera>(camera) ||
					!ecs::EnumTable::OrdinalOf(MEMBERS, *static_cast<const core::Name *>(value), ordinal))
					return false;
				const auto chosen =
					static_cast<std::remove_cvref_t<decltype(std::declval<Camera &>().*Member)>>(ordinal);
				if (store.Get<Camera>(camera)->*Member != chosen)
					store.GetMutable<Camera>(camera)->*Member = chosen;
				return true;
			};
			return property;
		}
	}

	// `Camera.CameraType`: a plain stored mode on the camera's lens, read by the
	// camera script and by hosts that leave a `Scriptable` pose alone.
	PropertyDescriptor CameraTypeProperty() {
		return CameraEnumProperty<&Camera::Type>("CameraType", "CameraType");
	}

	PropertyDescriptor CameraProjectionProperty() {
		return CameraEnumProperty<&Camera::Projection>("Projection", "CameraProjection");
	}

	// `Camera.ViewportSize`: the image this camera maps pointer pixels against,
	// read-only. `ResolveCameraViewport` decides where it comes from; a camera
	// nothing draws reads zero.
	PropertyDescriptor ViewportSizeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("ViewportSize");
		property.Writable = false;
		property.Type = PropertyType::Vector2;
		property.Size = sizeof(core::Vector2);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Camera>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Get = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
			CameraViewport viewport;
			if (!ResolveCameraViewport(store, camera, viewport)) return false;
			*static_cast<core::Vector2 *>(out) = viewport.Size;
			return true;
		};
		return property;
	}

	namespace {
		// One read-only number of `CameraGround`; a camera nothing drew yet reads that of a new one.
		template <auto Member> PropertyDescriptor CameraGroundProperty(std::string_view name) {
			using Value = std::remove_cvref_t<decltype(std::declval<CameraGround>().*Member)>;
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Writable = false;
			property.Type = std::is_same_v<Value, bool>	   ? PropertyType::Bool
							: std::is_same_v<Value, float> ? PropertyType::Float
														   : PropertyType::Int32;
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CameraGround>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity camera, void *out) -> bool {
				const CameraGround *held = store.Get<CameraGround>(camera);
				*static_cast<Value *>(out) = held == nullptr ? CameraGround{}.*Member : held->*Member;
				return true;
			};
			return property;
		}
	}

	PropertyDescriptor GroundReadyProperty() {
		return CameraGroundProperty<&CameraGround::Whole>("GroundReady");
	}

	PropertyDescriptor GroundFineWithinProperty() {
		return CameraGroundProperty<&CameraGround::FineWithin>("GroundFineWithin");
	}

	PropertyDescriptor GroundChunksProperty() {
		return CameraGroundProperty<&CameraGround::Chunks>("GroundChunks");
	}

	PropertyDescriptor GroundChunksWaitingProperty() {
		return CameraGroundProperty<&CameraGround::Waiting>("GroundChunksWaiting");
	}

	namespace {
		// One angle of a camera, in degrees out and radians stored. Roblox's
		// `Camera.FieldOfView` is degrees and every trigonometric consumer wants
		// radians, so the conversion is what a computed property is for.
		template <auto Member> PropertyDescriptor CameraAngleProperty(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Camera>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Camera *camera = store.Get<Camera>(instance);
				if (camera == nullptr) return false;
				*static_cast<float *>(out) = camera->*Member * DEGREES_PER_RADIAN;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Camera *camera = store.GetMutable<Camera>(instance);
				if (camera == nullptr) return false;
				camera->*Member = *static_cast<const float *>(value) * RADIANS_PER_DEGREE;
				return true;
			};
			return property;
		}
	}

	PropertyDescriptor FieldOfViewProperty() {
		return CameraAngleProperty<&Camera::FieldOfViewRadians>("FieldOfView");
	}

	PropertyDescriptor ObliqueAngleProperty() {
		return CameraAngleProperty<&Camera::ObliqueAngleRadians>("ObliqueAngle");
	}

}
