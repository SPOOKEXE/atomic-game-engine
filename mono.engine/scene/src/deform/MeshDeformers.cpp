// See `engine/scene/deform/MeshDeformers.hpp`.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/MeshDeformKernels.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace engine::scene {

	namespace {
		// A script that stops asking for positions stops their readback after this.
		constexpr double READBACK_QUIET_SECONDS = 2.0;

		const core::Name &TensionSourceEnum() {
			static const core::Name name("TensionSource");
			return name;
		}

		// An `AttributeRef` member read and written as `@attributeN.c`.
		template <class Component, AttributeRef Component::*Member>
		ecs::PropertyDescriptor AttributeProperty(std::string_view name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) return false;
				*static_cast<core::Name *>(out) = core::Name(FormatAttributeRef(component->*Member));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Component *component = store.GetMutable<Component>(instance);
				if (component == nullptr) return false;
				const auto parsed = ParseAttributeRef(static_cast<const core::Name *>(value)->Text());
				if (!parsed) return false;
				component->*Member = *parsed;
				return true;
			};
			return property;
		}

		void WriteSkinContacts(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const SkinContact *>(source);
			for (size_t index = 0; index < count; ++index) {
				const SkinContact &row = rows[index];
				writer.WriteInt32(row.Order);
				writer.WriteInt32(row.Iterations);
				for (const float value :
					 {row.Softness,
					  row.SoftnessScale,
					  row.MinSoftness,
					  row.Falloff,
					  row.Bulge,
					  row.Recovery,
					  row.Overshoot,
					  row.MemoryTime,
					  row.SelfContactDistance})
					writer.WriteFloat(value);
				for (const AttributeRef &reference :
					 {row.SoftnessAttribute,
					  row.RegionAttribute,
					  row.PressureAttribute,
					  row.MemoryAttribute}) {
					writer.WriteInt8(reference.Channel);
					writer.WriteInt8(reference.Component);
				}
				writer.WriteBool(row.CollideWithParts);
				writer.WriteBool(row.SelfContact);
				writer.WriteBool(row.Enabled);
			}
		}

		void ReadSkinContacts(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<SkinContact *>(destination);
			for (size_t index = 0; index < count; ++index) {
				SkinContact &row = rows[index];
				row.Order = reader.ReadInt32();
				row.Iterations = reader.ReadInt32();
				for (float *value :
					 {&row.Softness,
					  &row.SoftnessScale,
					  &row.MinSoftness,
					  &row.Falloff,
					  &row.Bulge,
					  &row.Recovery,
					  &row.Overshoot,
					  &row.MemoryTime,
					  &row.SelfContactDistance})
					*value = reader.ReadFloat();
				for (AttributeRef *reference :
					 {&row.SoftnessAttribute,
					  &row.RegionAttribute,
					  &row.PressureAttribute,
					  &row.MemoryAttribute}) {
					reference->Channel = reader.ReadInt8();
					reference->Component = reader.ReadInt8();
				}
				row.CollideWithParts = reader.ReadBool();
				row.SelfContact = reader.ReadBool();
				row.Enabled = reader.ReadBool();
			}
		}

		void WriteMeshDeformers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const MeshDeformer *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteInt32(rows[index].Order);
				writer.WriteInt32(rows[index].OutputAttribute);
				writer.WriteBool(rows[index].Enabled);
				writer.WriteName(rows[index].Program);
			}
		}

		void ReadMeshDeformers(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<MeshDeformer *>(destination);
			for (size_t index = 0; index < count; ++index) {
				rows[index].Order = reader.ReadInt32();
				rows[index].OutputAttribute = reader.ReadInt32();
				rows[index].Enabled = reader.ReadBool();
				rows[index].Program = reader.ReadName();
			}
		}

		ecs::PropertyDescriptor ContactFieldProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("ContactField");
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = ecs::PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ContactField>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				if (!store.Alive(instance)) return false;
				const ContactField *field = store.Get<ContactField>(instance);
				*static_cast<int32_t *>(out) = field == nullptr ? 0 : field->Resolution;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				if (!store.Alive(instance)) return false;
				const int32_t resolution = *static_cast<const int32_t *>(value);
				if (resolution <= 0) {
					store.Remove<ContactField>(instance);
					store.Remove<ContactFieldBrick>(instance);
				} else
					store.Set(instance, ContactField{std::clamp(resolution, 12, 64)});
				return true;
			};
			return property;
		}

		bool Overlaps(
			const core::Vector3 &centre, float radius, const core::Vector3 &low, const core::Vector3 &high
		) {
			return centre.X + radius >= low.X && centre.X - radius <= high.X && centre.Y + radius >= low.Y &&
				   centre.Y - radius <= high.Y && centre.Z + radius >= low.Z && centre.Z - radius <= high.Z;
		}

		float Length(const core::Vector3 &v) {
			return std::sqrt(v.X * v.X + v.Y * v.Y + v.Z * v.Z);
		}

		// Mixes the rest shape a brick was baked from, so a new mesh or Size rebakes.
		uint64_t BrickKey(const RestPose &rest, int32_t resolution, size_t triangles) {
			uint64_t key = 1469598103934665603ull ^ uint64_t(resolution) ^ (uint64_t(triangles) << 20);
			const auto mix = [&](float value) {
				key ^= std::bit_cast<uint32_t>(value);
				key *= 1099511628211ull;
			};
			for (const core::Vector3 &p : rest.Local) {
				mix(p.X);
				mix(p.Y);
				mix(p.Z);
			}
			mix(rest.Centre.X);
			mix(rest.Centre.Y);
			mix(rest.Centre.Z);
			mix(rest.Scale.X);
			mix(rest.Scale.Y);
			mix(rest.Scale.Z);
			return key;
		}

		std::vector<glm::vec3> RigidRest(const RestPose &rest) {
			std::vector<glm::vec3> out(rest.Local.size());
			for (size_t v = 0; v < out.size(); ++v) {
				const core::Vector3 p = (rest.Local[v] - rest.Centre) * rest.Scale;
				out[v] = {p.X, p.Y, p.Z};
			}
			return out;
		}
	}

	std::optional<AttributeRef> ParseAttributeRef(std::string_view text) {
		if (text.empty()) return AttributeRef{};
		constexpr std::string_view PREFIX = "@attribute";
		if (text.size() != PREFIX.size() + 3 || !text.starts_with(PREFIX) || text[PREFIX.size() + 1] != '.')
			return std::nullopt;
		const char channel = text[PREFIX.size()];
		const char component = text[PREFIX.size() + 2];
		constexpr std::string_view COMPONENTS = "xyzw";
		const size_t at = COMPONENTS.find(component);
		if (channel < '0' || channel > '3' || at == std::string_view::npos) return std::nullopt;
		return AttributeRef{static_cast<int8_t>(channel - '0'), static_cast<int8_t>(at)};
	}

	std::string FormatAttributeRef(AttributeRef reference) {
		if (!reference.IsValid()) return {};
		return "@attribute" + std::to_string(reference.Channel) + "." + "xyzw"[reference.Component];
	}

	void LogSkinContactTouch(ecs::Store &store, ecs::Entity contact, ecs::Entity contactor) {
		if (!store.HasResource<SkinContactLog>()) store.SetResource(SkinContactLog{});
		SkinContactLog &log = *store.ResourceMutable<SkinContactLog>();
		log.Records.push_back({log.NextSequence++, contact, contactor});
		if (log.Records.size() > SkinContactLog::CAPACITY)
			log.Records.erase(log.Records.begin(), log.Records.end() - SkinContactLog::CAPACITY);
	}

	ecs::ClassId TensionClass() {
		return ecs::Classes::Find(core::Name("Tension"));
	}

	ecs::ClassId WrinkleMeshClass() {
		return ecs::Classes::Find(core::Name("WrinkleMesh"));
	}

	ecs::ClassId SkinContactClass() {
		return ecs::Classes::Find(core::Name("SkinContact"));
	}

	ecs::ClassId MeshDeformerClass() {
		return ecs::Classes::Find(core::Name("MeshDeformer"));
	}

	void RegisterMeshDeformerComponents() {
		// Values, enums and attribute references pad themselves, so the object
		// representation is the format for these three.
		ecs::Components::Register<TensionDeformer>("scene.Tension");
		ecs::Components::Register<WrinkleMesh>("scene.WrinkleMesh");
		ecs::Components::Register<ContactField>("scene.ContactField");
		// These two hold a name, which never reaches a file as its id.
		ecs::Components::Register<SkinContact>("scene.SkinContact", WriteSkinContacts, ReadSkinContacts);
		ecs::Components::Register<MeshDeformer>("scene.MeshDeformer", WriteMeshDeformers, ReadMeshDeformers);
		// Derived and runtime rows, never saved: a brick is baked again on first
		// use and readbacks arrive again from the presenting side.
		ecs::Components::Register<ContactFieldBrick>("scene.ContactFieldBrick", nullptr, nullptr);
		ecs::Components::Register<DeformReadback>("scene.DeformReadback", nullptr, nullptr);
		ecs::Components::Register<SkinContactState>("scene.SkinContactState", nullptr, nullptr);
		ecs::Components::Register<SkinContactLog>("scene.SkinContactLog", nullptr, nullptr);
	}

	void RegisterMeshDeformerClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(
			TensionSourceEnum().Text(), std::array<std::string_view, 2>{"Rest", "Attribute"}
		);

		const ecs::ClassId tension =
			ecs::Classes::Register("Tension", instance, std::array{ecs::Components::Of<TensionDeformer>()});
		ecs::Classes::Property<&TensionDeformer::Order>(tension, "Order");
		ecs::Classes::Property<&TensionDeformer::OutputAttribute>(tension, "OutputAttribute");
		ecs::Classes::Computed(
			tension,
			deform_detail::EnumField<TensionDeformer, &TensionDeformer::Source, TensionSourceEnum>("Source")
		);
		ecs::Classes::Property<&TensionDeformer::SourceAttribute>(tension, "SourceAttribute");
		ecs::Classes::ClampedProperty<&TensionDeformer::SourceScale, 0.0f, 1000000.0f>(
			tension, "SourceScale"
		);
		ecs::Classes::Computed(tension, AttributeProperty<TensionDeformer, &TensionDeformer::Slack>("Slack"));
		ecs::Classes::ClampedProperty<&TensionDeformer::Smoothing, 0.0f, 3600.0f>(tension, "Smoothing");
		ecs::Classes::ClampedProperty<&TensionDeformer::Memory, 0.0f, 3600.0f>(tension, "Memory");
		ecs::Classes::Property<&TensionDeformer::Enabled>(tension, "Enabled");
		TagDeclaredProperties(tension, core::Name("Appearance"));

		constexpr ecs::PropertyDoc TENSION_PROPERTY_DOCS[] = {
			{"Order", "When this deformer runs among the part's others, lowest first."},
			{"OutputAttribute",
			 "Attribute channel, 0 to 3, written with compression, tension and the fold direction."},
			{"Source",
			 "What stretch is measured against: the Rest shape, or the rest coordinates in SourceAttribute."},
			{"SourceAttribute",
			 "With Source Attribute, the channel whose xy holds the pattern's coordinates."},
			{"SourceScale", "Metres per unit of SourceAttribute."},
			{"Slack",
			 "Attribute (@attributeN.c) holding a rest compression subtracted from the measured one."},
			{"Smoothing", "Seconds the output is smoothed over; 0 none."},
			{"Memory", "Seconds a compression is held while it fades; 0 none."},
			{"Enabled", "Whether the deformer runs."},
		};
		ecs::Classes::Document(tension, TENSION_PROPERTY_DOCS);

		const ecs::ClassId wrinkle =
			ecs::Classes::Register("WrinkleMesh", instance, std::array{ecs::Components::Of<WrinkleMesh>()});
		ecs::Classes::Property<&WrinkleMesh::Subdivision>(wrinkle, "Subdivision");
		ecs::Classes::Property<&WrinkleMesh::Iterations>(wrinkle, "Iterations");
		ecs::Classes::ClampedProperty<&WrinkleMesh::Radius, 0.0f, 100.0f>(wrinkle, "Radius");
		ecs::Classes::Computed(
			wrinkle, AttributeProperty<WrinkleMesh, &WrinkleMesh::RadiusAttribute>("RadiusAttribute")
		);
		ecs::Classes::ClampedProperty<&WrinkleMesh::PreStretch, 0.1f, 1.0f>(wrinkle, "PreStretch");
		ecs::Classes::ClampedProperty<&WrinkleMesh::Bending, 0.0f, 1.0f>(wrinkle, "Bending");
		ecs::Classes::ClampedProperty<&WrinkleMesh::Wavelength, 0.0f, 1000.0f>(wrinkle, "Wavelength");
		ecs::Classes::ClampedProperty<&WrinkleMesh::FabricStiffness, 0.0f, 1000000.0f>(
			wrinkle, "FabricStiffness"
		);
		ecs::Classes::ClampedProperty<&WrinkleMesh::SubstrateStiffness, 0.0f, 1000000.0f>(
			wrinkle, "SubstrateStiffness"
		);
		ecs::Classes::ClampedProperty<&WrinkleMesh::Sharpness, 0.25f, 8.0f>(wrinkle, "Sharpness");
		ecs::Classes::Property<&WrinkleMesh::Seed>(wrinkle, "Seed");
		ecs::Classes::Property<&WrinkleMesh::Enabled>(wrinkle, "Enabled");
		TagDeclaredProperties(wrinkle, core::Name("Appearance"));

		constexpr ecs::PropertyDoc WRINKLE_PROPERTY_DOCS[] = {
			{"Subdivision", "Times the drawn mesh is split at its edge midpoints, 0 to 3."},
			{"Iterations", "Solver sweeps per frame."},
			{"Radius", "How far a fine vertex may leave the coarse surface, in metres; 0 off."},
			{"RadiusAttribute",
			 "Attribute (@attributeN.c) scaling Radius per vertex: where folds form and how far."},
			{"PreStretch",
			 "Share of rest length the fine edges pull toward, 0.1 to 1; 0.9 buckles past 10% squash."},
			{"Bending", "Stiffness of the links across each fine edge, 0 to 1."},
			{"Wavelength", "Metres between folds; 0 takes it from FabricStiffness and SubstrateStiffness."},
			{"FabricStiffness", "Bending stiffness of the fabric, for the fold wavelength."},
			{"SubstrateStiffness", "Stiffness of what the fabric lies on, for the fold wavelength."},
			{"Sharpness", "Fold crest profile: 1 soft knits to 2.5 crisp fabrics."},
			{"Seed", "Varies where folds start."},
			{"Enabled", "Whether the deformer runs."},
		};
		ecs::Classes::Document(wrinkle, WRINKLE_PROPERTY_DOCS);

		const ecs::ClassId contact = ecs::Classes::Register(
			"SkinContact",
			instance,
			std::array{ecs::Components::Of<SkinContact>(), ecs::Components::Of<DeformColliderGroup>()}
		);
		ecs::Classes::Property<&SkinContact::Order>(contact, "Order");
		ecs::Classes::Property<&SkinContact::Iterations>(contact, "Iterations");
		ecs::Classes::ClampedProperty<&SkinContact::Softness, 0.0f, 1000.0f>(contact, "Softness");
		ecs::Classes::Computed(
			contact, AttributeProperty<SkinContact, &SkinContact::SoftnessAttribute>("SoftnessAttribute")
		);
		ecs::Classes::ClampedProperty<&SkinContact::SoftnessScale, 0.0f, 1000000.0f>(
			contact, "SoftnessScale"
		);
		ecs::Classes::ClampedProperty<&SkinContact::MinSoftness, 0.0f, 1.0f>(contact, "MinSoftness");
		ecs::Classes::ClampedProperty<&SkinContact::Falloff, 0.0f, 100.0f>(contact, "Falloff");
		ecs::Classes::ClampedProperty<&SkinContact::Bulge, 0.0f, 1.0f>(contact, "Bulge");
		ecs::Classes::ClampedProperty<&SkinContact::Recovery, 0.0f, 3600.0f>(contact, "Recovery");
		ecs::Classes::ClampedProperty<&SkinContact::Overshoot, 0.0f, 1.0f>(contact, "Overshoot");
		ecs::Classes::ClampedProperty<&SkinContact::MemoryTime, 0.0f, 3600.0f>(contact, "MemoryTime");
		ecs::Classes::ClampedProperty<&SkinContact::SelfContactDistance, 0.0f, 1000.0f>(
			contact, "SelfContactDistance"
		);
		ecs::Classes::Computed(
			contact, AttributeProperty<SkinContact, &SkinContact::RegionAttribute>("RegionAttribute")
		);
		ecs::Classes::Computed(
			contact, AttributeProperty<SkinContact, &SkinContact::PressureAttribute>("PressureAttribute")
		);
		ecs::Classes::Computed(
			contact, AttributeProperty<SkinContact, &SkinContact::MemoryAttribute>("MemoryAttribute")
		);
		ecs::Classes::Property<&SkinContact::CollideWithParts>(contact, "CollideWithParts");
		ecs::Classes::Property<&SkinContact::SelfContact>(contact, "SelfContact");
		RegisterColliderGroupProperty(contact);
		ecs::Classes::Property<&SkinContact::Enabled>(contact, "Enabled");
		TagDeclaredProperties(contact, core::Name("Physics"));

		constexpr ecs::PropertyDoc CONTACT_PROPERTY_DOCS[] = {
			{"Order", "When this deformer runs among the part's others, lowest first."},
			{"Iterations", "Solver sweeps per frame."},
			{"Softness", "Depth a fully soft vertex takes before it reports pressure, in metres."},
			{"SoftnessAttribute", "Attribute (@attributeN.c) giving each vertex's softness."},
			{"SoftnessScale", "Maps SoftnessAttribute to 0 to 1, floored at MinSoftness."},
			{"MinSoftness", "Least softness a vertex keeps, 0 to 1."},
			{"Falloff", "How wide a dent spreads, as metres of radius per metre of depth."},
			{"Bulge", "Share of the pressed-away volume pushed up in a rim round the dent, 0 to 1."},
			{"Recovery", "Seconds a released dent takes to spring back to within 1%."},
			{"Overshoot", "How far the spring back overshoots, 0 none to 1."},
			{"MemoryTime", "Seconds over which the memory channel fades by e."},
			{"SelfContactDistance",
			 "With SelfContact, how far apart at rest, in metres, two surfaces of the mesh must be to meet."},
			{"RegionAttribute", "Attribute (@attributeN.c) labelling regions that may press each other."},
			{"PressureAttribute", "Attribute (@attributeN.c) written with each vertex's pressure."},
			{"MemoryAttribute",
			 "Attribute (@attributeN.c) written with a slowly fading mark of past pressure."},
			{"CollideWithParts", "Whether parts dent the skin."},
			{"SelfContact", "Whether the mesh dents where it presses into itself."},
			{"Enabled", "Whether the deformer runs."},
		};
		ecs::Classes::Document(contact, CONTACT_PROPERTY_DOCS);

		const ecs::ClassId deformer =
			ecs::Classes::Register("MeshDeformer", instance, std::array{ecs::Components::Of<MeshDeformer>()});
		ecs::Classes::Property<&MeshDeformer::Program>(deformer, "Program");
		ecs::Classes::Property<&MeshDeformer::Order>(deformer, "Order");
		ecs::Classes::Property<&MeshDeformer::OutputAttribute>(deformer, "OutputAttribute");
		ecs::Classes::Property<&MeshDeformer::Enabled>(deformer, "Enabled");
		TagDeclaredProperties(deformer, core::Name("Appearance"));

		constexpr ecs::PropertyDoc DEFORMER_PROPERTY_DOCS[] = {
			{"Program", "The ComputeService:DefineGraph name of the graph run over the mesh."},
			{"Order", "When this deformer runs among the part's others, lowest first."},
			{"OutputAttribute",
			 "The attribute channel the program's result replaces, 0 to 3, or -1 for all four."},
			{"Enabled", "Whether the deformer runs."},
		};
		ecs::Classes::Document(deformer, DEFORMER_PROPERTY_DOCS);

		RegisterContactFieldProperty(ecs::Classes::Find(core::Name("MeshPart")));
	}

	void RegisterContactFieldProperty(ecs::ClassId meshPart) {
		if (!meshPart.IsValid()) return;
		ecs::Classes::Computed(meshPart, ContactFieldProperty());
		TagProperty(meshPart, "ContactField", "Physics");
		constexpr ecs::PropertyDoc CONTACT_FIELD_DOCS[] = {
			{"ContactField",
			 "Resolution, 16 to 64, of the distance field this part presses SkinContacts with in place of "
			 "its box; 0 uses the box."},
		};
		ecs::Classes::Document(meshPart, CONTACT_FIELD_DOCS);
	}

	const ContactFieldBrick *ContactFieldBrickOf(ecs::Store &store, ecs::Entity part) {
		const ContactField *field = store.Get<ContactField>(part);
		if (field == nullptr || field->Resolution <= 0) return nullptr;
		RestPose rest;
		MeshTopology topology;
		if (!CaptureRestPose(store, part, rest) || !TopologyOf(store, part, topology) ||
			topology.Indices.size() < 3)
			return nullptr;
		const uint64_t key = BrickKey(rest, field->Resolution, topology.Indices.size());
		if (const ContactFieldBrick *existing = store.Get<ContactFieldBrick>(part);
			existing && existing->Key == key)
			return existing;
		const std::vector<glm::vec3> positions = RigidRest(rest);
		meshdeform::Brick baked = meshdeform::BakeBrick(positions, topology.Indices, field->Resolution);
		ContactFieldBrick brick;
		brick.Key = key;
		brick.Resolution = baked.Resolution;
		brick.Minimum = core::Vector3(baked.Minimum.x, baked.Minimum.y, baked.Minimum.z);
		brick.Cell = baked.Cell;
		brick.Band = baked.Band;
		brick.Distances = std::move(baked.Distances);
		store.Set(part, std::move(brick));
		return store.Get<ContactFieldBrick>(part);
	}

	void GatherContactors(
		ecs::Store &store,
		ecs::Entity contact,
		std::vector<Contactor> &out,
		std::vector<ContactBrickRow> &bricks
	) {
		out.clear();
		const SkinContact *settings = store.Get<SkinContact>(contact);
		if (settings == nullptr) return;
		const ecs::Entity part = store.ParentOf(contact);
		const Transform *placement = store.Get<Transform>(part);
		const Bounds *bounds = store.Get<Bounds>(part);
		if (placement == nullptr || bounds == nullptr) return;
		// The part's world box: a contactor touches the mesh only inside it.
		const core::Vector3 &c = placement->Frame.Position;
		const float reach = Length(bounds->HalfExtent) + 0.05f;
		const core::Vector3 low = c - core::Vector3(reach, reach, reach),
							high = c + core::Vector3(reach, reach, reach);

		if (settings->CollideWithParts) {
			std::vector<ecs::Entity> fields;
			store.Query<const Transform, const Collider, const Bounds>().Each([&](ecs::Entity entity,
																				  const Transform &transform,
																				  const Collider &collider,
																				  const Bounds &extent) {
				if (entity == part || collider.Trigger) return;
				if (!Overlaps(transform.Frame.Position, Length(extent.HalfExtent), low, high)) return;
				if (store.Get<ContactField>(entity) != nullptr) {
					fields.push_back(entity);
					return;
				}
				Contactor contactor;
				contactor.Source = entity.Id;
				contactor.Frame = transform.Frame;
				switch (collider.Shape) {
				case ShapeKind::Sphere:
					contactor.Shape = ContactorShape::Sphere;
					contactor.Radius = collider.Extent.X;
					break;
				case ShapeKind::Cylinder:
					contactor.Shape = ContactorShape::Capsule;
					contactor.Radius = collider.Extent.X;
					contactor.HalfLength = std::max(0.0f, collider.Extent.Y - collider.Extent.X);
					break;
				default:
					contactor.Shape = ContactorShape::Box;
					contactor.HalfExtent = collider.Extent;
					break;
				}
				out.push_back(contactor);
			});
			// A part with a contact field presses by its brick, not its box.
			std::sort(fields.begin(), fields.end(), [](ecs::Entity l, ecs::Entity r) { return l.Id < r.Id; });
			for (const ecs::Entity entity : fields) {
				const ContactFieldBrick *brick = ContactFieldBrickOf(store, entity);
				if (brick == nullptr) continue;
				auto found = std::find_if(bricks.begin(), bricks.end(), [&](const ContactBrickRow &row) {
					return row.Key == brick->Key;
				});
				if (found == bricks.end()) {
					bricks.push_back(
						{brick->Key,
						 brick->Resolution,
						 brick->Minimum,
						 brick->Cell,
						 brick->Band,
						 brick->Distances}
					);
					found = bricks.end() - 1;
				}
				Contactor contactor;
				contactor.Source = entity.Id;
				contactor.Frame = store.Get<Transform>(entity)->Frame;
				contactor.Shape = ContactorShape::Field;
				contactor.Brick = static_cast<uint32_t>(found - bricks.begin());
				out.push_back(contactor);
			}
		}
		if (const DeformColliderGroup *group = store.Get<DeformColliderGroup>(contact);
			group != nullptr && group->Group.IsValid()) {
			// Every shape of the group in this model, wherever it is: the group is
			// what the author chose, and a plane has no extent to test.
			const ecs::Entity model = DeformModelOf(store, part);
			store.Query<const DeformCollider>().Each([&](ecs::Entity entity, const DeformCollider &row) {
				if (!row.Enabled || row.Group != group->Group) return;
				if (DeformModelOf(store, entity) != model) return;
				const std::optional<core::CFrame> frame = DeformColliderFrame(store, entity);
				if (!frame) return;
				Contactor contactor;
				contactor.Source = entity.Id;
				contactor.Frame = *frame;
				switch (row.Shape) {
				case DeformColliderShape::Sphere:
					contactor.Shape = ContactorShape::Sphere;
					contactor.Radius = row.Radius;
					break;
				case DeformColliderShape::Capsule:
					contactor.Shape = ContactorShape::Capsule;
					contactor.Radius = row.Radius;
					contactor.HalfLength = std::max(0.0f, row.Length * 0.5f);
					break;
				case DeformColliderShape::Box:
					contactor.Shape = ContactorShape::Box;
					contactor.HalfExtent = row.Size * 0.5f;
					break;
				case DeformColliderShape::Plane:
					contactor.Shape = ContactorShape::Plane;
					break;
				}
				out.push_back(contactor);
			});
		}
		std::sort(out.begin(), out.end(), [](const Contactor &l, const Contactor &r) {
			return l.Source < r.Source;
		});
	}

	void CollectMeshDeformers(ecs::Store &store, MeshDeformRows &out) {
		out.Rows.clear();
		out.Bricks.clear();
		const double now = store.Time().Elapsed;
		std::vector<std::pair<uint64_t, MeshDeformRow>> rows;
		const auto rowOf = [&](ecs::Entity deformer) -> MeshDeformRow * {
			const ecs::Entity part = store.ParentOf(deformer);
			if (!store.Alive(part) || store.Get<Visual>(part) == nullptr) return nullptr;
			for (auto &[id, row] : rows)
				if (id == part.Id) return &row;
			rows.emplace_back(part.Id, MeshDeformRow{});
			rows.back().second.Part = part.Id;
			return &rows.back().second;
		};
		store.Query<const TensionDeformer>().Each([&](ecs::Entity entity, const TensionDeformer &tension) {
			if (!tension.Enabled) return;
			if (MeshDeformRow *row = rowOf(entity)) {
				DeformStep step;
				step.Kind = DeformStepKind::Tension;
				step.Source = entity.Id;
				step.Order = tension.Order;
				step.Tension = tension;
				row->Steps.push_back(std::move(step));
			}
		});
		store.Query<const SkinContact>().Each([&](ecs::Entity entity, const SkinContact &contact) {
			if (!contact.Enabled) return;
			if (MeshDeformRow *row = rowOf(entity)) {
				DeformStep step;
				step.Kind = DeformStepKind::SkinContact;
				step.Source = entity.Id;
				step.Order = contact.Order;
				step.Contact = contact;
				row->Steps.push_back(std::move(step));
			}
		});
		store.Query<const MeshDeformer>().Each([&](ecs::Entity entity, const MeshDeformer &deformer) {
			if (!deformer.Enabled || !deformer.Program.IsValid()) return;
			if (MeshDeformRow *row = rowOf(entity)) {
				DeformStep step;
				step.Kind = DeformStepKind::Program;
				step.Source = entity.Id;
				step.Order = deformer.Order;
				step.Program = deformer;
				row->Steps.push_back(std::move(step));
			}
		});
		store.Query<const WrinkleMesh>().Each([&](ecs::Entity entity, const WrinkleMesh &wrinkle) {
			if (!wrinkle.Enabled) return;
			if (MeshDeformRow *row = rowOf(entity); row && !row->Wrinkle) row->Wrinkle = wrinkle;
		});
		for (auto &[id, cloth] : DeviceClothOf(store)) {
			if (!store.Alive(ecs::Entity(id)) || store.Get<Visual>(ecs::Entity(id)) == nullptr) continue;
			auto found =
				std::find_if(rows.begin(), rows.end(), [&](const auto &row) { return row.first == id; });
			if (found == rows.end()) {
				rows.emplace_back(id, MeshDeformRow{});
				found = rows.end() - 1;
				found->second.Part = id;
			}
			found->second.Cloth = cloth;
		}
		const auto morph = [&](ecs::Entity part) {
			if (!store.Alive(part) || store.Get<Visual>(part) == nullptr ||
				MorphShapesOf(store, part).empty())
				return;
			auto found = std::ranges::find(rows, part.Id, &std::pair<uint64_t, MeshDeformRow>::first);
			if (found == rows.end()) {
				rows.emplace_back(part.Id, MeshDeformRow{});
				found = rows.end() - 1;
				found->second.Part = part.Id;
			}
			const std::span<const MorphWeight> shown = ShownMorphWeights(store, part);
			found->second.Morphs.assign(shown.begin(), shown.end());
		};
		store.Query<const MorphWeights>().Each([&](ecs::Entity part, const MorphWeights &row) {
			if (!row.Targets.empty()) morph(part);
		});
		if (const MorphPoses *poses = store.Resource<MorphPoses>())
			for (const auto &[part, weights] : poses->Parts)
				morph(part);
		std::sort(rows.begin(), rows.end(), [](const auto &l, const auto &r) { return l.first < r.first; });
		for (auto &[id, row] : rows) {
			std::sort(row.Steps.begin(), row.Steps.end(), [](const DeformStep &l, const DeformStep &r) {
				return l.Order != r.Order ? l.Order < r.Order : l.Source < r.Source;
			});
			for (DeformStep &step : row.Steps)
				if (step.Kind == DeformStepKind::SkinContact)
					GatherContactors(store, ecs::Entity(step.Source), step.Contactors, out.Bricks);
			if (const DeformReadback *readback = store.Get<DeformReadback>(ecs::Entity(id)))
				row.WantPositions =
					readback->RequestedAt >= 0.0 && now - readback->RequestedAt <= READBACK_QUIET_SECONDS;
			out.Rows.push_back(std::move(row));
		}
	}

	bool EvaluateDeformedMesh(ecs::Store &store, ecs::Entity part, DeformedMesh &out) {
		std::vector<core::Vector3> posed;
		RestPose rest;
		MeshTopology shape;
		if (!PoseMesh(store, part, posed) || !CaptureRestPose(store, part, rest) ||
			!TopologyOf(store, part, shape))
			return false;
		MeshDeformRows rows;
		CollectMeshDeformers(store, rows);
		const auto found = std::find_if(rows.Rows.begin(), rows.Rows.end(), [&](const MeshDeformRow &row) {
			return row.Part == part.Id;
		});
		const size_t count = posed.size();
		std::vector<glm::vec3> positions(count);
		for (size_t v = 0; v < count; ++v)
			positions[v] = {posed[v].X, posed[v].Y, posed[v].Z};
		std::vector<float> attributes(count * 16, 0.0f);
		if (store.Alive(rest.Editable))
			if (const EditableMesh *mesh = store.Get<EditableMesh>(rest.Editable))
				for (size_t channel = 0; channel < 4; ++channel)
					if (mesh->Attributes[channel].size() == count)
						for (size_t v = 0; v < count; ++v)
							for (size_t k = 0; k < 4; ++k)
								attributes[v * 16 + channel * 4 + k] = mesh->Attributes[channel][v][k];
		const auto column = [&](AttributeRef reference) {
			std::vector<float> values;
			if (!reference.IsValid()) return values;
			values.resize(count);
			for (size_t v = 0; v < count; ++v)
				values[v] = attributes[v * 16 + size_t(reference.Channel) * 4 + size_t(reference.Component)];
			return values;
		};
		const auto write = [&](AttributeRef reference, std::span<const float> values) {
			if (!reference.IsValid()) return;
			for (size_t v = 0; v < values.size() && v < count; ++v)
				attributes[v * 16 + size_t(reference.Channel) * 4 + size_t(reference.Component)] = values[v];
		};
		out.Contacts.clear();
		if (found != rows.Rows.end()) {
			const std::vector<glm::vec3> restRigid = RigidRest(rest);
			std::vector<glm::vec2> uvs(shape.UVs.size());
			for (size_t v = 0; v < uvs.size(); ++v)
				uvs[v] = {shape.UVs[v].X, shape.UVs[v].Y};
			const meshdeform::Topology topology = meshdeform::BuildTopology(restRigid, {}, shape.Indices);
			std::vector<meshdeform::Brick> bricks;
			for (const ContactBrickRow &row : rows.Bricks)
				bricks.push_back(
					{row.Resolution,
					 glm::vec3(row.Minimum.X, row.Minimum.Y, row.Minimum.Z),
					 row.Cell,
					 row.Band,
					 row.Distances}
				);
			for (const DeformStep &step : found->Steps) {
				if (step.Kind == DeformStepKind::Tension) {
					const TensionDeformer &settings = step.Tension;
					std::vector<glm::vec2> coordinates;
					if (settings.Source == TensionSource::Attribute) {
						const auto channel = size_t(std::clamp(settings.SourceAttribute, 0, 3));
						coordinates.resize(count);
						for (size_t v = 0; v < count; ++v)
							coordinates[v] = {
								attributes[v * 16 + channel * 4], attributes[v * 16 + channel * 4 + 1]
							};
					}
					const meshdeform::TensionRest frames = meshdeform::BuildTensionRest(
						topology, restRigid, uvs, coordinates, settings.SourceScale
					);
					std::vector<glm::vec4> measured;
					meshdeform::MeasureTension(topology, frames, positions, column(settings.Slack), measured);
					if (settings.OutputAttribute >= 0 && settings.OutputAttribute < 4)
						for (size_t v = 0; v < count; ++v)
							for (int k = 0; k < 4; ++k)
								attributes[v * 16 + size_t(settings.OutputAttribute) * 4 + size_t(k)] =
									measured[v][k];
					continue;
				}
				if (step.Kind != DeformStepKind::SkinContact) continue;
				std::vector<glm::vec3> normals;
				std::vector<glm::vec4> tangents;
				meshdeform::RebuildNormals(topology, positions, uvs, normals, tangents);
				std::vector<float> softness = column(step.Contact.SoftnessAttribute);
				for (float &s : softness)
					s = std::clamp(s * step.Contact.SoftnessScale, step.Contact.MinSoftness, 1.0f);
				const std::vector<float> regionValues = column(step.Contact.RegionAttribute);
				std::vector<uint32_t> regions(regionValues.size());
				for (size_t v = 0; v < regions.size(); ++v)
					regions[v] = static_cast<uint32_t>(std::lround(regionValues[v]));
				meshdeform::ContactInputs inputs{positions, normals, restRigid, softness, regions};
				meshdeform::ContactState state;
				meshdeform::ContactResult result;
				meshdeform::SolveSkinContact(
					topology, step.Contact, step.Contactors, bricks, inputs, 0.0f, state, result
				);
				positions = std::move(result.Positions);
				write(step.Contact.PressureAttribute, result.Pressure);
				write(step.Contact.MemoryAttribute, result.Memory);
				out.Contacts.emplace_back(step.Source, std::move(result.Reports));
			}
			if (found->Wrinkle) {
				std::vector<glm::vec4> tension;
				const meshdeform::TensionRest tensionRest =
					meshdeform::BuildTensionRest(topology, restRigid, uvs, {}, 1.0f);
				meshdeform::MeasureTension(topology, tensionRest, positions, {}, tension);
				std::vector<glm::vec3> normals;
				std::vector<glm::vec4> tangents;
				meshdeform::RebuildNormals(topology, positions, uvs, normals, tangents);
				const meshdeform::WrinkleTopology fine = meshdeform::BuildWrinkleTopology(
					topology, restRigid, {}, uvs, found->Wrinkle->Subdivision
				);
				meshdeform::WrinkleState state;
				std::vector<glm::vec3> finePositions;
				meshdeform::SolveWrinkles(
					fine,
					*found->Wrinkle,
					positions,
					normals,
					tension,
					column(found->Wrinkle->RadiusAttribute),
					state,
					finePositions
				);
				std::vector<float> fineAttributes(finePositions.size() * 16, 0.0f);
				for (size_t v = 0; v < finePositions.size(); ++v) {
					const uint32_t *c = &fine.CoarseTriangles[size_t(fine.BaseTriangle[v]) * 3];
					const glm::vec3 w = fine.Barycentric[v];
					for (size_t k = 0; k < 16; ++k)
						fineAttributes[v * 16 + k] = attributes[c[0] * 16 + k] * w.x +
													 attributes[c[1] * 16 + k] * w.y +
													 attributes[c[2] * 16 + k] * w.z;
				}
				positions = std::move(finePositions);
				attributes = std::move(fineAttributes);
			}
		}
		out.Positions.resize(positions.size());
		for (size_t v = 0; v < positions.size(); ++v)
			out.Positions[v] = core::Vector3(positions[v].x, positions[v].y, positions[v].z);
		out.Attributes = std::move(attributes);
		return true;
	}
}
