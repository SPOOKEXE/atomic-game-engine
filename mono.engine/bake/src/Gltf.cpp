#include "Importers.hpp"
#include "SceneBuilder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace engine::bake {

	namespace {
		using nlohmann::json;

		// A 4x4 column-major transform, which is glTF's own convention.
		//
		// Written out rather than reaching for `glm`, because `glm` is a vendor
		// and this module's whole claim is that nothing it exposes says what
		// produced it. Sixteen floats and two multiplies is not worth widening
		// a dependency for.
		struct Matrix {
			std::array<float, 16> Values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

			float At(int row, int column) const {
				return Values[static_cast<size_t>(column) * 4 + row];
			}
			float &At(int row, int column) {
				return Values[static_cast<size_t>(column) * 4 + row];
			}
		};

		Matrix Multiply(const Matrix &left, const Matrix &right) {
			Matrix result;
			for (int row = 0; row < 4; row++) {
				for (int column = 0; column < 4; column++) {
					float total = 0.0f;
					for (int index = 0; index < 4; index++) {
						total += left.At(row, index) * right.At(index, column);
					}
					result.At(row, column) = total;
				}
			}
			return result;
		}

		// The transform a node declares, either as a matrix or as translation,
		// rotation and scale. glTF allows one or the other and never both.
		Matrix TransformOf(const json &node) {
			if (node.contains("matrix") && node["matrix"].is_array() && node["matrix"].size() == 16) {
				Matrix matrix;
				for (size_t index = 0; index < 16; index++) {
					matrix.Values[index] = node["matrix"][index].get<float>();
				}
				return matrix;
			}

			float translation[3] = {0, 0, 0};
			float rotation[4] = {0, 0, 0, 1};
			float scale[3] = {1, 1, 1};

			if (node.contains("translation") && node["translation"].size() == 3) {
				for (size_t index = 0; index < 3; index++) {
					translation[index] = node["translation"][index].get<float>();
				}
			}
			if (node.contains("rotation") && node["rotation"].size() == 4) {
				for (size_t index = 0; index < 4; index++) {
					rotation[index] = node["rotation"][index].get<float>();
				}
			}
			if (node.contains("scale") && node["scale"].size() == 3) {
				for (size_t index = 0; index < 3; index++) {
					scale[index] = node["scale"][index].get<float>();
				}
			}

			// Quaternion to rotation matrix, then scale on the right so it stays
			// a scale rather than becoming a shear - `render::ToGpu` folds a
			// half-extent in for the same reason and states it the same way.
			const float x = rotation[0], y = rotation[1], z = rotation[2], w = rotation[3];
			Matrix matrix;
			matrix.At(0, 0) = (1 - 2 * (y * y + z * z)) * scale[0];
			matrix.At(1, 0) = (2 * (x * y + z * w)) * scale[0];
			matrix.At(2, 0) = (2 * (x * z - y * w)) * scale[0];
			matrix.At(0, 1) = (2 * (x * y - z * w)) * scale[1];
			matrix.At(1, 1) = (1 - 2 * (x * x + z * z)) * scale[1];
			matrix.At(2, 1) = (2 * (y * z + x * w)) * scale[1];
			matrix.At(0, 2) = (2 * (x * z + y * w)) * scale[2];
			matrix.At(1, 2) = (2 * (y * z - x * w)) * scale[2];
			matrix.At(2, 2) = (1 - 2 * (x * x + y * y)) * scale[2];
			matrix.At(0, 3) = translation[0];
			matrix.At(1, 3) = translation[1];
			matrix.At(2, 3) = translation[2];
			return matrix;
		}

		// The matrix a normal is transformed by, which is not the one a position
		// is.
		//
		// **The inverse transpose of the upper 3x3, and the reason it cannot be
		// skipped is non-uniform scale.** A node scaled twice as wide as it is
		// tall tilts every normal that is not on an axis, and the result is a
		// model lit as if its surfaces faced somewhere else - which reads as a
		// lighting bug rather than as an import one. A singular matrix falls
		// back to the identity, because a node scaled to zero has no normals
		// worth arguing about.
		Matrix NormalMatrixOf(const Matrix &transform) {
			const float a = transform.At(0, 0), b = transform.At(0, 1), c = transform.At(0, 2);
			const float d = transform.At(1, 0), e = transform.At(1, 1), f = transform.At(1, 2);
			const float g = transform.At(2, 0), h = transform.At(2, 1), i = transform.At(2, 2);

			const float determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
			Matrix result;
			if (std::abs(determinant) < 1e-12f) {
				return result;
			}

			const float inverse = 1.0f / determinant;
			// The transpose of the inverse, written directly: entry (row,
			// column) of the transposed inverse is the cofactor at (row, column).
			result.At(0, 0) = (e * i - f * h) * inverse;
			result.At(0, 1) = (f * g - d * i) * inverse;
			result.At(0, 2) = (d * h - e * g) * inverse;
			result.At(1, 0) = (c * h - b * i) * inverse;
			result.At(1, 1) = (a * i - c * g) * inverse;
			result.At(1, 2) = (b * g - a * h) * inverse;
			result.At(2, 0) = (b * f - c * e) * inverse;
			result.At(2, 1) = (c * d - a * f) * inverse;
			result.At(2, 2) = (a * e - b * d) * inverse;
			return result;
		}

		void TransformPoint(const Matrix &matrix, float point[3]) {
			const float x = point[0], y = point[1], z = point[2];
			point[0] = matrix.At(0, 0) * x + matrix.At(0, 1) * y + matrix.At(0, 2) * z + matrix.At(0, 3);
			point[1] = matrix.At(1, 0) * x + matrix.At(1, 1) * y + matrix.At(1, 2) * z + matrix.At(1, 3);
			point[2] = matrix.At(2, 0) * x + matrix.At(2, 1) * y + matrix.At(2, 2) * z + matrix.At(2, 3);
		}

		void TransformDirection(const Matrix &matrix, float direction[3]) {
			const float x = direction[0], y = direction[1], z = direction[2];
			direction[0] = matrix.At(0, 0) * x + matrix.At(0, 1) * y + matrix.At(0, 2) * z;
			direction[1] = matrix.At(1, 0) * x + matrix.At(1, 1) * y + matrix.At(1, 2) * z;
			direction[2] = matrix.At(2, 0) * x + matrix.At(2, 1) * y + matrix.At(2, 2) * z;
		}

		// glTF component types, as the specification numbers them.
		enum : uint32_t {
			BYTE = 5120,
			UNSIGNED_BYTE = 5121,
			SHORT = 5122,
			UNSIGNED_SHORT = 5123,
			UNSIGNED_INT = 5125,
			FLOAT = 5126,
		};

		uint32_t SizeOfComponent(uint32_t componentType) {
			switch (componentType) {
			case BYTE:
			case UNSIGNED_BYTE:
				return 1;
			case SHORT:
			case UNSIGNED_SHORT:
				return 2;
			case UNSIGNED_INT:
			case FLOAT:
				return 4;
			default:
				return 0;
			}
		}

		uint32_t ComponentsOfType(std::string_view type) {
			if (type == "SCALAR") {
				return 1;
			}
			if (type == "VEC2") {
				return 2;
			}
			if (type == "VEC3") {
				return 3;
			}
			if (type == "VEC4") {
				return 4;
			}
			if (type == "MAT4") {
				return 16;
			}
			return 0;
		}

		// Everything needed to walk one accessor, resolved once.
		struct Accessor {
			const std::byte *Data = nullptr;
			size_t Stride = 0;
			uint32_t Count = 0;
			uint32_t Components = 0;
			uint32_t ComponentType = 0;
			bool Normalised = false;
		};

		// Whether `length` bytes at `offset` lie inside `size`. Both come from the
		// file as 64 bit numbers, so their sum can wrap and is never taken.
		bool Contains(uint64_t size, uint64_t offset, uint64_t length) {
			return offset <= size && length <= size - offset;
		}

		// Resolves an accessor against the buffer, checking every offset and
		// length against what is actually there.
		//
		// **Sparse accessors are refused rather than half-honoured**: an
		// accessor with a sparse override whose base is read alone produces the
		// mesh before the override, which is geometry that is subtly and
		// invisibly wrong. Morph targets go through `ReadDisplacements`.
		bool ResolveAccessor(
			const json &document,
			const json &accessor,
			std::span<const std::byte> buffer,
			Accessor &out,
			std::string &failure
		) {
			if (accessor.contains("sparse")) {
				failure = "gltf: sparse accessors are not supported";
				return false;
			}

			out.Count = accessor.value("count", 0u);
			out.ComponentType = accessor.value("componentType", 0u);
			out.Components = ComponentsOfType(accessor.value("type", std::string()));
			out.Normalised = accessor.value("normalized", false);

			const uint32_t componentBytes = SizeOfComponent(out.ComponentType);
			if (componentBytes == 0 || out.Components == 0) {
				failure = "gltf: unknown accessor component type";
				return false;
			}
			if (out.Count == 0 || out.Count > MAXIMUM_IMPORTED_INDICES) {
				failure = "gltf: accessor count is zero or implausible";
				return false;
			}

			// An accessor with no buffer view reads as zeroes by the
			// specification. Refused instead: it only appears with sparse
			// accessors, which are already refused above.
			if (!accessor.contains("bufferView")) {
				failure = "gltf: accessor without a buffer view is not supported";
				return false;
			}

			const size_t viewIndex = accessor["bufferView"].get<size_t>();
			if (!document.contains("bufferViews") || viewIndex >= document["bufferViews"].size()) {
				failure = "gltf: buffer view index out of range";
				return false;
			}
			const json &view = document["bufferViews"][viewIndex];

			const uint64_t viewOffset = view.value("byteOffset", 0ull);
			const uint64_t viewLength = view.value("byteLength", 0ull);
			const uint64_t accessorOffset = accessor.value("byteOffset", 0ull);
			const uint64_t elementBytes = static_cast<uint64_t>(componentBytes) * out.Components;
			const uint64_t stride =
				view.value("byteStride", 0ull) != 0 ? view["byteStride"].get<uint64_t>() : elementBytes;

			if (stride < elementBytes) {
				failure = "gltf: buffer view stride is smaller than one element";
				return false;
			}
			if (!Contains(buffer.size(), viewOffset, viewLength)) {
				failure = "gltf: buffer view runs past the end of the buffer";
				return false;
			}
			if (accessorOffset > viewLength || stride > viewLength) {
				failure = "gltf: accessor runs past the end of its buffer view";
				return false;
			}

			// One element at the offset, then room for the rest at the stride.
			// This is the whole bounds check: an accessor that passes it cannot
			// read outside its view whatever the counts say. Divided rather than
			// multiplied, because the file's stride can wrap a product.
			if (!Contains(viewLength, accessorOffset, elementBytes) ||
				(out.Count > 1 && stride > (viewLength - accessorOffset - elementBytes) / (out.Count - 1))) {
				failure = "gltf: accessor runs past the end of its buffer view";
				return false;
			}

			out.Data = buffer.data() + viewOffset + accessorOffset;
			out.Stride = static_cast<size_t>(stride);
			return true;
		}

		// `ResolveAccessor` of the document's accessor `index`.
		bool Resolve(
			const json &document,
			size_t index,
			std::span<const std::byte> buffer,
			Accessor &out,
			std::string &failure
		) {
			if (!document.contains("accessors") || index >= document["accessors"].size()) {
				failure = "gltf: accessor index out of range";
				return false;
			}
			return ResolveAccessor(document, document["accessors"][index], buffer, out, failure);
		}

		// Reads one component of one element as a float, applying the
		// normalisation glTF declares for integer attributes.
		float ReadFloatComponent(const Accessor &accessor, uint32_t element, uint32_t component) {
			const std::byte *base = accessor.Data + static_cast<size_t>(element) * accessor.Stride +
									static_cast<size_t>(component) * SizeOfComponent(accessor.ComponentType);

			switch (accessor.ComponentType) {
			case FLOAT: {
				float value = 0.0f;
				std::memcpy(&value, base, sizeof(float));
				return value;
			}
			case UNSIGNED_BYTE: {
				const uint8_t value = static_cast<uint8_t>(*base);
				return accessor.Normalised ? static_cast<float>(value) / 255.0f : static_cast<float>(value);
			}
			case UNSIGNED_SHORT: {
				uint16_t value = 0;
				std::memcpy(&value, base, sizeof(uint16_t));
				return accessor.Normalised ? static_cast<float>(value) / 65535.0f : static_cast<float>(value);
			}
			case BYTE: {
				const int8_t value = static_cast<int8_t>(*base);
				return accessor.Normalised ? std::max(static_cast<float>(value) / 127.0f, -1.0f)
										   : static_cast<float>(value);
			}
			case SHORT: {
				int16_t value = 0;
				std::memcpy(&value, base, sizeof(int16_t));
				return accessor.Normalised ? std::max(static_cast<float>(value) / 32767.0f, -1.0f)
										   : static_cast<float>(value);
			}
			case UNSIGNED_INT: {
				uint32_t value = 0;
				std::memcpy(&value, base, sizeof(uint32_t));
				return static_cast<float>(value);
			}
			default:
				return 0.0f;
			}
		}

		// Points `out` at `count` tightly packed elements in a buffer view, which is
		// how a sparse accessor's indices and values are stored.
		bool ResolvePacked(
			const json &document,
			const json &source,
			std::span<const std::byte> buffer,
			uint32_t componentType,
			uint32_t components,
			uint32_t count,
			Accessor &out,
			std::string &failure
		) {
			const size_t viewIndex = source.at("bufferView").get<size_t>();
			if (!document.contains("bufferViews") || viewIndex >= document["bufferViews"].size()) {
				failure = "gltf: buffer view index out of range";
				return false;
			}
			const json &view = document["bufferViews"][viewIndex];
			const uint64_t viewOffset = view.value("byteOffset", 0ull);
			const uint64_t viewLength = view.value("byteLength", 0ull);
			const uint64_t offset = source.value("byteOffset", 0ull);
			const uint64_t elementBytes = static_cast<uint64_t>(SizeOfComponent(componentType)) * components;
			if (elementBytes == 0) {
				failure = "gltf: unknown accessor component type";
				return false;
			}
			if (viewLength > buffer.size() || viewOffset > buffer.size() - viewLength ||
				offset > viewLength || elementBytes * count > viewLength - offset) {
				failure = "gltf: sparse accessor runs past the end of its buffer view";
				return false;
			}
			out.Data = buffer.data() + viewOffset + offset;
			out.Stride = static_cast<size_t>(elementBytes);
			out.Count = count;
			out.Components = components;
			out.ComponentType = componentType;
			return true;
		}

		uint32_t ReadIndexComponent(const Accessor &accessor, uint32_t element) {
			const std::byte *base = accessor.Data + static_cast<size_t>(element) * accessor.Stride;
			switch (accessor.ComponentType) {
			case UNSIGNED_BYTE:
				return static_cast<uint8_t>(*base);
			case UNSIGNED_SHORT: {
				uint16_t value = 0;
				std::memcpy(&value, base, sizeof(uint16_t));
				return value;
			}
			case UNSIGNED_INT: {
				uint32_t value = 0;
				std::memcpy(&value, base, sizeof(uint32_t));
				return value;
			}
			default:
				return 0;
			}
		}

		// Reads a morph target's VEC3 attribute whole, one element per vertex.
		//
		// **The one place a sparse accessor is honoured.** A face target moves a few
		// vertices of many, so exporters store targets sparse, with no buffer view
		// behind them; the specification reads the missing elements as zero, which
		// for a displacement is "does not move".
		bool ReadDisplacements(
			const json &document,
			size_t index,
			std::span<const std::byte> buffer,
			uint32_t vertexCount,
			std::vector<std::array<float, 3>> &out,
			std::string &failure
		) {
			if (!document.contains("accessors") || index >= document["accessors"].size()) {
				failure = "gltf: accessor index out of range";
				return false;
			}
			const json &accessor = document["accessors"][index];
			const uint32_t componentType = accessor.value("componentType", 0u);
			const bool normalised = accessor.value("normalized", false);
			// Compared before anything is allocated: `vertexCount` elements are known
			// to be in the file, and a sparse accessor alone could claim any number.
			if (accessor.value("type", std::string()) != "VEC3" ||
				accessor.value("count", 0u) != vertexCount) {
				failure = "gltf: a morph target attribute is not one VEC3 per vertex";
				return false;
			}
			out.assign(vertexCount, {0.0f, 0.0f, 0.0f});
			const auto readRow = [](const Accessor &from, uint32_t element, std::array<float, 3> &row) {
				for (uint32_t axis = 0; axis < 3; axis++) {
					row[axis] = ReadFloatComponent(from, element, axis);
				}
			};
			if (accessor.contains("bufferView")) {
				json dense = accessor;
				dense.erase("sparse");
				Accessor base;
				if (!ResolveAccessor(document, dense, buffer, base, failure)) {
					return false;
				}
				for (uint32_t element = 0; element < vertexCount; element++) {
					readRow(base, element, out[element]);
				}
			}
			if (!accessor.contains("sparse")) {
				return true;
			}
			const json &sparse = accessor["sparse"];
			const uint32_t count = sparse.value("count", 0u);
			if (count == 0 || count > vertexCount) {
				failure = "gltf: sparse accessor count is zero or past its accessor";
				return false;
			}
			const uint32_t indexType = sparse.at("indices").value("componentType", 0u);
			if (indexType != UNSIGNED_BYTE && indexType != UNSIGNED_SHORT && indexType != UNSIGNED_INT) {
				failure = "gltf: sparse accessor indices are not an unsigned integer type";
				return false;
			}
			Accessor indices;
			Accessor values;
			if (!ResolvePacked(document, sparse["indices"], buffer, indexType, 1, count, indices, failure) ||
				!ResolvePacked(
					document, sparse.at("values"), buffer, componentType, 3, count, values, failure
				)) {
				return false;
			}
			values.Normalised = normalised;
			for (uint32_t element = 0; element < count; element++) {
				const uint32_t target = ReadIndexComponent(indices, element);
				if (target >= vertexCount) {
					failure = "gltf: sparse accessor index is past its accessor";
					return false;
				}
				readRow(values, element, out[target]);
			}
			return true;
		}

		uint16_t ReadJointComponent(const Accessor &accessor, uint32_t element, uint32_t component) {
			const std::byte *base = accessor.Data + static_cast<size_t>(element) * accessor.Stride +
									static_cast<size_t>(component) * SizeOfComponent(accessor.ComponentType);
			if (accessor.ComponentType == UNSIGNED_BYTE) {
				return static_cast<uint8_t>(*base);
			}

			uint16_t value = 0;
			std::memcpy(&value, base, sizeof(uint16_t));
			return value;
		}

		// One `JOINTS_n` and `WEIGHTS_n` pair, each a VEC4.
		struct InfluenceSet {
			Accessor Joints;
			Accessor Weights;
		};

		// Gathers one vertex's weighted influences from every set. Zero weights
		// are dropped, so their joint slot never reaches the vertex.
		bool ReadInfluences(
			std::span<const InfluenceSet> sets,
			uint32_t element,
			size_t jointCount,
			std::vector<detail::JointWeight> &out,
			std::string &failure
		) {
			out.clear();
			for (const InfluenceSet &set : sets) {
				for (uint32_t component = 0; component < 4; component++) {
					const uint16_t joint = ReadJointComponent(set.Joints, element, component);
					const float weight = ReadFloatComponent(set.Weights, element, component);
					if (joint >= jointCount) {
						failure = "gltf: joint index is outside the skin palette";
						return false;
					}
					if (!std::isfinite(weight) || weight < 0.0f) {
						failure = "gltf: skin weight is negative or non-finite";
						return false;
					}
					if (weight == 0.0f) continue;
					out.push_back({joint, weight});
				}
			}
			return true;
		}

		// A rigid frame from a glTF matrix. Scale is dropped by normalising the
		// basis, which is `scene::Bone`'s refusal applied at the boundary.
		core::CFrame FrameOf(const Matrix &matrix) {
			const auto column = [&matrix](int index) {
				return core::Vector3(matrix.At(0, index), matrix.At(1, index), matrix.At(2, index));
			};
			core::Vector3 right = column(0);
			core::Vector3 up = column(1);
			const float rightLength = right.Magnitude();
			const float upLength = up.Magnitude();
			if (!(rightLength > 1e-8f) || !(upLength > 1e-8f)) return core::CFrame(column(3));
			right = right * (1.0f / rightLength);
			up = up * (1.0f / upLength);
			return core::CFrame::FromMatrix(column(3), right, up);
		}

		// The node's transform in the scene, every ancestor folded in. The walk
		// is bounded by the node count, so a parent cycle ends rather than spins.
		Matrix SceneTransformOf(const json &nodes, const std::vector<size_t> &nodeParent, size_t node) {
			Matrix transform = TransformOf(nodes[node]);
			size_t walk = nodeParent[node];
			for (size_t steps = 0; walk != std::numeric_limits<size_t>::max() && steps < nodes.size();
				 steps++) {
				transform = Multiply(TransformOf(nodes[walk]), transform);
				walk = nodeParent[walk];
			}
			return transform;
		}

		// Reads the skin's joints in palette order, reordered so every parent
		// precedes its children. `remap[old]` is the new slot of old slot `old`,
		// or `NO_PARENT` for a joint left out.
		//
		// **Rest frames come from each joint's place in the scene, not from its
		// node alone.** A non-joint node above a joint, an exporter's `Armature`
		// turned upright and scaled to centimetres, is part of where the joint
		// is at bind time, and the inverse bind matrices include it. Each
		// joint's scene transform is split into a rigid frame and its axis
		// scales; `Rest` is the rigid frame relative to the parent joint's, and
		// the scale moves onto the inverse bind, so `Rest` chain times
		// `InverseBind` equals the file's joint matrix times its inverse bind
		// whenever the scale is uniform.
		//
		// **A skin past the palette ceiling keeps only the joints a vertex
		// weights**, each hanging off its nearest kept ancestor, rather than
		// refusing the model: a face rig's hundreds of helper joints often bind
		// nothing. `used` is per old slot.
		bool ReadSkeleton(
			const json &document,
			const json &skin,
			std::span<const std::byte> binary,
			const std::vector<bool> &used,
			std::vector<assets::MeshJoint> &out,
			std::vector<uint16_t> &remap,
			std::vector<ImportNote> &notes,
			std::string &failure
		) {
			const json &nodes = document["nodes"];
			const size_t count = skin["joints"].size();
			std::vector<size_t> jointNodes(count);
			std::vector<size_t> nodeSlot(nodes.size(), std::numeric_limits<size_t>::max());
			for (size_t joint = 0; joint < count; joint++) {
				jointNodes[joint] = skin["joints"][joint].get<size_t>();
				if (jointNodes[joint] >= nodes.size() ||
					nodeSlot[jointNodes[joint]] != std::numeric_limits<size_t>::max()) {
					failure = "gltf: skin joint names a missing or repeated node";
					return false;
				}
				nodeSlot[jointNodes[joint]] = joint;
			}
			std::vector<size_t> nodeParent(nodes.size(), std::numeric_limits<size_t>::max());
			for (size_t node = 0; node < nodes.size(); node++) {
				if (!nodes[node].contains("children")) continue;
				for (const json &child : nodes[node]["children"]) {
					const size_t index = child.get<size_t>();
					if (index < nodes.size()) nodeParent[index] = node;
				}
			}

			std::vector<bool> kept(count, true);
			size_t keptCount = count;
			if (count > assets::Mesh::MAXIMUM_JOINTS) {
				keptCount = 0;
				for (size_t joint = 0; joint < count; joint++) {
					kept[joint] = used[joint];
					keptCount += used[joint] ? 1 : 0;
				}
				if (keptCount > assets::Mesh::MAXIMUM_JOINTS) {
					failure = "gltf: the skin weights more joints than the palette holds";
					return false;
				}
				notes.push_back(
					{ImportSeverity::Warning,
					 skin.value("name", std::string("skin")),
					 "it has " + std::to_string(count) + " joints, past the palette's " +
						 std::to_string(assets::Mesh::MAXIMUM_JOINTS) + "; the " +
						 std::to_string(count - keptCount) + " no vertex weights are left out"}
				);
			}

			// The nearest ancestor that is itself a kept joint, in old slots.
			std::vector<size_t> parentSlot(count, std::numeric_limits<size_t>::max());
			for (size_t joint = 0; joint < count; joint++) {
				size_t walk = nodeParent[jointNodes[joint]];
				for (size_t steps = 0; walk != std::numeric_limits<size_t>::max() && steps < nodes.size();
					 steps++) {
					if (nodeSlot[walk] != std::numeric_limits<size_t>::max() && kept[nodeSlot[walk]]) {
						parentSlot[joint] = nodeSlot[walk];
						break;
					}
					walk = nodeParent[walk];
				}
			}

			// Each joint's scene transform as a rigid frame, and its inverse bind
			// with the joint's axis scales applied on the left.
			std::vector<core::CFrame> worlds(count);
			std::vector<core::CFrame> inverseBinds(count);
			Accessor matrices;
			const bool haveMatrices = skin.contains("inverseBindMatrices");
			if (haveMatrices) {
				if (!Resolve(
						document, skin["inverseBindMatrices"].get<size_t>(), binary, matrices, failure
					)) {
					return false;
				}
				if (matrices.Components != 16 || matrices.ComponentType != FLOAT || matrices.Count < count) {
					failure = "gltf: inverseBindMatrices is not one float MAT4 per joint";
					return false;
				}
			}
			for (uint32_t joint = 0; joint < count; joint++) {
				if (!kept[joint]) continue;
				const Matrix world = SceneTransformOf(nodes, nodeParent, jointNodes[joint]);
				worlds[joint] = FrameOf(world);
				// Missing inverse bind matrices are identities by the specification.
				Matrix inverse;
				if (haveMatrices) {
					for (uint32_t component = 0; component < 16; component++) {
						inverse.Values[component] = ReadFloatComponent(matrices, joint, component);
					}
				}
				for (int axis = 0; axis < 3; axis++) {
					const float scale = std::sqrt(
						world.At(0, axis) * world.At(0, axis) + world.At(1, axis) * world.At(1, axis) +
						world.At(2, axis) * world.At(2, axis)
					);
					for (int column = 0; column < 4; column++) {
						inverse.At(axis, column) *= scale;
					}
				}
				inverseBinds[joint] = FrameOf(inverse);
			}

			// Parents first, keeping file order among siblings. A joint whose
			// parent slot is not yet placed waits for a later sweep; a cycle
			// would never place, and glTF forbids one.
			remap.assign(count, assets::MeshJoint::NO_PARENT);
			std::vector<size_t> order;
			order.reserve(keptCount);
			while (order.size() < keptCount) {
				const size_t before = order.size();
				for (size_t joint = 0; joint < count; joint++) {
					if (!kept[joint] || remap[joint] != assets::MeshJoint::NO_PARENT) continue;
					const size_t parent = parentSlot[joint];
					if (parent != std::numeric_limits<size_t>::max() &&
						remap[parent] == assets::MeshJoint::NO_PARENT)
						continue;
					remap[joint] = static_cast<uint16_t>(order.size());
					order.push_back(joint);
				}
				if (order.size() == before) {
					failure = "gltf: skin joints form a cycle";
					return false;
				}
			}

			out.resize(keptCount);
			for (size_t slot = 0; slot < keptCount; slot++) {
				const size_t joint = order[slot];
				const json &node = nodes[jointNodes[joint]];
				assets::MeshJoint &entry = out[slot];
				entry.Name = node.value("name", std::string("joint") + std::to_string(joint));
				if (entry.Name.size() > assets::Mesh::MAXIMUM_MATERIAL_BYTES)
					entry.Name.resize(assets::Mesh::MAXIMUM_MATERIAL_BYTES);
				const bool root = parentSlot[joint] == std::numeric_limits<size_t>::max();
				entry.Parent = root ? assets::MeshJoint::NO_PARENT : remap[parentSlot[joint]];
				entry.Rest = root ? worlds[joint] : worlds[parentSlot[joint]].Inverse() * worlds[joint];
				entry.InverseBind = inverseBinds[joint];
			}
			return true;
		}

		// Moves the vertices to where the targets' default weights put them, which
		// is what `MorphTarget::DefaultWeight` promises a reader.
		void RestAtDefaultWeights(assets::MeshData &mesh) {
			for (const assets::MorphTarget &target : mesh.Morphs) {
				if (target.DefaultWeight == 0.0f) {
					continue;
				}
				for (const assets::MorphDelta &delta : target.Deltas) {
					assets::MeshVertex &vertex = mesh.Vertices[delta.Vertex];
					for (int axis = 0; axis < 3; axis++) {
						vertex.Position[axis] += delta.Position[axis] * target.DefaultWeight;
						vertex.Normal[axis] += delta.Normal[axis] * target.DefaultWeight;
					}
				}
			}
		}

		// One primitive of one node, flattened.
		struct Piece {
			size_t MeshIndex = 0;
			size_t PrimitiveIndex = 0;
			Matrix Transform;
			size_t SkinIndex = std::numeric_limits<size_t>::max();
			size_t NodeIndex = 0;
		};

		// What a mesh calls its morph targets, in target order: the `targetNames`
		// every exporter writes into the mesh's `extras`, else `morph0` and on.
		// Unnamed, over-long and repeated names are made usable, so each stays one
		// target something can drive.
		std::vector<std::string> MorphNamesOf(const json &mesh, size_t targetCount) {
			std::vector<std::string> names;
			names.reserve(targetCount);
			const json *stated = nullptr;
			if (mesh.contains("extras") && mesh["extras"].is_object() &&
				mesh["extras"].contains("targetNames") && mesh["extras"]["targetNames"].is_array()) {
				stated = &mesh["extras"]["targetNames"];
			}
			for (size_t target = 0; target < targetCount; target++) {
				std::string name;
				if (stated != nullptr && target < stated->size() && (*stated)[target].is_string()) {
					name = (*stated)[target].get<std::string>();
				}
				if (name.size() > assets::Mesh::MAXIMUM_MORPH_NAME_BYTES) {
					name.resize(assets::Mesh::MAXIMUM_MORPH_NAME_BYTES);
				}
				if (name.empty() || std::find(names.begin(), names.end(), name) != names.end()) {
					name = "morph" + std::to_string(target);
					while (std::find(names.begin(), names.end(), name) != names.end())
						name += '_';
				}
				names.push_back(std::move(name));
			}
			return names;
		}

		// Appends one primitive's morph targets to the imported mesh. Targets of the
		// same name in several primitives or meshes are one target, so a jaw opens
		// the face and the teeth together.
		//
		// `firstVertex` is where the primitive's vertices start in the imported
		// mesh, where their normals are already transformed and normalised, and
		// `normalLengths` is what each was divided by.
		bool AppendMorphs(
			const json &document,
			const Piece &piece,
			const json &primitive,
			std::span<const std::byte> binary,
			uint32_t firstVertex,
			std::span<const float> normalLengths,
			const Matrix &normalMatrix,
			assets::MeshData &out,
			std::string &failure
		) {
			if (!primitive.contains("targets")) {
				return true;
			}
			const uint32_t vertexCount = static_cast<uint32_t>(normalLengths.size());
			const json &targets = primitive["targets"];
			if (!targets.is_array() || targets.size() > assets::Mesh::MAXIMUM_MORPH_TARGETS) {
				failure = "gltf: morph targets are not a list the mesh format can hold";
				return false;
			}
			const json &mesh = document["meshes"][piece.MeshIndex];
			const json &node = document["nodes"][piece.NodeIndex];
			const json none = json::array();
			const json &weights = node.contains("weights")	 ? node["weights"]
								  : mesh.contains("weights") ? mesh["weights"]
															 : none;
			const std::vector<std::string> names = MorphNamesOf(mesh, targets.size());

			uint64_t deltaCount = 0;
			for (const assets::MorphTarget &target : out.Morphs) {
				deltaCount += target.Deltas.size();
			}
			std::vector<std::array<float, 3>> positions;
			std::vector<std::array<float, 3>> normals;
			for (size_t index = 0; index < targets.size(); index++) {
				const json &attributes = targets[index];
				positions.assign(vertexCount, {0.0f, 0.0f, 0.0f});
				normals.assign(vertexCount, {0.0f, 0.0f, 0.0f});
				if (attributes.contains("POSITION") && !ReadDisplacements(
														   document,
														   attributes["POSITION"].get<size_t>(),
														   binary,
														   vertexCount,
														   positions,
														   failure
													   )) {
					return false;
				}
				if (attributes.contains("NORMAL") &&
					!ReadDisplacements(
						document, attributes["NORMAL"].get<size_t>(), binary, vertexCount, normals, failure
					)) {
					return false;
				}

				auto found = std::find_if(
					out.Morphs.begin(), out.Morphs.end(), [&](const assets::MorphTarget &target) {
						return target.Name == names[index];
					}
				);
				if (found == out.Morphs.end()) {
					if (out.Morphs.size() >= assets::Mesh::MAXIMUM_MORPH_TARGETS) {
						failure = "gltf: model has more morph targets than the format can hold";
						return false;
					}
					found = out.Morphs.emplace(out.Morphs.end());
					found->Name = names[index];
					if (index < weights.size()) {
						found->DefaultWeight = weights[index].get<float>();
					}
				}

				for (uint32_t vertex = 0; vertex < vertexCount; vertex++) {
					assets::MorphDelta delta;
					delta.Vertex = firstVertex + vertex;
					std::copy(positions[vertex].begin(), positions[vertex].end(), delta.Position);
					TransformDirection(piece.Transform, delta.Position);

					// The transformed and normalised displaced normal, less the base
					// one, so weight one gives the normal the file describes.
					float turned[3] = {normals[vertex][0], normals[vertex][1], normals[vertex][2]};
					if (turned[0] != 0.0f || turned[1] != 0.0f || turned[2] != 0.0f) {
						TransformDirection(normalMatrix, turned);
						const float (&base)[3] = out.Vertices[delta.Vertex].Normal;
						const float scale =
							normalLengths[vertex] > 1e-8f ? 1.0f / normalLengths[vertex] : 1.0f;
						float length = 0.0f;
						for (int axis = 0; axis < 3; axis++) {
							turned[axis] = base[axis] + turned[axis] * scale;
							length += turned[axis] * turned[axis];
						}
						length = std::sqrt(length);
						for (int axis = 0; axis < 3 && length > 1e-8f; axis++) {
							delta.Normal[axis] = turned[axis] / length - base[axis];
						}
					}

					const bool still = delta.Position[0] == 0.0f && delta.Position[1] == 0.0f &&
									   delta.Position[2] == 0.0f && delta.Normal[0] == 0.0f &&
									   delta.Normal[1] == 0.0f && delta.Normal[2] == 0.0f;
					if (still) {
						continue;
					}
					if (++deltaCount > assets::Mesh::MAXIMUM_MORPH_DELTAS) {
						failure = "gltf: model has more morph deltas than the format can hold";
						return false;
					}
					found->Deltas.push_back(delta);
				}
			}
			return true;
		}

		// Reads the document's materials and the images they name, each once.
		class Surfaces {
		  public:
			Surfaces(const json &document, std::span<const std::byte> binary, ImportedModel &out)
				: Document(document), Binary(binary), Out(out) {}

			// Where entry `index` of the document's materials is in
			// `ImportedModel::Materials`, converting it the first time.
			size_t MaterialOf(const json &materials, size_t index) {
				const auto [known, fresh] = Converted.try_emplace(index, Out.Materials.size());
				if (fresh) Out.Materials.push_back(Convert(materials[index], index));
				return known->second;
			}

		  private:
			// A name of its own for each entry, because a submesh finds its
			// material by name and glTF lets two share one or have none.
			std::string
			FreeName(std::string name, const std::string &fallback, std::set<std::string> &taken) {
				if (name.size() > assets::Mesh::MAXIMUM_MATERIAL_BYTES - 8)
					name.resize(assets::Mesh::MAXIMUM_MATERIAL_BYTES - 8);
				if (name.empty()) name = fallback;
				std::string free = name;
				for (size_t copy = 2; !taken.insert(free).second; copy++)
					free = name + "-" + std::to_string(copy);
				return free;
			}

			ImportedMaterial Convert(const json &material, size_t index) {
				ImportedMaterial out;
				out.Name = FreeName(
					material.value("name", std::string()), "material" + std::to_string(index), MaterialNames
				);
				const auto warn = [&](std::string reason) {
					Out.Notes.push_back({ImportSeverity::Warning, out.Name, std::move(reason)});
				};

				const json none = json::object();
				const json &pbr = Member(material, "pbrMetallicRoughness", none);
				if (pbr.contains("baseColorFactor") && pbr["baseColorFactor"].size() == 4)
					for (size_t channel = 0; channel < 4; channel++)
						out.BaseColour[channel] = pbr["baseColorFactor"][channel].get<float>();
				out.BaseColourMap = ImageOf(pbr, "baseColorTexture", out.Name);

				// Both factors are one when the file says nothing.
				out.MetalnessFactor = pbr.value("metallicFactor", 1.0f);
				out.RoughnessFactor = pbr.value("roughnessFactor", 1.0f);
				if (const std::string image = ImageOf(pbr, "metallicRoughnessTexture", out.Name);
					!image.empty()) {
					out.Roughness = {image, 1};
					out.Metalness = {image, 2};
				}
				out.Occlusion = {ImageOf(material, "occlusionTexture", out.Name), 0};
				if (!out.Occlusion.Image.empty() &&
					material["occlusionTexture"].value("strength", 1.0f) != 1.0f)
					warn("its occlusion map has a strength, which is read as 1");
				out.NormalMap = ImageOf(material, "normalTexture", out.Name);
				if (!out.NormalMap.empty() && material["normalTexture"].value("scale", 1.0f) != 1.0f)
					warn("its normal map has a scale, which is read as 1");

				const json &extensions = Member(material, "extensions", none);
				const float strength = Member(extensions, "KHR_materials_emissive_strength", none)
										   .value("emissiveStrength", 1.0f);
				if (material.contains("emissiveFactor") && material["emissiveFactor"].size() == 3)
					for (size_t channel = 0; channel < 3; channel++)
						out.Emissive[channel] = material["emissiveFactor"][channel].get<float>() * strength;
				// The factor starts at black, which switches the map off.
				if (out.Emissive[0] > 0.0f || out.Emissive[1] > 0.0f || out.Emissive[2] > 0.0f)
					out.EmissiveMap = ImageOf(material, "emissiveTexture", out.Name);

				out.IndexOfRefraction = Member(extensions, "KHR_materials_ior", none).value("ior", 1.5f);
				out.Transmission =
					Member(extensions, "KHR_materials_transmission", none).value("transmissionFactor", 0.0f);
				// The factor starts at zero, which switches the map off.
				const json &diffuse = Member(extensions, "KHR_materials_diffuse_transmission", none);
				out.DiffuseTransmission = diffuse.value("diffuseTransmissionFactor", 0.0f);
				if (out.DiffuseTransmission > 0.0f) {
					out.DiffuseTransmissionMap = {
						ImageOf(diffuse, "diffuseTransmissionTexture", out.Name), 3
					};
					if (diffuse.contains("diffuseTransmissionColorFactor") ||
						diffuse.contains("diffuseTransmissionColorTexture"))
						warn("light through it has a colour of its own, which is read as the surface's");
				}
				const std::string alpha = material.value("alphaMode", std::string("OPAQUE"));
				out.Alpha = alpha == "MASK"	   ? ImportedAlpha::Cutout
							: alpha == "BLEND" ? ImportedAlpha::Blend
											   : ImportedAlpha::Opaque;
				if (extensions.contains("KHR_materials_pbrSpecularGlossiness") &&
					!material.contains("pbrMetallicRoughness"))
					warn("it is described only as specular and glossiness, which is not read");
				return out;
			}

			static const json &Member(const json &object, const char *name, const json &none) {
				return object.contains(name) && object[name].is_object() ? object[name] : none;
			}

			// The image a texture slot names, or empty. Images inside the file are
			// copied out the first time.
			std::string ImageOf(const json &owner, const char *slot, const std::string &material) {
				if (!owner.contains(slot) || !owner[slot].contains("index")) return {};
				const json &info = owner[slot];
				const auto warn = [&](std::string reason) {
					Out.Notes.push_back(
						{ImportSeverity::Warning, material, std::string(slot) + " " + std::move(reason)}
					);
				};
				if (info.value("texCoord", 0) != 0)
					warn("uses a second set of coordinates; the first is used");
				if (info.contains("extensions") && info["extensions"].contains("KHR_texture_transform"))
					warn("moves or scales its coordinates, which is left out");

				const size_t texture = info["index"].get<size_t>();
				if (!Document.contains("textures") || texture >= Document["textures"].size() ||
					!Document["textures"][texture].contains("source") || !Document.contains("images")) {
					warn("names a texture with no PNG or JPEG image");
					return {};
				}
				const size_t index = Document["textures"][texture]["source"].get<size_t>();
				if (index >= Document["images"].size()) {
					warn("names an image the file does not hold");
					return {};
				}
				const auto [known, fresh] = Images.try_emplace(index);
				if (!fresh) return known->second;

				const json &image = Document["images"][index];
				const std::string fallback = "image" + std::to_string(index);
				std::vector<std::byte> held;
				if (image.contains("uri")) {
					const std::string uri = image["uri"].get<std::string>();
					if (!uri.starts_with("data:")) return known->second = UriPath(uri);
					if (!DataUri(uri, held)) {
						warn("holds an image whose base64 does not read");
						return {};
					}
				} else {
					const size_t view = image.value("bufferView", std::numeric_limits<size_t>::max());
					if (!Document.contains("bufferViews") || view >= Document["bufferViews"].size()) {
						warn("names an image with neither a file nor bytes");
						return {};
					}
					const uint64_t offset = Document["bufferViews"][view].value("byteOffset", uint64_t{0});
					const uint64_t length = Document["bufferViews"][view].value("byteLength", uint64_t{0});
					if (offset > Binary.size() || length > Binary.size() - offset) {
						warn("holds an image that runs past the end of the file");
						return {};
					}
					const auto slice =
						Binary.subspan(static_cast<size_t>(offset), static_cast<size_t>(length));
					held.assign(slice.begin(), slice.end());
				}
				known->second = FreeName(image.value("name", std::string()), fallback, ImageNames);
				Out.Embedded.push_back({known->second, std::move(held)});
				return known->second;
			}

			const json &Document;
			std::span<const std::byte> Binary;
			ImportedModel &Out;
			std::map<size_t, size_t> Converted;
			std::map<size_t, std::string> Images;
			std::set<std::string> MaterialNames;
			std::set<std::string> ImageNames;
		};

		// Walks the scene from one root, recording every mesh primitive with the
		// transform it ends up under, parents first and children in file order.
		//
		// The walk keeps its own stack: a file sets the depth of its hierarchy,
		// and one call per level would let it run the thread's stack out.
		//
		// **A skinned node contributes the identity rather than its own
		// transform**, which is the specification's rule and is easy to get
		// wrong in exactly the way that produces a model lying on its side: a
		// skinned mesh's vertices are in the skin's space, and the node's
		// transform is what the *skeleton* is placed by. The fox this was built
		// against is skinned, so this is not a corner case.
		bool Walk(
			const json &document,
			size_t root,
			std::vector<Piece> &pieces,
			std::vector<bool> &visited,
			std::string &failure
		) {
			struct Visit {
				size_t Node = 0;
				Matrix Parent;
			};
			std::vector<Visit> pending{{root, Matrix{}}};
			while (!pending.empty()) {
				const Visit visit = pending.back();
				pending.pop_back();
				// A node reachable twice, or a cycle. glTF forbids both.
				if (visit.Node >= visited.size() || visited[visit.Node]) {
					continue;
				}
				visited[visit.Node] = true;

				const json &node = document["nodes"][visit.Node];
				const Matrix here = Multiply(visit.Parent, TransformOf(node));

				if (node.contains("mesh")) {
					const size_t meshIndex = node["mesh"].get<size_t>();
					if (document.contains("meshes") && meshIndex < document["meshes"].size()) {
						const json &mesh = document["meshes"][meshIndex];
						const size_t primitives = mesh.contains("primitives") ? mesh["primitives"].size() : 0;
						// Many nodes may name one mesh, so the pieces are a product
						// of two counts the file sets. Each needs a vertex.
						if (primitives > MAXIMUM_IMPORTED_VERTICES - pieces.size()) {
							failure = "gltf: the scene has more mesh primitives than the format can hold";
							return false;
						}
						for (size_t primitive = 0; primitive < primitives; primitive++) {
							Piece piece;
							piece.MeshIndex = meshIndex;
							piece.PrimitiveIndex = primitive;
							piece.NodeIndex = visit.Node;
							if (node.contains("skin")) {
								piece.SkinIndex = node["skin"].get<size_t>();
							}
							piece.Transform =
								piece.SkinIndex != std::numeric_limits<size_t>::max() ? Matrix{} : here;
							pieces.push_back(piece);
						}
					}
				}

				if (node.contains("children")) {
					const json &children = node["children"];
					for (size_t child = children.size(); child > 0; child--) {
						pending.push_back({children[child - 1].get<size_t>(), here});
					}
				}
			}
			return true;
		}
	}

	static bool ReadGltfDocument(std::span<const std::byte> bytes, ImportedModel &out, std::string &failure) {
		std::span<const std::byte> jsonBytes = bytes;
		std::span<const std::byte> binary;

		// GLB: a twelve-byte header then length-prefixed chunks. The JSON chunk
		// is first by the specification and the binary chunk is optional.
		if (bytes.size() >= 12 && static_cast<char>(bytes[0]) == 'g' && static_cast<char>(bytes[1]) == 'l' &&
			static_cast<char>(bytes[2]) == 'T' && static_cast<char>(bytes[3]) == 'F') {
			const auto word = [&bytes](size_t offset) {
				return static_cast<uint32_t>(bytes[offset]) |
					   (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
					   (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
					   (static_cast<uint32_t>(bytes[offset + 3]) << 24);
			};

			if (word(4) != 2) {
				failure = "gltf: only version 2 is supported";
				return false;
			}

			bool haveJson = false;
			size_t offset = 12;
			while (offset + 8 <= bytes.size()) {
				const uint64_t length = word(offset);
				const uint32_t type = word(offset + 4);
				if (offset + 8 + length > bytes.size()) {
					failure = "gltf: chunk runs past the end of the file";
					return false;
				}

				if (type == 0x4E4F534A) {
					jsonBytes = bytes.subspan(offset + 8, static_cast<size_t>(length));
					haveJson = true;
				} else if (type == 0x004E4942) {
					binary = bytes.subspan(offset + 8, static_cast<size_t>(length));
				}
				offset += 8 + static_cast<size_t>(length);
			}

			if (!haveJson) {
				failure = "gltf: no json chunk";
				return false;
			}
		}

		json document;
		try {
			document = json::parse(
				reinterpret_cast<const char *>(jsonBytes.data()),
				reinterpret_cast<const char *>(jsonBytes.data()) + jsonBytes.size()
			);
		} catch (const json::exception &error) {
			// Caught because malformed JSON is an ordinary property of an input
			// file and the caller is a bake tool that names the file and
			// carries on to the next.
			failure = std::string("gltf: ") + error.what();
			return false;
		}

		if (!document.is_object() || !document.contains("nodes") || !document["nodes"].is_array()) {
			failure = "gltf: no nodes";
			return false;
		}

		// An external buffer is refused. Following a `uri` would mean this module
		// reading a file, and it has no filesystem by design. One written into
		// the JSON itself is as good as a binary chunk.
		std::vector<std::byte> written;
		if (document.contains("buffers")) {
			for (const json &buffer : document["buffers"]) {
				if (!buffer.contains("uri")) continue;
				const std::string uri = buffer["uri"].get<std::string>();
				if (!uri.starts_with("data:")) {
					failure = "gltf: external buffers are not read here, join them with PackGltf";
					return false;
				}
				if (document["buffers"].size() != 1) {
					failure = "gltf: more than one buffer is not supported, use a .glb";
					return false;
				}
				if (!DataUri(uri, written)) {
					failure = "gltf: the buffer's base64 does not read";
					return false;
				}
				binary = written;
			}
		}

		std::vector<Piece> pieces;
		std::vector<bool> visited(document["nodes"].size(), false);

		if (document.contains("scenes") && document["scenes"].is_array() && !document["scenes"].empty()) {
			const size_t sceneIndex = document.value("scene", 0u);
			const json &scene = document["scenes"][std::min(sceneIndex, document["scenes"].size() - 1)];
			if (scene.contains("nodes")) {
				for (const json &node : scene["nodes"]) {
					if (!Walk(document, node.get<size_t>(), pieces, visited, failure)) {
						return false;
					}
				}
			}
		} else {
			// No scene at all is legal and means "the nodes are the scene".
			for (size_t index = 0; index < document["nodes"].size(); index++) {
				if (!Walk(document, index, pieces, visited, failure)) {
					return false;
				}
			}
		}

		if (pieces.empty()) {
			failure = "gltf: no mesh in the scene";
			return false;
		}

		ImportedModel imported;
		size_t importedSkin = std::numeric_limits<size_t>::max();
		// Which of the skin's joints some vertex weights, by file slot.
		std::vector<bool> usedJoints;
		std::vector<detail::JointWeight> influences;

		Surfaces surfaces(document, binary, imported);
		std::vector<std::string> textureNames;

		for (const Piece &piece : pieces) {
			const json &primitive = document["meshes"][piece.MeshIndex]["primitives"][piece.PrimitiveIndex];
			const bool skinned = piece.SkinIndex != std::numeric_limits<size_t>::max();
			size_t jointCount = 0;
			if (skinned) {
				if (!document.contains("skins") || !document["skins"].is_array() ||
					piece.SkinIndex >= document["skins"].size()) {
					failure = "gltf: skin index out of range";
					return false;
				}
				const json &skin = document["skins"][piece.SkinIndex];
				// A vertex names a joint in sixteen bits; a skin past the
				// palette ceiling is trimmed to its weighted joints later.
				if (!skin.contains("joints") || !skin["joints"].is_array() || skin["joints"].empty() ||
					skin["joints"].size() > std::numeric_limits<uint16_t>::max()) {
					failure = "gltf: skin has no joints or more than a joint index can name";
					return false;
				}
				if (importedSkin != std::numeric_limits<size_t>::max() && importedSkin != piece.SkinIndex) {
					failure = "gltf: one imported mesh cannot contain more than one skin";
					return false;
				}
				importedSkin = piece.SkinIndex;
				jointCount = skin["joints"].size();
				usedJoints.resize(jointCount, false);
			}

			const auto skip = [&](std::string reason) {
				imported.Notes.push_back(
					{ImportSeverity::Warning,
					 document["meshes"][piece.MeshIndex].value(
						 "name", "mesh " + std::to_string(piece.MeshIndex)
					 ),
					 "primitive " + std::to_string(piece.PrimitiveIndex) + " " + std::move(reason)}
				);
			};

			// Mode 4 is triangles. The strip and fan modes are a different
			// index expansion and the line and point modes are not geometry
			// this renders, so both are skipped rather than mis-expanded.
			if (primitive.value("mode", 4u) != 4u) {
				skip(
					"is mode " + std::to_string(primitive.value("mode", 4u)) +
					", not triangles, and is left out"
				);
				continue;
			}
			if (!primitive.contains("attributes") || !primitive["attributes"].contains("POSITION")) {
				skip("has no positions and is left out");
				continue;
			}

			Accessor positions;
			if (!Resolve(
					document, primitive["attributes"]["POSITION"].get<size_t>(), binary, positions, failure
				)) {
				return false;
			}

			Accessor normals;
			const bool haveNormals =
				primitive["attributes"].contains("NORMAL") &&
				Resolve(document, primitive["attributes"]["NORMAL"].get<size_t>(), binary, normals, failure);

			Accessor texCoords;
			const bool haveTexCoords =
				primitive["attributes"].contains("TEXCOORD_0") &&
				Resolve(
					document, primitive["attributes"]["TEXCOORD_0"].get<size_t>(), binary, texCoords, failure
				);

			// The reads below take three, three and two components of an element
			// whatever the accessor said it had.
			if (positions.Components < 3 || (haveNormals && normals.Components < 3) ||
				(haveTexCoords && texCoords.Components < 2)) {
				failure = "gltf: a vertex attribute has too few components";
				return false;
			}

			// Every `JOINTS_n` and `WEIGHTS_n` pair, so a vertex with more than
			// four influences keeps its heaviest four rather than whichever
			// four the exporter wrote first.
			std::vector<InfluenceSet> influenceSets;
			for (size_t set = 0;; set++) {
				const std::string jointsName = "JOINTS_" + std::to_string(set);
				const std::string weightsName = "WEIGHTS_" + std::to_string(set);
				const bool hasJoints = primitive["attributes"].contains(jointsName);
				const bool hasWeights = primitive["attributes"].contains(weightsName);
				if (!hasJoints && !hasWeights && (set > 0 || !skinned)) break;
				if (!hasJoints || !hasWeights || !skinned) {
					failure = "gltf: a skinned primitive requires matching " + jointsName + " and " +
							  weightsName + " attributes";
					return false;
				}
				InfluenceSet influence;
				Accessor &joints = influence.Joints;
				Accessor &weights = influence.Weights;
				if (!Resolve(
						document, primitive["attributes"][jointsName].get<size_t>(), binary, joints, failure
					) ||
					!Resolve(
						document, primitive["attributes"][weightsName].get<size_t>(), binary, weights, failure
					)) {
					return false;
				}
				if (joints.Components != 4 ||
					(joints.ComponentType != UNSIGNED_BYTE && joints.ComponentType != UNSIGNED_SHORT) ||
					joints.Normalised) {
					failure = "gltf: " + jointsName + " must be an unnormalized unsigned VEC4";
					return false;
				}
				const bool validWeightType =
					weights.ComponentType == FLOAT ||
					((weights.ComponentType == UNSIGNED_BYTE || weights.ComponentType == UNSIGNED_SHORT) &&
					 weights.Normalised);
				if (weights.Components != 4 || !validWeightType) {
					failure = "gltf: " + weightsName + " must be a float or normalized unsigned VEC4";
					return false;
				}
				if (joints.Count != positions.Count || weights.Count != positions.Count) {
					failure = "gltf: skin attribute counts do not match POSITION";
					return false;
				}
				influenceSets.push_back(influence);
			}

			const uint32_t firstVertex = static_cast<uint32_t>(imported.Mesh.Vertices.size());
			if (static_cast<uint64_t>(firstVertex) + positions.Count > MAXIMUM_IMPORTED_VERTICES) {
				failure = "gltf: model has more vertices than the format can hold";
				return false;
			}

			const Matrix normalMatrix = NormalMatrixOf(piece.Transform);
			std::vector<float> normalLengths(positions.Count, 0.0f);

			for (uint32_t index = 0; index < positions.Count; index++) {
				assets::MeshVertex vertex{};
				for (uint32_t axis = 0; axis < 3; axis++) {
					vertex.Position[axis] = ReadFloatComponent(positions, index, axis);
				}
				TransformPoint(piece.Transform, vertex.Position);

				if (haveNormals && index < normals.Count) {
					for (uint32_t axis = 0; axis < 3; axis++) {
						vertex.Normal[axis] = ReadFloatComponent(normals, index, axis);
					}
					TransformDirection(normalMatrix, vertex.Normal);

					const float length = std::sqrt(
						vertex.Normal[0] * vertex.Normal[0] + vertex.Normal[1] * vertex.Normal[1] +
						vertex.Normal[2] * vertex.Normal[2]
					);
					normalLengths[index] = length;
					if (length > 1e-8f) {
						for (float &component : vertex.Normal) {
							component /= length;
						}
					}
				}

				if (haveTexCoords && index < texCoords.Count) {
					vertex.TexCoord[0] = ReadFloatComponent(texCoords, index, 0);
					vertex.TexCoord[1] = ReadFloatComponent(texCoords, index, 1);
				}

				if (skinned) {
					if (!ReadInfluences(influenceSets, index, jointCount, influences, failure)) {
						return false;
					}
					detail::PackJointWeights(influences, vertex);
					for (size_t slot = 0; slot < 4; slot++)
						if (vertex.Weights[slot] != 0) usedJoints[vertex.Joints[slot]] = true;
				}

				imported.Mesh.Vertices.push_back(vertex);
			}

			if (!AppendMorphs(
					document,
					piece,
					primitive,
					binary,
					firstVertex,
					normalLengths,
					normalMatrix,
					imported.Mesh,
					failure
				)) {
				return false;
			}

			const uint32_t firstIndex = static_cast<uint32_t>(imported.Mesh.Indices.size());

			if (primitive.contains("indices")) {
				Accessor indices;
				if (!Resolve(document, primitive["indices"].get<size_t>(), binary, indices, failure)) {
					return false;
				}
				if (indices.ComponentType != UNSIGNED_BYTE && indices.ComponentType != UNSIGNED_SHORT &&
					indices.ComponentType != UNSIGNED_INT) {
					failure = "gltf: index accessor is not an unsigned integer type";
					return false;
				}

				for (uint32_t index = 0; index < indices.Count; index++) {
					const uint32_t value = ReadIndexComponent(indices, index);
					if (value >= positions.Count) {
						failure = "gltf: index past the end of its primitive";
						return false;
					}
					imported.Mesh.Indices.push_back(firstVertex + value);
				}
			} else {
				// No index accessor means the vertices are already in draw
				// order.
				for (uint32_t index = 0; index < positions.Count; index++) {
					imported.Mesh.Indices.push_back(firstVertex + index);
				}
			}

			// A run that is not whole triangles would be refused by
			// `MeshData::IsValid` later with nothing to say which primitive did
			// it, so it is trimmed here where the name is still to hand.
			const size_t beforeTrim = imported.Mesh.Indices.size();
			while ((imported.Mesh.Indices.size() - firstIndex) % 3 != 0) {
				imported.Mesh.Indices.pop_back();
			}
			if (imported.Mesh.Indices.size() != beforeTrim) {
				skip(
					"ends with " + std::to_string(beforeTrim - imported.Mesh.Indices.size()) +
					" corners that are not a whole triangle"
				);
			}
			if (imported.Mesh.Indices.size() == firstIndex) {
				continue;
			}
			if (imported.Mesh.Indices.size() > MAXIMUM_IMPORTED_INDICES) {
				failure = "gltf: model has more indices than the format can hold";
				return false;
			}

			assets::Submesh submesh;
			submesh.FirstIndex = firstIndex;
			submesh.IndexCount = static_cast<uint32_t>(imported.Mesh.Indices.size()) - firstIndex;

			if (primitive.contains("material") && document.contains("materials")) {
				const size_t materialIndex = primitive["material"].get<size_t>();
				if (materialIndex < document["materials"].size()) {
					const ImportedMaterial &material =
						imported.Materials[surfaces.MaterialOf(document["materials"], materialIndex)];
					submesh.Material = material.Name;
					submesh.Texture = material.BaseColourMap;
					std::copy(
						std::begin(material.BaseColour),
						std::end(material.BaseColour),
						std::begin(submesh.BaseColour)
					);
				}
			}

			if (!submesh.Texture.empty() &&
				std::find(textureNames.begin(), textureNames.end(), submesh.Texture) == textureNames.end()) {
				textureNames.push_back(submesh.Texture);
			}
			imported.Mesh.Submeshes.push_back(std::move(submesh));
		}

		if (imported.Mesh.Vertices.empty() || imported.Mesh.Indices.empty()) {
			failure = "gltf: no triangles";
			return false;
		}

		if (importedSkin != std::numeric_limits<size_t>::max()) {
			std::vector<uint16_t> remap;
			if (!ReadSkeleton(
					document,
					document["skins"][importedSkin],
					binary,
					usedJoints,
					imported.Mesh.Skeleton,
					remap,
					imported.Notes,
					failure
				)) {
				return false;
			}
			imported.Mesh.JointCount = static_cast<uint16_t>(imported.Mesh.Skeleton.size());
			// An unweighted slot names joint 0, so no slot points at a joint
			// the palette left out.
			for (assets::MeshVertex &vertex : imported.Mesh.Vertices) {
				for (size_t slot = 0; slot < 4; slot++) {
					vertex.Joints[slot] = vertex.Weights[slot] == 0 ? 0 : remap[vertex.Joints[slot]];
				}
			}
		}

		RestAtDefaultWeights(imported.Mesh);
		imported.Textures = std::move(textureNames);
		imported.Mesh.ComputeBounds();

		if (!imported.Mesh.IsValid()) {
			failure = "gltf: the imported mesh is not valid geometry";
			return false;
		}

		out = std::move(imported);
		return true;
	}

	// A field of the wrong JSON type, a string where a node index belongs,
	// throws out of `nlohmann::json`'s `get`. Caught here once, because it is
	// an ordinary property of a hostile file and the caller is a bake that
	// names the file and carries on.
	bool ReadGltf(std::span<const std::byte> bytes, ImportedModel &out, std::string &failure) {
		try {
			return ReadGltfDocument(bytes, out, failure);
		} catch (const json::exception &error) {
			failure = std::string("gltf: a field has the wrong type: ") + error.what();
			return false;
		}
	}
}
