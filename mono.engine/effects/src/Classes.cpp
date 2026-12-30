#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/ContentEffect.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <initializer_list>
#include <string_view>
#include <type_traits>
#include <utility>

namespace engine::effects {

	namespace {
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;

		void TagDeclaredProperties(ecs::ClassId owner, core::Name tag) {
			const auto properties = ecs::Classes::Describe(owner).Properties;
			for (const PropertyDescriptor &property : properties) {
				(void)ecs::Classes::SetPropertiesTag(owner, property.Spelling, tag);
			}
		}

		void TagProperty(ecs::ClassId owner, std::string_view property, std::string_view tag) {
			const bool tagged = ecs::Classes::SetPropertiesTag(owner, property, core::Name(tag));
			if (!tagged) {
				assert(tagged && "property group must name a declaration on its owner class");
			}
		}

		// The enum names, interned once each.
		//
		// `scene::Part.cpp`'s `NormalIdEnum` states the rule: constructing a
		// `core::Name` from a literal takes the process-wide registry mutex and
		// hashes a string, and a property getter read every frame by a properties
		// panel is exactly the loop that must not do it.
		const core::Name &OrientationEnum() {
			static const core::Name name("ParticleOrientation");
			return name;
		}

		const core::Name &ShapeEnum() {
			static const core::Name name("ParticleEmitterShape");
			return name;
		}

		const core::Name &ShapeStyleEnum() {
			static const core::Name name("ParticleEmitterShapeStyle");
			return name;
		}

		const core::Name &ShapeDirectionEnum() {
			static const core::Name name("ParticleEmitterShapeInOut");
			return name;
		}

		const core::Name &InterfaceShapeEnum() {
			static const core::Name name("ParticleEmitter2DShape");
			return name;
		}
		const core::Name &InterfaceAimEnum() {
			static const core::Name name("ParticleEmitter2DMode");
			return name;
		}
		const core::Name &ParticleBlendEnum() {
			static const core::Name name("ParticleBlendMode");
			return name;
		}

		const core::Name &FlipbookLayoutEnum() {
			static const core::Name name("ParticleFlipbookLayout");
			return name;
		}

		const core::Name &FlipbookModeEnum() {
			static const core::Name name("ParticleFlipbookMode");
			return name;
		}

		const core::Name &NormalIdEnum() {
			static const core::Name name("NormalId");
			return name;
		}

		const core::Name &DecalReceiversEnum() {
			static const core::Name name("DecalReceivers");
			return name;
		}

		const core::Name &DecalShapeEnum() {
			static const core::Name name("DecalShape");
			return name;
		}

		const core::Name &EffectTriggerEnum() {
			static const core::Name name("EffectTrigger");
			return name;
		}

		// One enum property over one `uint8_t` field of `ParticleEmitter`.
		//
		// **A template where `scene::Part.cpp` writes each one out**, and the
		// difference is the count: there are seven here against two there, and
		// seven copies of the same thirty lines differing only in a member pointer
		// is the duplication `AGENTS.md` calls the most expensive kind of debt.
		// What is given up is that `Reads` and `Writes` no longer name a component
		// per property in readable text - they are the same component for all
		// seven, which is the fact that makes the template safe.
		//
		// **The enum's name arrives as a second template argument and not as a
		// parameter**, and that is forced rather than stylistic:
		// `PropertyDescriptor::Get` and `Set` are raw function pointers, so the
		// generated conversions have to be captureless - the same constraint that
		// makes `Classes::Property` take its member as a template argument. A
		// pointer to the interning accessor is a compile-time constant, so it
		// bakes into the generated function and the descriptor stays a pointer.
		template <class Component, auto Member, const core::Name &(*EnumOf)()>
		PropertyDescriptor EnumProperty(std::string_view name) {
			using Enum = std::remove_reference_t<decltype(std::declval<Component &>().*Member)>;

			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Enum;
			property.EnumName = EnumOf();
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				*static_cast<core::Name *>(out) =
					ecs::EnumTable::MemberAt(EnumOf(), static_cast<size_t>(component->*Member));
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Component *component = store.GetMutable<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(EnumOf(), *static_cast<const core::Name *>(value), ordinal)) {
					// Refused where it was written, rather than landing in the
					// component as a value nobody chose. The script sees a
					// failed assignment and nothing says which name was wrong.
					ENGINE_DEBUG(
						"'{}' is not a member of this enum; the property is unchanged",
						static_cast<const core::Name *>(value)->Text()
					);
					return false;
				}
				component->*Member = static_cast<Enum>(ordinal);
				return true;
			};

