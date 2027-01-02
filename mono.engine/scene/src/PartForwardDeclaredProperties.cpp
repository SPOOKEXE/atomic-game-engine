// The properties `RegisterTree` declares on the forward-declared classes
// (bones, animation, constraints, environment) and their property tags.

#include "PartInternal.hpp"

#include <engine/scene/content/ContentEffect.hpp>

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace engine::scene::part_detail {

	// A property of a cloud's `CloudShadows` or `CloudRain`, which the first write adds. A cloud
	// without one reads the value a new one would have.
	template <class Row, auto Member> PropertyDescriptor CloudRowProperty(std::string_view name) {
		using Value = std::remove_reference_t<decltype(std::declval<Row &>().*Member)>;
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = std::is_same_v<Value, float>  ? PropertyType::Float
						: std::is_same_v<Value, bool> ? PropertyType::Bool
													  : PropertyType::Int32;
		property.Size = sizeof(Value);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Row>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Row *row = store.Get<Row>(instance);
			*static_cast<Value *>(out) = row == nullptr ? Row{}.*Member : row->*Member;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Row row;
			if (const Row *held = store.Get<Row>(instance)) row = *held;
			const Value next = *static_cast<const Value *>(value);
			if constexpr (std::is_same_v<Value, float>) {
				if (!std::isfinite(next)) return false;
			} else if constexpr (std::is_same_v<Value, uint32_t>) {
				if (*static_cast<const int32_t *>(value) < 0) return false;
			}
			row.*Member = next;
			ecs::WriteComponent(store, instance, Clamped(row));
			return true;
		};
		return property;
	}

	// `Active` on a joint class: enabled, both ends resolved under the
	// workspace, and inside physics' joint cap (`JointAdmitted`). Read-only.
	template <class Link> PropertyDescriptor RigidLinkActiveProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Active");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads =
			&ecs::ComponentSet::Intern({ecs::Components::Of<Link>(), ecs::Components::Of<ecs::Hierarchy>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Writable = false;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Link *link = store.Get<Link>(instance);
			if (link == nullptr) {
				return false;
			}
			const ecs::Entity workspace = WorkspaceOf(store);
			const bool active =
				link->Enabled && link->Part0 != ecs::NULL_ENTITY && link->Part1 != ecs::NULL_ENTITY &&
				link->Part0 != link->Part1 && workspace != ecs::NULL_ENTITY &&
				store.IsDescendantOf(instance, workspace) && store.IsDescendantOf(link->Part0, workspace) &&
				store.IsDescendantOf(link->Part1, workspace) && JointAdmitted(store, instance);
			*static_cast<bool *>(out) = active;
			return true;
		};
		return property;
	}

	// `Active` on the `Constraint` family, by the rule the solver
	// uses: enabled, `Attachment0` on a part, a distinct second part (or none,
	// pinning it to the world), all under the workspace, and inside the joint
	// cap. Read-only.
	PropertyDescriptor ConstraintActiveProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Active");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern(
			{ecs::Components::Of<Constraint>(), ecs::Components::Of<ecs::Hierarchy>()}
		);
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Writable = false;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Constraint *joint = store.Get<Constraint>(instance);
			if (joint == nullptr) {
				return false;
			}
			const ecs::Entity workspace = WorkspaceOf(store);
			ecs::Entity first;
			ecs::Entity second;
			const bool active = joint->Enabled && JointBodies(store, *joint, first, second) &&
								first != second && workspace != ecs::NULL_ENTITY &&
								store.IsDescendantOf(instance, workspace) &&
								store.IsDescendantOf(first, workspace) &&
								(second == ecs::NULL_ENTITY || store.IsDescendantOf(second, workspace)) &&
								JointAdmitted(store, instance);
			*static_cast<bool *>(out) = active;
			return true;
		};
		return property;
	}

	// `Enabled` on the `Constraint` family. A setter of its own because enabling
	// a broken joint repairs it.
	PropertyDescriptor ConstraintEnabledProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Enabled");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Constraint>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Constraint *joint = store.Get<Constraint>(instance);
			if (joint == nullptr) return false;
			*static_cast<bool *>(out) = joint->Enabled;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return ecs::EditComponent<Constraint>(store, instance, [&](Constraint &joint) {
				SetJointEnabled(joint, *static_cast<const bool *>(value));
				return true;
			});
		};
		return property;
	}

	// `LimitsEnabled`: whether the axes the class leaves open stop at the limits.
	// It moves them between `Free` and `Limited` and never opens a locked one. A
	// rope's length is its limit, so its three linear axes stay `Limited`.
	PropertyDescriptor ConstraintLimitsEnabledProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("LimitsEnabled");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Constraint>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Constraint *joint = store.Get<Constraint>(instance);
			if (joint == nullptr) return false;
			bool limited = false;
			for (size_t axis = 0; axis < CONSTRAINT_AXES; axis++)
				limited = limited || joint->Linear[axis] == ConstraintMotion::Limited ||
						  joint->Angular[axis] == ConstraintMotion::Limited;
			*static_cast<bool *>(out) = limited;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return ecs::EditComponent<Constraint>(store, instance, [&](Constraint &joint) {
				const ConstraintMotion motion =
					*static_cast<const bool *>(value) ? ConstraintMotion::Limited : ConstraintMotion::Free;
				const bool rope = joint.Linear[0] != ConstraintMotion::Locked &&
								  joint.Linear[1] != ConstraintMotion::Locked &&
								  joint.Linear[2] != ConstraintMotion::Locked;
				if (rope) return true;
				for (size_t axis = 0; axis < CONSTRAINT_AXES; axis++) {
					if (joint.Linear[axis] != ConstraintMotion::Locked) joint.Linear[axis] = motion;
					if (joint.Angular[axis] != ConstraintMotion::Locked) joint.Angular[axis] = motion;
				}
				return true;
			});
		};
		return property;
	}

	// `Broken` on the `Constraint` family. Read-only: physics breaks a joint, and
	// `Enabled` repairs it.
	PropertyDescriptor ConstraintBrokenProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Broken");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Constraint>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Writable = false;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Constraint *joint = store.Get<Constraint>(instance);
			if (joint == nullptr) return false;
			*static_cast<bool *>(out) = joint->Broken;
			return true;
		};
		return property;
	}

	// What each property does, shown when Studio's name cell is hovered.
	// One table per declaring class, applied after the declarations below.
	constexpr ecs::PropertyDoc BONE_PROPERTY_DOCS[] = {
		{"Transform", "What animation adds on top of the rest pose, in the parent joint's space."},
		{"RestCFrame", "Where the joint sits when nothing plays, relative to its parent joint."},
		{"InverseBindCFrame", "Where the mesh's vertices sit relative to this joint at bind time."},
		{"TransformedWorldCFrame", "Read-only: the joint's current world frame, resolved when read."},
	};

	constexpr ecs::PropertyDoc RIG_KEYPOINT_PROPERTY_DOCS[] = {
		{"KeypointId", "Stable label for this semantic rig point."},
		{"CFrame", "The point's pose in the chosen joint's local space."},
		{"Joint", "Palette slot of the joint the point follows; -1 for none."},
	};

	constexpr ecs::PropertyDoc SKINNED_MESH_PART_PROPERTY_DOCS[] = {
		{"RigId",
		 "Name of the skin this mesh was imported with; clips authored for another rig are refused."},
		{"JointCount", "How many palette slots the mesh's joint indices may name."},
	};

	constexpr ecs::PropertyDoc ANIMATION_BUFFER_PROPERTY_DOCS[] = {
		{"DataSize", "Read-only: size of the clip bytes held, in bytes."},
		{"KeyframeBytes", "Read-only: size of one procedural keyframe record, in bytes."},
		{"Clip", "The clip bytes as saved text, for documents; scripts use SetAnimationData."},
	};

	constexpr ecs::PropertyDoc ANIMATION_PROPERTY_DOCS[] = {
		{"AnimationId", "The published clip to play."},
		{"RigId", "The rig the clip was authored for; empty plays on any rig."},
		{"AnimationBuffer", "A world-owned clip that takes precedence over AnimationId."},
	};

	constexpr ecs::PropertyDoc ANIMATOR_PROPERTY_DOCS[] = {
		{"Rig", "The rig this animator poses; nil uses the nearest rig at or above its parent."},
		{"RootMotion", "Lets the clip's root channel move the rig itself."},
		{"RootMotionWeight",
		 "Share of the root channel turned into rig movement, 0 in place to 1 fully driven."},
		{"EvaluationThrottled", "Allows the pose to update less than once a tick when nobody is close."},
	};

	constexpr ecs::PropertyDoc ANIMATION_TRACK_PROPERTY_DOCS[] = {
		{"Animation", "The Animation instance whose clip this track plays."},
		{"TimePosition", "Play head position in the clip, in seconds."},
		{"Speed", "Play rate as a multiple of real time; negative plays backwards."},
		{"WeightCurrent", "How much of this track reaches the pose right now, 0 to 1."},
		{"WeightTarget", "The weight the track fades towards, 0 to 1."},
		{"FadeTime", "How long the current fade takes, in seconds, from whatever weight it starts; 0 snaps."},
		{"Looped", "Wraps the play head at the end of the clip."},
		{"IsPlaying", "Whether the play head is advancing."},
		{"InPlace", "Leaves the clip's travel over the ground out of the pose without moving the body."},
		{"Inertial",
		 "Fades land at once and the old pose's motion is carried out over the fade time, instead of mixing "
		 "two clips."},
		{"Priority", "Which layer the track's channels land on; higher layers win."},
		{"BlendMode", "Override blends with the layer; Additive adds the clip's change on top."},
		{"SyncGroup", "Tracks under one animator with the same group share a normalised phase."},
		{"Length", "Read-only: the clip's length in seconds, or 0 while unknown."},
	};

	constexpr ecs::PropertyDoc ATMOSPHERE_PROPERTY_DOCS[] = {
		{"Color", "Colour the air scatters, which distance fades towards."},
		{"Decay", "Colour the air removes from light passing through it."},
		{"Density", "How much air lies between the eye and everything, 0 vacuum to 1 thickest."},
		{"Offset", "Pushes the haze away from the eye, -1 to 1; negative brings it onto near geometry."},
		{"Glare", "How much the sun blooms through the air, 0 to 10."},
		{"Haze", "How much the air whitens near the horizon, 0 to 10."},
	};

	constexpr ecs::PropertyDoc CLOUD_COMPUTE_PROPERTY_DOCS[] = {
		{"Color", "Colour of the lit side of the cloud."},
		{"Cover", "How much of the sky the layer covers, 0 to 1."},
		{"Density", "How opaque the covered part is, 0 to 1."},
		{"WindSpeed", "How fast the layer drifts, in metres per second."},
		{"WindDirection", "Drift direction across the ground plane; X is world X and Y is world Z."},
		{"Enabled", "Whether the cloud is drawn."},
		{"CellSize", "Size of one noise cell; larger gives bigger cloud shapes."},
		{"Detail", "How much fine noise breaks up the shapes, 0 to 1."},
		{"Height", "Base of the cloud shell, 0 to 1."},
		{"Thickness", "Depth of the cloud shell above its base, 0 to 1."},
		{"Seed", "Seed for the cloud noise."},
		{"Steps", "Ray-march samples through the shell, 1 to 64; more is smoother and slower."},
		{"Shader", "Built-in cloud preset: Cumulus, Stratus, Storm or Voxel."},
		{"Scattering",
		 "How far light spreads through the cloud, 0 to 1: thin edges glow toward the sun, lamps light the "
		 "body around them and the thick middle turns dark."},
		{"Source",
		 "A WeatherCompute whose field this cloud draws with its own look; nil draws its own volume."},
		{"Effect", "Image grade applied to this cloud layer and its precipitation, such as thermal."},
		{"ContentShader", "Shader script whose Content hook recolours the cloud."},
		{"ShadowsEnabled",
		 "Whether the cloud casts sun shadows. Until a shadow property is written here, a cloud with a "
		 "Source casts that weather's shadows."},
		{"ShadowStrength", "How dark the cloud's shadows are, 0 to 1."},
		{"ShadowDistanceMetres", "How far from the camera the cloud's shadows reach, in metres."},
		{"ShadowResolution", "Width of the cloud shadow map, in texels, 32 to 2048."},
		{"ShadowCascades", "How many shadow cascades cover the distance, 1 to 4."},
		{"ShadowUpdateSeconds", "Seconds between cloud shadow refreshes."},
		{"RainEnabled",
		 "Whether the clouds round a planet rain and snow. A flat world's clouds never do: that takes a "
		 "WeatherCompute."},
		{"RainStrength",
		 "How much the clouds round a planet rain and snow, 0 to 4; 1 is up to 60 mm an hour."},
	};

	constexpr ecs::PropertyDoc SKYBOX_TEXTURES_PROPERTY_DOCS[] = {
		{"Front", "Texture for the sky's front cube face."},
		{"Back", "Texture for the sky's back cube face."},
		{"Left", "Texture for the sky's left cube face."},
		{"Right", "Texture for the sky's right cube face."},
		{"Up", "Texture for the sky's top cube face."},
		{"Down", "Texture for the sky's bottom cube face."},
		{"Enabled", "Whether this textured sky may be selected."},
	};

	constexpr ecs::PropertyDoc SKYBOX_COMPUTE_PROPERTY_DOCS[] = {
		{"ZenithColor", "Sky colour straight overhead."},
		{"HorizonColor", "Sky colour at the horizon."},
		{"GroundColor", "Colour below the horizon."},
		{"SunSize", "Angular size of the sun disc, up to 0.25. 0 draws none."},
		{"Seed", "Seed for the generated sky's noise, such as the nebula."},
		{"Shader", "Built-in sky preset: Gradient, Sunset, Night, Nebula or Voxel."},
		{"Enabled", "Whether this generated sky may be selected."},
	};

	constexpr ecs::PropertyDoc CLOUD_SHADOWS_PROPERTY_DOCS[] = {
		{"Strength", "How dark the cloud shadows are, 0 to 1."},
		{"DistanceMetres", "How far from the camera cloud shadows reach, in metres."},
		{"Resolution", "Width of the cloud shadow map, in texels, 32 to 2048."},
		{"Cascades", "How many shadow cascades cover the distance, 1 to 4."},
		{"UpdateSeconds", "Seconds between cloud shadow refreshes."},
		{"Enabled", "Whether the clouds cast shadows; off casts none."},
	};

	constexpr ecs::PropertyDoc VOLUME_PROPERTY_DOCS[] = {
		{"Color", "Colour of the light the medium scatters."},
		{"Bounds", "Half-size of the box or ellipsoid, in metres."},
		{"Density", "Base density of the medium."},
		{"Extinction", "How much light the medium absorbs per unit of distance."},
		{"Falloff", "Density fade towards the edge, 0 hard edge to 1."},
		{"NoiseScale", "Frequency of the density noise; higher gives smaller detail."},
		{"NoiseStrength", "How much noise varies the density, 0 to 1."},
		{"Steps", "Most ray-march samples through the volume per pixel."},
		{"ShadowSteps", "Most samples per shadow ray through the volume."},
		{"Seed", "Seed for the density noise."},
		{"Shape", "Boundary shape: Box or Ellipsoid."},
		{"Scattering",
		 "How far light spreads through the medium, 0 to 1: lit edges glow toward the light, and lamps "
		 "brighten the medium around them."},
		{"Source",
		 "A WeatherCompute whose sample at the centre scales the density, or a WeatherVortex whose shape the "
		 "medium takes; nil uses Density alone."},
		{"SourceScale", "Multiplier on the sampled channel value."},
		{"SourceChannel",
		 "Which weather sample scales the density: Fog, Humidity, Condensate, Rain or Debris."},
		{"Enabled", "Whether the volume is drawn."},
	};

	constexpr ecs::PropertyDoc PHYSICAL_PARTICLE_FIELD_PROPERTY_DOCS[] = {
		{"Color", "Colour of the particles."},
		{"Bounds", "Half-size of the spawn box, in metres; particles start on its top face."},
		{"Velocity", "Starting velocity, in metres per second, before Jitter."},
		{"Acceleration", "Constant acceleration, in metres per second squared."},
		{"Rate", "Particles spawned per second, before a source scales it."},
		{"Lifetime", "Seconds from spawn to removal, resting time included, at most 30."},
		{"Radius", "Particle radius, in metres."},
		{"Restitution", "Share of speed kept along the surface normal after a bounce, 0 to 1."},
		{"Jitter", "Largest random change to the starting velocity per axis, in metres per second."},
		{"MaxParticles", "Most live particles, at most 4096."},
		{"Seed", "Seed for spawn positions and jitter, shared by server and clients."},
		{"MaxEventsPerStep", "Collisions reported per step, at most 256; the rest still respond."},
		{"Response", "What a particle does on hitting an anchored part: Bounce, Stick or Die."},
		{"Enabled", "Whether new particles spawn."},
		{"Source",
		 "A WeatherCompute, or a WeatherVortex the field follows, whose clock steps the particles and whose "
		 "weather scales Rate."},
		{"SourceScale", "Multiplier on the source's channel."},
		{"SourceChannel", "Which weather scales the rate: Rain, Snow, Hail, All three, or Debris."},
		{"WindResponse", "How fast airborne particles take up the source's wind, per second; 0 ignores it."},
		{"Effect", "Image grade applied to the particles, such as thermal."},
		{"Shader", "Surface shader the particles are drawn with; empty uses the engine's."},
	};

	constexpr ecs::PropertyDoc SHADER_LENS_PROPERTY_DOCS[] = {
		{"Shader", "The lens program that warps the scene behind it."},
		{"Radius", "Outer radius of the affected sphere, in metres."},
		{"InnerRadius", "Radius of the opaque core, in metres, kept within Radius."},
		{"Falloff", "Edge transition from the outer radius inward, 0 to 1."},
		{"Strength", "Intensity handed to the lens program."},
		{"Spin", "Rotation around the view ray, in radians per second."},
		{"Priority", "Overlap order; higher lenses compose over lower ones."},
		{"Shape", "Boundary shape; Sphere is the only one."},
		{"Enabled", "Whether the lens is drawn."},
	};

	constexpr ecs::PropertyDoc GRAVITATIONAL_LENS_PROPERTY_DOCS[] = {
		{"HorizonRadius", "Radius of the opaque core, in metres; the lens's InnerRadius."},
		{"WarpRadius", "Radius within which the scene is bent, in metres; the lens's Radius."},
	};

	constexpr ecs::PropertyDoc ATMOSPHERE_PROCEDURAL_PROPERTY_DOCS[] = {
		{"PlanetRadius",
		 "Radius in metres of a planet whose air is as high as AtmosphereHeight says. Round a "
		 "TerrainPlanet that is smaller the air is lower by the root of the two radii, and as much "
		 "denser. A flat world does not read it."},
		{"AtmosphereHeight",
		 "How far up the air reaches, in metres: 80000 is the Earth's, and twice that thins out half as "
		 "fast. Only for the air round a TerrainPlanet."},
		{"Rayleigh", "Multiplier on scattered sky colour. Round a TerrainPlanet, how much gas there is."},
		{"Mie",
		 "Multiplier on how much light the air removes through Decay. Round a TerrainPlanet, how much "
		 "haze there is."},
		{"Samples",
		 "Steps along each ray through the air round a TerrainPlanet, 1 to 64. More are smoother at the "
		 "line between day and night, and cost more. A flat world does not read it."},
		{"Shader", "Built-in scattering preset: Earth, Thin, Mars or Alien."},
		{"ProceduralEnabled", "Whether procedural scattering replaces the plain atmosphere."},
	};

	constexpr ecs::PropertyDoc CONSTRAINT_PROPERTY_DOCS[] = {
		{"Attachment0",
		 "The attachment the joint is anchored at on the first body; it sets the joint's frame."},
		{"Attachment1", "The attachment on the second body; nil pins the joint to the world."},
		{"Enabled", "Whether the solver acts on this joint."},
		{"Target", "The frame a driven joint pulls towards, in Attachment0's space."},
		{"Stiffness", "How hard a driven axis pulls towards Target, in newtons per metre; 0 is undriven."},
		{"Damping", "How much a driven axis resists its closing speed, in newton seconds per metre."},
		{"MaxForce", "Most force a driven linear axis or its actuator may apply, in newtons."},
		{"MaxTorque", "Most torque a driven angular axis or its actuator may apply, in newton metres."},
		{"LinearActuator",
		 "What slides the joint along Attachment0's X axis: None, a Motor at LinearVelocity, or a Servo that "
		 "goes to Target."},
		{"AngularActuator",
		 "What turns the joint about Attachment0's X axis: None, a Motor at AngularVelocity, or a Servo that "
		 "goes to Target."},
		{"LinearVelocity", "Speed of the linear actuator, in metres per second; a servo's top speed."},
		{"AngularVelocity", "Speed of the angular actuator, in radians per second; a servo's top speed."},
		{"DisableCollisions", "Whether the two joined parts pass through each other."},
		{"BreakForce", "Pull that breaks the joint and clears Enabled, in newtons; 0 never breaks."},
		{"BreakTorque", "Twist that breaks the joint and clears Enabled, in newton metres; 0 never breaks."},
		{"Broken", "Read-only: whether a load broke the joint. Setting Enabled repairs it."},
		{"LimitsEnabled", "Whether the joint's open axes stop at the limits; a rope always does."},
		{"LowerLimit", "Lower travel limit on each limited linear axis, in metres."},
		{"UpperLimit", "Upper travel limit on each limited linear axis, in metres."},
		{"LowerAngle", "Lower limit on each limited angular axis, in degrees."},
		{"UpperAngle", "Upper limit on each limited angular axis, in degrees."},
		{"Active",
		 "Read-only: enabled, Attachment0 on a part, all under Workspace, and within the joint cap."},
	};

	constexpr ecs::PropertyDoc JOINT_INSTANCE_PROPERTY_DOCS[] = {
		{"Part0", "The first joined part."},
		{"Part1", "The second joined part, held so Part0 * C0 equals Part1 * C1."},
		{"C0", "The joint frame in Part0's local space."},
		{"C1", "The joint frame in Part1's local space."},
		{"Enabled", "Whether the joint holds the parts together."},
		{"Active", "Read-only: enabled, both parts under Workspace, and within the joint cap."},
	};

	constexpr ecs::PropertyDoc MOTOR_PROPERTY_DOCS[] = {
		{"Transform", "What an animation or a script adds between C0 and C1 to move Part1."},
	};

	constexpr ecs::PropertyDoc WELD_CONSTRAINT_PROPERTY_DOCS[] = {
		{"Part0", "The first welded part."},
		{"Part1", "The second welded part; the pose between them is kept from when the weld first holds."},
		{"Enabled", "Whether the weld holds the parts together."},
		{"Active", "Read-only: enabled, both parts under Workspace, and within the joint cap."},
	};

	constexpr ecs::PropertyDoc MATERIAL_CONTENT_PROPERTY_DOCS[] = {
		{"Effect", "Image grade applied to every part wearing this material, such as thermal."},
	};

	constexpr ecs::PropertyDoc GPU_PARTICLE_FIELD_CONTENT_PROPERTY_DOCS[] = {
		{"Effect", "Image grade applied to the field's particles, such as thermal."},
		{"ContentShader", "Shader script whose Content hook recolours the field's particles."},
	};

	constexpr ecs::PropertyDoc LIGHT_EMITTER_PROPERTY_DOCS[] = {
		{"Color", "Colour of the glow, multiplied by Brightness."},
		{"Brightness", "HDR intensity of the glow at its brightest point."},
		{"Range", "How far from the centre the glow reaches, in metres."},
		{"ShapeStyle",
		 "Volume is brightest at the centre; Surface is brightest on the parent's inscribed sphere."},
		{"Enabled", "Whether the glow is drawn and lights the scene."},
	};

	// Declares the forward-declared classes' properties and their tags.
	void RegisterForwardDeclaredProperties(const PartClasses &classes) {
		const ecs::ClassId pvInstance = classes.pvInstance;
		const ecs::ClassId vectorField2D = classes.vectorField2D;
		const ecs::ClassId vectorField3D = classes.vectorField3D;
		const ecs::ClassId gpuParticleFieldClass = classes.gpuParticleFieldClass;
		const ecs::ClassId basePart = classes.basePart;
		const ecs::ClassId part = classes.part;
		const ecs::ClassId spawnLocation = classes.spawnLocation;
		const ecs::ClassId toolClass = classes.toolClass;
		const ecs::ClassId meshPart = classes.meshPart;
		const ecs::ClassId skinnedMeshPart = classes.skinnedMeshPart;
		const ecs::ClassId cameraClass = classes.cameraClass;
		const ecs::ClassId surfaceCameraClass = classes.surfaceCameraClass;
		const ecs::ClassId soundClass = classes.soundClass;
		const ecs::ClassId attachmentClass = classes.attachmentClass;
		const ecs::ClassId materialClass = classes.materialClass;
		const ecs::ClassId humanoidClass = classes.humanoidClass;
		const ecs::ClassId lightClass = classes.lightClass;
		const ecs::ClassId spotLightClass = classes.spotLightClass;
		const ecs::ClassId surfaceLightClass = classes.surfaceLightClass;
		const ecs::ClassId valueBase = classes.valueBase;
		const ecs::ClassId stringValue = classes.stringValue;
		const ecs::ClassId localizationTable = classes.localizationTable;
		const ecs::ClassId boolValue = classes.boolValue;
		const ecs::ClassId cframeValue = classes.cframeValue;
		const ecs::ClassId color3Value = classes.color3Value;
		const ecs::ClassId intValue = classes.intValue;
		const ecs::ClassId numberValue = classes.numberValue;
		const ecs::ClassId objectValue = classes.objectValue;
		const ecs::ClassId vector3Value = classes.vector3Value;
		const ecs::ClassId boneClass = classes.boneClass;
		const ecs::ClassId rigKeypointClass = classes.rigKeypointClass;
		const ecs::ClassId animationBufferClass = classes.animationBufferClass;
		const ecs::ClassId animationClass = classes.animationClass;
		const ecs::ClassId animatorClass = classes.animatorClass;
		const ecs::ClassId trackClass = classes.trackClass;
		const ecs::ClassId atmosphereClass = classes.atmosphereClass;
		const ecs::ClassId atmosphereComponentClass = classes.atmosphereComponentClass;
		const ecs::ClassId atmosphereProceduralClass = classes.atmosphereProceduralClass;
		const ecs::ClassId cloudComputeClass = classes.cloudComputeClass;
		const ecs::ClassId cloudShadowsClass = classes.cloudShadowsClass;
		const ecs::ClassId volumeClass = classes.volumeClass;
		const ecs::ClassId physicalParticleClass = classes.physicalParticleClass;
		const ecs::ClassId shaderLensClass = classes.shaderLensClass;
		const ecs::ClassId gravitationalLensClass = classes.gravitationalLensClass;
		const ecs::ClassId skyboxTexturesClass = classes.skyboxTexturesClass;
		const ecs::ClassId skyboxComputeClass = classes.skyboxComputeClass;
		const ecs::ClassId constraintClass = classes.constraintClass;
		const ecs::ClassId ballClass = classes.ballClass;
		const ecs::ClassId hingeClass = classes.hingeClass;
		const ecs::ClassId prismaticClass = classes.prismaticClass;
		const ecs::ClassId cylindricalClass = classes.cylindricalClass;
		const ecs::ClassId ropeClass = classes.ropeClass;
		const ecs::ClassId springClass = classes.springClass;
		const ecs::ClassId jointInstanceClass = classes.jointInstanceClass;
		const ecs::ClassId weldClass = classes.weldClass;
		const ecs::ClassId motorClass = classes.motorClass;
		const ecs::ClassId weldConstraintClass = classes.weldConstraintClass;

		// --- the forward-declared classes' properties ---------------------

		// **`Transform` and not `CFrame`, which is Roblox's spelling and is
		// the more useful one anyway**: the writable field on a bone is what
		// an animation *adds* to the rest pose, so a script that clears it
		// puts the rig back where it started. `RestCFrame` is the pose it goes
		// back to, writable because a rig assembled by a script has to be able
		// to say where its joints sit.
		ecs::Classes::Computed(boneClass, BoneTransformProperty());
		ecs::Classes::Property<&Bone::Rest>(boneClass, "RestCFrame");
		ecs::Classes::Property<&Bone::InverseBind>(boneClass, "InverseBindCFrame");
		ecs::Classes::Computed(boneClass, BoneWorldProperty());
		ecs::Classes::Property<&RigKeypoint::Keypoint>(rigKeypointClass, "KeypointId");
		ecs::Classes::Property<&RigKeypoint::Frame>(rigKeypointClass, "CFrame");
		ecs::Classes::Computed(rigKeypointClass, RigKeypointJointProperty());

		// The skeleton is guaranteed by this class's component set, unlike the
		// optional component on an imported ordinary `MeshPart`.
		ecs::Classes::Property<&Skeleton::Rig>(skinnedMeshPart, "RigId");
		ecs::Classes::Computed(skinnedMeshPart, SkeletonJointCountProperty());

		ecs::Classes::Computed(animationBufferClass, AnimationBufferSizeProperty());
		ecs::Classes::Computed(animationBufferClass, AnimationBufferKeyframeBytesProperty());
		ecs::Classes::Computed(animationBufferClass, AnimationBufferClipProperty());

		// The clip source and rig. **`RigId` beside `AnimationId`**, because a
		// clip authored against one skeleton means nothing on another and
		// `ClipFitsRig` is what refuses it - an author who cannot set the
		// second cannot make that refusal work.
		ecs::Classes::Property<&AnimationClip::Asset>(animationClass, "AnimationId");
		ecs::Classes::Property<&AnimationClip::Rig>(animationClass, "RigId");
		ecs::Classes::Property<&AnimationClip::Buffer>(animationClass, "AnimationBuffer");

		ecs::Classes::Property<&Animator::Rig>(animatorClass, "Rig");
		ecs::Classes::Property<&Animator::RootMotion>(animatorClass, "RootMotion");
		ecs::Classes::ClampedProperty<&Animator::RootMotionWeight, 0.0f, 1.0f>(
			animatorClass, "RootMotionWeight"
		);
		ecs::Classes::Property<&Animator::EvaluationThrottled>(animatorClass, "EvaluationThrottled");

		// **`WeightCurrent` is writable here and read-only in Roblox**, which
		// is the black-box difference stated once more: a fade is the ordinary
		// way to reach a weight and `WeightTarget` is how you ask for one, but
		// a game building its own blend tree has to be able to set the weight
		// outright and there is nothing in the storage that stops it.
		ecs::Classes::Property<&AnimationTrack::Clip>(trackClass, "Animation");
		ecs::Classes::Property<&AnimationTrack::TimePosition>(trackClass, "TimePosition");
		ecs::Classes::Property<&AnimationTrack::Speed>(trackClass, "Speed");
		ecs::Classes::ClampedProperty<&AnimationTrack::Weight, 0.0f, 1.0f>(trackClass, "WeightCurrent");
		ecs::Classes::ClampedProperty<&AnimationTrack::WeightTarget, 0.0f, 1.0f>(trackClass, "WeightTarget");
		ecs::Classes::Property<&AnimationTrack::FadeTime>(trackClass, "FadeTime");
		ecs::Classes::Property<&AnimationTrack::Looped>(trackClass, "Looped");
		ecs::Classes::Property<&AnimationTrack::Playing>(trackClass, "IsPlaying");
		ecs::Classes::Property<&AnimationTrack::InPlace>(trackClass, "InPlace");
		ecs::Classes::Property<&AnimationTrack::Inertial>(trackClass, "Inertial");
		ecs::Classes::Computed(trackClass, TrackPriorityProperty());
		ecs::Classes::Computed(trackClass, TrackBlendModeProperty());
		ecs::Classes::Computed(trackClass, TrackSyncGroupProperty());
		ecs::Classes::Computed(trackClass, TrackLengthProperty());

		// The sky. **`Color` and not `Colour`**, matching `Light.Color` and
		// every other colour on this surface: the spelling is Roblox's because
		// a script written against that engine has to keep working, and the
		// field behind it is this repository's because the code is not.
		ecs::Classes::Property<&Atmosphere::Colour>(atmosphereClass, "Color");
		ecs::Classes::Property<&Atmosphere::Decay>(atmosphereClass, "Decay");
		ecs::Classes::ClampedProperty<&Atmosphere::Density, 0.0f, 1.0f>(atmosphereClass, "Density");
		ecs::Classes::ClampedProperty<&Atmosphere::Offset, -1.0f, 1.0f>(atmosphereClass, "Offset");
		ecs::Classes::ClampedProperty<&Atmosphere::Glare, 0.0f, 10.0f>(atmosphereClass, "Glare");
		ecs::Classes::ClampedProperty<&Atmosphere::Haze, 0.0f, 10.0f>(atmosphereClass, "Haze");

		ecs::Classes::Property<&Clouds::Colour>(cloudComputeClass, "Color");
		ecs::Classes::ClampedProperty<&Clouds::Cover, 0.0f, 1.0f>(cloudComputeClass, "Cover");
		ecs::Classes::ClampedProperty<&Clouds::Density, 0.0f, 1.0f>(cloudComputeClass, "Density");
		ecs::Classes::Property<&Clouds::WindSpeed>(cloudComputeClass, "WindSpeed");
		ecs::Classes::Property<&Clouds::WindDirection>(cloudComputeClass, "WindDirection");
		ecs::Classes::Property<&Clouds::Enabled>(cloudComputeClass, "Enabled");

		ecs::Classes::Property<&SkyboxTextures::Front>(skyboxTexturesClass, "Front");
		ecs::Classes::Property<&SkyboxTextures::Back>(skyboxTexturesClass, "Back");
		ecs::Classes::Property<&SkyboxTextures::Left>(skyboxTexturesClass, "Left");
		ecs::Classes::Property<&SkyboxTextures::Right>(skyboxTexturesClass, "Right");
		ecs::Classes::Property<&SkyboxTextures::Up>(skyboxTexturesClass, "Up");
		ecs::Classes::Property<&SkyboxTextures::Down>(skyboxTexturesClass, "Down");
		ecs::Classes::Property<&SkyboxTextures::Enabled>(skyboxTexturesClass, "Enabled");

		ecs::Classes::Property<&SkyboxCompute::Zenith>(skyboxComputeClass, "ZenithColor");
		ecs::Classes::Property<&SkyboxCompute::Horizon>(skyboxComputeClass, "HorizonColor");
		ecs::Classes::Property<&SkyboxCompute::Ground>(skyboxComputeClass, "GroundColor");
		ecs::Classes::ClampedProperty<&SkyboxCompute::SunSize, 0.0f, 0.25f>(skyboxComputeClass, "SunSize");
		ecs::Classes::Property<&SkyboxCompute::Seed>(skyboxComputeClass, "Seed");
		ecs::Classes::Computed(
			skyboxComputeClass,
			EnumFieldProperty<SkyboxCompute, &SkyboxCompute::Shader, SkyboxComputeShaderEnum>("Shader")
		);
		ecs::Classes::Property<&SkyboxCompute::Enabled>(skyboxComputeClass, "Enabled");

		ecs::Classes::ClampedProperty<&CloudCompute::CellSize, 0.001f, 4.0f>(cloudComputeClass, "CellSize");
		ecs::Classes::ClampedProperty<&CloudCompute::Detail, 0.0f, 1.0f>(cloudComputeClass, "Detail");
		ecs::Classes::ClampedProperty<&CloudCompute::Height, 0.0f, 1.0f>(cloudComputeClass, "Height");
		ecs::Classes::ClampedProperty<&CloudCompute::Thickness, 0.001f, 1.0f>(cloudComputeClass, "Thickness");
		ecs::Classes::Property<&CloudCompute::Seed>(cloudComputeClass, "Seed");
		ecs::Classes::Property<&CloudCompute::Steps>(cloudComputeClass, "Steps");
		ecs::Classes::Computed(
			cloudComputeClass,
			EnumFieldProperty<CloudCompute, &CloudCompute::Shader, CloudComputeShaderEnum>("Shader")
		);
		ecs::Classes::ClampedProperty<&CloudCompute::Scattering, 0.0f, 1.0f>(cloudComputeClass, "Scattering");
		ecs::Classes::Property<&CloudSource::Source>(cloudComputeClass, "Source");
		// A `WeatherCompute` has settings of the same names in its own row, and declares
		// them over these.
		// Saved whenever the cloud has settings of its own, so that ones left at their
		// defaults still replace the weather's in the loaded world.
		PropertyDescriptor shadowsEnabled =
			CloudRowProperty<CloudShadows, &CloudShadows::Enabled>("ShadowsEnabled");
		shadowsEnabled.DocumentsPresence = true;
		ecs::Classes::Computed(cloudComputeClass, shadowsEnabled);
		ecs::Classes::Computed(
			cloudComputeClass, CloudRowProperty<CloudShadows, &CloudShadows::Strength>("ShadowStrength")
		);
		ecs::Classes::Computed(
			cloudComputeClass,
			CloudRowProperty<CloudShadows, &CloudShadows::DistanceMetres>("ShadowDistanceMetres")
		);
		ecs::Classes::Computed(
			cloudComputeClass, CloudRowProperty<CloudShadows, &CloudShadows::Resolution>("ShadowResolution")
		);
		ecs::Classes::Computed(
			cloudComputeClass, CloudRowProperty<CloudShadows, &CloudShadows::Cascades>("ShadowCascades")
		);
		ecs::Classes::Computed(
			cloudComputeClass,
			CloudRowProperty<CloudShadows, &CloudShadows::UpdateSeconds>("ShadowUpdateSeconds")
		);

		ecs::Classes::Computed(
			cloudComputeClass, CloudRowProperty<CloudRain, &CloudRain::Enabled>("RainEnabled")
		);
		ecs::Classes::Computed(
			cloudComputeClass, CloudRowProperty<CloudRain, &CloudRain::Strength>("RainStrength")
		);

		ecs::Classes::ClampedProperty<&CloudShadows::Strength, 0.0f, 1.0f>(cloudShadowsClass, "Strength");
		ecs::Classes::Property<&CloudShadows::DistanceMetres>(cloudShadowsClass, "DistanceMetres");
		ecs::Classes::Property<&CloudShadows::Resolution>(cloudShadowsClass, "Resolution");
		ecs::Classes::Property<&CloudShadows::Cascades>(cloudShadowsClass, "Cascades");
		ecs::Classes::Property<&CloudShadows::UpdateSeconds>(cloudShadowsClass, "UpdateSeconds");
		ecs::Classes::Property<&CloudShadows::Enabled>(cloudShadowsClass, "Enabled");

		ecs::Classes::Property<&Volume::Colour>(volumeClass, "Color");
		ecs::Classes::Property<&Volume::HalfExtent>(volumeClass, "Bounds");
		ecs::Classes::Property<&Volume::Density>(volumeClass, "Density");
		ecs::Classes::Property<&Volume::Extinction>(volumeClass, "Extinction");
		ecs::Classes::ClampedProperty<&Volume::Falloff, 0.0f, 1.0f>(volumeClass, "Falloff");
		ecs::Classes::Property<&Volume::NoiseScale>(volumeClass, "NoiseScale");
		ecs::Classes::ClampedProperty<&Volume::NoiseStrength, 0.0f, 1.0f>(volumeClass, "NoiseStrength");
		ecs::Classes::Property<&Volume::Steps>(volumeClass, "Steps");
		ecs::Classes::Property<&Volume::ShadowSteps>(volumeClass, "ShadowSteps");
		ecs::Classes::Property<&Volume::Seed>(volumeClass, "Seed");
		ecs::Classes::Computed(
			volumeClass, EnumFieldProperty<Volume, &Volume::Shape, VolumeShapeEnum>("Shape")
		);
		ecs::Classes::ClampedProperty<&Volume::Scattering, 0.0f, 1.0f>(volumeClass, "Scattering");
		ecs::Classes::Property<&VolumeSource::Source>(volumeClass, "Source");
		ecs::Classes::Property<&VolumeSource::Scale>(volumeClass, "SourceScale");
		ecs::Classes::Computed(
			volumeClass,
			EnumFieldProperty<VolumeSource, &VolumeSource::Channel, VolumeChannelEnum>("SourceChannel")
		);
		ecs::Classes::Property<&Volume::Enabled>(volumeClass, "Enabled");

		using Particles = PhysicalParticleField;
		ecs::Classes::Property<&Particles::Colour>(physicalParticleClass, "Color");
		ecs::Classes::Property<&Particles::HalfExtent>(physicalParticleClass, "Bounds");
		ecs::Classes::Property<&Particles::Velocity>(physicalParticleClass, "Velocity");
		ecs::Classes::Property<&Particles::Acceleration>(physicalParticleClass, "Acceleration");
		ecs::Classes::ClampedProperty<&Particles::Rate, 0.0f, 100000.0f>(physicalParticleClass, "Rate");
		ecs::Classes::ClampedProperty<&Particles::Lifetime, 0.0f, MAX_PHYSICAL_PARTICLE_LIFETIME>(
			physicalParticleClass, "Lifetime"
		);
		ecs::Classes::ClampedProperty<&Particles::Radius, 0.001f, 4.0f>(physicalParticleClass, "Radius");
		ecs::Classes::ClampedProperty<&Particles::Restitution, 0.0f, 1.0f>(
			physicalParticleClass, "Restitution"
		);
		ecs::Classes::ClampedProperty<&Particles::Jitter, 0.0f, 1000.0f>(physicalParticleClass, "Jitter");
		ecs::Classes::Property<&Particles::MaxParticles>(physicalParticleClass, "MaxParticles");
		ecs::Classes::Property<&Particles::Seed>(physicalParticleClass, "Seed");
		ecs::Classes::Property<&Particles::MaxEventsPerStep>(physicalParticleClass, "MaxEventsPerStep");
		ecs::Classes::Computed(
			physicalParticleClass,
			EnumFieldProperty<Particles, &Particles::Response, ParticleResponseEnum>("Response")
		);
		ecs::Classes::Property<&Particles::Enabled>(physicalParticleClass, "Enabled");
		ecs::Classes::Property<&PhysicalParticleSource::Source>(physicalParticleClass, "Source");
		ecs::Classes::Property<&PhysicalParticleSource::Scale>(physicalParticleClass, "SourceScale");
		ecs::Classes::ClampedProperty<&PhysicalParticleSource::WindResponse, 0.0f, 100.0f>(
			physicalParticleClass, "WindResponse"
		);
		ecs::Classes::Computed(
			physicalParticleClass,
			EnumFieldProperty<PhysicalParticleSource, &PhysicalParticleSource::Channel, ParticleChannelEnum>(
				"SourceChannel"
			)
		);

		ecs::Classes::Property<&ShaderLens::Shader>(shaderLensClass, "Shader");
		ecs::Classes::ClampedProperty<&ShaderLens::Radius, 0.001f, 1000000.0f>(shaderLensClass, "Radius");
		ecs::Classes::ClampedProperty<&ShaderLens::InnerRadius, 0.0f, 1000000.0f>(
			shaderLensClass, "InnerRadius"
		);
		ecs::Classes::ClampedProperty<&ShaderLens::Falloff, 0.0f, 1.0f>(shaderLensClass, "Falloff");
		ecs::Classes::Property<&ShaderLens::Strength>(shaderLensClass, "Strength");
		ecs::Classes::Property<&ShaderLens::Spin>(shaderLensClass, "Spin");
		ecs::Classes::Property<&ShaderLens::Priority>(shaderLensClass, "Priority");
		ecs::Classes::Computed(
			shaderLensClass, EnumFieldProperty<ShaderLens, &ShaderLens::Shape, LensShapeEnum>("Shape")
		);
		ecs::Classes::Property<&ShaderLens::Enabled>(shaderLensClass, "Enabled");
		ecs::Classes::Property<&ShaderLens::InnerRadius>(gravitationalLensClass, "HorizonRadius");
		ecs::Classes::Property<&ShaderLens::Radius>(gravitationalLensClass, "WarpRadius");

		ecs::Classes::Property<&AtmosphereProcedural::PlanetRadius>(
			atmosphereProceduralClass, "PlanetRadius"
		);
		ecs::Classes::Property<&AtmosphereProcedural::Height>(atmosphereProceduralClass, "AtmosphereHeight");
		ecs::Classes::Property<&AtmosphereProcedural::Rayleigh>(atmosphereProceduralClass, "Rayleigh");
		ecs::Classes::Property<&AtmosphereProcedural::Mie>(atmosphereProceduralClass, "Mie");
		ecs::Classes::Property<&AtmosphereProcedural::Samples>(atmosphereProceduralClass, "Samples");
		ecs::Classes::Computed(
			atmosphereProceduralClass,
			EnumFieldProperty<
				AtmosphereProcedural,
				&AtmosphereProcedural::Shader,
				AtmosphereProceduralShaderEnum>("Shader")
		);
		ecs::Classes::Property<&AtmosphereProcedural::Enabled>(
			atmosphereProceduralClass, "ProceduralEnabled"
		);

		// **Every constraint property is on the base class**, which is the
		// other half of the one-component design: the six classes differ by
		// a prototype row and nothing else, so declaring a property per class
		// would be the same declaration seven times.
		//
		// **`Enum.ConstraintMotion` is registered and no property projects
		// it, deliberately.** The six modes are what the class already said,
		// and a per-axis property would let an author turn a
		// `HingeConstraint` into something that is not a hinge while it still
		// answered `IsA("HingeConstraint")`.
		ecs::Classes::Computed(constraintClass, Attachment0Property());
		ecs::Classes::Computed(constraintClass, Attachment1Property());
		ecs::Classes::Computed(constraintClass, ConstraintEnabledProperty());
		ecs::Classes::Property<&Constraint::Target>(constraintClass, "Target");
		// The caps are far past any useful number and keep infinity, which an
		// author writes for "no limit", out of the solver.
		constexpr float LARGEST = 1.0e12f;
		ecs::Classes::ClampedProperty<&Constraint::Stiffness, 0.0f, LARGEST>(constraintClass, "Stiffness");
		ecs::Classes::ClampedProperty<&Constraint::Damping, 0.0f, LARGEST>(constraintClass, "Damping");
		ecs::Classes::ClampedProperty<&Constraint::MaxForce, 0.0f, LARGEST>(constraintClass, "MaxForce");
		ecs::Classes::ClampedProperty<&Constraint::MaxTorque, 0.0f, LARGEST>(constraintClass, "MaxTorque");
		ecs::Classes::Computed(
			constraintClass,
			EnumFieldProperty<Constraint, &Constraint::LinearActuator, ActuatorTypeEnum>("LinearActuator")
		);
		ecs::Classes::Computed(
			constraintClass,
			EnumFieldProperty<Constraint, &Constraint::AngularActuator, ActuatorTypeEnum>("AngularActuator")
		);
		ecs::Classes::ClampedProperty<&Constraint::LinearVelocity, -10000.0f, 10000.0f>(
			constraintClass, "LinearVelocity"
		);
		ecs::Classes::ClampedProperty<&Constraint::AngularVelocity, -1000.0f, 1000.0f>(
			constraintClass, "AngularVelocity"
		);
		ecs::Classes::Property<&Constraint::DisableCollisions>(constraintClass, "DisableCollisions");
		ecs::Classes::ClampedProperty<&Constraint::BreakForce, 0.0f, LARGEST>(constraintClass, "BreakForce");
		ecs::Classes::ClampedProperty<&Constraint::BreakTorque, 0.0f, LARGEST>(
			constraintClass, "BreakTorque"
		);
		ecs::Classes::Computed(constraintClass, ConstraintBrokenProperty());
		ecs::Classes::Computed(constraintClass, ConstraintLimitsEnabledProperty());
		ecs::Classes::Computed(constraintClass, LinearLimitProperty(false));
		ecs::Classes::Computed(constraintClass, LinearLimitProperty(true));
		ecs::Classes::Computed(constraintClass, AngularLimitProperty(false));
		ecs::Classes::Computed(constraintClass, AngularLimitProperty(true));
		ecs::Classes::Computed(constraintClass, ConstraintActiveProperty());

		ecs::Classes::Property<&JointInstance::Part0>(jointInstanceClass, "Part0");
		ecs::Classes::Property<&JointInstance::Part1>(jointInstanceClass, "Part1");
		ecs::Classes::Property<&JointInstance::C0>(jointInstanceClass, "C0");
		ecs::Classes::Property<&JointInstance::C1>(jointInstanceClass, "C1");
		ecs::Classes::Property<&JointInstance::Enabled>(jointInstanceClass, "Enabled");
		ecs::Classes::Computed(jointInstanceClass, RigidLinkActiveProperty<JointInstance>());

		ecs::Classes::Computed(motorClass, MotorTransformProperty());

		ecs::Classes::Property<&WeldConstraint::Part0>(weldConstraintClass, "Part0");
		ecs::Classes::Property<&WeldConstraint::Part1>(weldConstraintClass, "Part1");
		ecs::Classes::Property<&WeldConstraint::Enabled>(weldConstraintClass, "Enabled");
		ecs::Classes::Computed(weldConstraintClass, RigidLinkActiveProperty<WeldConstraint>());

		TagDeclaredProperties(pvInstance, core::Name("Transform"));
		for (const ecs::ClassId owner : {basePart, part, meshPart, skinnedMeshPart, spawnLocation})
			TagDeclaredProperties(owner, core::Name("Geometry"));
		TagDeclaredProperties(skinnedMeshPart, core::Name("Animation"));
		TagDeclaredProperties(cameraClass, core::Name("Camera"));
		TagDeclaredProperties(surfaceCameraClass, core::Name("Rendering"));
		TagDeclaredProperties(soundClass, core::Name("Audio"));
		TagDeclaredProperties(attachmentClass, core::Name("Transform"));
		TagDeclaredProperties(materialClass, core::Name("PBR"));
		TagDeclaredProperties(humanoidClass, core::Name("Character"));
		TagDeclaredProperties(toolClass, core::Name("Behavior"));
		for (const ecs::ClassId owner : {lightClass, spotLightClass, surfaceLightClass})
			TagDeclaredProperties(owner, core::Name("Lighting"));
		for (const ecs::ClassId owner :
			 {valueBase,
			  stringValue,
			  localizationTable,
			  boolValue,
			  cframeValue,
			  color3Value,
			  intValue,
			  numberValue,
			  objectValue,
			  vector3Value})
			TagDeclaredProperties(owner, core::Name("Data"));
		for (const ecs::ClassId owner :
			 {boneClass, rigKeypointClass, animationBufferClass, animationClass, animatorClass, trackClass})
			TagDeclaredProperties(owner, core::Name("Animation"));
		for (const ecs::ClassId owner :
			 {atmosphereClass,
			  atmosphereComponentClass,
			  atmosphereProceduralClass,
			  cloudComputeClass,
			  skyboxTexturesClass,
			  skyboxComputeClass})
			TagDeclaredProperties(owner, core::Name("Environment"));
		for (const ecs::ClassId owner : {volumeClass, shaderLensClass, gravitationalLensClass})
			TagDeclaredProperties(owner, core::Name("Rendering"));
		for (const ecs::ClassId owner :
			 {constraintClass,
			  ballClass,
			  hingeClass,
			  prismaticClass,
			  cylindricalClass,
			  ropeClass,
			  springClass,
			  jointInstanceClass,
			  weldClass,
			  motorClass,
			  weldConstraintClass})
			TagDeclaredProperties(owner, core::Name("Physics"));
		TagDeclaredProperties(vectorField2D, core::Name("Physics"));
		TagDeclaredProperties(vectorField3D, core::Name("Physics"));
		TagDeclaredProperties(gpuParticleFieldClass, core::Name("Particles"));

		for (const std::string_view property : {"CFrame", "Position", "Orientation", "PivotOffset"})
			TagProperty(pvInstance, property, "Transform");
		TagProperty(basePart, "Size", "Geometry");
		for (const std::string_view property : {"Color", "Transparency", "LocalTransparency"})
			TagProperty(basePart, property, "Appearance");
		for (const std::string_view property :
			 {"AffordanceId", "AffordanceKind", "AffordanceEnabled", "Locked"})
			TagProperty(basePart, property, "Behavior");
		for (const std::string_view property :
			 {"Visible",
			  "RenderFeatureEnableMask",
			  "RenderFeatureDisableMask",
			  "ComputeEffectNode",
			  "PostProcessEffectNode",
			  "CastShadow"})
			TagProperty(basePart, property, "Rendering");
		for (const std::string_view property :
			 {"CanCollide",		"CanTouch",			  "CanQuery",		"Anchored",
			  "Kinematic",		"CollisionGroup",	  "CollisionShape", "CollisionGeometry",
			  "Material",		"SurfaceName",		  "Mass",			"CustomPhysicalProperties",
			  "Density",		"Friction",			  "Elasticity",		"LinearDamping",
			  "AngularDamping", "CollisionDetection", "BreakImpulse",	"BreakStress",
			  "BreakStressTime"})
			TagProperty(basePart, property, "Physics");
		for (const std::string_view property :
			 {"AlphaCutoff", "AlphaMode", "SurfaceColor", "EmissiveTint", "EmissiveStrength"})
			TagProperty(basePart, property, "PBR");
		TagProperty(basePart, "ResampleMode", "Rendering");
		TagProperty(basePart, "MaterialInstance", "Material");

		for (const std::string_view property : {"MaterialTexture0", "MaterialTexture1", "MaterialParameters"})
			TagProperty(meshPart, property, "Material");
		TagProperty(part, "Shape", "Geometry");
		for (const std::string_view property : {"MeshId", "TrianglesCount"})
			TagProperty(meshPart, property, "Geometry");
		for (const std::string_view property :
			 {"Lod1MeshId",
			  "Lod2MeshId",
			  "Lod3MeshId",
			  "Lod1Ratio",
			  "Lod2Ratio",
			  "Lod3Ratio",
			  "LodTargetQuadArea",
			  "LodBillboardTexture",
			  "AutoLod1MeshId",
			  "AutoLod2MeshId",
			  "AutoLod3MeshId",
			  "AutoLodBillboardTexture",
			  "CustomLod1MeshId",
			  "CustomLod2MeshId",
			  "CustomLod3MeshId",
			  "CustomLod1Ratio",
			  "CustomLod2Ratio",
			  "CustomLod3Ratio",
			  "CustomLodTargetQuadArea",
			  "CustomLodBillboardTexture",
			  "CustomLodLevels"})
			TagProperty(meshPart, property, "LOD");
		// The inheritable policy declared for containers and parts alike. The
		// `Geometry` sweep above reaches `BasePart`'s copies, so they are put back.
		for (const std::string_view property :
			 {"AutoLodEnabled",
			  "AutoLodStrategy",
			  "AutoLodLevels",
			  "AutoLod1Ratio",
			  "AutoLod2Ratio",
			  "AutoLod3Ratio",
			  "AutoLodTargetQuadArea",
			  "Lod1Distance",
			  "Lod2Distance",
			  "Lod3Distance",
			  "LODHideDistance"})
			TagProperty(basePart, property, "LOD");
		for (const std::string_view property : {"TeamColor", "Forced"})
			TagProperty(spawnLocation, property, "Player");
		for (const std::string_view property : {"Neutral", "Enabled"})
			TagProperty(spawnLocation, property, "Behavior");

		for (const std::string_view property :
			 {"CameraSubject",
			  "CameraType",
			  "Projection",
			  "OrthographicSize",
			  "ObliqueAngle",
			  "ObliqueDepth",
			  "ObliqueDistance",
			  "CameraSubjectAutomatic",
			  "NearPlaneZ",
			  "FarPlaneZ",
			  "MaxImageWidth",
			  "MaxImageHeight",
			  "ImageWidth",
			  "ImageHeight"})
			TagProperty(cameraClass, property, "Camera");
		for (const std::string_view property :
			 {"RenderFeatureEnableMask", "RenderFeatureDisableMask", "ShowTags", "HideTags"})
			TagProperty(cameraClass, property, "Rendering");
		TagProperty(cameraClass, "SurfaceSize", "Geometry");
		TagProperty(surfaceCameraClass, "ImageTransparency", "Appearance");
		TagProperty(surfaceCameraClass, "FPS", "Rendering");
		for (const std::string_view property : {"Face", "Effect"})
			TagProperty(surfaceCameraClass, property, "Rendering");
		TagProperty(surfaceCameraClass, "TagFilter", "Behavior");
		TagProperty(materialClass, "MaterialId", "Identity");
		TagProperty(materialClass, "Shader", "Rendering");

		// The grade every piece of non-camera content can carry, and the shader
		// content other than a material's parts is drawn with.
		for (const ecs::ClassId graded :
			 {materialClass, cloudComputeClass, physicalParticleClass, gpuParticleFieldClass}) {
			ecs::Classes::Computed(graded, ContentEffectProperty());
			TagProperty(graded, "Effect", "Rendering");
		}
		ecs::Classes::Computed(physicalParticleClass, ContentShaderProperty());
		TagProperty(physicalParticleClass, "Shader", "Rendering");
		for (const ecs::ClassId hooked : {cloudComputeClass, gpuParticleFieldClass}) {
			ecs::Classes::Computed(hooked, ContentShaderProperty("ContentShader"));
			TagProperty(hooked, "ContentShader", "Rendering");
		}
		for (const std::string_view property : {"Enabled", "Shadows"})
			TagProperty(lightClass, property, "Behavior");
		for (const std::string_view property : {"Angle", "Face"}) {
			TagProperty(spotLightClass, property, "Lighting");
			TagProperty(surfaceLightClass, property, "Lighting");
		}
		TagProperty(toolClass, "Grip", "Transform");
		for (const std::string_view property : {"Enabled", "ManualActivationOnly"})
			TagProperty(toolClass, property, "Behavior");
		for (const std::string_view property : {"RigId", "JointCount"})
			TagProperty(skinnedMeshPart, property, "Animation");
		for (const std::string_view property : {"Color"}) {
			TagProperty(atmosphereClass, property, "Lighting");
			TagProperty(cloudComputeClass, property, "Lighting");
		}
		for (const std::string_view property :
			 {"ShadowsEnabled",
			  "ShadowStrength",
			  "ShadowDistanceMetres",
			  "ShadowResolution",
			  "ShadowCascades",
			  "ShadowUpdateSeconds"})
			TagProperty(cloudComputeClass, property, "Shadows");
		for (const std::string_view property : {"Enabled"}) {
			TagProperty(cloudComputeClass, property, "Behavior");
			TagProperty(skyboxTexturesClass, property, "Behavior");
			TagProperty(skyboxComputeClass, property, "Behavior");
			TagProperty(volumeClass, property, "Behavior");
			TagProperty(shaderLensClass, property, "Behavior");
			TagProperty(atmosphereProceduralClass, "ProceduralEnabled", "Behavior");
		}
		for (const std::string_view property : {"ZenithColor", "HorizonColor", "GroundColor"})
			TagProperty(skyboxComputeClass, property, "Lighting");
		TagProperty(volumeClass, "Bounds", "Geometry");

		ecs::Classes::Document(boneClass, BONE_PROPERTY_DOCS);
		ecs::Classes::Document(rigKeypointClass, RIG_KEYPOINT_PROPERTY_DOCS);
		ecs::Classes::Document(skinnedMeshPart, SKINNED_MESH_PART_PROPERTY_DOCS);
		ecs::Classes::Document(animationBufferClass, ANIMATION_BUFFER_PROPERTY_DOCS);
		ecs::Classes::Document(animationClass, ANIMATION_PROPERTY_DOCS);
		ecs::Classes::Document(animatorClass, ANIMATOR_PROPERTY_DOCS);
		ecs::Classes::Document(trackClass, ANIMATION_TRACK_PROPERTY_DOCS);
		ecs::Classes::Document(atmosphereClass, ATMOSPHERE_PROPERTY_DOCS);
		ecs::Classes::Document(cloudComputeClass, CLOUD_COMPUTE_PROPERTY_DOCS);
		ecs::Classes::Document(skyboxTexturesClass, SKYBOX_TEXTURES_PROPERTY_DOCS);
		ecs::Classes::Document(skyboxComputeClass, SKYBOX_COMPUTE_PROPERTY_DOCS);
		ecs::Classes::Document(cloudShadowsClass, CLOUD_SHADOWS_PROPERTY_DOCS);
		ecs::Classes::Document(volumeClass, VOLUME_PROPERTY_DOCS);
		ecs::Classes::Document(physicalParticleClass, PHYSICAL_PARTICLE_FIELD_PROPERTY_DOCS);
		ecs::Classes::Document(shaderLensClass, SHADER_LENS_PROPERTY_DOCS);
		ecs::Classes::Document(gravitationalLensClass, GRAVITATIONAL_LENS_PROPERTY_DOCS);
		ecs::Classes::Document(atmosphereProceduralClass, ATMOSPHERE_PROCEDURAL_PROPERTY_DOCS);
		ecs::Classes::Document(constraintClass, CONSTRAINT_PROPERTY_DOCS);
		ecs::Classes::Document(jointInstanceClass, JOINT_INSTANCE_PROPERTY_DOCS);
		ecs::Classes::Document(motorClass, MOTOR_PROPERTY_DOCS);
		ecs::Classes::Document(weldConstraintClass, WELD_CONSTRAINT_PROPERTY_DOCS);
		ecs::Classes::Document(materialClass, MATERIAL_CONTENT_PROPERTY_DOCS);
		ecs::Classes::Document(gpuParticleFieldClass, GPU_PARTICLE_FIELD_CONTENT_PROPERTY_DOCS);
	}

	void RegisterLightEmitterProperties(ecs::ClassId lightEmitterClass) {
		ecs::Classes::Property<&LightEmitter::Colour>(lightEmitterClass, "Color");
		ecs::Classes::ClampedProperty<&LightEmitter::Brightness, 0.0f, 10000.0f>(
			lightEmitterClass, "Brightness"
		);
		ecs::Classes::ClampedProperty<&LightEmitter::Range, 0.0f, 1000000.0f>(lightEmitterClass, "Range");
		ecs::Classes::Computed(
			lightEmitterClass,
			EnumFieldProperty<LightEmitter, &LightEmitter::ShapeStyle, LightEmitterShapeStyleEnum>(
				"ShapeStyle"
			)
		);
		ecs::Classes::Property<&LightEmitter::Enabled>(lightEmitterClass, "Enabled");
		TagDeclaredProperties(lightEmitterClass, core::Name("Lighting"));
		TagProperty(lightEmitterClass, "ShapeStyle", "Geometry");
		TagProperty(lightEmitterClass, "Enabled", "Behavior");
		ecs::Classes::Document(lightEmitterClass, LIGHT_EMITTER_PROPERTY_DOCS);
	}
}
