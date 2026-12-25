// See `engine/scene/deform/Cloth.hpp`.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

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

	const core::Name &ClothSolverEnum() {
		static const core::Name name("ClothSolver");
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

	const core::Name &ClothFabricEnum() {
		static const core::Name name("ClothFabric");
		return name;
	}

	ClothMaterial ClothMaterialOf(const ClothLattice &lattice, const ClothLatticeTuning &tuning) {
		using enum ClothStretchMode;
		// Each row's readings on the weight ladder are in cloth-remake.md's
		// S20 record. Net is ClothBench's catch net at Bounciness 0 (D13);
		// Canvas tears between the ladder's 8 and 16 kg balls.
		switch (tuning.Fabric) {
		case ClothFabric::RubberMat:
			return {Spring, 1.0f, 0.2f, 20.0f, 0.0f, 3.0f, 1.0f};
		case ClothFabric::Net:
			return {Fixed, 0.15f, 0.02f, 10.0f, 0.0f, 0.0f, 0.0f};
		case ClothFabric::Canvas:
			return {Spring, 0.05f, 0.2f, 120.0f, 1.75f, 0.0f, 0.25f};
		case ClothFabric::Silk:
			return {Fixed, 0.02f, 0.0f, 10.0f, 0.0f, 0.0f, -1.0f};
		case ClothFabric::Custom:
			break;
		}
		return {
			tuning.StretchMode,
			lattice.Elasticity,
			lattice.Rigidity,
			tuning.StretchStrength,
			lattice.TearStretch,
			tuning.MaxStretch,
			-1.0f
		};
	}

	ecs::ClassId ClothGroupClass() {
		return ecs::Classes::Find(core::Name("ClothGroup"));
	}

	ecs::ClassId ClothLatticeClass() {
		return ecs::Classes::Find(core::Name("ClothLattice"));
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
		// Eight floats, three enums and a flag: no padding.
		static_assert(sizeof(ClothLatticeTuning) == 36);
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
		ecs::EnumTable::Register(ClothSolverEnum().Text(), std::array<std::string_view, 2>{"XPBD", "VBD"});
		ecs::EnumTable::Register(
			ClothStretchModeEnum().Text(), std::array<std::string_view, 2>{"Fixed", "Spring"}
		);
		ecs::EnumTable::Register(
			ClothUVModeEnum().Text(), std::array<std::string_view, 2>{"Rest", "Unrolled"}
		);
		ecs::EnumTable::Register(
			ClothFabricEnum().Text(),
			std::array<std::string_view, 5>{"Custom", "RubberMat", "Net", "Canvas", "Silk"}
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
		ecs::Classes::ClampedProperty<&ClothGroup::Bounciness, -1.0f, 1.0f>(group, "Bounciness");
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
		ecs::Classes::Computed(
			group, deform_detail::EnumField<ClothGroup, &ClothGroup::Solver, ClothSolverEnum>("Solver")
		);
		ecs::Classes::Property<&ClothGroup::ShowParticles>(group, "ShowParticles");
		ecs::Classes::Property<&ClothGroup::PushParts>(group, "PushParts");
		ecs::Classes::Property<&ClothGroup::ShowStress>(group, "ShowStress");
		RegisterColliderGroupProperty(group);
		RegisterInertiaProperties(group);
		TagDeclaredProperties(group, core::Name("Physics"));

		constexpr ecs::PropertyDoc GROUP_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Wind", "Air velocity, in metres per second, that WindDrag carries the cloth toward."},
			{"WindDrag", "How strongly cloth is carried toward the wind's speed, per second."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Bounciness",
			 "Share of its speed a ball thrown into the cloth at 15 metres per second comes back with, 0 "
			 "to 1, by measured tables. With a Fixed lattice it replaces Damping, which reaches about 0.03 "
			 "to 0.17 under XPBD and 0.08 to 0.27 under VBD at 60 ticks a second, 0.03 to 0.15 and 0.08 "
			 "to 0.22 at 30. Under XPBD a group of only Spring lattices that pushes parts gives a part "
			 "back at most this share of the speed it came in at, from 0 up to the sheet's own rebound "
			 "(about 0.84). On Spring lattices under VBD it damps each link's stretching, reaching about "
			 "0.50 to 0.71, and VBD then takes 1.5 times the Substeps; it goes no lower, since a deader "
			 "Spring cloth throws cups off it under VBD. A value past those ends is held to them; low "
			 "values slow every motion of a Fixed cloth. Below 0, unset: Damping is used as typed, links "
			 "are not damped and a Spring sheet gives back what its springs do."},
			{"Thickness", "Distance kept from parts and, with SelfCollision, from itself, in metres."},
			{"Friction", "Friction against what the cloth touches, 0 to 1."},
			{"Substeps", "Solver substeps each 1/60 s, 1 to 64, whatever the tick rate."},
			{"Iterations", "Constraint solver passes per substep."},
			{"Enabled", "Whether the lattices under this group are simulated."},
			{"SelfCollision", "Keep the cloth from passing through itself."},
			{"CollideWithParts", "Push cloth out of the parts its lattices pass through."},
			{"CollisionMode",
			 "Test parts against each particle (Point) or also each link (Edge), so thin bars cannot slip "
			 "through."},
			{"ShowParticles",
			 "Draw every particle as a sphere of Thickness: white free, red pinned, yellow touching."},
			{"Solver",
			 "How each substep is solved: XPBD, cheap, or VBD, which barely stretches, holds by friction "
			 "and with SelfCollision keeps faces and edges apart, at several times the cost."},
			{"Solver",
			 "How each substep is solved: XPBD, cheap, or VBD, which barely stretches, holds by friction "
			 "and with SelfCollision keeps faces and edges apart, at several times the cost."},
			{"PushParts",
			 "Push back the unanchored parts it meets with the momentum their contacts give it, so bricks "
			 "heaped on a sheet rest on it and sag it."},
			{"ShowStress",
			 "Tint each vertex by how far its most stretched link is past its rest: white at rest and under, "
			 "red, the pinned colour of ShowParticles, at the TearStretch the group tears by, or when none "
			 "tears at the lattice's MaxStretch, or else at twice its rest, and past it."},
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
		ecs::Classes::ClampedProperty<&ClothLatticeTuning::MaxStretch, 0.0f, 100.0f>(lattice, "MaxStretch");
		ecs::Classes::Computed(
			lattice,
			deform_detail::EnumField<ClothLatticeTuning, &ClothLatticeTuning::Fabric, ClothFabricEnum>(
				"Fabric"
			)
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
		ecs::Classes::ClampedProperty<&SurfaceAppearance::EmissiveStrength, 0.0f, 16.0f>(
			lattice, "EmissiveStrength"
		);
		ecs::Classes::Computed(lattice, MaterialInstanceProperty());
		TagDeclaredProperties(lattice, core::Name("Physics"));
		for (const std::string_view property :
			 {"Color", "Transparency", "UVMode", "TextureScale", "EmissiveStrength", "MaterialInstance"})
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
			{"StretchMode",
			 "Fixed holds every link at its cell length; Spring lets links stretch and shrink like springs."},
			{"CellWidth",
			 "Rest length of the links between columns, in metres; 0 takes Width over the gaps between "
			 "Columns."},
			{"CellHeight",
			 "Rest length of the links between rows, in metres; 0 takes Height over the gaps between Rows."},
			{"StretchStrength",
			 "Spring: a sheet hung by one edge lengthens by about 1 / StretchStrength under its own weight, "
			 "at any size or resolution."},
			{"ShearStrength", "Spring: strength of the cell diagonals as a share of StretchStrength."},
			{"BendStrength", "Spring: strength of the bend links as a share of StretchStrength."},
			{"SpringDamping",
			 "Spring: how fast a stretching or shrinking spring loses that speed, per second; 0 leaves it to "
			 "the group's Damping."},
			{"MaxStretch",
			 "Spring: above 1, the stretch its links stiffen toward, so a heavy load is stopped short of it "
			 "and given back what it put in; 0 for none, and a Spring lattice then stretches as far as its "
			 "load takes it. Past half way there its links are about 34 times as stiff."},
			{"Fabric",
			 "What the cloth is made of. Custom steps by this lattice's own settings. A fabric steps by its "
			 "own StretchMode, Elasticity, Rigidity, StretchStrength, TearStretch and MaxStretch in their "
			 "place, leaving them as typed, and gives its group a Bounciness while the group's own is unset. "
			 "RubberMat: Spring, StretchStrength 20, never tears, MaxStretch 3, Bounciness 1. Net: the catch "
			 "net, Fixed, Elasticity 0.15, Rigidity 0.02, never tears, Bounciness 0. Canvas: Spring, "
			 "StretchStrength 120, tears at 1.75, Bounciness 0.25. Silk: Fixed, Elasticity 0.02, Rigidity 0, "
			 "never tears. A Fixed fabric stops at its stretch limit, which takes most of what a hit puts in "
			 "(StretchLimit); only a MaxStretch gives it back."},
			{"CollideParticles",
			 "Whether parts push this lattice's particles out; off lets it pass through them."},
			{"UVMode",
			 "Rest keeps each particle's grid UV so the image stretches with the cloth; Unrolled maps it by "
			 "where the particle lies along the sheet, so the image keeps its size as the cloth grows."},
			{"TextureScale", "Metres of cloth one image repeat covers with UVMode Unrolled."},
			{"EmissiveStrength", "How brightly the Material's EmissiveMap glows, 0 to 16."},
			{"MaterialInstance", "The Material the cloth is drawn with; empty uses a Material child."},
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
		// The object representation, as without a codec. Naming its size is what lets
		// replication stage a change: a full strand is larger than a delta message.
		ecs::Components::Register<ClothStrand>(
			"scene.ClothStrand",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				writer.WriteRaw(source, sizeof(ClothStrand) * count);
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				reader.ReadRaw(destination, sizeof(ClothStrand) * count);
			},
			uint32_t{sizeof(ClothStrand)}
		);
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

		// Strands under one parent are one solve: the air, damping, collision
		// and inertia settings are read from the first of them.
		constexpr ecs::PropertyDoc STRAND_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration on every point, in metres per second squared."},
			{"Wind", "Air velocity, in metres per second, that WindDrag carries the strand toward."},
			{"WindDrag", "How strongly the strand is carried toward the wind's speed, per second."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Radius", "How thick the strand draws and how far it stays from what it meets, in metres."},
			{"Bending", "How much it resists folding, 0 folds freely to 1 hardly bends."},
			{"AngleLimit",
			 "Degrees a segment may turn from its rest angle to the one before; 0 is no limit."},
			{"Mass", "The whole strand's mass, shared by its points."},
			{"TearStretch", "Stretch past which a segment tears; 0 never tears."},
			{"Held", "How many leading points follow the parent."},
			{"Sides", "Sides of the drawn tube, 3 to 8; 0 draws a ribbon facing the camera."},
			{"Enabled", "Whether the strand is simulated."},
			{"CollideWithParts", "Keep out of the parts it passes, other than its own parent."},
			{"ShowParticles",
			 "Draw every point as a sphere of Radius: white free, red held, yellow touching."},
			{"Color", "Tint of the drawn strand."},
			{"Transparency", "How see-through the strand is, 0 solid to 1 invisible."},
		};
		ecs::Classes::Document(strand, STRAND_PROPERTY_DOCS);
	}
}