			return property;
		}
	}

	namespace {
		template <class Component, auto Member, int32_t Low, int32_t High>
		PropertyDescriptor ClampedIntegerProperty(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				*static_cast<int32_t *>(out) = component->*Member;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Component *component = store.GetMutable<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				component->*Member = std::clamp(*static_cast<const int32_t *>(value), Low, High);
				return true;
			};
			return property;
		}

		// A property of the emitter's `ParticleMesh`, which the first write adds. An
		// emitter without one reads the value a new one would have.
		template <auto Member> PropertyDescriptor MeshProperty(std::string_view name) {
			using Value = std::remove_reference_t<decltype(std::declval<ParticleMesh &>().*Member)>;
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = std::is_same_v<Value, core::Name>	   ? PropertyType::Name
							: std::is_same_v<Value, core::Vector3> ? PropertyType::Vector3
							: std::is_same_v<Value, bool>		   ? PropertyType::Bool
																   : PropertyType::Float;
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ParticleMesh>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const ParticleMesh *mesh = store.Get<ParticleMesh>(instance);
				*static_cast<Value *>(out) = mesh == nullptr ? ParticleMesh{}.*Member : mesh->*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				ParticleMesh mesh;
				if (const ParticleMesh *existing = store.Get<ParticleMesh>(instance)) mesh = *existing;
				Value next = *static_cast<const Value *>(value);
				if constexpr (std::is_same_v<Value, float>) {
					// Roughness and metalness are shares, the other two distances.
					const bool share =
						Member == &ParticleMesh::Roughness || Member == &ParticleMesh::Metalness;
					if (!std::isfinite(next)) return false;
					next = std::clamp(next, 0.0f, share ? 1.0f : 100000.0f);
				}
				mesh.*Member = next;
				store.Set(instance, mesh);
				return true;
			};
			return property;
		}

		// How many of the grid's cells hold a frame, as a number a script writes.
		//
		// **A conversion, because `uint16_t` is not a `PropertyType`.** The storage
		// is two bytes for 256 frames, but `Classes::TypeOf` has cases for 32- and
		// 64-bit integers and none for a halfword, so a generated property over this field is `Opaque` and
		// its setter refuses every write. That is not a compile error and not a load error: it surfaces as
		// `'FlipbookFrames' cannot take that value` the first time a scene sets it, which is exactly how it
		// was found.
		//
		// So the value that crosses is an `int32` and the storage stays compact,
		// which is the same shape `Size` has against `Bounds::HalfExtent`: a
		// property is a conversion, and this is one.
		//
		// **Clamped rather than refused**, which is `ClampedProperty`'s own
		// argument - a count has an obvious nearest meaning outside its range, and
		// a scene computing one off a decoded frame count should be corrected
		// rather than stopped.
		PropertyDescriptor FlipbookFramesProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("FlipbookFrames");
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ParticleEmitter>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const ParticleEmitter *emitter = store.Get<ParticleEmitter>(instance);
				if (emitter == nullptr) {
					return false;
				}
				*static_cast<int32_t *>(out) = emitter->FlipbookFrames;
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				ParticleEmitter *emitter = store.GetMutable<ParticleEmitter>(instance);
				if (emitter == nullptr) {
					return false;
				}

				// Zero is "the whole grid" and is the default, so the low bound is
				// zero rather than one. Four thousand and ninety-six is the widest grid drawn.
				const int32_t wanted = *static_cast<const int32_t *>(value);
				emitter->FlipbookFrames = static_cast<uint16_t>(std::clamp(wanted, 0, 4096));
				return true;
			};

			return property;
		}

		// What each property does, shown when Studio's name cell is hovered.
		// One table per class, applied by `RegisterTree` after the declarations.
		constexpr ecs::PropertyDoc EMITTER_PROPERTY_DOCS[] = {
			{"Size",
			 "Particle size over its life, in metres. An envelope makes each one that much larger or "
			 "smaller."},
			{"Transparency", "How see-through a particle is over its life, 0 solid to 1 invisible."},
			{"Squash", "Stretch over its life: positive is taller, negative is wider, 0 is square."},
			{"Color", "Particle colour over its life, multiplied by the texture."},
			{"Lifetime", "How long each particle lives, in seconds, picked from the range."},
			{"Speed", "Launch speed, in metres per second, picked from the range."},
			{"Rotation", "Starting angle, in degrees, picked from the range."},
			{"RotSpeed", "Spin rate, in degrees per second, picked from the range."},
			{"FlipbookFramerate",
			 "Flipbook cells per second; 0 uses the texture's rate. Ignored by OneShot."},
			{"Acceleration", "Constant acceleration on every particle, in metres per second squared."},
			{"SpreadAngle", "Width of the emission cone on two axes, in degrees."},
			{"Texture", "The texture each particle is drawn with; none draws a plain square."},
			{"MaxParticles", "Most particles alive at once; 0 derives it from the rates and lifetime."},
			{"Rate", "Particles emitted per second while enabled."},
			{"RateOverDistance", "Particles emitted per metre the parent moves; 0 turns this off."},
			{"Drag", "Fraction of speed lost per second."},
			{"MaxSpeed", "Speed limit, in metres per second; 0 means no limit."},
			{"NoiseStrength", "Strength of the procedural noise force; 0 turns it off."},
			{"NoiseFrequency", "Spatial frequency of the noise force; higher gives smaller swirls."},
			{"NoiseScrollSpeed", "How fast the noise pattern moves through time."},
			{"RadialAcceleration",
			 "Acceleration away from the emitter, in metres per second squared; negative pulls in."},
			{"TangentialAcceleration",
			 "Orbit acceleration around the emitter's up axis; negative reverses it."},
			{"VelocityInheritance",
			 "Share of the parent's velocity a new particle keeps, 0 to 1. With TrailOf, of the particle "
			 "it "
			 "is laid along."},
			{"LightEmission", "Blend from normal alpha towards additive glow, 0 to 1."},
			{"LightInfluence", "How much world lighting tints particles, 0 to 1."},
			{"Brightness",
			 "Multiplier on the emitted colour. Above 1 it is brighter than white, and blooms."},
			{"Flicker", "How far each particle's brightness falls and rises by itself, 0 to 1."},
			{"FlickerRate", "How many times a second it does."},
			{"ShapePartial", "Share of the shape that does not emit, 0 uses all of it."},
			{"TimeScale", "Multiplies Rate; 0 emits nothing. Live particles keep their own speed."},
			{"ZOffset", "Moves particles towards the camera at draw time, in metres, to fix sorting."},
			{"FlipbookFrames",
			 "How many grid cells hold frames; 0 asks the texture, then uses the whole grid."},
			{"FlipbookStartRandom", "Start each particle on a random flipbook cell."},
			{"LockedToPart", "Particles move with the parent after they are born."},
			{"Enabled", "Emits new particles; turning it off keeps live ones."},
			{"Additive", "Adds colour to the scene instead of blending, so no sorting is needed."},
			{"SoftParticles",
			 "Untextured particles draw as soft discs instead of squares. DepthFade softens where they "
			 "meet the scene."},
			{"DepthFade",
			 "Particles fade over this many metres in front of ground, walls and water, so no hard line "
			 "shows where they meet. 0 turns it off."},
			{"HaloSize",
			 "How many times as wide as each particle the round glow about it is. 1 or less is no glow."},
			{"HaloStrength", "How bright the glow is beside its particle, 1 as bright at its middle."},
			{"EmissionDirection", "Which face of the parent part particles leave from."},
			{"Orientation", "How each particle turns to face the viewer or follow its velocity."},
			{"Shape", "The volume particles are born in: box, sphere, cylinder or disc."},
			{"ShapeStyle", "Born throughout the shape or only on its surface."},
			{"ShapeInOut", "Whether the shape sends particles outward, inward or both."},
			{"EvenCount",
			 "Births take this many evenly spaced places in turn: a spiral over a Sphere, a ring round a "
			 "Cylinder or Disc. 0 picks places at random."},
			{"EvenTurned", "Turns every round of EvenCount births its own way."},
			{"TrailOf",
			 "Another emitter: this one lays its particles along the paths of that one's, Rate a second "
			 "along "
			 "each."},
			{"FlipbookLayout", "How the texture is split into flipbook cells."},
			{"FlipbookMode", "What the flipbook does after its last cell: loop, stop, bounce or random."},
			{"Effect", "Image grade applied to just this emitter's particles, such as thermal."},
			{"ContentShader", "Shader script whose Content hook recolours the particles."},
			{"Mesh", "Mesh drawn for each particle, lit as a solid; none draws the picture."},
			{"FarMesh", "Simpler mesh drawn when the emitter is past MeshFarDistance."},
			{"MeshSpinAxis", "World axis meshes turn about; zero tumbles each one its own way."},
			{"MeshFarDistance", "Camera distance where FarMesh takes over, in metres."},
			{"MeshMaxDistance", "Camera distance past which no mesh is drawn, in metres; 0 always draws."},
			{"MeshRoughness", "Roughness of the meshes, 0 mirror to 1 matt."},
			{"MeshMetalness", "Metalness of the meshes, 0 to 1."},
			{"MeshCastShadow", "Whether the meshes cast the sun's shadow."},
		};

		constexpr ecs::PropertyDoc BEAM_PROPERTY_DOCS[] = {
			{"Color", "Colour along the beam from Attachment0 to Attachment1."},
			{"Transparency", "How see-through the beam is along its length, 0 solid to 1 invisible."},
			{"Texture", "The texture drawn along the beam; none draws flat colour."},
			{"Attachment0", "The attachment the beam starts at."},
			{"Attachment1", "The attachment the beam ends at."},
			{"CurveSize0", "How far the curve bends out along Attachment0's axis, in metres."},
			{"CurveSize1", "How far the curve bends out along Attachment1's axis, in metres."},
			{"Width0", "Width at Attachment0, in metres."},
			{"Width1", "Width at Attachment1, in metres."},
			{"TextureSpeed", "Texture scroll speed, in texture lengths per second."},
			{"TextureLength", "Length of one texture repeat, in metres."},
			{"ZOffset", "Moves the beam towards the camera at draw time, in metres."},
			{"FaceCamera", "Turns the beam to face the camera instead of the attachments' up."},
			{"Additive", "Adds colour to the scene instead of blending."},
			{"Enabled", "Whether the beam is drawn."},
			{"Effect", "Image grade applied to just this beam, such as thermal."},
		};

		constexpr ecs::PropertyDoc TRAIL_PROPERTY_DOCS[] = {
			{"Color", "Colour from the newest point to the oldest."},
			{"Transparency", "How see-through the trail is from head to tail, 0 solid to 1 invisible."},
			{"Texture", "The texture drawn along the trail."},
			{"Attachment0", "The attachment that traces the top edge."},
			{"Attachment1", "The attachment that traces the bottom edge."},
			{"Lifetime", "How long a recorded point lasts, in seconds."},
			{"MinLength",
			 "Smallest angle between segments still drawn, in degrees; sharper turns are dropped."},
			{"TextureLength", "Length of one texture repeat, in metres."},
			{"Enabled", "Records new points; turning it off keeps what is drawn."},
			{"Additive", "Adds colour to the scene instead of blending."},
			{"Effect", "Image grade applied to just this trail, such as thermal."},
		};

		constexpr ecs::PropertyDoc DECAL_PROPERTY_DOCS[] = {
			{"Color3", "Tint multiplied into the image."},
			{"Texture", "The image projected onto the face."},
			{"Transparency", "How see-through the image is, 0 solid to 1 invisible."},
			{"ZIndex", "Draw order among images on the same face, 0 to 10; higher draws on top."},
			{"Face", "Which face of the parent part the image is on."},
		};

		constexpr ecs::PropertyDoc TEXTURE_PROPERTY_DOCS[] = {
			{"Color3", "Tint multiplied into the image."},
			{"Texture", "The image tiled across the face."},
			{"Transparency", "How see-through the image is, 0 solid to 1 invisible."},
			{"StudsPerTileU", "Width of one tile across the face, in metres."},
			{"StudsPerTileV", "Height of one tile across the face, in metres."},
			{"OffsetStudsU", "Horizontal shift of the tiling, in metres."},
			{"OffsetStudsV", "Vertical shift of the tiling, in metres."},
			{"ZIndex", "Draw order among images on the same face, 0 to 10; higher draws on top."},
			{"Face", "Which face of the parent part the image is on."},
		};

		constexpr ecs::PropertyDoc PROJECTED_DECAL_PROPERTY_DOCS[] = {
			{"Size", "Width, height and depth of the box, in metres; surfaces inside it are painted."},
			{"Color", "Tint multiplied into ColorMap."},
			{"ColorMap", "The image; its alpha masks every channel. None paints a plain shape."},
			{"NormalMap", "Normal map laid over the surface; none keeps the surface's own normal."},
			{"RoughnessMap", "Roughness texture multiplied by Roughness, used by SurfaceWeight."},
			{"MetalnessMap", "Metalness texture multiplied by Metalness, used by SurfaceWeight."},
			{"EmissiveMap", "Glow texture multiplied by EmissiveTint and EmissiveStrength."},
			{"EmissiveTint", "Colour of the glow added to the surface."},
			{"EmissiveStrength", "How bright the glow is; 0 adds none."},
			{"Transparency", "How see-through the whole decal is, 0 solid to 1 invisible."},
			{"ColorWeight", "How far the surface's colour is replaced, 0 to 1."},
			{"NormalWeight", "How strongly NormalMap applies, 0 to 1."},
			{"SurfaceWeight", "How far the surface's roughness and metalness are replaced, 0 to 1."},
			{"Flatness", "How far the surface's normal turns to the decal's axis, 0 to 1; for puddles."},
			{"Roughness", "Roughness that SurfaceWeight blends in, 0 mirror to 1 matt."},
			{"Metalness", "Metalness that SurfaceWeight blends in, 0 to 1."},
			{"DepthFade", "Share of the box's half depth over which the decal fades at both ends."},
			{"EdgeFade", "Share of the half size over which the outline fades, 0 sharp to 1."},
			{"TileSize",
			 "Metres one copy of the maps covers, unstretched on any slope; 0 lays one over the box."},
			{"HeightMix",
			 "How far it thins out by ColorMap's alpha as a height, lowest first, 0 fade to 1; above 0 "
			 "it spares plant leaves."},
			{"AngleFadeStart", "Angle between surface and decal where it starts to fade, in degrees."},
			{"AngleFadeEnd", "Angle between surface and decal where it is gone, in degrees."},
			{"FadeDistance", "Camera distance where the decal is gone, in metres; 0 never fades."},
			{"Lifetime", "Seconds shown before it fades out; 0 stays. Stamps are then removed."},
			{"FadeInTime", "Seconds to appear, when enabled or stamped."},
			{"FadeOutTime", "Seconds to disappear, when disabled, at its lifetime's end or over a limit."},
			{"SizeVariation", "Largest share a stamp's size differs by, 0 to 1."},
			{"RandomSpin", "Turns each stamp by a random angle."},
			{"ReceiverTag", "Paints only parts with this tag; empty paints any."},
			{"IgnoreTag", "Never paints parts with this tag."},
			{"SortOrder", "Draw order where decals overlap; higher is on top."},
			{"MaxStamps", "Most stamps of this decal at once; one more removes the oldest."},
			{"Receivers", "What it paints: scenery, everything, characters, or only its parent part."},
			{"Shape", "Outline the picture is cut to: the box, or the ellipse inside it."},
			{"Enabled", "Whether the decal's own box paints; its stamps always do."},
		};

		void RegisterProjectedDecal() {
			ecs::EnumTable::Register(
				DecalReceiversEnum().Text(),
				std::array<std::string_view, 4>{"Scenery", "Everything", "Characters", "ParentOnly"}
			);
			ecs::EnumTable::Register(
				DecalShapeEnum().Text(), std::array<std::string_view, 2>{"Box", "Ellipse"}
			);

			using Row = ProjectedDecal;
			const ecs::ClassId decal = ecs::Classes::Register(
				"ProjectedDecal",
				scene::AttachmentClass(),
				std::array{ecs::Components::Of<Row>(), ecs::Components::Of<DecalFade>()}
			);
			ecs::Classes::Property<&Row::Size>(decal, "Size");
			ecs::Classes::Property<&Row::Colour>(decal, "Color");
			ecs::Classes::Property<&Row::ColourMap>(decal, "ColorMap");
			ecs::Classes::Property<&Row::NormalMap>(decal, "NormalMap");
			ecs::Classes::Property<&Row::RoughnessMap>(decal, "RoughnessMap");
			ecs::Classes::Property<&Row::MetalnessMap>(decal, "MetalnessMap");
			ecs::Classes::Property<&Row::EmissiveMap>(decal, "EmissiveMap");
			ecs::Classes::Property<&Row::EmissiveTint>(decal, "EmissiveTint");
			ecs::Classes::ClampedProperty<&Row::EmissiveStrength, 0.0f, 100.0f>(decal, "EmissiveStrength");
			ecs::Classes::ClampedProperty<&Row::Transparency, 0.0f, 1.0f>(decal, "Transparency");
			ecs::Classes::ClampedProperty<&Row::ColourWeight, 0.0f, 1.0f>(decal, "ColorWeight");
			ecs::Classes::ClampedProperty<&Row::NormalWeight, 0.0f, 1.0f>(decal, "NormalWeight");
			ecs::Classes::ClampedProperty<&Row::SurfaceWeight, 0.0f, 1.0f>(decal, "SurfaceWeight");
			ecs::Classes::ClampedProperty<&Row::Flatness, 0.0f, 1.0f>(decal, "Flatness");
			ecs::Classes::ClampedProperty<&Row::Roughness, 0.0f, 1.0f>(decal, "Roughness");
			ecs::Classes::ClampedProperty<&Row::Metalness, 0.0f, 1.0f>(decal, "Metalness");
			ecs::Classes::ClampedProperty<&Row::DepthFade, 0.0f, 1.0f>(decal, "DepthFade");
			ecs::Classes::ClampedProperty<&Row::EdgeFade, 0.0f, 1.0f>(decal, "EdgeFade");
			ecs::Classes::ClampedProperty<&Row::TileSize, 0.0f, 1000.0f>(decal, "TileSize");
			ecs::Classes::ClampedProperty<&Row::HeightMix, 0.0f, 1.0f>(decal, "HeightMix");
			ecs::Classes::ClampedProperty<&Row::AngleFadeStart, 0.0f, 180.0f>(decal, "AngleFadeStart");
			ecs::Classes::ClampedProperty<&Row::AngleFadeEnd, 0.0f, 180.0f>(decal, "AngleFadeEnd");
			ecs::Classes::ClampedProperty<&Row::FadeDistance, 0.0f, 100000.0f>(decal, "FadeDistance");
			ecs::Classes::ClampedProperty<&Row::Lifetime, 0.0f, 100000.0f>(decal, "Lifetime");
			ecs::Classes::ClampedProperty<&Row::FadeInTime, 0.0f, 1000.0f>(decal, "FadeInTime");
			ecs::Classes::ClampedProperty<&Row::FadeOutTime, 0.0f, 1000.0f>(decal, "FadeOutTime");
			ecs::Classes::ClampedProperty<&Row::SizeVariation, 0.0f, 1.0f>(decal, "SizeVariation");
			ecs::Classes::Property<&Row::RandomSpin>(decal, "RandomSpin");
			ecs::Classes::Property<&Row::ReceiverTag>(decal, "ReceiverTag");
			ecs::Classes::Property<&Row::IgnoreTag>(decal, "IgnoreTag");
			ecs::Classes::Computed(
				decal, ClampedIntegerProperty<Row, &Row::SortOrder, -1000000, 1000000>("SortOrder")
			);
			ecs::Classes::Computed(
				decal, ClampedIntegerProperty<Row, &Row::MaxStamps, 0, MAX_DECAL_STAMPS>("MaxStamps")
			);
			ecs::Classes::Computed(
				decal, EnumProperty<Row, &Row::Receivers, DecalReceiversEnum>("Receivers")
			);
			ecs::Classes::Computed(decal, EnumProperty<Row, &Row::Shape, DecalShapeEnum>("Shape"));
			ecs::Classes::Property<&Row::Enabled>(decal, "Enabled");

			TagDeclaredProperties(decal, core::Name("Appearance"));
			for (const std::string_view property :
				 {"ColorMap", "NormalMap", "RoughnessMap", "MetalnessMap", "EmissiveMap"})
				TagProperty(decal, property, "Image");
			for (const std::string_view property : {"Size", "Shape"})
				TagProperty(decal, property, "Geometry");
			for (const std::string_view property :
				 {"DepthFade",
				  "EdgeFade",
				  "TileSize",
				  "HeightMix",
				  "AngleFadeStart",
				  "AngleFadeEnd",
				  "FadeDistance",
				  "SortOrder",
				  "Receivers",
				  "ReceiverTag",
				  "IgnoreTag"})
				TagProperty(decal, property, "Rendering");
			for (const std::string_view property :
				 {"Enabled",
				  "Lifetime",
				  "FadeInTime",
				  "FadeOutTime",
				  "MaxStamps",
				  "RandomSpin",
				  "SizeVariation"})
				TagProperty(decal, property, "Behavior");
			ecs::Classes::Document(decal, PROJECTED_DECAL_PROPERTY_DOCS);
		}

		constexpr ecs::PropertyDoc INTERFACE_EMITTER_PROPERTY_DOCS[] = {
			{"Size", "Particle size over its life, in pixels."},
			{"Transparency", "How see-through a particle is over its life, 0 solid to 1 invisible."},
			{"Squash", "Stretch over its life: positive is taller, negative is wider, 0 is square."},
			{"Color", "Particle colour over its life, multiplied by the texture."},
			{"Lifetime", "How long each particle lives, in seconds, picked from the range."},
			{"Speed", "Launch speed, in pixels per second, picked from the range."},
			{"Rotation", "Starting angle, in degrees clockwise, picked from the range."},
			{"RotSpeed", "Spin rate, in degrees per second clockwise, picked from the range."},
			{"FlipbookFramerate",
			 "Flipbook cells per second; 0 uses the texture's rate. Ignored by OneShot."},
			{"Texture", "The texture each particle is drawn with; none draws a dot or a square."},
			{"MaxParticles", "Most particles alive at once; 0 derives it from the rates and lifetime."},
			{"Rate", "Particles emitted per second while enabled."},
			{"RateOverDistance", "Particles emitted per pixel the emitter moves; 0 turns this off."},
			{"Drag", "Fraction of speed lost per second."},
			{"MaxSpeed", "Speed limit, in pixels per second; 0 means no limit."},
			{"NoiseStrength", "Strength of the procedural noise force; 0 turns it off."},
			{"NoiseFrequency", "Waves of the noise in every 100 pixels; higher gives smaller swirls."},
			{"NoiseScrollSpeed", "How fast the noise pattern moves through time."},
			{"RadialAcceleration",
			 "Acceleration away from the emitter, in pixels per second squared; negative pulls in."},
			{"TangentialAcceleration",
			 "Acceleration around the emitter, clockwise; negative goes the other way."},
			{"VelocityInheritance", "Share of the emitter's own movement a new particle keeps, 0 to 1."},
			{"TimeScale", "Multiplies Rate; 0 emits nothing. Live particles keep their own speed."},
			{"Flicker", "How far each particle's brightness falls and rises by itself, 0 to 1."},
			{"FlickerRate", "How many times a second it does."},
			{"FlipbookFrames",
			 "How many grid cells hold frames; 0 asks the texture, then uses the whole grid."},
			{"FlipbookStartRandom", "Start each particle on a random flipbook cell."},
			{"Enabled", "Emits new particles; turning it off keeps live ones."},
			{"SoftParticles", "Untextured particles draw as soft dots instead of squares."},
			{"FlipbookLayout", "How the texture is split into flipbook cells."},
			{"FlipbookMode", "What the flipbook does after its last cell: loop, stop, bounce or random."},
			{"LockedToParent", "Particles move with the element after they are born."},
			{"Position", "Middle of the box particles come from, in the parent element."},
			{"EmitterSize", "Size of that box, in the parent element."},
			{"Acceleration", "Constant acceleration, in pixels per second squared; Y is down."},
			{"EmissionAngle", "Direction particles leave in, in degrees clockwise from straight up."},
			{"Spread", "How far to either side of that direction one may go, in degrees."},
			{"Shape", "Where in the box they are born: a point, line, area, ellipse, ring or border."},
			{"EmissionMode", "Whether they leave along EmissionAngle, out of the shape or into it."},
			{"BlendMode", "Whether particles cover, brighten or tint what is under them."},
			{"AlignToVelocity", "Points each particle the way it moves, with Rotation added."},
			{"ZIndex", "Paint order among the elements that share the parent."},
		};

		constexpr ecs::PropertyDoc VISUAL_EFFECT_PROPERTY_DOCS[] = {
			{"Duration", "Seconds one play lasts; 0 lasts as long as its timed events."},
			{"TimeScale", "How fast its events run; its particles keep their own time."},
			{"Looped", "Starts again at the end, until stopped."},
			{"AutoPlay", "Plays by itself when it enters the world."},
			{"Playing", "Whether it plays here now, read-only."},
			{"TimeLength", "Seconds one play lasts, read-only."},
			{"TimePosition", "Seconds into the play, read-only."},
		};

		constexpr ecs::PropertyDoc EFFECT_EVENT_PROPERTY_DOCS[] = {
			{"Target", "The part it acts on: an emitter, beam, trail, light, decal, sound or effect."},
			{"Trigger",
			 "What starts it: a time, or a particle of Source being born, dying, or having lived for "
			 "LifeShare of its life."},
			{"Source", "The emitter whose particles start it; unused when Trigger is Time."},
			{"Time", "Seconds into the effect it happens at."},
			{"Repeat", "How many times it happens, Interval apart."},
			{"Interval", "Seconds between repeats."},
			{"Duration", "Seconds a beam, trail or light stays on, or an emitter runs at its Rate."},
			{"FadeTime", "Seconds a beam or light then takes to go out."},
			{"Count", "Particles in one burst, when Duration is 0."},
			{"Chance", "How likely each time is to happen, 0 to 1."},
			{"VelocityInheritance", "Share of the starting particle's velocity that its burst begins with."},
			{"FollowParticle",
			 "Whether the light, sound or effect it starts goes along with the starting particle."},
			{"Every",
			 "Of each burst of Source, only every so many-th particle starts it: 3 is one in three."},
			{"Skip", "How many particles of a burst Every passes over first, to share them among events."},
			{"Scale",
			 "Size and speed of the particles it starts and the reach of a light at a particle, handed "
			 "on to "
			 "all that follows from them. 1 is as authored."},
			{"MaxDepth",
			 "Happens only in an effect started less deep than this inside others, so 1 is only the "
			 "effect "
			 "itself. 0 is no limit but 8."},
			{"LifeShare",
			 "For ParticleLived: when in a particle's life, 0 to 1. Each draws its own time between the "
			 "two."},
			{"Enabled", "Whether it happens at all."},
		};

		bool PlaysNow(const ecs::Store &store, ecs::Entity effect) {
			return EffectPlaying(store, effect);
		}

		// A property worked out from an effect's playback.
		template <class Value, Value (*Read)(const ecs::Store &, ecs::Entity)>
		PropertyDescriptor EffectReading(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = std::is_same_v<Value, bool> ? PropertyType::Bool : PropertyType::Double;
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.DocumentWritable = false;
			property.Reads = &ecs::ComponentSet::Intern(
				{ecs::Components::Of<VisualEffect>(), ecs::Components::Of<EffectPlayback>()}
			);
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity effect, void *out) {
				if (!store.Has<VisualEffect>(effect)) return false;
				*static_cast<Value *>(out) = Read(store, effect);
				return true;
			};
			property.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
			return property;
		}

		void RegisterVisualEffects(ecs::ClassId instance) {
			ecs::EnumTable::Register(
				EffectTriggerEnum().Text(),
				std::array<std::string_view, 4>{"Time", "ParticleBorn", "ParticleDied", "ParticleLived"}
			);

			using Effect = VisualEffect;
			const ecs::ClassId effect = ecs::Classes::Register(
				"VisualEffect",
				scene::AttachmentClass(),
				std::array{ecs::Components::Of<Effect>(), ecs::Components::Of<EffectPlayback>()}
			);
			ecs::Classes::ClampedProperty<&Effect::Duration, 0.0f, 100000.0f>(effect, "Duration");
			ecs::Classes::ClampedProperty<&Effect::TimeScale, 0.0f, 100.0f>(effect, "TimeScale");
			ecs::Classes::Property<&Effect::Looped>(effect, "Looped");
			ecs::Classes::Property<&Effect::AutoPlay>(effect, "AutoPlay");
			ecs::Classes::Computed(effect, EffectReading<bool, PlaysNow>("Playing"));
			ecs::Classes::Computed(effect, EffectReading<double, EffectLength>("TimeLength"));
			ecs::Classes::Computed(effect, EffectReading<double, EffectPosition>("TimePosition"));
			TagDeclaredProperties(effect, core::Name("Behavior"));
			ecs::Classes::Document(effect, VISUAL_EFFECT_PROPERTY_DOCS);

			using Row = EffectEvent;
			const ecs::ClassId event =
				ecs::Classes::Register("EffectEvent", instance, std::array{ecs::Components::Of<Row>()});
			ecs::Classes::Property<&Row::Target>(event, "Target");
			ecs::Classes::Computed(event, EnumProperty<Row, &Row::Trigger, EffectTriggerEnum>("Trigger"));
			ecs::Classes::Property<&Row::Source>(event, "Source");
			ecs::Classes::ClampedProperty<&Row::Time, 0.0f, 100000.0f>(event, "Time");
			ecs::Classes::Computed(event, ClampedIntegerProperty<Row, &Row::Repeat, 1, 10000>("Repeat"));
			ecs::Classes::ClampedProperty<&Row::Interval, 0.0f, 100000.0f>(event, "Interval");
			ecs::Classes::ClampedProperty<&Row::Duration, 0.0f, 100000.0f>(event, "Duration");
			ecs::Classes::ClampedProperty<&Row::FadeTime, 0.0f, 1000.0f>(event, "FadeTime");
			ecs::Classes::Computed(
				event, ClampedIntegerProperty<Row, &Row::Count, 0, MAX_EVENT_PARTICLES>("Count")
			);
			ecs::Classes::ClampedProperty<&Row::Chance, 0.0f, 1.0f>(event, "Chance");
			ecs::Classes::ClampedProperty<&Row::VelocityInheritance, -100.0f, 100.0f>(
				event, "VelocityInheritance"
			);
			ecs::Classes::Property<&Row::FollowParticle>(event, "FollowParticle");
			ecs::Classes::Computed(
				event, ClampedIntegerProperty<Row, &Row::Every, 1, MAX_EVENT_PARTICLES>("Every")
			);
			ecs::Classes::Computed(
				event, ClampedIntegerProperty<Row, &Row::Skip, 0, MAX_EVENT_PARTICLES>("Skip")
			);
			ecs::Classes::ClampedProperty<&Row::Scale, 0.0f, 100.0f>(event, "Scale");
			ecs::Classes::Computed(
				event, ClampedIntegerProperty<Row, &Row::MaxDepth, 0, MAX_EFFECT_DEPTH>("MaxDepth")
			);
			ecs::Classes::Property<&Row::LifeShare>(event, "LifeShare");
			ecs::Classes::Property<&Row::Enabled>(event, "Enabled");
			TagDeclaredProperties(event, core::Name("Behavior"));
			for (const std::string_view property : {"Time", "Repeat", "Interval", "Duration", "FadeTime"})
				TagProperty(event, property, "Timing");
			for (const std::string_view property :
				 {"Count",
				  "Chance",
				  "VelocityInheritance",
				  "FollowParticle",
				  "Every",
				  "Skip",
				  "Scale",
				  "MaxDepth",
				  "LifeShare"})
				TagProperty(event, property, "Particles");
			ecs::Classes::Document(event, EFFECT_EVENT_PROPERTY_DOCS);
		}

		// What a `ParticleEmitter` and a `ParticleEmitter2D` both have, in the same words.
		void RegisterSharedEmitterProperties(ecs::ClassId emitter) {
			ecs::Classes::Property<&ParticleEmitter::Size>(emitter, "Size");
			ecs::Classes::Property<&ParticleEmitter::Transparency>(emitter, "Transparency");
			ecs::Classes::Property<&ParticleEmitter::Squash>(emitter, "Squash");
			ecs::Classes::Property<&ParticleEmitter::Colour>(emitter, "Color");

			ecs::Classes::Property<&ParticleEmitter::Lifetime>(emitter, "Lifetime");
			ecs::Classes::Property<&ParticleEmitter::Speed>(emitter, "Speed");
			ecs::Classes::Property<&ParticleEmitter::Rotation>(emitter, "Rotation");
			ecs::Classes::Property<&ParticleEmitter::RotationSpeed>(emitter, "RotSpeed");
			ecs::Classes::Property<&ParticleEmitter::FlipbookFramerate>(emitter, "FlipbookFramerate");
			ecs::Classes::Property<&ParticleEmitter::Texture>(emitter, "Texture");
			ecs::Classes::Computed(
				emitter,
				ClampedIntegerProperty<ParticleEmitter, &ParticleEmitter::MaxParticles, 0, 1000000>(
					"MaxParticles"
				)
			);

			// **Rate is clamped and Roblox's ceiling is 500.** Kept here because
			// the ceiling is what stops one emitter taking the whole pool: a block
			// is `Rate * Lifetime` slots, so an unclamped rate with a long life is
			// an emitter that refuses every other emitter in the world.
			ecs::Classes::ClampedProperty<&ParticleEmitter::Rate, 0.0f, 500.0f>(emitter, "Rate");
			ecs::Classes::ClampedProperty<&ParticleEmitter::RateOverDistance, 0.0f, 500.0f>(
				emitter, "RateOverDistance"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::Drag, -100.0f, 100.0f>(emitter, "Drag");
			ecs::Classes::ClampedProperty<&ParticleEmitter::MaxSpeed, 0.0f, 100000.0f>(emitter, "MaxSpeed");
			ecs::Classes::ClampedProperty<&ParticleEmitter::NoiseStrength, 0.0f, 100000.0f>(
				emitter, "NoiseStrength"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::NoiseFrequency, 0.0f, 1000.0f>(
				emitter, "NoiseFrequency"
			);
			ecs::Classes::Property<&ParticleEmitter::NoiseScrollSpeed>(emitter, "NoiseScrollSpeed");
			ecs::Classes::Property<&ParticleEmitter::RadialAcceleration>(emitter, "RadialAcceleration");
			ecs::Classes::Property<&ParticleEmitter::TangentialAcceleration>(
				emitter, "TangentialAcceleration"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::VelocityInheritance, -100.0f, 100.0f>(
				emitter, "VelocityInheritance"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::TimeScale, 0.0f, 10.0f>(emitter, "TimeScale");
			ecs::Classes::ClampedProperty<&ParticleEmitter::Flicker, 0.0f, 1.0f>(emitter, "Flicker");
			ecs::Classes::ClampedProperty<&ParticleEmitter::FlickerRate, 0.0f, 1000.0f>(
				emitter, "FlickerRate"
			);

			ecs::Classes::Computed(emitter, FlipbookFramesProperty());
			ecs::Classes::Property<&ParticleEmitter::FlipbookStartRandom>(emitter, "FlipbookStartRandom");
			ecs::Classes::Property<&ParticleEmitter::Enabled>(emitter, "Enabled");
			ecs::Classes::Property<&ParticleEmitter::SoftParticles>(emitter, "SoftParticles");
			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::Flipbook, FlipbookLayoutEnum>(
					"FlipbookLayout"
				)
			);
			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::FlipbookPlayback, FlipbookModeEnum>(
					"FlipbookMode"
				)
			);
		}

		// The emitter of an interface: the settings of a `ParticleEmitter` that mean
		// something on a canvas, and the canvas's own.
		void RegisterInterfaceEmitters() {
			gui::RegisterGuiClasses();
			ecs::EnumTable::Register(
				InterfaceShapeEnum().Text(),
				std::array<std::string_view, 6>{"Point", "Line", "Rectangle", "Circle", "Ring", "Border"}
			);
			ecs::EnumTable::Register(
				InterfaceAimEnum().Text(), std::array<std::string_view, 3>{"Angle", "Outward", "Inward"}
			);
			ecs::EnumTable::Register(
				ParticleBlendEnum().Text(), std::array<std::string_view, 3>{"Normal", "Additive", "Multiply"}
			);

			using Row = InterfaceEmitter;
			const ecs::ClassId emitter = ecs::Classes::Register(
				"ParticleEmitter2D",
				gui::GuiClass("UIComponent"),
				std::array{
					ecs::Components::Of<ParticleEmitter>(),
					ecs::Components::Of<Row>(),
					ecs::Components::Of<InterfaceEmitterSlot>(),
					ecs::Components::Of<gui::ParticleLayer>()
				}
			);
			// Metres become pixels, so what a new one does has to be said again.
			ParticleEmitter defaults;
			defaults.Size = core::NumberSequence{12.0f};
			defaults.Lifetime = {1.0f, 2.0f};
			defaults.Speed = {80.0f, 80.0f};
			defaults.SoftParticles = true;
			ecs::Classes::Default(emitter, defaults);

			RegisterSharedEmitterProperties(emitter);
			ecs::Classes::Property<&ParticleEmitter::LockedToPart>(emitter, "LockedToParent");
			ecs::Classes::Property<&Row::Position>(emitter, "Position");
			ecs::Classes::Property<&Row::EmitterSize>(emitter, "EmitterSize");
			ecs::Classes::Property<&Row::Acceleration>(emitter, "Acceleration");
			ecs::Classes::Property<&Row::EmissionAngle>(emitter, "EmissionAngle");
			ecs::Classes::ClampedProperty<&Row::Spread, 0.0f, 180.0f>(emitter, "Spread");
			ecs::Classes::Computed(emitter, EnumProperty<Row, &Row::Shape, InterfaceShapeEnum>("Shape"));
			ecs::Classes::Computed(emitter, EnumProperty<Row, &Row::Aim, InterfaceAimEnum>("EmissionMode"));
			ecs::Classes::Computed(emitter, EnumProperty<Row, &Row::Blend, ParticleBlendEnum>("BlendMode"));
			ecs::Classes::Property<&Row::AlignToVelocity>(emitter, "AlignToVelocity");
			ecs::Classes::Property<&gui::ParticleLayer::ZIndex>(emitter, "ZIndex");

			TagDeclaredProperties(emitter, core::Name("Particles"));
			for (const std::string_view property :
				 {"Color", "Transparency", "Texture", "BlendMode", "ZIndex"})
				TagProperty(emitter, property, "Appearance");
			for (const std::string_view property :
				 {"Position", "EmitterSize", "Shape", "EmissionMode", "EmissionAngle", "Spread"})
				TagProperty(emitter, property, "Geometry");
			TagProperty(emitter, "Enabled", "Behavior");
			TagProperty(emitter, "LockedToParent", "Behavior");
			ecs::Classes::Document(emitter, INTERFACE_EMITTER_PROPERTY_DOCS);
		}

		ecs::ClassId RegisterTree() {
			RegisterEffectComponents();

			// The class tree these hang off. `scene` owns `Instance`, and a second
			// root would be a tree scripts cannot walk.
			scene::EnsureClassTree();
			const ecs::ClassId instance = ecs::Classes::RegisterInstanceRoot();

			// The member lists, registered once so a script setting one is checked
			// against them. Order is the storage - every one of these is stored as
			// its ordinal in a trivially-copied component - so a member may be
			// appended and never reordered.
			ecs::EnumTable::Register(
				OrientationEnum().Text(),
				std::array<std::string_view, 4>{
					"FacingCamera", "FacingCameraWorldUp", "VelocityParallel", "VelocityPerpendicular"
				}
			);
			ecs::EnumTable::Register(
				ShapeEnum().Text(), std::array<std::string_view, 4>{"Box", "Sphere", "Cylinder", "Disc"}
			);
			ecs::EnumTable::Register(
				ShapeStyleEnum().Text(), std::array<std::string_view, 2>{"Volume", "Surface"}
			);
			ecs::EnumTable::Register(
				ShapeDirectionEnum().Text(), std::array<std::string_view, 3>{"Outward", "Inward", "InAndOut"}
			);
			ecs::EnumTable::Register(
				FlipbookLayoutEnum().Text(),
				std::array<std::string_view, 7>{
					"None", "Grid2x2", "Grid4x4", "Grid8x8", "Grid16x16", "Grid32x32", "Grid64x64"
				}
			);
			ecs::EnumTable::Register(
				FlipbookModeEnum().Text(),
				std::array<std::string_view, 4>{"Loop", "OneShot", "PingPong", "Random"}
			);

			// **`EmitterSlot` is in the class set and carries no property**, which
			// is the arrangement that lets `RefreshEmitters` write a block index
			// without ever adding a component during iteration. A structural change
			// inside the walk would move the row out from under it -
			// `AnchoredProperty` is the same hazard declared rather than avoided.
			const std::array emitterSet{
				ecs::Components::Of<ParticleEmitter>(), ecs::Components::Of<EmitterSlot>()
			};
			const ecs::ClassId emitter = ecs::Classes::Register("ParticleEmitter", instance, emitterSet);

			const std::array beamSet{ecs::Components::Of<Beam>()};
			const ecs::ClassId beam = ecs::Classes::Register("Beam", instance, beamSet);

			const std::array trailSet{ecs::Components::Of<Trail>(), ecs::Components::Of<TrailHistory>()};
			const ecs::ClassId trail = ecs::Classes::Register("Trail", instance, trailSet);

			const ecs::ClassId faceInstance = ecs::Classes::Register("FaceInstance", instance, {});
			const std::array decalSet{ecs::Components::Of<Decal>()};
			const ecs::ClassId decal = ecs::Classes::Register("Decal", faceInstance, decalSet);
			const std::array textureSet{ecs::Components::Of<Texture>()};
			const ecs::ClassId texture = ecs::Classes::Register("Texture", faceInstance, textureSet);

			// --- the emitter's property surface -----------------------------
			//
			// **Plain fields wherever the storage is what a script writes**, which
			// is most of it: nothing about a particle emitter is a doubled
			// half-extent or a quaternion in degrees, so there is no conversion to
			// write and no place for one to be wrong in one direction. That is
			// unusual enough here to be worth saying, and it is why this list
			// reads as declarations rather than as code.

			RegisterSharedEmitterProperties(emitter);
			ecs::Classes::Property<&ParticleEmitter::Acceleration>(emitter, "Acceleration");
			ecs::Classes::Property<&ParticleEmitter::SpreadAngle>(emitter, "SpreadAngle");

			ecs::Classes::ClampedProperty<&ParticleEmitter::LightEmission, 0.0f, 1.0f>(
				emitter, "LightEmission"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::LightInfluence, 0.0f, 1.0f>(
				emitter, "LightInfluence"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::Brightness, 0.0f, 10000.0f>(
				emitter, "Brightness"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::ShapePartial, 0.0f, 1.0f>(
				emitter, "ShapePartial"
			);
			ecs::Classes::Property<&ParticleEmitter::ZOffset>(emitter, "ZOffset");
			ecs::Classes::ClampedProperty<&ParticleEmitter::DepthFade, 0.0f, 100.0f>(emitter, "DepthFade");
			ecs::Classes::ClampedProperty<&ParticleEmitter::HaloSize, 0.0f, MAX_HALO_SIZE>(
				emitter, "HaloSize"
			);
			ecs::Classes::ClampedProperty<&ParticleEmitter::HaloStrength, 0.0f, 100.0f>(
				emitter, "HaloStrength"
			);
			ecs::Classes::Computed(
				emitter,
				ClampedIntegerProperty<ParticleEmitter, &ParticleEmitter::EvenCount, 0, MAX_EVEN_COUNT>(
					"EvenCount"
				)
			);
			ecs::Classes::Property<&ParticleEmitter::EvenTurned>(emitter, "EvenTurned");
			ecs::Classes::Property<&ParticleEmitter::TrailOf>(emitter, "TrailOf");

			ecs::Classes::Property<&ParticleEmitter::LockedToPart>(emitter, "LockedToPart");
			ecs::Classes::Property<&ParticleEmitter::Additive>(emitter, "Additive");

			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::EmissionDirection, NormalIdEnum>(
					"EmissionDirection"
				)
			);
			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::Orientation, OrientationEnum>("Orientation")
			);
			ecs::Classes::Computed(
				emitter, EnumProperty<ParticleEmitter, &ParticleEmitter::Shape, ShapeEnum>("Shape")
			);
			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::ShapeStyle, ShapeStyleEnum>("ShapeStyle")
			);
			ecs::Classes::Computed(
				emitter,
				EnumProperty<ParticleEmitter, &ParticleEmitter::ShapeDirection, ShapeDirectionEnum>(
					"ShapeInOut"
				)
			);

			// --- the beam's ---------------------------------------------------

			ecs::Classes::Property<&Beam::Colour>(beam, "Color");
			ecs::Classes::Property<&Beam::Transparency>(beam, "Transparency");
			ecs::Classes::Property<&Beam::Texture>(beam, "Texture");
			ecs::Classes::Property<&Beam::Attachment0>(beam, "Attachment0");
			ecs::Classes::Property<&Beam::Attachment1>(beam, "Attachment1");
			ecs::Classes::Property<&Beam::CurveSize0>(beam, "CurveSize0");
			ecs::Classes::Property<&Beam::CurveSize1>(beam, "CurveSize1");
			ecs::Classes::Property<&Beam::Width0>(beam, "Width0");
			ecs::Classes::Property<&Beam::Width1>(beam, "Width1");
			ecs::Classes::Property<&Beam::TextureSpeed>(beam, "TextureSpeed");
			ecs::Classes::Property<&Beam::TextureLength>(beam, "TextureLength");
			ecs::Classes::Property<&Beam::ZOffset>(beam, "ZOffset");
			ecs::Classes::Property<&Beam::FaceCamera>(beam, "FaceCamera");
			ecs::Classes::Property<&Beam::Additive>(beam, "Additive");
			ecs::Classes::Property<&Beam::Enabled>(beam, "Enabled");

			// --- the trail's --------------------------------------------------

			ecs::Classes::Property<&Trail::Colour>(trail, "Color");
			ecs::Classes::Property<&Trail::Transparency>(trail, "Transparency");
			ecs::Classes::Property<&Trail::Texture>(trail, "Texture");
			ecs::Classes::Property<&Trail::Attachment0>(trail, "Attachment0");
			ecs::Classes::Property<&Trail::Attachment1>(trail, "Attachment1");
			ecs::Classes::ClampedProperty<&Trail::Lifetime, 0.0f, 60.0f>(trail, "Lifetime");
			ecs::Classes::ClampedProperty<&Trail::MinimumAngle, 0.0f, 180.0f>(trail, "MinLength");
			ecs::Classes::Property<&Trail::TextureLength>(trail, "TextureLength");
			ecs::Classes::Property<&Trail::Enabled>(trail, "Enabled");
			ecs::Classes::Property<&Trail::Additive>(trail, "Additive");

			// --- face images ---------------------------------------------------

			ecs::Classes::Property<&Decal::Colour>(decal, "Color3");
			ecs::Classes::Property<&Decal::Image>(decal, "Texture");
			ecs::Classes::ClampedProperty<&Decal::Transparency, 0.0f, 1.0f>(decal, "Transparency");
			ecs::Classes::Computed(decal, ClampedIntegerProperty<Decal, &Decal::ZIndex, 0, 10>("ZIndex"));
			ecs::Classes::Computed(decal, EnumProperty<Decal, &Decal::Face, NormalIdEnum>("Face"));

			ecs::Classes::Property<&Texture::Colour>(texture, "Color3");
			ecs::Classes::Property<&Texture::Image>(texture, "Texture");
			ecs::Classes::ClampedProperty<&Texture::Transparency, 0.0f, 1.0f>(texture, "Transparency");
			ecs::Classes::ClampedProperty<&Texture::StudsPerTileU, 0.001f, 100000.0f>(
				texture, "StudsPerTileU"
			);
			ecs::Classes::ClampedProperty<&Texture::StudsPerTileV, 0.001f, 100000.0f>(
				texture, "StudsPerTileV"
			);
			ecs::Classes::Property<&Texture::OffsetStudsU>(texture, "OffsetStudsU");
			ecs::Classes::Property<&Texture::OffsetStudsV>(texture, "OffsetStudsV");
			ecs::Classes::Computed(
				texture, ClampedIntegerProperty<Texture, &Texture::ZIndex, 0, 10>("ZIndex")
			);
			ecs::Classes::Computed(texture, EnumProperty<Texture, &Texture::Face, NormalIdEnum>("Face"));

			ecs::Classes::Computed(emitter, scene::ContentEffectProperty());
			ecs::Classes::Computed(emitter, scene::ContentShaderProperty("ContentShader"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::Mesh>("Mesh"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::FarMesh>("FarMesh"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::SpinAxis>("MeshSpinAxis"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::FarDistance>("MeshFarDistance"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::MaxDistance>("MeshMaxDistance"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::Roughness>("MeshRoughness"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::Metalness>("MeshMetalness"));
			ecs::Classes::Computed(emitter, MeshProperty<&ParticleMesh::CastShadow>("MeshCastShadow"));
			TagDeclaredProperties(emitter, core::Name("Particles"));
			for (const std::string_view property :
				 {"Mesh",
				  "FarMesh",
				  "MeshSpinAxis",
				  "MeshFarDistance",
				  "MeshMaxDistance",
				  "MeshRoughness",
				  "MeshMetalness",
				  "MeshCastShadow"})
				TagProperty(emitter, property, "Mesh");
			TagProperty(emitter, "Effect", "Rendering");
			TagProperty(emitter, "ContentShader", "Rendering");
			for (const std::string_view property : {"Color", "Transparency", "Texture"})
				TagProperty(emitter, property, "Appearance");
			TagProperty(emitter, "Enabled", "Behavior");
			TagProperty(emitter, "LockedToPart", "Behavior");

			for (const ecs::ClassId owner : {beam, trail}) {
				ecs::Classes::Computed(owner, scene::ContentEffectProperty());
				TagDeclaredProperties(owner, core::Name("Effects"));
				TagProperty(owner, "Effect", "Rendering");
				for (const std::string_view property : {"Color", "Transparency", "Texture"})
					TagProperty(owner, property, "Appearance");
				for (const std::string_view property : {"Attachment0", "Attachment1"})
					TagProperty(owner, property, "Geometry");
				TagProperty(owner, "Enabled", "Behavior");
				TagProperty(owner, "Additive", "Rendering");
			}
			for (const std::string_view property :
				 {"Width0", "Width1", "CurveSize0", "CurveSize1", "ZOffset"})
				TagProperty(beam, property, "Geometry");
			for (const ecs::ClassId owner : {decal, texture}) {
				TagDeclaredProperties(owner, core::Name("Appearance"));
				for (const std::string_view property : {"Color3", "Transparency", "Texture"})
					TagProperty(owner, property, "Image");
				for (const std::string_view property : {"Face", "ZIndex"})
					TagProperty(owner, property, "Rendering");
			}

			ecs::Classes::Document(emitter, EMITTER_PROPERTY_DOCS);
			ecs::Classes::Document(beam, BEAM_PROPERTY_DOCS);
			ecs::Classes::Document(trail, TRAIL_PROPERTY_DOCS);
			ecs::Classes::Document(decal, DECAL_PROPERTY_DOCS);
			ecs::Classes::Document(texture, TEXTURE_PROPERTY_DOCS);

			RegisterProjectedDecal();
			RegisterVisualEffects(instance);

			return emitter;
		}
	}

	void RegisterEffectClasses() {
		static const ecs::ClassId emitter = [] {
			const ecs::ClassId registered = RegisterTree();
			RegisterInterfaceEmitters();
			return registered;
		}();
		(void)emitter;
	}
}
