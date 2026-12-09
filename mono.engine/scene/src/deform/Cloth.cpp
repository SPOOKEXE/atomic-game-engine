// See `engine/scene/deform/Cloth.hpp`.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <array>
#include <string_view>
#include <type_traits>

namespace engine::scene {

	const core::Name &ClothEdgeEnum() {
		static const core::Name name("ClothEdge");
		return name;
	}

	const core::Name &ClothAnchorRegionEnum() {
		static const core::Name name("ClothAnchorRegion");
		return name;
	}

	const core::Name &ClothCollisionModeEnum() {
		static const core::Name name("ClothCollisionMode");
		return name;
	}

	const core::Name &ClothStretchModeEnum() {
		static const core::Name name("ClothStretchMode");
		return name;
	}

	const core::Name &ClothUVModeEnum() {
		static const core::Name name("ClothUVMode");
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

	void RegisterClothTuningComponents() {
		// Seven floats, two enums, a flag and a named spare byte: no padding.
		static_assert(sizeof(ClothLatticeTuning) == 32);
		ecs::Components::Register<ClothLatticeTuning>("scene.ClothLatticeTuning");
	}

	void RegisterClothClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(
			ClothEdgeEnum().Text(), std::array<std::string_view, 4>{"Bottom", "Top", "Left", "Right"}
		);
		ecs::EnumTable::Register(
			ClothAnchorRegionEnum().Text(), std::array<std::string_view, 4>{"Point", "Edge", "Corner", "All"}
		);
		ecs::EnumTable::Register(
			ClothCollisionModeEnum().Text(), std::array<std::string_view, 2>{"Point", "Edge"}
		);
		ecs::EnumTable::Register(
			ClothStretchModeEnum().Text(), std::array<std::string_view, 2>{"Fixed", "Spring"}
		);
		ecs::EnumTable::Register(
			ClothUVModeEnum().Text(), std::array<std::string_view, 2>{"Rest", "Unrolled"}
		);

		const ecs::ClassId group = ecs::Classes::Register(
			"ClothGroup",
			instance,
			std::array{
				ecs::Components::Of<ClothGroup>(),
				ecs::Components::Of<DeformColliderGroup>(),
				ecs::Components::Of<DeformInertia>()
			}
		);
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
		ecs::Classes::Computed(
			group,
			deform_detail::EnumField<ClothGroup, &ClothGroup::CollisionMode, ClothCollisionModeEnum>(
				"CollisionMode"
			)
		);
		ecs::Classes::Property<&ClothGroup::ShowParticles>(group, "ShowParticles");
		RegisterColliderGroupProperty(group);
		RegisterInertiaProperties(group);
		TagDeclaredProperties(group, core::Name("Physics"));

		// Drawn like a part (the renderer's drawable rows plus its own
		// EditableMesh) and never simulated like one: no RigidBody, no Collider.
		const std::array latticeComponents{
			ecs::Components::Of<ClothLattice>(),
			ecs::Components::Of<ClothLatticeTuning>(),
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
		ecs::Classes::Computed(
			lattice,
			deform_detail::
				EnumField<ClothLatticeTuning, &ClothLatticeTuning::StretchMode, ClothStretchModeEnum>(
					"StretchMode"
				)
		);
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::CellWidth, 0.0f, 10000.0f>(lattice, "CellWidth");
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::CellHeight, 0.0f, 10000.0f>(lattice, "CellHeight");
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::StretchStrength, 0.01f, 100000.0f>(
			lattice, "StretchStrength"
		);
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::ShearStrength, 0.0f, 10.0f>(
			lattice, "ShearStrength"
		);
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::BendStrength, 0.0f, 10.0f>(
			lattice, "BendStrength"
		);
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::SpringDamping, 0.0f, 1000.0f>(
			lattice, "SpringDamping"
		);
		ecs::Classes::Property<&ClothLatticeTuning::CollideParticles>(lattice, "CollideParticles");
		ecs::Classes::Computed(
			lattice,
			deform_detail::EnumField<ClothLatticeTuning, &ClothLatticeTuning::UVMode, ClothUVModeEnum>(
				"UVMode"
			)
		);
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::TextureScale, 0.01f, 10000.0f>(
			lattice, "TextureScale"
		);
		ecs::Classes::Property<&Visual::Tint>(lattice, "Color");
		ecs::Classes::ClampedProperty<&Visual::Transparency, 0.0f, 1.0f>(lattice, "Transparency");
		// A MeshPart's maps under a MeshPart's names, so an image, an
		// ImageGraph output or a material's maps texture a lattice the same way.
		ecs::Classes::Property<&SurfaceAppearance::ColourMap>(lattice, "TextureID");
		ecs::Classes::Property<&SurfaceAppearance::NormalMap>(lattice, "NormalMap");
		ecs::Classes::Property<&SurfaceAppearance::RoughnessMap>(lattice, "RoughnessMap");
		ecs::Classes::Property<&SurfaceAppearance::MetalnessMap>(lattice, "MetalnessMap");
		ecs::Classes::Property<&SurfaceAppearance::EmissiveMap>(lattice, "EmissiveMap");
		ecs::Classes::ClampedProperty<&SurfaceAppearance::EmissiveStrength, 0.0f, 16.0f>(
			lattice, "EmissiveStrength"
		);
		TagDeclaredProperties(lattice, core::Name("Physics"));
		for (const std::string_view property :
			 {"Color",
			  "Transparency",
			  "UVMode",
			  "TextureScale",
			  "TextureID",
			  "NormalMap",
			  "RoughnessMap",
			  "MetalnessMap",
			  "EmissiveMap",
			  "EmissiveStrength"})
			TagProperty(lattice, property, "Appearance");

		const ecs::ClassId seam =
			ecs::Classes::Register("ClothSeam", instance, std::array{ecs::Components::Of<ClothSeam>()});
		ecs::Classes::Property<&ClothSeam::LatticeA>(seam, "LatticeA");
		ecs::Classes::Property<&ClothSeam::LatticeB>(seam, "LatticeB");
		ecs::Classes::Computed(
			seam, deform_detail::EnumField<ClothSeam, &ClothSeam::EdgeA, ClothEdgeEnum>("EdgeA")
		);
		ecs::Classes::Computed(
			seam, deform_detail::EnumField<ClothSeam, &ClothSeam::EdgeB, ClothEdgeEnum>("EdgeB")
		);
		ecs::Classes::Property<&ClothSeam::Reversed>(seam, "Reversed");
		ecs::Classes::Property<&ClothSeam::CloseGap>(seam, "CloseGap");
		ecs::Classes::ClampedProperty<&ClothSeam::Elasticity, 0.0f, 1.0f>(seam, "Elasticity");
		TagDeclaredProperties(seam, core::Name("Physics"));

		const ecs::ClassId anchor =
			ecs::Classes::Register("ClothAnchor", instance, std::array{ecs::Components::Of<ClothAnchor>()});
		ecs::Classes::Property<&ClothAnchor::Target>(anchor, "Target");
		ecs::Classes::Computed(
			anchor,
			deform_detail::EnumField<ClothAnchor, &ClothAnchor::Region, ClothAnchorRegionEnum>("Region")
		);
		ecs::Classes::Computed(
			anchor, deform_detail::EnumField<ClothAnchor, &ClothAnchor::Edge, ClothEdgeEnum>("Edge")
		);
		ecs::Classes::Property<&ClothAnchor::Column>(anchor, "Column");
		ecs::Classes::Property<&ClothAnchor::Row>(anchor, "Row");
		ecs::Classes::ClampedProperty<&ClothAnchor::Strength, 0.0f, 1.0f>(anchor, "Strength");
		ecs::Classes::Property<&ClothAnchor::Enabled>(anchor, "Enabled");
		TagDeclaredProperties(anchor, core::Name("Physics"));
	}
}
