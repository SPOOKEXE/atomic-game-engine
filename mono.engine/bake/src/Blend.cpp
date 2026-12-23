#include "BlendFile.hpp"
#include "Importers.hpp"
#include "SceneBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>

namespace engine::bake {

	namespace {
		using namespace detail;

		// Numbers the file stores and Blender fixes. A value that is saved keeps
		// its meaning for ever, which is why these can be written down when no
		// offset can.
		constexpr int64_t OBJECT_MESH = 1;
		constexpr int64_t OBJECT_ARMATURE = 25;
		constexpr int64_t OBJECT_HIDDEN_IN_RENDER = 1 << 2;
		constexpr int64_t OBJECT_INSTANCES_COLLECTION = 1 << 8;
		constexpr int64_t COLLECTION_HIDDEN_IN_RENDER = 1 << 3;
		constexpr int64_t PARENT_TYPE_MASK = 15;
		constexpr int64_t PARENT_ARMATURE = 4;
		constexpr int64_t PARENT_BONE = 7;
		constexpr int64_t FACE_SMOOTH = 1 << 0;
		constexpr int64_t EDGE_SHARP = 1 << 9;
		constexpr int64_t MESH_AUTO_SMOOTH = 1 << 5;
		constexpr int64_t IMAGE_GENERATED = 4;

		// `CustomDataLayer::type`.
		constexpr int64_t LAYER_VERTICES = 0;
		constexpr int64_t LAYER_WEIGHTS = 2;
		constexpr int64_t LAYER_EDGES = 3;
		constexpr int64_t LAYER_INTEGER = 11;
		constexpr int64_t LAYER_TEXCOORD = 16;
		constexpr int64_t LAYER_FACES = 25;
		constexpr int64_t LAYER_CORNERS = 26;
		constexpr int64_t LAYER_CUSTOM_NORMAL = 41;
		constexpr int64_t LAYER_INTEGER_PAIR = 46;
		constexpr int64_t LAYER_FLOAT3 = 48;
		constexpr int64_t LAYER_FLOAT2 = 49;
		constexpr int64_t LAYER_BOOLEAN = 50;

		// `Attribute::data_type` and `Attribute::domain`, a different table.
		constexpr int64_t ATTRIBUTE_BOOLEAN = 0;
		constexpr int64_t ATTRIBUTE_INTEGER = 3;
		constexpr int64_t ATTRIBUTE_INTEGER_PAIR = 4;
		constexpr int64_t ATTRIBUTE_FLOAT2 = 6;
		constexpr int64_t ATTRIBUTE_FLOAT3 = 7;
		constexpr int64_t DOMAIN_POINT = 0;
		constexpr int64_t DOMAIN_EDGE = 1;
		constexpr int64_t DOMAIN_FACE = 2;
		constexpr int64_t DOMAIN_CORNER = 3;

		// How deep collections and their instances may nest, and how many objects
		// one file may place. A collection holding itself is refused by Blender,
		// not by the format.
		constexpr int MAXIMUM_NESTING = 24;
		constexpr size_t MAXIMUM_PLACED = 65536;

		// A named run of numbers from any of the three layouts. `Single` is one
		// value standing for every element.
		struct Layer {
			const BlendBlock *Block = nullptr;
			bool Single = false;

			explicit operator bool() const {
				return Block != nullptr;
			}
			uint64_t At(uint64_t index) const {
				return Single ? 0 : index;
			}
		};

		std::string NameOf(const BlendView &datablock) {
			// The first two letters are the datablock's kind.
			const std::string full = datablock.Inner("id").Text("name");
			return full.size() > 2 ? full.substr(2) : std::string();
		}

		class BlendReader {
		  public:
			BlendReader(const BlendFile &file, ImportedModel &out) : File(file), Out(out) {}

			bool Run(ImportNote &failure);

		  private:
			struct Placed {
				BlendView Object;
				SceneMatrix World;
			};

			void Collect(const BlendView &scene);
			void CollectFrom(const BlendView &collection, const SceneMatrix &prefix, int depth);
			void Place(const BlendView &object, const SceneMatrix &prefix, int depth);
			SceneMatrix WorldOf(const BlendView &object, int depth = 0);
			SceneMatrix LocalOf(const BlendView &object) const;

			bool ReadObject(const Placed &placed, ImportNote &failure);
			bool ReadGeometry(const BlendView &mesh, ScenePiece &piece, ImportNote &failure);
			void ReadSmoothing(const BlendView &mesh, ScenePiece &piece);
			bool
			ReadRig(const BlendView &object, const BlendView &mesh, ScenePiece &piece, ImportNote &failure);
			bool ReadShapes(const BlendView &mesh, ScenePiece &piece, ImportNote &failure);
			const std::map<std::string, uint32_t> &JointsOf(const BlendView &armature);
			uint32_t MaterialOf(const BlendView &material);
			void ReadNodes(const BlendView &material, ImportedMaterial &out);
			std::string ImageOf(const BlendView &image);
			// The surface of a slot with no material in it.
			uint32_t DefaultMaterial();

			Layer Find(
				const BlendView &mesh,
				const std::string &name,
				const std::string &legacy,
				int64_t layerType,
				int64_t attributeType,
				int64_t domain
			) const;
			// The layer of a type an author marked for rendering, or the first.
			const BlendBlock *Typed(const BlendView &mesh, const std::string &set, int64_t type) const;

			void Note(ImportSeverity severity, std::string node, std::string reason) {
				Out.Notes.push_back({severity, std::move(node), std::move(reason)});
			}

