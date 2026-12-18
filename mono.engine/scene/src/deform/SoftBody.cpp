// See `engine/scene/deform/SoftBody.hpp`.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <array>
#include <string_view>

namespace engine::scene {

	const core::Name &SoftBodyPreviewEnum() {
		static const core::Name name("SoftBodyPreview");
		return name;
	}

	ecs::ClassId SoftBodyClass() {
		return ecs::Classes::Find(core::Name("SoftBody"));
	}

	ecs::ClassId MeshSoftBodyClass() {
		return ecs::Classes::Find(core::Name("MeshSoftBody"));
	}

	ecs::ClassId MeshClothClass() {
		return ecs::Classes::Find(core::Name("MeshCloth"));
	}

	ecs::ClassId SoftTissueClass() {
		return ecs::Classes::Find(core::Name("SoftTissue"));
	}

	ecs::ClassId SoftTissueRegionClass() {
		return ecs::Classes::Find(core::Name("SoftTissueRegion"));
	}

	ecs::ClassId ClothPinClass() {
		return ecs::Classes::Find(core::Name("ClothPin"));
	}

	ecs::ClassId SoftBodyLayerClass() {
		return ecs::Classes::Find(core::Name("SoftBodyLayer"));
	}

	void RegisterSoftBodyComponents() {
		ecs::Components::Register<SoftBody>("scene.SoftBody");
		ecs::Components::Register<SoftBodyLayer>("scene.SoftBodyLayer");
		ecs::Components::Register<MeshSoftBody>("scene.MeshSoftBody");
		ecs::Components::Register<MeshCloth>("scene.MeshCloth");
		ecs::Components::Register<ClothPin>("scene.ClothPin");
		ecs::Components::Register<SoftTissue>("scene.SoftTissue");
		ecs::Components::Register<SoftTissueRegion>("scene.SoftTissueRegion");
	}

	void RegisterSoftBodyClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(
			SoftBodyPreviewEnum().Text(), std::array<std::string_view, 3>{"Deformed", "Rest", "Both"}
		);

		// Drawn like a ClothLattice: the drawable rows and its own EditableMesh,
		// never a RigidBody or Collider.
		const std::array components{
			ecs::Components::Of<SoftBody>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<PreviousTransform>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<SurfaceAppearance>(),
			ecs::Components::Of<Tags>(),
			ecs::Components::Of<LocalTransparency>(),
			ecs::Components::Of<EditableMesh>(),
		};
		const ecs::ClassId body = ecs::Classes::Register("SoftBody", instance, components);
		// Hidden for this viewer until it first draws its copy (Publish clears
		// it), so an unstepped body (edit mode) shows no default cube; the
		// user's own Transparency is left alone.
		ecs::Classes::Default<LocalTransparency>(body, LocalTransparency{1.0f});
		ecs::Classes::Property<&SoftBody::Mesh>(body, "Mesh");
		ecs::Classes::Property<&SoftBody::Gravity>(body, "Gravity");
		ecs::Classes::ClampedProperty<&SoftBody::Stiffness, 0.0f, 1.0f>(body, "Stiffness");
		ecs::Classes::ClampedProperty<&SoftBody::Pressure, 0.0f, 1.0f>(body, "Pressure");
		ecs::Classes::ClampedProperty<&SoftBody::ShapeRetention, 0.0f, 1.0f>(body, "ShapeRetention");
		ecs::Classes::ClampedProperty<&SoftBody::Damping, 0.0f, 1.0f>(body, "Damping");
		ecs::Classes::ClampedProperty<&SoftBody::Mass, 0.001f, 100000.0f>(body, "Mass");
		ecs::Classes::ClampedProperty<&SoftBody::Thickness, 0.0f, 10.0f>(body, "Thickness");
		ecs::Classes::ClampedProperty<&SoftBody::Friction, 0.0f, 1.0f>(body, "Friction");
		ecs::Classes::ClampedProperty<&SoftBody::TearStretch, 0.0f, 100.0f>(body, "TearStretch");
		ecs::Classes::Property<&SoftBody::Substeps>(body, "Substeps");
		ecs::Classes::Property<&SoftBody::Iterations>(body, "Iterations");
		ecs::Classes::Computed(
			body,
			deform_detail::EnumField<SoftBody, &SoftBody::PreviewMode, SoftBodyPreviewEnum>("PreviewMode")
		);
		ecs::Classes::Property<&SoftBody::Enabled>(body, "Enabled");
		ecs::Classes::Property<&SoftBody::CollideWithParts>(body, "CollideWithParts");
		ecs::Classes::Property<&SoftBody::DeformInPlace>(body, "DeformInPlace");
		ecs::Classes::Property<&SoftBody::KeepVolume>(body, "KeepVolume");
		ecs::Classes::Property<&SoftBody::ShowParticles>(body, "ShowParticles");
		ecs::Classes::ClampedProperty<&SoftBody::ShapeMatching, 0.0f, 1.0f>(body, "ShapeMatching");
		ecs::Classes::Property<&Visual::Tint>(body, "Color");
		ecs::Classes::ClampedProperty<&Visual::Transparency, 0.0f, 1.0f>(body, "Transparency");
		TagDeclaredProperties(body, core::Name("Physics"));
		TagProperty(body, "Color", "Appearance");
		TagProperty(body, "Transparency", "Appearance");
		TagProperty(body, "PreviewMode", "Appearance");

