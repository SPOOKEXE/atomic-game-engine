#include "FbxFile.hpp"
#include "Importers.hpp"
#include "SceneBuilder.hpp"

#include <engine/core/Base64.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>

namespace engine::bake {

	namespace {
		using namespace detail;

		constexpr double DEGREES = 3.14159265358979323846 / 180.0;

		// "Name\0\1Class" in a binary file and "Class::Name" in a text one.
		std::string PlainName(std::string_view stored) {
			if (const size_t mark = stored.find(std::string_view("\0\1", 2)); mark != std::string_view::npos)
				return std::string(stored.substr(0, mark));
			if (const size_t mark = stored.find("::"); mark != std::string_view::npos)
				return std::string(stored.substr(mark + 2));
			return std::string(stored);
		}

		struct FbxObject {
			const FbxNode *Node = nullptr;
			std::string Name;
			std::string_view Class;
			// The values every object of this type starts from.
			const FbxNode *Template = nullptr;
		};

		struct FbxLink {
			int64_t Other = 0;
			// The property it drives, for a connection that names one.
			std::string_view Property;
		};

		// One row of `Properties70`.
		const FbxNode *PropertyOf(const FbxNode *object, std::string_view name) {
			const FbxNode *all = object == nullptr ? nullptr : object->Child("Properties70");
			if (all == nullptr) return nullptr;
			for (const FbxNode &row : all->Children)
				if (row.Text(0) == name) return &row;
			return nullptr;
		}

		class FbxReader {
		  public:
			FbxReader(FbxFile &file, ImportedModel &out) : File(file), Out(out) {}

			bool Run(ImportNote &failure);

		  private:
			bool Index(ImportNote &failure);
			SceneMatrix FileToEngine() const;

			double
			Number(const FbxObject &object, std::string_view name, double fallback, size_t at = 0) const;
			// The same for a property that chooses by number, -1 for one out of the
			// few such a property has.
			int Choice(const FbxObject &object, std::string_view name, int fallback) const;
			SceneMatrix LocalOf(const FbxObject &model) const;
			SceneMatrix WorldOf(int64_t model, int depth = 0);
			const FbxObject *Find(int64_t id) const;

			// The objects connected below or above `id`, of one record name.
			std::vector<int64_t> Below(int64_t id, std::string_view kind) const;
			std::vector<int64_t> Above(int64_t id, std::string_view kind) const;

			bool ReadMesh(int64_t geometry, int64_t model, ImportNote &failure);
			// Expands one layer element to an index per corner into its values.
			bool ReadLayer(
				const FbxNode &geometry,
				std::string_view element,
				std::string_view values,
				std::string_view indices,
				size_t width,
				const ScenePiece &piece,
				std::vector<double> &numbers,
				std::vector<int64_t> &perCorner
			);
			bool ReadSkin(int64_t geometry, ScenePiece &piece, ImportNote &failure);
			bool ReadShapes(int64_t geometry, ScenePiece &piece, ImportNote &failure);
			uint32_t JointOf(int64_t model);
			uint32_t MaterialOf(int64_t material);
			std::string ImageOf(int64_t texture);

			void Note(ImportSeverity severity, std::string node, std::string reason) {
				Out.Notes.push_back({severity, std::move(node), std::move(reason)});
			}

			FbxFile &File;
			ImportedModel &Out;
			SceneBuilder Builder;
			SceneMatrix Engine;
			// File order, which every loop that reaches the output follows.
			std::vector<int64_t> Order;
			std::unordered_map<int64_t, FbxObject> Objects;
			std::unordered_map<int64_t, std::vector<FbxLink>> Children;
			std::unordered_map<int64_t, std::vector<FbxLink>> Parents;
			std::unordered_map<int64_t, SceneMatrix> Worlds;
			std::unordered_map<int64_t, SceneMatrix> Binds;
			std::unordered_map<int64_t, uint32_t> Joints;
			std::unordered_map<int64_t, uint32_t> Materials;
			std::unordered_map<int64_t, std::string> Images;
			// Skin weights the clusters read so far hold.
			uint64_t SkinWeights = 0;
		};

		const FbxObject *FbxReader::Find(int64_t id) const {
			const auto found = Objects.find(id);
			return found == Objects.end() ? nullptr : &found->second;
		}