			const BlendFile &File;
			ImportedModel &Out;
			SceneBuilder Builder;
			std::vector<Placed> Objects;
			std::map<uint64_t, SceneMatrix> Worlds;
			std::map<uint64_t, uint32_t> Materials;
			std::map<uint64_t, std::string> Images;
			std::map<uint64_t, std::map<std::string, uint32_t>> Rigs;
			std::set<std::string> EmbeddedNames;
			// Skin weights the objects read so far say they hold.
			uint64_t SkinWeights = 0;
			// Where each corner of the piece being read stood in the file, or empty
			// when the order is the file's.
			std::vector<uint32_t> CornerSource;
			std::optional<uint32_t> Unassigned;
		};

		SceneMatrix MatrixOf(const BlendView &view, const std::string &field) {
			SceneMatrix out;
			for (uint32_t at = 0; at < 16; at++)
				out.Values[at] = view.Number(field, out.Values[at], at);
			return out;
		}

		// Blender is Z up and the engine is Y up. A turn, not a mirror, and the
		// one Blender's own glTF exporter makes.
		SceneMatrix ToEngine() {
			SceneMatrix out;
			out.Values = {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1};
			return out;
		}

		SceneMatrix FromQuaternion(double w, double x, double y, double z) {
			const double length = std::sqrt(w * w + x * x + y * y + z * z);
			SceneMatrix out;
			if (!(length > 1e-12)) return out;
			w /= length;
			x /= length;
			y /= length;
			z /= length;
			out.At(0, 0) = 1 - 2 * (y * y + z * z);
			out.At(0, 1) = 2 * (x * y - w * z);
			out.At(0, 2) = 2 * (x * z + w * y);
			out.At(1, 0) = 2 * (x * y + w * z);
			out.At(1, 1) = 1 - 2 * (x * x + z * z);
			out.At(1, 2) = 2 * (y * z - w * x);
			out.At(2, 0) = 2 * (x * z - w * y);
			out.At(2, 1) = 2 * (y * z + w * x);
			out.At(2, 2) = 1 - 2 * (x * x + y * y);
			return out;
		}

		SceneMatrix BlendReader::LocalOf(const BlendView &object) const {
			double scale[3], place[3];
			for (uint32_t axis = 0; axis < 3; axis++) {
				scale[axis] = object.Number("size", 1.0, axis) * object.Number("dscale", 1.0, axis);
				place[axis] = object.Number("loc", 0.0, axis) + object.Number("dloc", 0.0, axis);
			}
			SceneMatrix turn;
			const int64_t mode = object.Integer("rotmode");
			if (mode > 0) {
				// Which axis turns first, second and third, by order number.
				static constexpr int ORDERS[7][3] = {
					{0, 1, 2}, {0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}
				};
				const auto &order = ORDERS[mode <= 6 ? mode : 1];
				for (const int axis : order) {
					const double angle = object.Number("rot", 0.0, static_cast<uint32_t>(axis)) +
										 object.Number("drot", 0.0, static_cast<uint32_t>(axis));
					turn = SceneMatrix::Turn(axis, angle) * turn;
				}
			} else if (mode == 0) {
				const auto part = [&object](const char *field, uint32_t at) {
					return object.Number(field, at == 0 ? 1.0 : 0.0, at);
				};
				turn =
					FromQuaternion(part("dquat", 0), part("dquat", 1), part("dquat", 2), part("dquat", 3)) *
					FromQuaternion(part("quat", 0), part("quat", 1), part("quat", 2), part("quat", 3));
			} else {
				const auto about = [&object](const char *axis, const char *angle) {
					const double x = object.Number(axis, 0.0, 0);
					const double y = object.Number(axis, 0.0, 1);
					const double z = object.Number(axis, 0.0, 2);
					const double length = std::sqrt(x * x + y * y + z * z);
					if (!(length > 1e-12)) return SceneMatrix{};
					const double half = object.Number(angle) * 0.5;
					const double sine = std::sin(half) / length;
					return FromQuaternion(std::cos(half), x * sine, y * sine, z * sine);
				};
				turn = about("drotAxis", "drotAngle") * about("rotAxis", "rotAngle");
			}
			return SceneMatrix::Translation(place[0], place[1], place[2]) * turn *
				   SceneMatrix::Scale(scale[0], scale[1], scale[2]);
		}

		SceneMatrix BlendReader::WorldOf(const BlendView &object, int depth) {
			const auto known = Worlds.find(object.Address());
			if (known != Worlds.end()) return known->second;
			SceneMatrix world;
			if (object.Has("obmat")) {
				// Before 4.0 the file kept the evaluated matrix, constraints and
				// all, which is better than anything rebuilt from the parts.
				world = MatrixOf(object, "obmat");
			} else {
				world = LocalOf(object);
				const BlendView parent = object.Follow("parent");
				if (parent && depth < 256) {
					if ((object.Integer("partype") & PARENT_TYPE_MASK) == PARENT_BONE)
						Note(
							ImportSeverity::Warning,
							NameOf(object),
							"is parented to a bone, and is placed by the armature instead"
						);
					world = WorldOf(parent, depth + 1) * MatrixOf(object, "parentinv") * world;
				}
				if (!object.List("constraints").empty())
					Note(ImportSeverity::Warning, NameOf(object), "has constraints, which are not evaluated");
			}
			Worlds.emplace(object.Address(), world);
			return world;
		}

