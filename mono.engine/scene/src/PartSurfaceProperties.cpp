// Property descriptors for particles, surfaces, decals, tag filters,
// attachments, collision shape, lights, humanoid health and triangle counts.

#include "PartInternal.hpp"

#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene::part_detail {

	PropertyDescriptor GpuParticleLayersProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Layers");
		property.Type = PropertyType::Int32;
		property.Size = sizeof(int32_t);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<GpuParticleField>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const GpuParticleField *field = store.Get<GpuParticleField>(instance);
			if (field == nullptr) return false;
			*static_cast<int32_t *>(out) = field->Layers;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const int32_t layers = *static_cast<const int32_t *>(value);
			if (layers < 0 || (layers & ~static_cast<int32_t>(GPU_PARTICLE_ALL_LAYERS)) != 0) return false;
			GpuParticleField *field = store.GetMutable<GpuParticleField>(instance);
			if (field == nullptr) return false;
			field->Layers = static_cast<uint8_t>(layers);
			return true;
		};
		return property;
	}

	// What a surface camera's image is put through, as an enum member.
	//
	// The same shape as `FaceProperty` below and deliberately not shared
	// with it: both read a `SurfaceCamera`, but a descriptor is a pair of
	// function pointers over one field, and a template over the field would
	// save nine lines and cost the reader the ability to see what the
	// property touches.
	PropertyDescriptor SurfaceEffectProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Effect");
		property.Type = PropertyType::Enum;
		property.EnumName = SurfaceEffectEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceCamera>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const SurfaceCamera *surface = store.Get<SurfaceCamera>(instance);
			if (surface == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(SurfaceEffectEnum(), static_cast<size_t>(surface->Effect));
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			SurfaceCamera *surface = store.GetMutable<SurfaceCamera>(instance);
			if (surface == nullptr) {
				return false;
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					SurfaceEffectEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}

			surface->Effect = static_cast<SurfaceEffect>(ordinal);
			return true;
		};

		return property;
	}

	// Which face of the parent part the surface camera projects off.
	//
	// An enum rather than a number, so `camera.Face = "Frnot"` is refused
	// where it was written instead of landing in the component as a face
	// nobody chose. Membership is `EnumTable`'s, and the storage is the
	// ordinal - Roblox's ordinal, so a game file carrying a number means the
	// same thing in both engines.
	PropertyDescriptor FaceProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Face");
		property.Type = PropertyType::Enum;
		property.EnumName = NormalIdEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceCamera>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const SurfaceCamera *surface = store.Get<SurfaceCamera>(instance);
			if (surface == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(NormalIdEnum(), static_cast<size_t>(surface->Face));
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			SurfaceCamera *surface = store.GetMutable<SurfaceCamera>(instance);
			if (surface == nullptr) {
				return false;
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					NormalIdEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}

			surface->Face = static_cast<NormalId>(ordinal);
			return true;
		};

		return property;
	}

	PropertyDescriptor AlphaModeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("AlphaMode");
		property.Type = PropertyType::Enum;
		property.EnumName = AlphaModeEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceAppearance>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const SurfaceAppearance *appearance = store.Get<SurfaceAppearance>(instance);
			if (appearance == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(AlphaModeEnum(), static_cast<size_t>(appearance->Mode));
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			SurfaceAppearance *appearance = store.GetMutable<SurfaceAppearance>(instance);
			if (appearance == nullptr) {
				return false;
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					AlphaModeEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				// Refused where it was written rather than landing in the
				// component as a mode nobody chose.
				return false;
			}

			appearance->Mode = static_cast<AlphaMode>(ordinal);
			return true;
		};

		return property;
	}

	PropertyDescriptor ResampleModeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("ResampleMode");
		property.Type = PropertyType::Enum;
		property.EnumName = ResamplerModeEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceAppearance>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
			const auto *appearance = store.Get<SurfaceAppearance>(instance);
			if (appearance == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(ResamplerModeEnum(), static_cast<size_t>(appearance->Resample));
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
			auto *appearance = store.GetMutable<SurfaceAppearance>(instance);
			if (appearance == nullptr) {
				return false;
			}
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					ResamplerModeEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}
			appearance->Resample = static_cast<SurfaceResampleMode>(ordinal);
			return true;
		};
		return property;
	}

	// A camera's list of tags, as a name a script writes.
	//
	// **The property is a name and the storage is a bit**, which is the
	// whole of `AGENTS.md` rule 4 applied to a filter: a script says
	// `camera.TagFilter = "Reflective"` and the component holds a mask that
	// a draw loop can `and` against. The registration happens here, once,
	// where the name is written - so the hot path never sees a string.
	//
	// **Several tags, comma-separated**, because a mask holds many and
	// a property holds one value. `"Imported, Reflective"` is the whole
	// syntax: a list in a string, which is what a property type of `Name`
	// can carry without inventing a list type in `ecs::PropertyType` that
	// exactly one property would use.
	//
	// Spaces around a comma are ignored, so the separator reads the way
	// somebody would type it. An empty entry is skipped rather than
	// registering a blank tag.
	//
	// Reading it back gives every name in the mask, in bit order, joined the
	// same way - so a filter reads as the tags it includes rather than as a
	// number, and in the order its names were first used. A replica takes its
	// own bits from the top down, so there new names read in the other order.
	template <class Component, TagBits Component::*Member>
	static PropertyDescriptor TagListProperty(std::string_view propertyName) {
		PropertyDescriptor property;
		property.Name = core::Name(propertyName);

		// **`Name` and not `String`, and the difference is the payload.**
		// `PropertyType::String` marshals a `std::string`, which the script
		// binding hands to a setter as an owning object; this getter and
		// setter move a `core::Name`, which is what `PropertyType::Name`
		// means. Declaring the wrong one type-checks, passes a test that
		// writes raw bytes, and fails at the first script that assigns to
		// it - which is exactly how it was found.
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *camera = store.Get<Component>(instance);
			const TagTable *table = store.Resource<TagTable>();
			if (camera == nullptr) {
				return false;
			}

			const std::vector<core::Name> named =
				table == nullptr ? std::vector<core::Name>{} : table->Describe(camera->*Member);

			std::string joined;
			for (const core::Name &name : named) {
				if (!joined.empty()) {
					joined += ", ";
				}
				joined += name.Text();
			}

			// An empty mask reads back as an invalid name rather than as an
			// empty string, so "no filter" is the same value clearing it
			// takes.
			*static_cast<core::Name *>(out) = joined.empty() ? core::Name() : core::Name(joined);
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component *camera = store.GetMutable<Component>(instance);
			if (camera == nullptr) {
				return false;
			}

			const core::Name &name = *static_cast<const core::Name *>(value);
			if (!name.IsValid()) {
				// An empty filter is a camera that draws the world, which is
				// what every mirror is and what clearing the property has to
				// mean.
				camera->*Member = 0;
				return true;
			}

			// **Assembled into a local and assigned once.** A loop writing
			// straight into the component would leave a half-built filter
			// behind when the table filled part way through - a redirected
			// pass drawing some of its group, which is harder to notice than
			// one drawing none of it.
			TagBits mask = 0;
			const std::string_view text = name.Text();

			for (size_t start = 0; start <= text.size();) {
				const size_t comma = std::min(text.find(',', start), text.size());
				std::string_view entry = text.substr(start, comma - start);
				start = comma + 1;

				while (!entry.empty() && entry.front() == ' ') {
					entry.remove_prefix(1);
				}
				while (!entry.empty() && entry.back() == ' ') {
					entry.remove_suffix(1);
				}
				if (entry.empty()) {
					continue;
				}

				const TagBits bit = RegisterTag(store, core::Name(entry), mask);
				if (bit == 0) {
					// The table is full. Refused rather than left partly
					// applied: a filter that silently became "everything" is
					// a redirected pass quietly drawing the whole world.
					ENGINE_WARN(
						"tag '{}' does not fit the world's tag table; the filter is unchanged", entry
					);
					return false;
				}
				mask |= bit;
			}

			camera->*Member = mask;
			return true;
		};

		return property;
	}

	PropertyDescriptor TagFilterProperty() {
		return TagListProperty<SurfaceCamera, &SurfaceCamera::TagFilter>("TagFilter");
	}

	// A script writes these on its own local camera, as it does the rest of the lens.
	PropertyDescriptor ShowTagsProperty() {
		PropertyDescriptor property = TagListProperty<Camera, &Camera::ShowTags>("ShowTags");
		property.PredictedWritable = true;
		return property;
	}

	PropertyDescriptor HideTagsProperty() {
		PropertyDescriptor property = TagListProperty<Camera, &Camera::HideTags>("HideTags");
		property.PredictedWritable = true;
		return property;
	}

	// --- the attachment's four ------------------------------------------
	//
	// **Two writable and two read-only, and the split is the design.**
	// `CFrame` and `Position` are the local offset an author writes;
	// `WorldCFrame` and `WorldPosition` are what `ResolveAttachments`
	// computed from it. A writable world frame would be a second way to place
	// an attachment, and the two would disagree the moment the parent moved -
	// which is exactly the state `GuiObject`'s absolutes are read-only to
	// prevent.
	//
	// **A getter that walked to the parent was tried and is what the derived
	// field replaced.** It is one `CFrame` product per read, and a beam reads
	// four of them per frame - but the cost is not the argument. The argument
	// is that a read on the frame an attachment is created, before the pass
	// has run, would answer a stale identity through the field and the right
	// value through the walk, and a property that answers differently
	// depending on when in the frame it is asked is a property nobody can
	// reason about. So the getter resolves on the spot and the *draw path*
	// reads the field: one authoritative answer for a script, one cheap one
	// for a loop.
	PropertyDescriptor AttachmentPositionProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Position");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Attachment>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Attachment *point = store.Get<Attachment>(instance);
			if (point == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = point->Frame.Position;
			return true;
		};

		// The rotation is kept, for `PositionProperty`'s reason one file up:
		// an attachment carries a direction as well as a place, and a setter
		// that wrote twelve bytes over the front of a `CFrame` would leave a
		// quaternion that no longer matches.
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Attachment *point = store.GetMutable<Attachment>(instance);
			if (point == nullptr) {
				return false;
			}
			point->Frame.Position = *static_cast<const core::Vector3 *>(value);
			return true;
		};

		return property;
	}

	PropertyDescriptor WorldCFrameProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("WorldCFrame");
		property.Type = PropertyType::CFrame;
		property.Size = sizeof(core::CFrame);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Attachment>()});

		// **Nothing, because nothing is written.** `Writes` reaches the
		// binding manifest, so a read-only property naming a component was
		// telling every script author that setting it moves storage it
		// cannot even be given a value for.
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (store.Get<Attachment>(instance) == nullptr) {
				return false;
			}
			*static_cast<core::CFrame *>(out) = ResolveAttachment(store, instance);
			return true;
		};

		return property;
	}

	PropertyDescriptor WorldPositionProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("WorldPosition");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Attachment>()});

		// **Nothing, because nothing is written.** `Writes` reaches the
		// binding manifest, so a read-only property naming a component was
		// telling every script author that setting it moves storage it
		// cannot even be given a value for.
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (store.Get<Attachment>(instance) == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = ResolveAttachment(store, instance).Position;
			return true;
		};

		return property;
	}

	// Which face a spot or surface light points out of.
	//
	// The same shape as `FaceProperty` above and deliberately not shared with
	// it: that one reads a `SurfaceCamera` and this reads a `Light`, and a
	// descriptor is a pair of function pointers over a specific component. A
	// template over the component would save nine lines and cost the reader
	// the ability to see what a property touches, which is what `Reads` and
	// `Writes` exist to state.
	// `BasePart.CollisionShape`: which shape the collider is, as an enum.
	//
	// **Named `CollisionShape` rather than `Shape`**, because a part already
	// has a *drawn* shape in every engine a script author has used and the
	// two are not the same thing - `scene::Bounds` is what it is drawn at
	// and `scene::Collider` is what it collides as. A single `Shape` would
	// read as both and be neither.
	//
	// **The whole set, including the three that need geometry.** `Hull`,
	// `Mesh` and `PreciseConvexDecomposition` are only meaningful with a
	// `CollisionGeometry` beside them, and
	// a shape set to one with no geometry collides as the part's bound -
	// which `scene::Collider::Geometry` states and which is visible in the
	// studio's collider outlines. Hiding them here would leave the only way
	// to reach them a C++ call.
	//
	// @since v0.17
	PropertyDescriptor CollisionShapeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CollisionShape");
		property.Type = PropertyType::Enum;
		property.EnumName = ShapeKindEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Collider *collider = store.Get<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(ShapeKindEnum(), static_cast<size_t>(collider->Shape));
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Collider *collider = store.GetMutable<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					ShapeKindEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}

			collider->Shape = static_cast<ShapeKind>(ordinal);
			return true;
		};

		return property;
	}

	namespace {
		// A part shape's built-in mesh and collider. Block draws the default
		// cube (an invalid mesh name). Wedges collide as their box: a hull
		// needs baked geometry a built-in mesh does not carry.
		struct PartTypeRow {
			std::string_view Name;
			std::string_view Mesh;
			ShapeKind Collider;
		};
		constexpr std::array<PartTypeRow, 5> PART_TYPE_ROWS{{
			{"Ball", "engine.Sphere", ShapeKind::Sphere},
			{"Block", "", ShapeKind::Box},
			{"Cylinder", "engine.Cylinder", ShapeKind::Cylinder},
			{"Wedge", "engine.Wedge", ShapeKind::Box},
			{"CornerWedge", "engine.CornerWedge", ShapeKind::Box},
		}};
	}

	// `Part.Shape`: Roblox's `PartType`, read from the drawn mesh and written
	// as the mesh plus the matching collider. Any mesh that is not one of the
	// four built-ins reads as Block. The box is left as it is (`Visual::Fitted`
	// is set to the new mesh), as Roblox leaves `Size` alone.
	PropertyDescriptor PartShapeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Shape");
		property.Type = PropertyType::Enum;
		property.EnumName = PartTypeEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Computed;
		property.Reads =
			&ecs::ComponentSet::Intern({ecs::Components::Of<Visual>(), ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Visual *visual = store.Get<Visual>(instance);
			if (visual == nullptr) return false;
			std::string_view shape = "Block";
			for (const PartTypeRow &row : PART_TYPE_ROWS)
				if (!row.Mesh.empty() && visual->Mesh == core::Name(row.Mesh)) shape = row.Name;
			*static_cast<core::Name *>(out) = core::Name(shape);
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const core::Name wanted = *static_cast<const core::Name *>(value);
			for (const PartTypeRow &row : PART_TYPE_ROWS) {
				if (wanted != core::Name(row.Name)) continue;
				Visual *visual = store.GetMutableImmediate<Visual>(instance);
				if (visual == nullptr) return false;
				visual->Mesh = row.Mesh.empty() ? core::Name{} : core::Name(row.Mesh);
				visual->Fitted = visual->Mesh;
				if (Collider *collider = store.GetMutableImmediate<Collider>(instance))
					collider->Shape = row.Collider;
				return true;
			}
			return false;
		};

		return property;
	}

	// `BasePart.Material`: Roblox's material name, stored as the part's
	// surface row (`Surface::Material`). A surface naming nothing, or a name
	// outside the enum, reads as Plastic.
	PropertyDescriptor MaterialProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Material");
		property.Type = PropertyType::Enum;
		property.EnumName = MaterialEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Surface>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Surface *surface = store.Get<Surface>(instance);
			if (surface == nullptr) return false;
			size_t ordinal = 0;
			const bool known = surface->Material.IsValid() &&
							   ecs::EnumTable::OrdinalOf(MaterialEnum(), surface->Material, ordinal);
			*static_cast<core::Name *>(out) = known ? surface->Material : core::Name(ROBLOX_MATERIALS[0]);
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const core::Name wanted = *static_cast<const core::Name *>(value);
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(MaterialEnum(), wanted, ordinal)) return false;
			Surface *surface = store.GetMutable<Surface>(instance);
			if (surface == nullptr) return false;
			surface->Material = wanted;
			return true;
		};

		return property;
	}

	// `BasePart.SurfaceName`: a surface a game named itself, such as a row
	// `PhysicsService:SetSurface` made. The same field `Material` writes, so
	// each replaces the other, and empty while that field holds one of the
	// enum's names.
	PropertyDescriptor SurfaceNameProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("SurfaceName");
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Surface>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Surface *surface = store.Get<Surface>(instance);
			if (surface == nullptr) return false;
			size_t ordinal = 0;
			const bool listed = surface->Material.IsValid() &&
								ecs::EnumTable::OrdinalOf(MaterialEnum(), surface->Material, ordinal);
			*static_cast<core::Name *>(out) = listed ? core::Name{} : surface->Material;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const core::Name wanted = *static_cast<const core::Name *>(value);
			if (wanted.IsValid() && wanted.Text().size() > MAXIMUM_COLLISION_GROUP_NAME) return false;
			Surface *surface = store.GetMutable<Surface>(instance);
			if (surface == nullptr) return false;
			size_t ordinal = 0;
			// Emptied, it leaves what `Material` wrote alone.
			const bool named = wanted.IsValid() && !wanted.Text().empty();
			if (!named && surface->Material.IsValid() &&
				ecs::EnumTable::OrdinalOf(MaterialEnum(), surface->Material, ordinal))
				return true;
			surface->Material = named ? wanted : core::Name{};
			return true;
		};

		return property;
	}

	// `BasePart.CollisionGeometry`: which baked shape the collider names.
	//
	// **A name, and the same name a `Visual::Mesh` is.** Whoever loads
	// content bakes a hull or a triangle soup into `scene::CollisionShapes`
	// under a name, and this is how a part says which one it is. Unread for
	// the three shapes an extent describes.
	//
	// **Generated rather than hand-written would have been enough** -
	// `Collider::Geometry` is a plain `core::Name` field - except that a
	// generated property is named after the field, and `Geometry` on a
	// `BasePart` reads as the thing it is drawn as. The one-word difference
	// is worth the twenty lines.
	//
	// @since v0.17
	PropertyDescriptor CollisionGeometryProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("CollisionGeometry");
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Collider>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Collider *collider = store.Get<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) = collider->Geometry;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Collider *collider = store.GetMutable<Collider>(instance);
			if (collider == nullptr) {
				return false;
			}

			// **Any name is accepted, including one nothing has baked.** A
			// scene is authored before its content finishes streaming and a
			// setter that refused an unresolved name would make the order
			// the two arrive in load-bearing. The part collides as its bound
			// until the shape appears.
			collider->Geometry = *static_cast<const core::Name *>(value);
			return true;
		};

		return property;
	}

	PropertyDescriptor LightFaceProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Face");
		property.Type = PropertyType::Enum;
		property.EnumName = NormalIdEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Light>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Light *bulb = store.Get<Light>(instance);
			if (bulb == nullptr) {
				return false;
			}
			*static_cast<core::Name *>(out) =
				ecs::EnumTable::MemberAt(NormalIdEnum(), static_cast<size_t>(bulb->Face));
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Light *bulb = store.GetMutable<Light>(instance);
			if (bulb == nullptr) {
				return false;
			}

			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					NormalIdEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}

			bulb->Face = static_cast<NormalId>(ordinal);
			return true;
		};

		return property;
	}

	// Whether the world found something under the character's feet.
	//
	// Read-only, for the reason the declaration site gives.
	PropertyDescriptor GroundedProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Grounded");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});

		// **Nothing, because nothing is written.** `Writes` reaches the
		// binding manifest, so a read-only property naming a component was
		// telling every script author that setting it moves storage it
		// cannot even be given a value for.
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			*static_cast<bool *>(out) = humanoid->Grounded;
			return true;
		};

		return property;
	}

	// A read-only `Vector3` the step commits on the humanoid: `GroundNormal`,
	// `ExternalVelocity`. Written by the step and by impulses, never by a
	// script property write.
	PropertyDescriptor HumanoidCommittedVector(std::string_view name, core::Vector3 Humanoid::*field) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		if (field == &Humanoid::GroundNormal) {
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Humanoid *humanoid = store.Get<Humanoid>(instance);
				if (humanoid == nullptr) return false;
				*static_cast<core::Vector3 *>(out) = humanoid->GroundNormal;
				return true;
			};
		} else {
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Humanoid *humanoid = store.Get<Humanoid>(instance);
				if (humanoid == nullptr) return false;
				*static_cast<core::Vector3 *>(out) = humanoid->ExternalVelocity;
				return true;
			};
		}
		return property;
	}

	// `Humanoid.MoveDirection`: the direction the last step walked.
	//
	// Read-only, which is Roblox's: it is what the step committed, and a write
	// would be overwritten by the next one. A script steers with
	// `Humanoid:Move` or a `CharacterService` lease.
	PropertyDescriptor MoveDirectionProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("MoveDirection");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			*static_cast<core::Vector3 *>(out) = humanoid->MoveDirection;
			return true;
		};
		return property;
	}

	// `Humanoid.HipHeight` and `Humanoid.PlatformStand`: fields the authority
	// writes. On a replica a script may set them on its own active character,
	// which sends the edit with its moves (`SetLocalHipHeight`), and on a rig it
	// made itself.
	//@{
	PropertyDescriptor HipHeightProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("HipHeight");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Field;
		property.ReplicaLocalWrite = true;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (!store.Has<Humanoid>(instance)) return false;
			*static_cast<float *>(out) = HipHeightOf(store, instance);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const float asked = *static_cast<const float *>(value);
			if (!store.Has<Humanoid>(instance) || std::isnan(asked)) return false;
			const float height = std::clamp(asked, 0.0f, MAXIMUM_HIP_HEIGHT);
			if (store.AdoptOnly() && !ecs::Store::IsPredicted(instance))
				return SetLocalHipHeight(store, instance, height);
			store.GetMutableImmediate<Humanoid>(instance)->HipHeight = height;
			return true;
		};
		return property;
	}

	PropertyDescriptor PlatformStandProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("PlatformStand");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Structural;
		property.ReplicaLocalWrite = true;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (!store.Has<Humanoid>(instance)) return false;
			*static_cast<bool *>(out) = PlatformStandOf(store, instance);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			if (!store.Has<Humanoid>(instance)) return false;
			const bool standing = *static_cast<const bool *>(value);
			if (store.AdoptOnly() && !ecs::Store::IsPredicted(instance))
				return SetLocalPlatformStand(store, instance, standing);
			return SetPlatformStand(store, instance, standing);
		};
		return property;
	}
	//@}

	// `Humanoid.Jump`: whether a jump is latched for the next step.
	//
	// On the local player's active character in a world with a `LocalPlayer`
	// (a client), it is the client's own jump request: `true` holds and latches
	// one in `LocalMoveIntent`, `false` releases the hold, and the host sends or
	// applies it. A replica accepts that write and refuses any other.
	//
	// Anywhere else, writing `true` latches one through the script lease
	// `Humanoid:Move` uses, taken implicitly when no other driver holds the
	// humanoid, and keeps the move already asked for. Writing `false` drops a
	// latched jump under that lease. A write while another driver holds it
	// changes nothing, which is not an error: the driver decides. Structural,
	// because the first write adds the intent row.
	PropertyDescriptor JumpProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Jump");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Structural;
		property.ReplicaLocalWrite = true;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CharacterIntent>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (!store.Has<Humanoid>(instance)) {
				return false;
			}
			if (instance == LocalActiveHumanoid(store)) {
				const auto *local = store.Resource<LocalMoveIntent>();
				*static_cast<bool *>(out) = local != nullptr && (local->JumpHeld || local->JumpPending);
				return true;
			}
			*static_cast<bool *>(out) = CommandOf(store, instance).Jump;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			if (!store.Has<Humanoid>(instance)) {
				return false;
			}
			const bool jump = *static_cast<const bool *>(value);
			if (instance == LocalActiveHumanoid(store)) {
				return SetLocalJump(store, jump);
			}
			if (store.AdoptOnly()) {
				return false;
			}
			const uint32_t lease = ImplicitScriptDriver(store, instance);
			if (lease == 0) {
				return true;
			}
			CharacterIntent *intent = store.GetMutable<CharacterIntent>(instance);
			if (jump) {
				return WriteIntent(
					store, instance, lease, intent->MoveDirection, true, intent->FacingDirection
				);
			}
			intent->Jump = false;
			return true;
		};
		return property;
	}

	// `Humanoid.SimulationTier`: the tier `character.tier` gave the character
	// ("Full", "Reduced", "Coarse" or "Dormant"). Read-only; a humanoid with no
	// tier row (a replica, or one not yet ticked) reads "Full".
	PropertyDescriptor SimulationTierProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("SimulationTier");
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Computed;
		property.Writable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<CharacterFidelity>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (!store.Has<Humanoid>(instance)) return false;
			const CharacterFidelity *fidelity = store.Get<CharacterFidelity>(instance);
			*static_cast<core::Name *>(out) =
				core::Name(DescribeTier(fidelity != nullptr ? fidelity->Tier : SimulationTier::Full));
			return true;
		};
		return property;
	}

	// How much life is left, clamped into the range the humanoid allows.
	//
	// **Written rather than a `ClampedProperty`, because the ceiling is
	// another field.** `ClampedProperty` bakes its bounds in as template
	// arguments - that is what keeps its setter captureless - and the bound
	// here is `MaxHealth`, which a game sets. So the conversion is written,
	// which is what `PropertyKind::Computed` is for.
	//
	// **Writable, and the authority question is not this descriptor's to
	// answer.** `Store::SetProperty` refuses every write in a replica, so a
	// client script asking for more health is told so by name; declaring this
	// read-only instead would also stop the *server* script that wants to kill
	// somebody, which is the ordinary way a game does it.
	PropertyDescriptor HealthProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Health");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			*static_cast<float *>(out) = humanoid->Health;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Humanoid *humanoid = store.GetMutableImmediate<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}

			// Clamped rather than refused, which is `ClampedProperty`'s own
			// argument: a health bar driven off a falling number overshoots
			// at the bottom, and refusing the write would leave a character
			// alive on the frame the game meant to kill them.
			humanoid->Health = *static_cast<const float *>(value);
			ClampHealth(*humanoid);
			return true;
		};

		return property;
	}

	// The ceiling, which takes the current health down with it.
	//
	// **The engine's own reader for `MaxHealth`, and the reason it is not a
	// plain clamped field.** A property nothing in the engine consults is the
	// objection `docs/DEFERRED.md` D00119 held a whole class back for - so the
	// ceiling means something here rather than only in whatever bar a game
	// draws: `Health` clamps against it, and lowering it below the current
	// health pulls that down too. Roblox does the same, and the alternative
	// leaves a humanoid reporting more life than it is allowed to have with
	// nothing able to say which of the two numbers is wrong.
	PropertyDescriptor MaxHealthProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("MaxHealth");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Humanoid>()});
		property.Writes = property.Reads;

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Humanoid *humanoid = store.Get<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}
			*static_cast<float *>(out) = humanoid->MaxHealth;
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Humanoid *humanoid = store.GetMutableImmediate<Humanoid>(instance);
			if (humanoid == nullptr) {
				return false;
			}

			// **A zero ceiling is a dead character rather than a refusal**,
			// which follows from the clamp below rather than being a second
			// rule: `MaxHealth = 0` is how Roblox spells "cannot be alive",
			// and `IsDead` reads the health it produces.
			humanoid->MaxHealth = *static_cast<const float *>(value);
			ClampHealth(*humanoid);
			return true;
		};

		return property;
	}

	// Read-only mesh metadata; zero means the catalogue has no entry.
	PropertyDescriptor TrianglesCountProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("TrianglesCount");

		property.Type = PropertyType::Int32;
		property.Size = sizeof(int32_t);
		property.Kind = PropertyKind::Computed;

		property.Writable = false;

		// Visual is the dependency for change notifications.
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Visual>()});

		// **Nothing, because nothing is written.** `Writes` reaches the
		// binding manifest, so a read-only property naming a component was
		// telling every script author that setting it moves storage it
		// cannot even be given a value for.
		property.Writes = &ecs::ComponentSet::Intern({});

		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Visual *visual = store.Get<Visual>(instance);
			if (visual == nullptr) {
				return false;
			}

			// Do not create the catalogue from a getter.
			*static_cast<int32_t *>(out) = static_cast<int32_t>(TrianglesOf(store, visual->Mesh));
			return true;
		};

		return property;
	}

}