		std::vector<int64_t> FbxReader::Below(int64_t id, std::string_view kind) const {
			std::vector<int64_t> out;
			if (const auto links = Children.find(id); links != Children.end())
				for (const FbxLink &link : links->second)
					if (const FbxObject *object = Find(link.Other);
						object != nullptr && object->Node->Name == kind)
						out.push_back(link.Other);
			return out;
		}

		std::vector<int64_t> FbxReader::Above(int64_t id, std::string_view kind) const {
			std::vector<int64_t> out;
			if (const auto links = Parents.find(id); links != Parents.end())
				for (const FbxLink &link : links->second)
					if (const FbxObject *object = Find(link.Other);
						object != nullptr && object->Node->Name == kind)
						out.push_back(link.Other);
			return out;
		}

		double
		FbxReader::Number(const FbxObject &object, std::string_view name, double fallback, size_t at) const {
			const FbxNode *row = PropertyOf(object.Node, name);
			if (row == nullptr) row = PropertyOf(object.Template, name);
			// Name, type, label and flags come before the numbers.
			if (row == nullptr || row->Values.size() <= 4 + at) return fallback;
			const FbxValue &value = row->Values[4 + at];
			if (value.Type != FbxValue::Kind::Integer && value.Type != FbxValue::Kind::Real) return fallback;
			const double number = value.Number();
			return std::isfinite(number) ? number : fallback;
		}

		int FbxReader::Choice(const FbxObject &object, std::string_view name, int fallback) const {
			const double number = Number(object, name, fallback);
			return number >= 0.0 && number < 16.0 ? static_cast<int>(number) : -1;
		}

		bool FbxReader::Index(ImportNote &failure) {
			std::unordered_map<std::string_view, const FbxNode *> templates;
			if (const FbxNode *definitions = File.Root().Child("Definitions"))
				for (const FbxNode &type : definitions->Children)
					if (type.Name == "ObjectType")
						if (const FbxNode *shared = type.Child("PropertyTemplate"))
							templates.emplace(type.Text(0), shared);
			const FbxNode *objects = File.Root().Child("Objects");
			if (objects == nullptr) {
				failure = {ImportSeverity::Error, {}, "holds no objects"};
				return false;
			}
			for (const FbxNode &node : objects->Children) {
				if (node.Values.size() < 3) continue;
				const int64_t id = node.Integer(0);
				FbxObject object;
				object.Node = &node;
				object.Name = PlainName(node.Text(1));
				object.Class = node.Text(2);
				const auto shared = templates.find(node.Name);
				if (shared != templates.end()) object.Template = shared->second;
				if (Objects.emplace(id, std::move(object)).second) Order.push_back(id);
			}
			// A connection said twice is one. Kept, each copy would multiply the
			// work of the links under it.
			std::set<std::tuple<int64_t, int64_t, std::string_view>> known;
			if (const FbxNode *connections = File.Root().Child("Connections"))
				for (const FbxNode &link : connections->Children) {
					if (link.Values.size() < 3) continue;
					const int64_t child = link.Integer(1);
					const int64_t parent = link.Integer(2);
					const std::string_view property =
						link.Text(0) == "OP" ? link.Text(3) : std::string_view{};
					if (!known.emplace(child, parent, property).second) continue;
					Children[parent].push_back({child, property});
					Parents[child].push_back({parent, property});
				}
			return true;
		}

		// The file names which of its axes point right, up and at the viewer, and
		// how many centimetres one unit is.
		SceneMatrix FbxReader::FileToEngine() const {
			FbxObject settings;
			settings.Node = File.Root().Child("GlobalSettings");
			SceneMatrix out;
			const double unit = std::clamp(Number(settings, "UnitScaleFactor", 1.0), 1e-6, 1e9) * 0.01;
			const int axes[3] = {
				Choice(settings, "CoordAxis", 0),
				Choice(settings, "UpAxis", 1),
				Choice(settings, "FrontAxis", 2),
			};
			const double signs[3] = {
				Number(settings, "CoordAxisSign", 1) < 0 ? -1.0 : 1.0,
				Number(settings, "UpAxisSign", 1) < 0 ? -1.0 : 1.0,
				Number(settings, "FrontAxisSign", 1) < 0 ? -1.0 : 1.0,
			};
			const bool each = (axes[0] | axes[1] | axes[2]) >= 0 && axes[0] < 3 && axes[1] < 3 &&
							  axes[2] < 3 && axes[0] != axes[1] && axes[1] != axes[2] && axes[0] != axes[2];
			if (!each) return SceneMatrix::Scale(unit, unit, unit);
			for (int row = 0; row < 3; row++)
				for (int column = 0; column < 3; column++)
					out.At(row, column) = axes[row] == column ? signs[row] * unit : 0.0;
			return out;
		}