		void BlendReader::Place(const BlendView &object, const SceneMatrix &prefix, int depth) {
			if (!object || object.TypeName() != "Object" || Objects.size() >= MAXIMUM_PLACED) return;
			const char *visibility = object.Has("visibility_flag") ? "visibility_flag" : "restrictflag";
			if ((object.Integer(visibility) & OBJECT_HIDDEN_IN_RENDER) != 0) {
				Note(ImportSeverity::Info, NameOf(object), "is hidden from renders and is left out");
				return;
			}
			const SceneMatrix world = prefix * WorldOf(object);
			if (object.Integer("type") == OBJECT_MESH) Objects.push_back({object, world});
			if ((object.Integer("transflag") & OBJECT_INSTANCES_COLLECTION) == 0) return;
			const BlendView collection =
				object.Follow(object.Has("instance_collection") ? "instance_collection" : "dup_group");
			if (!collection) return;
			const SceneMatrix offset = SceneMatrix::Translation(
				-collection.Number("dupli_ofs", 0.0, 0),
				-collection.Number("dupli_ofs", 0.0, 1),
				-collection.Number("dupli_ofs", 0.0, 2)
			);
			CollectFrom(collection, world * offset, depth + 1);
		}

		void BlendReader::CollectFrom(const BlendView &collection, const SceneMatrix &prefix, int depth) {
			if (!collection || depth > MAXIMUM_NESTING || Objects.size() >= MAXIMUM_PLACED) return;
			if ((collection.Integer("flag") & COLLECTION_HIDDEN_IN_RENDER) != 0) {
				Note(ImportSeverity::Info, NameOf(collection), "is hidden from renders and is left out");
				return;
			}
			for (const BlendView &member : collection.List("gobject"))
				Place(member.Follow("ob"), prefix, depth);
			for (const BlendView &child : collection.List("children"))
				CollectFrom(child.Follow("collection"), prefix, depth + 1);
		}

		void BlendReader::Collect(const BlendView &scene) {
			if (const BlendView master = scene.Follow("master_collection")) {
				CollectFrom(master, {}, 0);
			} else {
				// Before 2.80 a scene listed its objects directly.
				for (const BlendView &base : scene.List("base"))
					Place(base.Follow("object"), {}, 0);
			}
			// An object linked into two collections is one object.
			std::set<std::pair<uint64_t, std::array<double, 16>>> seen;
			std::erase_if(Objects, [&seen](const Placed &placed) {
				return !seen.emplace(placed.Object.Address(), placed.World.Values).second;
			});
		}

		const BlendBlock *
		BlendReader::Typed(const BlendView &mesh, const std::string &set, int64_t type) const {
			const BlendView data = mesh.Inner(set);
			const BlendBlock *layers = data.Block("layers");
			if (layers == nullptr) return nullptr;
			const int64_t total = data.Integer("totlayer");
			int64_t render = -1;
			int64_t position = 0;
			const BlendBlock *first = nullptr;
			for (int64_t index = 0; index < total; index++) {
				const BlendView layer =
					File.Element(*layers, "CustomDataLayer", static_cast<uint64_t>(index));
				if (!layer) break;
				if (layer.Integer("type", -1) != type) continue;
				if (render < 0) render = layer.Integer("active_rnd");
				if (first == nullptr) first = layer.Block("data");
				if (position++ == render) return layer.Block("data");
			}
			return first;
		}

		Layer BlendReader::Find(
			const BlendView &mesh,
			const std::string &name,
			const std::string &legacy,
			int64_t layerType,
			int64_t attributeType,
			int64_t domain
		) const {
			const BlendView storage = mesh.Inner("attribute_storage");
			if (const BlendBlock *attributes = storage.Block("dna_attributes")) {
				const int64_t total = storage.Integer("dna_attributes_num");
				for (int64_t index = 0; index < total; index++) {
					const BlendView attribute =
						File.Element(*attributes, "Attribute", static_cast<uint64_t>(index));
					if (!attribute) break;
					const BlendBlock *text = attribute.Block("name");
					if (text == nullptr || File.Text(*text) != name) continue;
					if (attribute.Integer("data_type", -1) != attributeType ||
						attribute.Integer("domain", -1) != domain)
						return {};
					const BlendView held = attribute.Follow("data");
					return {
						held.Block("data"),
						held.TypeName() == "AttributeSingle" || held.Integer("is_single") != 0
					};
				}
			}
			const BlendView data = mesh.Inner(legacy);
			const BlendBlock *layers = data.Block("layers");
			if (layers == nullptr) return {};
			const int64_t total = data.Integer("totlayer");
			for (int64_t index = 0; index < total; index++) {
				const BlendView layer =
					File.Element(*layers, "CustomDataLayer", static_cast<uint64_t>(index));
				if (!layer) break;
				if (layer.Integer("type", -1) == layerType && layer.Text("name") == name)
					return {layer.Block("data"), false};
			}
			return {};
		}

