// See `engine/scene/deform/Cloth.hpp`.

#include "../PropertyTags.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <array>
#include <string_view>
#include <type_traits>

namespace engine::scene {

	namespace {
		// An enum-valued field, read and written as its member name.
		template <class Component, auto Member, const core::Name &(*EnumName)()>
		ecs::PropertyDescriptor EnumField(std::string_view name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = EnumName();
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) return false;
				*static_cast<core::Name *>(out) = ecs::EnumTable::MemberAt(EnumName(), size_t(component->*Member));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Component *component = store.GetMutable<Component>(instance);
				if (component == nullptr) return false;
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(EnumName(), *static_cast<const core::Name *>(value), ordinal)) return false;
				using Field = std::remove_cvref_t<decltype(component->*Member)>;
				component->*Member = static_cast<Field>(ordinal);
				return true;
			};
			return property;
		}
	}

	const core::Name &ClothEdgeEnum() {
		static const core::Name name("ClothEdge");
		return name;
	}

	const core::Name &ClothAnchorRegionEnum() {
		static const core::Name name("ClothAnchorRegion");
		return name;
	}

	ecs::ClassId ClothGroupClass() {
		return ecs::Classes::Find(core::Name("ClothGroup"));
	}

	ecs::ClassId ClothLatticeClass() {
		return ecs::Classes::Find(core::Name("ClothLattice"));
	}

	ecs::ClassId ClothSeamClass() {
		return ecs::Classes::Find(core::Name("ClothSeam"));
	}

	ecs::ClassId ClothAnchorClass() {
		return ecs::Classes::Find(core::Name("ClothAnchor"));
	}

	void RegisterClothComponents() {
		// Every field is a value or an entity and each struct pads itself, so
		// the object representation is the format.
		ecs::Components::Register<ClothGroup>("scene.ClothGroup");
		ecs::Components::Register<ClothLattice>("scene.ClothLattice");
		ecs::Components::Register<ClothSeam>("scene.ClothSeam");
		ecs::Components::Register<ClothAnchor>("scene.ClothAnchor");
	}

	void RegisterClothClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(ClothEdgeEnum().Text(), std::array<std::string_view, 4>{"Bottom", "Top", "Left", "Right"});
		ecs::EnumTable::Register(
			ClothAnchorRegionEnum().Text(), std::array<std::string_view, 4>{"Point", "Edge", "Corner", "All"}
		);

		const ecs::ClassId group = ecs::Classes::Register("ClothGroup", instance, std::array{ecs::Components::Of<ClothGroup>()});
		ecs::Classes::Property<&ClothGroup::Gravity>(group, "Gravity");
		ecs::Classes::Property<&ClothGroup::Wind>(group, "Wind");
		ecs::Classes::ClampedProperty<&ClothGroup::WindDrag, 0.0f, 100.0f>(group, "WindDrag");
		ecs::Classes::ClampedProperty<&ClothGroup::Damping, 0.0f, 1.0f>(group, "Damping");
		ecs::Classes::ClampedProperty<&ClothGroup::Thickness, 0.0f, 10.0f>(group, "Thickness");
		ecs::Classes::ClampedProperty<&ClothGroup::Friction, 0.0f, 1.0f>(group, "Friction");
		ecs::Classes::Property<&ClothGroup::Substeps>(group, "Substeps");
		ecs::Classes::Property<&ClothGroup::Iterations>(group, "Iterations");
		ecs::Classes::Property<&ClothGroup::Enabled>(group, "Enabled");
		ecs::Classes::Property<&ClothGroup::SelfCollision>(group, "SelfCollision");
		ecs::Classes::Property<&ClothGroup::CollideWithParts>(group, "CollideWithParts");
		TagDeclaredProperties(group, core::Name("Physics"));

		// Drawn like a part (the renderer's drawable rows plus its own
		// EditableMesh) and never simulated like one: no RigidBody, no Collider.
		const std::array latticeComponents{
			ecs::Components::Of<ClothLattice>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<PreviousTransform>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<SurfaceAppearance>(),
			ecs::Components::Of<Tags>(),
			ecs::Components::Of<LocalTransparency>(),
			ecs::Components::Of<EditableMesh>(),
		};
		const ecs::ClassId lattice = ecs::Classes::Register("ClothLattice", instance, latticeComponents);
		ecs::Classes::Property<&ClothLattice::Origin>(lattice, "CFrame");
		ecs::Classes::ClampedProperty<&ClothLattice::Width, 0.01f, 10000.0f>(lattice, "Width");
		ecs::Classes::ClampedProperty<&ClothLattice::Height, 0.01f, 10000.0f>(lattice, "Height");
		ecs::Classes::Property<&ClothLattice::Columns>(lattice, "Columns");
		ecs::Classes::Property<&ClothLattice::Rows>(lattice, "Rows");
		ecs::Classes::ClampedProperty<&ClothLattice::Mass, 0.001f, 100000.0f>(lattice, "Mass");
		ecs::Classes::ClampedProperty<&ClothLattice::Elasticity, 0.0f, 1.0f>(lattice, "Elasticity");
		ecs::Classes::ClampedProperty<&ClothLattice::Rigidity, 0.0f, 1.0f>(lattice, "Rigidity");
		ecs::Classes::ClampedProperty<&ClothLattice::TearStretch, 0.0f, 100.0f>(lattice, "TearStretch");
		ecs::Classes::Property<&Visual::Tint>(lattice, "Color");
		ecs::Classes::ClampedProperty<&Visual::Transparency, 0.0f, 1.0f>(lattice, "Transparency");
		TagDeclaredProperties(lattice, core::Name("Physics"));
		TagProperty(lattice, "Color", "Appearance");
		TagProperty(lattice, "Transparency", "Appearance");

		const ecs::ClassId seam = ecs::Classes::Register("ClothSeam", instance, std::array{ecs::Components::Of<ClothSeam>()});
		ecs::Classes::Property<&ClothSeam::LatticeA>(seam, "LatticeA");
		ecs::Classes::Property<&ClothSeam::LatticeB>(seam, "LatticeB");
		ecs::Classes::Computed(seam, EnumField<ClothSeam, &ClothSeam::EdgeA, ClothEdgeEnum>("EdgeA"));
		ecs::Classes::Computed(seam, EnumField<ClothSeam, &ClothSeam::EdgeB, ClothEdgeEnum>("EdgeB"));
		ecs::Classes::Property<&ClothSeam::Reversed>(seam, "Reversed");
		ecs::Classes::Property<&ClothSeam::CloseGap>(seam, "CloseGap");
		ecs::Classes::ClampedProperty<&ClothSeam::Elasticity, 0.0f, 1.0f>(seam, "Elasticity");
		TagDeclaredProperties(seam, core::Name("Physics"));

		const ecs::ClassId anchor = ecs::Classes::Register("ClothAnchor", instance, std::array{ecs::Components::Of<ClothAnchor>()});
		ecs::Classes::Property<&ClothAnchor::Target>(anchor, "Target");
		ecs::Classes::Computed(
			anchor, EnumField<ClothAnchor, &ClothAnchor::Region, ClothAnchorRegionEnum>("Region")
		);
		ecs::Classes::Computed(anchor, EnumField<ClothAnchor, &ClothAnchor::Edge, ClothEdgeEnum>("Edge"));
		ecs::Classes::Property<&ClothAnchor::Column>(anchor, "Column");
		ecs::Classes::Property<&ClothAnchor::Row>(anchor, "Row");
		ecs::Classes::ClampedProperty<&ClothAnchor::Strength, 0.0f, 1.0f>(anchor, "Strength");
		ecs::Classes::Property<&ClothAnchor::Enabled>(anchor, "Enabled");
		TagDeclaredProperties(anchor, core::Name("Physics"));
	}
}