		SceneMatrix TurnBy(const std::array<double, 3> &degrees, int order) {
			static constexpr int ORDERS[6][3] = {
				{0, 1, 2}, {0, 2, 1}, {1, 2, 0}, {1, 0, 2}, {2, 0, 1}, {2, 1, 0}
			};
			SceneMatrix out;
			for (const int axis : ORDERS[order >= 0 && order < 6 ? order : 0])
				out = SceneMatrix::Turn(axis, degrees[static_cast<size_t>(axis)] * DEGREES) * out;
			return out;
		}

		// The transform the FBX documentation gives, in its order: translation,
		// rotation offset, rotation pivot, pre-rotation, rotation, the inverse of
		// post-rotation, back from the pivot, then the same round for scale.
		SceneMatrix FbxReader::LocalOf(const FbxObject &model) const {
			const auto three = [&](std::string_view name, double fallback) {
				return std::array<double, 3>{
					Number(model, name, fallback, 0),
					Number(model, name, fallback, 1),
					Number(model, name, fallback, 2),
				};
			};
			const auto place = [](const std::array<double, 3> &by, double sign = 1.0) {
				return SceneMatrix::Translation(by[0] * sign, by[1] * sign, by[2] * sign);
			};
			const auto rotationPivot = three("RotationPivot", 0.0);
			const auto scalingPivot = three("ScalingPivot", 0.0);
			const auto scale = three("Lcl Scaling", 1.0);
			const int order = Choice(model, "RotationOrder", 0);
			return place(three("Lcl Translation", 0.0)) * place(three("RotationOffset", 0.0)) *
				   place(rotationPivot) * TurnBy(three("PreRotation", 0.0), 0) *
				   TurnBy(three("Lcl Rotation", 0.0), order) *
				   TurnBy(three("PostRotation", 0.0), 0).Inverse() * place(rotationPivot, -1.0) *
				   place(three("ScalingOffset", 0.0)) * place(scalingPivot) *
				   SceneMatrix::Scale(scale[0], scale[1], scale[2]) * place(scalingPivot, -1.0);
		}

		SceneMatrix FbxReader::WorldOf(int64_t model, int depth) {
			const auto known = Worlds.find(model);
			if (known != Worlds.end()) return known->second;
			SceneMatrix world;
			if (const FbxObject *object = Find(model)) {
				world = LocalOf(*object);
				const std::vector<int64_t> parents = Above(model, "Model");
				if (!parents.empty() && depth < 256) world = WorldOf(parents.front(), depth + 1) * world;
			}
			Worlds.emplace(model, world);
			return world;
		}

		bool FbxReader::ReadLayer(
			const FbxNode &geometry,
			std::string_view element,
			std::string_view values,
			std::string_view indices,
			size_t width,
			const ScenePiece &piece,
			std::vector<double> &numbers,
			std::vector<int64_t> &perCorner
		) {
			perCorner.clear();
			// The lowest numbered layer, which is the one every exporter treats as
			// the main one.
			const FbxNode *layer = nullptr;
			for (const FbxNode &child : geometry.Children)
				if (child.Name == element && (layer == nullptr || child.Integer() < layer->Integer()))
					layer = &child;
			if (layer == nullptr || !File.Reals(layer->Child(values), numbers)) return false;
			std::vector<int64_t> lookup;
			const FbxNode *reference = layer->Child("ReferenceInformationType");
			const bool indirect = reference != nullptr && reference->Text() != "Direct";
			if (indirect && !File.Integers(layer->Child(indices), lookup)) return false;
			const FbxNode *mapping = layer->Child("MappingInformationType");
			const std::string_view by = mapping == nullptr ? std::string_view{} : mapping->Text();

			const int64_t available = static_cast<int64_t>(numbers.size() / width);
			perCorner.resize(piece.CornerPoints.size());
			for (size_t face = 0; face + 1 < piece.FaceStarts.size(); face++)
				for (uint32_t corner = piece.FaceStarts[face]; corner < piece.FaceStarts[face + 1];
					 corner++) {
					int64_t at = 0;
					if (by == "ByPolygonVertex")
						at = corner;
					else if (by == "ByVertice" || by == "ByVertex")
						at = piece.CornerPoints[corner];
					else if (by == "ByPolygon")
						at = static_cast<int64_t>(face);
					else if (by != "AllSame")
						return false;
					if (indirect) {
						if (at >= static_cast<int64_t>(lookup.size())) return false;
						at = lookup[static_cast<size_t>(at)];
					}
					// An index of -1 is a corner the author left without one.
					if (at >= available) return false;
					perCorner[corner] = at < 0 ? -1 : at;
				}
			return true;
		}