		bool BlendReader::ReadGeometry(const BlendView &mesh, ScenePiece &piece, ImportNote &failure) {
			const auto refuse = [&](std::string reason) {
				failure = {ImportSeverity::Error, piece.Node, std::move(reason)};
				return false;
			};
			const int64_t points = mesh.Integer("totvert");
			const int64_t faces = mesh.Integer("totpoly");
			const int64_t corners = mesh.Integer("totloop");
			if (points < 0 || faces < 0 || corners < 0 ||
				static_cast<uint64_t>(points) > MAXIMUM_IMPORTED_VERTICES ||
				static_cast<uint64_t>(corners) > MAXIMUM_IMPORTED_INDICES ||
				static_cast<uint64_t>(faces) > MAXIMUM_IMPORTED_INDICES)
				return refuse("states more geometry than a mesh holds");
			if (faces == 0 || corners == 0) {
				if (mesh.Integer("totface") > 0)
					return refuse("was saved before Blender 2.63; open and save it in a later version");
				return true;
			}
			const uint64_t pointCount = static_cast<uint64_t>(points);
			const uint64_t faceCount = static_cast<uint64_t>(faces);
			const uint64_t cornerCount = static_cast<uint64_t>(corners);
			const auto holds = [](const Layer &layer, uint64_t count, size_t bytesEach) {
				return layer && layer.Block->Length / bytesEach >= (layer.Single ? 1 : count);
			};
			// An array of the older structures: a layer of its type, or the direct
			// pointer that came before layers.
			const auto structures = [&](const char *set,
										int64_t type,
										const char *direct,
										const char *name,
										uint64_t count) -> const BlendBlock * {
				const BlendStruct *layout = File.Structure(name);
				if (layout == nullptr || layout->Size == 0) return nullptr;
				const BlendBlock *block = Typed(mesh, set, type);
				if (block == nullptr) block = mesh.Block(direct);
				return block != nullptr && block->Length / layout->Size >= count ? block : nullptr;
			};

			// Every size is checked against the block it came from before anything
			// is allocated for it.
			const Layer position =
				Find(mesh, "position", "vdata", LAYER_FLOAT3, ATTRIBUTE_FLOAT3, DOMAIN_POINT);
			if (holds(position, pointCount, 12)) {
				piece.Points.resize(pointCount);
				for (uint64_t at = 0; at < pointCount; at++)
					for (uint64_t axis = 0; axis < 3; axis++)
						piece.Points[at][axis] = File.Real(*position.Block, position.At(at) * 3 + axis);
			} else if (const BlendBlock *vertices =
						   structures("vdata", LAYER_VERTICES, "mvert", "MVert", pointCount)) {
				piece.Points.resize(pointCount);
				for (uint64_t at = 0; at < pointCount; at++) {
					const BlendView vertex = File.Element(*vertices, "MVert", at);
					for (uint32_t axis = 0; axis < 3; axis++)
						piece.Points[at][axis] = static_cast<float>(vertex.Number("co", 0.0, axis));
				}
			} else {
				return refuse("holds no vertex positions this can find");
			}

			const Layer corner =
				Find(mesh, ".corner_vert", "ldata", LAYER_INTEGER, ATTRIBUTE_INTEGER, DOMAIN_CORNER);
			if (holds(corner, cornerCount, 4)) {
				piece.CornerPoints.resize(cornerCount);
				for (uint64_t at = 0; at < cornerCount; at++)
					piece.CornerPoints[at] = static_cast<uint32_t>(File.Word(*corner.Block, corner.At(at)));
			} else if (const BlendBlock *loops =
						   structures("ldata", LAYER_CORNERS, "mloop", "MLoop", cornerCount)) {
				piece.CornerPoints.resize(cornerCount);
				for (uint64_t at = 0; at < cornerCount; at++)
					piece.CornerPoints[at] =
						static_cast<uint32_t>(File.Element(*loops, "MLoop", at).Integer("v"));
			} else {
				return refuse("holds no face corners this can find");
			}

			piece.FaceMaterials.assign(faceCount, 0);
			const BlendBlock *offsets = mesh.Block("poly_offset_indices");
			const BlendBlock *polygons = nullptr;
			if (offsets != nullptr && offsets->Length / 4 >= faceCount + 1) {
				piece.FaceStarts.resize(faceCount + 1);
				for (uint64_t at = 0; at <= faceCount; at++)
					piece.FaceStarts[at] = static_cast<uint32_t>(File.Word(*offsets, at));
			} else if ((polygons = structures("pdata", LAYER_FACES, "mpoly", "MPoly", faceCount)) !=
					   nullptr) {
				// Polygons name their own runs, which may leave gaps or overlap, so
				// the corners are laid out again in face order.
				std::vector<uint32_t> ordered;
				std::vector<uint32_t> source;
				ordered.reserve(cornerCount);
				piece.FaceStarts.assign(1, 0);
				for (uint64_t at = 0; at < faceCount; at++) {
					const BlendView face = File.Element(*polygons, "MPoly", at);
					const int64_t start = face.Integer("loopstart");
					const int64_t total = face.Integer("totloop");
					if (start < 0 || total < 0 || start > corners || total > corners - start ||
						ordered.size() + static_cast<uint64_t>(total) > cornerCount)
						return refuse("face " + std::to_string(at) + " names corners that are not there");
					for (int64_t each = 0; each < total; each++) {
						ordered.push_back(piece.CornerPoints[static_cast<size_t>(start + each)]);
						source.push_back(static_cast<uint32_t>(start + each));
					}
					piece.FaceStarts.push_back(static_cast<uint32_t>(ordered.size()));
					piece.FaceFlat.push_back((face.Integer("flag") & FACE_SMOOTH) == 0 ? 1 : 0);
					piece.FaceMaterials[at] =
						static_cast<uint32_t>(std::max<int64_t>(face.Integer("mat_nr"), 0));
				}
				piece.CornerPoints = std::move(ordered);
				CornerSource = std::move(source);
			} else {
				return refuse("holds no faces this can find");
			}

			if (const Layer material =
					Find(mesh, "material_index", "pdata", LAYER_INTEGER, ATTRIBUTE_INTEGER, DOMAIN_FACE);
				holds(material, faceCount, 4))
				for (uint64_t at = 0; at < faceCount; at++)
					piece.FaceMaterials[at] =
						static_cast<uint32_t>(std::max(File.Word(*material.Block, material.At(at)), 0));
			if (const Layer sharp =
					Find(mesh, "sharp_face", "pdata", LAYER_BOOLEAN, ATTRIBUTE_BOOLEAN, DOMAIN_FACE);
				holds(sharp, faceCount, 1)) {
				piece.FaceFlat.resize(faceCount);
				for (uint64_t at = 0; at < faceCount; at++)
					piece.FaceFlat[at] = File.Byte(*sharp.Block, sharp.At(at)) != 0 ? 1 : 0;
			}

			// `v` runs up in Blender and down in the engine.
			const auto put = [&piece](uint64_t at, double u, double v) {
				piece.CornerTexCoords[at] = {static_cast<float>(u), static_cast<float>(1.0 - v)};
			};
			const uint64_t kept = piece.CornerPoints.size();
			const auto from = [this](uint64_t at) { return CornerSource.empty() ? at : CornerSource[at]; };
			std::string chosen;
			for (const char *field : {"default_uv_map_attribute", "active_uv_map_attribute"})
				if (const BlendBlock *text = mesh.Block(field); text != nullptr && chosen.empty())
					chosen = File.Text(*text);
			Layer coordinates;
			if (!chosen.empty())
				coordinates = Find(mesh, chosen, "ldata", LAYER_FLOAT2, ATTRIBUTE_FLOAT2, DOMAIN_CORNER);
			if (!coordinates) coordinates = {Typed(mesh, "ldata", LAYER_FLOAT2), false};
			if (holds(coordinates, cornerCount, 8)) {
				piece.CornerTexCoords.resize(kept);
				for (uint64_t at = 0; at < kept; at++) {
					const uint64_t index = coordinates.At(from(at)) * 2;
					put(at, File.Real(*coordinates.Block, index), File.Real(*coordinates.Block, index + 1));
				}
			} else if (const BlendBlock *legacy =
						   structures("ldata", LAYER_TEXCOORD, "mloopuv", "MLoopUV", cornerCount)) {
				piece.CornerTexCoords.resize(kept);
				for (uint64_t at = 0; at < kept; at++) {
					const BlendView value = File.Element(*legacy, "MLoopUV", from(at));
					put(at, value.Number("uv", 0.0, 0), value.Number("uv", 0.0, 1));
				}
			}
			ReadSmoothing(mesh, piece);
			return true;
		}

