#include "MotionMatching.hpp"
#include "PhysicsDocument.hpp"
#include "ShardPiles.hpp"
#include "UniversePaths.hpp"
#include "WorldPartition.hpp"

#include <engine/bakegraph/Document.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Chars.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/game/WaterSpray.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/BakedProceduralReference.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/DeviceActions.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ProceduralJobs.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/world/RenderingProfile.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <fstream>
#include <new>
#include <optional>
#include <span>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::game {

	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::PropertyDescriptor;
		using ecs::PropertyType;
		using ecs::Store;

		constexpr std::string_view GAME_ROOT = "Game";
		constexpr std::string_view UNIVERSE_ROOT = "UniverseManifest";
		constexpr std::string_view WORLD_ROOT = "World";
		// Large published places port to world documents of a few hundred
		// MiB, about one XML element per 85 bytes. The element cap is raised
		// with the byte cap so neither binds first on a real world.
		// A game document holds its worlds, so it has the same two limits.
		constexpr size_t MAXIMUM_WORLD_BYTES = 512u * 1024u * 1024u;
		constexpr uint32_t MAXIMUM_WORLD_ELEMENTS = 16u * 1000u * 1000u;
		constexpr uint32_t UNIVERSE_FORMAT_VERSION = 1;
		constexpr size_t MAXIMUM_UNIVERSE_WORLDS = 4096;
		// The most superseded properties one instance may carry. Each is compared
		// with every sibling, so without a ceiling a file spends the square of its
		// size. An instance has one of each at most.
		constexpr uint32_t MAXIMUM_INSTANCE_ALIASES = 64;

		// A world's settings, as of format 2. See `WriteWorldProperties`.
		constexpr std::string_view WORLD_PROPERTIES = "WorldProperties";
		constexpr std::string_view RENDERING_PROFILES = "RenderingProfiles";

		// A world's bake pipelines. See `WriteAssetPipelines`.
		//
		// **Not `Pipelines`**, which is the render half's element and is still
		// recognised by the reader below. Two kinds of pipeline under one tag
		// would make a file's meaning depend on which build wrote it.
		constexpr std::string_view ASSET_PIPELINES = "AssetPipelines";
		constexpr std::string_view PROCEDURAL_AUTHORITY = "ProceduralAuthority";
		constexpr std::string_view WORLD_ORIGIN = "WorldOrigin";
		constexpr std::string_view BAKED_PROCEDURAL_REFERENCES = "BakedProceduralReferences";

		// One instance and its subtree, on its own. See
		// `WriteInstanceDocument`.
		constexpr std::string_view INSTANCE_ROOT = "Instance";

		// Whether an instance belongs to the viewer rather than to the game.
		//
		// See `scene::TransientComponent`. Asked here rather than by class,
		// because local ownership also covers particles, interfaces and descendants.
		bool IsTransient(const Store &store, Entity instance) {
			return store.Has<scene::TransientComponent>(instance) ||
				   ecs::IsClientLocalInstance(store, instance);
		}

		// Written as an attribute and never as a property, because the tree
		// carries it. A `Parent` property in the file would be a second answer
		// to a question the nesting already answers, and rule 2 is about
		// exactly that.
		bool IsStructural(core::Name property) {
			static const core::Name PARENT("Parent");
			static const core::Name NAME("Name");
			return property == PARENT || property == NAME;
		}

		bool IsViewerCameraMode(ClassId klass, const PropertyDescriptor &property) {
			return property.Spelling == "CameraType" && property.Kind == ecs::PropertyKind::Resource &&
				   Classes::IsA(klass, scene::CameraClass());
		}

		bool IsViewerCameraMode(const Store &store, Entity instance, const PropertyDescriptor &property) {
			return IsViewerCameraMode(store.ClassOf(instance), property);
		}

		// Whether Lighting only answers for an old `RaytraceOptions` under it. The document has
		// that one as an instance, and a second copy would outlive it.
		bool IsHeldByChild(const Store &store, Entity instance, const PropertyDescriptor &property) {
			static const ecs::ComponentSet &RAYS =
				ecs::ComponentSet::Intern({ecs::Components::Of<scene::RaytraceOptions>()});
			static const ecs::ClassId LIGHTING = Classes::Find(core::Name("Lighting"));
			return property.Reads == &RAYS && store.ClassOf(instance) == LIGHTING &&
				   scene::RaytraceOptionsHolder(store, instance) != instance;
		}

		bool DecodeDocumentProperty(
			const XmlElement &element,
			const ecs::ClassInfo &info,
			const PropertyDescriptor &descriptor,
			PropertyValue &value,
			std::string &error
		) {
			if (element.HasAttribute("type")) {
				PropertyType declared = PropertyType::Opaque;
				const bool known = TypeFromTag(element.Attribute("type"), declared);
				// Name and String share the document tag, regardless of storage. An enum was a
				// string in the files from before its set had a name.
				const bool nowEnum = declared == PropertyType::Name && descriptor.Type == PropertyType::Enum;
				if (known && !nowEnum && TypeTag(declared) != TypeTag(descriptor.Type)) {
					error = "'" + std::string(info.Name.Text()) + "." + std::string(descriptor.Name.Text()) +
							"' is a " + std::string(TypeTag(descriptor.Type)) + " and the file has a " +
							std::string(TypeTag(declared));
					return false;
				}
			}
			if (descriptor.Type == PropertyType::Reference) return true;
			std::string reason;
			if (ParseValue(descriptor.Type, element.Text, value, reason)) {
				if (descriptor.Type == PropertyType::Enum &&
					descriptor.EnumName == world::RenderingProfileEnum())
					value.Name = world::MemberOfFrame(world::FrameNameInFile(element.Text));
				return true;
			}
			error = "'" + std::string(info.Name.Text()) + "." + std::string(descriptor.Name.Text()) +
					"': " + reason;
			return false;
		}

		// The class defaults, one scratch instance per class, built on demand.
		//
		// **This is what makes a save file readable.** A `Part` exposes fifteen
		// properties and a scene sets three; writing all fifteen turns a file
		// into a wall and a one-property change into a diff nobody can read. So
		// each property is compared against a fresh instance of the same class
		// and skipped when it matches - which costs one throwaway instance per
		// class in the file, not per instance.
		//
		// The scratch store is this object's own. Creating the probe in the
		// world being saved would put an instance into somebody's scene for the
		// duration of a save, and a save that mutates what it is saving is the
		// worst possible kind of bug to find.
		class Defaults {
		  public:
			Defaults() : Scratch("game.defaults") {}

			// The default value of one property for a class, or nothing when
			// the class's own instances cannot answer.
			const PropertyValue *Of(ClassId id, const PropertyDescriptor &descriptor) {
				const Entity probe = ProbeFor(id);
				if (probe == NULL_ENTITY) {
					return nullptr;
				}

				const uint64_t key =
					(static_cast<uint64_t>(id.Index) << 32) | static_cast<uint64_t>(descriptor.Name.Id());

				if (const auto found = Values.find(key); found != Values.end()) {
					return found->second.Known ? &found->second.Value : nullptr;
				}

				Cached entry;
				entry.Known = ReadProperty(Scratch, probe, descriptor, entry.Value);
				const auto inserted = Values.emplace(key, entry).first;
				return inserted->second.Known ? &inserted->second.Value : nullptr;
			}

		  private:
			struct Cached {
				PropertyValue Value;
				bool Known = false;
			};

			Entity ProbeFor(ClassId id) {
				if (const auto found = Probes.find(id.Index); found != Probes.end()) {
					return found->second;
				}
				const Entity probe = Scratch.CreateInstance(id);
				Probes.emplace(id.Index, probe);
				return probe;
			}

			Store Scratch;
			std::unordered_map<uint32_t, Entity> Probes;
			std::unordered_map<uint64_t, Cached> Values;
		};

		// Every instance in a world, in the order a document writes them, with
		// each one's document-local id.
		//
		// Built before anything is written, because a reference may point
		// forward - a spotlight naming the part it follows, declared later in
		// the tree - and a writer that assigned ids as it went could not
		// resolve one.
		struct Numbering {
			std::unordered_map<uint64_t, uint32_t> Ids;
			uint32_t Next = 1;
			// Write viewer-local instances too, for a document that never leaves
			// the viewer.
			bool KeepLocal = false;
			// Subtrees a partitioned document leaves out.
			const std::unordered_set<uint64_t> *Omitted = nullptr;

			bool Skips(const Store &store, Entity instance) const {
				if (Omitted != nullptr && Omitted->contains(instance.Id)) return true;
				return KeepLocal ? store.Has<scene::TransientComponent>(instance)
								 : IsTransient(store, instance);
			}

			void Walk(const Store &store, Entity instance) {
				if (Skips(store, instance)) {
					return;
				}

				Ids.emplace(Key(instance), Next++);
				store.EachChild(instance, [&](Entity child) { Walk(store, child); });
			}

			uint32_t Of(Entity instance) const {
				const auto found = Ids.find(Key(instance));
				return found == Ids.end() ? 0 : found->second;
			}

			static uint64_t Key(Entity instance) {
				// The whole id, which already carries the generation in its
				// high bits - so a recycled slot is not mistaken for the
				// instance that used to live in it. Reading the two halves
				// apart would be this file depending on a layout `Entity`
				// deliberately does not expose.
				return instance.Id;
			}
		};

		// **An EditableMesh, EditableImage or RenderCamera named by its content
		// name, written by item id.** The name is `editable-mesh://<entity id>`
		// (or `editable-image://`, or `render-camera://`), and entity ids are
		// minted again on load, so the text alone would name whatever took that
		// id. A Name property pointing at one inside this document is written as
		// `<prefix>#<item id>` instead and resolved after every instance exists,
		// like a `ref`. One outside the document is written unchanged.
		constexpr std::string_view EDITABLE_MESH_PREFIX = "editable-mesh://";
		constexpr std::string_view EDITABLE_IMAGE_PREFIX = "editable-image://";

		// The content prefix a Name value starts with, if it names editable content.
		std::optional<std::string_view> EditablePrefix(std::string_view text) {
			for (const std::string_view prefix :
				 {EDITABLE_MESH_PREFIX, EDITABLE_IMAGE_PREFIX, scene::RENDER_CAMERA_PREFIX})
				if (text.starts_with(prefix)) return prefix;
			return std::nullopt;
		}

		std::optional<std::string> DocumentMeshContent(
			const Store &store,
			const PropertyDescriptor &descriptor,
			const PropertyValue &value,
			const Numbering &numbering
		) {
			if (descriptor.Type != PropertyType::Name || !value.Name.IsValid()) return std::nullopt;
			const std::string_view text = value.Name.Text();
			const auto prefix = EditablePrefix(text);
			if (!prefix) return std::nullopt;
			uint64_t id = 0;
			const char *first = text.data() + prefix->size();
			const char *last = text.data() + text.size();
			if (std::from_chars(first, last, id).ec != std::errc{}) return std::nullopt;
			const Entity mesh(id);
			if (!store.Alive(mesh)) return std::nullopt;
			const uint32_t item = numbering.Of(mesh);
			if (item == 0) return std::nullopt;
			return std::string(*prefix) + "#" + std::to_string(item);
		}

		// The item id in a document-local editable content name, if `text` is one.
		std::optional<uint32_t>
		DocumentMeshTarget(const PropertyDescriptor &descriptor, std::string_view text) {
			if (descriptor.Type != PropertyType::Name) return std::nullopt;
			const auto prefix = EditablePrefix(text);
			if (!prefix || text.size() <= prefix->size() || text[prefix->size()] != '#') return std::nullopt;
			uint32_t item = 0;
			const char *first = text.data() + prefix->size() + 1;
			const char *last = text.data() + text.size();
			const auto parsed = std::from_chars(first, last, item);
			if (parsed.ec != std::errc{} || parsed.ptr != last || item == 0) return std::nullopt;
			return item;
		}

		// The block that declares every saved script component a document uses.
		// See `WriteComponentDefinitions`.
		constexpr std::string_view COMPONENT_DEFINITIONS = "ComponentDefinitions";

		// Whether a game file carries `component`: any described (script or
		// plugin) component. An instance that carries one saves it, with its
		// definition, so the file loads in a process that never declared it.
		bool SavedComponent(ecs::ComponentId component) {
			return ecs::Schemas::Of(component) != nullptr;
		}

		// The saved components `instance` carries, by name, so a file diffs the
		// same whatever order this process registered them in.
		std::vector<ecs::ComponentId> SavedComponentsOf(const Store &store, Entity instance) {
			std::vector<ecs::ComponentId> saved;
			for (const ecs::ComponentId component : store.ComponentsOf(instance)) {
				if (SavedComponent(component)) saved.push_back(component);
			}
			std::sort(saved.begin(), saved.end(), [](ecs::ComponentId left, ecs::ComponentId right) {
				return ecs::Components::Describe(left).Name.Text() <
					   ecs::Components::Describe(right).Name.Text();
			});
			return saved;
		}

		// Writes an instance's saved script components, its attributes and its
		// `CollectionService` tags.
		//
		// `<Component name>` holds one `<Field name type>` per field, in the
		// property text form. A reference field is written as a document id
		// and only when its target is in the same document, as a reference
		// property is. `<Attribute name type>` holds one attribute each, and
		// `<Tag>` one tag name each, sorted, because a mask's bits mean nothing
		// outside the world that numbered them.
		void WriteScriptState(
			XmlWriter &writer,
			const Store &store,
			Entity instance,
			const Numbering &numbering,
			std::vector<InstanceDocumentExternalReference> *externalReferences = nullptr
		) {
			for (const ecs::ComponentId component : SavedComponentsOf(store, instance)) {
				const ecs::Schema &schema = *ecs::Schemas::Of(component);
				const void *held = store.GetComponent(instance, component);
				writer.Open("Component");
				writer.Attribute("name", ecs::Components::Describe(component).Name.Text());
				for (const ecs::FieldDescriptor &field : schema.Fields()) {
					alignas(8) std::array<std::byte, 8> scratch{};
					const void *bytes =
						held != nullptr ? ecs::Schemas::ReadField(held, field, scratch.data()) : nullptr;
					PropertyValue value;
					if (!ValueFromBytes(field.Type, bytes, value)) continue;
					std::string text;
					if (field.Type == PropertyType::Reference) {
						const uint32_t target =
							value.Reference == NULL_ENTITY ? 0 : numbering.Of(value.Reference);
						if (target == 0) {
							if (externalReferences != nullptr && value.Reference != NULL_ENTITY)
								externalReferences->push_back(
									{core::Name(field.Spelling),
									 value.Reference,
									 numbering.Of(instance),
									 ecs::Components::Describe(component).Name,
									 instance}
								);
							continue;
						}
						text = std::to_string(target);
					} else {
						text = FormatValue(value);
					}
					writer.Open("Field");
					writer.Attribute("name", field.Spelling);
					writer.Attribute("type", TypeTag(field.Type));
					writer.Text(text);
					writer.Close();
				}
				writer.Close();
			}

			std::vector<core::Name> attributes = ecs::AttributeNames(store, instance);
			std::sort(attributes.begin(), attributes.end(), [](core::Name left, core::Name right) {
				return left.Text() < right.Text();
			});
			for (const core::Name name : attributes) {
				ecs::AttributeValue held;
				PropertyValue value;
				if (!ecs::GetAttribute(store, instance, name, held) || !AttributeToValue(held, value))
					continue;
				writer.Open("Attribute");
				writer.Attribute("name", name.Text());
				writer.Attribute("type", TypeTag(value.Type));
				writer.Text(FormatValue(value));
				writer.Close();
			}

			const scene::Tags *tags = store.Get<scene::Tags>(instance);
			const scene::TagTable *table = store.Resource<scene::TagTable>();
			if (tags == nullptr || table == nullptr) return;
			std::vector<core::Name> names = table->Describe(tags->Mask);
			std::sort(names.begin(), names.end(), [](core::Name left, core::Name right) {
				return left.Text() < right.Text();
			});
			for (const core::Name name : names) {
				writer.Open("Tag");
				writer.Text(name.Text());
				writer.Close();
			}
		}

		void WriteInstance(
			XmlWriter &writer,
			Store &store,
			Entity instance,
			const Numbering &numbering,
			Defaults &defaults,
			std::vector<InstanceDocumentIdentity> *identities = nullptr,
			bool includeChildren = true,
			std::vector<InstanceDocumentExternalReference> *externalReferences = nullptr
		) {
			// Viewer-local instances and their subtrees do not belong in a game file.
			if (numbering.Skips(store, instance)) {
				return;
			}

			const ClassId id = store.ClassOf(instance);
			if (!id.IsValid()) {
				// Not every entity is an instance - a resource-carrying row, a
				// predicted entity - and a document holds instances. Skipped
				// rather than written as a class nobody can read back.
				return;
			}

			const ecs::ClassInfo &info = Classes::Describe(id);

			writer.Open("Item");
			writer.Attribute("class", info.Name.Text());

			if (const core::Name name = store.InstanceNameOf(instance); name.IsValid()) {
				writer.Attribute("name", name.Text());
			}
			writer.Attribute("id", std::to_string(numbering.Of(instance)));
			if (identities != nullptr) identities->push_back({numbering.Of(instance), instance});

			for (const PropertyDescriptor &descriptor : info.Properties) {
				if (IsStructural(descriptor.Name) || !descriptor.Writable || !descriptor.DocumentWritable) {
					continue;
				}
				// CameraType is the current viewer's controller mode, not a value
				// owned by the camera. It cannot be restored before a viewer exists.
				if (IsViewerCameraMode(store, instance, descriptor)) continue;
				if (IsHeldByChild(store, instance, descriptor)) continue;

				PropertyValue value;
				if (!ReadProperty(store, instance, descriptor, value)) {
					// The instance does not carry what the getter reads. Not an
					// error: whether a part is simulated is an archetype, so an
					// anchored part has no `scene::Motion` for a dynamic-only
					// property to read from.
					continue;
				}

				if (descriptor.Type == PropertyType::Reference) {
					// **Only a reference inside this document is written.** One
					// pointing at an instance in another world is meaningless in
					// a file - `Entity` is a handle within one world and says so
					// - and writing a dangling id would resolve to whatever
					// happened to take that number on load.
					const uint32_t target =
						value.Reference == NULL_ENTITY ? 0 : numbering.Of(value.Reference);
					if (target == 0) {
						if (externalReferences != nullptr && value.Reference != NULL_ENTITY) {
							externalReferences->push_back(
								{descriptor.Name, value.Reference, numbering.Of(instance), {}, instance}
							);
						}
						continue;
					}

					writer.Open("Property");
					writer.Attribute("name", descriptor.Name.Text());
					writer.Attribute("type", TypeTag(descriptor.Type));
					writer.Text(std::to_string(target));
					writer.Close();
					continue;
				}

				const bool present =
					descriptor.DocumentsPresence &&
					std::ranges::all_of(descriptor.Reads->Ids(), [&](ecs::ComponentId component) {
						return store.HasComponent(instance, component);
					});
				if (const PropertyValue *fallback = defaults.Of(id, descriptor);
					!present && fallback != nullptr && ValuesEqual(value, *fallback)) {
					continue;
				}

				writer.Open("Property");
				writer.Attribute("name", descriptor.Name.Text());
				writer.Attribute("type", TypeTag(descriptor.Type));
				writer.Text(
					DocumentMeshContent(store, descriptor, value, numbering).value_or(FormatValue(value))
				);
				writer.Close();
			}

			WriteScriptState(writer, store, instance, numbering, externalReferences);

			if (includeChildren) {
				store.EachChild(instance, [&](Entity child) {
					WriteInstance(
						writer, store, child, numbering, defaults, identities, true, externalReferences
					);
				});
			}

			writer.Close();
		}

		// A reference waiting for the instance it names to exist.
		struct PendingReference {
			Entity Instance;
			core::Name Property;
			uint32_t Target = 0;
			// A Name property naming an EditableMesh or EditableImage in the same
			// document by its item id; see `DocumentMeshContent`.
			bool MeshContent = false;
			// Set when `Property` is a reference field of this saved script
			// component rather than a property of the instance's class.
			ecs::ComponentId Component{};
		};

		bool RestoreDocumentReference(
			Store &store, const PendingReference &reference, Entity target, std::string &error
		) {
			if (reference.Component.IsValid()) {
				const ecs::Schema *schema = ecs::Schemas::Of(reference.Component);
				const ecs::FieldDescriptor *field =
					schema != nullptr ? schema->Find(reference.Property) : nullptr;
				void *data = store.GetComponentMutable(reference.Instance, reference.Component);
				if (field != nullptr && data != nullptr &&
					(field->Packing == ecs::FieldPacking::Native
						 ? (std::memcpy(
								static_cast<std::byte *>(data) + field->Offset, &target, sizeof(target)
							),
							true)
						 : ecs::Schemas::WriteField(data, *field, &target)))
					return true;
				error = "'" + std::string(ecs::Components::Describe(reference.Component).Name.Text()) + "." +
						std::string(reference.Property.Text()) + "' refused reference to instance " +
						std::to_string(reference.Target);
				return false;
			}
			if (reference.MeshContent) {
				core::Name content = scene::EditableMeshContentName(store, target);
				if (!content.IsValid()) content = scene::EditableImageContentName(store, target);
				if (!content.IsValid()) content = scene::RenderCameraContentName(store, target);
				const auto &info = Classes::Describe(store.ClassOf(reference.Instance));
				const auto descriptor =
					std::find_if(info.Properties.begin(), info.Properties.end(), [&](const auto &candidate) {
						return candidate.Name == reference.Property;
					});
				PropertyValue value;
				value.Type = PropertyType::Name;
				value.Name = content;
				if (content.IsValid() && descriptor != info.Properties.end() &&
					WriteProperty(store, reference.Instance, *descriptor, value))
					return true;
				error = "'" + std::string(info.Name.Text()) + "." + std::string(reference.Property.Text()) +
						"' refused the content of instance " + std::to_string(reference.Target);
				return false;
			}
			if (store.AdoptOnly() && ecs::IsClientLocalInstance(store, reference.Instance)
					? store.SetPropertyAuthored(
						  reference.Instance, reference.Property, &target, sizeof(target)
					  )
					: store.RestoreReference(reference.Instance, reference.Property, target)) {
				return true;
			}
			const auto &owner = Classes::Describe(store.ClassOf(reference.Instance));
			error = "'" + std::string(owner.Name.Text()) + "." + std::string(reference.Property.Text()) +
					"' refused reference to instance " + std::to_string(reference.Target);
			return false;
		}

		bool HasExplicitTerrainChild(
			const XmlDocument &document, const XmlElement &element, const ecs::ClassInfo &info
		) {
			if (info.Name != core::Name("Workspace")) return false;
			for (const uint32_t index : element.Children) {
				const XmlElement *child = document.At(index);
				if (child != nullptr && child->Name == "Item" && child->Attribute("class") == "Terrain")
					return true;
			}
			return false;
		}

		enum class LegacyTerrainField { None, Enabled, Generator, Seed, ChunkExtent, ViewDistance };

		bool DecodeLegacyTerrainProperty(
			core::Name property,
			const XmlElement &element,
			bool explicitTerrainChild,
			LegacyTerrainField &field,
			PropertyValue &value,
			std::string &error
		) {
			PropertyType type = PropertyType::Opaque;
			field = LegacyTerrainField::None;
			if (property == core::Name("TerrainEnabled")) {
				type = PropertyType::Bool;
				field = LegacyTerrainField::Enabled;
			} else if (property == core::Name("TerrainGenerator")) {
				type = PropertyType::Name;
				field = LegacyTerrainField::Generator;
			} else if (property == core::Name("TerrainSeed")) {
				type = PropertyType::Int64;
				field = LegacyTerrainField::Seed;
			} else if (property == core::Name("TerrainChunkSize")) {
				type = PropertyType::Float;
				field = LegacyTerrainField::ChunkExtent;
			} else if (property == core::Name("TerrainViewDistance")) {
				type = PropertyType::Float;
				field = LegacyTerrainField::ViewDistance;
			}
			if (field == LegacyTerrainField::None || explicitTerrainChild) return true;
			PropertyDescriptor descriptor;
			descriptor.Name = property;
			descriptor.Type = type;
			const auto &info = Classes::Describe(Classes::Find(core::Name("Workspace")));
			return DecodeDocumentProperty(element, info, descriptor, value, error);
		}

		// Older world files put the terrain recipe on Workspace. Keep this
		// import-only bridge until those files have been saved with a Terrain item.
		bool ReadLegacyWorkspaceTerrainProperty(
			Store &store,
			Entity workspace,
			core::Name property,
			const XmlElement &element,
			bool explicitTerrainChild,
			std::string &error
		) {
			LegacyTerrainField field;
			PropertyValue value;
			if (!DecodeLegacyTerrainProperty(property, element, explicitTerrainChild, field, value, error))
				return true;
			if (field == LegacyTerrainField::None) return false;
			// An explicit Terrain child is the canonical authored value.
			if (explicitTerrainChild) {
				ENGINE_WARN(
					"legacy Workspace.{} ignored because the world contains Workspace.Terrain",
					property.Text()
				);
				return true;
			}

			const ClassId terrainClass = Classes::Find(core::Name("Terrain"));
			const Entity terrain =
				terrainClass.IsValid() ? store.FindFirstChildWhichIsA(workspace, terrainClass) : NULL_ENTITY;
			scene::Terrain *recipe =
				terrain != NULL_ENTITY ? store.GetMutable<scene::Terrain>(terrain) : nullptr;
			if (recipe == nullptr) {
				recipe = store.ResourceMutable<scene::Terrain>();
				if (recipe == nullptr) {
					store.SetResource(scene::Terrain{});
					recipe = store.ResourceMutable<scene::Terrain>();
				}
			}
			if (recipe == nullptr) {
				error = "could not retain legacy Workspace terrain settings";
				return true;
			}

			switch (field) {
			case LegacyTerrainField::Enabled:
				recipe->Enabled = value.Bool;
				break;
			case LegacyTerrainField::Generator:
				recipe->Generator = value.Name;
				break;
			case LegacyTerrainField::Seed:
				recipe->Seed = static_cast<uint64_t>(value.Int64);
				break;
			case LegacyTerrainField::ChunkExtent:
				recipe->ChunkExtent = value.Float;
				break;
			case LegacyTerrainField::ViewDistance:
				recipe->ViewDistance = value.Float;
				break;
			case LegacyTerrainField::None:
				break;
			}
			return true;
		}

		bool UniqueInstanceIds(const XmlDocument &document, const XmlElement &root, std::string &error) {
			std::unordered_set<uint32_t> seen;
			std::vector<const XmlElement *> pending{&root};
			while (!pending.empty()) {
				const XmlElement *parent = pending.back();
				pending.pop_back();
				for (const uint32_t index : parent->Children) {
					const XmlElement *child = document.At(index);
					if (child == nullptr || child->Name != "Item") continue;
					const std::string_view text = child->Attribute("id");
					uint32_t id = 0;
					if (!text.empty() &&
						std::from_chars(text.data(), text.data() + text.size(), id).ec == std::errc{} &&
						id != 0 && !seen.insert(id).second) {
						error = "duplicate instance id " + std::to_string(id);
						if (root.Name == WORLD_ROOT && !root.Attribute("name").empty())
							error += " in world '" + std::string(root.Attribute("name")) + "'";
						return false;
					}
					pending.push_back(child);
				}
			}
			return true;
		}

		// A described component's value, constructed and destroyed through its
		// own type, because a `String` field owns an allocation.
		class ComponentBlob {
		  public:
			ComponentBlob(const ecs::Schema &schema, const ecs::TypeDescriptor &type)
				: Layout(schema), Type(type) {
				if (Layout.Size() == 0) return;
				Bytes = ::operator new(Layout.Size(), std::align_val_t(Layout.Alignment()));
				Type.DefaultConstruct(Bytes, 1);
			}
			~ComponentBlob() {
				if (Bytes == nullptr) return;
				Type.Destruct(Bytes, 1);
				::operator delete(Bytes, std::align_val_t(Layout.Alignment()));
			}
			ComponentBlob(const ComponentBlob &) = delete;
			ComponentBlob &operator=(const ComponentBlob &) = delete;

			void *Raw() {
				return Bytes;
			}

		  private:
			const ecs::Schema &Layout;
			const ecs::TypeDescriptor &Type;
			void *Bytes = nullptr;
		};

		// Reads one `<Component>` onto `instance`. Never refuses the document:
		// a component this process refused or does not know, or a field that no
		// longer fits, loses that value and is said in the log.
		void ReadScriptComponent(
			const XmlDocument &document,
			const XmlElement &element,
			Store &store,
			Entity instance,
			const std::vector<core::Name> &refused,
			std::vector<PendingReference> &pending
		) {
			const core::Name name(element.Attribute("name"));
			if (std::find(refused.begin(), refused.end(), name) != refused.end()) return;
			const ecs::ComponentId component = ecs::Components::Find(name);
			const ecs::Schema *schema = component.IsValid() ? ecs::Schemas::Of(component) : nullptr;
			if (schema == nullptr) {
				ENGINE_WARN(
					"game file: no script component '{}' is declared; the instance loads without it",
					name.IsValid() ? name.Text() : "?"
				);
				return;
			}

			ComponentBlob value(*schema, ecs::Components::Describe(component));
			std::vector<std::pair<core::Name, uint32_t>> references;
			for (const uint32_t index : element.Children) {
				const XmlElement *child = document.At(index);
				if (child == nullptr || child->Name != "Field") continue;
				const core::Name fieldName(child->Attribute("name"));
				const ecs::FieldDescriptor *field = schema->Find(fieldName);
				PropertyType written = PropertyType::Opaque;
				// Name and String share the document tag, as properties do.
				if (field == nullptr || !TypeFromTag(child->Attribute("type"), written) ||
					TypeTag(written) != TypeTag(field->Type)) {
					ENGINE_WARN(
						"game file: '{}' has no {} field '{}', ignored",
						name.Text(),
						child->Attribute("type"),
						child->Attribute("name")
					);
					continue;
				}
				if (field->Type == PropertyType::Reference) {
					uint32_t target = 0;
					const std::string &text = child->Text;
					if (std::from_chars(text.data(), text.data() + text.size(), target).ec == std::errc{} &&
						target != 0)
						references.emplace_back(fieldName, target);
					continue;
				}
				PropertyValue parsed;
				std::string reason;
				const bool enumKnown = field->Type != PropertyType::Enum || !field->Enum.IsValid();
				if (!ParseValue(field->Type, child->Text, parsed, reason) ||
					(!enumKnown && !ecs::EnumTable::Has(field->Enum, parsed.Name))) {
					ENGINE_WARN(
						"game file: '{}.{}' refused '{}', ignored", name.Text(), fieldName.Text(), child->Text
					);
					continue;
				}
				void *target = static_cast<std::byte *>(value.Raw()) + field->Offset;
				if (field->Type == PropertyType::String) {
					*static_cast<std::string *>(target) = parsed.String;
				} else if (field->Packing == ecs::FieldPacking::Native) {
					std::memcpy(target, ValueSlot(parsed), field->Size);
				} else {
					ecs::Schemas::WriteField(value.Raw(), *field, ValueSlot(parsed));
				}
			}
			store.SetComponent(instance, component, value.Raw());
			for (const auto &[field, target] : references) {
				PendingReference reference{instance, field, target};
				reference.Component = component;
				pending.push_back(reference);
			}
		}

		// Reads one `<Attribute>` onto `instance`, or warns and drops it.
		void ReadInstanceAttribute(const XmlElement &element, Store &store, Entity instance) {
			const core::Name name(element.Attribute("name"));
			PropertyType type = PropertyType::Opaque;
			PropertyValue parsed;
			ecs::AttributeValue value;
			std::string reason;
			// The shared "string" tag reads back as an owned string, which is
			// what a script's string attribute holds.
			const bool typed = TypeFromTag(element.Attribute("type"), type);
			if (type == PropertyType::Name) type = PropertyType::String;
			if (!name.IsValid() || !typed || !ParseValue(type, element.Text, parsed, reason) ||
				!ValueToAttribute(parsed, value) || !ecs::SetAttribute(store, instance, name, value)) {
				ENGINE_WARN(
					"game file: attribute '{}' of type '{}' refused, ignored",
					element.Attribute("name"),
					element.Attribute("type")
				);
			}
		}

		// Planar portals were removed from the engine. A saved `Portal` item is
		// skipped with its children, and the log names it, so an old file still
		// opens with the rest of its world. Returns whether `element` was one.
		bool SkipRetiredPortal(const XmlElement &element) {
			if (element.Attribute("class") != "Portal") return false;
			ENGINE_WARN(
				"game file: Portal '{}' was not loaded: planar portals were replaced by Wormhole; author a "
				"Wormhole doorway instead",
				element.Attribute("name")
			);
			return true;
		}

		// A cloud's shadows were an instance under it. A saved `CloudShadows` gives its
		// settings to the cloud and goes, unless something hangs under it.
		void FoldRetiredCloudShadows(
			const XmlElement &element, Store &store, std::unordered_map<uint32_t, Entity> &byId
		) {
			if (element.Attribute("class") != "CloudShadows" || !element.HasAttribute("id")) return;
			uint32_t local = 0;
			const std::string_view text = element.Attribute("id");
			if (std::from_chars(text.data(), text.data() + text.size(), local).ec != std::errc{}) return;
			const auto found = byId.find(local);
			if (found == byId.end() || !scene::FoldCloudShadows(store, found->second)) return;
			bool parent = false;
			store.EachChild(found->second, [&](Entity) { parent = true; });
			if (parent) return;
			ENGINE_INFO(
				"game file: CloudShadows '{}' was moved into the properties of its cloud",
				element.Attribute("name")
			);
			store.DestroyInstance(found->second);
			byId.erase(found);
		}

		bool ReadInstance(
			const XmlDocument &document,
			const XmlElement &element,
			Store &store,
			Entity parent,
			std::unordered_map<uint32_t, Entity> &byId,
			std::vector<PendingReference> &pending,
			std::string &error,
			const std::vector<core::Name> &refusedComponents,
			const std::unordered_map<uint32_t, Entity> *handles = nullptr,
			bool viewerLocal = false
		) {
			if (SkipRetiredPortal(element)) return true;
			const std::string_view className = element.Attribute("class");
			const ClassId id = Classes::Find(core::Name(className));
			if (!id.IsValid()) {
				// **Refused rather than skipped**, and the file names what it
				// wanted. A game file holding a class this build does not have
				// is a file from a newer engine or a file for a game with a
				// module this program did not link, and silently dropping the
				// instance would open a world that is missing things nobody can
				// name.
				error = "no class named '" + std::string(className) + "'";
				return false;
			}

			uint32_t local = 0;
			if (element.HasAttribute("id")) {
				const std::string_view text = element.Attribute("id");
				if (std::from_chars(text.data(), text.data() + text.size(), local).ec != std::errc{})
					local = 0;
			}

			// A restore hands back the handle this instance had when it was
			// written. One that is taken here, or a class that cannot hold it,
			// falls back to a new handle rather than refusing the world.
			const bool localParent = viewerLocal || ecs::IsClientLocalInstance(store, parent);
			Entity instance = NULL_ENTITY;
			if (!localParent && handles != nullptr && local != 0) {
				if (const auto wanted = handles->find(local); wanted != handles->end())
					instance = store.CreateInstanceAt(id, wanted->second, element.Attribute("name"));
			}
			if (instance == NULL_ENTITY) {
				instance = localParent ? store.CreatePredictedInstance(id, element.Attribute("name"))
									   : store.CreateInstance(id, element.Attribute("name"));
			}
			if (instance == NULL_ENTITY) {
				error = "the world refused an instance of '" + std::string(className) + "'";
				return false;
			}
			if (localParent) store.Set(instance, ecs::ClientLocal{});

			if (parent != NULL_ENTITY) {
				store.SetParent(instance, parent);
			}

			if (local != 0) {
				byId.emplace(local, instance);
			}

			const ecs::ClassInfo &info = Classes::Describe(id);
			const bool explicitTerrainChild = HasExplicitTerrainChild(document, element, info);

			// Apply legacy aliases first so canonical properties win in either
			// document order, including an explicit default-valued selector.
			uint32_t aliasesRead = 0;
			for (const bool aliases : {true, false}) {
				for (const uint32_t childIndex : element.Children) {
					const XmlElement *child = document.At(childIndex);
					if (child == nullptr) {
						continue;
					}

					if (child->Name == "Item") {
						if (aliases) continue;
						if (!ReadInstance(
								document,
								*child,
								store,
								instance,
								byId,
								pending,
								error,
								refusedComponents,
								handles
							)) {
							return false;
						}
						FoldRetiredCloudShadows(*child, store, byId);
						continue;
					}

					if (child->Name == "Tag") {
						if (aliases) continue;
						if (!scene::AddTag(store, instance, core::Name(child->Text))) {
							ENGINE_WARN("game file: tag '{}' refused, the tag table is full", child->Text);
						}
						continue;
					}

					if (child->Name == "Component" || child->Name == "Attribute") {
						if (aliases) continue;
						if (child->Name == "Component") {
							ReadScriptComponent(
								document, *child, store, instance, refusedComponents, pending
							);
						} else {
							ReadInstanceAttribute(*child, store, instance);
						}
						continue;
					}

					if (child->Name != "Property") {
						continue;
					}

					const core::Name property(child->Attribute("name"));

					const PropertyDescriptor *descriptor = nullptr;
					for (const PropertyDescriptor &candidate : info.Properties) {
						if (candidate.Name == property) {
							descriptor = &candidate;
							break;
						}
					}

					if (descriptor == nullptr) {
						if (aliases) continue;
						if (info.Name == core::Name("Workspace") &&
							ReadLegacyWorkspaceTerrainProperty(
								store, instance, property, *child, explicitTerrainChild, error
							)) {
							if (!error.empty()) return false;
							continue;
						}
						// **Ignored rather than refused, and the asymmetry with an
						// unknown class is deliberate.** A property this build does
						// not have is a field that was removed or renamed, and
						// dropping it loses one value; a class this build does not
						// have loses a whole subtree. Those deserve different
						// answers, and treating them the same would either make
						// every engine update reject old files or make a missing
						// module invisible.
						ENGINE_WARN(
							"game file: '{}' has no property '{}', ignored",
							info.Name.Text(),
							property.IsValid() ? property.Text() : "?"
						);
						continue;
					}
					if (aliases != !descriptor->DocumentSupersededBy.empty()) continue;
					if (IsViewerCameraMode(store, instance, *descriptor)) {
						ENGINE_WARN(
							"game file: viewer-local CameraType on '{}' was ignored", info.Name.Text()
						);
						continue;
					}
					bool superseded = false;
					bool aliasRequired = false;
					bool aliasSatisfied = false;
					if (!descriptor->DocumentSupersededBy.empty()) {
						if (++aliasesRead > MAXIMUM_INSTANCE_ALIASES) {
							error = "an instance of '" + std::string(className) + "' repeats property '" +
									std::string(property.Text()) + "' too many times";
							return false;
						}
						for (const uint32_t siblingIndex : element.Children) {
							const XmlElement *sibling = document.At(siblingIndex);
							if (sibling == nullptr || sibling->Name != "Property") continue;
							const core::Name siblingName(sibling->Attribute("name"));
							if (descriptor->DocumentAliasRequiredBy.IsValid() &&
								siblingName == descriptor->DocumentAliasRequiredBy &&
								sibling->Text == descriptor->DocumentAliasRequiredValue.Text())
								aliasRequired = true;
							if (descriptor->DocumentAliasSatisfiedBy.IsValid() &&
								siblingName == descriptor->DocumentAliasSatisfiedBy &&
								sibling->Text == child->Text)
								aliasSatisfied = true;
							if (sibling->Text == child->Text && std::find(
																	descriptor->DocumentSupersededBy.begin(),
																	descriptor->DocumentSupersededBy.end(),
																	siblingName
																) != descriptor->DocumentSupersededBy.end()) {
								superseded = true;
							}
						}
					}
					const bool skipAlias =
						(superseded && !aliasRequired) || (aliasRequired && aliasSatisfied);

					PropertyValue value;
					if (!DecodeDocumentProperty(*child, info, *descriptor, value, error)) return false;

					if (descriptor->Type == PropertyType::Reference) {
						if (skipAlias) continue;
						uint32_t target = 0;
						const std::string &text = child->Text;
						if (std::from_chars(text.data(), text.data() + text.size(), target).ec ==
								std::errc{} &&
							target != 0) {
							// Deferred, because the instance it names may not exist
							// yet - a reference pointing forward in the tree is
							// ordinary, and resolving in one pass would silently
							// drop every one of them.
							pending.push_back(PendingReference{instance, property, target});
						}
						continue;
					}

					if (skipAlias) continue;

					if (const auto target = DocumentMeshTarget(*descriptor, child->Text)) {
						pending.push_back(PendingReference{instance, property, *target, true});
						continue;
					}

					// A viewer-local instance is this process's own, so a replica
					// that refuses runtime writes still takes it.
					const bool written = localParent
											 ? WriteAuthoredProperty(store, instance, *descriptor, value)
											 : WriteProperty(store, instance, *descriptor, value);
					if (!written) {
						error = "'" + std::string(info.Name.Text()) + "." + std::string(property.Text()) +
								"' refused the value '" + child->Text + "'";
						return false;
					}
				}
			}

			return true;
		}

		void WriteSources(XmlWriter &writer, const Store &store) {
			const auto *cache = store.Resource<script::SourceCache>();
			if (cache == nullptr || cache->Count() == 0) {
				return;
			}

			writer.Open("Sources");
			for (const script::SourceRow &row : cache->Entries()) {
				writer.Open("Source");
				writer.Attribute("path", row.Path.IsValid() ? row.Path.Text() : "");

				// CDATA rather than escaped text. A program is the one thing in
				// this format a person reads in the file, and `&lt;` on every
				// comparison makes it unreadable. `XmlWriter::Verbatim` handles
				// the `]]>` case, which is ordinary code rather than a corner.
				writer.Verbatim(row.Text);
				writer.Close();
			}
			writer.Close();
		}

		// Source-path descriptors include active and inactive language bodies.
		void CollectOwnSourcePaths(const Store &store, Entity instance, std::vector<core::Name> &out) {
			const ClassId id = store.ClassOf(instance);
			if (id.IsValid()) {
				for (const PropertyDescriptor &descriptor : Classes::Describe(id).Properties) {
					if (!descriptor.DocumentSourcePath || descriptor.Type != PropertyType::Name) continue;
					core::Name path;
					if (store.GetProperty(instance, descriptor, &path, sizeof(path)) && path.IsValid())
						out.push_back(path);
				}
			}
		}

		// Every script path a subtree names, in walk order.
		void CollectSourcePaths(const Store &store, Entity instance, std::vector<core::Name> &out) {
			CollectOwnSourcePaths(store, instance, out);
			store.EachChild(instance, [&](Entity child) { CollectSourcePaths(store, child, out); });
		}

		// `WriteSources`, restricted to a set of paths.
		void WriteSourcesFor(XmlWriter &writer, const Store &store, const std::vector<core::Name> &paths) {
			if (paths.empty()) {
				return;
			}

			const auto *cache = store.Resource<script::SourceCache>();
			if (cache == nullptr || cache->Count() == 0) {
				return;
			}

			bool opened = false;
			for (const script::SourceRow &row : cache->Entries()) {
				if (std::find(paths.begin(), paths.end(), row.Path) == paths.end()) {
					continue;
				}

				if (!opened) {
					writer.Open("Sources");
					opened = true;
				}

				writer.Open("Source");
				writer.Attribute("path", row.Path.IsValid() ? row.Path.Text() : "");
				writer.Verbatim(row.Text);
				writer.Close();
			}

			if (opened) {
				writer.Close();
			}
		}

		// `ReadSources`, into a world that already has scripts of its own.
		void MergeSources(const XmlDocument &document, const XmlElement &element, Store &store) {
			script::SourceCache cache;
			if (const auto *existing = store.Resource<script::SourceCache>(); existing != nullptr) {
				cache = *existing;
			}

			for (const uint32_t index : element.Children) {
				const XmlElement *source = document.At(index);
				if (source == nullptr || source->Name != "Source") {
					continue;
				}

				const std::string_view path = source->Attribute("path");
				if (path.empty()) {
					continue;
				}

				// **The incoming text wins a collision**, because the thing
				// being moved is the thing being asked for. Two worlds holding
				// different programs at one path is already a name clash the
				// author has to resolve; silently keeping the old one would
				// move a script whose body changed on arrival.
				cache.Set(core::Name(path), source->Text);
			}

			if (cache.Count() > 0) {
				store.SetResource(cache);
			}
		}

		void WriteRenderingProfiles(XmlWriter &writer, const graph::PipelineSet &profiles) {
			if (profiles.Count() == 0) {
				return;
			}

			writer.Open(RENDERING_PROFILES);
			writer.Verbatim(graph::Write(profiles));
			writer.Close();
		}

		void ReadRenderingProfiles(const XmlElement &element, graph::PipelineSet &profiles) {
			graph::PipelineDocumentError error;
			if (graph::Read(element.Text, profiles, error) == graph::PipelineDocumentStatus::Ok) {
				graph::OfferFrames(profiles);
				return;
			}

			ENGINE_WARN("rendering profiles: {}; the universe loads with the standard graph", error.Reason);
			profiles.Clear();
		}

		// A malformed render graph loses authored rendering data, not the world's
		// instances. The standard graph is a safe fallback and the document stays
		// repairable in Studio.
		void ReadPipelines(const XmlElement &element, Store &store) {
			graph::PipelineSet set;
			graph::PipelineDocumentError error;
			if (graph::Read(element.Text, set, error) != graph::PipelineDocumentStatus::Ok) {
				ENGINE_WARN("world pipelines: {}; the world loads with the standard graph", error.Reason);
				return;
			}

			if (set.Count() > 0) {
				store.SetResource(std::move(set));
			}
		}

		core::Name
		MigrateWorldPipelines(Store &store, core::Name worldName, graph::PipelineSet &renderingProfiles) {
			const graph::PipelineSet *legacy = store.Resource<graph::PipelineSet>();
			if (legacy == nullptr || legacy->Count() == 0) {
				return {};
			}

			const auto names = graph::MergePipelines(renderingProfiles, *legacy, worldName.Text());
			core::Name selected;
			for (const core::Name name : graph::FrameNames(*legacy)) {
				if (!selected.IsValid() || name == core::Name("main")) {
					selected = names.at(name.Id());
				}
			}

			graph::OfferFrames(renderingProfiles);
			store.RemoveResource<graph::PipelineSet>();
			return selected;
		}

		// A world's asset pipelines, as one block of text.
		//
		// **Embedded rather than re-encoded as elements**, which is the shape
		// the render half used and the reason it used it: `bake::PipelineSet`
		// already has a line-oriented format that round trips and refuses a
		// malformed line, and restating it as XML would be a second grammar for
		// one thing - with the interesting failure that the two could disagree
		// about what a pipeline is while both parsing.
		//
		// CDATA for `WriteSources`'s reason: this is meant to be read in the
		// file, and a document full of `&quot;` is not.
		//
		// **A world writes this and an instance document does not**, unlike
		// `<Sources>`, which travels with the instance that names it. No
		// instance owns a bake pipeline - it names an asset, and the asset is
		// already baked - so copying a part into another world has nothing to
		// carry and must not invent something.
		//
		// **No format bump for the new element.** A world with no pipelines
		// writes no block, so every file this build produces for existing
		// content is byte-identical to the last one's; and an older build skips
		// a child it does not recognise, so a file with the block still loads
		// there minus its pipelines. Moving `FORMAT_VERSION` would turn that
		// into a refusal and buy nothing - the version is for a change that
		// makes an old *reading* wrong, which is what `2` was.
		void WriteAssetPipelines(XmlWriter &writer, const Store &store) {
			const auto *set = store.Resource<bake::PipelineSet>();
			if (set == nullptr || set->Count() == 0) {
				return;
			}

			writer.Open(ASSET_PIPELINES);
			writer.Verbatim(bake::Write(*set));
			writer.Close();
		}

		// **A document naming a node kind this build does not have loses the
		// pipelines and keeps the world**, which is the decision `D00102` left
		// open and is the render half's answer to the same question.
		//
		// `bake::Read` refuses an unknown kind as a malformed line - the node
		// vocabulary is a closed list, so `node bevel` from a newer editor is
		// indistinguishable from a typo and neither is worth guessing at. The
		// cost of that refusal is set here: a world whose parts all loaded and
		// whose pipelines did not is recoverable, because a pipeline is a recipe
		// for content that is already baked and sitting in the store. Refusing
		// the document would lose the parts too, which is a worse answer to the
		// same file, and dropping the offending pipeline while keeping its
		// neighbours would be this function deciding that half a saved set is a
		// set - it is not, it is a file from a build somebody should be told to
		// upgrade from.
		void ReadAssetPipelines(const XmlElement &element, Store &store) {
			bake::PipelineSet set;
			std::string offender;

			const bake::DocumentStatus status = bake::Read(element.Text, set, offender);
			if (status != bake::DocumentStatus::Ok) {
				ENGINE_WARN(
					"world asset pipelines: {} at '{}' - the world loads and bakes nothing",
					bake::Describe(status),
					offender
				);
				return;
			}

			if (set.Count() > 0) {
				store.SetResource(set);
			}
		}

		// Owners define the bytes; the document carries only a bounded envelope.
		void WriteHexPayload(XmlWriter &writer, std::string_view name, std::span<const uint8_t> bytes) {
			constexpr char HEX[] = "0123456789abcdef";
			std::string text(bytes.size() * 2, '0');
			for (size_t index = 0; index < bytes.size(); ++index) {
				text[index * 2] = HEX[bytes[index] >> 4];
				text[index * 2 + 1] = HEX[bytes[index] & 15];
			}
			writer.Open(name);
			writer.Attribute("encoding", "hex");
			writer.Verbatim(text);
			writer.Close();
		}

		bool ReadHexPayload(const XmlElement &element, size_t maximumBytes, std::vector<uint8_t> &out) {
			const auto &text = element.Text;
			if (element.Attribute("encoding") != "hex" || text.size() % 2 != 0 ||
				text.size() / 2 > maximumBytes)
				return false;
			const auto digit = [](char value) -> int {
				if (value >= '0' && value <= '9') return value - '0';
				if (value >= 'a' && value <= 'f') return value - 'a' + 10;
				return -1;
			};
			std::vector<uint8_t> bytes(text.size() / 2);
			for (size_t index = 0; index < bytes.size(); ++index) {
				const int high = digit(text[index * 2]);
				const int low = digit(text[index * 2 + 1]);
				if (high < 0 || low < 0) {
					return false;
				}
				bytes[index] = static_cast<uint8_t>((high << 4) | low);
			}
			out.swap(bytes);
			return true;
		}

		// Collects the saved script components carried anywhere in `instance`'s
		// subtree (or on `instance` alone) into `out`, once each.
		void CollectSavedComponents(
			const Store &store,
			Entity instance,
			bool includeChildren,
			std::vector<ecs::ComponentId> &out,
			bool keepLocal = false,
			const std::unordered_set<uint64_t> *omitted = nullptr
		) {
			if (omitted != nullptr && omitted->contains(instance.Id)) return;
			if ((!keepLocal && IsTransient(store, instance)) || !store.ClassOf(instance).IsValid()) return;
			for (const ecs::ComponentId component : SavedComponentsOf(store, instance)) {
				if (std::find(out.begin(), out.end(), component) == out.end()) out.push_back(component);
			}
			if (!includeChildren) return;
			store.EachChild(instance, [&](Entity child) {
				CollectSavedComponents(store, child, true, out, keepLocal, omitted);
			});
		}

		// Writes each component's definition and tags once, ahead of the
		// instances, so a process whose plugin has not declared it yet can
		// still load the rows. The definition is `ecs::Schemas`' own bytes, as
		// `ecs::Snapshot` carries it, in a hex envelope.
		void WriteComponentDefinitions(XmlWriter &writer, std::vector<ecs::ComponentId> components) {
			if (components.empty()) return;
			std::sort(
				components.begin(), components.end(), [](ecs::ComponentId left, ecs::ComponentId right) {
					return ecs::Components::Describe(left).Name.Text() <
						   ecs::Components::Describe(right).Name.Text();
				}
			);
			writer.Open(COMPONENT_DEFINITIONS);
			for (const ecs::ComponentId component : components) {
				core::ByteWriter definition(0, ecs::Schemas::MAXIMUM_DEFINITION_BYTES);
				const std::string_view name = ecs::Components::Describe(component).Name.Text();
				if (!ecs::Schemas::WriteDefinition(component, definition)) {
					ENGINE_WARN(
						"game file: component '{}' has no writable definition, rows written without it", name
					);
					continue;
				}
				std::string tags;
				for (const std::string &tag : ecs::Schemas::Tags(component)) {
					if (!tags.empty()) tags += ',';
					tags += tag;
				}
				writer.Open("Definition");
				writer.Attribute("name", name);
				writer.Attribute("tags", tags);
				const std::span<const std::byte> bytes = definition.Bytes();
				WriteHexPayload(
					writer,
					"Bytes",
					std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size())
				);
				writer.Close();
			}
			writer.Close();
		}

		// Registers each definition the document carries. One that disagrees
		// with this process's declaration is refused by name: the document still
		// loads, and every instance loads without that component.
		void ReadComponentDefinitions(
			const XmlDocument &document, const XmlElement &element, std::vector<core::Name> &refused
		) {
			for (const uint32_t index : element.Children) {
				const XmlElement *child = document.At(index);
				if (child == nullptr || child->Name != "Definition") continue;
				const core::Name name(child->Attribute("name"));
				std::vector<uint8_t> bytes;
				bool read = false;
				for (const uint32_t payload : child->Children) {
					const XmlElement *envelope = document.At(payload);
					if (envelope != nullptr && envelope->Name == "Bytes")
						read = ReadHexPayload(*envelope, ecs::Schemas::MAXIMUM_DEFINITION_BYTES, bytes);
				}
				core::ByteReader reader(
					std::span<const std::byte>(
						reinterpret_cast<const std::byte *>(bytes.data()), bytes.size()
					)
				);
				if (!name.IsValid() || !read || !ecs::Schemas::ReadDefinition(name, reader)) {
					ENGINE_WARN(
						"game file: component '{}' does not match this process's declaration; instances load "
						"without it",
						child->Attribute("name")
					);
					if (name.IsValid()) refused.push_back(name);
					continue;
				}
				const ecs::ComponentId component = ecs::Components::Find(name);
				if (!ecs::Schemas::Tags(component).empty()) continue;
				std::vector<std::string_view> tags;
				std::string_view text = child->Attribute("tags");
				while (!text.empty()) {
					const size_t comma = text.find(',');
					tags.push_back(text.substr(0, comma));
					text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
				}
				ecs::Schemas::SetTags(component, tags);
			}
		}

		// Accepted outputs and live jobs stay out of this owner's authored codec.
		bool WriteProceduralAuthority(XmlWriter &writer, const Store &store, std::string &error) {
			if (store.Resource<script::ProceduralAuthority>() == nullptr) return true;
			std::vector<uint8_t> bytes;
			procedural::Diagnostic diagnostic;
			if (!script::EncodeProceduralAuthority(store, bytes, diagnostic)) {
				error = "procedural authority refused at '" + diagnostic.Field + "'";
				return false;
			}
			WriteHexPayload(writer, PROCEDURAL_AUTHORITY, bytes);
			return true;
		}

		void ReadProceduralAuthority(const XmlElement &element, Store &store) {
			std::vector<uint8_t> bytes;
			if (!ReadHexPayload(element, script::ProceduralHostLimits::MaximumAuthorityBytes, bytes)) {
				ENGINE_WARN("world procedural authority is malformed; the world loads without this recipe");
				return;
			}
			procedural::Diagnostic diagnostic;
			if (!script::DecodeProceduralAuthority(store, bytes, diagnostic)) {
				ENGINE_WARN(
					"world procedural authority refused at '{}' - the world loads without this recipe",
					diagnostic.Field
				);
			}
		}

		// What every position in the document is relative to. Left out at the
		// world's zero, which is where an authored world is.
		void WriteDocumentOrigin(XmlWriter &writer, const Store &store) {
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			if (origin.Steps == std::array<int64_t, 3>{}) return;
			writer.Open(WORLD_ORIGIN);
			writer.Attribute("x", std::to_string(origin.Steps[0]));
			writer.Attribute("y", std::to_string(origin.Steps[1]));
			writer.Attribute("z", std::to_string(origin.Steps[2]));
			writer.Attribute("step", std::to_string(static_cast<int64_t>(origin.Step)));
			writer.Close();
		}

		bool ReadDocumentOrigin(const XmlElement &element, Store &store, std::string &error) {
			const auto number = [&](std::string_view name, int64_t &into) {
				const std::string_view text = element.Attribute(name);
				const auto read = std::from_chars(text.data(), text.data() + text.size(), into);
				return read.ec == std::errc{} && read.ptr == text.data() + text.size();
			};
			world::WorldOrigin origin = world::WorldOriginOf(store);
			int64_t step = 0;
			const bool whole = number("x", origin.Steps[0]) && number("y", origin.Steps[1]) &&
							   number("z", origin.Steps[2]) && number("step", step);
			origin.Step = static_cast<float>(step);
			if (!whole || !world::IsValid(origin)) {
				error = "the document's WorldOrigin is not one a world can have";
				return false;
			}
			store.SetResource(origin);
			return true;
		}

		bool EncodeBakedReferences(
			const Store &store, const Numbering &numbering, std::vector<uint8_t> &bytes, std::string &error
		) {
			procedural::Diagnostic diagnostic;
			if (!script::EncodeBakedProceduralReferences(
					store, [&](Entity instance) { return numbering.Of(instance); }, bytes, diagnostic
				)) {
				error = "baked procedural references refused at '" + diagnostic.Field + "'";
				return false;
			}
			return true;
		}

		bool WriteBakedReferences(
			XmlWriter &writer, const Store &store, const Numbering &numbering, std::string &error
		) {
			std::vector<uint8_t> bytes;
			if (!EncodeBakedReferences(store, numbering, bytes, error)) return false;
			if (!bytes.empty()) WriteHexPayload(writer, BAKED_PROCEDURAL_REFERENCES, bytes);
			return true;
		}

		void ReadBakedReferences(
			const XmlElement &element, Store &store, const std::unordered_map<uint32_t, Entity> &byId
		) {
			std::vector<uint8_t> bytes;
			if (!ReadHexPayload(element, script::MAXIMUM_BAKED_PROCEDURAL_DOCUMENT_BYTES, bytes)) {
				ENGINE_WARN("world baked procedural references are malformed; this block is ignored");
				return;
			}
			procedural::Diagnostic diagnostic;
			if (!script::DecodeBakedProceduralReferences(
					store,
					bytes,
					[&](uint32_t id) {
						const auto found = byId.find(id);
						return found == byId.end() ? NULL_ENTITY : found->second;
					},
					diagnostic
				)) {
				ENGINE_WARN(
					"world baked procedural references refused at '{}' - this block is ignored",
					diagnostic.Field
				);
			}
		}

		void ReadSources(const XmlDocument &document, const XmlElement &element, Store &store) {
			script::SourceCache cache;

			for (const uint32_t index : element.Children) {
				const XmlElement *source = document.At(index);
				if (source == nullptr || source->Name != "Source") {
					continue;
				}

				const std::string_view path = source->Attribute("path");
				if (path.empty()) {
					continue;
				}
				cache.Set(core::Name(path), source->Text);
			}

			if (cache.Count() > 0) {
				store.SetResource(cache);
			}
		}

		std::string_view
		TextOf(const XmlElement &element, std::string_view attribute, std::string_view fallback) {
			return element.Attribute(attribute, fallback);
		}

		double NumberOf(const XmlElement &element, std::string_view attribute, double fallback) {
			const std::string_view text = element.Attribute(attribute);
			if (text.empty()) {
				return fallback;
			}
			double value = 0.0;
			if (core::FromChars(text.data(), text.data() + text.size(), value).ec != std::errc{}) {
				return fallback;
			}
			return value;
		}

		uint32_t CountOf(const XmlElement &element, std::string_view attribute, uint32_t fallback) {
			const std::string_view text = element.Attribute(attribute);
			if (text.empty()) {
				return fallback;
			}
			uint32_t value = 0;
			if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc{}) {
				return fallback;
			}
			return value;
		}

		void WriteUniverseSettings(XmlWriter &writer, const world::UniverseSettings &settings) {
			writer.Open("Universe");
			writer.Attribute(
				"mode", settings.Mode == world::ExecutionMode::WorldSerial ? "WorldSerial" : "WorldParallel"
			);
			writer.Attribute("catchUp", std::to_string(settings.MaximumCatchUpTicks));
			writer.Attribute("worldParallelFloor", FormatNumber(settings.WorldParallelFloorMilliseconds));
			writer.Attribute("busBudget", std::to_string(settings.BusBudgetPerTick));
			writer.Attribute("channelQueue", std::to_string(settings.ChannelQueueLimit));
			writer.Attribute("channelsPerWorld", std::to_string(settings.ChannelsPerWorld));
			writer.Close();
		}

		// The most a game file may ask for on each of its bus limits. A host runs
		// files it did not write, and these numbers bound what one world's script
		// can queue in the host's own memory.
		constexpr uint32_t MAXIMUM_FILE_BUS_LIMIT = 4096;

		world::UniverseSettings
		ReadUniverseSettings(const XmlElement &element, const world::UniverseSettings &fallback) {
			world::UniverseSettings settings = fallback;
			settings.Mode = TextOf(element, "mode", "WorldParallel") == "WorldSerial"
								? world::ExecutionMode::WorldSerial
								: world::ExecutionMode::WorldParallel;
			settings.MaximumCatchUpTicks = static_cast<int>(
				CountOf(element, "catchUp", static_cast<uint32_t>(settings.MaximumCatchUpTicks))
			);
			settings.WorldParallelFloorMilliseconds = static_cast<float>(
				NumberOf(element, "worldParallelFloor", settings.WorldParallelFloorMilliseconds)
			);
			settings.BusBudgetPerTick =
				std::min(CountOf(element, "busBudget", settings.BusBudgetPerTick), MAXIMUM_FILE_BUS_LIMIT);
			settings.ChannelQueueLimit = std::min(
				CountOf(element, "channelQueue", settings.ChannelQueueLimit), MAXIMUM_FILE_BUS_LIMIT
			);
			settings.ChannelsPerWorld = std::min(
				CountOf(element, "channelsPerWorld", settings.ChannelsPerWorld), MAXIMUM_FILE_BUS_LIMIT
			);
			return settings;
		}

		void ApplyUniverseSettings(world::Universe &universe, const world::UniverseSettings &settings) {
			universe.SetMode(settings.Mode);
			universe.SetMaximumCatchUpTicks(settings.MaximumCatchUpTicks);
			universe.SetWorldParallelFloorMilliseconds(settings.WorldParallelFloorMilliseconds);
			universe.SetBusBudgetPerTick(settings.BusBudgetPerTick);
			universe.SetChannelQueueLimit(settings.ChannelQueueLimit);
			universe.SetChannelsPerWorld(settings.ChannelsPerWorld);
		}

		// The first child of an element with a given name, or null.
		const XmlElement *
		ChildNamed(const XmlDocument &document, const XmlElement &element, std::string_view name) {
			for (const uint32_t index : element.Children) {
				const XmlElement *child = document.At(index);
				if (child != nullptr && child->Name == name) {
					return child;
				}
			}
			return nullptr;
		}

		// **What a world *is*, and it stays on the element.** A name is the
		// world's identity - it is what a bus envelope, a subscription and a
		// teleport carry, and what `<World>` is looked up by while reading a
		// game - so it reads as part of the tag rather than as one of the
		// settings underneath it. The same split `<Item name=... >` already
		// makes against its `<Property>` children.
		void WriteWorldAttributes(XmlWriter &writer, const world::WorldSettings &settings) {
			writer.Attribute("name", settings.Name.IsValid() ? settings.Name.Text() : "");
		}

		// **What a world is *configured like*, and it is an element.**
		// `<Universe>` has carried the universe's settings this way since the
		// format existed; three tunables crammed onto the `<World>` tag was the
		// odd one out, and it was the version with nowhere to put a fourth.
		void WriteWorldProperties(XmlWriter &writer, const world::WorldSettings &settings) {
			writer.Open(WORLD_PROPERTIES);
			writer.Attribute("tickRate", FormatNumber(settings.TickRate));
			writer.Attribute("idleTickRate", FormatNumber(settings.IdleTickRate));
			writer.Attribute("physicsTickRate", FormatNumber(settings.PhysicsTickRate));
			writer.Attribute("scriptTickRate", FormatNumber(settings.ScriptTickRate));
			writer.Attribute("replicationTickRate", FormatNumber(settings.ReplicationTickRate));
			writer.Attribute(
				"globalSimulatedNetworkLatency", FormatNumber(settings.GlobalSimulatedNetworkLatency)
			);
			writer.Attribute("faultLimit", std::to_string(settings.FaultLimit));
			writer.Attribute(
				"isolation", settings.IsolationLevel == world::Isolation::Dedicated ? "Dedicated" : "Shared"
			);
			writer.Attribute(
				"renderingProfile",
				settings.RenderingProfile.IsValid() ? settings.RenderingProfile.Text() : ""
			);
			writer.Close();
		}

		world::WorldSettings ReadWorldAttributes(const XmlDocument &document, const XmlElement &element) {
			world::WorldSettings settings;
			settings.Name = core::Name(TextOf(element, "name", "World"));

			// **The child if it is there, the element if it is not.** That one
			// line is the whole of format 1 compatibility: an old file has the
			// numbers on `<World>` and a new one has them under
			// `<WorldProperties>`, and both are read by pointing the same three
			// lookups at whichever element carried them.
			//
			// Not keyed off the format number, deliberately. A reader that
			// branched on `format == 1` would be a reader that breaks on a file
			// somebody hand-edited into the new shape without touching the
			// version - and the shape is the thing being read either way.
			const XmlElement *properties = ChildNamed(document, element, WORLD_PROPERTIES);
			const XmlElement &source = properties != nullptr ? *properties : element;

			settings.TickRate = NumberOf(source, "tickRate", 60.0);
			settings.IdleTickRate = NumberOf(source, "idleTickRate", 2.0);

			// Zero for a file that predates them, which is the same "follow the
			// tick rate" every world in this repository already means.
			settings.PhysicsTickRate = NumberOf(source, "physicsTickRate", 0.0);
			settings.ScriptTickRate = NumberOf(source, "scriptTickRate", 0.0);
			settings.ReplicationTickRate = NumberOf(source, "replicationTickRate", 0.0);

			settings.GlobalSimulatedNetworkLatency = NumberOf(source, "globalSimulatedNetworkLatency", 0.0);
			settings.FaultLimit = CountOf(source, "faultLimit", 3);
			settings.IsolationLevel = TextOf(source, "isolation", "Shared") == "Dedicated"
										  ? world::Isolation::Dedicated
										  : world::Isolation::Shared;
			settings.RenderingProfile =
				world::FrameNameInFile(TextOf(source, "renderingProfile", "DefaultPBR"));
			return settings;
		}

		// Refuses what `ReadFile`'s callers would refuse, while the file from before is still there.
		bool WriteFile(const std::filesystem::path &path, const std::string &text, std::string &error) {
			if (text.size() > MAXIMUM_WORLD_BYTES) {
				error = "nothing was written: " + path.string() + " would take " +
						std::to_string(text.size() >> 20) + " MiB, and only up to " +
						std::to_string(MAXIMUM_WORLD_BYTES >> 20) + " MiB could be opened again";
				return false;
			}
			// The parent directory, because "Save As" into a folder that does
			// not exist yet is a thing somebody does once per project and a
			// failure there reads as the editor refusing to save.
			std::error_code code;
			if (path.has_parent_path()) {
				std::filesystem::create_directories(path.parent_path(), code);
			}

			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if (!file) {
				error = "could not write " + path.string();
				return false;
			}

			file << text;
			if (!file) {
				error = "could not finish writing " + path.string();
				return false;
			}
			return true;
		}

		bool ReadFile(const std::filesystem::path &path, std::string &out, std::string &error) {
			std::ifstream file(path, std::ios::binary);
			if (!file) {
				error = "could not open " + path.string();
				return false;
			}

			std::ostringstream contents;
			contents << file.rdbuf();
			out = contents.str();
			return true;
		}

		bool Parse(
			const std::string &text,
			std::string_view expectedRoot,
			XmlDocument &document,
			std::string &error,
			uint32_t maximumFormat = FORMAT_VERSION,
			size_t maximumBytes = XmlLimits{}.MaximumBytes,
			uint32_t maximumElements = XmlLimits{}.MaximumElements
		) {
			uint32_t line = 0;
			XmlLimits limits;
			limits.MaximumBytes = maximumBytes;
			limits.MaximumElements = maximumElements;
			const XmlStatus status = ParseXml(text, document, limits, &line);
			if (status != XmlStatus::Ok) {
				error = std::string("line ") + std::to_string(line) + ": " + Describe(status);
				return false;
			}

			const XmlElement *root = document.Root();
			if (root == nullptr || root->Name != expectedRoot) {
				error = "expected a <" + std::string(expectedRoot) + "> document";
				return false;
			}

			const uint32_t format = CountOf(*root, "format", 0);
			if (format == 0 || format > maximumFormat) {
				error = "this is a format " + std::to_string(format) + " file and this build reads " +
						std::to_string(maximumFormat);
				return false;
			}

			return true;
		}
	}

	// What each component is for, shown on hover in Studio. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc GAME_COMPONENT_DOCS[] = {
		{"game.MotionLibraries",
		 "Each `MotionDatabase` decoded for searching, once per edit; never saved or sent.",
		 true},
		{"bake.PipelineSet",
		 "Per-world singleton holding the asset bake pipelines a world document carries, written and read as "
		 "one text block.",
		 true},
		{"game.CellPartition",
		 "What a partitioned world document still owes: the references into and out of the cells that are "
		 "not "
		 "loaded. Gone once every baked cell is back.",
		 true},
		{"game.ShardPiles",
		 "What touches what in the current tick of a shard, to find the piles over its borders. Never "
		 "saved.",
		 true},
		{"game.WaterSpray",
		 "Which falls and waves throw spray on this machine, and the emitters it throws them with. Never "
		 "saved.",
		 true},
		{"game.WaterSprayEmitter",
		 "Marks an emitter that the spray of a body of water made for itself on this machine.",
		 true},
	};

	void RegisterGameClasses() {
		ecs::Components::Document(GAME_COMPONENT_DOCS);

		// `scene` first: `script`'s tree derives from `Instance`, which `scene`
		// registers, and `ScriptClass` reaches for it through `PartClass`
		// anyway. Naming both is what makes the order impossible to get wrong
		// from outside.
		scene::RegisterSceneClasses();

		// **The 2D tree, because a game file carries one.** A server authors a
		// `ScreenGui` and saves it; a loader that had not registered the class
		// would refuse a perfectly good file with "no class named ScreenGui",
		// which reads as a corrupt save rather than as a missing registration.
		gui::RegisterGuiClasses();

		// `Decal` and `Texture` are authored face images, not renderer state. A
		// world document may name either, so their class tree belongs beside the
		// other document-wide registrations rather than behind a client setup
		// path that happens to draw ribbons.
		effects::RegisterEffectClasses();
		vegetation::RegisterVegetationClasses();

		// `InputActionMap`, which a project keeps under `ReplicatedStorage`.
		inputactions::RegisterInputActionClasses();

		script::ScriptClass();

		// **The bake pipelines a world carries, named here rather than by the
		// module that owns the type.** `bakegraph` links `core` and nothing
		// else - that is the whole point of it, and `ecs::Components::Register`
		// is out of its reach, so the alternative to this line is a link edge
		// that undoes the split. It is the exception `scene`'s registration
		// rule is stated against rather than a violation of it.
		//
		// Registered rather than left to `SetResource`, for the reason every
		// other line in this function exists: a resource is keyed by a component
		// id, and one first minted by `SetResource` takes the compiler's
		// spelling of the type - a world that saves, loads, and quietly has no
		// pipelines because the two spellings never met.
		//
		// No writer or reader: a pipeline set is authored content that travels
		// in the world document, not state that travels in a replication
		// snapshot. Registering it with serialisers would claim it belonged on
		// the wire.
		ecs::Components::Register<bake::PipelineSet>("bake.PipelineSet");

		// **The render pipelines a world carries.** Registered here rather than
		// left to a caller for the reason every other line in this function
		// exists: a resource is keyed by a component id, and one first minted by
		// `SetResource` takes the compiler's spelling of the type - a world that
		// saves, loads, and quietly has no pipelines because the two spellings
		// never met. Naming it beside the classes is what makes the order
		// impossible to get wrong from outside.
		graph::RegisterPipelineComponents();
		script::RegisterProceduralComponents();
		RegisterCellPartition();
		RegisterMotionLibraries();
		RegisterShardPiles();
		RegisterWaterSpray();
	}

	std::vector<InstanceDocumentExternalReference>
	ReferencesLeaving(Store &store, const std::unordered_set<uint64_t> &omitted) {
		XmlWriter writer;
		writer.Open(WORLD_ROOT);
		Numbering numbering;
		numbering.Omitted = &omitted;
		store.EachRoot([&](Entity root) { numbering.Walk(store, root); });
		Defaults defaults;
		std::vector<InstanceDocumentExternalReference> references;
		store.EachRoot([&](Entity root) {
			WriteInstance(writer, store, root, numbering, defaults, nullptr, true, &references);
		});
		return references;
	}

	// @param partitioned Leave baked cells out and mark the document for it. A
	//                    world still missing its cells is always written so.
	bool WriteWorldBodyWithIdentities(
		XmlWriter &writer,
		Store &store,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities,
		bool partitioned = false
	) {
		RegisterGameClasses();

		WriteDocumentOrigin(writer, store);
		WriteSources(writer, store);
		WriteAssetPipelines(writer, store);
		WritePhysicsDocument(writer, store);
		if (!WriteProceduralAuthority(writer, store, error)) return false;

		const std::unordered_set<uint64_t> omitted =
			partitioned ? BakedCellRoots(store) : std::unordered_set<uint64_t>{};
		Numbering numbering;
		numbering.Omitted = &omitted;
		store.EachRoot([&](Entity root) { numbering.Walk(store, root); });
		if (!WriteBakedReferences(writer, store, numbering, error)) return false;

		std::vector<ecs::ComponentId> saved;
		store.EachRoot([&](Entity root) {
			CollectSavedComponents(store, root, true, saved, false, &omitted);
		});
		WriteComponentDefinitions(writer, std::move(saved));

		Defaults defaults;
		std::vector<InstanceDocumentExternalReference> references;
		store.EachRoot([&](Entity root) {
			WriteInstance(writer, store, root, numbering, defaults, identities, true, &references);
		});
		if (partitioned || store.Resource<CellPartition>() != nullptr)
			WritePartition(writer, store, references, numbering.Ids);
		return true;
	}

	bool WriteWorldBody(XmlWriter &writer, Store &store, std::string &error) {
		return WriteWorldBodyWithIdentities(writer, store, error, nullptr);
	}

	bool ReadWorldBodyWithIdentities(
		const XmlDocument &document,
		const XmlElement &element,
		Store &store,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities,
		const std::unordered_map<uint32_t, Entity> *handles = nullptr
	) {
		if (!UniqueInstanceIds(document, element, error)) return false;
		RegisterGameClasses();

		std::unordered_map<uint32_t, Entity> byId;
		std::vector<PendingReference> pending;
		std::vector<core::Name> refusedComponents;

		for (const uint32_t index : element.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr) {
				continue;
			}

			if (child->Name == "Sources") {
				ReadSources(document, *child, store);
				continue;
			}

			if (child->Name == COMPONENT_DEFINITIONS) {
				ReadComponentDefinitions(document, *child, refusedComponents);
				continue;
			}

			if (child->Name == ASSET_PIPELINES) {
				ReadAssetPipelines(*child, store);
				continue;
			}

			if (child->Name == PHYSICS_DOCUMENT) {
				ReadPhysicsDocument(document, *child, store);
				continue;
			}

			if (child->Name == WORLD_ORIGIN) {
				if (!ReadDocumentOrigin(*child, store, error)) return false;
				continue;
			}

			if (child->Name == PROCEDURAL_AUTHORITY) {
				ReadProceduralAuthority(*child, store);
				continue;
			}

			if (child->Name == "Pipelines") {
				ReadPipelines(*child, store);
				continue;
			}

			if (child->Name != "Item") {
				continue;
			}

			if (!ReadInstance(
					document, *child, store, NULL_ENTITY, byId, pending, error, refusedComponents, handles
				)) {
				return false;
			}
		}

		// Second pass. Every instance exists now, so a reference pointing
		// forward resolves exactly as one pointing backward does.
		for (const PendingReference &reference : pending) {
			const auto found = byId.find(reference.Target);
			if (found == byId.end()) {
				// Dangling. A warning rather than a refusal: the file names an
				// instance that is not in it, which is a file that was edited
				// by hand or exported from a partial selection - and leaving
				// the property at its default is what a missing target means.
				ENGINE_WARN(
					"game file: reference '{}' names instance {} which is not in this world",
					reference.Property.Text(),
					reference.Target
				);
				continue;
			}

			const Entity target = found->second;
			if (!RestoreDocumentReference(store, reference, target, error)) {
				return false;
			}
		}

		// Owner codecs resolve document-local targets only after every item and
		// reflected reference exists. A malformed optional block keeps the items.
		for (const uint32_t index : element.Children) {
			const XmlElement *child = document.At(index);
			if (child != nullptr && child->Name == BAKED_PROCEDURAL_REFERENCES)
				ReadBakedReferences(*child, store, byId);
			if (child != nullptr && child->Name == PARTITION &&
				!ReadPartition(document, *child, store, byId, error))
				return false;
		}

		if (identities != nullptr) {
			for (const auto &[id, instance] : byId)
				identities->push_back({id, instance});
		}
		return true;
	}

	bool
	ReadWorldBody(const XmlDocument &document, const XmlElement &element, Store &store, std::string &error) {
		return ReadWorldBodyWithIdentities(document, element, store, error, nullptr);
	}

	namespace {
		// Whether the world holds a Luau engine default script or module.
		bool HasLuauEngineDefaults(Store &store) {
			bool found = false;
			store.Each<const script::LuaSourceContainer>([&](Entity instance,
															 const script::LuaSourceContainer &) {
				found = found || (script::IsEngineDefaultScript(store, instance) &&
								  script::ActiveLanguageOf(store, instance) == script::Language::Luau);
			});
			return found;
		}
	}

	std::shared_ptr<script::Runtime> StartWorldScripts(
		Store &store,
		ecs::Scheduler &scheduler,
		const script::RuntimeLimits &limits,
		std::string &error,
		const script::Debugger *breakpoints,
		double scriptTickRate,
		ScriptClockStart clockStart
	) {
		error.clear();
		std::vector<Entity> scripts = script::ScriptsIn(store, limits.Role.Server, limits.Role.Client);
		// Engine defaults are not the game's code, so they do not decide or
		// break its language; see `script::IsEngineDefaultScript`.
		std::erase_if(scripts, [&](Entity instance) {
			return !script::ActiveSourceOf(store, instance).IsValid() ||
				   script::IsEngineDefaultScript(store, instance);
		});
		script::Language language =
			scripts.empty() ? limits.EmptyLanguage : script::ActiveLanguageOf(store, scripts.front());
		for (Entity instance : scripts) {
			if (script::ActiveLanguageOf(store, instance) != language) {
				error = "world '" + std::string(store.Name()) + "' contains mixed script languages: '" +
						store.GetFullName(scripts.front()) + "' and '" + store.GetFullName(instance) +
						"'; one language per world is required";
				return nullptr;
			}
		}

		// The top level of a client's script may already ask for an action, and
		// its heartbeat reads what the tick's sample left.
		if (limits.Role.Client) {
			inputactions::InstallInputActions(store, scheduler);
			script::InstallDeviceActions(scheduler);
		}

		std::shared_ptr<script::Runtime> runtime;
		{
			ENGINE_PROFILE_CAT("open script runtime", core::ProfileCategory::Script);
			runtime = script::MakeRuntime(store, language, limits);
		}

		// **Before the scripts run, and that ordering is the whole point.** A
		// script's top level has already executed by the time this function
		// returns, so breakpoints adopted afterwards would silently never fire
		// on it - which is the failure a debugger can least afford.
		if (breakpoints != nullptr) {
			runtime->Debug().Adopt(*breakpoints);
		}

		// Restored cadence belongs to the snapshot. Initialize only legacy
		// snapshots without a clock before allowing script top-level code to run.
		if (clockStart == ScriptClockStart::Preserve &&
			ecs::Components::Assigned<script::ScriptClock>().IsValid() &&
			store.Resource<script::ScriptClock>() == nullptr) {
			script::SetScriptTickRate(store, scriptTickRate);
		}
		const size_t ran = runtime->RunWorldScripts();
		// A JavaScript world still runs the Luau engine defaults, in a Luau
		// companion the main runtime owns and the systems below step. A replica
		// receives them later, so it always gets one.
		if (language == script::Language::JavaScript && (store.AdoptOnly() || HasLuauEngineDefaults(store))) {
			std::shared_ptr<script::Runtime> companion =
				script::MakeRuntime(store, script::Language::Luau, limits);
			companion->SelectEngineDefaultsOnly();
			if (breakpoints != nullptr) companion->Debug().Adopt(*breakpoints);
			(void)companion->RunWorldScripts();
			if (!companion->LastError().empty() && runtime->LastError().empty())
				error = companion->LastError();
			runtime->SetCompanion(std::move(companion));
		}
		if (clockStart == ScriptClockStart::Reset) {
			script::SetScriptTickRate(store, scriptTickRate);
		}
		// The character step binds `StarterPlayer.CharacterController` in this
		// world's Luau runtime; a replica uses the binding only to predict.
		{
			ENGINE_PROFILE_CAT("bind character controller", core::ProfileCategory::Script);
			script::InstallCharacterController(store, scheduler, runtime);
		}
		if (!runtime->LastError().empty()) {
			error = runtime->LastError();
		}

		// **The fixed tick delta, never wall time.** A script integrating
		// against a real clock puts the scene in a different place on a busy
		// machine, and the recording stops replaying - the desync rule 5 names,
		// arriving through the call a script uses most.
		scheduler.Add(
			"script-heartbeat",
			ecs::Phase::Simulation,
			WorldScriptHeartbeat(runtime, limits.Role.Client),
			{},
			ecs::SystemLifetime::WorldBound
		);
		scheduler.SetCategory("script-heartbeat", core::ProfileCategory::Script);
		// A client world's frame: `BindToRenderStep` functions and
		// `RunService.RenderStepped` with the frame's wall seconds. The camera
		// script places the eye here, so everything aimed from or drawn through
		// it comes after.
		if (limits.Role.Client)
			scheduler.Add(
				"script-render-stepped",
				ecs::Phase::PreRender,
				WorldScriptRenderStepped(runtime),
				ScriptRenderSteppedOrder(),
				ecs::SystemLifetime::WorldBound
			);
		scheduler.SetCategory("script-render-stepped", core::ProfileCategory::Script);

		if (ran > 0) {
			ENGINE_INFO("world '{}': {} script(s) started", store.Name(), ran);
		}

		return runtime;
	}

	ecs::Scheduler::System WorldScriptHeartbeat(std::shared_ptr<script::Runtime> runtime, bool client) {
		return [runtime = std::move(runtime), client](Store &world) {
			if (client) {
				const auto *local = world.Resource<scene::LocalPlayer>();
				if (local != nullptr)
					(void)gui::RefreshPlayerGuiProjection(
						world, local->Instance, scene::CharacterOf(world, local->Instance)
					);
			}
			// Every role: a server `Script` cloned in at runtime starts here
			// exactly as a `LocalScript` arriving in a replica does.
			(void)runtime->UpdateScripts();
			// The Luau companion, when there is one, beats on the same deltas.
			script::Runtime *companion = runtime->Companion();
			if (companion != nullptr) (void)companion->UpdateScripts();
			std::optional<float> delta = script::TakeScriptUpdate(world);
			while (delta) {
				if (companion != nullptr && !companion->Heartbeat(*delta) && !companion->LastErrorLogged())
					ENGINE_ERROR("heartbeat: {}", companion->LastError());
				if (!runtime->Heartbeat(*delta)) {
					// Logged per tick rather than swallowed. A world that silently
					// stopped animating is a bug report with nothing in it.
					if (!runtime->LastErrorLogged()) ENGINE_ERROR("heartbeat: {}", runtime->LastError());
					return;
				}

				// A rate above the world clock may need several barriers this tick.
				// Zero returns the world delta and deliberately stops at one barrier.
				if (*delta >= world.Time().Delta) {
					return;
				}
				delta = script::TakeScriptUpdate(world);
			}
		};
	}

	ecs::Scheduler::System WorldScriptRenderStepped(std::shared_ptr<script::Runtime> runtime) {
		return [runtime = std::move(runtime)](Store &world) {
			if (script::Runtime *companion = runtime->Companion();
				companion != nullptr && !companion->RenderStepped(world.Time().FrameDelta))
				ENGINE_ERROR("render stepped: {}", companion->LastError());
			if (!runtime->RenderStepped(world.Time().FrameDelta))
				ENGINE_ERROR("render stepped: {}", runtime->LastError());
			// The frame's scripts have read the pointer motion.
			if (auto *input = world.ResourceMutable<scene::InputState>(); input != nullptr)
				input->FrameMouseDelta = {};
		};
	}

	ecs::SystemOrder ScriptRenderSteppedOrder() {
		return ecs::SystemOrder{
			{},
			{},
			{"resolve-materials",
			 "sync-rendered",
			 "aim-surface-cameras",
			 "wormhole.camera",
			 "collect-instances",
			 "collect-replicated"},
			{"replica-camera"}
		};
	}

	std::string
	WriteGame(world::Universe &universe, core::Name name, const graph::PipelineSet &renderingProfiles) {
		XmlWriter writer;

		writer.Open(GAME_ROOT);
		writer.Attribute("format", std::to_string(FORMAT_VERSION));
		writer.Attribute("name", name.IsValid() ? name.Text() : "Game");

		WriteUniverseSettings(writer, universe.Settings());

		WriteRenderingProfiles(writer, renderingProfiles);

		for (const world::WorldId id : universe.Worlds()) {
			// **A replica is not authored here, so it is not written here.**
			// A game file is authored content - that is the whole reason it is a
			// different format from a snapshot - and a world whose rows arrived
			// from somebody else's authority is a *view* of a game rather than
			// part of one. Writing it would put a second copy of the same scene
			// in the file under a second name, and loading that file would give
			// an author two scenes to edit where they had made one.
			//
			// Asked of the store rather than of the caller, because the store
			// already knows: `Store::AdoptOnly` is set on every world a
			// `replication::Connector` or the studio's own client view writes
			// into, and it is set for a reason that is exactly this one - the
			// rows are not this process's to mint. A flag passed in by each
			// caller would be the same fact recorded in three programs.
			if (!universe.IsRemote(id)) {
				bool replica = false;
				universe.Enter(id, [&replica](Store &store) { replica = store.AdoptOnly(); });
				if (replica) {
					continue;
				}
			}

			// **What the world is, not what a default-constructed one would
			// be.** This used to build a fresh `WorldSettings` and fill in only
			// the name, so every `<World>` in every file claimed 60Hz - a scene
			// authored at 30 saved as 60 and loaded as 60, and the number that
			// was lost was one nobody would think to check. `SettingsOf` exists
			// because moving these into an element made the lie legible.
			const world::WorldSettings worldSettings = universe.SettingsOf(id);

			writer.Open(WORLD_ROOT);
			WriteWorldAttributes(writer, worldSettings);

			// **Every attribute before the first child element**, which is now
			// a rule this loop has to keep rather than a thing it got for free.
			// `WriteWorldProperties` opens a child, and an `Attribute` call
			// after that lands on the child instead of on `<World>` - so the
			// host of a remote world is written here, above it.
			const bool remote = universe.IsRemote(id);
			if (remote) {
				// **A name and a host, not content.** A world held by a
				// supervised host has no store here, so its instances are not
				// this process's to write - and an empty `<World>` would be a
				// save file that quietly deleted somebody's scene.
				writer.Attribute("host", universe.HostOf(id).Text());
			}

			WriteWorldProperties(writer, worldSettings);

			if (!remote) {
				bool written = false;
				std::string error;
				universe.Enter(id, [&](Store &store) { written = WriteWorldBody(writer, store, error); });
				if (!written) {
					ENGINE_ERROR("could not write world '{}': {}", worldSettings.Name.Text(), error);
					return {};
				}
			}

			writer.Close();
		}

		writer.Close();
		return writer.Finish();
	}

	std::string WriteGame(world::Universe &universe, core::Name name) {
		return WriteGame(universe, name, graph::PipelineSet{});
	}

	namespace {
		constexpr size_t MAXIMUM_UNIVERSE_CDNS = 64;

		struct ManifestWorld {
			std::filesystem::path RelativePath;
			world::WorldSettings Settings;
			core::Name Host;
			bool Remote = false;
		};

		bool AuthoredLocalWorld(world::Universe &universe, world::WorldId id) {
			if (universe.IsRemote(id)) {
				return false;
			}
			bool replica = false;
			universe.Enter(id, [&replica](Store &store) { replica = store.AdoptOnly(); });
			return !replica;
		}

		bool AddManifestWorldFile(
			const std::filesystem::path &base,
			std::string_view text,
			std::unordered_set<std::string> &seen,
			std::vector<ManifestWorld> &worlds,
			std::string &error
		) {
			std::filesystem::path relative;
			std::filesystem::path absolute;
			if (!detail::ResolveWorldReference(base, text, relative, absolute, error)) {
				return false;
			}
			const std::string key = relative.generic_string();
			if (!seen.insert(key).second) {
				return true;
			}
			if (worlds.size() >= MAXIMUM_UNIVERSE_WORLDS) {
				error = "universe names too many worlds";
				return false;
			}
			worlds.push_back(
				ManifestWorld{
					.RelativePath = std::move(relative),
					.Settings = {},
					.Host = {},
					.Remote = false,
				}
			);
			return true;
		}

		bool DiscoverManifestWorlds(
			const std::filesystem::path &base,
			std::unordered_set<std::string> &seen,
			std::vector<ManifestWorld> &worlds,
			std::string &error
		) {
			std::vector<std::filesystem::path> discovered;
			if (!detail::DiscoverWorldReferences(base, discovered, error)) {
				return false;
			}
			for (const std::filesystem::path &relative : discovered) {
				if (seen.contains(relative.generic_string())) {
					continue;
				}
				if (!AddManifestWorldFile(base, relative.generic_string(), seen, worlds, error)) {
					return false;
				}
			}
			return true;
		}

		void EmptyUniverse(world::Universe &universe) {
			for (const world::WorldId existing : universe.Worlds()) {
				universe.Destroy(existing);
			}
		}

		core::Name ImportedWorldName(world::Universe &universe, core::Name authored) {
			if (!universe.Find(authored).IsValid()) {
				return authored;
			}
			const std::string base(authored.Text());
			for (int attempt = 2; attempt < 1000; attempt++) {
				const core::Name candidate(base + " " + std::to_string(attempt));
				if (!universe.Find(candidate).IsValid()) {
					return candidate;
				}
			}
			return {};
		}
	}

	bool SaveUniverse(
		world::Universe &universe,
		core::Name name,
		const graph::PipelineSet &renderingProfiles,
		const std::filesystem::path &path,
		const UniverseFileOptions &options,
		std::string &error
	) {
		RegisterGameClasses();
		error.clear();
		XmlWriter writer;
		writer.Open(UNIVERSE_ROOT);
		writer.Attribute("format", std::to_string(UNIVERSE_FORMAT_VERSION));
		writer.Attribute("name", name.IsValid() ? name.Text() : "Universe");
		writer.Attribute("recursive", options.RecursiveWorldDiscovery ? "true" : "false");
		WriteUniverseSettings(writer, universe.Settings());
		WriteRenderingProfiles(writer, renderingProfiles);
		writer.Open("Permissions");
		writer.Attribute("http", options.HttpEnabled ? "true" : "false");
		writer.Close();
		if (!options.PublisherKey.empty() || !options.Cdns.empty()) {
			writer.Open("Content");
			writer.Attribute("publisher", options.PublisherKey);
			for (const UniverseCdn &cdn : options.Cdns) {
				if (cdn.Name.empty() || cdn.Location.empty()) {
					continue;
				}
				writer.Open("Cdn");
				writer.Attribute("name", cdn.Name);
				writer.Attribute("location", cdn.Location);
				writer.Close();
			}
			writer.Close();
		}
		if (options.DataStore.Enabled) {
			std::filesystem::path relative;
			std::filesystem::path absolute;
			if (!detail::ResolveDirectoryReference(
					path.parent_path(), options.DataStore.Root.generic_string(), relative, absolute, error
				)) {
				return false;
			}
			writer.Open("DataStore");
			writer.Attribute("backend", options.DataStore.Backend);
			writer.Attribute("path", relative.generic_string());
			writer.Close();
		}
		// Refuse invalid authored procedural content before replacing any world file.
		// Each codec buffer is bounded and discarded before the next world.
		for (const world::WorldId id : universe.Worlds()) {
			if (universe.IsRemote(id) || !AuthoredLocalWorld(universe, id)) continue;
			bool valid = false;
			const world::WorldStatus status = universe.Enter(id, [&](Store &store) {
				std::vector<uint8_t> bytes;
				procedural::Diagnostic diagnostic;
				if (store.Resource<script::ProceduralAuthority>() != nullptr &&
					!script::EncodeProceduralAuthority(store, bytes, diagnostic)) {
					error = "procedural authority in world '" + std::string(store.Name()) + "' refused at '" +
							diagnostic.Field + "'";
					return;
				}
				Numbering numbering;
				store.EachRoot([&](Entity root) { numbering.Walk(store, root); });
				valid = EncodeBakedReferences(store, numbering, bytes, error);
			});
			if (status != world::WorldStatus::Ok) error = "could not enter authored world";
			if (!valid) return false;
		}

		const std::filesystem::path assetsDirectory = path.parent_path() / "assets";
		std::error_code assetsError;
		std::filesystem::create_directories(assetsDirectory, assetsError);
		if (assetsError) {
			error = "could not create the universe assets directory";
			return false;
		}
		writer.Open("Assets");
		writer.Attribute("path", "assets");
		writer.Close();

		const std::filesystem::path worldDirectory = path.parent_path() / (path.stem().string() + ".worlds");
		size_t localOrdinal = 0;
		for (const world::WorldId id : universe.Worlds()) {
			const world::WorldSettings settings = universe.SettingsOf(id);
			if (universe.IsRemote(id)) {
				writer.Open("RemoteWorld");
				WriteWorldAttributes(writer, settings);
				writer.Attribute("host", universe.HostOf(id).Text());
				WriteWorldProperties(writer, settings);
				writer.Close();
				continue;
			}
			if (!AuthoredLocalWorld(universe, id)) {
				continue;
			}

			localOrdinal++;
			const std::filesystem::path worldPath =
				worldDirectory / (std::to_string(localOrdinal) + "-" +
								  detail::SafeWorldFileStem(settings.Name) + std::string(WORLD_EXTENSION));
			bool partitioned = false;
			if (!options.BakedCells.empty()) {
				bool baked = true;
				(void)universe.Enter(id, [&](Store &store) {
					// Cells that were never loaded have nothing to bake again.
					if (!scene::StreamingSettingsOf(store).Enabled || store.Resource<CellPartition>()) return;
					CellBakeReport report;
					partitioned = true;
					baked = BakeCells(store, settings.Name.Text(), nullptr, report, error) &&
							WriteBakedCells(options.BakedCells, report, error);
				});
				if (!baked) return false;
			}
			const std::string document = WriteWorldDocument(
				universe, id, error, nullptr, std::numeric_limits<size_t>::max(), partitioned
			);
			if (document.empty()) {
				return false;
			}
			if (!WriteFile(worldPath, document, error)) {
				return false;
			}

			writer.Open("WorldFile");
			writer.Attribute("path", worldPath.lexically_relative(path.parent_path()).generic_string());
			writer.Close();
		}

		writer.Close();
		return WriteFile(path, writer.Finish(), error);
	}

	bool SaveGame(
		world::Universe &universe, core::Name name, const std::filesystem::path &path, std::string &error
	) {
		return SaveGame(universe, name, graph::PipelineSet{}, path, error);
	}

	bool SaveGame(
		world::Universe &universe,
		core::Name name,
		const graph::PipelineSet &renderingProfiles,
		const std::filesystem::path &path,
		std::string &error
	) {
		if (path.extension() == UNIVERSE_EXTENSION) {
			return SaveUniverse(universe, name, renderingProfiles, path, UniverseFileOptions{}, error);
		}
		const auto document = WriteGame(universe, name, renderingProfiles);
		if (document.empty()) {
			error = "could not serialize authored game content";
			return false;
		}
		return WriteFile(path, document, error);
	}

	bool LoadUniverse(
		world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error
	) {
		out = GameInfo{};
		std::string text;
		if (!ReadFile(path, text, error)) {
			return false;
		}

		XmlDocument document;
		if (!Parse(text, UNIVERSE_ROOT, document, error, UNIVERSE_FORMAT_VERSION)) {
			return false;
		}

		const XmlElement &root = *document.Root();
		out.Name = core::Name(TextOf(root, "name", "Universe"));
		out.RecursiveWorldDiscovery = TextOf(root, "recursive", "false") == "true";
		out.Universe = universe.Settings();
		const std::filesystem::path base = path.parent_path();
		std::unordered_set<std::string> seen;
		std::vector<ManifestWorld> worlds;
		bool assetsDeclared = false;
		bool dataStoreDeclared = false;

		for (const uint32_t index : root.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr) {
				continue;
			}
			if (child->Name == "Universe") {
				out.Universe = ReadUniverseSettings(*child, universe.Settings());
				continue;
			}
			if (child->Name == RENDERING_PROFILES) {
				ReadRenderingProfiles(*child, out.RenderingProfiles);
				continue;
			}
			if (child->Name == "Permissions") {
				out.HttpEnabled = TextOf(*child, "http", "false") == "true";
				continue;
			}
			if (child->Name == "Content") {
				out.PublisherKey = std::string(child->Attribute("publisher"));
				for (const uint32_t sourceIndex : child->Children) {
					const XmlElement *source = document.At(sourceIndex);
					if (source == nullptr || source->Name != "Cdn") {
						continue;
					}
					if (out.Cdns.size() >= MAXIMUM_UNIVERSE_CDNS) {
						error = "universe names too many content origins";
						EmptyUniverse(universe);
						return false;
					}
					UniverseCdn cdn{
						.Name = std::string(source->Attribute("name")),
						.Location = std::string(source->Attribute("location")),
					};
					if (cdn.Name.empty() || cdn.Location.empty()) {
						error = "universe content origin needs a name and location";
						EmptyUniverse(universe);
						return false;
					}
					out.Cdns.push_back(std::move(cdn));
				}
				continue;
			}
			if (child->Name == "DataStore") {
				if (dataStoreDeclared) {
					error = "universe declares more than one DataStore";
					EmptyUniverse(universe);
					return false;
				}
				std::filesystem::path relative;
				std::filesystem::path absolute;
				if (!detail::ResolveDirectoryReference(
						base, child->Attribute("path"), relative, absolute, error
					)) {
					EmptyUniverse(universe);
					return false;
				}
				out.DataStore.Enabled = true;
				out.DataStore.Backend = TextOf(*child, "backend", "binary");
				out.DataStore.Root = std::move(relative);
				dataStoreDeclared = true;
				continue;
			}
			if (child->Name == "Assets") {
				if (assetsDeclared) {
					error = "universe declares more than one assets directory";
					EmptyUniverse(universe);
					return false;
				}
				std::filesystem::path relative;
				if (!detail::ResolveDirectoryReference(
						base, child->Attribute("path"), relative, out.Assets, error
					)) {
					EmptyUniverse(universe);
					return false;
				}
				assetsDeclared = true;
				continue;
			}
			if (child->Name == "WorldFile") {
				if (!AddManifestWorldFile(base, child->Attribute("path"), seen, worlds, error)) {
					EmptyUniverse(universe);
					return false;
				}
				continue;
			}
			if (child->Name == "RemoteWorld") {
				if (worlds.size() >= MAXIMUM_UNIVERSE_WORLDS) {
					error = "universe names too many worlds";
					EmptyUniverse(universe);
					return false;
				}
				worlds.push_back(
					ManifestWorld{
						.RelativePath = {},
						.Settings = ReadWorldAttributes(document, *child),
						.Host = core::Name(child->Attribute("host")),
						.Remote = true,
					}
				);
			}
		}

		if (out.RecursiveWorldDiscovery && !DiscoverManifestWorlds(base, seen, worlds, error)) {
			EmptyUniverse(universe);
			return false;
		}

		EmptyUniverse(universe);
		ApplyUniverseSettings(universe, out.Universe);
		for (const ManifestWorld &entry : worlds) {
			if (entry.Remote) {
				world::WorldStatus status = world::WorldStatus::Ok;
				const world::WorldId created = universe.CreateRemote(entry.Settings, entry.Host, &status);
				if (!created.IsValid()) {
					error = "could not create remote world '" + std::string(entry.Settings.Name.Text()) + "'";
					EmptyUniverse(universe);
					return false;
				}
				out.Worlds.push_back(entry.Settings.Name);
				continue;
			}

			std::filesystem::path relative;
			std::filesystem::path absolute;
			if (!detail::ResolveWorldReference(
					base, entry.RelativePath.generic_string(), relative, absolute, error
				)) {
				EmptyUniverse(universe);
				return false;
			}
			std::string worldError;
			const world::WorldId created = ImportWorld(universe, absolute, core::Name{}, worldError);
			if (!created.IsValid()) {
				error = "world '" + relative.generic_string() + "': " + worldError;
				EmptyUniverse(universe);
				return false;
			}
			out.Worlds.push_back(universe.NameOf(created));
		}
		return true;
	}

	size_t ImportUniverse(
		world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error
	) {
		if (path.extension() == UNIVERSE_EXTENSION) {
			world::Universe staged;
			GameInfo stagedInfo;
			if (!LoadUniverse(staged, path, stagedInfo, error)) {
				out = std::move(stagedInfo);
				return 0;
			}

			out = std::move(stagedInfo);
			out.Worlds.clear();
			size_t imported = 0;
			for (const world::WorldId source : staged.Worlds()) {
				const world::WorldSettings sourceSettings = staged.SettingsOf(source);
				const core::Name destinationName = ImportedWorldName(universe, sourceSettings.Name);
				if (!destinationName.IsValid()) {
					error = "could not find a free name to import '" +
							std::string(sourceSettings.Name.Text()) + "' under";
					return imported;
				}

				world::WorldId created;
				if (staged.IsRemote(source)) {
					world::WorldSettings renamed = sourceSettings;
					renamed.Name = destinationName;
					created = universe.CreateRemote(renamed, staged.HostOf(source));
				} else {
					std::string documentError;
					const std::string worldDocument = WriteWorldDocument(staged, source, documentError);
					if (worldDocument.empty()) {
						error = documentError;
						return imported;
					}
					created = ReadWorldDocument(universe, worldDocument, destinationName, documentError);
					if (!created.IsValid()) {
						error = documentError;
						return imported;
					}
				}

				if (!created.IsValid()) {
					error = "could not create world '" + std::string(destinationName.Text()) + "'";
					return imported;
				}
				out.Worlds.push_back(destinationName);
				imported++;
			}
			return imported;
		}

		out = GameInfo{};

		std::string text;
		if (!ReadFile(path, text, error)) {
			return 0;
		}

		XmlDocument document;
		if (!Parse(
				text, GAME_ROOT, document, error, FORMAT_VERSION, MAXIMUM_WORLD_BYTES, MAXIMUM_WORLD_ELEMENTS
			)) {
			return 0;
		}

		const XmlElement &root = *document.Root();
		out.Name = core::Name(TextOf(root, "name", "Game"));

		// **Nothing is destroyed, which is the whole difference from
		// `LoadGame`.** That one empties the universe first because a universe
		// half of one game and half of another is `ecs::Store::Load`'s hazard
		// one layer up. This is the other operation: an author bringing a
		// colleague's scenes into the game they already have open, which is the
		// same thing `ImportWorld` does for one world.
		//
		// **The universe's own settings are read and not applied**, for the
		// reason `LoadGame` applies only the mode: they belong to the universe
		// being imported *into*, and a file arriving with a different bus
		// budget must not retune somebody else's game.
		size_t imported = 0;

		for (const uint32_t index : root.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr) {
				continue;
			}

			if (child->Name == RENDERING_PROFILES) {
				ReadRenderingProfiles(*child, out.RenderingProfiles);
				continue;
			}

			if (child->Name != WORLD_ROOT) {
				continue;
			}

			world::WorldSettings settings = ReadWorldAttributes(document, *child);

			// **A clash gets a suffix rather than a refusal.** Two worlds
			// cannot share a name, and importing a game that shares one scene
			// name with the open game is the ordinary case rather than the
			// exception - being told "Lobby is taken" and made to guess a free
			// name is a worse answer than being given one. `ImportWorld` and
			// `DuplicateWorld` both already do this.
			if (universe.Find(settings.Name).IsValid()) {
				const std::string base(settings.Name.Text());
				core::Name chosen;
				for (int attempt = 2; attempt < 1000; attempt++) {
					const core::Name candidate(base + " " + std::to_string(attempt));
					if (!universe.Find(candidate).IsValid()) {
						chosen = candidate;
						break;
					}
				}

				if (!chosen.IsValid()) {
					error = "could not find a free name to import '" + base + "' under";
					return imported;
				}
				settings.Name = chosen;
			}

			world::WorldStatus status = world::WorldStatus::Ok;
			const world::WorldId id = universe.Create(settings, &status);
			if (!id.IsValid()) {
				error = "could not create world '" + std::string(settings.Name.Text()) + "'";
				return imported;
			}

			std::string worldError;
			core::Name migratedProfile;
			universe.Enter(id, [&](Store &store) {
				ReadWorldBody(document, *child, store, worldError);
				if (worldError.empty()) {
					migratedProfile = MigrateWorldPipelines(store, settings.Name, out.RenderingProfiles);
				}
			});

			if (!worldError.empty()) {
				// **Only this world is undone.** The ones already imported are
				// good, and throwing them away because the fourth scene names a
				// class this build lacks would lose work that read perfectly.
				error = worldError;
				universe.Destroy(id);
				return imported;
			}
			if (migratedProfile.IsValid()) {
				(void)universe.SetRenderingProfile(id, migratedProfile);
			}

			out.Worlds.push_back(settings.Name);
			imported++;
		}

		return imported;
	}

	bool LoadGame(
		world::Universe &universe, const std::filesystem::path &path, GameInfo &out, std::string &error
	) {
		if (path.extension() == UNIVERSE_EXTENSION) {
			return LoadUniverse(universe, path, out, error);
		}
		out = GameInfo{};

		std::string text;
		if (!ReadFile(path, text, error)) {
			return false;
		}

		XmlDocument document;
		if (!Parse(
				text, GAME_ROOT, document, error, FORMAT_VERSION, MAXIMUM_WORLD_BYTES, MAXIMUM_WORLD_ELEMENTS
			)) {
			return false;
		}

		const XmlElement &root = *document.Root();
		out.Name = core::Name(TextOf(root, "name", "Game"));

		// Everything first, then nothing left over on a failure. The universe
		// is emptied up front so that a load which fails halfway leaves an
		// empty universe rather than a hybrid - `ecs::Store::Load`'s rule, one
		// layer up.
		for (const world::WorldId existing : universe.Worlds()) {
			universe.Destroy(existing);
		}

		for (const uint32_t index : root.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr) {
				continue;
			}

			if (child->Name == "Universe") {
				const world::UniverseSettings settings = ReadUniverseSettings(*child, universe.Settings());

				// These are authored tuning, so opening a game applies the same
				// values its file reports. Federation alone remains
				// construction-time host policy and is not in this file.
				ApplyUniverseSettings(universe, settings);
				out.Universe = settings;
				continue;
			}

			if (child->Name == RENDERING_PROFILES) {
				ReadRenderingProfiles(*child, out.RenderingProfiles);
				continue;
			}

			if (child->Name != WORLD_ROOT) {
				continue;
			}

			const world::WorldSettings settings = ReadWorldAttributes(document, *child);

			world::WorldStatus status = world::WorldStatus::Ok;
			const world::WorldId id = universe.Create(settings, &status);
			if (!id.IsValid()) {
				error = "could not create world '" + std::string(settings.Name.Text()) + "'";
				for (const world::WorldId created : universe.Worlds()) {
					universe.Destroy(created);
				}
				return false;
			}

			std::string worldError;
			core::Name migratedProfile;
			universe.Enter(id, [&](Store &store) {
				if (!ReadWorldBody(document, *child, store, worldError)) {
					return;
				}
				migratedProfile = MigrateWorldPipelines(store, settings.Name, out.RenderingProfiles);
			});

			if (!worldError.empty()) {
				error = "world '" + std::string(settings.Name.Text()) + "': " + worldError;
				for (const world::WorldId created : universe.Worlds()) {
					universe.Destroy(created);
				}
				return false;
			}
			if (migratedProfile.IsValid()) {
				(void)universe.SetRenderingProfile(id, migratedProfile);
			}

			out.Worlds.push_back(settings.Name);
		}

		return true;
	}

	std::string WriteInstanceNodeDocument(
		Store &store,
		Entity instance,
		std::vector<InstanceDocumentExternalReference> &externalReferences,
		std::vector<InstanceDocumentIdentity> *identities
	) {
		RegisterGameClasses();
		externalReferences.clear();
		if (identities != nullptr) identities->clear();
		if (!store.Alive(instance) || !store.ClassOf(instance).IsValid() || IsTransient(store, instance)) {
			return {};
		}

		XmlWriter writer;
		writer.Open(INSTANCE_ROOT);
		writer.Attribute("format", std::to_string(FORMAT_VERSION));
		std::vector<core::Name> paths;
		CollectOwnSourcePaths(store, instance, paths);
		WriteSourcesFor(writer, store, paths);
		std::vector<ecs::ComponentId> saved;
		CollectSavedComponents(store, instance, false, saved);
		WriteComponentDefinitions(writer, std::move(saved));
		Numbering numbering;
		numbering.Ids.emplace(Numbering::Key(instance), numbering.Next++);
		Defaults defaults;
		std::vector<InstanceDocumentIdentity> written;
		std::vector<InstanceDocumentExternalReference> references;
		WriteInstance(
			writer,
			store,
			instance,
			numbering,
			defaults,
			identities != nullptr ? &written : nullptr,
			false,
			&references
		);
		writer.Close();
		std::string result = writer.Finish();
		externalReferences = std::move(references);
		if (identities != nullptr) *identities = std::move(written);
		return result;
	}

	std::string WriteInstanceDocument(
		Store &store, Entity instance, std::vector<InstanceDocumentIdentity> *identities, bool keepLocal
	) {
		RegisterGameClasses();
		if (identities != nullptr) identities->clear();

		if (!store.Alive(instance) || !store.ClassOf(instance).IsValid()) {
			return {};
		}

		XmlWriter writer;
		writer.Open(INSTANCE_ROOT);
		writer.Attribute("format", std::to_string(FORMAT_VERSION));

		// **Only the scripts this subtree actually names.** `WriteWorldBody`
		// writes the whole `SourceCache` because it is writing the whole world;
		// doing that here would carry every program in the source world into
		// the destination on a move that took one part with it.
		std::vector<core::Name> paths;
		CollectSourcePaths(store, instance, paths);
		WriteSourcesFor(writer, store, paths);
		std::vector<ecs::ComponentId> saved;
		CollectSavedComponents(store, instance, true, saved, keepLocal);
		WriteComponentDefinitions(writer, std::move(saved));

		Numbering numbering;
		numbering.KeepLocal = keepLocal;
		numbering.Walk(store, instance);

		Defaults defaults;
		std::vector<InstanceDocumentIdentity> written;
		WriteInstance(
			writer, store, instance, numbering, defaults, identities != nullptr ? &written : nullptr
		);

		writer.Close();
		std::string result = writer.Finish();
		if (identities != nullptr) *identities = std::move(written);
		return result;
	}

	static bool ValidateParsedInstanceDocument(const XmlDocument &document, std::string &error) {
		const XmlElement *root = document.Root();
		if (!UniqueInstanceIds(document, *root, error)) return false;
		uint32_t rootId = 0;
		std::vector<const XmlElement *> pending;
		for (const uint32_t index : root->Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr || child->Name != "Item") continue;
			rootId = CountOf(*child, "id", 0);
			pending.push_back(child);
		}
		if (rootId == 0) {
			error = "instance document has no identified root";
			return false;
		}
		while (!pending.empty()) {
			const XmlElement *element = pending.back();
			pending.pop_back();
			if (element->Attribute("class") == "Portal") continue;
			const ClassId klass = Classes::Find(core::Name(element->Attribute("class")));
			if (!klass.IsValid()) {
				error = "no class named '" + std::string(element->Attribute("class")) + "'";
				return false;
			}
			const ecs::ClassInfo &info = Classes::Describe(klass);
			const bool explicitTerrainChild = HasExplicitTerrainChild(document, *element, info);
			for (const uint32_t index : element->Children) {
				const XmlElement *child = document.At(index);
				if (child == nullptr) continue;
				if (child->Name == "Item") {
					pending.push_back(child);
					continue;
				}
				if (child->Name != "Property") continue;
				const core::Name name(child->Attribute("name"));
				const auto found =
					std::find_if(info.Properties.begin(), info.Properties.end(), [&](const auto &p) {
						return p.Name == name;
					});
				if (found == info.Properties.end()) {
					if (info.Name == core::Name("Workspace")) {
						LegacyTerrainField field;
						PropertyValue value;
						if (!DecodeLegacyTerrainProperty(
								name, *child, explicitTerrainChild, field, value, error
							))
							return false;
					}
					continue;
				}
				if (IsViewerCameraMode(klass, *found)) continue;
				PropertyValue value;
				if (!DecodeDocumentProperty(*child, info, *found, value, error)) return false;
			}
		}
		return true;
	}

	bool ValidateInstanceDocument(std::string_view source, std::string &error) {
		RegisterGameClasses();
		error.clear();
		XmlDocument document;
		if (!Parse(std::string(source), INSTANCE_ROOT, document, error)) return false;
		return ValidateParsedInstanceDocument(document, error);
	}

	// @param parents One for each `<Item>` directly under the root, or one for
	//                all of them.
	// @param created Filled with every instance made, on a failure too.
	static Entity ReadParsedInstanceDocument(
		Store &store,
		const XmlDocument &parsed,
		std::span<const Entity> parents,
		bool viewerLocal,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities,
		std::unordered_map<uint32_t, Entity> &byId
	) {
		if (identities != nullptr) identities->clear();
		if (identities != nullptr) {
			const auto items =
				std::count_if(parsed.Elements.begin(), parsed.Elements.end(), [](const auto &element) {
					return element.Name == "Item";
				});
			identities->reserve(static_cast<size_t>(items));
		}

		const XmlElement &root = *parsed.Root();

		std::vector<PendingReference> pending;
		uint32_t rootId = 0;
		size_t ordinal = 0;
		std::vector<core::Name> refusedComponents;

		for (const uint32_t index : root.Children) {
			const XmlElement *child = parsed.At(index);
			if (child == nullptr) {
				continue;
			}

			if (child->Name == "Sources") {
				// **Merged rather than set.** `ReadSources` replaces the
				// resource outright, which is right when it is filling an empty
				// world and catastrophic here - pasting one part into a world
				// would delete every script that world already had.
				MergeSources(parsed, *child, store);
				continue;
			}

			if (child->Name == COMPONENT_DEFINITIONS) {
				ReadComponentDefinitions(parsed, *child, refusedComponents);
				continue;
			}

			if (child->Name != "Item") {
				continue;
			}

			const Entity parent = parents[parents.size() == 1 ? 0 : ordinal];
			ordinal++;
			if (!ReadInstance(
					parsed,
					*child,
					store,
					parent,
					byId,
					pending,
					error,
					refusedComponents,
					nullptr,
					viewerLocal
				)) {
				return NULL_ENTITY;
			}

			rootId = CountOf(*child, "id", 0);
		}

		for (const PendingReference &reference : pending) {
			const auto found = byId.find(reference.Target);
			if (found == byId.end()) {
				// **A reference out of the subtree, and it dangles.** Moving a
				// part that something outside it pointed at cannot carry that
				// pointer across - the target is a handle in the world being
				// left. Left at its default and said out loud, which is the
				// same answer `ReadWorldBody` gives a dangling id.
				ENGINE_WARN(
					"instance document: reference '{}' names instance {} which is not in this subtree",
					reference.Property.Text(),
					reference.Target
				);
				continue;
			}

			const Entity target = found->second;
			if (!RestoreDocumentReference(store, reference, target, error)) {
				return NULL_ENTITY;
			}
		}

		const auto found = byId.find(rootId);
		if (found == byId.end()) return NULL_ENTITY;
		if (identities != nullptr) {
			for (const auto &[id, entity] : byId)
				identities->push_back({id, entity});
		}
		return found->second;
	}

	Entity ReadInstanceDocument(
		Store &store,
		std::string_view document,
		Entity parent,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities
	) {
		RegisterGameClasses();
		if (identities != nullptr) identities->clear();
		error.clear();
		XmlDocument parsed;
		if (!Parse(std::string(document), INSTANCE_ROOT, parsed, error) ||
			!ValidateParsedInstanceDocument(parsed, error))
			return NULL_ENTITY;
		std::unordered_map<uint32_t, Entity> created;
		return ReadParsedInstanceDocument(store, parsed, {&parent, 1}, false, error, identities, created);
	}

	std::string WriteInstanceForestDocument(
		Store &store,
		std::span<const Entity> roots,
		std::vector<InstanceDocumentIdentity> *identities,
		std::vector<InstanceDocumentExternalReference> *externalReferences
	) {
		RegisterGameClasses();
		if (identities != nullptr) identities->clear();
		if (externalReferences != nullptr) externalReferences->clear();
		if (roots.empty()) return {};

		std::unordered_set<uint64_t> selected;
		for (const Entity root : roots) {
			if (!store.Alive(root) || !store.ClassOf(root).IsValid() || IsTransient(store, root) ||
				!selected.insert(root.Id).second)
				return {};
		}
		for (const Entity root : roots) {
			for (Entity ancestor = store.ParentOf(root); ancestor != NULL_ENTITY;
				 ancestor = store.ParentOf(ancestor)) {
				if (selected.contains(ancestor.Id)) return {};
			}
		}

		XmlWriter writer;
		writer.Open(INSTANCE_ROOT);
		writer.Attribute("format", std::to_string(FORMAT_VERSION));
		std::vector<core::Name> paths;
		std::vector<ecs::ComponentId> saved;
		Numbering numbering;
		for (const Entity root : roots) {
			CollectSourcePaths(store, root, paths);
			CollectSavedComponents(store, root, true, saved);
			numbering.Walk(store, root);
		}
		WriteSourcesFor(writer, store, paths);
		WriteComponentDefinitions(writer, std::move(saved));
		Defaults defaults;
		std::vector<InstanceDocumentIdentity> written;
		for (const Entity root : roots)
			WriteInstance(
				writer,
				store,
				root,
				numbering,
				defaults,
				identities != nullptr ? &written : nullptr,
				true,
				externalReferences
			);
		writer.Close();
		std::string result = writer.Finish();
		if (identities != nullptr && !result.empty()) *identities = std::move(written);
		return result;
	}

	bool PrepareInstanceForest(std::string_view document, PreparedInstanceForest &out, std::string &error) {
		RegisterGameClasses();
		error.clear();
		PreparedInstanceForest prepared;
		if (!Parse(std::string(document), INSTANCE_ROOT, prepared.Document, error)) return false;

		std::unordered_set<uint32_t> ids;
		for (const auto &element : prepared.Document.Elements) {
			if (element.Name != "Item") continue;
			const auto value = element.Attribute("id");
			uint32_t id = 0;
			const auto result = std::from_chars(value.data(), value.data() + value.size(), id);
			if (value.empty() || result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
				id == 0 || !ids.insert(id).second) {
				error = "instance forest contains a missing or duplicate id";
				return false;
			}
		}
		prepared.Instances = static_cast<uint32_t>(ids.size());
		for (const uint32_t index : prepared.Document.Root()->Children) {
			const XmlElement *child = prepared.Document.At(index);
			if (child != nullptr && child->Name == "Item") prepared.Roots.push_back(CountOf(*child, "id", 0));
		}
		if (prepared.Roots.empty()) {
			error = "instance forest has no roots";
			return false;
		}
		if (!ValidateParsedInstanceDocument(prepared.Document, error)) return false;
		out = std::move(prepared);
		return true;
	}

	bool RestoreInstanceForest(
		Store &store,
		const PreparedInstanceForest &forest,
		std::span<const Entity> parents,
		bool viewerLocal,
		std::string &error,
		std::vector<Entity> &roots,
		std::vector<InstanceDocumentIdentity> *identities
	) {
		roots.clear();
		if (identities != nullptr) identities->clear();
		if (parents.empty() || (parents.size() != 1 && parents.size() != forest.Roots.size())) {
			error = "instance forest was given the wrong number of parents";
			return false;
		}
		for (const Entity parent : parents) {
			if (parent != NULL_ENTITY && (!store.Alive(parent) || !store.ClassOf(parent).IsValid())) {
				error = "instance forest parent is not a live instance";
				return false;
			}
		}
		RegisterGameClasses();
		error.clear();
		std::unordered_map<uint32_t, Entity> created;
		std::vector<InstanceDocumentIdentity> restored;
		// A refusal half way takes back what it made, root by root.
		const auto discard = [&] {
			roots.clear();
			for (const uint32_t id : forest.Roots)
				if (const auto found = created.find(id); found != created.end() && store.Alive(found->second))
					store.DestroyInstance(found->second);
			return false;
		};
		if (ReadParsedInstanceDocument(
				store, forest.Document, parents, viewerLocal, error, &restored, created
			) == NULL_ENTITY)
			return discard();
		roots.reserve(forest.Roots.size());
		for (size_t index = 0; index < forest.Roots.size(); index++) {
			const auto found = created.find(forest.Roots[index]);
			if (found == created.end() || !store.Alive(found->second) ||
				store.ParentOf(found->second) != parents[parents.size() == 1 ? 0 : index]) {
				error = "instance forest root was not restored under its parent";
				return discard();
			}
			roots.push_back(found->second);
		}
		if (identities != nullptr) *identities = std::move(restored);
		return true;
	}

	bool WriteForestReference(
		Store &store,
		Entity instance,
		core::Name property,
		core::Name component,
		Entity target,
		std::string &error
	) {
		PendingReference reference{instance, property};
		if (component.IsValid()) {
			reference.Component = ecs::Components::Find(component);
			if (!reference.Component.IsValid() ||
				store.GetComponent(instance, reference.Component) == nullptr) {
				error = "no '" + std::string(component.Text()) + "' on the instance holding the reference";
				return false;
			}
		}
		return RestoreDocumentReference(store, reference, target, error);
	}

	std::string WriteWorldDocument(
		world::Universe &universe,
		world::WorldId world,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities,
		size_t maximumBytes,
		bool partitioned
	) try {
		error.clear();
		if (identities != nullptr) identities->clear();
		std::vector<InstanceDocumentIdentity> writtenIdentities;

		if (universe.IsRemote(world)) {
			error = "that world is held by another host, so its content is not this process's to write";
			return {};
		}

		const core::Name name = universe.NameOf(world);
		if (!name.IsValid()) {
			error = "no such world";
			return {};
		}

		(void)universe.Enter(world, [&](Store &store) {
			partitioned = partitioned || store.Resource<CellPartition>() != nullptr;
		});
		XmlWriter writer(0, maximumBytes);
		writer.Open(WORLD_ROOT);
		// A build that cannot put the cells back refuses the document instead of
		// opening half a world.
		writer.Attribute("format", std::to_string(partitioned ? PARTITIONED_FORMAT_VERSION : FORMAT_VERSION));

		// The world's own settings, for `WriteGame`'s reason: an exported world
		// that came back at a tick rate it was never authored at is a scene
		// that behaves differently on the round trip.
		const world::WorldSettings settings = universe.SettingsOf(world);
		WriteWorldAttributes(writer, settings);
		WriteWorldProperties(writer, settings);

		bool written = false;
		const world::WorldStatus status = universe.Enter(world, [&](Store &store) {
			ENGINE_PROFILE_CAT("write world document", core::ProfileCategory::ECS);
			written = WriteWorldBodyWithIdentities(
				writer, store, error, identities != nullptr ? &writtenIdentities : nullptr, partitioned
			);
		});
		if (status != world::WorldStatus::Ok) {
			error = "no such world";
			return {};
		}
		if (!written) return {};

		writer.Close();
		std::string result = writer.Finish();
		if (!result.empty() && identities != nullptr) *identities = std::move(writtenIdentities);
		return result;
	} catch (const XmlOutputLimit &) {
		if (identities != nullptr) identities->clear();
		error = "world document exceeds the output byte limit";
		return {};
	}

	world::WorldId ReadWorldDocument(
		world::Universe &universe,
		std::string_view document,
		core::Name rename,
		std::string &error,
		std::vector<InstanceDocumentIdentity> *identities,
		const WorldDocumentRestore *restore
	) {
		if (identities != nullptr) identities->clear();
		// A standalone world can hold hundreds of thousands of imported instances.
		// Keep the parser bounded, but do not let the writer produce a normal world
		// that its paired reader refuses at the generic 64 MiB document limit.
		XmlDocument parsed;
		{
			ENGINE_PROFILE_CAT("parse world document", core::ProfileCategory::ECS);
			if (!Parse(
					std::string(document),
					WORLD_ROOT,
					parsed,
					error,
					PARTITIONED_FORMAT_VERSION,
					MAXIMUM_WORLD_BYTES,
					MAXIMUM_WORLD_ELEMENTS
				)) {
				return world::WorldId{};
			}
		}

		const XmlElement &root = *parsed.Root();
		world::WorldSettings settings = ReadWorldAttributes(parsed, root);
		if (rename.IsValid()) {
			settings.Name = rename;
		}

		if (universe.Find(settings.Name).IsValid()) {
			error = "a world called '" + std::string(settings.Name.Text()) + "' is already in this universe";
			return world::WorldId{};
		}

		const world::WorldId id = universe.Create(settings);
		if (!id.IsValid()) {
			error = "could not create world '" + std::string(settings.Name.Text()) + "'";
			return world::WorldId{};
		}

		std::string worldError;
		std::vector<InstanceDocumentIdentity> restoredIdentities;
		universe.Enter(id, [&](Store &store) {
			ENGINE_PROFILE_CAT("build world from document", core::ProfileCategory::ECS);
			if (restore == nullptr) {
				ReadWorldBodyWithIdentities(
					parsed, root, store, worldError, identities != nullptr ? &restoredIdentities : nullptr
				);
				return;
			}

			// Before any instance is created, so nothing minted below reuses a
			// handle the replaced store gave out. Every kept handle is reserved
			// first, so an instance read early cannot be handed the index of one
			// read later.
			store.Succeed(restore->Previous);
			std::unordered_map<uint32_t, Entity> handles;
			std::vector<Entity> reserved;
			handles.reserve(restore->Keep.size());
			reserved.reserve(restore->Keep.size());
			for (const InstanceDocumentIdentity &kept : restore->Keep) {
				if (kept.LocalId == 0 || !store.Reserve(kept.Instance)) continue;
				handles.emplace(kept.LocalId, kept.Instance);
				reserved.push_back(kept.Instance);
			}
			ReadWorldBodyWithIdentities(
				parsed,
				root,
				store,
				worldError,
				identities != nullptr ? &restoredIdentities : nullptr,
				&handles
			);
			// A reservation no instance took, such as one whose class could not
			// hold it, is an empty entity nothing names. It goes.
			for (const Entity entity : reserved)
				if (store.Alive(entity) && !store.ClassOf(entity).IsValid()) store.Destroy(entity);
		});

		if (!worldError.empty()) {
			error = worldError;
			universe.Destroy(id);
			return world::WorldId{};
		}

		if (identities != nullptr) *identities = std::move(restoredIdentities);
		return id;
	}

	bool ExportWorld(
		world::Universe &universe, world::WorldId world, const std::filesystem::path &path, std::string &error
	) {
		const std::string document = WriteWorldDocument(universe, world, error);
		if (document.empty()) {
			return false;
		}
		return WriteFile(path, document, error);
	}

	world::WorldId ImportWorld(
		world::Universe &universe, const std::filesystem::path &path, core::Name rename, std::string &error
	) {
		std::string text;
		if (!ReadFile(path, text, error)) {
			return world::WorldId{};
		}
		return ReadWorldDocument(universe, text, rename, error);
	}

	bool PrepareWorldImport(
		const std::filesystem::path &path,
		PreparedWorldImport &out,
		std::string &error,
		const WorldImportProgress &progress,
		const WorldImportFill &fill
	) {
		out = {};
		error.clear();
		RegisterGameClasses();

		std::error_code sizeError;
		const uintmax_t size = std::filesystem::file_size(path, sizeError);
		if (sizeError) {
			error = "could not inspect " + path.string();
			return false;
		}
		if (size > MAXIMUM_WORLD_BYTES) {
			error = "world document exceeds the 512 MiB limit";
			return false;
		}

		std::ifstream file(path, std::ios::binary);
		if (!file) {
			error = "could not open " + path.string();
			return false;
		}
		std::string text;
		text.resize(static_cast<size_t>(size));
		constexpr size_t READ_BLOCK = 1024u * 1024u;
		size_t offset = 0;
		while (offset < text.size()) {
			const size_t bytes = std::min(READ_BLOCK, text.size() - offset);
			file.read(text.data() + offset, static_cast<std::streamsize>(bytes));
			if (!file) {
				error = "could not finish reading " + path.string();
				return false;
			}
			offset += bytes;
			if (progress) {
				progress(
					WorldImportPhase::Read, text.empty() ? 1.0f : static_cast<float>(offset) / text.size()
				);
			}
		}

		if (progress) {
			progress(WorldImportPhase::Decode, 0.0f);
		}
		XmlDocument parsed;
		if (!Parse(
				text,
				WORLD_ROOT,
				parsed,
				error,
				PARTITIONED_FORMAT_VERSION,
				MAXIMUM_WORLD_BYTES,
				MAXIMUM_WORLD_ELEMENTS
			)) {
			return false;
		}
		const XmlElement &root = *parsed.Root();
		out.Settings = ReadWorldAttributes(parsed, root);

		if (progress) {
			progress(WorldImportPhase::Build, 0.0f);
		}
		ecs::Store staged("game.world-import");
		if (!ReadWorldBody(parsed, root, staged, error)) {
			out = {};
			return false;
		}
		if (fill) {
			const auto cells = [&](float fraction) {
				if (progress) progress(WorldImportPhase::Cells, fraction);
			};
			cells(0.0f);
			if (!fill(staged, out.Settings.Name.Text(), cells, error)) {
				out = {};
				return false;
			}
		}

		if (progress) {
			progress(WorldImportPhase::Encode, 0.0f);
		}
		core::ByteWriter writer;
		if (!staged.Save(writer)) {
			error = "world contains data that cannot cross the import boundary";
			out = {};
			return false;
		}
		out.Snapshot.assign(writer.Bytes().begin(), writer.Bytes().end());
		if (progress) {
			progress(WorldImportPhase::Encode, 1.0f);
		}
		return true;
	}

	world::WorldId CommitWorldImport(
		world::Universe &universe, const PreparedWorldImport &prepared, core::Name rename, std::string &error
	) {
		error.clear();
		world::WorldSettings settings = prepared.Settings;
		if (rename.IsValid()) {
			settings.Name = rename;
		}
		if (!settings.Name.IsValid() || prepared.Snapshot.empty()) {
			error = "prepared world is empty";
			return {};
		}
		if (universe.Find(settings.Name).IsValid()) {
			error = "a world called '" + std::string(settings.Name.Text()) + "' is already in this universe";
			return {};
		}

		const world::WorldId id = universe.Create(settings);
		if (!id.IsValid()) {
			error = "could not create world '" + std::string(settings.Name.Text()) + "'";
			return {};
		}
		bool restored = false;
		universe.Enter(id, [&](Store &store) {
			core::ByteReader reader(prepared.Snapshot);
			restored = store.LoadContents(reader) && reader.AtEnd();
		});
		if (!restored) {
			universe.Destroy(id);
			error = "could not restore the prepared world";
			return {};
		}
		return id;
	}

}