		uint32_t FbxReader::JointOf(int64_t model) {
			// Up the parents in a loop, not by recursion: a chain is as long as the
			// file says.
			std::optional<uint32_t> first;
			std::optional<uint32_t> below;
			while (true) {
				const auto [entry, added] =
					Joints.try_emplace(model, static_cast<uint32_t>(Builder.Joints.size()));
				const uint32_t slot = entry->second;
				if (!first) first = slot;
				if (below) Builder.Joints[*below].Parent = static_cast<int32_t>(slot);
				// One met before has its parents, and a loop in the file ends here.
				if (!added) return *first;
				const FbxObject *object = Find(model);
				SceneJoint joint;
				joint.Name = object == nullptr ? std::string() : object->Name;
				const auto bind = Binds.find(model);
				joint.Rest = Engine * (bind != Binds.end() ? bind->second : WorldOf(model));
				Builder.Joints.push_back(std::move(joint));
				const std::vector<int64_t> parents = Above(model, "Model");
				if (parents.empty() || Builder.Joints.size() >= 65536) return *first;
				if (Find(parents.front())->Class != "LimbNode" && !Binds.contains(parents.front()))
					return *first;
				below = slot;
				model = parents.front();
			}
		}

		bool FbxReader::ReadSkin(int64_t geometry, ScenePiece &piece, ImportNote &failure) {
			for (const int64_t deformer : Below(geometry, "Deformer")) {
				const FbxObject *skin = Find(deformer);
				if (skin->Class != "Skin") continue;
				const std::vector<int64_t> clusters = Below(deformer, "Deformer");
				// Every bind first, so a joint finds its parent's.
				for (const int64_t id : clusters) {
					const std::vector<int64_t> bones = Below(id, "Model");
					std::vector<double> link;
					if (bones.empty() || !File.Reals(Find(id)->Node->Child("TransformLink"), link) ||
						link.size() != 16 || !std::all_of(link.begin(), link.end(), [](double value) {
							return std::isfinite(value);
						}))
						continue;
					SceneMatrix matrix;
					std::copy(link.begin(), link.end(), matrix.Values.begin());
					Binds.emplace(bones.front(), matrix);
				}
				for (const int64_t id : clusters) {
					const FbxObject *cluster = Find(id);
					const std::vector<int64_t> bones = Below(id, "Model");
					std::vector<int64_t> points;
					std::vector<double> weights;
					// A bone that holds nothing has no arrays.
					if (bones.empty() || !File.Integers(cluster->Node->Child("Indexes"), points) ||
						!File.Reals(cluster->Node->Child("Weights"), weights))
						continue;
					if (points.size() != weights.size()) {
						Note(
							ImportSeverity::Warning,
							cluster->Name,
							"has " + std::to_string(points.size()) + " skin indices and " +
								std::to_string(weights.size()) + " weights, and is left out"
						);
						continue;
					}
					// A cluster may be joined on many times.
					SkinWeights += points.size();
					if (SkinWeights > MAXIMUM_SKIN_WEIGHTS) {
						failure = {ImportSeverity::Error, piece.Node, TOO_MANY_SKIN_WEIGHTS};
						return false;
					}
					const uint32_t joint = JointOf(bones.front());
					for (size_t at = 0; at < points.size(); at++)
						if (points[at] >= 0 && static_cast<uint64_t>(points[at]) < piece.Points.size())
							piece.Influences.push_back(
								{static_cast<uint32_t>(points[at]), joint, static_cast<float>(weights[at])}
							);
				}
			}
			return true;
		}