		void BlendReader::ReadSmoothing(const BlendView &mesh, ScenePiece &piece) {
			const int64_t edges = mesh.Integer("totedge");
			const auto add = [&piece](uint32_t a, uint32_t b) {
				piece.SharpEdges.push_back({std::min(a, b), std::max(a, b)});
			};
			const Layer ends =
				Find(mesh, ".edge_verts", "edata", LAYER_INTEGER_PAIR, ATTRIBUTE_INTEGER_PAIR, DOMAIN_EDGE);
			const Layer marked =
				Find(mesh, "sharp_edge", "edata", LAYER_BOOLEAN, ATTRIBUTE_BOOLEAN, DOMAIN_EDGE);
			if (edges > 0 && ends && marked) {
				const uint64_t whole =
					std::min<uint64_t>(static_cast<uint64_t>(edges), ends.Block->Length / 8);
				for (uint64_t at = 0; at < whole; at++)
					if (File.Byte(*marked.Block, marked.At(at)) != 0)
						add(static_cast<uint32_t>(File.Word(*ends.Block, at * 2)),
							static_cast<uint32_t>(File.Word(*ends.Block, at * 2 + 1)));
			} else if (const BlendStruct *layout = File.Structure("MEdge"); edges > 0 && layout != nullptr) {
				const BlendBlock *block = Typed(mesh, "edata", LAYER_EDGES);
				if (block == nullptr) block = mesh.Block("medge");
				if (block != nullptr && layout->Size != 0) {
					const uint64_t whole =
						std::min<uint64_t>(static_cast<uint64_t>(edges), block->Length / layout->Size);
					for (uint64_t at = 0; at < whole; at++) {
						const BlendView edge = File.Element(*block, "MEdge", at);
						if ((edge.Integer("flag") & EDGE_SHARP) != 0)
							add(static_cast<uint32_t>(edge.Integer("v1")),
								static_cast<uint32_t>(edge.Integer("v2")));
					}
				}
			}
			std::sort(piece.SharpEdges.begin(), piece.SharpEdges.end());
			// The angle stood in the mesh until 4.1 made it a modifier. Marked
			// edges counted only while it was on.
			if (File.Version() < 401) {
				if ((mesh.Integer("flag") & MESH_AUTO_SMOOTH) != 0)
					piece.SmoothAngle = mesh.Number("smoothresh", 4.0);
				else
					piece.SharpEdges.clear();
			}
			const bool authored = Typed(mesh, "ldata", LAYER_CUSTOM_NORMAL) != nullptr ||
								  Find(mesh, "custom_normal", "ldata", -1, ATTRIBUTE_FLOAT3, DOMAIN_CORNER);
			if (authored)
				Note(
					ImportSeverity::Warning,
					piece.Node,
					"has custom normals, which are rebuilt from its smooth and sharp marks"
				);
		}

		const std::map<std::string, uint32_t> &BlendReader::JointsOf(const BlendView &armature) {
			const auto known = Rigs.find(armature.Address());
			if (known != Rigs.end()) return known->second;
			std::map<std::string, uint32_t> slots;
			const SceneMatrix world = ToEngine() * WorldOf(armature);
			// Depth first over the bone tree, with the depth held in a list so a
			// deep chain costs memory and not stack.
			struct Open {
				BlendView Bone;
				int32_t Parent;
			};
			std::vector<Open> open;
			const auto push = [&open](const std::vector<BlendView> &bones, int32_t parent) {
				for (auto bone = bones.rbegin(); bone != bones.rend(); ++bone)
					open.push_back({*bone, parent});
			};
			push(armature.Follow("data").List("bonebase"), -1);
			while (!open.empty() && Builder.Joints.size() < MAXIMUM_PLACED) {
				const Open next = open.back();
				open.pop_back();
				const uint32_t slot = static_cast<uint32_t>(Builder.Joints.size());
				const std::string name = next.Bone.Text("name");
				Builder.Joints.push_back({name, next.Parent, world * MatrixOf(next.Bone, "arm_mat")});
				slots.emplace(name, slot);
				push(next.Bone.List("childbase"), static_cast<int32_t>(slot));
			}
			return Rigs.emplace(armature.Address(), std::move(slots)).first->second;
		}

