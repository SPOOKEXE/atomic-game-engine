// See `GltfCodec.hpp`.
//
// The JSON document is built as a `ScriptValue` and written by `WriteJsonText`,
// so it follows the same number and key rules as `HttpService:JSONEncode`.

#include "GltfCodec.hpp"

#include "Json.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace engine::script::gltf {

	namespace {
		constexpr uint32_t GLB_MAGIC = 0x46546C67u; // "glTF"
		constexpr uint32_t CHUNK_JSON = 0x4E4F534Au;
		constexpr uint32_t CHUNK_BIN = 0x004E4942u;
		constexpr int FLOAT = 5126, UINT = 5125, USHORT = 5123, UBYTE = 5121, SHORT = 5122, BYTE = 5120;
		constexpr int ARRAY_BUFFER = 34962, ELEMENT_ARRAY_BUFFER = 34963;

		// --- reading a ScriptValue -----------------------------------------

		const ScriptValue *Find(const ScriptValue &map, std::string_view key) {
			if (map.Tag != ValueTag::Map) return nullptr;
			for (const auto &[name, value] : map.Entries)
				if (name == key) return &value;
			return nullptr;
		}

		const ScriptValue *Item(const ScriptValue *array, size_t index) {
			if (array == nullptr || array->Tag != ValueTag::Array || index >= array->Items.size())
				return nullptr;
			return &array->Items[index];
		}

		std::optional<double> NumberOf(const ScriptValue *value) {
			if (value == nullptr || value->Tag != ValueTag::Number) return std::nullopt;
			return value->Number;
		}

		// A whole number a file gives as an index, an offset or a length, up to
		// the four gigabytes a `.glb` can hold. Anything else is refused before it
		// reaches a size, so no bounds check can wrap.
		std::optional<size_t> WholeOf(const ScriptValue *value) {
			const auto number = NumberOf(value);
			if (!number || !(*number >= 0 && *number <= double(std::numeric_limits<uint32_t>::max())) ||
				*number != std::floor(*number))
				return std::nullopt;
			return size_t(*number);
		}

		// `WholeOf`, with `absent` where the file leaves the field out.
		std::optional<size_t> WholeOr(const ScriptValue *value, size_t absent) {
			return value == nullptr ? std::optional(absent) : WholeOf(value);
		}

		// The most numbers and name bytes one file may decode to, as every
		// primitive counts them. A file may name one accessor any number of
		// times, so its own size bounds nothing.
		constexpr size_t MAXIMUM_DECODED_VALUES = size_t(16) << 20;

		// The most parent links followed to place a skin's joints.
		constexpr size_t MAXIMUM_JOINT_STEPS = size_t(1) << 20;

		std::string TextOf(const ScriptValue *value) {
			return value != nullptr && value->Tag == ValueTag::String ? value->Text : std::string();
		}

		// A flat number array, or false. Absent is an empty array.
		bool Numbers(const ScriptValue *value, std::vector<double> &out) {
			out.clear();
			if (value == nullptr || value->Tag == ValueTag::Nil) return true;
			if (value->Tag == ValueTag::Map && value->Entries.empty()) return true;
			if (value->Tag != ValueTag::Array) return false;
			out.reserve(value->Items.size());
			for (const ScriptValue &item : value->Items) {
				if (item.Tag != ValueTag::Number || !std::isfinite(item.Number)) return false;
				out.push_back(item.Number);
			}
			return true;
		}

		// --- building a ScriptValue ----------------------------------------

		ScriptValue Num(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		ScriptValue Text(std::string_view value) {
			ScriptValue out(ValueTag::String);
			out.Text = value;
			return out;
		}

		ScriptValue Array(std::span<const double> values) {
			ScriptValue out(ValueTag::Array);
			out.Items.reserve(values.size());
			for (double value : values)
				out.Items.push_back(Num(value));
			return out;
		}

		void Set(ScriptValue &map, std::string_view key, ScriptValue value) {
			map.Entries.emplace_back(std::string(key), std::move(value));
		}

		// --- the binary chunk ----------------------------------------------

		struct Writer {
			std::vector<std::byte> Binary;
			ScriptValue Views{ValueTag::Array};
			ScriptValue Accessors{ValueTag::Array};

			// Adds `values` as one buffer view and accessor; returns its index.
			size_t
			Add(std::span<const double> values,
				int componentType,
				std::string_view type,
				size_t count,
				int target,
				bool bounds) {
				const size_t width = componentType == USHORT ? 2 : 4;
				const size_t offset = Binary.size();
				Binary.resize(offset + ((values.size() * width + 3) / 4) * 4);
				for (size_t i = 0; i < values.size(); ++i) {
					std::byte *at = Binary.data() + offset + i * width;
					if (componentType == FLOAT) {
						const float v = float(values[i]);
						std::memcpy(at, &v, 4);
					} else if (componentType == UINT) {
						const uint32_t v = uint32_t(values[i]);
						std::memcpy(at, &v, 4);
					} else {
						const uint16_t v = uint16_t(values[i]);
						std::memcpy(at, &v, 2);
					}
				}
				ScriptValue view(ValueTag::Map);
				Set(view, "buffer", Num(0));
				Set(view, "byteOffset", Num(double(offset)));
				Set(view, "byteLength", Num(double(values.size() * width)));
				if (target != 0) Set(view, "target", Num(target));
				Views.Items.push_back(std::move(view));

				ScriptValue accessor(ValueTag::Map);
				Set(accessor, "bufferView", Num(double(Views.Items.size() - 1)));
				Set(accessor, "componentType", Num(componentType));
				Set(accessor, "count", Num(double(count)));
				Set(accessor, "type", Text(type));
				if (bounds && count > 0) {
					const size_t components = values.size() / count;
					std::vector<double> low(components, std::numeric_limits<double>::infinity());
					std::vector<double> high(components, -std::numeric_limits<double>::infinity());
					for (size_t i = 0; i < count; ++i) {
						for (size_t c = 0; c < components; ++c) {
							// glTF bounds are of the stored floats.
							const double v = double(float(values[i * components + c]));
							low[c] = std::min(low[c], v);
							high[c] = std::max(high[c], v);
						}
					}
					Set(accessor, "min", Array(low));
					Set(accessor, "max", Array(high));
				}
				Accessors.Items.push_back(std::move(accessor));
				return Accessors.Items.size() - 1;
			}
		};

		void PutU32(std::vector<std::byte> &out, uint32_t value) {
			const size_t at = out.size();
			out.resize(at + 4);
			std::memcpy(out.data() + at, &value, 4);
		}

		uint32_t ReadU32(std::span<const std::byte> bytes, size_t at) {
			uint32_t value;
			std::memcpy(&value, bytes.data() + at, 4);
			return value;
		}

		std::vector<double> Scaled(const std::vector<double> &values, double scale) {
			std::vector<double> out(values.size());
			for (size_t i = 0; i < values.size(); ++i)
				out[i] = values[i] * scale;
			return out;
		}

		ScriptValue Quaternion(const glm::quat &q) {
			const glm::quat n = glm::normalize(q);
			const double values[4] = {n.x, n.y, n.z, n.w};
			return Array(values);
		}

		size_t ComponentsOf(std::string_view type) {
			if (type == "SCALAR") return 1;
			if (type == "VEC2") return 2;
			if (type == "VEC3") return 3;
			if (type == "VEC4") return 4;
			if (type == "MAT2") return 4;
			if (type == "MAT3") return 9;
			if (type == "MAT4") return 16;
			return 0;
		}

		// A primitive's skin as four joints and weights per vertex. One
		// `JOINTS_0`/`WEIGHTS_0` pair is returned as stored. With more sets,
		// each vertex keeps its four heaviest influences across all of them,
		// a joint named twice summed, in the order read and renormalised over
		// what was kept, as `bake`'s importer does. `read` loads one accessor.
		template <class Read>
		bool ReadInfluences(
			const ScriptValue &attributes,
			size_t vertexCount,
			Read &read,
			std::vector<double> &joints,
			std::vector<double> &weights
		) {
			std::vector<std::vector<double>> jointSets, weightSets;
			std::vector<double> values;
			for (size_t set = 0;; ++set) {
				const ScriptValue *jointAttribute = Find(attributes, "JOINTS_" + std::to_string(set));
				const ScriptValue *weightAttribute = Find(attributes, "WEIGHTS_" + std::to_string(set));
				if (jointAttribute == nullptr || weightAttribute == nullptr) break;
				if (!read(jointAttribute, values)) return false;
				jointSets.push_back(values);
				if (!read(weightAttribute, values)) return false;
				weightSets.push_back(values);
				if (jointSets.back().size() != vertexCount * 4 ||
					weightSets.back().size() != vertexCount * 4) {
					jointSets.pop_back();
					weightSets.pop_back();
					break;
				}
			}
			joints.clear();
			weights.clear();
			if (jointSets.empty()) return true;
			if (jointSets.size() == 1) {
				joints = std::move(jointSets[0]);
				weights = std::move(weightSets[0]);
				return true;
			}
			joints.assign(vertexCount * 4, 0.0);
			weights.assign(vertexCount * 4, 0.0);
			struct Influence {
				double Joint, Weight;
				size_t Order;
			};
			std::vector<Influence> influences;
			for (size_t v = 0; v < vertexCount; ++v) {
				influences.clear();
				for (size_t set = 0; set < jointSets.size(); ++set) {
					for (size_t slot = v * 4; slot < v * 4 + 4; ++slot) {
						const double joint = jointSets[set][slot], weight = weightSets[set][slot];
						if (!(weight > 0)) continue;
						const auto same =
							std::find_if(influences.begin(), influences.end(), [&](const Influence &entry) {
								return entry.Joint == joint;
							});
						if (same != influences.end())
							same->Weight += weight;
						else
							influences.push_back({joint, weight, influences.size()});
					}
				}
				std::stable_sort(
					influences.begin(), influences.end(), [](const Influence &a, const Influence &b) {
						return a.Weight > b.Weight;
					}
				);
				if (influences.size() > 4) influences.resize(4);
				std::sort(influences.begin(), influences.end(), [](const Influence &a, const Influence &b) {
					return a.Order < b.Order;
				});
				double total = 0;
				for (const Influence &influence : influences)
					total += influence.Weight;
				for (size_t slot = 0; slot < influences.size(); ++slot) {
					joints[v * 4 + slot] = influences[slot].Joint;
					weights[v * 4 + slot] = influences[slot].Weight / total;
				}
			}
			return true;
		}

		size_t WidthOf(int componentType) {
			switch (componentType) {
			case BYTE:
			case UBYTE:
				return 1;
			case SHORT:
			case USHORT:
				return 2;
			case UINT:
			case FLOAT:
				return 4;
			default:
				return 0;
			}
		}
	}

	bool Encode(const ScriptValue &scene, std::vector<std::byte> &out, std::string &failure) {
		if (scene.Tag != ValueTag::Map) {
			failure = "the scene must be a table";
			return false;
		}
		const double scale = NumberOf(Find(scene, "Scale")).value_or(1.0);
		if (!(scale > 0.0) || !std::isfinite(scale)) {
			failure = "Scale must be a positive number";
			return false;
		}

		Writer writer;
		ScriptValue nodes(ValueTag::Array);
		ScriptValue skins(ValueTag::Array);
		std::vector<bool> isChild;

		// The skeleton's joints are the first nodes.
		const ScriptValue *skeleton = Find(scene, "Skeleton");
		const size_t jointCount = skeleton && skeleton->Tag == ValueTag::Array ? skeleton->Items.size() : 0;
		if (jointCount > 0) {
			std::vector<double> inverse;
			std::vector<std::vector<double>> children(jointCount);
			std::vector<int> parents(jointCount);
			for (size_t j = 0; j < jointCount; ++j) {
				const double parent = NumberOf(Find(skeleton->Items[j], "Parent")).value_or(-1);
				if (parent != std::floor(parent) || parent < -1 || parent >= double(jointCount) ||
					parent == double(j)) {
					failure = "Skeleton[" + std::to_string(j + 1) + "].Parent is not -1 or another joint";
					return false;
				}
				parents[j] = int(parent);
				if (parent >= 0) children[size_t(parent)].push_back(double(j));
			}
			isChild.assign(jointCount, false);
			for (size_t j = 0; j < jointCount; ++j) {
				const ScriptValue &joint = skeleton->Items[j];
				const ScriptValue *rest = Find(joint, "Rest");
				const ScriptValue *world = Find(joint, "World");
				if (!rest || rest->Tag != ValueTag::CFrame || !world || world->Tag != ValueTag::CFrame) {
					failure = "Skeleton[" + std::to_string(j + 1) + "] needs Rest and World CFrames";
					return false;
				}
				ScriptValue node(ValueTag::Map);
				Set(node, "name", Text(TextOf(Find(joint, "Name"))));
				const core::Vector3 &p = rest->Frame.Position;
				const double translation[3] = {p.X * scale, p.Y * scale, p.Z * scale};
				Set(node, "translation", Array(translation));
				Set(node, "rotation", Quaternion(rest->Frame.Rotation()));
				if (!children[j].empty()) Set(node, "children", Array(children[j]));
				if (parents[j] >= 0) isChild[j] = true;
				nodes.Items.push_back(std::move(node));

				// Inverse of the world transform, column-major, in metres.
				core::CFrame metres = world->Frame;
				metres.Position = metres.Position * float(scale);
				const glm::mat4 matrix = metres.Inverse().ToMatrix();
				for (int column = 0; column < 4; ++column)
					for (int row = 0; row < 4; ++row)
						inverse.push_back(matrix[column][row]);
			}
			std::vector<double> joints(jointCount);
			for (size_t j = 0; j < jointCount; ++j)
				joints[j] = double(j);
			ScriptValue skin(ValueTag::Map);
			Set(skin,
				"inverseBindMatrices",
				Num(double(writer.Add(inverse, FLOAT, "MAT4", jointCount, 0, false))));
			Set(skin, "joints", Array(joints));
			for (size_t j = 0; j < jointCount; ++j) {
				if (parents[j] < 0) {
					Set(skin, "skeleton", Num(double(j)));
					break;
				}
			}
			skins.Items.push_back(std::move(skin));
		}

		const ScriptValue *meshList = Find(scene, "Meshes");
		if (meshList == nullptr || meshList->Tag != ValueTag::Array) {
			failure = "Meshes must be an array";
			return false;
		}
		ScriptValue meshes(ValueTag::Array);
		std::vector<double> positions, normals, uvs, joints, weights, indices, deltas;
		for (size_t m = 0; m < meshList->Items.size(); ++m) {
			const ScriptValue &mesh = meshList->Items[m];
			const std::string where = "Meshes[" + std::to_string(m + 1) + "]";
			if (!Numbers(Find(mesh, "Positions"), positions) || positions.empty() ||
				positions.size() % 3 != 0) {
				failure = where + ".Positions must be three numbers per vertex";
				return false;
			}
			const size_t n = positions.size() / 3;
			auto stream = [&](const char *key, size_t width, std::vector<double> &values) {
				if (!Numbers(Find(mesh, key), values) || (!values.empty() && values.size() != n * width)) {
					failure = where + "." + key + " must be " + std::to_string(width) + " numbers per vertex";
					return false;
				}
				return true;
			};
			if (!stream("Normals", 3, normals) || !stream("Uvs", 2, uvs) || !stream("Joints", 4, joints) ||
				!stream("Weights", 4, weights))
				return false;
			if (!Numbers(Find(mesh, "Indices"), indices) || indices.size() % 3 != 0) {
				failure = where + ".Indices must be three per triangle";
				return false;
			}
			if (indices.empty()) {
				indices.resize(n);
				for (size_t i = 0; i < n; ++i)
					indices[i] = double(i);
			}
			for (double index : indices) {
				if (index < 0 || index >= double(n) || index != std::floor(index)) {
					failure = where + ".Indices names a vertex that is not there";
					return false;
				}
			}
			const bool skinned = !joints.empty() && !weights.empty() && jointCount > 0;
			if (skinned) {
				for (double joint : joints) {
					if (joint < 0 || joint >= double(jointCount) || joint != std::floor(joint)) {
						failure = where + ".Joints names a joint that is not in Skeleton";
						return false;
					}
				}
				// glTF wants each vertex's weights to sum to one and an unused
				// slot to name joint 0; a vertex weighting nothing stays zero.
				for (size_t v = 0; v < n; ++v) {
					double total = 0;
					for (size_t slot = v * 4; slot < v * 4 + 4; ++slot) {
						if (weights[slot] < 0) {
							failure = where + ".Weights must not be negative";
							return false;
						}
						total += weights[slot];
					}
					for (size_t slot = v * 4; slot < v * 4 + 4; ++slot) {
						if (total > 0) weights[slot] /= total;
						if (weights[slot] == 0) joints[slot] = 0;
					}
				}
			}

			ScriptValue attributes(ValueTag::Map);
			Set(attributes,
				"POSITION",
				Num(double(writer.Add(Scaled(positions, scale), FLOAT, "VEC3", n, ARRAY_BUFFER, true))));
			if (!normals.empty())
				Set(attributes,
					"NORMAL",
					Num(double(writer.Add(normals, FLOAT, "VEC3", n, ARRAY_BUFFER, false))));
			if (!uvs.empty())
				Set(attributes,
					"TEXCOORD_0",
					Num(double(writer.Add(uvs, FLOAT, "VEC2", n, ARRAY_BUFFER, false))));
			if (skinned) {
				Set(attributes,
					"JOINTS_0",
					Num(double(writer.Add(joints, USHORT, "VEC4", n, ARRAY_BUFFER, false))));
				Set(attributes,
					"WEIGHTS_0",
					Num(double(writer.Add(weights, FLOAT, "VEC4", n, ARRAY_BUFFER, false))));
			}
			ScriptValue primitive(ValueTag::Map);
			Set(primitive, "attributes", std::move(attributes));
			Set(
				primitive,
				"indices",
				Num(double(writer.Add(indices, UINT, "SCALAR", indices.size(), ELEMENT_ARRAY_BUFFER, false)))
			);
			Set(primitive, "mode", Num(4));
			if (const auto material = NumberOf(Find(mesh, "Material")))
				Set(primitive, "material", Num(*material));

			ScriptValue entry(ValueTag::Map);
			const ScriptValue *targetList = Find(mesh, "Targets");
			if (targetList && targetList->Tag == ValueTag::Array && !targetList->Items.empty()) {
				ScriptValue targets(ValueTag::Array), names(ValueTag::Array);
				for (size_t t = 0; t < targetList->Items.size(); ++t) {
					const ScriptValue &target = targetList->Items[t];
					if (!Numbers(Find(target, "Positions"), deltas) || deltas.size() != n * 3) {
						failure = where + ".Targets[" + std::to_string(t + 1) +
								  "].Positions must be three numbers per vertex";
						return false;
					}
					ScriptValue morph(ValueTag::Map);
					Set(morph,
						"POSITION",
						Num(double(writer.Add(Scaled(deltas, scale), FLOAT, "VEC3", n, ARRAY_BUFFER, true))));
					targets.Items.push_back(std::move(morph));
					names.Items.push_back(Text(TextOf(Find(target, "Name"))));
				}
				Set(primitive, "targets", std::move(targets));
				ScriptValue extras(ValueTag::Map);
				Set(extras, "targetNames", std::move(names));
				Set(entry, "extras", std::move(extras));
				Set(entry, "weights", Array(std::vector<double>(targetList->Items.size(), 0.0)));
			}
			ScriptValue primitives(ValueTag::Array);
			primitives.Items.push_back(std::move(primitive));
			Set(entry, "name", Text(TextOf(Find(mesh, "Name"))));
			Set(entry, "primitives", std::move(primitives));
			meshes.Items.push_back(std::move(entry));

			ScriptValue node(ValueTag::Map);
			Set(node, "name", Text(TextOf(Find(mesh, "Name"))));
			Set(node, "mesh", Num(double(meshes.Items.size() - 1)));
			if (skinned) Set(node, "skin", Num(0));
			nodes.Items.push_back(std::move(node));
			isChild.push_back(false);
		}

		std::vector<double> roots;
		for (size_t i = 0; i < isChild.size(); ++i)
			if (!isChild[i]) roots.push_back(double(i));

		ScriptValue images(ValueTag::Array), textures(ValueTag::Array), materials(ValueTag::Array);
		auto texture = [&](const std::string &uri) {
			ScriptValue image(ValueTag::Map);
			Set(image, "uri", Text(uri));
			images.Items.push_back(std::move(image));
			ScriptValue entry(ValueTag::Map);
			Set(entry, "source", Num(double(images.Items.size() - 1)));
			textures.Items.push_back(std::move(entry));
			ScriptValue info(ValueTag::Map);
			Set(info, "index", Num(double(textures.Items.size() - 1)));
			return info;
		};
		if (const ScriptValue *list = Find(scene, "Materials"); list && list->Tag == ValueTag::Array) {
			for (const ScriptValue &material : list->Items) {
				ScriptValue pbr(ValueTag::Map);
				Set(pbr, "metallicFactor", Num(NumberOf(Find(material, "Metalness")).value_or(0.0)));
				Set(pbr, "roughnessFactor", Num(NumberOf(Find(material, "Roughness")).value_or(1.0)));
				if (const ScriptValue *factor = Find(material, "BaseColorFactor");
					factor && factor->Tag == ValueTag::Color3) {
					const double rgba[4] = {factor->Colour.R, factor->Colour.G, factor->Colour.B, 1.0};
					Set(pbr, "baseColorFactor", Array(rgba));
				}
				if (const std::string uri = TextOf(Find(material, "BaseColor")); !uri.empty())
					Set(pbr, "baseColorTexture", texture(uri));
				ScriptValue entry(ValueTag::Map);
				Set(entry, "name", Text(TextOf(Find(material, "Name"))));
				Set(entry, "pbrMetallicRoughness", std::move(pbr));
				if (const std::string uri = TextOf(Find(material, "Normal")); !uri.empty())
					Set(entry, "normalTexture", texture(uri));
				materials.Items.push_back(std::move(entry));
			}
		}

		ScriptValue document(ValueTag::Map);
		ScriptValue asset(ValueTag::Map);
		Set(asset, "version", Text("2.0"));
		Set(asset, "generator", Text("Atomic Game Engine"));
		Set(document, "asset", std::move(asset));
		Set(document, "scene", Num(0));
		ScriptValue sceneEntry(ValueTag::Map);
		Set(sceneEntry, "nodes", Array(roots));
		ScriptValue scenes(ValueTag::Array);
		scenes.Items.push_back(std::move(sceneEntry));
		Set(document, "scenes", std::move(scenes));
		Set(document, "nodes", std::move(nodes));
		Set(document, "meshes", std::move(meshes));
		if (!skins.Items.empty()) Set(document, "skins", std::move(skins));
		if (!materials.Items.empty()) {
			Set(document, "materials", std::move(materials));
			if (!textures.Items.empty()) {
				Set(document, "textures", std::move(textures));
				Set(document, "images", std::move(images));
			}
		}
		Set(document, "accessors", std::move(writer.Accessors));
		Set(document, "bufferViews", std::move(writer.Views));
		ScriptValue bufferEntry(ValueTag::Map);
		Set(bufferEntry, "byteLength", Num(double(writer.Binary.size())));
		ScriptValue buffers(ValueTag::Array);
		buffers.Items.push_back(std::move(bufferEntry));
		Set(document, "buffers", std::move(buffers));
		if (const ScriptValue *extras = Find(scene, "Extras"); extras && extras->Tag != ValueTag::Nil)
			Set(document, "extras", *extras);

		std::string json;
		if (const std::string why = WriteJsonText(document, json); !why.empty()) {
			failure = std::string("the document has no JSON form: ") + why;
			return false;
		}
		while (json.size() % 4 != 0)
			json.push_back(' ');

		std::vector<std::byte> glb;
		const size_t total = 12 + 8 + json.size() + 8 + writer.Binary.size();
		if (total > std::numeric_limits<uint32_t>::max()) {
			failure = "the scene is larger than a .glb can hold";
			return false;
		}
		glb.reserve(total);
		PutU32(glb, GLB_MAGIC);
		PutU32(glb, 2);
		PutU32(glb, uint32_t(total));
		PutU32(glb, uint32_t(json.size()));
		PutU32(glb, CHUNK_JSON);
		const auto *text = reinterpret_cast<const std::byte *>(json.data());
		glb.insert(glb.end(), text, text + json.size());
		PutU32(glb, uint32_t(writer.Binary.size()));
		PutU32(glb, CHUNK_BIN);
		glb.insert(glb.end(), writer.Binary.begin(), writer.Binary.end());
		out = std::move(glb);
		failure.clear();
		return true;
	}

	bool Split(std::span<const std::byte> glb, Parts &out, std::string &failure) {
		if (glb.size() < 20 || ReadU32(glb, 0) != GLB_MAGIC) {
			failure = "not a binary glTF (.glb)";
			return false;
		}
		if (ReadU32(glb, 4) != 2) {
			failure = "only glTF 2.0 is read";
			return false;
		}
		const size_t total = std::min<size_t>(ReadU32(glb, 8), glb.size());
		const size_t jsonLength = ReadU32(glb, 12);
		if (ReadU32(glb, 16) != CHUNK_JSON || 20 + jsonLength > total) {
			failure = "the JSON chunk is missing or cut short";
			return false;
		}
		Parts parts;
		const std::string_view text(reinterpret_cast<const char *>(glb.data() + 20), jsonLength);
		if (!ReadJsonText(text, parts.Document, failure)) {
			failure = "the JSON chunk does not parse: " + failure;
			return false;
		}
		const size_t at = 20 + ((jsonLength + 3) / 4) * 4;
		if (at + 8 <= total && ReadU32(glb, at + 4) == CHUNK_BIN) {
			const size_t length = ReadU32(glb, at);
			if (at + 8 + length > total) {
				failure = "the binary chunk is cut short";
				return false;
			}
			parts.Binary.assign(glb.begin() + at + 8, glb.begin() + at + 8 + length);
		}
		out = std::move(parts);
		failure.clear();
		return true;
	}

	bool ReadAccessor(const Parts &parts, size_t index, std::vector<double> &out, std::string &failure) {
		const ScriptValue *accessor = Item(Find(parts.Document, "accessors"), index);
		if (accessor == nullptr) {
			failure = "no accessor " + std::to_string(index);
			return false;
		}
		if (Find(*accessor, "sparse")) {
			failure = "sparse accessors are not read";
			return false;
		}
		const int componentType = int(WholeOf(Find(*accessor, "componentType")).value_or(0));
		const size_t width = WidthOf(componentType);
		const size_t components = ComponentsOf(TextOf(Find(*accessor, "type")));
		const auto counted = WholeOf(Find(*accessor, "count"));
		if (width == 0 || components == 0) {
			failure = "accessor " + std::to_string(index) + " has an unknown type";
			return false;
		}
		// Every element of a stored accessor costs at least one byte of the
		// binary chunk, so a count past it is refused before anything is
		// allocated for it.
		if (!counted || *counted > parts.Binary.size()) {
			failure = "accessor " + std::to_string(index) + " counts more elements than the file holds";
			return false;
		}
		const size_t count = *counted;
		if (count > MAXIMUM_DECODED_VALUES / components) {
			failure = "accessor " + std::to_string(index) + " decodes to more than 16777216 numbers";
			return false;
		}
		const bool normalized = [&] {
			const ScriptValue *flag = Find(*accessor, "normalized");
			return flag && flag->Tag == ValueTag::True;
		}();
		std::vector<double> values(count * components, 0.0);
		if (const ScriptValue *bufferView = Find(*accessor, "bufferView")) {
			const auto viewIndex = WholeOf(bufferView);
			const ScriptValue *view =
				viewIndex ? Item(Find(parts.Document, "bufferViews"), *viewIndex) : nullptr;
			if (view == nullptr || NumberOf(Find(*view, "buffer")).value_or(0) != 0) {
				failure = "accessor " + std::to_string(index) + " reads a buffer other than the binary chunk";
				return false;
			}
			// Each is at most four gigabytes and `count` is at most the file's
			// bytes, so none of the sums below can wrap.
			const size_t element = width * components;
			const auto viewOffset = WholeOr(Find(*view, "byteOffset"), 0);
			const auto viewLength = WholeOr(Find(*view, "byteLength"), 0);
			const auto accessorOffset = WholeOr(Find(*accessor, "byteOffset"), 0);
			const auto viewStride = WholeOr(Find(*view, "byteStride"), element);
			if (!viewOffset || !viewLength || !accessorOffset || !viewStride ||
				(count > 0 && (*viewOffset + *viewLength > parts.Binary.size() ||
							   *accessorOffset + *viewStride * (count - 1) + element > *viewLength))) {
				failure = "accessor " + std::to_string(index) + " runs past its buffer view";
				return false;
			}
			const size_t stride = *viewStride;
			const std::byte *base = parts.Binary.data() + *viewOffset + *accessorOffset;
			for (size_t i = 0; i < count; ++i) {
				for (size_t c = 0; c < components; ++c) {
					const std::byte *at = base + i * stride + c * width;
					double v = 0;
					switch (componentType) {
					case FLOAT: {
						float f;
						std::memcpy(&f, at, 4);
						v = f;
						break;
					}
					case UINT: {
						uint32_t u;
						std::memcpy(&u, at, 4);
						v = u;
						break;
					}
					case USHORT: {
						uint16_t u;
						std::memcpy(&u, at, 2);
						v = normalized ? u / 65535.0 : u;
						break;
					}
					case SHORT: {
						int16_t s;
						std::memcpy(&s, at, 2);
						v = normalized ? std::max(s / 32767.0, -1.0) : s;
						break;
					}
					case UBYTE: {
						const uint8_t u = std::to_integer<uint8_t>(*at);
						v = normalized ? u / 255.0 : u;
						break;
					}
					case BYTE: {
						const int8_t s = int8_t(std::to_integer<uint8_t>(*at));
						v = normalized ? std::max(s / 127.0, -1.0) : s;
						break;
					}
					}
					values[i * components + c] = v;
				}
			}
		}
		out = std::move(values);
		failure.clear();
		return true;
	}

	bool DecodeScene(const Parts &parts, double scale, ScriptValue &scene, std::string &failure) {
		if (!(scale > 0.0)) {
			failure = "the scale must be positive";
			return false;
		}
		const ScriptValue &document = parts.Document;
		const ScriptValue *nodes = Find(document, "nodes");
		std::vector<double> values;
		size_t left = MAXIMUM_DECODED_VALUES;
		// Takes `amount` numbers or name bytes from what the file may still decode to.
		auto charge = [&](size_t amount) {
			if (amount > left) {
				failure = "the scene decodes to more than 16777216 numbers";
				return false;
			}
			left -= amount;
			return true;
		};
		auto read = [&](const ScriptValue *index, std::vector<double> &into) {
			if (!NumberOf(index)) {
				into.clear();
				return true;
			}
			const auto at = WholeOf(index);
			if (!at) {
				failure = "an accessor index is not a whole number";
				return false;
			}
			return ReadAccessor(parts, *at, into, failure) && charge(into.size());
		};
		auto unscaled = [&](std::vector<double> &into) {
			for (double &v : into)
				v /= scale;
		};

		ScriptValue result(ValueTag::Map);

		// The first skin's joints, in skin order, as `Encode`'s skeleton.
		//
		// A joint's parent is its nearest ancestor that is a joint, and its
		// `Rest` is its scene transform relative to that parent's, so a
		// non-joint node between them (an exporter's `Armature`) is folded in
		// rather than lost. Scale is dropped from both frames.
		std::vector<size_t> skinJoints;
		if (const ScriptValue *skin = Item(Find(document, "skins"), 0)) {
			const ScriptValue *joints = Find(*skin, "joints");
			std::vector<double> nodeIndices;
			if (!Numbers(joints, nodeIndices)) {
				failure = "the skin's joints are not node indices";
				return false;
			}
			const size_t nodeCount = nodes && nodes->Tag == ValueTag::Array ? nodes->Items.size() : 0;
			std::vector<int> parentNode(nodeCount, -1);
			for (size_t n = 0; n < nodeCount; ++n) {
				std::vector<double> children;
				if (Numbers(Find(nodes->Items[n], "children"), children))
					for (double child : children)
						if (child >= 0 && child < double(parentNode.size()))
							parentNode[size_t(child)] = int(n);
			}
			std::vector<int> nodeJoint(nodeCount, -1);
			for (size_t j = 0; j < nodeIndices.size(); ++j) {
				const double index = nodeIndices[j];
				if (!(index >= 0) || index >= double(nodeCount) || index != std::floor(index) ||
					nodeJoint[size_t(index)] >= 0) {
					failure = "a skin joint names no node, or one already named";
					return false;
				}
				nodeJoint[size_t(index)] = int(j);
				skinJoints.push_back(size_t(index));
			}

			// A node's own transform, from `matrix` or from its translation,
			// rotation and scale.
			auto local = [&](size_t node) {
				const ScriptValue &entry = nodes->Items[node];
				std::vector<double> m, t, r, sc;
				glm::mat4 out(1.0f);
				if (Numbers(Find(entry, "matrix"), m) && m.size() == 16) {
					for (int column = 0; column < 4; ++column)
						for (int row = 0; row < 4; ++row)
							out[column][row] = float(m[size_t(column) * 4 + size_t(row)]);
					return out;
				}
				if (Numbers(Find(entry, "translation"), t) && t.size() == 3)
					out[3] = glm::vec4(float(t[0]), float(t[1]), float(t[2]), 1.0f);
				if (Numbers(Find(entry, "rotation"), r) && r.size() == 4) {
					const glm::mat3 turn = glm::mat3_cast(
						glm::normalize(glm::quat(float(r[3]), float(r[0]), float(r[1]), float(r[2])))
					);
					for (int column = 0; column < 3; ++column)
						out[column] = glm::vec4(turn[column], 0.0f);
				}
				if (Numbers(Find(entry, "scale"), sc) && sc.size() == 3)
					for (int column = 0; column < 3; ++column)
						out[column] *= float(sc[size_t(column)]);
				return out;
			};
			// The rigid part of a transform, in the caller's units.
			auto rigid = [&](const glm::mat4 &matrix) {
				const glm::vec3 position = glm::vec3(matrix[3]) / float(scale);
				glm::mat3 basis;
				for (int column = 0; column < 3; ++column) {
					const float length = glm::length(glm::vec3(matrix[column]));
					if (!(length > 1e-12f))
						return core::CFrame(core::Vector3(position.x, position.y, position.z));
					basis[column] = glm::vec3(matrix[column]) / length;
				}
				return core::CFrame(
					core::Vector3(position.x, position.y, position.z), glm::normalize(glm::quat_cast(basis))
				);
			};

			std::vector<double> inverse;
			if (!read(Find(*skin, "inverseBindMatrices"), inverse)) return false;
			std::vector<int> parentJoint(skinJoints.size(), -1);
			std::vector<core::CFrame> worlds(skinJoints.size());
			size_t climbed = 0;
			for (size_t j = 0; j < skinJoints.size(); ++j) {
				glm::mat4 transform = local(skinJoints[j]);
				int walk = parentNode[skinJoints[j]];
				for (size_t steps = 0; walk >= 0 && steps < nodeCount; ++steps) {
					if (++climbed > MAXIMUM_JOINT_STEPS) {
						failure = "the skin's joints sit too deep in the node tree";
						return false;
					}
					if (parentJoint[j] < 0 && nodeJoint[size_t(walk)] >= 0)
						parentJoint[j] = nodeJoint[size_t(walk)];
					transform = local(size_t(walk)) * transform;
					walk = parentNode[size_t(walk)];
				}
				worlds[j] = rigid(transform);
			}

			ScriptValue skeleton(ValueTag::Array);
			for (size_t j = 0; j < skinJoints.size(); ++j) {
				ScriptValue joint(ValueTag::Map);
				Set(joint, "Name", Text(TextOf(Find(nodes->Items[skinJoints[j]], "name"))));
				Set(joint, "Parent", Num(parentJoint[j]));
				ScriptValue restValue(ValueTag::CFrame);
				restValue.Frame =
					parentJoint[j] >= 0 ? worlds[size_t(parentJoint[j])].Inverse() * worlds[j] : worlds[j];
				Set(joint, "Rest", std::move(restValue));

				// Missing inverse bind matrices are identities by the
				// specification, which puts every joint at the origin.
				core::CFrame world;
				if (inverse.size() >= (j + 1) * 16) {
					glm::mat4 matrix;
					for (int column = 0; column < 4; ++column)
						for (int row = 0; row < 4; ++row)
							matrix[column][row] = float(inverse[j * 16 + size_t(column) * 4 + size_t(row)]);
					world = rigid(glm::inverse(matrix));
				}
				ScriptValue worldValue(ValueTag::CFrame);
				worldValue.Frame = world;
				Set(joint, "World", std::move(worldValue));
				skeleton.Items.push_back(std::move(joint));
			}
			Set(result, "Skeleton", std::move(skeleton));
		}

		ScriptValue meshes(ValueTag::Array);
		if (const ScriptValue *list = Find(document, "meshes"); list && list->Tag == ValueTag::Array) {
			for (const ScriptValue &mesh : list->Items) {
				const ScriptValue *primitives = Find(mesh, "primitives");
				const size_t primitiveCount =
					primitives && primitives->Tag == ValueTag::Array ? primitives->Items.size() : 0;
				std::vector<std::string> targetNames;
				if (const ScriptValue *extras = Find(mesh, "extras"))
					if (const ScriptValue *names = Find(*extras, "targetNames");
						names && names->Tag == ValueTag::Array)
						for (const ScriptValue &name : names->Items)
							targetNames.push_back(TextOf(&name));
				for (size_t p = 0; p < primitiveCount; ++p) {
					const ScriptValue &primitive = primitives->Items[p];
					if (NumberOf(Find(primitive, "mode")).value_or(4) != 4) continue;
					const ScriptValue *attributes = Find(primitive, "attributes");
					if (attributes == nullptr) continue;
					ScriptValue entry(ValueTag::Map);
					std::string name = TextOf(Find(mesh, "name"));
					if (primitiveCount > 1) name += "." + std::to_string(p);
					if (!charge(name.size())) return false;
					Set(entry, "Name", Text(name));
					if (!read(Find(*attributes, "POSITION"), values)) return false;
					unscaled(values);
					const size_t n = values.size() / 3;
					Set(entry, "Positions", Array(values));
					for (const auto &[key, attribute] : {
							 std::pair{"Normals", "NORMAL"},
							 std::pair{"Uvs", "TEXCOORD_0"},
						 }) {
						if (!read(Find(*attributes, attribute), values)) return false;
						if (!values.empty()) Set(entry, key, Array(values));
					}
					std::vector<double> joints, weights;
					if (!ReadInfluences(*attributes, n, read, joints, weights)) return false;
					if (!joints.empty()) {
						Set(entry, "Joints", Array(joints));
						Set(entry, "Weights", Array(weights));
					}
					if (!read(Find(primitive, "indices"), values)) return false;
					if (values.empty()) {
						if (!charge(n)) return false;
						values.resize(n);
						for (size_t i = 0; i < n; ++i)
							values[i] = double(i);
					}
					Set(entry, "Indices", Array(values));
					if (const auto material = NumberOf(Find(primitive, "material")))
						Set(entry, "Material", Num(*material));
					if (const ScriptValue *targets = Find(primitive, "targets");
						targets && targets->Tag == ValueTag::Array) {
						ScriptValue morphs(ValueTag::Array);
						for (size_t t = 0; t < targets->Items.size(); ++t) {
							if (!read(Find(targets->Items[t], "POSITION"), values)) return false;
							unscaled(values);
							if (values.empty()) {
								if (!charge(n * 3)) return false;
								values.assign(n * 3, 0.0);
							}
							const std::string targetName =
								t < targetNames.size() ? targetNames[t] : "target" + std::to_string(t);
							if (!charge(targetName.size())) return false;
							ScriptValue morph(ValueTag::Map);
							Set(morph, "Name", Text(targetName));
							Set(morph, "Positions", Array(values));
							morphs.Items.push_back(std::move(morph));
						}
						Set(entry, "Targets", std::move(morphs));
					}
					meshes.Items.push_back(std::move(entry));
				}
			}
		}
		Set(result, "Meshes", std::move(meshes));

		if (const ScriptValue *list = Find(document, "materials"); list && list->Tag == ValueTag::Array) {
			const ScriptValue *textures = Find(document, "textures");
			const ScriptValue *images = Find(document, "images");
			auto uriOf = [&](const ScriptValue *info) -> std::string {
				const auto index = info ? WholeOf(Find(*info, "index")) : std::nullopt;
				const ScriptValue *texture = index ? Item(textures, *index) : nullptr;
				const auto source = texture ? WholeOf(Find(*texture, "source")) : std::nullopt;
				const ScriptValue *image = source ? Item(images, *source) : nullptr;
				return image ? TextOf(Find(*image, "uri")) : std::string();
			};
			ScriptValue materials(ValueTag::Array);
			for (const ScriptValue &material : list->Items) {
				ScriptValue entry(ValueTag::Map);
				Set(entry, "Name", Text(TextOf(Find(material, "name"))));
				const ScriptValue *pbr = Find(material, "pbrMetallicRoughness");
				Set(entry,
					"Metalness",
					Num(pbr ? NumberOf(Find(*pbr, "metallicFactor")).value_or(1.0) : 1.0));
				Set(entry,
					"Roughness",
					Num(pbr ? NumberOf(Find(*pbr, "roughnessFactor")).value_or(1.0) : 1.0));
				std::vector<double> factor;
				if (pbr && Numbers(Find(*pbr, "baseColorFactor"), factor) && factor.size() >= 3) {
					ScriptValue colour(ValueTag::Color3);
					colour.Colour = core::Color3(float(factor[0]), float(factor[1]), float(factor[2]));
					Set(entry, "BaseColorFactor", std::move(colour));
				}
				if (const std::string uri = uriOf(pbr ? Find(*pbr, "baseColorTexture") : nullptr);
					!uri.empty()) {
					if (!charge(uri.size())) return false;
					Set(entry, "BaseColor", Text(uri));
				}
				if (const std::string uri = uriOf(Find(material, "normalTexture")); !uri.empty()) {
					if (!charge(uri.size())) return false;
					Set(entry, "Normal", Text(uri));
				}
				materials.Items.push_back(std::move(entry));
			}
			Set(result, "Materials", std::move(materials));
		}
		if (const ScriptValue *extras = Find(document, "extras")) Set(result, "Extras", *extras);
		Set(result, "Scale", Num(scale));
		scene = std::move(result);
		failure.clear();
		return true;
	}
}