		bool FbxReader::ReadShapes(int64_t geometry, ScenePiece &piece, ImportNote &failure) {
			size_t extra = 0;
			for (const int64_t deformer : Below(geometry, "Deformer")) {
				if (Find(deformer)->Class != "BlendShape") continue;
				for (const int64_t id : Below(deformer, "Deformer")) {
					const FbxObject *channel = Find(id);
					const std::vector<int64_t> shapes = Below(id, "Geometry");
					if (shapes.empty()) continue;
					if (piece.Morphs.size() >= assets::Mesh::MAXIMUM_MORPH_TARGETS) {
						extra++;
						continue;
					}
					if (shapes.size() > 1)
						Note(
							ImportSeverity::Warning,
							channel->Name,
							"has in-between shapes; only the full one is kept"
						);
					const FbxNode *shape = Find(shapes.back())->Node;
					std::vector<int64_t> points;
					std::vector<double> offsets;
					if (!File.Integers(shape->Child("Indexes"), points) ||
						!File.Reals(shape->Child("Vertices"), offsets) ||
						offsets.size() / 3 != points.size()) {
						Note(ImportSeverity::Warning, channel->Name, "is a damaged shape and is left out");
						continue;
					}
					SceneMorph morph;
					// Exporters write "mesh.shape" or "shape"; the channel's own
					// name is what an animation curve drives.
					morph.Name = channel->Name;
					double percent = Number(*channel, "DeformPercent", 0.0);
					if (const FbxNode *direct = channel->Node->Child("DeformPercent");
						direct != nullptr && !direct->Values.empty())
						percent = direct->Values.front().Number();
					morph.DefaultWeight = static_cast<float>(std::clamp(percent / 100.0, 0.0, 1.0));
					for (size_t at = 0; at < points.size(); at++) {
						if (points[at] < 0 || static_cast<uint64_t>(points[at]) >= piece.Points.size())
							continue;
						morph.Points.push_back(static_cast<uint32_t>(points[at]));
						morph.Offsets.push_back(
							{static_cast<float>(offsets[at * 3]),
							 static_cast<float>(offsets[at * 3 + 1]),
							 static_cast<float>(offsets[at * 3 + 2])}
						);
					}
					if (!Builder.AddMorph(piece, std::move(morph), failure)) return false;
				}
			}
			NoteExtraMorphs(Out, piece.Node, extra);
			return true;
		}

		std::string FbxReader::ImageOf(int64_t texture) {
			const auto known = Images.find(texture);
			if (known != Images.end()) return known->second;
			const FbxObject *object = Find(texture);
			std::string spelling;
			const auto pathOf = [](const FbxNode *node) {
				for (const char *field : {"RelativeFilename", "FileName", "Filename"})
					if (const FbxNode *path = node->Child(field); path != nullptr && !path->Text().empty())
						return std::string(path->Text());
				return std::string();
			};
			spelling = pathOf(object->Node);
			std::replace(spelling.begin(), spelling.end(), '\\', '/');
			// An absolute path names the exporting machine. Its last part is the
			// only thing that can mean something here.
			if (spelling.starts_with("/") || (spelling.size() > 1 && spelling[1] == ':'))
				spelling = spelling.substr(spelling.find_last_of('/') + 1);

			bool embedded = false;
			for (const int64_t video : Below(texture, "Video")) {
				const FbxNode *content = Find(video)->Node->Child("Content");
				if (content == nullptr || content->Text().empty()) continue;
				std::vector<std::byte> bytes;
				if (File.Version() >= 7000 && content->Text().size() > 4) {
					const std::string_view raw = content->Text();
					// The text form spells the bytes in base 64, the binary form
					// holds them.
					const bool plain = std::all_of(raw.begin(), raw.end(), [](char letter) {
						return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z') ||
							   (letter >= '0' && letter <= '9') || letter == '+' || letter == '/' ||
							   letter == '=';
					});
					if (!plain || !core::DecodeBase64(raw, bytes))
						bytes.assign(
							reinterpret_cast<const std::byte *>(raw.data()),
							reinterpret_cast<const std::byte *>(raw.data()) + raw.size()
						);
				}
				if (bytes.empty()) continue;
				if (spelling.empty()) spelling = object->Name;
				Out.Embedded.push_back({spelling, std::move(bytes)});
				embedded = true;
				break;
			}
			if (!embedded && !spelling.empty()) Out.Textures.push_back(spelling);
			Images.emplace(texture, spelling);
			return spelling;
		}