		bool BlendReader::ReadRig(
			const BlendView &object, const BlendView &mesh, ScenePiece &piece, ImportNote &failure
		) {
			BlendView armature;
			for (const BlendView &modifier : object.List("modifiers", "modifier")) {
				if (modifier.TypeName() == "ArmatureModifierData") {
					if (!armature) armature = modifier.Follow("object");
					continue;
				}
				const std::string name =
					(modifier.Has("name") ? modifier : modifier.Inner("modifier")).Text("name");
				Note(
					ImportSeverity::Warning,
					piece.Node,
					"modifier '" + name + "' is not applied; apply it in Blender to keep its shape"
				);
			}
			if (!armature && (object.Integer("partype") & PARENT_TYPE_MASK) == PARENT_ARMATURE)
				armature = object.Follow("parent");
			if (!armature || armature.Integer("type") != OBJECT_ARMATURE) return true;

			const BlendBlock *weights = Typed(mesh, "vdata", LAYER_WEIGHTS);
			if (weights == nullptr) weights = mesh.Block("dvert");
			if (weights == nullptr) return true;
			std::vector<BlendView> groups = mesh.List("vertex_group_names");
			if (groups.empty()) groups = object.List("defbase");
			const std::map<std::string, uint32_t> &slots = JointsOf(armature);
			std::vector<std::optional<uint32_t>> joints;
			for (const BlendView &group : groups) {
				const auto found = slots.find(group.Text("name"));
				joints.push_back(found == slots.end() ? std::nullopt : std::optional(found->second));
			}
			// Counted before any is read: vertices may share one block, so what they
			// say they hold can be any multiple of the file.
			struct Hold {
				uint32_t Point = 0;
				const BlendBlock *Weights = nullptr;
				uint64_t Count = 0;
			};
			std::vector<Hold> holds;
			for (uint32_t point = 0; point < piece.Points.size(); point++) {
				const BlendView vertex = File.Element(*weights, "MDeformVert", point);
				if (!vertex) break;
				const BlendBlock *held = vertex.Block("dw");
				const int64_t total = vertex.Integer("totweight");
				if (held == nullptr || total <= 0) continue;
				const uint64_t count =
					std::min(static_cast<uint64_t>(total), File.Elements(*held, "MDeformWeight"));
				SkinWeights += count;
				if (SkinWeights > MAXIMUM_SKIN_WEIGHTS) {
					failure = {ImportSeverity::Error, piece.Node, TOO_MANY_SKIN_WEIGHTS};
					return false;
				}
				holds.push_back({point, held, count});
			}
			for (const Hold &hold : holds)
				for (uint64_t at = 0; at < hold.Count; at++) {
					const BlendView weight = File.Element(*hold.Weights, "MDeformWeight", at);
					const int64_t group = weight.Integer("def_nr", -1);
					if (group < 0 || static_cast<size_t>(group) >= joints.size() || !joints[size_t(group)])
						continue;
					piece.Influences.push_back(
						{hold.Point, *joints[size_t(group)], static_cast<float>(weight.Number("weight"))}
					);
				}
			return true;
		}

		bool BlendReader::ReadShapes(const BlendView &mesh, ScenePiece &piece, ImportNote &failure) {
			const BlendView key = mesh.Follow("key");
			if (!key) return true;
			const std::vector<BlendView> blocks = key.List("block");
			const uint64_t reference = key.Pointer("refkey");
			size_t extra = 0;
			for (const BlendView &block : blocks) {
				if (block.Address() == reference) continue;
				const int64_t relative = block.Integer("relative");
				if (relative < 0 || static_cast<size_t>(relative) >= blocks.size()) continue;
				const BlendBlock *moved = block.Block("data");
				const BlendBlock *base = blocks[static_cast<size_t>(relative)].Block("data");
				if (moved == nullptr || base == nullptr || moved->Length / 12 < piece.Points.size() ||
					base->Length / 12 < piece.Points.size()) {
					Note(
						ImportSeverity::Warning,
						piece.Node,
						"shape key '" + block.Text("name") + "' does not match the mesh and is left out"
					);
					continue;
				}
				if (piece.Morphs.size() >= assets::Mesh::MAXIMUM_MORPH_TARGETS) {
					extra++;
					continue;
				}
				SceneMorph morph;
				morph.Name = block.Text("name");
				morph.DefaultWeight = static_cast<float>(std::clamp(block.Number("curval"), 0.0, 1.0));
				for (uint32_t point = 0; point < piece.Points.size(); point++) {
					std::array<float, 3> offset{};
					for (uint64_t axis = 0; axis < 3; axis++)
						offset[axis] = File.Real(*moved, uint64_t{point} * 3 + axis) -
									   File.Real(*base, uint64_t{point} * 3 + axis);
					if (offset == std::array<float, 3>{}) continue;
					morph.Points.push_back(point);
					morph.Offsets.push_back(offset);
				}
				if (!Builder.AddMorph(piece, std::move(morph), failure)) return false;
			}
			NoteExtraMorphs(Out, piece.Node, extra);
			return true;
		}

