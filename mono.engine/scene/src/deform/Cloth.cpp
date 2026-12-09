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

#include <algorithm>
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

	ecs::ClassId ClothStrandClass() {
		return ecs::Classes::Find(core::Name("ClothStrand"));
	}

	// Values only, laid end to end, so the object representation is the format.
	static_assert(sizeof(ClothStrand) == 68 + sizeof(core::Vector3) * STRAND_CAPACITY);

	std::vector<core::Vector3> StrandPointsOf(const ecs::Store &store, ecs::Entity strand) {
		const ClothStrand *row = store.Get<ClothStrand>(strand);
		if (row == nullptr) return {};
		const size_t count = std::min<size_t>(row->Count, STRAND_CAPACITY);
		return std::vector<core::Vector3>(row->Points, row->Points + count);
	}

	bool SetStrandPoints(ecs::Store &store, ecs::Entity strand, std::span<const core::Vector3> points) {
		ClothStrand *row = store.GetMutable<ClothStrand>(strand);
		if (row == nullptr || points.size() > STRAND_CAPACITY) return false;
		std::fill(std::begin(row->Points), std::end(row->Points), core::Vector3());
		std::copy(points.begin(), points.end(), row->Points);
		row->Count = uint32_t(points.size());
		return true;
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
		ecs::Classes::Property<&ClothGroup::PushParts>(group, "PushParts");
		RegisterColliderGroupProperty(group);
		RegisterInertiaProperties(group);
		TagDeclaredProperties(group, core::Name("Physics"));

		constexpr ecs::PropertyDoc GROUP_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Wind", "Air velocity, in metres per second, that WindDrag carries the cloth toward."},
			{"WindDrag", "How strongly cloth is carried toward the wind's speed, per second."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Thickness", "Distance kept from parts and, with SelfCollision, from itself, in metres."},
			{"Friction", "Friction against what the cloth touches, 0 to 1."},
			{"Substeps", "Simulation steps per frame."},
			{"Iterations", "Constraint solver passes per substep."},
			{"Enabled", "Whether the lattices under this group are simulated."},
			{"SelfCollision", "Keep the cloth from passing through itself."},
			{"CollideWithParts", "Push cloth out of the parts its lattices pass through."},
			{"CollisionMode",
			 "Test parts against each particle (Point) or also each link (Edge), so thin bars cannot slip "
			 "through."},
			{"ShowParticles",
			 "Draw every particle as a sphere of Thickness: white free, red pinned, yellow touching."},
		};
		ecs::Classes::Document(group, GROUP_PROPERTY_DOCS);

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

		constexpr ecs::PropertyDoc LATTICE_PROPERTY_DOCS[] = {
			{"CFrame",
			 "Where the lattice is built: a grid in this frame's XY plane, centred on its position."},
			{"Width", "Width of the grid along X, in metres."},
			{"Height", "Height of the grid along Y, in metres."},
			{"Columns", "Particles across the grid, clamped to 2 to 256 when built."},
			{"Rows", "Particles up the grid, clamped to 2 to 256 when built."},
			{"Mass", "Total mass, spread evenly over the particles."},
			{"Elasticity", "How much links stretch, 0 barely to 1 like elastic."},
			{"Rigidity", "How much it resists folding, 0 like silk to 1 barely folds."},
			{"TearStretch", "Stretch past which a row or column link tears; 0 never tears."},
			{"Color", "Tint of the drawn cloth."},
			{"Transparency", "How see-through the cloth is, 0 solid to 1 invisible."},
		};
		ecs::Classes::Document(lattice, LATTICE_PROPERTY_DOCS);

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

		constexpr ecs::PropertyDoc SEAM_PROPERTY_DOCS[] = {
			{"LatticeA", "The first ClothLattice joined."},
			{"LatticeB", "The second ClothLattice joined."},
			{"EdgeA", "Which edge of LatticeA is joined."},
			{"EdgeB", "Which edge of LatticeB is joined."},
			{"Reversed", "Join EdgeB end first, for edges that run opposite ways."},
			{"CloseGap", "Pull the edges together rather than keep the gap they were built with."},
			{"Elasticity", "How much the seam stretches, 0 rigid to 1 like elastic."},
		};
		ecs::Classes::Document(seam, SEAM_PROPERTY_DOCS);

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

		constexpr ecs::PropertyDoc ANCHOR_PROPERTY_DOCS[] = {
			{"Target",
			 "The part, attachment, bone or tracked vertex held to; nil holds the particles where they "
			 "were built."},
			{"Region", "What is held: one Point, an Edge, a Corner, or All particles rigidly."},
			{"Edge", "Which edge an Edge region holds, or where a Corner region starts."},
			{"Column", "Column of a Point region, clamped to the lattice when built."},
			{"Row", "Row of a Point region, clamped to the lattice when built."},
			{"Strength", "1 pins exactly; less pulls that fraction of the way each substep."},
			{"Enabled", "Whether the anchor holds its particles."},
		};
		ecs::Classes::Document(anchor, ANCHOR_PROPERTY_DOCS);
	}

	void RegisterClothStrandComponents() {
		ecs::Components::Register<ClothStrand>("scene.ClothStrand");
	}

	void RegisterClothStrandClasses(ecs::ClassId instance) {
		// Drawn like a lattice: the renderer's drawable rows and its own
		// EditableMesh, and never simulated as a part.
		const std::array components{
			ecs::Components::Of<ClothStrand>(),
			ecs::Components::Of<DeformColliderGroup>(),
			ecs::Components::Of<DeformInertia>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<PreviousTransform>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<SurfaceAppearance>(),
			ecs::Components::Of<Tags>(),
			ecs::Components::Of<LocalTransparency>(),
			ecs::Components::Of<EditableMesh>(),
		};
		const ecs::ClassId strand = ecs::Classes::Register("ClothStrand", instance, components);
		ecs::Classes::Property<&ClothStrand::Gravity>(strand, "Gravity");
		ecs::Classes::Property<&ClothStrand::Wind>(strand, "Wind");
		ecs::Classes::ClampedProperty<&ClothStrand::WindDrag, 0.0f, 100.0f>(strand, "WindDrag");
		ecs::Classes::ClampedProperty<&ClothStrand::Damping, 0.0f, 1.0f>(strand, "Damping");
		ecs::Classes::ClampedProperty<&ClothStrand::Radius, 0.001f, 10.0f>(strand, "Radius");
		ecs::Classes::ClampedProperty<&ClothStrand::Bending, 0.0f, 1.0f>(strand, "Bending");
		ecs::Classes::ClampedProperty<&ClothStrand::AngleLimit, 0.0f, 180.0f>(strand, "AngleLimit");
		ecs::Classes::ClampedProperty<&ClothStrand::Mass, 0.001f, 100000.0f>(strand, "Mass");
		ecs::Classes::ClampedProperty<&ClothStrand::TearStretch, 0.0f, 100.0f>(strand, "TearStretch");
		ecs::Classes::Property<&ClothStrand::Held>(strand, "Held");
		ecs::Classes::Property<&ClothStrand::Sides>(strand, "Sides");
		ecs::Classes::Property<&ClothStrand::Enabled>(strand, "Enabled");
		ecs::Classes::Property<&ClothStrand::CollideWithParts>(strand, "CollideWithParts");
		ecs::Classes::Property<&ClothStrand::ShowParticles>(strand, "ShowParticles");
		ecs::Classes::Property<&Visual::Tint>(strand, "Color");
		ecs::Classes::ClampedProperty<&Visual::Transparency, 0.0f, 1.0f>(strand, "Transparency");
		RegisterColliderGroupProperty(strand);
		RegisterInertiaProperties(strand);
		TagDeclaredProperties(strand, core::Name("Physics"));
		TagProperty(strand, "Color", "Appearance");
		TagProperty(strand, "Transparency", "Appearance");
	}
}
