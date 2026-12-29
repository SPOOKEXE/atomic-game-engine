#include "ImportedValues.hpp"
#include "PartMaterials.hpp"
#include "RobloxImportText.hpp"
#include "RobloxRigs.hpp"
#include "WorkMeter.hpp"

#include <engine/assets/Animation.hpp>
#include <engine/bake/Image.hpp>
#include <engine/bake/RobloxMesh.hpp>
#include <engine/bake/RobloxUnion.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <studio/Complete.hpp>
#include <studio/Config.hpp>
#include <studio/RobloxImport.hpp>
#include <studio/RojoSync.hpp>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace studio {

	namespace {
		using engine::bake::RobloxValueKind;
		using engine::ecs::PropertyType;

		const char *Describe(RobloxValueKind kind) {
			switch (kind) {
			case RobloxValueKind::Bool:
				return "Bool";
			case RobloxValueKind::Integer:
				return "Integer";
			case RobloxValueKind::Number:
				return "Number";
			case RobloxValueKind::Text:
				return "Text";
			case RobloxValueKind::Vector3:
				return "Vector3";
			case RobloxValueKind::Vector2:
				return "Vector2";
			case RobloxValueKind::Color3:
				return "Color3";
			case RobloxValueKind::CFrame:
				return "CFrame";
			case RobloxValueKind::UDim:
				return "UDim";
			case RobloxValueKind::UDim2:
				return "UDim2";
			case RobloxValueKind::Rect:
				return "Rect";
			case RobloxValueKind::NumberSequence:
				return "NumberSequence";
			case RobloxValueKind::ColorSequence:
				return "ColorSequence";
			case RobloxValueKind::NumberRange:
				return "NumberRange";
			case RobloxValueKind::Reference:
				return "Reference";
			}
			return "Unknown";
		}

		bool Compatible(PropertyType property, RobloxValueKind value) {
			switch (property) {
			case PropertyType::Bool:
				return value == RobloxValueKind::Bool;
			case PropertyType::Int32:
			case PropertyType::Int64:
			case PropertyType::Float:
			case PropertyType::Double:
				return value == RobloxValueKind::Integer || value == RobloxValueKind::Number;
			case PropertyType::Name:
			case PropertyType::String:
			case PropertyType::Enum:
				return value == RobloxValueKind::Text;
			case PropertyType::Vector3:
				return value == RobloxValueKind::Vector3;
			case PropertyType::Color3:
				return value == RobloxValueKind::Color3;
			case PropertyType::CFrame:
				return value == RobloxValueKind::CFrame;
			case PropertyType::Vector2:
				return value == RobloxValueKind::Vector2;
			case PropertyType::UDim:
				return value == RobloxValueKind::UDim;
			case PropertyType::UDim2:
				return value == RobloxValueKind::UDim2;
			case PropertyType::Rect:
				return value == RobloxValueKind::Rect;
			case PropertyType::NumberSequence:
				return value == RobloxValueKind::NumberSequence;
			case PropertyType::ColorSequence:
				return value == RobloxValueKind::ColorSequence;
			case PropertyType::NumberRange:
				return value == RobloxValueKind::NumberRange;
			case PropertyType::Reference:
				return value == RobloxValueKind::Reference;
			case PropertyType::Ray:
			case PropertyType::Opaque:
				return false;
			}
			return false;
		}

		// Views into the decoded model and static text. Only the distinct groups
		// ever become keys: each occurrence is a counter in a `PropertyPlan`.
		using GapKey = std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>;
		using SkipKey = std::tuple<std::string, std::string, std::string>;
		using SubstitutionKey = std::tuple<std::string, std::string, std::string>;
		using ClassCounts = std::map<std::string, size_t, std::less<>>;

		std::vector<RobloxPropertyGap> FinishGaps(const std::map<GapKey, size_t> &gaps) {
			std::vector<RobloxPropertyGap> out;
			out.reserve(gaps.size());
			for (const auto &[key, count] : gaps) {
				const auto &[className, propertyName, sourceType, expectedType] = key;
				out.push_back(
					{std::string(className),
					 std::string(propertyName),
					 std::string(sourceType),
					 std::string(expectedType),
					 count}
				);
			}
			return out;
		}

		std::vector<RobloxClassGap> FinishClassCounts(const ClassCounts &counts) {
			std::vector<RobloxClassGap> out;
			out.reserve(counts.size());
			for (const auto &[className, count] : counts) {
				out.push_back({className, count});
			}
			return out;
		}

		std::vector<RobloxPropertySkip> FinishSkippedProperties(const std::map<SkipKey, size_t> &skips) {
			std::vector<RobloxPropertySkip> out;
			out.reserve(skips.size());
			for (const auto &[key, count] : skips) {
				const auto &[className, propertyName, reason] = key;
				out.push_back({className, propertyName, reason, count});
			}
			return out;
		}

		void AddSubstitution(
			std::map<SubstitutionKey, size_t> &substitutions,
			std::string_view source,
			std::string_view target,
			std::string_view note,
			size_t count = 1
		) {
			if (count > 0)
				substitutions[{std::string(source), std::string(target), std::string(note)}] += count;
		}

		std::vector<RobloxClassSubstitution>
		FinishSubstitutions(const std::map<SubstitutionKey, size_t> &substitutions) {
			std::vector<RobloxClassSubstitution> out;
			out.reserve(substitutions.size());
			for (const auto &[key, count] : substitutions) {
				const auto &[source, target, note] = key;
				out.push_back({source, target, count, note});
			}
			return out;
		}

		using Replacement = std::pair<std::string, std::string>;
		using ReplacementTable = std::unordered_map<std::string, std::vector<Replacement>>;
		using ClassTable = std::unordered_map<std::string, engine::ecs::ClassId>;

		struct BuiltinClassSubstitution {
			std::string_view Source;
			std::string_view Target;
			std::string_view Note;
		};

		constexpr std::array BUILTIN_CLASS_SUBSTITUTIONS{
			BuiltinClassSubstitution{"Hat", "Accessory", "accessory attachment behaviour is approximated"},
			BuiltinClassSubstitution{"Seat", "Part", "seat behaviour is approximated as a part"},
			BuiltinClassSubstitution{
				"VehicleSeat", "Part", "vehicle seat behaviour is approximated as a part"
			},
			BuiltinClassSubstitution{"TrussPart", "Part", "truss geometry is approximated as a box"},
			BuiltinClassSubstitution{"UnionOperation", "Part", "union geometry is approximated as a box"},
			BuiltinClassSubstitution{
				"KeyframeSequence", "Animation", "keyframes are baked into an AnimationBuffer"
			},
			BuiltinClassSubstitution{
				"Sky", "SkyboxTextures", "sky settings are approximated as six textures"
			},
		};

		const BuiltinClassSubstitution *BuiltinSubstitution(std::string_view source) {
			const auto found = std::find_if(
				BUILTIN_CLASS_SUBSTITUTIONS.begin(),
				BUILTIN_CLASS_SUBSTITUTIONS.end(),
				[source](const BuiltinClassSubstitution &substitution) {
					return substitution.Source == source;
				}
			);
			return found == BUILTIN_CLASS_SUBSTITUTIONS.end() ? nullptr : &*found;
		}

		// A Roblox part whose drawn shape is not a box, rebuilt as a `MeshPart`
		// on a builtin mesh with matching collision.
		//
		// The builtin meshes are not oriented like Roblox's, so the part frame is
		// turned and its size permuted to match: Roblox's wedge is tall at +Z and
		// the builtin at -Z, Roblox's cylinder runs along X and the builtin along Y.
		struct PartShape {
			enum class Turn : uint8_t { None, HalfY, QuarterY, QuarterZ };
			std::string_view Mesh;
			std::string_view Collision;
			Turn Rotation = Turn::None;
			BuiltinClassSubstitution Report;
			// Taken from a `SpecialMesh` child, which the shape consumes. An
			// empty `Mesh` means the child's own `MeshId` and `TextureId`.
			bool FromSpecialMesh = false;
		};

		constexpr PartShape WEDGE_SHAPE{
			"engine.Wedge",
			"Hull",
			PartShape::Turn::HalfY,
			{"WedgePart", "MeshPart", "drawn and collided as the builtin wedge"}
		};
		constexpr PartShape CORNER_WEDGE_SHAPE{
			"engine.CornerWedge",
			"Hull",
			PartShape::Turn::QuarterY,
			{"CornerWedgePart", "MeshPart", "drawn and collided as the builtin corner wedge, apex at +X -Z"}
		};
		constexpr PartShape BALL_SHAPE{
			"engine.Sphere",
			"Sphere",
			PartShape::Turn::None,
			{"Part (Ball)", "MeshPart", "drawn as the builtin sphere"}
		};
		constexpr PartShape CYLINDER_SHAPE{
			"engine.Cylinder",
			"Cylinder",
			PartShape::Turn::QuarterZ,
			{"Part (Cylinder)", "MeshPart", "drawn as the builtin cylinder, turned onto Roblox's X axis"}
		};
		constexpr PartShape PART_WEDGE_SHAPE{
			"engine.Wedge",
			"Hull",
			PartShape::Turn::HalfY,
			{"Part (Wedge)", "MeshPart", "drawn and collided as the builtin wedge"}
		};
		constexpr PartShape PART_CORNER_WEDGE_SHAPE{
			"engine.CornerWedge",
			"Hull",
			PartShape::Turn::QuarterY,
			{"Part (CornerWedge)",
			 "MeshPart",
			 "drawn and collided as the builtin corner wedge, apex at +X -Z"}
		};

		// A `SpecialMesh` only changes what a part looks like; it still
		// collides as its box in Roblox, so these keep a box collider.
		constexpr PartShape SPECIAL_SPHERE_SHAPE{
			"engine.Sphere",
			"Box",
			PartShape::Turn::None,
			{"SpecialMesh (Sphere)",
			 "MeshPart",
			 "parent drawn as the builtin sphere; Scale and Offset ignored"},
			true
		};
		constexpr PartShape SPECIAL_CYLINDER_SHAPE{
			"engine.Cylinder",
			"Box",
			PartShape::Turn::QuarterZ,
			{"SpecialMesh (Cylinder)",
			 "MeshPart",
			 "parent drawn as the builtin cylinder; Scale and Offset ignored"},
			true
		};
		constexpr PartShape SPECIAL_WEDGE_SHAPE{
			"engine.Wedge",
			"Box",
			PartShape::Turn::HalfY,
			{"SpecialMesh (Wedge)",
			 "MeshPart",
			 "parent drawn as the builtin wedge; Scale and Offset ignored"},
			true
		};
		constexpr PartShape SPECIAL_FILE_MESH_SHAPE{
			"",
			"Box",
			PartShape::Turn::None,
			{"SpecialMesh (FileMesh)", "MeshPart", "mesh fitted to the part size; Scale and Offset ignored"},
			true
		};

		const engine::bake::RobloxInstance *SpecialMeshOf(const engine::bake::RobloxInstance &node) {
			for (const engine::bake::RobloxInstance &child : node.Children) {
				if (child.ClassName == "SpecialMesh") {
					return &child;
				}
			}
			return nullptr;
		}

		std::string_view TextProperty(const engine::bake::RobloxInstance &node, std::string_view name) {
			for (const engine::bake::RobloxProperty &property : node.Properties) {
				if (property.Name == name && property.Value.Kind() == RobloxValueKind::Text) {
					return property.Value.As<std::string>();
				}
			}
			return {};
		}

		// `TextProperty`, trying first where the last instance had it. A file
		// lists the properties of a class in one order.
		std::string_view
		TextProperty(const engine::bake::RobloxInstance &node, std::string_view name, size_t &at) {
			const auto matches = [&](const engine::bake::RobloxProperty &property) {
				return property.Name == name && property.Value.Kind() == RobloxValueKind::Text;
			};
			if (at >= node.Properties.size() || !matches(node.Properties[at])) {
				at = 0;
				while (at < node.Properties.size() && !matches(node.Properties[at]))
					at++;
				if (at == node.Properties.size()) return {};
			}
			return node.Properties[at].Value.As<std::string>();
		}

		// Where the last part and special mesh kept what `PartShapeOf` reads.
		struct ShapeHints {
			size_t Shape = 0;
			size_t MeshType = 0;
		};

		// The shape of a node that is not drawn as a box, by its class name and,
		// for a `Part`, its properties and children.
		const PartShape *PartShapeOf(const engine::bake::RobloxInstance &node, ShapeHints &hints) {
			if (node.ClassName == "WedgePart") return &WEDGE_SHAPE;
			if (node.ClassName == "CornerWedgePart") return &CORNER_WEDGE_SHAPE;
			if (node.ClassName != "Part") return nullptr;
			const std::string_view shape = TextProperty(node, "Shape", hints.Shape);
			if (shape == "Ball") return &BALL_SHAPE;
			if (shape == "Cylinder") return &CYLINDER_SHAPE;
			if (shape == "Wedge") return &PART_WEDGE_SHAPE;
			if (shape == "CornerWedge") return &PART_CORNER_WEDGE_SHAPE;
			const engine::bake::RobloxInstance *special = SpecialMeshOf(node);
			if (special == nullptr) return nullptr;
			const std::string_view meshType = TextProperty(*special, "MeshType", hints.MeshType);
			if (meshType == "Sphere") return &SPECIAL_SPHERE_SHAPE;
			if (meshType == "Cylinder") return &SPECIAL_CYLINDER_SHAPE;
			if (meshType == "Wedge") return &SPECIAL_WEDGE_SHAPE;
			if (meshType == "FileMesh" &&
				(!TextProperty(*special, "MeshId").empty() || !TextProperty(*special, "MeshContent").empty()))
				return &SPECIAL_FILE_MESH_SHAPE;
			return nullptr;
		}

		// The turn from a shape's Roblox frame to its builtin mesh's.
		const engine::core::CFrame &ShapeRotation(PartShape::Turn turn) {
			constexpr float HALF_PI = 1.57079632679f;
			static const std::array<engine::core::CFrame, 4> TURNS{
				engine::core::CFrame{},
				engine::core::CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, 2.0f * HALF_PI),
				engine::core::CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, -HALF_PI),
				engine::core::CFrame::FromAxisAngle({0.0f, 0.0f, 1.0f}, HALF_PI),
			};
			static_assert(static_cast<size_t>(PartShape::Turn::HalfY) == 1);
			static_assert(static_cast<size_t>(PartShape::Turn::QuarterY) == 2);
			static_assert(static_cast<size_t>(PartShape::Turn::QuarterZ) == 3);
			return TURNS[static_cast<size_t>(turn)];
		}

		// Whether a turned shape changes this property: the part frame, its pivot
		// and its size. Everything else passes through as it is.
		bool TurnedProperty(const PartShape *shape, std::string_view name) {
			return shape != nullptr && shape->Rotation != PartShape::Turn::None &&
				   (name == "CFrame" || name == "PivotOffset" || name == "Size");
		}

		// The value of a `TurnedProperty` re-expressed in the turned mesh frame.
		engine::bake::RobloxValue
		TurnedValue(const PartShape &shape, std::string_view name, const engine::bake::RobloxValue &value) {
			engine::bake::RobloxValue out = value;
			const engine::core::CFrame &turn = ShapeRotation(shape.Rotation);
			if (value.Kind() == RobloxValueKind::CFrame && name == "CFrame") {
				out.Set(value.As<engine::core::CFrame>() * turn);
			} else if (value.Kind() == RobloxValueKind::CFrame && name == "PivotOffset") {
				out.Set(turn.Inverse() * value.As<engine::core::CFrame>());
			} else if (value.Kind() == RobloxValueKind::Vector3 && name == "Size") {
				const engine::core::Vector3 size = value.As<engine::core::Vector3>();
				if (shape.Rotation == PartShape::Turn::QuarterY) {
					out.Set(engine::core::Vector3{size.Z, size.Y, size.X});
				} else if (shape.Rotation == PartShape::Turn::QuarterZ) {
					out.Set(engine::core::Vector3{size.Y, size.X, size.Z});
				}
			}
			return out;
		}

		// Legacy surface joints. Roblox rebuilds them from part surfaces at run
		// time, and the parts they join are references that cannot cross.
		constexpr std::array<std::string_view, 9> LEGACY_JOINTS{
			"Snap",
			"Glue",
			"Rotate",
			"RotateP",
			"RotateV",
			"ManualWeld",
			"ManualGlue",
			"ManualSurfaceJointInstance",
			"VelocityMotor",
		};

		bool DroppedClass(const ClassTable &mappings, std::string_view className) {
			return !mappings.contains(std::string(className)) &&
				   std::find(LEGACY_JOINTS.begin(), LEGACY_JOINTS.end(), className) != LEGACY_JOINTS.end();
		}

		constexpr std::string_view DROPPED_JOINT_NOTE = "legacy surface joint, rebuilt by Roblox at run time";

		// Roblox bookkeeping with no content for this engine: identity, legacy
		// surface inputs, cached physics and mesh state. Skipped without a
		// report line, since nothing an author made is lost with them.
		bool BookkeepingProperty(std::string_view name) {
			static const std::unordered_set<std::string_view> NAMES{
				"ModelInPrimary",
				"ModelMeshCFrame",
				"ModelMeshData",
				"ModelMeshSize",
				"LODData",
				"PhysicsData",
				"PhysicalConfigData",
				"UniqueId",
				"HistoryId",
				"SourceAssetId",
				"ScriptGuid",
				"Capabilities",
				"DefinesCapabilities",
				"Sandboxed",
				"formFactorRaw",
				"FormFactor",
				"CollisionGroupId",
				"Velocity",
				"RotVelocity",
				"AssemblyLinearVelocity",
				"AssemblyAngularVelocity",
				"RootPriority",
				"NeedsPivotMigration",
				"AcquisitionMethod",
			};
			if (NAMES.contains(name)) {
				return true;
			}
			const auto endsWith = [name](std::string_view suffix) {
				return name.size() > suffix.size() && name.substr(name.size() - suffix.size()) == suffix;
			};
			return endsWith("SurfaceInput") || endsWith("ParamA") || endsWith("ParamB");
		}

		// Source properties the importer reads itself instead of copying.
		bool ConsumedProperty(std::string_view sourceClass, bool shaped, std::string_view name) {
			if (BookkeepingProperty(name)) {
				return true;
			}
			if (sourceClass == "Model" && (name == "WorldPivotData" || name == "PrimaryPart")) {
				return true;
			}
			// A block is a plain part, so a `Part`'s shape is always accounted for.
			if ((shaped || sourceClass == "Part") && name == "Shape") {
				return true;
			}
			return sourceClass == "Terrain" &&
				   (name == "SmoothGrid" || name == "PhysicsGrid" || name == "MaterialColors" ||
					name == "WaterColor" || name == "WaterTransparency");
		}

		ClassTable
		ResolveClassMappings(const RobloxClassMappings &mappings, std::vector<std::string> *notes = nullptr) {
			ClassTable resolved;
			std::unordered_set<uint32_t> insertable;
			for (const engine::ecs::ClassId id : InsertableClasses()) {
				insertable.insert(id.Index);
			}
			for (const auto &[source, target] : mappings) {
				const engine::ecs::ClassId id = engine::ecs::Classes::Find(engine::core::Name(target));
				if (source.empty() || !id.IsValid() || !insertable.contains(id.Index)) {
					if (notes != nullptr && !source.empty()) {
						notes->push_back(source + " has an invalid engine class mapping to " + target);
					}
					continue;
				}
				resolved.emplace(source, id);
			}
			return resolved;
		}

		struct ClassResolution {
			engine::ecs::ClassId Id;
			const BuiltinClassSubstitution *Substitution = nullptr;
		};

		// The engine class of the source's name, then the author's mapping, then a
		// built-in substitution. A native class that is not a part gives way to a
		// mapping or substitution that is one: Roblox's `Seat` is a part, and the
		// engine's is the place on a part somebody sits.
		ClassResolution ResolveClass(const ClassTable &mappings, std::string_view source) {
			const engine::ecs::ClassId basePart = engine::ecs::Classes::Find(engine::core::Name("BasePart"));
			const auto part = [&](engine::ecs::ClassId id) {
				return basePart.IsValid() && id.IsValid() && engine::ecs::Classes::IsA(id, basePart);
			};
			const engine::ecs::ClassId native =
				engine::ecs::Classes::Find(engine::core::Name(std::string(source)));
			const auto mapped = mappings.find(std::string(source));
			const BuiltinClassSubstitution *substitution = BuiltinSubstitution(source);
			const engine::ecs::ClassId target =
				substitution == nullptr
					? engine::ecs::ClassId{}
					: engine::ecs::Classes::Find(engine::core::Name(std::string(substitution->Target)));
			if (native.IsValid() &&
				(part(native) || !(mapped != mappings.end() ? part(mapped->second) : part(target)))) {
				return {native};
			}
			if (mapped != mappings.end()) {
				return {mapped->second};
			}
			if (substitution == nullptr) {
				return {FolderClass()};
			}
			return target.IsValid() ? ClassResolution{target, substitution} : ClassResolution{FolderClass()};
		}

		// Whether only a Folder can stand for a source class. A class with part
		// shapes is never asked: `Part` is native, and its wedges have a shape.
		bool UsesFolderFallback(const ClassTable &mappings, std::string_view source) {
			return !engine::ecs::Classes::Find(engine::core::Name(source)).IsValid() &&
				   !mappings.contains(std::string(source)) && BuiltinSubstitution(source) == nullptr &&
				   source != WEDGE_SHAPE.Report.Source && source != CORNER_WEDGE_SHAPE.Report.Source;
		}

		// A root of a class this engine lacks and with nothing inside: a
		// Roblox service shell such as `Selection` or `PhysicsService`. Only
		// services sit at a place's root, so importing it would add an empty
		// Folder and nothing an author made.
		bool EmptyUnknownRoot(const ClassTable &mappings, const engine::bake::RobloxInstance &root) {
			return root.Children.empty() && UsesFolderFallback(mappings, root.ClassName);
		}

		bool IsBasePart(engine::ecs::ClassId classId) {
			const engine::ecs::ClassId basePart = engine::ecs::Classes::Find(engine::core::Name("BasePart"));
			return basePart.IsValid() && classId.IsValid() && engine::ecs::Classes::IsA(classId, basePart);
		}

		std::string_view ImportedPropertyName(
			std::string_view sourceClass, engine::ecs::ClassId classId, std::string_view propertyName
		) {
			// Roblox's `Content`-typed spellings since release 645. A MeshPart's
			// texture is its Material's `ColorMap`; a Decal's, Texture's or
			// particle's is its own `Texture`.
			if (propertyName == "MeshContent") return "MeshId";
			// A Roblox bone's `CFrame` is where it rests.
			if (sourceClass == "Bone" && propertyName == "CFrame") return "RestCFrame";
			if (sourceClass == "MeshPart" &&
				(propertyName == "TextureID" || propertyName == "TextureContent"))
				return "ColorMap";
			if (propertyName == "TextureContent") return "Texture";
			if (propertyName == "ImageContent") return "Image";
			if (sourceClass != "Sky") {
				return propertyName;
			}
			const engine::ecs::ClassId skybox =
				engine::ecs::Classes::Find(engine::core::Name("SkyboxTextures"));
			if (classId != skybox) {
				return propertyName;
			}
			if (propertyName == "SkyboxFt") return "Front";
			if (propertyName == "SkyboxBk") return "Back";
			if (propertyName == "SkyboxLf") return "Left";
			if (propertyName == "SkyboxRt") return "Right";
			if (propertyName == "SkyboxUp") return "Up";
			return propertyName == "SkyboxDn" ? "Down" : propertyName;
		}

		std::string_view SurfaceAppearancePropertyName(std::string_view propertyName) {
			if (propertyName == "ColorMap" || propertyName == "ColorMapContent") return "ColorMap";
			if (propertyName == "NormalMapContent") return "NormalMap";
			if (propertyName == "RoughnessMapContent") return "RoughnessMap";
			if (propertyName == "MetalnessMapContent") return "MetalnessMap";
			return propertyName == "Color" ? "SurfaceColor" : propertyName;
		}

		// The class that holds an imported property of a `classId` instance: a
		// part's maps belong to the Material it wears.
		engine::ecs::ClassId ImportedPropertyOwner(engine::ecs::ClassId classId, std::string_view name) {
			return IsMaterialMap(name) && IsBasePart(classId) ? engine::scene::MaterialClass() : classId;
		}

		constexpr const char *SURFACE_APPEARANCE_NOTE =
			"maps go to a Material shared by every part with the same maps, colour and alpha to the part; "
			"material behaviour is approximated";

		// What happens to one property of one source class, worked out at the first
		// instance that has it. A place holds millions of properties and some
		// hundreds of different ones.
		struct PropertyPlan {
			// The Roblox name, and the engine property it is written to.
			std::string Source;
			std::string Target;
			// Null when the engine class has no such property.
			const engine::ecs::PropertyDescriptor *Descriptor = nullptr;
			// Read by the importer itself, so neither written nor reported.
			bool Consumed = false;
			// How often each kind of value was met, for the analysis.
			std::array<size_t, static_cast<size_t>(RobloxValueKind::Reference) + 1> Kinds{};

			// The rest is the import's.

			// Why this property is always skipped, and how often it was.
			const char *Refusal = nullptr;
			size_t Refused = 0;
			// The map it sets on the Material a part wears, instead of a property.
			engine::core::Name engine::scene::MaterialRef::*Map = nullptr;
			// Whether the part's shape turns the value.
			bool Turned = false;
			bool TextScaled = false;
			// What a number is multiplied by, where the two engines measure in
			// different units.
			double Scale = 1.0;
			bool CollisionGroup = false;
			// The last text written, the name it is, and whether the engine took
			// it. Neighbours in a place tend to share their materials and assets.
			std::string Text;
			engine::core::Name TextName;
			bool TextAccepted = false;
		};

		// `==` on the names of millions of properties, without the calls that an
		// unoptimised build makes of it.
		bool SameName(const std::string &left, const std::string &right) {
			return left.size() == right.size() && std::memcmp(left.data(), right.data(), left.size()) == 0;
		}

		// The plans of one source class made as one engine class.
		class PropertyPlans {
		  public:
			// The engine class, and the shape, that these plans are for.
			engine::ecs::ClassId Target;
			const PartShape *Shape = nullptr;
			// Whether they are for a SurfaceAppearance folded into its part.
			bool Surface = false;

			// The plan for the property called `name` at `position` in its
			// instance. Instances of a class list their properties in one order, so
			// the plan met there last time is tried before the table is.
			// @param make Fills a new plan whose `Source` is set.
			template <typename Make>
			PropertyPlan &At(size_t position, const std::string &name, const Make &make) {
				if (position < Order.size()) {
					PropertyPlan *const known = Order.data()[position];
					if (SameName(known->Source, name)) return *known;
				}
				PropertyPlan &plan = Named(name, make);
				if (position >= Order.size()) Order.resize(position + 1, &plan);
				Order[position] = &plan;
				return plan;
			}

			template <typename Make> PropertyPlan &Named(std::string_view name, const Make &make) {
				if (const auto found = ByName.find(name); found != ByName.end()) return *found->second;
				PropertyPlan &plan = Rows.emplace_back();
				plan.Source = name;
				make(plan);
				ByName.emplace(plan.Source, &plan);
				return plan;
			}

			[[nodiscard]] const std::deque<PropertyPlan> &All() const {
				return Rows;
			}

		  private:
			std::deque<PropertyPlan> Rows;
			std::unordered_map<std::string_view, PropertyPlan *> ByName;
			std::vector<PropertyPlan *> Order;
		};

		// The source classes whose instances the walk treats apart.
		enum class SourceRole : uint8_t {
			Plain,
			Script,
			LocalScript,
			ModuleScript,
			Model,
			AnimationController,
			KeyframeSequence,
			SurfaceAppearance,
			Terrain,
		};

		SourceRole RoleOf(std::string_view name) {
			constexpr std::array<std::pair<std::string_view, SourceRole>, 8> ROLES{{
				{"Script", SourceRole::Script},
				{"LocalScript", SourceRole::LocalScript},
				{"ModuleScript", SourceRole::ModuleScript},
				{"Model", SourceRole::Model},
				{"AnimationController", SourceRole::AnimationController},
				{"KeyframeSequence", SourceRole::KeyframeSequence},
				{"SurfaceAppearance", SourceRole::SurfaceAppearance},
				{"Terrain", SourceRole::Terrain},
			}};
			for (const auto &[known, role] : ROLES)
				if (known == name) return role;
			return SourceRole::Plain;
		}

		// A Roblox class as the importer sees it, worked out once per name. The
		// engine's class table is behind a lock, and a place names it once for
		// every instance.
		struct SourceClass {
			std::string_view Name;
			SourceRole Role = SourceRole::Plain;
			// Whether the author chose the engine class.
			bool Mapped = false;
			// A legacy joint, left out with everything inside it.
			bool Dropped = false;
			// Whether an instance's shape may make it a MeshPart.
			bool Shaped = false;
			// The class of an instance without such a shape, whether that is only
			// the Folder fallback, and whether an instance of it can be made.
			ClassResolution Resolution;
			bool Fallback = false;
			bool Creatable = true;
			// Instances met, for the analysis.
			size_t Instances = 0;
			std::deque<PropertyPlans> Plans;

			PropertyPlans &
			PlansFor(engine::ecs::ClassId target, const PartShape *shape, bool surface = false) {
				for (PropertyPlans &plans : Plans)
					if (plans.Target == target && plans.Shape == shape && plans.Surface == surface)
						return plans;
				PropertyPlans &plans = Plans.emplace_back();
				plans.Target = target;
				plans.Shape = shape;
				plans.Surface = surface;
				return plans;
			}
		};

		// A source node with its class and shape decided.
		struct ResolvedNode {
			SourceClass *Source = nullptr;
			// Null for a box, and for anything that is no part.
			const PartShape *Shape = nullptr;
			ClassResolution Resolution;
		};

		// Every source class of one analysis or import.
		class SourceClasses {
		  public:
			// What an instance with a shape other than a box becomes.
			const engine::ecs::ClassId MeshPart = engine::ecs::Classes::Find(engine::core::Name("MeshPart"));

			explicit SourceClasses(const ClassTable &mappings) : Mappings(mappings) {}

			SourceClass &Of(const std::string &name) {
				if (Last != nullptr && Last->Name == name) return *Last;
				auto found = Rows.find(name);
				if (found == Rows.end()) {
					found = Rows.try_emplace(name).first;
					SourceClass &row = found->second;
					row.Name = found->first;
					row.Role = RoleOf(name);
					row.Mapped = Mappings.contains(name);
					row.Dropped = DroppedClass(Mappings, name);
					row.Shaped = !row.Mapped && (name == "Part" || name == WEDGE_SHAPE.Report.Source ||
												 name == CORNER_WEDGE_SHAPE.Report.Source);
					row.Resolution = ResolveClass(Mappings, name);
					row.Fallback = UsesFolderFallback(Mappings, name);
					row.Creatable = !row.Resolution.Id.IsValid() ||
									engine::ecs::Classes::Describe(row.Resolution.Id).Creatable;
				}
				Last = &found->second;
				return *Last;
			}

			// The class of a node. A shape other than a box takes precedence over
			// the native class, unless the author mapped the source class.
			ResolvedNode Resolve(const engine::bake::RobloxInstance &node) {
				ResolvedNode out{&Of(node.ClassName), nullptr, {}};
				if (out.Source->Shaped) out.Shape = PartShapeOf(node, Hints);
				out.Resolution = out.Shape != nullptr && MeshPart.IsValid()
									 ? ClassResolution{MeshPart, &out.Shape->Report}
									 : out.Source->Resolution;
				return out;
			}

			[[nodiscard]] const std::unordered_map<std::string, SourceClass> &All() const {
				return Rows;
			}

		  private:
			const ClassTable &Mappings;
			std::unordered_map<std::string, SourceClass> Rows;
			SourceClass *Last = nullptr;
			ShapeHints Hints;
		};

		// The engine property spelled `name` on a class, or null.
		const engine::ecs::PropertyDescriptor *
		PropertyNamed(engine::ecs::ClassId owner, std::string_view name) {
			for (const engine::ecs::PropertyDescriptor &property :
				 engine::ecs::Classes::Describe(owner).Properties) {
				if (property.Spelling == name) return &property;
			}
			return nullptr;
		}

		// Counts for each reason a class was approximated. The reasons are static.
		using SubstitutionCounts = std::unordered_map<const BuiltinClassSubstitution *, size_t>;

		// Where a source node stands: the names from its root down, joined only
		// when somebody needs the text. Each step lives in the walk's own frame.
		struct NodePath {
			const NodePath *Parent = nullptr;
			std::string_view Name;

			[[nodiscard]] std::string Text() const {
				return Parent == nullptr ? std::string(Name) : Parent->Text() + '/' + std::string(Name);
			}
		};

		std::string ReplacementKey(std::string_view path, std::string_view property) {
			return std::string(path) + '\n' + std::string(property);
		}

		std::string ApplyAssetMappings(
			const ReplacementTable &replacements,
			const NodePath &path,
			std::string_view property,
			std::string text
		) {
			if (replacements.empty()) return text;
			const auto found = replacements.find(ReplacementKey(path.Text(), property));
			if (found == replacements.end()) {
				return text;
			}
			for (const auto &[source, local] : found->second) {
				if (source.empty() || local.empty()) {
					continue;
				}
				size_t at = 0;
				while ((at = text.find(source, at)) != std::string::npos) {
					text.replace(at, source.size(), local);
					at += local.size();
				}
			}
			return text;
		}

		// Writes a decoded value of a compatible kind to a property.
		//
		// The bytes go from the model to the store directly. A
		// `game::PropertyValue` holds every kind at once, close to a kilobyte, and
		// a place writes millions.
		// @param number Reused for the numbers, which need a conversion.
		// @return Null once written, otherwise why it was not.
		const char *WriteImportedValue(
			engine::ecs::Store &store,
			engine::ecs::Entity instance,
			PropertyPlan &plan,
			const engine::bake::RobloxValue &source,
			engine::game::PropertyValue &number
		) {
			using engine::ecs::PropertyType;
			constexpr const char *REJECTED = "engine property rejected value";
			constexpr const char *UNREPRESENTABLE = "source value cannot be represented";
			const engine::ecs::PropertyDescriptor &property = *plan.Descriptor;
			const auto write = [&](const auto &value) {
				return store.SetPropertyAuthored(instance, property, &value, sizeof(value)) ? nullptr
																							: REJECTED;
			};
			switch (property.Type) {
			case PropertyType::Bool:
				return write(source.As<bool>());
			case PropertyType::Int32:
			case PropertyType::Int64:
			case PropertyType::Float:
			case PropertyType::Double: {
				if (!(source.Kind() == RobloxValueKind::Integer
						  ? ReadImportedNumber(property.Type, source.As<int64_t>(), number)
						  : ReadImportedNumber(property.Type, source.As<double>(), number)))
					return UNREPRESENTABLE;
				if (property.Type == PropertyType::Int32) return write(number.Int32);
				if (property.Type == PropertyType::Int64) return write(number.Int64);
				return property.Type == PropertyType::Float ? write(number.Float) : write(number.Double);
			}
			case PropertyType::String:
				return write(source.As<std::string>());
			case PropertyType::Name:
			case PropertyType::Enum: {
				const std::string &text = source.As<std::string>();
				if (!plan.TextAccepted || plan.Text != text) {
					plan.Text = text;
					plan.TextName = engine::core::Name(text);
					plan.TextAccepted = property.Type != PropertyType::Enum ||
										engine::ecs::EnumTable::Has(property.EnumName, plan.TextName);
				}
				return plan.TextAccepted ? write(plan.TextName) : "engine enum does not contain value";
			}
			case PropertyType::Vector3:
				return write(source.As<engine::core::Vector3>());
			case PropertyType::Color3:
				return write(source.As<engine::core::Color3>());
			case PropertyType::CFrame:
				return write(source.As<engine::core::CFrame>());
			case PropertyType::Vector2:
				return write(source.As<engine::core::Vector2>());
			case PropertyType::UDim:
				return write(source.As<engine::core::UDim>());
			case PropertyType::UDim2:
				return write(source.As<engine::core::UDim2>());
			case PropertyType::Rect:
				return write(source.As<engine::core::Rect>());
			case PropertyType::NumberSequence: {
				engine::core::NumberSequence sequence;
				return ReadImportedSequence(source.As<engine::bake::RobloxNumberSequence>(), sequence)
						   ? write(sequence)
						   : UNREPRESENTABLE;
			}
			case PropertyType::ColorSequence: {
				engine::core::ColorSequence sequence;
				return ReadImportedSequence(source.As<engine::bake::RobloxColorSequence>(), sequence)
						   ? write(sequence)
						   : UNREPRESENTABLE;
			}
			case PropertyType::NumberRange:
				return write(source.As<engine::core::NumberRange>());
			case PropertyType::Reference:
			case PropertyType::Ray:
			case PropertyType::Opaque:
				break;
			}
			return UNREPRESENTABLE;
		}

		// A decoded value as an attribute, by the kind the file stored.
		bool ToAttribute(const engine::bake::RobloxValue &source, engine::ecs::AttributeValue &out) {
			using engine::ecs::PropertyType;
			switch (source.Kind()) {
			case RobloxValueKind::Bool:
				out.Type = PropertyType::Bool;
				out.Bool = source.As<bool>();
				return true;
			case RobloxValueKind::Integer:
				out.Type = PropertyType::Int64;
				out.Int64 = source.As<int64_t>();
				return true;
			case RobloxValueKind::Number:
				out.Type = PropertyType::Double;
				out.Double = source.As<double>();
				return std::isfinite(out.Double);
			case RobloxValueKind::Text:
				out.Type = PropertyType::String;
				out.String = source.As<std::string>();
				return true;
			case RobloxValueKind::Vector3:
				out.Type = PropertyType::Vector3;
				out.Vector3 = source.As<engine::core::Vector3>();
				return true;
			case RobloxValueKind::Vector2:
				out.Type = PropertyType::Vector2;
				out.Vector2 = source.As<engine::core::Vector2>();
				return true;
			case RobloxValueKind::Color3:
				out.Type = PropertyType::Color3;
				out.Color3 = source.As<engine::core::Color3>();
				return true;
			case RobloxValueKind::CFrame:
				out.Type = PropertyType::CFrame;
				out.CFrame = source.As<engine::core::CFrame>();
				return true;
			case RobloxValueKind::UDim:
				out.Type = PropertyType::UDim;
				out.UDim = source.As<engine::core::UDim>();
				return true;
			case RobloxValueKind::UDim2:
				out.Type = PropertyType::UDim2;
				out.UDim2 = source.As<engine::core::UDim2>();
				return true;
			case RobloxValueKind::Rect:
				out.Type = PropertyType::Rect;
				out.Rect = source.As<engine::core::Rect>();
				return true;
			case RobloxValueKind::NumberRange:
				out.Type = PropertyType::NumberRange;
				out.NumberRange = source.As<engine::core::NumberRange>();
				return true;
			case RobloxValueKind::NumberSequence:
				out.Type = PropertyType::NumberSequence;
				return ReadImportedSequence(
					source.As<engine::bake::RobloxNumberSequence>(), out.NumberSequence
				);
			case RobloxValueKind::ColorSequence:
				out.Type = PropertyType::ColorSequence;
				return ReadImportedSequence(
					source.As<engine::bake::RobloxColorSequence>(), out.ColorSequence
				);
			case RobloxValueKind::Reference:
				// An attribute cannot hold an instance in Roblox either.
				return false;
			}
			return false;
		}

		// Lets a set of strings be searched with a string_view, without
		// building a string for the lookup.
		struct TransparentHash {
			using is_transparent = void;
			size_t operator()(std::string_view text) const {
				return std::hash<std::string_view>{}(text);
			}
		};

		// The meshes of a `RobloxImportOptions::RobloxAssets` folder, each file
		// read once, and the one EditableMesh each is drawn from, shared by every
		// part naming it.
		struct AssetLibrary {
			std::filesystem::path Folder;
			// Each `<id>.physics` file's bytes, to the id in its name.
			std::unordered_map<std::string, uint64_t> ByPhysics;
			// Each file read so far, by name; empty when it could not be read.
			std::unordered_map<std::string, std::optional<engine::bake::RobloxMesh>> Files;
			// The shared EditableMesh or EditableImage for each asset, by key.
			std::unordered_map<std::string, engine::core::Name> Shared;
			// The shared images with next to no see-through texel, by name id.
			std::unordered_set<uint32_t> Solid;
			// The Folders the shared meshes and images live in, made on first use.
			engine::ecs::Entity Container = engine::ecs::NULL_ENTITY;
			engine::ecs::Entity Images = engine::ecs::NULL_ENTITY;
			// Why parts kept their fallback, by reason, for one note each.
			std::map<std::string, size_t> Unions;
			std::map<std::string, size_t> Parts;
			std::map<std::string, size_t> Textures;
		};

		// The numeric asset id in a content string: `rbxassetid://N`, a URL
		// with `?id=N` or `&id=N`, or a bare number. Trailing text after the
		// digits, such as a space Roblox Studio kept, is ignored.
		std::optional<uint64_t> RobloxAssetId(std::string_view content) {
			const auto number = [](std::string_view digits) -> std::optional<uint64_t> {
				uint64_t value = 0;
				size_t used = 0;
				while (used < digits.size() && std::isdigit(static_cast<unsigned char>(digits[used])) &&
					   used < 19) {
					value = value * 10 + static_cast<uint64_t>(digits[used] - '0');
					++used;
				}
				if (used == 0) return std::nullopt;
				return value;
			};
			// A generated thumbnail (an avatar headshot, say) names a user or
			// place, not an asset.
			if (content.starts_with("rbxthumb://")) return std::nullopt;
			constexpr std::string_view scheme = "rbxassetid://";
			if (content.starts_with(scheme)) return number(content.substr(scheme.size()));
			for (const std::string_view key : {std::string_view("?id="), std::string_view("&id=")}) {
				const size_t at = content.find(key);
				if (at != std::string_view::npos) return number(content.substr(at + key.size()));
			}
			if (!content.empty() && std::all_of(content.begin(), content.end(), [](char c) {
					return std::isdigit(static_cast<unsigned char>(c));
				}))
				return number(content);
			return std::nullopt;
		}

		constexpr std::string_view BUILTIN_SCHEME = "rbxasset://";

		// The file a Roblox image has in the assets folder, without its
		// extension: the id of an uploaded one, or the path of one that Roblox
		// itself installs, such as `textures/particles/smoke_main`.
		std::optional<std::string> RobloxImageFile(std::string_view content) {
			if (!content.starts_with(BUILTIN_SCHEME)) {
				const std::optional<uint64_t> id = RobloxAssetId(content);
				return id ? std::optional(std::to_string(*id)) : std::nullopt;
			}
			content.remove_prefix(BUILTIN_SCHEME.size());
			// Only ever a path inside the folder.
			if (content.find("..") != std::string_view::npos || content.starts_with('/')) return std::nullopt;
			if (const size_t dot = content.rfind('.'); dot != std::string_view::npos)
				content = content.substr(0, dot);
			return content.empty() ? std::nullopt : std::optional(std::string(content));
		}

		constexpr std::array<const char *, 2> IMAGE_EXTENSIONS{".png", ".jpg"};

		// Notes every image address in a script, for `ImportScriptImages`.
		void CollectScriptImages(std::string_view source, std::set<std::string> &out) {
			for (const std::string_view scheme : {std::string_view("rbxassetid://"), BUILTIN_SCHEME}) {
				for (size_t at = source.find(scheme); at != std::string_view::npos;
					 at = source.find(scheme, at + scheme.size())) {
					size_t end = at + scheme.size();
					while (end < source.size() &&
						   (std::isalnum(static_cast<unsigned char>(source[end])) ||
							std::string_view("/._-@").find(source[end]) != std::string_view::npos))
						++end;
					if (auto file = RobloxImageFile(source.substr(at, end - at)))
						out.insert(std::move(*file));
				}
			}
		}

		// Reads every `<id>.physics` in the folder. A missing folder is a note,
		// and every part then keeps its fallback.
		AssetLibrary LoadAssetLibrary(const std::filesystem::path &folder, std::vector<std::string> &notes) {
			AssetLibrary library;
			library.Folder = folder;
			std::error_code ec;
			if (!std::filesystem::is_directory(folder, ec)) {
				notes.push_back("Roblox assets folder does not exist: " + folder.string());
				return library;
			}
			for (const auto &entry : std::filesystem::directory_iterator(folder, ec)) {
				if (entry.path().extension() != ".physics") continue;
				const auto id = RobloxAssetId(entry.path().stem().string());
				std::vector<std::byte> bytes;
				std::string failure;
				if (!id || !ReadBytes(entry.path(), bytes, failure) || bytes.empty()) continue;
				library.ByPhysics.emplace(
					std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()), *id
				);
			}
			return library;
		}

		struct BuildState {
			engine::ecs::Store &Store;
			const ReplacementTable &Replacements;
			SourceClasses &Classes;
			RobloxImportResult &Report;
			const RobloxImportOptions &Options;
			WorkMeter &Meter;
			std::unordered_set<std::string> SourceKeys{};
			ClassCounts FolderFallbackClasses{};
			// Values skipped for what they hold, or for a whole instance. A
			// property its class cannot hold is counted in its plan.
			std::map<SkipKey, size_t> SkippedProperties{};
			std::map<SubstitutionKey, size_t> Substitutions{};
			// Classes approximated and SurfaceAppearances folded into their part.
			SubstitutionCounts Approximated{};
			size_t FoldedSurfaces = 0;
			std::string Error{};
			// Converts one number at a time.
			engine::game::PropertyValue Number{};
			// The entity each source node became, null for one that became none,
			// by its place in a preorder walk of the file, which is how references
			// name their target. `Reached` is the place of the walk's next node.
			std::vector<engine::ecs::Entity> Built{};
			size_t Reached = 0;

			// The entity a reference names, or null.
			[[nodiscard]] engine::ecs::Entity EntityAt(uint32_t preorder) const {
				return preorder < Built.size() ? Built[preorder] : engine::ecs::NULL_ENTITY;
			}

			// The nodes that need another look once every instance exists, in the
			// walk's order.
			using BuiltNode = std::pair<const engine::bake::RobloxInstance *, engine::ecs::Entity>;
			std::vector<BuiltNode> Models{};
			std::vector<BuiltNode> Controllers{};
			std::vector<BuiltNode> Sequences{};
			// A reference property waits until every instance exists, because
			// its target may come later in the tree.
			struct PendingReference {
				engine::ecs::Entity Instance;
				const PropertyPlan *Plan = nullptr;
				std::string_view ClassName;
				uint32_t Preorder = 0;
			};
			std::vector<PendingReference> PendingReferences{};
			// Set when the import was given a Roblox assets folder.
			AssetLibrary *Assets = nullptr;
			// One Material per distinct set of maps, by the maps' name ids, in
			// the `PartMaterials` folder. `MaterialNames` is the last suffix
			// given to each name, so finding a free one is not a search.
			std::map<std::array<uint32_t, 8>, engine::ecs::Entity> Materials{};
			std::unordered_map<std::string, size_t> MaterialNames{};
			engine::ecs::Entity MaterialFolder = engine::ecs::NULL_ENTITY;
			// The image files that script sources name.
			std::set<std::string> ScriptImages{};
			// Parts whose mesh names bones, with its path, until the rigs are bound.
			std::vector<std::pair<engine::ecs::Entity, std::string>> SkinnedParts{};
		};

		void RecordSkip(
			BuildState &state,
			std::string_view className,
			std::string_view propertyName,
			std::string_view reason
		) {
			state.SkippedProperties[{
				std::string(className), std::string(propertyName), std::string(reason)
			}]++;
		}

		// The field a Material map property writes, or null.
		engine::core::Name engine::scene::MaterialRef::*MapField(std::string_view name) {
			using engine::scene::MaterialRef;
			if (name == "ColorMap") return &MaterialRef::ColourMap;
			if (name == "NormalMap") return &MaterialRef::NormalMap;
			if (name == "RoughnessMap") return &MaterialRef::RoughnessMap;
			if (name == "MetalnessMap") return &MaterialRef::MetalnessMap;
			if (name == "OcclusionMap") return &MaterialRef::OcclusionMap;
			if (name == "HeightMap") return &MaterialRef::HeightMap;
			if (name == "EmissiveMap") return &MaterialRef::EmissiveMap;
			return name == "PackedPbrMap" ? &MaterialRef::PackedPbrMap : nullptr;
		}

		// Aims a new plan at an engine property of `target`, or at the map a part
		// will wear.
		void AimPlan(PropertyPlan &plan, engine::ecs::ClassId target, std::string_view name) {
			plan.Target = name;
			if (IsBasePart(target)) plan.Map = MapField(name);
			if (plan.Map != nullptr) return;
			plan.Descriptor = PropertyNamed(target, name);
			if (plan.Descriptor == nullptr) plan.Refusal = "no matching engine property";
			plan.CollisionGroup = plan.Descriptor != nullptr && name == "CollisionGroup";
		}

		// The import's plan for a property of a source node.
		void PlanImport(
			PropertyPlan &plan,
			std::string_view sourceClass,
			engine::ecs::ClassId target,
			const PartShape *shape
		) {
			const std::string_view name = plan.Source;
			if (ConsumedProperty(sourceClass, shape != nullptr, name)) {
				plan.Consumed = true;
				return;
			}
			AimPlan(plan, target, ImportedPropertyName(sourceClass, target, name));
			plan.Turned = TurnedProperty(shape, name);
			plan.TextScaled = name == "TextScaled";
			// Roblox gives it in pixels and the engine in metres. This is a pixel's
			// width from some twenty metres away.
			if (sourceClass == "LineHandleAdornment" && name == "Thickness") plan.Scale = 0.02;
			// The sun of a new Roblox place is 3, and that of a new world here 0.44.
			if (sourceClass == "Lighting" && name == "Brightness") plan.Scale = 0.44 / 3.0;
		}

		// The import's plan for a property of a SurfaceAppearance inside a part.
		void PlanSurfaceImport(PropertyPlan &plan, engine::ecs::ClassId target) {
			// Roblox lights a surface only where its EmissiveMaskContent image
			// allows and writes a strength of 1 on every one; the engine has no
			// mask and would glow the whole surface.
			if (plan.Source == "EmissiveStrength" || plan.Source == "EmissiveTint")
				plan.Refusal = "Roblox applies it only through an emissive mask, which the engine lacks";
			else
				AimPlan(plan, target, SurfaceAppearancePropertyName(plan.Source));
		}

		// The instance being filled, for the properties that go to it.
		struct Filling {
			// The source class the report names.
			std::string_view ClassName;
			const NodePath &Path;
			engine::ecs::Entity Instance;
			// The maps it will wear if it is a part. They wait until its children
			// are read, since a SurfaceAppearance child adds to them.
			engine::scene::MaterialRef &Maps;
		};

		void ApplyDescribedProperty(
			BuildState &state, const Filling &to, PropertyPlan &plan, const engine::bake::RobloxValue &value
		) {
			if (plan.CollisionGroup && value.Kind() == RobloxValueKind::Text) {
				// Roblox stores the group name on each part. The computed engine
				// property rightly refuses unknown names, so declare the imported
				// name before asking that property to apply it. A name the plan
				// already wrote was declared then.
				const std::string &group = value.As<std::string>();
				if (!(plan.TextAccepted && plan.Text == group) &&
					(group.empty() || engine::scene::RegisterCollisionGroup(state.Store, group) !=
										  engine::scene::CollisionGroupStatus::Ok)) {
					RecordSkip(state, to.ClassName, plan.Source, "collision group is empty or unavailable");
					return;
				}
			}
			if (!Compatible(plan.Descriptor->Type, value.Kind())) {
				RecordSkip(state, to.ClassName, plan.Source, "source value type is incompatible");
				return;
			}
			if (value.Kind() == RobloxValueKind::Reference) {
				state.PendingReferences.push_back(
					{to.Instance, &plan, to.ClassName, value.As<engine::bake::RobloxReference>().Preorder}
				);
				return;
			}
			if (const char *refused =
					WriteImportedValue(state.Store, to.Instance, plan, value, state.Number)) {
				RecordSkip(state, to.ClassName, plan.Source, refused);
				return;
			}
			state.Report.Properties++;
		}

		// Applies a source value to the imported instance, or to the maps it will
		// wear.
		void ApplyProperty(
			BuildState &state, const Filling &to, PropertyPlan &plan, const engine::bake::RobloxValue &value
		) {
			if (plan.Refusal != nullptr) {
				plan.Refused++;
				return;
			}
			const bool text = value.Kind() == RobloxValueKind::Text;
			if (plan.Map != nullptr) {
				if (!text) {
					RecordSkip(state, to.ClassName, plan.Source, "source value type is incompatible");
					return;
				}
				to.Maps.*plan.Map = engine::core::Name(
					ApplyAssetMappings(state.Replacements, to.Path, plan.Source, value.As<std::string>())
				);
				state.Report.Properties++;
				return;
			}
			if (text && !state.Replacements.empty()) {
				engine::bake::RobloxValue mapped;
				mapped.Set(
					ApplyAssetMappings(state.Replacements, to.Path, plan.Source, value.As<std::string>())
				);
				ApplyDescribedProperty(state, to, plan, mapped);
				return;
			}
			if (plan.Scale != 1.0 && value.Kind() == RobloxValueKind::Number) {
				engine::bake::RobloxValue scaled;
				scaled.Set(value.As<double>() * plan.Scale);
				ApplyDescribedProperty(state, to, plan, scaled);
				return;
			}
			ApplyDescribedProperty(state, to, plan, value);
		}

		bool HasMaps(const engine::scene::MaterialRef &maps) {
			return maps.ColourMap.IsValid() || maps.NormalMap.IsValid() || maps.RoughnessMap.IsValid() ||
				   maps.MetalnessMap.IsValid() || maps.OcclusionMap.IsValid() || maps.HeightMap.IsValid() ||
				   maps.EmissiveMap.IsValid() || maps.PackedPbrMap.IsValid();
		}

		std::string UniqueSourceKey(BuildState &state, const std::string &path) {
			if (state.SourceKeys.insert(path).second) {
				return path;
			}
			for (size_t suffix = 2; suffix < 1'000'000; suffix++) {
				const std::string candidate = path + " (" + std::to_string(suffix) + ")";
				if (state.SourceKeys.insert(candidate).second) {
					return candidate;
				}
			}
			return {};
		}

		bool StageSource(engine::ecs::Store &store, std::string_view key, std::string source) {
			auto *cache = store.ResourceMutable<engine::script::SourceCache>();
			if (cache == nullptr) {
				store.SetResource(engine::script::SourceCache{});
				cache = store.ResourceMutable<engine::script::SourceCache>();
			}
			if (cache == nullptr) {
				return false;
			}
			cache->Set(engine::core::Name(std::string(key)), std::move(source));
			return true;
		}

		// The place of a node the importer made up, which no reference can name.
		constexpr size_t NO_PLACE = std::numeric_limits<size_t>::max();

		// Builds `node` and everything inside it, except a parent for it.
		// @param place Where the node is in the file's preorder, or `NO_PLACE`.
		// @param reuse An instance that takes the node's properties, if any.
		// @return Null when the world refused it or the import was stopped, and
		//         `state.Error` says which.
		engine::ecs::Entity BuildRobloxInstance(
			BuildState &state,
			const engine::bake::RobloxInstance &node,
			const NodePath &path,
			const ResolvedNode &resolved,
			size_t place,
			engine::ecs::Entity reuse = engine::ecs::NULL_ENTITY
		);

		const engine::bake::RobloxValue *PropertyValueOf(
			const engine::bake::RobloxInstance &node, std::string_view name, RobloxValueKind kind
		) {
			for (const engine::bake::RobloxProperty &property : node.Properties) {
				if (property.Name == name && property.Value.Kind() == kind) {
					return &property.Value;
				}
			}
			return nullptr;
		}

		// Writes one engine property by name, as a document would.
		bool SetEngineProperty(
			engine::ecs::Store &store,
			engine::ecs::Entity instance,
			std::string_view name,
			const engine::game::PropertyValue &value
		) {
			const auto *descriptor = PropertyNamed(store.ClassOf(instance), name);
			return descriptor != nullptr && engine::game::WriteProperty(store, instance, *descriptor, value);
		}

		// Points an imported part at the one Material holding its maps, made the
		// first time a part needs that set and named after that part.
		bool WearSharedMaterial(
			BuildState &state,
			engine::ecs::Entity part,
			const engine::scene::MaterialRef &maps,
			const std::string &name
		) {
			const std::array<uint32_t, 8> key{
				maps.ColourMap.Id(),
				maps.NormalMap.Id(),
				maps.RoughnessMap.Id(),
				maps.MetalnessMap.Id(),
				maps.OcclusionMap.Id(),
				maps.HeightMap.Id(),
				maps.EmissiveMap.Id(),
				maps.PackedPbrMap.Id()
			};
			engine::ecs::Entity &material = state.Materials[key];
			if (material == engine::ecs::NULL_ENTITY) {
				if (state.MaterialFolder == engine::ecs::NULL_ENTITY)
					state.MaterialFolder = EnsurePartMaterialsFolder(state.Store).Folder;
				size_t &suffix = state.MaterialNames[name];
				std::string unique;
				do
					unique = suffix++ == 0 ? name : name + " " + std::to_string(suffix);
				while (state.Store.FindFirstChild(state.MaterialFolder, unique) != engine::ecs::NULL_ENTITY);
				material = state.Store.CreateInstance(engine::scene::MaterialClass(), unique);
				if (material == engine::ecs::NULL_ENTITY) return false;
				state.Store.Set(material, maps);
				state.Store.SetParent(material, state.MaterialFolder);
				state.Report.Materials++;
			}
			engine::game::PropertyValue worn;
			worn.Type = PropertyType::Reference;
			worn.Reference = material;
			if (!SetEngineProperty(state.Store, part, "MaterialInstance", worn)) return false;
			state.Report.MaterialParts++;
			return true;
		}

		// Pixels per side of one material's block in the terrain palette. Wide
		// enough that the smaller mip levels a distant surface samples still
		// hold one material each rather than a blend of two neighbours.
		constexpr uint32_t PALETTE_BLOCK = 16;
		constexpr uint32_t PALETTE_MATERIALS = 32;
		// One terrain surface as a MeshPart drawing the EditableMesh under it,
		// textured by the terrain's palette image. Vertices are relative to the
		// part's centre, and each one's UV is the centre of its material's block
		// in the palette. The ground collides as its mesh, which the engine cuts
		// into cells at run time (`scene::SyncSplitCollision`); the water
		// collides with nothing.
		bool BuildTerrainSurface(
			BuildState &state,
			const RobloxTerrainSurface &surface,
			std::string_view name,
			const std::string &path,
			engine::ecs::Entity model,
			engine::ecs::Entity palette,
			bool water,
			double waterTransparency
		) {
			if (surface.Indices.empty()) return true;
			const engine::core::Vector3 centre = (surface.Minimum + surface.Maximum) * 0.5f;
			engine::scene::EditableMeshGeometry geometry;
			geometry.Positions.reserve(surface.Positions.size());
			for (const auto &position : surface.Positions)
				geometry.Positions.push_back(position - centre);
			geometry.Normals = surface.Normals;
			geometry.UVs.reserve(surface.Materials.size());
			for (const uint8_t material : surface.Materials) {
				const uint32_t slot = std::min<uint32_t>(material, PALETTE_MATERIALS - 1);
				geometry.UVs.push_back({(static_cast<float>(slot) + 0.5f) / PALETTE_MATERIALS, 0.5f});
			}
			geometry.Colours.assign(surface.Positions.size(), engine::core::Color3{1.0f, 1.0f, 1.0f});
			geometry.Alphas.assign(surface.Positions.size(), 0.0f); // opaque
			geometry.Indices = surface.Indices;

			engine::bake::RobloxInstance part;
			part.ClassName = "MeshPart";
			part.Name = std::string(name);
			const auto add = [&part](std::string property, auto value) {
				engine::bake::RobloxProperty entry;
				entry.Name = std::move(property);
				entry.Value.Set(std::move(value));
				part.Properties.push_back(std::move(entry));
			};
			// Flat faces have no thickness on one axis; a part needs some.
			const engine::core::Vector3 extent = surface.Maximum - surface.Minimum;
			add("Size",
				engine::core::Vector3{
					std::max(extent.X, 0.05f), std::max(extent.Y, 0.05f), std::max(extent.Z, 0.05f)
				});
			add("CFrame", engine::core::CFrame(centre));
			add("Anchored", true);
			add("Color", engine::core::Color3{1.0f, 1.0f, 1.0f});
			if (water) {
				add("Transparency", waterTransparency);
				add("CanCollide", false);
				add("CastShadow", false);
			}
			const std::string partPath = path + "/" + std::string(name);
			const engine::ecs::Entity built =
				BuildRobloxInstance(state, part, {nullptr, partPath}, state.Classes.Resolve(part), NO_PLACE);
			if (built == engine::ecs::NULL_ENTITY) return false;
			state.Store.SetParent(built, model);

			const engine::ecs::Entity mesh =
				state.Store.CreateInstance(engine::scene::EditableMeshClass(), std::string(name) + "Mesh");
			if (mesh == engine::ecs::NULL_ENTITY) return false;
			state.Store.SetParent(mesh, built);
			const auto committed = engine::scene::ReplaceEditableMesh(state.Store, mesh, std::move(geometry));
			if (committed != engine::scene::EditableMeshCommit::Applied) {
				state.Report.Notes.push_back(partPath + ": terrain mesh was refused");
				return false;
			}
			engine::game::PropertyValue content;
			content.Type = engine::ecs::PropertyType::Name;
			content.Name = engine::scene::EditableMeshContentName(state.Store, mesh);
			engine::game::PropertyValue shape;
			shape.Type = engine::ecs::PropertyType::Enum;
			shape.Name = engine::core::Name("Mesh");
			engine::scene::MaterialRef maps;
			maps.ColourMap = engine::scene::EditableImageContentName(state.Store, palette);
			// Water names no collision geometry: a default hull over its surface
			// would cost points squared for a part that collides with nothing.
			if (!SetEngineProperty(state.Store, built, "MeshId", content) ||
				!WearSharedMaterial(state, built, maps, "TerrainPalette") ||
				(!water && (!SetEngineProperty(state.Store, built, "CollisionShape", shape) ||
							!SetEngineProperty(state.Store, built, "CollisionGeometry", content)))) {
				state.Report.Notes.push_back(partPath + ": terrain mesh could not be attached to its part");
				return false;
			}
			(water ? state.Report.TerrainWaterTriangles : state.Report.TerrainTriangles) +=
				surface.Indices.size() / 3;
			return true;
		}

		// A Folder under ReplicatedStorage for shared imported content, made
		// once and kept in `slot`, so a Play client receives it with the parts.
		engine::ecs::Entity ImportedFolder(BuildState &state, engine::ecs::Entity &slot, const char *name) {
			if (slot != engine::ecs::NULL_ENTITY) return slot;
			slot = state.Store.CreateInstance(FolderClass(), name);
			const engine::ecs::Entity storage = state.Store.FindFirstRoot("ReplicatedStorage");
			if (slot != engine::ecs::NULL_ENTITY && storage != engine::ecs::NULL_ENTITY)
				state.Store.SetParent(slot, storage);
			return slot;
		}

		// A mesh file from the assets folder, decoded once: `<id>.rbxm` is a
		// union's PartOperationAsset, `<id>.mesh` a part's mesh. Null when it
		// is missing or unreadable; `reasons` counts why, once per part.
		const engine::bake::RobloxMesh *LoadAssetMesh(
			AssetLibrary &library, const std::string &file, std::map<std::string, size_t> &reasons
		) {
			auto cached = library.Files.find(file);
			if (cached != library.Files.end()) {
				if (!cached->second) reasons[file + " could not be read (see above)"]++;
				return cached->second ? &*cached->second : nullptr;
			}
			std::optional<engine::bake::RobloxMesh> mesh;
			std::vector<std::byte> bytes;
			std::string failure;
			engine::bake::RobloxMesh decoded;
			if (!ReadBytes(library.Folder / file, bytes, failure)) {
				reasons["its asset is not in the folder (" + file + ")"]++;
			} else if (file.ends_with(".mesh")) {
				if (engine::bake::ReadRobloxMesh(bytes, decoded, failure))
					mesh = std::move(decoded);
				else
					reasons[file + ": " + failure]++;
			} else {
				engine::bake::RobloxModel asset;
				std::string_view meshData;
				if (!engine::bake::ReadRobloxFile(bytes, asset, failure) || asset.Roots.empty())
					reasons[file + " is not a readable model: " + failure]++;
				else if ((meshData = TextProperty(asset.Roots.front(), "MeshData")).empty())
					reasons[file + " has no MeshData"]++;
				else if (!engine::bake::ReadRobloxUnionMesh(
							 std::as_bytes(std::span(meshData.data(), meshData.size())), decoded, failure
						 ))
					reasons[file + ": " + failure]++;
				else
					mesh = std::move(decoded);
			}
			cached = library.Files.emplace(file, std::move(mesh)).first;
			return cached->second ? &*cached->second : nullptr;
		}

		// The content name of the shared EditableMesh for `mesh`, made on
		// first use in an `ImportedMeshes` Folder under ReplicatedStorage, so a
		// Play client receives it with the parts. `white` replaces the vertex
		// colours with white, for a union drawn in its part colour.
		engine::core::Name SharedMesh(
			BuildState &state,
			const std::string &key,
			const engine::bake::RobloxMesh &mesh,
			bool white,
			const std::function<void(engine::scene::EditableMeshGeometry &)> &skin = {}
		) {
			AssetLibrary &library = *state.Assets;
			const std::string fullKey = key + (white ? " white" : "");
			if (const auto found = library.Shared.find(fullKey); found != library.Shared.end())
				return found->second;
			const engine::ecs::Entity container = ImportedFolder(state, library.Container, "ImportedMeshes");
			engine::scene::EditableMeshGeometry geometry;
			geometry.Positions = mesh.Positions;
			geometry.Normals = mesh.Normals;
			geometry.UVs = mesh.UVs;
			// A Roblox mesh stores each vertex's opacity; an EditableMesh holds
			// transparency, 0 for opaque.
			if (white) {
				geometry.Colours.assign(mesh.Positions.size(), engine::core::Color3{1.0f, 1.0f, 1.0f});
				geometry.Alphas.assign(mesh.Positions.size(), 0.0f);
			} else {
				geometry.Colours = mesh.Colours;
				geometry.Alphas.reserve(mesh.Alphas.size());
				for (const float opacity : mesh.Alphas)
					geometry.Alphas.push_back(1.0f - opacity);
			}
			geometry.Indices = mesh.Indices;
			if (skin) skin(geometry);
			const engine::ecs::Entity editable =
				state.Store.CreateInstance(engine::scene::EditableMeshClass(), fullKey);
			engine::core::Name name;
			if (editable != engine::ecs::NULL_ENTITY) {
				state.Store.SetParent(editable, container);
				if (engine::scene::ReplaceEditableMesh(state.Store, editable, std::move(geometry)) ==
					engine::scene::EditableMeshCommit::Applied)
					name = engine::scene::EditableMeshContentName(state.Store, editable);
				else
					state.Report.Notes.push_back(fullKey + ": the engine refused the mesh");
			}
			library.Shared.emplace(fullKey, name);
			return name;
		}

		// The most vertices a loose part's mesh may have to collide as its hull.
		// Physics prices a hull at its vertex count squared and refuses one
		// that cannot fit half a tick's work (`physics/WorkBudget.cpp`), which
		// faults the world, so a bigger mesh keeps the part's box collision.
		constexpr size_t MAXIMUM_HULL_POINTS = 2048;

		// Sets how an imported mesh part collides: an anchored part as its
		// mesh, which costs no hull, a loose one as the mesh's hull when that is
		// small enough, and otherwise as its box. False when a property was
		// refused.
		bool SetMeshCollision(
			BuildState &state,
			engine::ecs::Entity part,
			const engine::game::PropertyValue &content,
			const engine::bake::RobloxMesh &mesh,
			bool anchored
		) {
			if (!anchored && mesh.Positions.size() > MAXIMUM_HULL_POINTS) {
				state.Report.BoxCollisions++;
				return true;
			}
			engine::game::PropertyValue shape;
			shape.Type = engine::ecs::PropertyType::Enum;
			shape.Name = engine::core::Name(anchored ? "Mesh" : "Hull");
			return SetEngineProperty(state.Store, part, "CollisionShape", shape) &&
				   SetEngineProperty(state.Store, part, "CollisionGeometry", content);
		}

		// The baked mesh for a UnionOperation, found by its AssetId or by its
		// PhysicalConfigData matching a `.physics` file, with its asset id.
		// Null when there is none; the reason it stayed a box is counted.
		const engine::bake::RobloxMesh *
		UnionMeshFor(BuildState &state, const engine::bake::RobloxInstance &node, uint64_t &assetId) {
			if (state.Assets == nullptr || node.ClassName != "UnionOperation") return nullptr;
			AssetLibrary &library = *state.Assets;
			// `Content` is the spelling Roblox writes since release 645.
			std::optional<uint64_t> id = RobloxAssetId(TextProperty(node, "AssetId"));
			if (!id) id = RobloxAssetId(TextProperty(node, "Content"));
			if (!id) {
				const auto found =
					library.ByPhysics.find(std::string(TextProperty(node, "PhysicalConfigData")));
				if (found != library.ByPhysics.end()) id = found->second;
			}
			if (!id) {
				library.Unions["no AssetId, and no .physics file matches its PhysicalConfigData"]++;
				return nullptr;
			}
			assetId = *id;
			return LoadAssetMesh(library, std::to_string(*id) + ".rbxm", library.Unions);
		}

		// Draws an imported union with its baked mesh, shared with every union
		// of the same asset. The part fits the mesh to its Size the way Roblox
		// scales a union by `Size / InitialSize`. With `UsePartColor` off Roblox
		// draws the children's colours baked into the vertices, so the part's
		// own colour is set to white, which the renderer multiplies by; with it
		// on the vertices are white and the part colour shows. Collision follows
		// `SetMeshCollision`.
		bool BuildUnionMesh(
			BuildState &state,
			const engine::bake::RobloxInstance &node,
			const std::string &path,
			engine::ecs::Entity part,
			const engine::bake::RobloxMesh &union_,
			uint64_t assetId
		) {
			bool usePartColour = false;
			bool anchored = false;
			for (const engine::bake::RobloxProperty &property : node.Properties) {
				if (property.Value.Kind() != RobloxValueKind::Bool) continue;
				if (property.Name == "UsePartColor") usePartColour = property.Value.As<bool>();
				if (property.Name == "Anchored") anchored = property.Value.As<bool>();
			}
			engine::game::PropertyValue content;
			content.Type = engine::ecs::PropertyType::Name;
			content.Name = SharedMesh(state, "Union " + std::to_string(assetId), union_, usePartColour);
			if (!content.Name.IsValid()) return false;
			engine::game::PropertyValue white;
			white.Type = engine::ecs::PropertyType::Color3;
			white.Color3 = engine::core::Color3{1.0f, 1.0f, 1.0f};
			if (!SetEngineProperty(state.Store, part, "MeshId", content) ||
				!SetMeshCollision(state, part, content, union_, anchored) ||
				(!usePartColour && !SetEngineProperty(state.Store, part, "Color", white))) {
				state.Report.Notes.push_back(path + ": union mesh could not be attached to its part");
				return false;
			}
			state.Report.UnionMeshes++;
			state.Report.UnionTriangles += union_.Indices.size() / 3;
			return true;
		}

		// Points a MeshPart whose MeshId names a Roblox asset at that asset's
		// mesh from the assets folder, shared with every part naming it. The
		// part fits the mesh to its Size, as Roblox does. A collidable part
		// collides per `SetMeshCollision`. A part whose mesh is not in the folder
		// keeps its MeshId and draws the engine's fallback.
		//
		// A mesh that names bones waits until `rigsBound`, and is then skinned to
		// the rig whose limb the part is, if it is one.
		void AttachPartMesh(
			BuildState &state, const std::string &path, engine::ecs::Entity part, bool rigsBound = false
		) {
			if (state.Assets == nullptr) return;
			engine::core::Name meshId;
			if (!state.Store.GetProperty(part, engine::core::Name("MeshId"), &meshId, sizeof(meshId)) ||
				!meshId.IsValid())
				return;
			const std::optional<uint64_t> id = RobloxAssetId(meshId.Text());
			if (!id) return;
			AssetLibrary &library = *state.Assets;
			const engine::bake::RobloxMesh *mesh =
				LoadAssetMesh(library, std::to_string(*id) + ".mesh", library.Parts);
			if (mesh == nullptr) return;
			if (!mesh->Bones.empty() && !rigsBound) {
				state.SkinnedParts.emplace_back(part, path);
				return;
			}
			std::string key = "Mesh " + std::to_string(*id);
			std::function<void(engine::scene::EditableMeshGeometry &)> skin;
			const auto *limb = state.Store.Get<engine::scene::CharacterLimb>(part);
			if (limb != nullptr && !mesh->Bones.empty()) {
				// A bone the rig lacks leaves its vertices to the limb's own.
				const uint16_t own = state.Store.Get<engine::scene::Bone>(limb->Bone)->Joint;
				const auto &rig = state.Store.Get<engine::scene::Skeleton>(limb->Root)->Rig;
				key += " " + std::string(rig.Text()) + " " + std::to_string(own);
				skin = [&store = state.Store, root = limb->Root, mesh, own](auto &geometry) {
					SkinToRig(*mesh, RigSlotsOf(store, root), own, geometry);
				};
			}
			engine::game::PropertyValue content;
			content.Type = engine::ecs::PropertyType::Name;
			content.Name = SharedMesh(state, key, *mesh, false, skin);
			if (!content.Name.IsValid()) return;
			bool collides = false;
			bool anchored = false;
			(void)state.Store.GetProperty(
				part, engine::core::Name("CanCollide"), &collides, sizeof(collides)
			);
			(void)state.Store.GetProperty(part, engine::core::Name("Anchored"), &anchored, sizeof(anchored));
			if (!SetEngineProperty(state.Store, part, "MeshId", content) ||
				(collides && !SetMeshCollision(state, part, content, *mesh, anchored))) {
				state.Report.Notes.push_back(path + ": mesh could not be attached to its part");
				return;
			}
			state.Report.PartMeshes++;
			if (skin) {
				engine::scene::SkinMotorLimb(state.Store, part);
				state.Report.SkinnedParts++;
			}
		}

		// Binds the place's `Motor6D` rigs, then what names their bones: skinned
		// meshes and `KeyframeSequence` clips.
		void BindRobloxRigs(BuildState &state) {
			engine::ecs::Store &store = state.Store;
			// Roblox makes a controller's Animator when its first track loads.
			const engine::ecs::ClassId animator = engine::ecs::Classes::Find(engine::core::Name("Animator"));
			for (const auto &[node, instance] : state.Controllers) {
				if (store.FindFirstChildOfClass(instance, animator) == engine::ecs::NULL_ENTITY)
					store.SetParent(store.CreateInstance(animator, "Animator"), instance);
			}
			state.Report.RigJoints = engine::scene::BindMotorRigs(store);

			for (const auto &[part, path] : state.SkinnedParts)
				AttachPartMesh(state, path, part, true);

			for (const auto &[node, instance] : state.Sequences) {
				if (!store.Has<engine::scene::AnimationClip>(instance)) continue;
				const engine::ecs::Entity rig = RigForSequence(store, instance, *node);
				engine::core::ByteWriter bytes;
				if (rig == engine::ecs::NULL_ENTITY ||
					!engine::assets::Animation::Write(
						bytes, ReadKeyframeSequence(*node, RigSlotsOf(store, rig))
					)) {
					state.Report.Notes.push_back(node->Name + ": no rig in the place has its bones");
					continue;
				}
				const engine::ecs::Entity buffer = store.CreateInstance(
					engine::ecs::Classes::Find(engine::core::Name("AnimationBuffer")), "Keyframes"
				);
				if (!engine::scene::SetAnimationBuffer(store, buffer, bytes.Bytes())) {
					state.Report.Notes.push_back(node->Name + ": the engine refused its keyframes");
					continue;
				}
				store.SetParent(buffer, instance);
				auto *clip = store.GetMutable<engine::scene::AnimationClip>(instance);
				clip->Rig = store.Get<engine::scene::Skeleton>(rig)->Rig;
				clip->Buffer = buffer;
				state.Report.Clips++;
			}
		}

		// The content name of the shared EditableImage for image `asset`
		// (`RobloxImageFile`), read from its `.png` or `.jpg` in the assets folder and made on
		// first use in ReplicatedStorage/ImportedTextures. Colour maps are sRGB;
		// normal, roughness and metalness maps are data and stay linear. An
		// invalid name when the image is missing or unreadable, counted once
		// per slot in `library.Textures`.
		engine::core::Name SharedImage(BuildState &state, const std::string &asset, bool colour) {
			AssetLibrary &library = *state.Assets;
			const std::string key = "Image " + asset + (colour ? "" : " linear");
			if (const auto found = library.Shared.find(key); found != library.Shared.end()) {
				if (!found->second.IsValid())
					library.Textures["image " + asset + " could not be read (see above)"]++;
				return found->second;
			}
			engine::core::Name name;
			std::vector<std::byte> bytes;
			std::string failure;
			std::string file;
			for (const char *extension : IMAGE_EXTENSIONS) {
				file = asset + extension;
				if (ReadBytes(library.Folder / file, bytes, failure)) break;
				bytes.clear();
			}
			engine::assets::TextureData image;
			if (bytes.empty()) {
				library.Textures["its image is not in the folder (" + asset + ".png)"]++;
			} else if (!engine::bake::ReadImage(bytes, image, failure)) {
				library.Textures[file + ": " + failure]++;
			} else {
				const engine::ecs::Entity editable =
					state.Store.CreateInstance(engine::scene::EditableImageClass(), key);
				if (editable != engine::ecs::NULL_ENTITY) {
					state.Store.SetParent(
						editable, ImportedFolder(state, library.Images, "ImportedTextures")
					);
					if (engine::scene::SetEditableImagePixels(
							state.Store,
							editable,
							image.Width,
							image.Height,
							image.Pixels,
							colour ? engine::scene::EditableImageSpace::SRGB
								   : engine::scene::EditableImageSpace::Linear
						)) {
						name = engine::scene::EditableImageContentName(state.Store, editable);
						size_t seeThrough = 0;
						for (size_t alpha = 3; alpha < image.Pixels.size(); alpha += 4)
							seeThrough += std::to_integer<uint8_t>(image.Pixels[alpha]) < 250 ? 1 : 0;
						if (seeThrough * 400 <= image.Pixels.size()) library.Solid.insert(name.Id());
						state.Report.Textures++;
					} else {
						library.Textures
							[file + " was refused by the engine (" + std::to_string(image.Width) + "x" +
							 std::to_string(image.Height) + ")"]++;
					}
				}
			}
			library.Shared.emplace(key, name);
			return name;
		}

		// Points a slot naming a Roblox image at that image from the assets
		// folder. A slot whose image is not there keeps its asset id and draws
		// without it.
		bool AttachTexture(BuildState &state, engine::core::Name &slot, bool colour) {
			if (state.Assets == nullptr || !slot.IsValid()) return false;
			const std::optional<std::string> asset = RobloxImageFile(slot.Text());
			if (!asset) return false;
			const engine::core::Name content = SharedImage(state, *asset, colour);
			if (!content.IsValid()) return false;
			slot = content;
			return true;
		}

		// Imports the images that scripts name and the assets folder has, so a
		// script can show one. The rest of the addresses are sounds, clips and
		// the like, so a missing file is not a fault.
		void ImportScriptImages(BuildState &state) {
			if (state.Assets == nullptr) return;
			for (const std::string &asset : state.ScriptImages) {
				std::error_code failed;
				if (std::ranges::any_of(
						IMAGE_EXTENSIONS,
						[&](const char *extension) {
							return std::filesystem::is_regular_file(
								state.Assets->Folder / (asset + extension), failed
							);
						}
					) &&
					SharedImage(state, asset, true).IsValid())
					state.Report.ScriptImages++;
			}
		}

		// Makes a textured part white. Roblox shows a colour map as it is and the
		// part's colour only through its holes; the engine multiplies the two. A
		// part whose map has holes over its colour keeps that colour.
		void WhitenUnderTexture(BuildState &state, engine::ecs::Entity part, engine::core::Name colourMap) {
			if (!colourMap.IsValid()) return;
			const auto *appearance = state.Store.Get<engine::scene::SurfaceAppearance>(part);
			if (!state.Assets->Solid.contains(colourMap.Id()) &&
				(appearance == nullptr || appearance->Mode != engine::scene::AlphaMode::Transparency))
				return;
			engine::game::PropertyValue white;
			white.Type = engine::ecs::PropertyType::Color3;
			white.Color3 = engine::core::Color3{1.0f, 1.0f, 1.0f};
			SetEngineProperty(state.Store, part, "Color", white);
		}

		// Attaches the images an imported instance and its maps name: a part's
		// colour, normal, roughness and metalness maps, a Decal's, Texture's,
		// ParticleEmitter's, Beam's or Trail's texture, and an ImageLabel's or
		// ImageButton's image.
		void
		AttachTextures(BuildState &state, engine::ecs::Entity instance, engine::scene::MaterialRef &maps) {
			if (state.Assets == nullptr) return;
			for (const std::string_view slot : {"Texture", "Image"}) {
				engine::game::PropertyValue content;
				content.Type = PropertyType::Name;
				if (state.Store.GetProperty(
						instance, engine::core::Name(slot), &content.Name, sizeof(content.Name)
					) &&
					AttachTexture(state, content.Name, true) &&
					SetEngineProperty(state.Store, instance, slot, content))
					state.Report.TextureSlots++;
			}
			for (const auto &[slot, colour] : {
					 std::pair{&maps.ColourMap, true},
					 std::pair{&maps.NormalMap, false},
					 std::pair{&maps.RoughnessMap, false},
					 std::pair{&maps.MetalnessMap, false},
				 })
				if (AttachTexture(state, *slot, colour)) state.Report.TextureSlots++;
			WhitenUnderTexture(state, instance, maps.ColourMap);
		}

		// The steps a terrain counts for, against one for an instance: they take
		// about as long as this many bytes of its grid.
		size_t TerrainSteps(const engine::bake::RobloxInstance &terrain) {
			constexpr size_t GRID_BYTES_PER_STEP = 160;
			return TextProperty(terrain, "SmoothGrid").size() / GRID_BYTES_PER_STEP;
		}

		// Rebuilds a Roblox terrain as surface meshes in a `TerrainMesh` model
		// beside the Terrain instance. A malformed grid is a note, not a
		// failed import.
		void BuildRobloxTerrain(
			BuildState &state,
			const engine::bake::RobloxInstance &terrain,
			const std::string &path,
			engine::ecs::Entity parent
		) {
			const engine::bake::RobloxValue *grid =
				PropertyValueOf(terrain, "SmoothGrid", RobloxValueKind::Text);
			if (grid == nullptr) {
				return;
			}
			RobloxTerrainMesh mesh;
			std::string failure;
			if (!BuildRobloxTerrainMesh(grid->As<std::string>(), mesh, failure)) {
				state.Report.Notes.push_back(path + ": " + failure);
				return;
			}
			state.Report.TerrainChunks += mesh.Chunks;
			state.Report.TerrainVoxels += mesh.SolidVoxels;
			if (mesh.UnknownMaterialVoxels > 0) {
				state.Report.Notes.push_back(
					path + ": " + std::to_string(mesh.UnknownMaterialVoxels) +
					" terrain voxels use material ids this importer has no name for; drawn grey"
				);
			}
			if (mesh.Solid.Indices.empty() && mesh.Water.Indices.empty()) {
				return;
			}

			const engine::bake::RobloxValue *colors =
				PropertyValueOf(terrain, "MaterialColors", RobloxValueKind::Text);
			const std::string materialColors = colors != nullptr ? colors->As<std::string>() : std::string();
			const engine::bake::RobloxValue *waterColor =
				PropertyValueOf(terrain, "WaterColor", RobloxValueKind::Color3);
			const engine::bake::RobloxValue *waterTransparency =
				PropertyValueOf(terrain, "WaterTransparency", RobloxValueKind::Number);

			engine::bake::RobloxInstance container;
			container.ClassName = "Model";
			container.Name = "TerrainMesh";
			const std::string containerPath = path + "Mesh";
			const engine::ecs::Entity model = BuildRobloxInstance(
				state, container, {nullptr, containerPath}, state.Classes.Resolve(container), NO_PLACE
			);
			if (model == engine::ecs::NULL_ENTITY) {
				return;
			}
			state.Store.SetParent(model, parent);

			// One colour block per material: the place's own colours, the water
			// colour in the water slot. Recolouring a material is one block.
			const engine::ecs::Entity palette =
				state.Store.CreateInstance(engine::scene::EditableImageClass(), "TerrainPalette");
			if (palette == engine::ecs::NULL_ENTITY) return;
			state.Store.SetParent(palette, model);
			constexpr uint32_t WIDTH = PALETTE_BLOCK * PALETTE_MATERIALS;
			std::vector<std::byte> pixels(static_cast<size_t>(WIDTH) * PALETTE_BLOCK * 4);
			for (uint32_t slot = 0; slot < PALETTE_MATERIALS; ++slot) {
				const engine::core::Color3 colour =
					slot == 1 && waterColor != nullptr
						? waterColor->As<engine::core::Color3>()
						: RobloxTerrainMaterialColor(static_cast<uint8_t>(slot), materialColors);
				for (uint32_t y = 0; y < PALETTE_BLOCK; ++y)
					for (uint32_t x = slot * PALETTE_BLOCK; x < (slot + 1) * PALETTE_BLOCK; ++x) {
						const size_t at = (static_cast<size_t>(y) * WIDTH + x) * 4;
						// `Color3` is linear; the palette stores sRGB bytes.
						const auto byte = [](float linear) {
							linear = std::clamp(linear, 0.0f, 1.0f);
							const float encoded = linear <= 0.0031308f
													  ? linear * 12.92f
													  : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
							return static_cast<std::byte>(std::lround(encoded * 255.0f));
						};
						pixels[at] = byte(colour.R);
						pixels[at + 1] = byte(colour.G);
						pixels[at + 2] = byte(colour.B);
						pixels[at + 3] = std::byte{255};
					}
			}
			if (!engine::scene::SetEditableImagePixels(
					state.Store,
					palette,
					WIDTH,
					PALETTE_BLOCK,
					pixels,
					engine::scene::EditableImageSpace::SRGB
				)) {
				state.Report.Notes.push_back(containerPath + ": terrain palette was refused");
				return;
			}

			if (!BuildTerrainSurface(
					state, mesh.Solid, "TerrainSurface", containerPath, model, palette, false, 0.0
				))
				return;
			(void)BuildTerrainSurface(
				state,
				mesh.Water,
				"TerrainWater",
				containerPath,
				model,
				palette,
				true,
				waterTransparency != nullptr ? waterTransparency->As<double>() : 0.3
			);
		}

		size_t CountInstances(const std::vector<engine::bake::RobloxInstance> &siblings) {
			size_t count = siblings.size();
			for (const engine::bake::RobloxInstance &instance : siblings)
				count += CountInstances(instance.Children);
			return count;
		}

		// Applies what a source node says about itself: its properties, and what
		// its shape or its special mesh adds to them.
		void FillInstance(
			BuildState &state,
			const engine::bake::RobloxInstance &node,
			SourceClass &source,
			const PartShape *shape,
			const engine::bake::RobloxProperty *sourceProperty,
			engine::ecs::ClassId instanceClass,
			const Filling &to
		) {
			PropertyPlans &plans = source.PlansFor(instanceClass, shape);
			const auto make = [&](PropertyPlan &plan) {
				PlanImport(plan, source.Name, instanceClass, shape);
			};
			const auto apply = [&](std::string_view name, auto value) {
				engine::bake::RobloxValue made;
				made.Set(std::move(value));
				ApplyProperty(state, to, plans.Named(name, make), made);
			};
			const engine::bake::RobloxProperty *scaled = nullptr;
			const engine::bake::RobloxProperty *const properties = node.Properties.data();
			for (size_t at = 0, count = node.Properties.size(); at < count; at++) {
				const engine::bake::RobloxProperty &property = properties[at];
				if (&property == sourceProperty) continue;
				PropertyPlan &plan = plans.At(at, property.Name, make);
				if (plan.Consumed) continue;
				if (plan.TextScaled && scaled == nullptr && property.Value.Kind() == RobloxValueKind::Bool)
					scaled = &property;
				if (plan.Turned)
					ApplyProperty(state, to, plan, TurnedValue(*shape, property.Name, property.Value));
				else
					ApplyProperty(state, to, plan, property.Value);
			}
			// Roblox scales text up to 100 whatever `TextSize` says. Here
			// `TextSize` is the largest size scaled text tries.
			if (scaled != nullptr && scaled->Value.As<bool>()) apply("TextSize", 100.0);
			if (shape == nullptr) return;

			apply("CollisionShape", std::string(shape->Collision));
			if (!shape->Mesh.empty()) apply("MeshId", std::string(shape->Mesh));
			if (shape->Collision == "Hull") apply("CollisionGeometry", std::string(shape->Mesh));
			const engine::bake::RobloxInstance *special =
				shape->FromSpecialMesh && shape->Mesh.empty() ? SpecialMeshOf(node) : nullptr;
			if (special == nullptr) return;
			// Read through the child's own path so asset mappings apply.
			const NodePath specialPath{&to.Path, special->Name};
			const Filling fromSpecial{special->ClassName, specialPath, to.Instance, to.Maps};
			PropertyPlans &specialPlans = state.Classes.Of(special->ClassName).PlansFor(instanceClass, shape);
			for (const engine::bake::RobloxProperty &property : special->Properties) {
				const bool mesh = property.Name == "MeshId" || property.Name == "MeshContent";
				if (!mesh && property.Name != "TextureId" && property.Name != "TextureContent") continue;
				PropertyPlan &plan = specialPlans.Named(property.Name, [&](PropertyPlan &made) {
					AimPlan(made, instanceClass, mesh ? "MeshId" : "ColorMap");
				});
				ApplyProperty(state, fromSpecial, plan, property.Value);
			}
		}

		// Applies the CollectionService tags and the attributes of a source node.
		void LabelInstance(
			BuildState &state, const engine::bake::RobloxInstance &node, engine::ecs::Entity instance
		) {
			for (const std::string &tag : node.Tags) {
				if (engine::scene::AddTag(state.Store, instance, engine::core::Name(tag))) {
					state.Report.Tags++;
				} else {
					RecordSkip(
						state, node.ClassName, "Tags", "instance cannot hold tags, or the tag table is full"
					);
				}
			}
			for (const engine::bake::RobloxProperty &attribute : node.Attributes) {
				engine::ecs::AttributeValue value;
				if (!ToAttribute(attribute.Value, value)) {
					RecordSkip(
						state,
						node.ClassName,
						"Attributes." + attribute.Name,
						"attribute value cannot be represented"
					);
				} else if (!engine::ecs::SetAttribute(
							   state.Store, instance, engine::core::Name(attribute.Name), value
						   )) {
					RecordSkip(
						state, node.ClassName, "Attributes." + attribute.Name, "engine refused the attribute"
					);
				} else {
					state.Report.Attributes++;
				}
			}
		}

		// Folds a SurfaceAppearance into the part around it: its maps into the
		// maps the part will wear, the rest into the part's own properties.
		void FoldSurfaceAppearance(
			BuildState &state,
			const engine::bake::RobloxInstance &surface,
			SourceClass &source,
			engine::ecs::ClassId partClass,
			const Filling &to
		) {
			state.Report.Instances++;
			state.FoldedSurfaces++;
			PropertyPlans &plans = source.PlansFor(partClass, nullptr, true);
			for (size_t at = 0; at < surface.Properties.size(); at++) {
				const engine::bake::RobloxProperty &property = surface.Properties[at];
				PropertyPlan &plan = plans.At(at, property.Name, [&](PropertyPlan &made) {
					PlanSurfaceImport(made, partClass);
				});
				ApplyProperty(state, to, plan, property.Value);
			}
		}

		engine::ecs::Entity BuildRobloxInstance(
			BuildState &state,
			const engine::bake::RobloxInstance &node,
			const NodePath &path,
			const ResolvedNode &resolved,
			size_t place,
			engine::ecs::Entity reuse
		) {
			using engine::ecs::Entity;
			using engine::ecs::NULL_ENTITY;

			if (!state.Meter.Step()) {
				state.Error = ROBLOX_IMPORT_CANCELLED;
				return NULL_ENTITY;
			}
			SourceClass &source = *resolved.Source;
			const SourceRole role = source.Role;
			const bool script = role == SourceRole::Script || role == SourceRole::LocalScript ||
								role == SourceRole::ModuleScript;
			const engine::bake::RobloxProperty *sourceProperty = nullptr;
			if (script) {
				const auto found =
					std::find_if(node.Properties.begin(), node.Properties.end(), [](const auto &property) {
						return property.Name == "Source" &&
							   property.Value.Kind() == engine::bake::RobloxValueKind::Text;
					});
				if (found != node.Properties.end()) {
					sourceProperty = &*found;
				}
			}

			Entity instance = reuse;
			if (instance == NULL_ENTITY && sourceProperty != nullptr) {
				const std::string sourceKey = UniqueSourceKey(state, path.Text());
				std::string text = ApplyAssetMappings(
					state.Replacements, path, sourceProperty->Name, sourceProperty->Value.As<std::string>()
				);
				CollectScriptImages(text, state.ScriptImages);
				if (!sourceKey.empty() && StageSource(state.Store, sourceKey, std::move(text))) {
					instance = role == SourceRole::ModuleScript
								   ? engine::script::MakeModule(state.Store, sourceKey, node.Name)
								   : engine::script::MakeScript(
										 state.Store, sourceKey, node.Name, role == SourceRole::LocalScript
									 );
					state.Report.Scripts++;
				}
			}

			uint64_t unionAsset = 0;
			const engine::bake::RobloxMesh *unionMesh =
				state.Assets != nullptr && instance == NULL_ENTITY && !source.Mapped
					? UnionMeshFor(state, node, unionAsset)
					: nullptr;
			if (instance == NULL_ENTITY && unionMesh != nullptr) {
				instance = state.Store.CreateInstance(state.Classes.MeshPart, node.Name);
				if (instance != NULL_ENTITY)
					AddSubstitution(
						state.Substitutions, node.ClassName, "MeshPart", "drawn from its baked union mesh"
					);
			}
			if (instance == NULL_ENTITY) {
				instance = state.Store.CreateInstance(resolved.Resolution.Id, node.Name);
				if (instance != NULL_ENTITY && resolved.Shape == nullptr && source.Fallback) {
					state.FolderFallbackClasses[node.ClassName]++;
				}
				if (instance != NULL_ENTITY && resolved.Resolution.Substitution != nullptr) {
					state.Approximated[resolved.Resolution.Substitution]++;
				}
			}
			if (instance == NULL_ENTITY) {
				state.Error = "the world refused instance " + path.Text();
				return NULL_ENTITY;
			}
			state.Report.Instances++;
			if (place != NO_PLACE) {
				state.Built[place] = instance;
				if (role == SourceRole::Model) state.Models.emplace_back(&node, instance);
				if (role == SourceRole::AnimationController) state.Controllers.emplace_back(&node, instance);
				if (role == SourceRole::KeyframeSequence) state.Sequences.emplace_back(&node, instance);
			}

			const engine::ecs::ClassId instanceClass = state.Store.ClassOf(instance);
			const PartShape *shape = instanceClass == state.Classes.MeshPart ? resolved.Shape : nullptr;
			engine::scene::MaterialRef maps;
			const Filling filling{source.Name, path, instance, maps};
			FillInstance(state, node, source, shape, sourceProperty, instanceClass, filling);
			if (state.Assets != nullptr) {
				if (unionMesh != nullptr &&
					!BuildUnionMesh(state, node, path.Text(), instance, *unionMesh, unionAsset)) {
					state.Report.UnionBoxes++;
				}
				if (unionMesh == nullptr && instanceClass == state.Classes.MeshPart) {
					AttachPartMesh(state, path.Text(), instance);
				}
			}
			LabelInstance(state, node, instance);
			if (state.Options.DisableScripts &&
				(role == SourceRole::Script || role == SourceRole::LocalScript)) {
				state.Store.Set(instance, engine::script::Disabled{});
				state.Report.DisabledScripts++;
			}

			// Baked whole by `BindRobloxRigs`.
			if (role == SourceRole::KeyframeSequence &&
				state.Store.Has<engine::scene::AnimationClip>(instance)) {
				state.Reached += CountInstances(node.Children);
				return instance;
			}

			// The special mesh that became the part's own shape.
			const engine::bake::RobloxInstance *consumed =
				shape != nullptr && shape->FromSpecialMesh ? SpecialMeshOf(node) : nullptr;
			const bool part = !node.Children.empty() && IsBasePart(instanceClass);
			for (const engine::bake::RobloxInstance &child : node.Children) {
				const size_t childPlace = state.Reached++;
				if (&child == consumed) {
					state.Report.Instances++;
					state.Reached += CountInstances(child.Children);
					continue;
				}
				const ResolvedNode childNode = state.Classes.Resolve(child);
				const NodePath childPath{&path, child.Name};
				if (part && childNode.Source->Role == SourceRole::SurfaceAppearance) {
					FoldSurfaceAppearance(
						state,
						child,
						*childNode.Source,
						instanceClass,
						{childNode.Source->Name, childPath, instance, maps}
					);
					state.Reached += CountInstances(child.Children);
					continue;
				}
				if (childNode.Source->Dropped) {
					AddSubstitution(state.Substitutions, child.ClassName, "(dropped)", DROPPED_JOINT_NOTE);
					state.Reached += CountInstances(child.Children);
					continue;
				}
				// A singleton the world already made, such as `Workspace.Terrain`,
				// takes the source's properties instead of gaining a twin.
				const Entity existing =
					childNode.Source->Creatable || childNode.Shape != nullptr
						? NULL_ENTITY
						: state.Store.FindFirstChildOfClass(instance, childNode.Resolution.Id);
				const Entity built =
					BuildRobloxInstance(state, child, childPath, childNode, childPlace, existing);
				if (state.Meter.Stopped()) return NULL_ENTITY;
				if (built != NULL_ENTITY && existing == NULL_ENTITY) {
					state.Store.SetParent(built, instance);
				}
				if (built != NULL_ENTITY && childNode.Source->Role == SourceRole::Terrain &&
					state.Options.ConvertTerrain) {
					BuildRobloxTerrain(state, child, childPath.Text(), instance);
					state.Meter.Step(TerrainSteps(child));
				}
			}
			// After the children: a SurfaceAppearance child has set the maps.
			AttachTextures(state, instance, maps);
			if (HasMaps(maps) && !WearSharedMaterial(state, instance, maps, node.Name))
				state.Report.Notes.push_back(path.Text() + ": its Material could not be made");
			return instance;
		}

		// Gives each model the pivot Roblox reads for it: its primary part's, or
		// the one the file stores, or the middle of its parts.
		void PlaceModelPivots(BuildState &state) {
			engine::ecs::Store &store = state.Store;
			for (const auto &[node, instance] : state.Models) {
				if (!store.Has<engine::scene::Transform>(instance)) continue;
				engine::core::CFrame frame;
				const auto *primary = PropertyValueOf(*node, "PrimaryPart", RobloxValueKind::Reference);
				const auto *stored = PropertyValueOf(*node, "WorldPivotData", RobloxValueKind::CFrame);
				const engine::ecs::Entity part =
					primary == nullptr
						? engine::ecs::NULL_ENTITY
						: state.EntityAt(primary->As<engine::bake::RobloxReference>().Preorder);
				if (part != engine::ecs::NULL_ENTITY) {
					frame = engine::scene::PivotOf(store, part);
				} else if (stored != nullptr) {
					frame = stored->As<engine::core::CFrame>();
				} else {
					std::optional<engine::core::AABB> box;
					store.EachDescendant(instance, [&](engine::ecs::Entity child) {
						const auto *bounds = store.Get<engine::scene::Bounds>(child);
						const auto *placed = store.Get<engine::scene::Transform>(child);
						if (bounds == nullptr || placed == nullptr) return;
						for (int corner = 0; corner < 8; corner++) {
							const engine::core::Vector3 at = placed->Frame.PointToWorldSpace({
								(corner & 1) != 0 ? bounds->HalfExtent.X : -bounds->HalfExtent.X,
								(corner & 2) != 0 ? bounds->HalfExtent.Y : -bounds->HalfExtent.Y,
								(corner & 4) != 0 ? bounds->HalfExtent.Z : -bounds->HalfExtent.Z,
							});
							box = box ? box->Union({at, at}) : engine::core::AABB{at, at};
						}
					});
					if (!box) continue;
					frame.Position = box->Centre();
				}
				store.Set(instance, engine::scene::Transform{frame});
			}
		}

		// Writes every reference property collected while building, once each
		// source node has its entity. A target that was dropped, folded into
		// its parent or never built is a skip, not a guess.
		void ResolveRobloxReferences(BuildState &state) {
			for (const BuildState::PendingReference &pending : state.PendingReferences) {
				const engine::ecs::Entity target = state.EntityAt(pending.Preorder);
				if (target == engine::ecs::NULL_ENTITY) {
					RecordSkip(
						state, pending.ClassName, pending.Plan->Source, "referenced instance was not imported"
					);
					continue;
				}
				if (!state.Store.SetPropertyAuthored(
						pending.Instance, *pending.Plan->Descriptor, &target, sizeof(target)
					)) {
					RecordSkip(
						state, pending.ClassName, pending.Plan->Source, "engine property rejected value"
					);
					continue;
				}
				state.Report.Properties++;
			}
		}

		// What one worker of an analysis has counted.
		struct AnalysisTally {
			SourceClasses Classes;
			std::map<SubstitutionKey, size_t> Substitutions{};
			SubstitutionCounts Approximated{};
			size_t FoldedSurfaces = 0;
			ClassCounts MissingClasses{};
		};

		// Counts one instance and what it holds, but not what is inside it.
		// @param inside Called with each child to go on with, and the class that
		//               child is made in.
		template <typename Inside>
		void AnalyzeInstance(
			AnalysisTally &tally,
			const engine::bake::RobloxInstance &instance,
			engine::ecs::ClassId parentClass,
			const Inside &inside
		) {
			const ResolvedNode resolved = tally.Classes.Resolve(instance);
			SourceClass &source = *resolved.Source;
			source.Instances++;
			if (source.Dropped) {
				AddSubstitution(tally.Substitutions, instance.ClassName, "(dropped)", DROPPED_JOINT_NOTE);
				return;
			}
			if (resolved.Resolution.Substitution != nullptr)
				tally.Approximated[resolved.Resolution.Substitution]++;
			const bool surface = source.Role == SourceRole::SurfaceAppearance && IsBasePart(parentClass);
			const engine::ecs::ClassId classId = surface ? parentClass : resolved.Resolution.Id;
			if (surface)
				tally.FoldedSurfaces++;
			else if (resolved.Shape == nullptr && source.Fallback)
				tally.MissingClasses[instance.ClassName]++;

			PropertyPlans &plans = source.PlansFor(classId, resolved.Shape, surface);
			const auto make = [&](PropertyPlan &plan) {
				plan.Consumed = ConsumedProperty(source.Name, resolved.Shape != nullptr, plan.Source);
				if (plan.Consumed) return;
				plan.Target = surface ? SurfaceAppearancePropertyName(plan.Source)
									  : ImportedPropertyName(source.Name, classId, plan.Source);
				plan.Descriptor = PropertyNamed(ImportedPropertyOwner(classId, plan.Target), plan.Target);
			};
			const engine::bake::RobloxProperty *const properties = instance.Properties.data();
			for (size_t at = 0, count = instance.Properties.size(); at < count; at++) {
				PropertyPlan &plan = plans.At(at, properties[at].Name, make);
				plan.Kinds.data()[static_cast<size_t>(properties[at].Value.Kind())]++;
			}

			if (resolved.Resolution.Substitution != nullptr && source.Role == SourceRole::KeyframeSequence)
				return;
			const engine::bake::RobloxInstance *consumed =
				resolved.Shape != nullptr && resolved.Shape->FromSpecialMesh ? SpecialMeshOf(instance)
																			 : nullptr;
			for (const engine::bake::RobloxInstance &child : instance.Children) {
				if (&child == consumed)
					tally.Classes.Of(child.ClassName).Instances++;
				else
					inside(child, classId);
			}
		}

		void AnalyzeTree(
			AnalysisTally &tally,
			const engine::bake::RobloxInstance &instance,
			engine::ecs::ClassId parentClass
		) {
			AnalyzeInstance(tally, instance, parentClass, [&tally](const auto &child, auto classId) {
				AnalyzeTree(tally, child, classId);
			});
		}

		// Appends the size of `instance` and of everything inside it to `sizes`,
		// in preorder, each counting itself.
		uint32_t MeasureTree(const engine::bake::RobloxInstance &instance, std::vector<uint32_t> &sizes) {
			const size_t place = sizes.size();
			sizes.push_back(1);
			uint32_t size = 1;
			for (const engine::bake::RobloxInstance &child : instance.Children)
				size += MeasureTree(child, sizes);
			return sizes[place] = size;
		}

		// Analyses a tree in pieces that the workers share. A subtree too big for
		// one piece is opened: its root is counted at once and its children are
		// pieces of their own. Small neighbours are done together.
		class SharedAnalysis {
		  public:
			SharedAnalysis(const ClassTable &mappings, size_t instances, WorkMeter &meter)
				: Mappings(mappings), Meter(meter), Limit(std::max<size_t>(instances / 256, 64)) {
				Tallies.push_back(std::make_unique<AnalysisTally>(AnalysisTally{SourceClasses(mappings)}));
			}

			// Adds a root, whose size is the first of `sizes`.
			void
			Add(const engine::bake::RobloxInstance &instance,
				std::span<const uint32_t> sizes,
				engine::ecs::ClassId parentClass = {}) {
				if (sizes.front() <= Limit) {
					if (Groups.empty() || Groups.back().Instances + sizes.front() > Limit)
						Groups.push_back({Trees.size(), Trees.size(), 0});
					Trees.push_back({&instance, parentClass});
					Groups.back().Last = Trees.size();
					Groups.back().Instances += sizes.front();
					return;
				}
				Opened++;
				std::vector<std::span<const uint32_t>> inside;
				size_t at = 1;
				for (size_t child = 0; child < instance.Children.size(); child++) {
					inside.push_back(sizes.subspan(at, sizes[at]));
					at += sizes[at];
				}
				AnalyzeInstance(
					*Tallies.front(), instance, parentClass, [&](const auto &child, auto classId) {
						Add(child, inside[static_cast<size_t>(&child - instance.Children.data())], classId);
					}
				);
			}

			// Counts everything added. Only the calling thread touches the meter;
			// the others learn from it that they should stop.
			// @return `false` when it was stopped.
			bool Run() {
				const std::thread::id caller = std::this_thread::get_id();
				std::atomic<size_t> done = Opened;
				std::atomic<bool> stop = false;
				const auto work = [&](size_t begin, size_t end) {
					std::unique_ptr<AnalysisTally> tally = Take();
					for (size_t group = begin; group < end && !stop.load(std::memory_order_relaxed);
						 group++) {
						for (size_t tree = Groups[group].First; tree < Groups[group].Last; tree++)
							AnalyzeTree(*tally, *Trees[tree].Instance, Trees[tree].ParentClass);
						const size_t all = done.fetch_add(Groups[group].Instances) + Groups[group].Instances;
						if (std::this_thread::get_id() == caller && !Meter.Reach(all)) stop = true;
					}
					const std::lock_guard lock(Guard);
					Tallies.push_back(std::move(tally));
				};
				// A group is hundreds of instances, far past the cost of a dispatch.
				engine::parallel::Jobs::For(Groups.size(), 1, work, 2);
				return !stop;
			}

			// Every tally, once `Run` returned.
			[[nodiscard]] const std::vector<std::unique_ptr<AnalysisTally>> &All() const {
				return Tallies;
			}

		  private:
			struct Tree {
				const engine::bake::RobloxInstance *Instance = nullptr;
				engine::ecs::ClassId ParentClass;
			};
			struct Group {
				size_t First = 0;
				size_t Last = 0;
				size_t Instances = 0;
			};

			// A tally nobody is using. One that was used already has its plans.
			std::unique_ptr<AnalysisTally> Take() {
				{
					const std::lock_guard lock(Guard);
					if (!Tallies.empty()) {
						std::unique_ptr<AnalysisTally> tally = std::move(Tallies.back());
						Tallies.pop_back();
						return tally;
					}
				}
				return std::make_unique<AnalysisTally>(AnalysisTally{SourceClasses(Mappings)});
			}

			const ClassTable &Mappings;
			WorkMeter &Meter;
			size_t Limit;
			std::vector<Tree> Trees;
			std::vector<Group> Groups;
			size_t Opened = 0;
			std::mutex Guard;
			std::vector<std::unique_ptr<AnalysisTally>> Tallies;
		};

		// The shares of an import that come after the instances: what their
		// references name, the models' pivots, then the rigs. Each is about one
		// part in this many of the walk.
		constexpr size_t STAGES_AFTER_WALK = 3;
		constexpr size_t STAGE_SHARE = 64;
	}

	std::string Lowercase(std::string_view text) {
		std::string lowered(text);
		std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char character) {
			return static_cast<char>(std::tolower(character));
		});
		return lowered;
	}

	bool ReadBytes(const std::filesystem::path &path, std::vector<std::byte> &out, std::string &error) {
		std::ifstream input(path, std::ios::binary | std::ios::ate);
		if (!input) {
			error = "could not open " + path.string();
			return false;
		}
		const std::streampos length = input.tellg();
		if (length < 0) {
			error = "could not measure " + path.string();
			return false;
		}
		input.seekg(0);
		out.resize(static_cast<size_t>(length));
		if (!out.empty() && !input.read(reinterpret_cast<char *>(out.data()), length)) {
			error = "could not read " + path.string();
			return false;
		}
		error.clear();
		return true;
	}

	bool ContainsFolded(std::string_view text, std::string_view filter) {
		if (filter.empty()) {
			return true;
		}
		return Lowercase(text).find(Lowercase(filter)) != std::string::npos;
	}

	RobloxImportAnalysis AnalyzeRobloxImport(
		const engine::bake::RobloxModel &model,
		const RobloxClassMappings &classMappings,
		const RobloxProgress &progress
	) {
		engine::game::RegisterGameClasses();
		engine::effects::RegisterEffectClasses();
		(void)FolderClass();
		const ClassTable mappedClasses = ResolveClassMappings(classMappings);
		std::vector<uint32_t> sizes;
		for (const engine::bake::RobloxInstance &root : model.Roots)
			MeasureTree(root, sizes);
		const size_t instances = sizes.size();
		WorkMeter meter(progress, instances + LintSteps(model));
		SharedAnalysis shared(mappedClasses, instances, meter);
		size_t emptyRoots = 0;
		size_t place = 0;
		for (const engine::bake::RobloxInstance &root : model.Roots) {
			if (EmptyUnknownRoot(mappedClasses, root)) {
				shared.All().front()->Classes.Of(root.ClassName).Instances++;
				emptyRoots++;
			} else {
				shared.Add(root, std::span(sizes).subspan(place, sizes[place]));
			}
			place += sizes[place];
		}
		RobloxImportAnalysis analysis;
		if (!shared.Run()) return analysis;

		std::map<std::string_view, size_t> classCounts;
		ClassCounts missingClasses;
		std::map<GapKey, size_t> missingProperties;
		std::map<GapKey, size_t> conflictingProperties;
		std::map<SubstitutionKey, size_t> substitutions;
		const auto addPlan = [&](std::string_view className, const PropertyPlan &plan) {
			for (size_t kind = 0; !plan.Consumed && kind < plan.Kinds.size(); kind++) {
				const auto met = static_cast<RobloxValueKind>(kind);
				const size_t count = plan.Kinds[kind];
				if (count == 0) continue;
				if (plan.Descriptor == nullptr)
					missingProperties[{className, plan.Source, Describe(met), {}}] += count;
				else if (!Compatible(plan.Descriptor->Type, met))
					conflictingProperties[{
						className, plan.Source, Describe(met), engine::ecs::Describe(plan.Descriptor->Type)
					}] += count;
			}
		};
		for (const auto &tally : shared.All()) {
			for (const auto &[className, source] : tally->Classes.All()) {
				classCounts[className] += source.Instances;
				for (const PropertyPlans &plans : source.Plans)
					for (const PropertyPlan &plan : plans.All())
						addPlan(className, plan);
			}
			for (const auto &[className, count] : tally->MissingClasses)
				missingClasses[className] += count;
			for (const auto &[key, count] : tally->Substitutions)
				substitutions[key] += count;
			for (const auto &[reason, count] : tally->Approximated)
				AddSubstitution(substitutions, reason->Source, reason->Target, reason->Note, count);
			AddSubstitution(
				substitutions, "SurfaceAppearance", "Material", SURFACE_APPEARANCE_NOTE, tally->FoldedSurfaces
			);
		}
		AddSubstitution(
			substitutions,
			"empty service roots",
			"(skipped)",
			"service shells this engine has no class for",
			emptyRoots
		);
		analysis.Classes = classCounts.size();
		for (const auto &[className, count] : classCounts)
			analysis.Instances += count;
		analysis.MissingClasses = FinishClassCounts(missingClasses);
		analysis.MissingProperties = FinishGaps(missingProperties);
		analysis.ConflictingProperties = FinishGaps(conflictingProperties);
		analysis.Substitutions = FinishSubstitutions(substitutions);

		// Counted under views into the model first; a place can lose millions
		// of values and only the distinct groups need strings of their own.
		std::map<std::tuple<std::string_view, std::string_view, std::string_view, std::string_view>, size_t>
			counted;
		for (const engine::bake::RobloxLostProperty &property : model.LostProperties) {
			counted[{property.ClassName, property.PropertyName, property.RobloxType, property.Reason}] +=
				property.Count;
		}
		std::map<SkipKey, size_t> lost;
		for (const auto &[key, count] : counted) {
			const auto &[className, propertyName, type, reason] = key;
			lost[{
				std::string(className),
				std::string(propertyName),
				std::string(type) + ": " + std::string(reason)
			}] += count;
		}
		analysis.LostProperties = FinishSkippedProperties(lost);
		if (!meter.Reach(instances)) return analysis;
		analysis.ScriptFindings = LintRobloxScripts(model, meter);
		meter.Finish();
		return analysis;
	}

	std::vector<RobloxAssetChoice>
	RobloxAssetChoices(const engine::bake::RobloxModel &model, const RobloxAssetMappings &mappings) {
		std::map<std::string, RobloxAssetChoice, std::less<>> grouped;
		for (const engine::bake::RobloxAssetReference &asset : model.Assets) {
			auto [found, inserted] = grouped.try_emplace(asset.Identifier);
			RobloxAssetChoice &choice = found->second;
			if (inserted) {
				choice.Identifier = asset.Identifier;
				choice.SourceUri = asset.Uri;
				choice.Kind = asset.Kind;
				if (const auto mapping = mappings.find(asset.Identifier); mapping != mappings.end()) {
					choice.LocalAsset = mapping->second;
				}
			} else if (choice.Kind == engine::bake::RobloxAssetKind::Unknown) {
				choice.Kind = asset.Kind;
			}
			choice.Uses++;
		}

		std::vector<RobloxAssetChoice> out;
		out.reserve(grouped.size());
		for (auto &[identifier, choice] : grouped) {
			out.push_back(std::move(choice));
		}
		return out;
	}

	bool ImportRobloxPlace(
		engine::ecs::Store &store,
		const engine::bake::RobloxModel &model,
		const RobloxAssetMappings &assetMappings,
		const RobloxClassMappings &classMappings,
		RobloxImportResult &out,
		std::string &error,
		const RobloxImportOptions &options
	) {
		if (model.Roots.empty()) {
			error = "the Roblox file has no root instances";
			return false;
		}
		engine::script::RegisterScriptComponents();
		engine::game::RegisterGameClasses();
		engine::effects::RegisterEffectClasses();
		// Service roots are non-creatable fixtures. Install them before walking
		// source roots so a Roblox `GuiService` or `ChangeHistoryService` is
		// reused instead of being refused as a new instance.
		(void)engine::scene::InstallServices(store);
		(void)engine::gui::InstallGuiServices(store);
		(void)FolderClass();
		RobloxImportResult candidate;
		const ClassTable mappedClasses = ResolveClassMappings(classMappings, &candidate.Notes);

		ReplacementTable replacements;
		for (const engine::bake::RobloxAssetReference &asset : model.Assets) {
			const auto mapped = assetMappings.find(asset.Identifier);
			if (mapped == assetMappings.end() || mapped->second.empty()) {
				continue;
			}
			replacements[ReplacementKey(asset.InstancePath, asset.PropertyName)].emplace_back(
				asset.Uri, mapped->second
			);
		}

		const size_t instances = CountInstances(model.Roots);
		// A place has its terrain directly under Workspace.
		size_t walk = instances;
		for (const engine::bake::RobloxInstance &root : model.Roots)
			for (const engine::bake::RobloxInstance &child : root.Children)
				if (options.ConvertTerrain && child.ClassName == "Terrain") walk += TerrainSteps(child);
		const size_t stage = walk / STAGE_SHARE + 1;
		WorkMeter meter(options.Progress, walk + stage * STAGES_AFTER_WALK);
		const auto cancelled = [&error] {
			error = ROBLOX_IMPORT_CANCELLED;
			return false;
		};
		SourceClasses classes(mappedClasses);
		BuildState state{
			.Store = store,
			.Replacements = replacements,
			.Classes = classes,
			.Report = candidate,
			.Options = options,
			.Meter = meter,
			.Built = std::vector<engine::ecs::Entity>(instances, engine::ecs::NULL_ENTITY),
		};
		AssetLibrary assets;
		if (!options.RobloxAssets.empty()) {
			assets = LoadAssetLibrary(options.RobloxAssets, candidate.Notes);
			state.Assets = &assets;
		}
		std::vector<std::string_view> skippedRoots;
		for (const engine::bake::RobloxInstance &root : model.Roots) {
			const size_t place = state.Reached++;
			const engine::ecs::Entity existing = store.FindFirstRoot(root.Name);
			if (existing == engine::ecs::NULL_ENTITY && EmptyUnknownRoot(mappedClasses, root)) {
				skippedRoots.push_back(root.ClassName);
				continue;
			}
			if (existing != engine::ecs::NULL_ENTITY) {
				candidate.ReusedRoots++;
				const engine::ecs::ClassId existingClass = store.ClassOf(existing);
				const ClassResolution wantedClass = ResolveClass(mappedClasses, root.ClassName);
				if (wantedClass.Id.IsValid() && existingClass != wantedClass.Id) {
					candidate.Notes.push_back(
						root.Name + " reused an existing root of a different engine class"
					);
				}
			}
			BuildRobloxInstance(state, root, {nullptr, root.Name}, classes.Resolve(root), place, existing);
			if (!state.Error.empty()) {
				error = state.Error;
				return false;
			}
		}
		if (!meter.Reach(walk)) return cancelled();
		ResolveRobloxReferences(state);
		if (!meter.Reach(walk + stage)) return cancelled();
		PlaceModelPivots(state);
		if (!meter.Reach(walk + stage * 2)) return cancelled();
		BindRobloxRigs(state);
		ImportScriptImages(state);
		if (!meter.Finish()) return cancelled();
		for (const auto &[reason, count] : assets.Unions) {
			candidate.UnionBoxes += count;
			candidate.Notes.push_back(std::to_string(count) + " union(s) stayed boxes: " + reason);
		}
		for (const auto &[reason, count] : assets.Textures) {
			candidate.TextureSlotsMissing += count;
			candidate.Notes.push_back(
				std::to_string(count) + " image slot(s) kept their Roblox asset: " + reason
			);
		}
		for (const auto &[reason, count] : assets.Parts) {
			candidate.PartMeshesMissing += count;
			candidate.Notes.push_back(
				std::to_string(count) + " mesh part(s) kept the fallback mesh: " + reason
			);
		}
		if (!skippedRoots.empty()) {
			std::string note = std::to_string(skippedRoots.size()) +
							   " empty Roblox service roots this engine has no class for were skipped:";
			for (const std::string_view name : skippedRoots) {
				note += " " + std::string(name);
			}
			candidate.Notes.push_back(std::move(note));
		}
		candidate.FolderFallbackClasses = FinishClassCounts(state.FolderFallbackClasses);
		for (const auto &[className, source] : classes.All())
			for (const PropertyPlans &plans : source.Plans)
				for (const PropertyPlan &plan : plans.All())
					if (plan.Refused > 0)
						state.SkippedProperties[{className, plan.Source, plan.Refusal}] += plan.Refused;
		candidate.SkippedProperties = FinishSkippedProperties(state.SkippedProperties);
		for (const auto &[reason, count] : state.Approximated)
			AddSubstitution(state.Substitutions, reason->Source, reason->Target, reason->Note, count);
		AddSubstitution(
			state.Substitutions,
			"SurfaceAppearance",
			"Material",
			SURFACE_APPEARANCE_NOTE,
			state.FoldedSurfaces
		);
		candidate.Substitutions = FinishSubstitutions(state.Substitutions);

		out = std::move(candidate);
		error.clear();
		return true;
	}

	namespace {
		// Writes `universe`'s world to `destination` and reads it back, so a
		// port only succeeds when the result loads.
		bool ExportAndValidate(
			engine::world::Universe &universe,
			engine::world::WorldId world,
			const std::filesystem::path &destination,
			std::string &error
		) {
			if (!engine::game::ExportWorld(universe, world, destination, error)) {
				return false;
			}
			engine::world::Universe validation;
			if (!engine::game::ImportWorld(validation, destination, engine::core::Name{}, error).IsValid()) {
				error = "the written world did not round-trip: " + error;
				return false;
			}
			return true;
		}

		bool
		ReadRojoProjectFile(const std::filesystem::path &source, RojoProject &project, std::string &error) {
			std::ifstream in(source, std::ios::binary);
			if (!in) {
				error = "could not read " + source.string();
				return false;
			}
			std::ostringstream text;
			text << in.rdbuf();
			if (!ParseRojoProject(text.str(), project, error)) {
				error = "not a Rojo project: " + error;
				return false;
			}
			return true;
		}

		// A Rojo project through the same port, optionally on top of a place.
		bool PortRojoProject(
			const std::filesystem::path &source,
			const std::filesystem::path &destination,
			RobloxWorldPortResult &out,
			std::string &error,
			const RobloxImportOptions &options
		) {
			engine::world::Universe universe;
			engine::world::WorldSettings settings;
			const std::string stem = destination.stem().string();
			settings.Name = engine::core::Name(stem.empty() ? "RojoPort" : stem);
			const engine::world::WorldId world = universe.Create(settings);
			if (!world.IsValid()) {
				error = "could not create the destination world";
				return false;
			}

			RobloxWorldPortResult candidate;
			bool built = false;
			const engine::world::WorldStatus status = universe.Enter(world, [&](engine::ecs::Store &store) {
				built = ImportRobloxRojoProject(store, source, options, candidate, error);
			});
			if (status != engine::world::WorldStatus::Ok || !built) {
				if (error.empty()) error = "the destination world became unavailable";
				return false;
			}
			if (!ExportAndValidate(universe, world, destination, error)) {
				return false;
			}
			out = std::move(candidate);
			error.clear();
			return true;
		}
	}

	bool ImportRobloxRojoProject(
		engine::ecs::Store &store,
		const std::filesystem::path &project,
		const RobloxImportOptions &options,
		RobloxWorldPortResult &out,
		std::string &error
	) {
		RojoProject parsed;
		if (!ReadRojoProjectFile(project, parsed, error)) {
			return false;
		}

		// What the store held before this call, so the lint below covers only
		// what this sync staged and not scripts a live world already had.
		std::unordered_map<std::string, std::string> before;
		if (const auto *cache = store.Resource<engine::script::SourceCache>(); cache != nullptr) {
			for (const engine::script::SourceRow &row : cache->Entries()) {
				before.emplace(std::string(row.Path.Text()), row.Text);
			}
		}

		RobloxWorldPortResult candidate;
		engine::scene::InstallServices(store);
		engine::gui::InstallGuiServices(store);
		if (!options.BasePlace.empty()) {
			std::vector<std::byte> bytes;
			engine::bake::RobloxModel place;
			if (!ReadBytes(options.BasePlace, bytes, error) ||
				!engine::bake::ReadRobloxFile(bytes, place, error)) {
				error = options.BasePlace.string() + ": " + error;
				return false;
			}
			RobloxAssetMappings assets;
			RobloxClassMappings classes;
			std::string ignored;
			(void)LoadRobloxAssetMappings(assets, ignored);
			(void)LoadRobloxClassMappings(classes, ignored);
			candidate.Analysis = AnalyzeRobloxImport(place, classes);
			if (!ImportRobloxPlace(store, place, assets, classes, candidate.Import, error, options)) {
				return false;
			}
		}

		RojoSyncReport report;
		if (!SyncRojoProject(parsed, project.parent_path(), store, report, error)) {
			return false;
		}
		candidate.Import.Instances += report.Instances;
		candidate.Import.Scripts += report.Scripts;
		candidate.MissingPaths = report.Missing;
		candidate.Import.Notes.insert(candidate.Import.Notes.end(), report.Notes.begin(), report.Notes.end());

		// Every program this call staged, the place's and the project's,
		// linted once. A row whose text did not change was already there.
		engine::bake::RobloxModel scripts;
		if (const auto *cache = store.Resource<engine::script::SourceCache>(); cache != nullptr) {
			for (const engine::script::SourceRow &row : cache->Entries()) {
				const auto prior = before.find(std::string(row.Path.Text()));
				if (prior != before.end() && prior->second == row.Text) {
					continue;
				}
				scripts.Scripts.push_back({std::string(row.Path.Text()), "Script", row.Text});
			}
		}
		candidate.Analysis.ScriptFindings = LintRobloxScripts(scripts);
		out = std::move(candidate);
		error.clear();
		return true;
	}

	bool PortRobloxPlace(
		const std::filesystem::path &source,
		const std::filesystem::path &destination,
		const RobloxAssetMappings &assetMappings,
		const RobloxClassMappings &classMappings,
		RobloxWorldPortResult &out,
		std::string &error,
		const RobloxImportOptions &options
	) {
		RobloxPortTimings timings;
		auto mark = std::chrono::steady_clock::now();
		// Seconds since the last call, for the phase that just ended.
		const auto lap = [&mark]() {
			const auto now = std::chrono::steady_clock::now();
			const double seconds = std::chrono::duration<double>(now - mark).count();
			mark = now;
			return seconds;
		};
		// Process peak resident set so far, in MiB.
		const auto peak = []() {
			return static_cast<double>(engine::parallel::PeakResidentBytes()) / (1024.0 * 1024.0);
		};

		if (source.extension() == ".json") {
			return PortRojoProject(source, destination, out, error, options);
		}

		std::vector<std::byte> bytes;
		if (!ReadBytes(source, bytes, error)) {
			return false;
		}

		engine::bake::RobloxModel model;
		if (!engine::bake::ReadRobloxFile(bytes, model, error)) {
			return false;
		}
		decltype(bytes){}.swap(bytes);

		timings.Read = lap();
		timings.PeakAfterRead = peak();
		RobloxWorldPortResult candidate;
		candidate.Analysis = AnalyzeRobloxImport(model, classMappings);
		timings.Analyze = lap();
		timings.PeakAfterAnalyze = peak();

		// A large place holds gigabytes at each stage, so every stage is
		// released before the next one starts: the file bytes after decoding,
		// the decoded tree after import, the built world after export.
		std::optional<engine::world::Universe> universe(std::in_place);
		const std::string stem = destination.stem().string();
		engine::world::WorldSettings settings;
		settings.Name = engine::core::Name(stem.empty() ? "RobloxPort" : stem);
		const engine::world::WorldId world = universe->Create(settings);
		if (!world.IsValid()) {
			error = "could not create the destination world";
			return false;
		}

		const engine::world::WorldStatus status = universe->Enter(world, [&](engine::ecs::Store &store) {
			engine::scene::InstallServices(store);
			ImportRobloxPlace(store, model, assetMappings, classMappings, candidate.Import, error, options);
		});
		if (status != engine::world::WorldStatus::Ok) {
			error = "the destination world became unavailable";
			return false;
		}
		if (!error.empty()) {
			return false;
		}
		model = {};
		timings.Import = lap();
		timings.PeakAfterImport = peak();
		if (!engine::game::ExportWorld(*universe, world, destination, error)) {
			return false;
		}
		universe.reset();
		timings.Export = lap();
		timings.PeakAfterExport = peak();
		engine::world::Universe validation;
		if (!engine::game::ImportWorld(validation, destination, engine::core::Name{}, error).IsValid()) {
			error = "the written world did not round-trip: " + error;
			return false;
		}

		timings.Validate = lap();
		timings.PeakAfterValidate = peak();
		candidate.Timings = timings;
		out = std::move(candidate);
		error.clear();
		return true;
	}

	std::string FormatRobloxPortReport(const RobloxWorldPortResult &report, size_t rows) {
		const RobloxImportAnalysis &analysis = report.Analysis;
		const RobloxImportResult &import = report.Import;
		std::string out;
		const auto line = [&out](std::string text) {
			out += text;
			out += '\n';
		};
		// Prints the first `rows` entries of a section, largest first.
		const auto section = [&](std::string_view title, auto entries, auto count, auto describe) {
			if (entries.empty()) {
				return;
			}
			std::stable_sort(entries.begin(), entries.end(), [&](const auto &left, const auto &right) {
				return count(left) > count(right);
			});
			line(std::string(title) + " (" + std::to_string(entries.size()) + ")");
			for (size_t index = 0; index < entries.size() && index < rows; index++) {
				line("  " + std::to_string(count(entries[index])) + "  " + describe(entries[index]));
			}
			if (entries.size() > rows) {
				line("  ... " + std::to_string(entries.size() - rows) + " more");
			}
		};

		if (analysis.Instances > 0)
			line(
				std::to_string(analysis.Instances) + " instances, " + std::to_string(analysis.Classes) +
				" classes, " + std::to_string(analysis.MissingClasses.size()) + " missing classes, " +
				std::to_string(analysis.MissingProperties.size()) + " missing properties, " +
				std::to_string(analysis.ConflictingProperties.size()) + " type conflicts, " +
				std::to_string(analysis.Substitutions.size()) + " approximations"
			);
		line(
			"imported " + std::to_string(import.Instances) + " instances, " +
			std::to_string(import.Properties) + " properties, " + std::to_string(import.Scripts) +
			" scripts (" + std::to_string(import.DisabledScripts) + " disabled), " +
			std::to_string(import.Tags) + " tags, " + std::to_string(import.Attributes) + " attributes"
		);
		const RobloxPortTimings &time = report.Timings;
		const bool timed = time.Read + time.Analyze + time.Import + time.Export + time.Validate > 0.0;
		char timing[160];
		std::snprintf(
			timing,
			sizeof(timing),
			"time: read %.2fs, analyze %.2fs, import %.2fs, export %.2fs, validate %.2fs",
			time.Read,
			time.Analyze,
			time.Import,
			time.Export,
			time.Validate
		);
		if (timed) line(timing);
		std::snprintf(
			timing,
			sizeof(timing),
			"peak MiB after: read %.0f, analyze %.0f, import %.0f, export %.0f, validate %.0f",
			time.PeakAfterRead,
			time.PeakAfterAnalyze,
			time.PeakAfterImport,
			time.PeakAfterExport,
			time.PeakAfterValidate
		);
		if (timed) line(timing);
		if (import.TerrainChunks > 0) {
			line(
				"terrain: " + std::to_string(import.TerrainChunks) + " chunks, " +
				std::to_string(import.TerrainVoxels) + " solid voxels, " +
				std::to_string(import.TerrainTriangles) + " ground and " +
				std::to_string(import.TerrainWaterTriangles) + " water triangles in one mesh each"
			);
		}

		if (import.PartMeshes + import.PartMeshesMissing > 0) {
			line(
				"mesh parts: " + std::to_string(import.PartMeshes) + " drawn from their meshes, " +
				std::to_string(import.PartMeshesMissing) + " kept the fallback, " +
				std::to_string(import.BoxCollisions) + " loose ones too detailed for a hull collide as boxes"
			);
		}
		if (import.TextureSlots + import.TextureSlotsMissing > 0) {
			line(
				"textures: " + std::to_string(import.Textures) + " images on " +
				std::to_string(import.TextureSlots) + " slots, " +
				std::to_string(import.TextureSlotsMissing) + " slots kept their Roblox asset, " +
				std::to_string(import.ScriptImages) + " named by scripts"
			);
		}
		if (import.RigJoints + import.Clips > 0) {
			line(
				"rigs: " + std::to_string(import.RigJoints) + " motors pose " +
				std::to_string(import.SkinnedParts) + " skinned parts, " + std::to_string(import.Clips) +
				" keyframe sequences baked"
			);
		}
		if (import.Materials > 0) {
			line(
				"materials: " + std::to_string(import.Materials) + " shared by " +
				std::to_string(import.MaterialParts) + " parts"
			);
		}
		if (import.UnionMeshes + import.UnionBoxes > 0) {
			line(
				"unions: " + std::to_string(import.UnionMeshes) + " drawn from their baked meshes (" +
				std::to_string(import.UnionTriangles) + " triangles), " + std::to_string(import.UnionBoxes) +
				" left as boxes"
			);
		}

		section(
			"missing classes, imported as Folder",
			analysis.MissingClasses,
			[](const RobloxClassGap &gap) { return gap.Instances; },
			[](const RobloxClassGap &gap) { return gap.ClassName; }
		);
		// What the import did when it ran, since some depend on its options:
		// a union is a MeshPart only when its mesh was found.
		section(
			"approximated classes",
			import.Substitutions.empty() ? analysis.Substitutions : import.Substitutions,
			[](const RobloxClassSubstitution &entry) { return entry.Instances; },
			[](const RobloxClassSubstitution &entry) {
				return entry.SourceClass + " -> " + entry.TargetClass + ": " + entry.Note;
			}
		);
		section(
			"missing properties",
			analysis.MissingProperties,
			[](const RobloxPropertyGap &gap) { return gap.Occurrences; },
			[](const RobloxPropertyGap &gap) {
				return gap.ClassName + "." + gap.PropertyName + " (" + gap.SourceType + ")";
			}
		);
		section(
			"type conflicts",
			analysis.ConflictingProperties,
			[](const RobloxPropertyGap &gap) { return gap.Occurrences; },
			[](const RobloxPropertyGap &gap) {
				return gap.ClassName + "." + gap.PropertyName + " " + gap.SourceType + " -> " +
					   gap.ExpectedType;
			}
		);
		section(
			"lost values",
			analysis.LostProperties,
			[](const RobloxPropertySkip &skip) { return skip.Occurrences; },
			[](const RobloxPropertySkip &skip) {
				return skip.ClassName + "." + skip.PropertyName + " (" + skip.Reason + ")";
			}
		);
		section(
			"refused during import",
			import.SkippedProperties,
			[](const RobloxPropertySkip &skip) { return skip.Occurrences; },
			[](const RobloxPropertySkip &skip) {
				return skip.ClassName + "." + skip.PropertyName + " (" + skip.Reason + ")";
			}
		);

		// Script findings grouped by what was named, counting scripts.
		struct Group {
			std::string Label;
			size_t Scripts = 0;
			std::string Example;
		};
		std::map<std::string, Group> groups;
		for (const RobloxScriptFinding &finding : analysis.ScriptFindings) {
			Group &group = groups[finding.Kind + " " + finding.Name];
			if (group.Scripts++ == 0) {
				group.Label = finding.Kind + " " + finding.Name + ": " + finding.Message;
				group.Example = finding.InstancePath + ":" + std::to_string(finding.Line);
			}
		}
		std::vector<Group> grouped;
		for (auto &[key, group] : groups) {
			grouped.push_back(std::move(group));
		}
		section(
			"script uses the engine lacks (scripts affected)",
			grouped,
			[](const Group &group) { return group.Scripts; },
			[](const Group &group) { return group.Label + "  e.g. " + group.Example; }
		);

		for (const std::string &missing : report.MissingPaths) {
			line("no such path: " + missing);
		}
		for (const std::string &note : import.Notes) {
			line("note: " + note);
		}
		return out;
	}

	bool LoadRobloxAssetMappings(RobloxAssetMappings &out, std::string &error) {
		nlohmann::json document;
		if (!ReadConfigDocument("roblox-assets.json", document, error)) {
			if (error.empty()) {
				out.clear();
				return true;
			}
			return false;
		}

		const auto mappings = document.find("mappings");
		if (mappings == document.end() || !mappings->is_object()) {
			error = ConfigPath("roblox-assets.json").string() + " has no mappings object";
			return false;
		}

		RobloxAssetMappings candidate;
		for (const auto &[identifier, value] : mappings->items()) {
			if (!identifier.empty() && value.is_string() && !value.get_ref<const std::string &>().empty()) {
				candidate.emplace(identifier, value.get<std::string>());
			}
		}
		out = std::move(candidate);
		error.clear();
		return true;
	}

	bool SaveRobloxAssetMappings(const RobloxAssetMappings &mappings, std::string &error) {
		nlohmann::json values = nlohmann::json::object();
		for (const auto &[identifier, localAsset] : mappings) {
			if (!identifier.empty() && !localAsset.empty()) {
				values[identifier] = localAsset;
			}
		}
		return WriteConfigDocument(
			"roblox-assets.json", nlohmann::json{{"version", 1}, {"mappings", std::move(values)}}, error
		);
	}

	bool LoadRobloxClassMappings(RobloxClassMappings &out, std::string &error) {
		nlohmann::json document;
		if (!ReadConfigDocument("roblox-classes.json", document, error)) {
			if (error.empty()) {
				out.clear();
				return true;
			}
			return false;
		}

		const auto mappings = document.find("mappings");
		if (mappings == document.end() || !mappings->is_object()) {
			error = ConfigPath("roblox-classes.json").string() + " has no mappings object";
			return false;
		}

		RobloxClassMappings candidate;
		for (const auto &[source, value] : mappings->items()) {
			if (!source.empty() && value.is_string() && !value.get_ref<const std::string &>().empty()) {
				candidate.emplace(source, value.get<std::string>());
			}
		}
		out = std::move(candidate);
		error.clear();
		return true;
	}

	bool SaveRobloxClassMappings(const RobloxClassMappings &mappings, std::string &error) {
		nlohmann::json values = nlohmann::json::object();
		for (const auto &[source, target] : mappings) {
			if (!source.empty() && !target.empty()) {
				values[source] = target;
			}
		}
		return WriteConfigDocument(
			"roblox-classes.json", nlohmann::json{{"version", 1}, {"mappings", std::move(values)}}, error
		);
	}

	const char *Describe(engine::bake::RobloxAssetKind kind) {
		using Kind = engine::bake::RobloxAssetKind;
		switch (kind) {
		case Kind::Unknown:
			return "Unknown";
		case Kind::Animation:
			return "Animation";
		case Kind::Audio:
			return "Audio";
		case Kind::Font:
			return "Font";
		case Kind::Mesh:
			return "Mesh";
		case Kind::Texture:
			return "Texture";
		case Kind::Video:
			return "Video";
		}
		return "Unknown";
	}
}