		std::string BlendReader::ImageOf(const BlendView &image) {
			const auto known = Images.find(image.Address());
			if (known != Images.end()) return known->second;
			std::string spelling;
			const std::string name = NameOf(image);
			BlendView packed = image.Follow("packedfile");
			if (!packed) {
				const std::vector<BlendView> all = image.List("packedfiles");
				if (!all.empty()) packed = all.front().Follow("packedfile");
			}
			const BlendBlock *data = packed ? packed.Block("data") : nullptr;
			if (data != nullptr) {
				const std::span<const std::byte> contents = File.Contents(*data);
				const int64_t stated = packed.Integer("size", static_cast<int64_t>(contents.size()));
				const size_t size = stated > 0 ? std::min(contents.size(), static_cast<size_t>(stated)) : 0;
				spelling = name;
				for (int suffix = 1; !EmbeddedNames.insert(spelling).second; suffix++)
					spelling = name + "." + std::to_string(suffix);
				Out.Embedded.push_back(
					{spelling, {contents.begin(), contents.begin() + static_cast<std::ptrdiff_t>(size)}}
				);
			} else if (image.Integer("source") == IMAGE_GENERATED) {
				Note(ImportSeverity::Warning, name, "is a generated image that was never saved");
			} else {
				spelling = image.Text(image.Has("filepath") ? "filepath" : "name");
				std::replace(spelling.begin(), spelling.end(), '\\', '/');
				// "//" is the folder the file itself is in.
				if (spelling.starts_with("//")) spelling.erase(0, 2);
			}
			if (!spelling.empty() && data == nullptr) Out.Textures.push_back(spelling);
			Images.emplace(image.Address(), spelling);
			return spelling;
		}

		void BlendReader::ReadNodes(const BlendView &material, ImportedMaterial &out) {
			const BlendView tree = material.Follow("nodetree");
			if (!tree) return;
			const std::vector<BlendView> nodes = tree.List("nodes");
			std::unordered_map<uint64_t, BlendView> links;
			for (const BlendView &link : tree.List("links"))
				links.emplace(link.Pointer("tosock"), link);
			BlendView surface;
			for (const BlendView &node : nodes)
				if (node.Text("idname") == "ShaderNodeBsdfPrincipled") {
					surface = node;
					break;
				}
			if (!surface) {
				if (!nodes.empty())
					Note(
						ImportSeverity::Warning,
						out.Name,
						"has no Principled BSDF node, so only its viewport colour is read"
					);
				return;
			}
			const std::vector<BlendView> inputs = surface.List("inputs");
			const auto socket = [&inputs](std::initializer_list<const char *> names) {
				for (const char *name : names)
					for (const BlendView &input : inputs)
						if (input.Text("identifier") == name || input.Text("name") == name) return input;
				return BlendView{};
			};
			const auto value = [](const BlendView &input, double fallback, uint32_t index = 0) {
				return input.Follow("default_value").Number("value", fallback, index);
			};

			// Follows one socket back to an image, through the nodes that only
			// pass a value on or pick one channel of it.
			struct Traced {
				std::string Image;
				uint8_t Channel = 0;
				bool Linked = false;
			};
			const auto trace = [&](BlendView input) {
				Traced found;
				for (int step = 0; input && step < 16; step++) {
					const auto link = links.find(input.Address());
					if (link == links.end()) return found;
					found.Linked = true;
					const BlendView node = link->second.Follow("fromnode");
					const std::string kind = node.Text("idname");
					const auto through = [&node](const char *name) {
						const std::vector<BlendView> sockets = node.List("inputs");
						for (const BlendView &candidate : sockets)
							if (candidate.Text("identifier") == name || candidate.Text("name") == name)
								return candidate;
						return sockets.empty() ? BlendView{} : sockets.front();
					};
					if (kind == "ShaderNodeTexImage") {
						const BlendView output = link->second.Follow("fromsock");
						if (output.Text("name") == "Alpha") found.Channel = 3;
						if (const BlendView image = node.Follow("id")) found.Image = ImageOf(image);
						return found;
					}
					if (kind == "ShaderNodeSeparateColor" || kind == "ShaderNodeSeparateRGB") {
						const std::string channel = link->second.Follow("fromsock").Text("name");
						if (channel == "G" || channel == "Green") found.Channel = 1;
						if (channel == "B" || channel == "Blue") found.Channel = 2;
						input = through(kind == "ShaderNodeSeparateColor" ? "Color" : "Image");
					} else if (kind == "ShaderNodeNormalMap") {
						input = through("Color");
					} else if (kind == "NodeReroute") {
						input = through("Input");
					} else {
						return found;
					}
				}
				return found;
			};
			const auto unread = [&](const Traced &traced, const char *what) {
				if (traced.Linked && traced.Image.empty())
					Note(
						ImportSeverity::Warning,
						out.Name,
						std::string(what) + " comes from nodes that are not an image; bake it to a texture"
					);
			};

			const BlendView base = socket({"Base Color"});
			for (uint32_t channel = 0; channel < 3; channel++)
				out.BaseColour[channel] = static_cast<float>(value(base, out.BaseColour[channel], channel));
			const Traced colour = trace(base);
			unread(colour, "Base Color");
			if (!colour.Image.empty()) {
				out.BaseColourMap = colour.Image;
				std::fill(out.BaseColour, out.BaseColour + 3, 1.0f);
			}

			const auto scalar = [&](std::initializer_list<const char *> names,
									const char *what,
									ImportedMap &map,
									float &factor) {
				const BlendView input = socket(names);
				if (!input) return;
				factor = static_cast<float>(value(input, factor));
				const Traced traced = trace(input);
				unread(traced, what);
				if (!traced.Image.empty()) {
					map = {traced.Image, traced.Channel};
					factor = 1.0f;
				}
			};
			scalar({"Roughness"}, "Roughness", out.Roughness, out.RoughnessFactor);
			scalar({"Metallic"}, "Metallic", out.Metalness, out.MetalnessFactor);
			out.IndexOfRefraction = static_cast<float>(value(socket({"IOR"}), 1.5));
			out.Transmission =
				static_cast<float>(value(socket({"Transmission Weight", "Transmission"}), 0.0));

			const Traced normal = trace(socket({"Normal"}));
			unread(normal, "Normal");
			out.NormalMap = normal.Image;

			const BlendView alpha = socket({"Alpha"});
			out.BaseColour[3] = static_cast<float>(value(alpha, 1.0));
			const Traced cut = trace(alpha);
			if (!cut.Image.empty()) {
				out.BaseColour[3] = 1.0f;
				out.Alpha = ImportedAlpha::Cutout;
				if (cut.Image != out.BaseColourMap || cut.Channel != 3)
					Note(
						ImportSeverity::Warning,
						out.Name,
						"takes alpha from another image; put it in the base colour's alpha channel"
					);
			} else if (out.BaseColour[3] < 1.0f) {
				out.Alpha = ImportedAlpha::Blend;
			}

			const BlendView emission = socket({"Emission Color", "Emission"});
			const double strength = value(socket({"Emission Strength"}), 1.0);
			const Traced glow = trace(emission);
			for (uint32_t channel = 0; channel < 3; channel++)
				out.Emissive[channel] =
					static_cast<float>((glow.Image.empty() ? value(emission, 0.0, channel) : 1.0) * strength);
			if (strength > 0.0) out.EmissiveMap = glow.Image;
		}