		constexpr ecs::PropertyDoc SOFT_BODY_PROPERTY_DOCS[] = {
			{"Mesh",
			 "The posed mesh this softens: a MeshPart, SkinnedMeshPart or part drawing an EditableMesh."},
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Stiffness", "How firmly edges hold their length, 0 jelly to 1 rigid."},
			{"Pressure", "How well it keeps its volume, 0 squashes flat to 1 full volume."},
			{"ShapeRetention", "How hard each vertex is pulled back to its place on the Mesh, 0 to 1."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Mass", "Total mass, spread evenly over the particles."},
			{"Thickness", "Collision radius of each particle, in metres."},
			{"Friction", "Friction against what it touches, 0 to 1."},
			{"TearStretch",
			 "Stretch past which a surface edge tears (1.5 is half again its length); 0 never tears."},
			{"Substeps", "Solver substeps each 1/60 s, 1 to 64, whatever the tick rate."},
			{"Iterations", "Constraint solver passes per substep."},
			{"PreviewMode", "What is drawn: the Deformed copy, the Rest mesh, or Both with a faint ghost."},
			{"Enabled", "Whether the body is simulated."},
			{"CollideWithParts", "Push particles out of parts' collision shapes."},
			{"DeformInPlace",
			 "Write the deformed shape into the Mesh's own EditableMesh instead of drawing a copy."},
			{"KeepVolume",
			 "Hold the volume with tetrahedra to a centre point; turn off for open meshes and whole bodies."},
			{"ShowParticles", "Draw every particle as a sphere of Thickness, to see what collides."},
			{"Color", "Tint of the drawn copy."},
			{"Transparency", "How see-through the drawn copy is, 0 solid to 1 invisible."},
			{"ShapeMatching",
			 "How strongly the whole body keeps its shape as one turning lump, 0 to 1, so a jelly turns as "
			 "one; 0 off."},
		};
		ecs::Classes::Document(body, SOFT_BODY_PROPERTY_DOCS);

		// Drawn like a SoftBody when it draws a copy of its parent.
		const std::array meshComponents{
			ecs::Components::Of<MeshSoftBody>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<PreviousTransform>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<SurfaceAppearance>(),
			ecs::Components::Of<Tags>(),
			ecs::Components::Of<LocalTransparency>(),
			ecs::Components::Of<EditableMesh>(),
		};
		// What these three draw is their parent's look (a copy) or nothing (in
		// place, or before they first step), never a shape of their own, so
		// their drawable starts clear rather than the renderer's default cube.
		Visual clear;
		clear.Transparency = 1.0f;
		const ecs::ClassId mesh = ecs::Classes::Register("MeshSoftBody", instance, meshComponents);
		ecs::Classes::Default<Visual>(mesh, clear);
		ecs::Classes::Property<&MeshSoftBody::Gravity>(mesh, "Gravity");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Stiffness, 0.0f, 1.0f>(mesh, "Stiffness");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Rigidity, 0.0f, 1.0f>(mesh, "Rigidity");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Recovery, 0.0f, 1.0f>(mesh, "Recovery");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Pressure, 0.0f, 1.0f>(mesh, "Pressure");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Damping, 0.0f, 1.0f>(mesh, "Damping");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Mass, 0.001f, 100000.0f>(mesh, "Mass");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Thickness, 0.0f, 10.0f>(mesh, "Thickness");
		ecs::Classes::ClampedProperty<&MeshSoftBody::Friction, 0.0f, 1.0f>(mesh, "Friction");
		ecs::Classes::ClampedProperty<&MeshSoftBody::TearStretch, 0.0f, 100.0f>(mesh, "TearStretch");
		ecs::Classes::Property<&MeshSoftBody::Substeps>(mesh, "Substeps");
		ecs::Classes::Property<&MeshSoftBody::Iterations>(mesh, "Iterations");
		ecs::Classes::Property<&MeshSoftBody::Resolution>(mesh, "Resolution");
		ecs::Classes::Computed(
			mesh,
			deform_detail::EnumField<MeshSoftBody, &MeshSoftBody::PreviewMode, SoftBodyPreviewEnum>(
				"PreviewMode"
			)
		);
		ecs::Classes::Property<&MeshSoftBody::Enabled>(mesh, "Enabled");
		ecs::Classes::Property<&MeshSoftBody::CollideWithParts>(mesh, "CollideWithParts");
		ecs::Classes::Property<&MeshSoftBody::KeepVolume>(mesh, "KeepVolume");
		ecs::Classes::Property<&MeshSoftBody::ShowParticles>(mesh, "ShowParticles");
		ecs::Classes::ClampedProperty<&MeshSoftBody::ShapeMatching, 0.0f, 1.0f>(mesh, "ShapeMatching");
		TagDeclaredProperties(mesh, core::Name("Physics"));
		TagProperty(mesh, "PreviewMode", "Appearance");

		constexpr ecs::PropertyDoc MESH_SOFT_BODY_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Stiffness", "How firmly edges hold their length, 0 jelly to 1 rigid."},
			{"Rigidity", "How much it resists folding, 0 folds freely to 1 resists every fold."},
			{"Recovery", "How hard it springs back to its own shape, 0 to 1; low with high Damping is slow."},
			{"Pressure", "How well it keeps its volume with KeepVolume, 0 squashes flat to 1 full volume."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Mass", "Total mass, spread evenly over the particles."},
			{"Thickness", "Collision radius of each particle, in metres."},
			{"Friction", "Friction against what it touches, 0 to 1."},
			{"TearStretch", "Stretch past which a surface edge tears; 0 never tears."},
			{"Substeps", "Solver substeps each 1/60 s, 1 to 64, whatever the tick rate."},
			{"Iterations", "Constraint solver passes per substep."},
			{"Resolution",
			 "Times each triangle of a copied mesh is split in four, 0 to 4, so a coarse mesh can dent."},
			{"PreviewMode", "What is drawn: the Deformed copy, the Rest mesh, or Both with a faint ghost."},
			{"Enabled", "Whether the parent is simulated."},
			{"CollideWithParts", "Push particles out of parts' collision shapes."},
			{"KeepVolume", "Hold the volume with tetrahedra to a centre point; turn off for open meshes."},
			{"ShowParticles", "Draw every particle as a sphere of Thickness, to see what collides."},
			{"ShapeMatching",
			 "How strongly the whole body keeps its shape as one turning lump, 0 to 1, so a jelly turns as "
			 "one; 0 off."},
		};
		ecs::Classes::Document(mesh, MESH_SOFT_BODY_PROPERTY_DOCS);

		const std::array clothComponents{
			ecs::Components::Of<MeshCloth>(),
			ecs::Components::Of<DeformColliderGroup>(),
			ecs::Components::Of<DeformInertia>(),
			ecs::Components::Of<ClothLimits>(),
			ecs::Components::Of<Transform>(),
			ecs::Components::Of<PreviousTransform>(),
			ecs::Components::Of<Bounds>(),
			ecs::Components::Of<Visual>(),
			ecs::Components::Of<SurfaceAppearance>(),
			ecs::Components::Of<Tags>(),
			ecs::Components::Of<LocalTransparency>(),
			ecs::Components::Of<EditableMesh>(),
		};
		const ecs::ClassId cloth = ecs::Classes::Register("MeshCloth", instance, clothComponents);
		ecs::Classes::Default<Visual>(cloth, clear);
		ecs::Classes::Property<&MeshCloth::Body>(cloth, "Body");
		ecs::Classes::Property<&MeshCloth::Gravity>(cloth, "Gravity");
		ecs::Classes::Property<&MeshCloth::Wind>(cloth, "Wind");
		ecs::Classes::ClampedProperty<&MeshCloth::WindDrag, 0.0f, 100.0f>(cloth, "WindDrag");
		ecs::Classes::ClampedProperty<&MeshCloth::Elasticity, 0.0f, 1.0f>(cloth, "Elasticity");
		ecs::Classes::ClampedProperty<&MeshCloth::Rigidity, 0.0f, 1.0f>(cloth, "Rigidity");
		ecs::Classes::ClampedProperty<&MeshCloth::Damping, 0.0f, 1.0f>(cloth, "Damping");
		ecs::Classes::ClampedProperty<&MeshCloth::Mass, 0.001f, 100000.0f>(cloth, "Mass");
		ecs::Classes::ClampedProperty<&MeshCloth::Thickness, 0.0f, 10.0f>(cloth, "Thickness");
		ecs::Classes::ClampedProperty<&MeshCloth::Friction, 0.0f, 1.0f>(cloth, "Friction");
		ecs::Classes::ClampedProperty<&MeshCloth::TearStretch, 0.0f, 100.0f>(cloth, "TearStretch");
		ecs::Classes::Property<&MeshCloth::Substeps>(cloth, "Substeps");
		ecs::Classes::Property<&MeshCloth::Iterations>(cloth, "Iterations");
		ecs::Classes::Property<&MeshCloth::Resolution>(cloth, "Resolution");
		ecs::Classes::Property<&MeshCloth::Enabled>(cloth, "Enabled");
		ecs::Classes::Property<&MeshCloth::CollideWithParts>(cloth, "CollideWithParts");
		ecs::Classes::Property<&MeshCloth::SelfCollision>(cloth, "SelfCollision");
		ecs::Classes::Computed(
			cloth,
			deform_detail::EnumField<MeshCloth, &MeshCloth::CollisionMode, ClothCollisionModeEnum>(
				"CollisionMode"
			)
		);
		ecs::Classes::Computed(
			cloth, deform_detail::EnumField<MeshCloth, &MeshCloth::Solver, ClothSolverEnum>("Solver")
		);
		ecs::Classes::Property<&MeshCloth::RegionAttribute>(cloth, "RegionAttribute");
		ecs::Classes::Property<&MeshCloth::ShowParticles>(cloth, "ShowParticles");
		ecs::Classes::Property<&MeshCloth::PushParts>(cloth, "PushParts");
		RegisterColliderGroupProperty(cloth);
		RegisterInertiaProperties(cloth);
		RegisterClothLimitProperties(cloth);
		TagDeclaredProperties(cloth, core::Name("Physics"));

		constexpr ecs::PropertyDoc MESH_CLOTH_PROPERTY_DOCS[] = {
			{"Body",
			 "A part whose posed mesh surface the cloth stays outside of by Thickness, such as the body "
			 "under a garment."},
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Wind", "Air velocity, in metres per second, that WindDrag carries the cloth toward."},
			{"WindDrag", "How far a vertex settles toward the wind's speed per second."},
			{"Elasticity", "How much edges stretch, 0 barely to 1 like elastic."},
			{"Rigidity", "How much it resists folding, 0 like silk to 1 barely folds."},
			{"Damping", "Share of velocity kept per second, 0 to 1."},
			{"Mass", "Total mass, spread evenly over the particles."},
			{"Thickness", "Collision radius of each particle, in metres."},
			{"Friction", "Friction against what it touches, 0 to 1."},
			{"TearStretch", "Stretch past which an edge tears; 0 never tears."},
			{"Substeps", "Solver substeps each 1/60 s, 1 to 64, whatever the tick rate."},
			{"Iterations", "Constraint solver passes per substep."},
			{"Resolution", "Times each triangle of a copied mesh is split in four, 0 to 4."},
			{"Enabled", "Whether the cloth is simulated."},
			{"CollideWithParts", "Push particles out of parts' collision shapes."},
			{"SelfCollision", "Keep the cloth from passing through itself."},
			{"CollisionMode",
			 "Test parts against each particle (Point) or also each link (Edge), so thin bars cannot slip "
			 "through."},
			{"RegionAttribute",
			 "Attribute channel, 0 to 3, whose fourth value labels the Body's regions; -1 uses the bone "
			 "moving each vertex most."},
			{"ShowParticles", "Draw every particle as a sphere of Thickness, to see what collides."},
			{"Solver",
			 "How each substep is solved: XPBD, cheap, or VBD, which barely stretches, holds by friction "
			 "and with SelfCollision keeps faces and edges apart, at several times the cost."},
			{"PushParts",
			 "Push back the unanchored parts it meets with the momentum their contacts give it, so what "
			 "lands on the cloth rests on it and sags it."},
		};
		ecs::Classes::Document(cloth, MESH_CLOTH_PROPERTY_DOCS);

		const std::array tissueComponents{
			ecs::Components::Of<SoftTissue>(),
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
		const ecs::ClassId tissue = ecs::Classes::Register("SoftTissue", instance, tissueComponents);
		ecs::Classes::Default<Visual>(tissue, clear);
		ecs::Classes::Property<&SoftTissue::Gravity>(tissue, "Gravity");
		ecs::Classes::ClampedProperty<&SoftTissue::Recovery, 0.0f, 1.0f>(tissue, "Recovery");
		ecs::Classes::ClampedProperty<&SoftTissue::Stiffness, 0.0f, 1.0f>(tissue, "Stiffness");
		ecs::Classes::ClampedProperty<&SoftTissue::Damping, 0.0f, 1.0f>(tissue, "Damping");
		ecs::Classes::ClampedProperty<&SoftTissue::Mass, 0.001f, 100000.0f>(tissue, "Mass");
		ecs::Classes::ClampedProperty<&SoftTissue::Thickness, 0.0f, 10.0f>(tissue, "Thickness");
		ecs::Classes::ClampedProperty<&SoftTissue::Friction, 0.0f, 1.0f>(tissue, "Friction");
		ecs::Classes::Property<&SoftTissue::Substeps>(tissue, "Substeps");
		ecs::Classes::Property<&SoftTissue::Iterations>(tissue, "Iterations");
		ecs::Classes::Property<&SoftTissue::Enabled>(tissue, "Enabled");
		ecs::Classes::Property<&SoftTissue::CollideWithParts>(tissue, "CollideWithParts");
		ecs::Classes::Property<&SoftTissue::ShowParticles>(tissue, "ShowParticles");
		ecs::Classes::ClampedProperty<&SoftTissue::Support, 0.0f, 1.0f>(tissue, "Support");
		RegisterInertiaProperties(tissue);
		RegisterColliderGroupProperty(tissue);
		TagDeclaredProperties(tissue, core::Name("Physics"));

		constexpr ecs::PropertyDoc SOFT_TISSUE_PROPERTY_DOCS[] = {
			{"Gravity", "Acceleration on every particle, in metres per second squared."},
			{"Recovery", "How firmly the surface outside the regions follows the part, 0 to 1."},
			{"Stiffness", "How firmly edges hold their length, 0 stretches to 1 holds."},
			{"Damping", "Share of velocity kept per second; lower settles the jiggle sooner."},
			{"Mass", "Total mass, spread evenly over the particles."},
			{"Thickness", "Collision radius of each particle, in metres."},
			{"Friction", "Friction against what it touches, 0 to 1."},
			{"Substeps", "Solver substeps each 1/60 s, 1 to 64, whatever the tick rate."},
			{"Iterations", "Constraint solver passes per substep."},
			{"Enabled", "Whether the tissue is simulated."},
			{"CollideWithParts", "Push particles out of parts' collision shapes."},
			{"ShowParticles", "Draw every particle as a sphere of Thickness, to see what collides."},
			{"Support",
			 "How much free motion its regions keep, 0 to 1: a garment holding them (a sports bra about 0.2, "
			 "a loose shirt 0.8) lowers it."},
		};
		ecs::Classes::Document(tissue, SOFT_TISSUE_PROPERTY_DOCS);

		const ecs::ClassId region = ecs::Classes::Register(
			"SoftTissueRegion", instance, std::array{ecs::Components::Of<SoftTissueRegion>()}
		);
		ecs::Classes::Property<&SoftTissueRegion::Center>(region, "Center");
		ecs::Classes::ClampedProperty<&SoftTissueRegion::Radius, 0.0f, 100000.0f>(region, "Radius");
		ecs::Classes::ClampedProperty<&SoftTissueRegion::Softness, 0.0f, 1.0f>(region, "Softness");
		ecs::Classes::ClampedProperty<&SoftTissueRegion::Jiggle, 0.0f, 1.0f>(region, "Jiggle");
		ecs::Classes::Property<&SoftTissueRegion::Bone>(region, "Bone");
		ecs::Classes::Property<&SoftTissueRegion::Anisotropy>(region, "Anisotropy");
		ecs::Classes::ClampedProperty<&SoftTissueRegion::Volume, 0.0f, 1.0f>(region, "Volume");
		ecs::Classes::ClampedProperty<&SoftTissueRegion::Squash, 0.0f, 1.0f>(region, "Squash");
		ecs::Classes::Property<&SoftTissueRegion::Resolution>(region, "Resolution");
		TagDeclaredProperties(region, core::Name("Physics"));

		constexpr ecs::PropertyDoc SOFT_TISSUE_REGION_PROPERTY_DOCS[] = {
			{"Center", "Centre of the region's sphere, in the part's frame."},
			{"Radius", "Radius of the region's sphere, in metres."},
			{"Softness",
			 "How much looser than the surrounding surface the region follows the part, 0 to 1, fading to "
			 "the edge."},
			{"Jiggle", "How strongly the region keeps its own shape as it lags, 0 to 1."},
			{"Bone",
			 "The bone the region moves with and is shaped in (Anisotropy, rest offsets, inertia); empty "
			 "for the part."},
			{"Anisotropy", "How much free motion is kept along the bone's X, Y and Z, each 0 to 1."},
			{"Volume",
			 "How firmly the region keeps its total volume, 0 to 1, so a press bulges round it instead of "
			 "flattening it."},
			{"Squash", "How much each lump squashes and bulges rather than only turning, 0 to 1."},
			{"Resolution",
			 "Cells across a lattice the region's vertices ride in, 4 to 12; 0 simulates every vertex."},
		};
		ecs::Classes::Document(region, SOFT_TISSUE_REGION_PROPERTY_DOCS);

		const ecs::ClassId pin =
			ecs::Classes::Register("ClothPin", instance, std::array{ecs::Components::Of<ClothPin>()});
		ecs::Classes::Property<&ClothPin::Center>(pin, "Center");
		ecs::Classes::ClampedProperty<&ClothPin::Radius, 0.0f, 100000.0f>(pin, "Radius");
		ecs::Classes::ClampedProperty<&ClothPin::Strength, 0.0f, 1.0f>(pin, "Strength");
		TagDeclaredProperties(pin, core::Name("Physics"));

		constexpr ecs::PropertyDoc CLOTH_PIN_PROPERTY_DOCS[] = {
			{"Center", "Centre of the pinned sphere, in the part's frame."},
			{"Radius", "Radius of the pinned sphere, in metres; vertices inside it follow the part."},
			{"Strength",
			 "1 holds the vertices exactly; less pulls them that fraction of the way each substep."},
		};
		ecs::Classes::Document(pin, CLOTH_PIN_PROPERTY_DOCS);

		const ecs::ClassId layer = ecs::Classes::Register(
			"SoftBodyLayer", instance, std::array{ecs::Components::Of<SoftBodyLayer>()}
		);
		ecs::Classes::Property<&SoftBodyLayer::Center>(layer, "Center");
		ecs::Classes::ClampedProperty<&SoftBodyLayer::Radius, 0.0f, 100000.0f>(layer, "Radius");
		ecs::Classes::ClampedProperty<&SoftBodyLayer::Softness, 0.0f, 1.0f>(layer, "Softness");
		ecs::Classes::ClampedProperty<&SoftBodyLayer::Crease, 0.0f, 1.0f>(layer, "Crease");
		TagDeclaredProperties(layer, core::Name("Physics"));

		constexpr ecs::PropertyDoc SOFT_BODY_LAYER_PROPERTY_DOCS[] = {
			{"Center", "Centre of the layer's sphere, in the Mesh's frame."},
			{"Radius", "Radius of the layer's sphere, in metres."},
			{"Softness", "How much the region gives way, 0 unchanged to 1 entirely."},
			{"Crease", "How sharply the region may fold, 0 unchanged to 1 sharply."},
		};
		ecs::Classes::Document(layer, SOFT_BODY_LAYER_PROPERTY_DOCS);
	}
}