		uint32_t FbxReader::MaterialOf(int64_t id) {
			const auto known = Materials.find(id);
			if (known != Materials.end()) return known->second;
			const FbxObject &object = *Find(id);
			ImportedMaterial out;
			out.Name = object.Name;

			const double diffuse = Number(object, "DiffuseFactor", 1.0);
			for (size_t channel = 0; channel < 3; channel++) {
				out.BaseColour[channel] =
					static_cast<float>(Number(object, "DiffuseColor", 0.8, channel) * diffuse);
				out.Emissive[channel] = static_cast<float>(
					Number(object, "EmissiveColor", 0.0, channel) * Number(object, "EmissiveFactor", 1.0)
				);
			}
			// `Opacity` is the number exporters agree on. `TransparencyFactor` is
			// zero in some files for opaque and one in others.
			out.BaseColour[3] = static_cast<float>(std::clamp(Number(object, "Opacity", 1.0), 0.0, 1.0));
			// The specular model has a gloss exponent and no roughness. This is the
			// inverse of what Blender's exporter writes, and close to the usual
			// conversion for the rest.
			const double gloss = Number(object, "ShininessExponent", Number(object, "Shininess", 20.0));
			out.RoughnessFactor =
				static_cast<float>(std::clamp(1.0 - std::sqrt(std::max(gloss, 0.0)) / 10.0, 0.0, 1.0));
			out.MetalnessFactor =
				static_cast<float>(std::clamp(Number(object, "ReflectionFactor", 0.0), 0.0, 1.0));

			// Which texture slot each exporter's name means.
			struct Slot {
				std::string_view Property;
				std::string ImportedMaterial::*Whole = nullptr;
				ImportedMap ImportedMaterial::*Single = nullptr;
			};
			static const Slot SLOTS[] = {
				{"DiffuseColor", &ImportedMaterial::BaseColourMap, nullptr},
				{"Maya|baseColor", &ImportedMaterial::BaseColourMap, nullptr},
				{"Maya|TEX_color_map", &ImportedMaterial::BaseColourMap, nullptr},
				{"3dsMax|Parameters|base_color_map", &ImportedMaterial::BaseColourMap, nullptr},
				{"NormalMap", &ImportedMaterial::NormalMap, nullptr},
				{"Maya|normalCamera", &ImportedMaterial::NormalMap, nullptr},
				{"Maya|TEX_normal_map", &ImportedMaterial::NormalMap, nullptr},
				{"3dsMax|Parameters|bump_map", &ImportedMaterial::NormalMap, nullptr},
				{"EmissiveColor", &ImportedMaterial::EmissiveMap, nullptr},
				{"Maya|emissionColor", &ImportedMaterial::EmissiveMap, nullptr},
				{"Maya|TEX_emissive_map", &ImportedMaterial::EmissiveMap, nullptr},
				{"3dsMax|Parameters|emit_color_map", &ImportedMaterial::EmissiveMap, nullptr},
				{"ShininessExponent", nullptr, &ImportedMaterial::Roughness},
				{"Maya|specularRoughness", nullptr, &ImportedMaterial::Roughness},
				{"Maya|TEX_roughness_map", nullptr, &ImportedMaterial::Roughness},
				{"3dsMax|Parameters|roughness_map", nullptr, &ImportedMaterial::Roughness},
				{"ReflectionFactor", nullptr, &ImportedMaterial::Metalness},
				{"Maya|metalness", nullptr, &ImportedMaterial::Metalness},
				{"Maya|TEX_metallic_map", nullptr, &ImportedMaterial::Metalness},
				{"3dsMax|Parameters|metalness_map", nullptr, &ImportedMaterial::Metalness},
				{"Maya|TEX_ao_map", nullptr, &ImportedMaterial::Occlusion},
				{"3dsMax|Parameters|ao_map", nullptr, &ImportedMaterial::Occlusion},
				{"DisplacementColor", nullptr, &ImportedMaterial::Height},
			};
			if (const auto links = Children.find(id); links != Children.end())
				for (const FbxLink &link : links->second) {
					const FbxObject *source = Find(link.Other);
					if (source == nullptr || link.Property.empty()) continue;
					if (source->Node->Name != "Texture") {
						if (source->Node->Name == "LayeredTexture")
							Note(
								ImportSeverity::Warning,
								out.Name,
								std::string(link.Property) +
									" uses a layered texture; flatten it to one image"
							);
						continue;
					}
					if (link.Property == "TransparentColor" || link.Property == "TransparencyFactor") {
						out.Alpha = ImportedAlpha::Cutout;
						(void)ImageOf(link.Other);
						continue;
					}
					const Slot *slot = std::find_if(std::begin(SLOTS), std::end(SLOTS), [&](const Slot &row) {
						return row.Property == link.Property;
					});
					if (slot == std::end(SLOTS)) {
						Note(
							ImportSeverity::Warning,
							out.Name,
							"texture slot '" + std::string(link.Property) +
								"' has no place in the engine's material"
						);
						continue;
					}
					const std::string image = ImageOf(link.Other);
					if (slot->Whole != nullptr)
						out.*(slot->Whole) = image;
					else
						(out.*(slot->Single)).Image = image;
				}
			// A mapped channel replaces its number, which exporters leave at
			// whatever it was.
			if (!out.BaseColourMap.empty()) std::fill(out.BaseColour, out.BaseColour + 3, 1.0f);
			if (!out.EmissiveMap.empty()) std::fill(out.Emissive, out.Emissive + 3, 1.0f);
			if (!out.Roughness.Image.empty()) out.RoughnessFactor = 1.0f;
			if (!out.Metalness.Image.empty()) out.MetalnessFactor = 1.0f;
			if (out.BaseColour[3] < 1.0f) out.Alpha = ImportedAlpha::Blend;

			const uint32_t slot = static_cast<uint32_t>(Out.Materials.size());
			Out.Materials.push_back(std::move(out));
			Materials.emplace(id, slot);
			return slot;
		}