		uint32_t BlendReader::DefaultMaterial() {
			if (!Unassigned) {
				Unassigned = static_cast<uint32_t>(Out.Materials.size());
				Out.Materials.emplace_back();
			}
			return *Unassigned;
		}

		uint32_t BlendReader::MaterialOf(const BlendView &material) {
			const auto known = Materials.find(material.Address());
			if (known != Materials.end()) return known->second;
			ImportedMaterial out;
			out.Name = NameOf(material);
			for (uint32_t channel = 0; channel < 3; channel++)
				out.BaseColour[channel] = static_cast<float>(material.Number(
					channel == 0   ? "r"
					: channel == 1 ? "g"
								   : "b",
					0.8
				));
			out.RoughnessFactor = static_cast<float>(material.Number("roughness", 0.5));
			out.MetalnessFactor = static_cast<float>(material.Number("metallic", 0.0));
			// 5.0 dropped the switch: every material has nodes.
			if (File.Version() >= 500 || material.Integer("use_nodes") != 0) ReadNodes(material, out);
			const uint32_t slot = static_cast<uint32_t>(Out.Materials.size());
			Out.Materials.push_back(std::move(out));
			Materials.emplace(material.Address(), slot);
			return slot;
		}

		bool BlendReader::ReadObject(const Placed &placed, ImportNote &failure) {
			const BlendView &object = placed.Object;
			ScenePiece piece;
			piece.Node = NameOf(object);
			piece.Transform = ToEngine() * placed.World;
			const BlendView mesh = object.Follow("data");
			if (!mesh || mesh.TypeName() != "Mesh") {
				Note(
					ImportSeverity::Warning,
					piece.Node,
					"its mesh is not in this file; a linked library has to be made local"
				);
				return true;
			}
			CornerSource.clear();
			if (!ReadGeometry(mesh, piece, failure)) return false;

			const BlendBlock *onMesh = mesh.Block("mat");
			const BlendBlock *onObject = object.Block("mat");
			const BlendBlock *choices = object.Block("matbits");
			const int64_t slots = std::clamp<int64_t>(
				std::max(mesh.Integer("totcol"), object.Integer("totcol")), 0, assets::Mesh::MAXIMUM_SUBMESHES
			);
			for (int64_t slot = 0; slot < slots; slot++) {
				const uint64_t at = static_cast<uint64_t>(slot);
				const bool own = choices != nullptr && File.Byte(*choices, at) != 0;
				const BlendBlock *held = own ? onObject : onMesh;
				const BlendView material =
					held == nullptr ? BlendView{} : File.Resolve(held->Owner, File.Address(*held, at));
				piece.Materials.push_back(material ? MaterialOf(material) : DefaultMaterial());
			}
			return ReadRig(object, mesh, piece, failure) && ReadShapes(mesh, piece, failure) &&
				   Builder.Add(piece, failure);
		}

		bool BlendReader::Run(ImportNote &failure) {
			const std::vector<BlendView> scenes = File.Datablocks(BlendCode('S', 'C'));
			BlendView scene;
			for (const BlendView &global : File.Datablocks(BlendCode('G', 'L', 'O', 'B')))
				if (!scene) scene = global.Follow("curscene");
			if (!scene && !scenes.empty()) scene = scenes.front();
			if (!scene) {
				failure = {ImportSeverity::Error, {}, "holds no scene"};
				return false;
			}
			if (scenes.size() > 1)
				Note(ImportSeverity::Info, NameOf(scene), "is the active scene; the others are left out");
			Collect(scene);
			if (Objects.empty()) {
				failure = {ImportSeverity::Error, NameOf(scene), "shows no mesh objects"};
				return false;
			}
			for (const Placed &placed : Objects)
				if (!ReadObject(placed, failure)) return false;
			return Builder.Finish(Out, failure);
		}
	}

	bool ReadBlend(std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure) {
		detail::BlendFile file;
		std::string reason;
		if (!file.Open(bytes, reason)) {
			failure = {ImportSeverity::Error, {}, reason};
			return false;
		}
		ImportedModel model;
		if (!BlendReader(file, model).Run(failure)) return false;
		out = std::move(model);
		return true;
	}
}