		bool FbxReader::ReadMesh(int64_t geometryId, int64_t modelId, ImportNote &failure) {
			const FbxNode &geometry = *Find(geometryId)->Node;
			const FbxObject &model = *Find(modelId);
			ScenePiece piece;
			piece.Node = model.Name;
			const auto refuse = [&](std::string reason) {
				failure = {ImportSeverity::Error, piece.Node, std::move(reason)};
				return false;
			};

			std::vector<double> numbers;
			if (!File.Reals(geometry.Child("Vertices"), numbers) || numbers.size() % 3 != 0)
				return refuse("its Vertices array is missing or damaged");
			if (numbers.size() / 3 > MAXIMUM_IMPORTED_VERTICES)
				return refuse("more vertices than a mesh holds");
			piece.Points.resize(numbers.size() / 3);
			for (size_t at = 0; at < numbers.size(); at++)
				piece.Points[at / 3][at % 3] = static_cast<float>(numbers[at]);

			std::vector<int64_t> corners;
			if (!File.Integers(geometry.Child("PolygonVertexIndex"), corners))
				return refuse("its PolygonVertexIndex array is missing or damaged");
			if (corners.size() > MAXIMUM_IMPORTED_INDICES)
				return refuse("more face corners than a mesh holds");
			piece.FaceStarts.push_back(0);
			for (const int64_t corner : corners) {
				// The last corner of a face is stored as its complement.
				const int64_t point = corner < 0 ? ~corner : corner;
				if (point < 0 || static_cast<uint64_t>(point) >= piece.Points.size())
					return refuse(
						"face corner " + std::to_string(piece.CornerPoints.size()) + " names vertex " +
						std::to_string(point) + " of " + std::to_string(piece.Points.size())
					);
				piece.CornerPoints.push_back(static_cast<uint32_t>(point));
				if (corner < 0) piece.FaceStarts.push_back(static_cast<uint32_t>(piece.CornerPoints.size()));
			}
			if (piece.FaceStarts.back() != piece.CornerPoints.size())
				return refuse("its last face never ends");

			std::vector<int64_t> perCorner;
			const auto readable = [&](std::string_view element) {
				if (geometry.Child(element) != nullptr)
					Note(
						ImportSeverity::Warning,
						piece.Node,
						std::string(element) + " is damaged and is left out"
					);
			};
			if (ReadLayer(
					geometry, "LayerElementNormal", "Normals", "NormalsIndex", 3, piece, numbers, perCorner
				)) {
				piece.CornerNormals.resize(perCorner.size());
				for (size_t corner = 0; corner < perCorner.size(); corner++)
					for (size_t axis = 0; axis < 3 && perCorner[corner] >= 0; axis++)
						piece.CornerNormals[corner][axis] =
							static_cast<float>(numbers[static_cast<size_t>(perCorner[corner]) * 3 + axis]);
			} else {
				readable("LayerElementNormal");
				if (ReadLayer(
						geometry,
						"LayerElementSmoothing",
						"Smoothing",
						"SmoothingIndex",
						1,
						piece,
						numbers,
						perCorner
					))
					for (size_t face = 0; face + 1 < piece.FaceStarts.size(); face++) {
						const uint32_t first = piece.FaceStarts[face];
						const int64_t at = first < perCorner.size() ? perCorner[first] : -1;
						piece.FaceFlat.push_back(at >= 0 && numbers[static_cast<size_t>(at)] == 0.0 ? 1 : 0);
					}
			}
			if (ReadLayer(geometry, "LayerElementUV", "UV", "UVIndex", 2, piece, numbers, perCorner)) {
				piece.CornerTexCoords.resize(perCorner.size());
				for (size_t corner = 0; corner < perCorner.size(); corner++) {
					if (perCorner[corner] < 0) continue;
					const size_t at = static_cast<size_t>(perCorner[corner]) * 2;
					// `v` runs up in FBX and down in the engine.
					piece.CornerTexCoords[corner] = {
						static_cast<float>(numbers[at]), static_cast<float>(1.0 - numbers[at + 1])
					};
				}
			} else {
				readable("LayerElementUV");
			}

			for (const int64_t material : Below(modelId, "Material"))
				piece.Materials.push_back(MaterialOf(material));
			// The material layer holds the slot itself, so its values are the
			// indices and there is nothing behind them.
			if (piece.Materials.size() > 1) {
				const FbxNode *layer = geometry.Child("LayerElementMaterial");
				std::vector<int64_t> slots;
				if (layer != nullptr && File.Integers(layer->Child("Materials"), slots)) {
					const FbxNode *mapping = layer->Child("MappingInformationType");
					const bool each = mapping != nullptr && mapping->Text() == "ByPolygon";
					const size_t faces = piece.FaceStarts.size() - 1;
					if (each && slots.size() < faces) {
						readable("LayerElementMaterial");
					} else if (!slots.empty()) {
						piece.FaceMaterials.resize(faces);
						for (size_t face = 0; face < faces; face++)
							piece.FaceMaterials[face] =
								static_cast<uint32_t>(std::clamp<int64_t>(slots[each ? face : 0], 0, 65535));
					}
				}
			}

			const auto three = [&](std::string_view name, double fallback) {
				return std::array<double, 3>{
					Number(model, name, fallback, 0),
					Number(model, name, fallback, 1),
					Number(model, name, fallback, 2),
				};
			};
			const auto moved = three("GeometricTranslation", 0.0);
			const auto scaled = three("GeometricScaling", 1.0);
			piece.Transform = Engine * WorldOf(modelId) *
							  SceneMatrix::Translation(moved[0], moved[1], moved[2]) *
							  TurnBy(three("GeometricRotation", 0.0), 0) *
							  SceneMatrix::Scale(scaled[0], scaled[1], scaled[2]);
			return ReadSkin(geometryId, piece, failure) && ReadShapes(geometryId, piece, failure) &&
				   Builder.Add(piece, failure);
		}

		bool FbxReader::Run(ImportNote &failure) {
			if (!Index(failure)) return false;
			Engine = FileToEngine();
			size_t meshes = 0;
			for (const int64_t id : Order) {
				const FbxObject &object = *Find(id);
				if (object.Node->Name != "Model") continue;
				if (Number(object, "Visibility", 1.0) == 0.0 || Number(object, "Show", 1.0) == 0.0) {
					Note(ImportSeverity::Info, object.Name, "is hidden and is left out");
					continue;
				}
				for (const int64_t geometry : Below(id, "Geometry")) {
					if (Find(geometry)->Class != "Mesh") {
						Note(
							ImportSeverity::Warning,
							object.Name,
							"is a " + std::string(Find(geometry)->Class) + " surface; convert it to a mesh"
						);
						continue;
					}
					meshes++;
					if (!ReadMesh(geometry, id, failure)) return false;
				}
			}
			if (meshes == 0) {
				failure = {ImportSeverity::Error, {}, "holds no mesh"};
				return false;
			}
			return Builder.Finish(Out, failure);
		}
	}

	bool ReadFbx(std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure) {
		detail::FbxFile file;
		std::string reason;
		if (!file.Open(bytes, reason)) {
			failure = {ImportSeverity::Error, {}, reason};
			return false;
		}
		ImportedModel model;
		if (!FbxReader(file, model).Run(failure)) return false;
		out = std::move(model);
		return true;
	}
}
