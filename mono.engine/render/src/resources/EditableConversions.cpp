#include "resources/EditableConversions.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <exception>
#include <iterator>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		PackedMeshFormat PackedFormatOf(engine::scene::EditablePackingFormat format) {
			switch (format) {
			case engine::scene::EditablePackingFormat::Float32:
				return PackedMeshFormat::Float32;
			case engine::scene::EditablePackingFormat::Float16:
				return PackedMeshFormat::Float16;
			case engine::scene::EditablePackingFormat::Float8E4M3FN:
				return PackedMeshFormat::Float8E4M3FN;
			case engine::scene::EditablePackingFormat::Signed16:
				return PackedMeshFormat::Signed16;
			case engine::scene::EditablePackingFormat::Unsigned16:
				return PackedMeshFormat::Unsigned16;
			case engine::scene::EditablePackingFormat::Signed8:
				return PackedMeshFormat::Signed8;
			case engine::scene::EditablePackingFormat::Unsigned8:
				return PackedMeshFormat::Unsigned8;
			case engine::scene::EditablePackingFormat::Signed4:
				return PackedMeshFormat::Signed4;
			case engine::scene::EditablePackingFormat::Unsigned4:
				return PackedMeshFormat::Unsigned4;
			case engine::scene::EditablePackingFormat::Boolean:
				return PackedMeshFormat::Boolean;
			}
			return PackedMeshFormat::Float32;
		}

		// Writes the mesh format's u16 skin and answers the palette length its
		// weights reach. Weights are normalised to sum to 65535 exactly, the
		// remainder going to the largest so rounding never loses a unit.
		uint16_t
		QuantiseSkin(const engine::scene::EditableMesh &mesh, std::vector<engine::assets::MeshVertex> &out) {
			uint16_t jointCount = 0;
			for (size_t index = 0; index < out.size(); index++) {
				const auto &joints = mesh.Joints[index];
				const auto &weights = mesh.Weights[index];
				float total = 0.0f;
				for (const float weight : weights)
					total += std::max(weight, 0.0f);
				if (!(total > 0.0f) || !std::isfinite(total)) continue;
				uint32_t sum = 0;
				size_t largest = 0;
				for (size_t slot = 0; slot < 4; slot++) {
					const float share = std::max(weights[slot], 0.0f) / total;
					const auto quantised = static_cast<uint32_t>(std::lround(share * 65535.0f));
					out[index].Weights[slot] = static_cast<uint16_t>(std::min<uint32_t>(quantised, 65535));
					out[index].Joints[slot] = out[index].Weights[slot] != 0 ? joints[slot] : 0;
					sum += out[index].Weights[slot];
					if (weights[slot] > weights[largest]) largest = slot;
				}
				const int64_t correction = 65535 - static_cast<int64_t>(sum);
				out[index].Weights[largest] = static_cast<uint16_t>(out[index].Weights[largest] + correction);
				out[index].Joints[largest] = joints[largest];
				for (size_t slot = 0; slot < 4; slot++)
					if (out[index].Weights[slot] != 0)
						jointCount = std::max<uint16_t>(
							jointCount, static_cast<uint16_t>(out[index].Joints[slot] + 1)
						);
			}
			return jointCount;
		}

		// The vertices as they are. A vertex with no normal or UV takes the value a new
		// vertex would have: up, and zero.
		//
		// Raw pointers: a mesh of a hundred thousand vertices comes through here.
		void Expand(const engine::scene::EditableMesh &mesh, std::vector<engine::assets::MeshVertex> &out) {
			const size_t count = mesh.Positions.size();
			const size_t lit = std::min(mesh.Normals.size(), count);
			const size_t mapped = std::min(mesh.UVs.size(), count);
			out.resize(count);
			engine::assets::MeshVertex *const vertices = out.data();
			const engine::core::Vector3 *const positions = mesh.Positions.data();
			const engine::core::Vector3 *const normals = mesh.Normals.data();
			const engine::core::Vector2 *const uvs = mesh.UVs.data();
			for (size_t index = 0; index < count; index++) {
				engine::assets::MeshVertex &vertex = vertices[index];
				vertex.Position[0] = positions[index].X;
				vertex.Position[1] = positions[index].Y;
				vertex.Position[2] = positions[index].Z;
				vertex.Normal[0] = index < lit ? normals[index].X : 0.0f;
				vertex.Normal[1] = index < lit ? normals[index].Y : 1.0f;
				vertex.Normal[2] = index < lit ? normals[index].Z : 0.0f;
				vertex.TexCoord[0] = index < mapped ? uvs[index].X : 0.0f;
				vertex.TexCoord[1] = index < mapped ? uvs[index].Y : 0.0f;
			}
		}

		// Whether the policy of a mesh compacts one attribute.
		bool
		Packs(const engine::scene::EditableMesh &mesh, engine::scene::EditablePackingAttribute attribute) {
			return mesh.Packing.Enabled() && (mesh.Packing.Attributes & static_cast<uint8_t>(attribute)) != 0;
		}

		// Sends the values through the encoding and back, which is what a packed mesh
		// shows. They stay as they are when the encoding refuses them.
		void ThroughPacking(
			const engine::scene::EditableMesh &mesh,
			std::vector<float> &values,
			std::vector<std::byte> &scratch
		) {
			std::vector<float> decoded;
			if (engine::scene::PackEditableValues(values, mesh.Packing, scratch) &&
				engine::scene::UnpackEditableValues(scratch, values.size(), mesh.Packing, decoded))
				values = std::move(decoded);
		}

		// `Expand` with every packed attribute as it comes out of its encoding.
		void ExpandPacked(
			const engine::scene::EditableMesh &mesh,
			std::vector<engine::assets::MeshVertex> &out,
			std::vector<std::byte> &scratch
		) {
			Expand(mesh, out);
			std::vector<float> values;
			const auto through = [&]<size_t COMPONENTS>(
									 engine::scene::EditablePackingAttribute attribute,
									 float (engine::assets::MeshVertex::*field)[COMPONENTS]
								 ) {
				if (!Packs(mesh, attribute)) return;
				values.resize(out.size() * COMPONENTS);
				for (size_t index = 0; index < out.size(); index++)
					std::copy_n(out[index].*field, COMPONENTS, values.data() + index * COMPONENTS);
				ThroughPacking(mesh, values, scratch);
				for (size_t index = 0; index < out.size(); index++)
					std::copy_n(values.data() + index * COMPONENTS, COMPONENTS, out[index].*field);
			};
			using engine::scene::EditablePackingAttribute;
			through(EditablePackingAttribute::Position, &engine::assets::MeshVertex::Position);
			through(EditablePackingAttribute::Normal, &engine::assets::MeshVertex::Normal);
			through(EditablePackingAttribute::UV, &engine::assets::MeshVertex::TexCoord);
		}
	}

	engine::assets::MeshData BuildMeshData(
		const engine::scene::EditableMesh &mesh,
		const engine::scene::EditableMeshFit *fit,
		const engine::scene::MorphTargets *morphs
	) {
		// **Built once per semantic revision rather than maintained beside the
		// scene arrays.** `EditableMeshUploader` records both drawable and
		// incomplete revisions, and bulk transactions advance one revision for a
		// complete terrain-sized result. A second packed copy kept here would be
		// storage for data the ECS already owns.
		engine::assets::MeshData built;
		std::vector<std::byte> packed;
		if (mesh.Packing.Enabled())
			ExpandPacked(mesh, built.Vertices, packed);
		else
			Expand(mesh, built.Vertices);
		if (mesh.Joints.size() == mesh.Positions.size() && mesh.Weights.size() == mesh.Positions.size()) {
			built.JointCount = QuantiseSkin(mesh, built.Vertices);
		}
		for (size_t channel = 0; channel < mesh.Attributes.size(); channel++)
			if (mesh.Attributes[channel].size() == mesh.Positions.size())
				built.Attributes[channel] = mesh.Attributes[channel];
		built.Indices = mesh.Indices;
		if (morphs != nullptr)
			for (const engine::scene::MorphShape &shape : morphs->Shapes) {
				engine::assets::MorphTarget target;
				target.Name = shape.Name.Text();
				target.DefaultWeight = shape.DefaultWeight;
				// The mesh may have lost vertices since the target was made.
				for (const engine::scene::MorphVertex &vertex : shape.Vertices)
					if (vertex.Vertex < built.Vertices.size())
						target.Deltas.push_back(
							{vertex.Vertex,
							 {vertex.Position.X, vertex.Position.Y, vertex.Position.Z},
							 {vertex.Normal.X, vertex.Normal.Y, vertex.Normal.Z}}
						);
				if (!target.Deltas.empty()) built.Morphs.push_back(std::move(target));
			}

		// **One submesh run per distinct triangle colour, rather than one run
		// carrying the average of the whole mesh.**
		//
		// `assets::MeshVertex` has no colour field - `render::MeshTable` was
		// built for imported content, where a colour belongs to a material and
		// not to a vertex - so a per-vertex paint job cannot survive as one. It
		// does not follow that it has to collapse to a single average: an
		// `assets::Submesh` carries its own `BaseColour`, `MeshTable::Add` turns
		// every submesh into its own draw run with its own colour, and a mesh
		// may have as many runs as it likes.
		//
		// **Averaging the whole mesh made every script-built mesh one flat
		// colour**, which is the difference between a terrain heightfield that
		// reads as sand, grass, rock and snow and one that reads as a single mud
		// brown - and between a mirror ball with sixteen tinted facets and a
		// uniformly grey sphere. Neither looked like a missing feature; both
		// looked like the colours had simply been authored badly.
		//
		// A triangle's colour is the average of its three corners, which is the
		// same reduction as before at the only scale where it loses nothing: a
		// mesh painted a colour per face has three identical corners per face and
		// comes through exactly. A smooth gradient across a shared vertex still
		// bands, and that is the honest limit of a vertex format with no colour
		// in it.
		//
		// **Quantised to eight bits a channel before grouping**, because that is
		// the precision the colour is eventually shown at, and grouping on raw
		// floats would mint a separate draw run for two colours nothing can tell
		// apart. Runs are emitted in first-appearance order so two conversions of
		// the same mesh produce byte-identical output.
		if (!mesh.Colours.empty() && built.Indices.size() >= 3) {
			struct ColourRun {
				float Red = 0.0f;
				float Green = 0.0f;
				float Blue = 0.0f;
				float Alpha = 0.0f;
				std::vector<uint32_t> Indices;
			};

			std::vector<ColourRun> runs;
			std::unordered_map<uint32_t, size_t> slots;

			const engine::core::Color3 *colours = mesh.Colours.data();
			const float *alphas = mesh.Alphas.data();
			std::vector<engine::core::Color3> decodedColours;
			std::vector<float> decodedAlphas;
			if (Packs(mesh, engine::scene::EditablePackingAttribute::Colour)) {
				std::vector<float> values;
				values.reserve(mesh.Colours.size() * 3);
				for (const engine::core::Color3 &colour : mesh.Colours)
					values.insert(values.end(), {colour.R, colour.G, colour.B});
				ThroughPacking(mesh, values, packed);
				decodedColours.assign(mesh.Colours.begin(), mesh.Colours.end());
				for (size_t index = 0; index < decodedColours.size(); index++) {
					decodedColours[index].R = values[index * 3];
					decodedColours[index].G = values[index * 3 + 1];
					decodedColours[index].B = values[index * 3 + 2];
				}
				colours = decodedColours.data();
			}
			if (Packs(mesh, engine::scene::EditablePackingAttribute::Alpha)) {
				decodedAlphas.assign(mesh.Alphas.begin(), mesh.Alphas.end());
				ThroughPacking(mesh, decodedAlphas, packed);
				alphas = decodedAlphas.data();
			}

			const size_t coloured = mesh.Colours.size();
			const size_t faded = mesh.Alphas.size();
			const engine::core::Color3 white{1.0f, 1.0f, 1.0f};
			const auto colourOf = [&](size_t vertex) -> const engine::core::Color3 & {
				return vertex < coloured ? colours[vertex] : white;
			};
			const auto alpha = [&](size_t vertex) -> float { return vertex < faded ? alphas[vertex] : 0.0f; };
			const auto quantise = [](float value) -> uint32_t {
				const float clamped = std::clamp(value, 0.0f, 1.0f);
				return static_cast<uint32_t>(clamped * 255.0f + 0.5f);
			};

			uint32_t lastKey = 0;
			size_t slot = 0;
			for (size_t first = 0; first + 2 < built.Indices.size(); first += 3) {
				const uint32_t a = built.Indices[first];
				const uint32_t b = built.Indices[first + 1];
				const uint32_t c = built.Indices[first + 2];

				const engine::core::Color3 &one = colourOf(a), &two = colourOf(b), &three = colourOf(c);
				float components[4]{
					(one.R + two.R + three.R) / 3.0f,
					(one.G + two.G + three.G) / 3.0f,
					(one.B + two.B + three.B) / 3.0f,
				};
				// Stored as opacity, which is what `BaseColour`'s fourth channel
				// means; `EditableMesh::Alphas` holds transparency.
				components[3] = 1.0f - (alpha(a) + alpha(b) + alpha(c)) / 3.0f;

				const uint32_t key = (quantise(components[0]) << 24) | (quantise(components[1]) << 16) |
									 (quantise(components[2]) << 8) | quantise(components[3]);

				// Neighbours in the list mostly have one colour.
				if (runs.empty() || key != lastKey) {
					const auto [found, added] = slots.try_emplace(key, runs.size());
					slot = found->second;
					lastKey = key;
					if (added) {
						ColourRun run;
						run.Red = components[0];
						run.Green = components[1];
						run.Blue = components[2];
						run.Alpha = components[3];
						runs.push_back(std::move(run));
					}
				}

				runs[slot].Indices.push_back(a);
				runs[slot].Indices.push_back(b);
				runs[slot].Indices.push_back(c);
			}

			// **The index buffer is rewritten so each run is contiguous**, which
			// is what a `Submesh` is: a first index and a count into one list. The
			// vertices are untouched, so no index is remapped and the winding of
			// every triangle survives - only the order the triangles are listed
			// in changes, and nothing downstream depends on that.
			std::vector<uint32_t> ordered;
			ordered.reserve(built.Indices.size());
			for (const ColourRun &run : runs) {
				engine::assets::Submesh submesh;
				submesh.FirstIndex = static_cast<uint32_t>(ordered.size());
				submesh.IndexCount = static_cast<uint32_t>(run.Indices.size());
				submesh.BaseColour[0] = run.Red;
				submesh.BaseColour[1] = run.Green;
				submesh.BaseColour[2] = run.Blue;
				submesh.BaseColour[3] = run.Alpha;
				built.Submeshes.push_back(submesh);

				ordered.insert(ordered.end(), run.Indices.begin(), run.Indices.end());
			}
			built.Indices = std::move(ordered);
		}

		built.ComputeBounds();
		if (fit != nullptr) {
			built.Minimum = fit->Minimum;
			built.Maximum = fit->Maximum;
		}
		return built;
	}

	namespace {
		// `expanded` is what `BuildMeshData` makes of the same mesh.
		PackedMeshData
		PackMesh(const engine::scene::EditableMesh &mesh, const engine::assets::MeshData &expanded) {
			constexpr uint8_t allAttributes =
				static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position) |
				static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Normal) |
				static_cast<uint8_t>(engine::scene::EditablePackingAttribute::UV) |
				static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour) |
				static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Alpha);
			if (!mesh.Packing.Enabled() || (mesh.Packing.Attributes & ~allAttributes) != 0) return {};

			if (!expanded.IsValid()) return {};
			PackedMeshData built;
			built.Indices = expanded.Indices;
			built.Submeshes = expanded.Submeshes;
			built.Minimum = expanded.Minimum;
			built.Maximum = expanded.Maximum;
			built.VertexCount = static_cast<uint32_t>(mesh.Positions.size());

			std::array<std::vector<float>, 3> values;
			values[0].reserve(mesh.Positions.size() * 3);
			values[1].reserve(mesh.Normals.size() * 3);
			values[2].reserve(mesh.UVs.size() * 2);
			for (const engine::core::Vector3 &value : mesh.Positions) {
				values[0].push_back(value.X);
				values[0].push_back(value.Y);
				values[0].push_back(value.Z);
			}
			for (const engine::core::Vector3 &value : mesh.Normals) {
				values[1].push_back(value.X);
				values[1].push_back(value.Y);
				values[1].push_back(value.Z);
			}
			for (const engine::core::Vector2 &value : mesh.UVs) {
				values[2].push_back(value.X);
				values[2].push_back(value.Y);
			}

			const engine::scene::EditablePackingAttribute attributes[] = {
				engine::scene::EditablePackingAttribute::Position,
				engine::scene::EditablePackingAttribute::Normal,
				engine::scene::EditablePackingAttribute::UV,
			};
			const uint32_t components[] = {3, 3, 2};
			for (size_t index = 0; index < built.Streams.size(); ++index) {
				while (built.Vertices.size() % 4 != 0)
					built.Vertices.push_back(std::byte{0});
				engine::scene::EditablePacking policy = mesh.Packing;
				if ((policy.Attributes & static_cast<uint8_t>(attributes[index])) == 0)
					policy.Format = engine::scene::EditablePackingFormat::Float32;
				std::vector<std::byte> encoded;
				if (!engine::scene::PackEditableValues(values[index], policy, encoded)) return {};
				PackedMeshStream &stream = built.Streams[index];
				stream.ByteOffset = static_cast<uint32_t>(built.Vertices.size());
				stream.ByteCount = static_cast<uint32_t>(encoded.size());
				stream.ValueCount = static_cast<uint32_t>(values[index].size());
				stream.Components = components[index];
				stream.Format = PackedFormatOf(policy.Format);
				stream.Minimum = policy.Minimum;
				stream.Maximum = policy.Maximum;
				built.Vertices.insert(built.Vertices.end(), encoded.begin(), encoded.end());
			}
			while (built.Vertices.size() % 4 != 0)
				built.Vertices.push_back(std::byte{0});
			return built.IsValid() ? built : PackedMeshData{};
		}

		// Why a mesh that has triangles is refused: which vertices hold a value nothing
		// can be drawn from, such as the root of a negative number. Asked only after a
		// refusal, so an accepted mesh pays nothing.
		std::string WhyRefused(const engine::scene::EditableMesh &mesh) {
			const auto broken = [&](size_t vertex) -> const char * {
				const auto finite = [](auto... values) { return (std::isfinite(values) && ...); };
				const engine::core::Vector3 &position = mesh.Positions[vertex];
				if (!finite(position.X, position.Y, position.Z)) return "position";
				if (vertex < mesh.Normals.size()) {
					const engine::core::Vector3 &normal = mesh.Normals[vertex];
					if (!finite(normal.X, normal.Y, normal.Z)) return "normal";
				}
				if (vertex < mesh.UVs.size() && !finite(mesh.UVs[vertex].X, mesh.UVs[vertex].Y)) return "UV";
				if (vertex < mesh.Colours.size()) {
					const engine::core::Color3 &colour = mesh.Colours[vertex];
					if (!finite(colour.R, colour.G, colour.B) || std::min({colour.R, colour.G, colour.B}) < 0)
						return "colour";
				}
				if (vertex < mesh.Alphas.size() && !(mesh.Alphas[vertex] <= 1.0f)) return "transparency";
				return nullptr;
			};
			size_t count = 0, first = 0;
			const char *field = nullptr;
			for (size_t vertex = 0; vertex < mesh.Positions.size(); vertex++)
				if (const char *what = broken(vertex); what != nullptr && count++ == 0) {
					first = vertex;
					field = what;
				}
			if (count == 0) return "its arrays do not fit together";
			return std::to_string(count) + " of " + std::to_string(mesh.Positions.size()) +
				   " vertices hold a number that is not finite or out of range, first the " + field +
				   " of vertex " + std::to_string(first);
		}

		template <class T>
		bool SameBytes(const core::SharedArray<T> &left, const core::SharedArray<T> &right) {
			return left.SharesWith(right) ||
				   (left.size() == right.size() &&
					(left.empty() || std::memcmp(left.data(), right.data(), left.size() * sizeof(T)) == 0));
		}

		bool SameFit(
			const std::optional<scene::EditableMeshFit> &left,
			const std::optional<scene::EditableMeshFit> &right
		) {
			return left.has_value() == right.has_value() &&
				   (!left || (left->Minimum == right->Minimum && left->Maximum == right->Maximum));
		}

		// Whether both convert to the same bytes. The revisions say nothing about that.
		bool SameSource(const EditableSource &left, const EditableSource &right) {
			static_assert(sizeof(core::Vector3) == 3 * sizeof(float));
			static_assert(sizeof(core::Vector2) == 2 * sizeof(float));
			static_assert(sizeof(core::Color3) == 3 * sizeof(float));
			const scene::EditableMesh &a = left.Mesh, &b = right.Mesh;
			for (size_t channel = 0; channel < a.Attributes.size(); channel++)
				if (!SameBytes(a.Attributes[channel], b.Attributes[channel])) return false;
			return !left.Morphs && !right.Morphs && SameFit(left.Fit, right.Fit) &&
				   a.Packing.Attributes == b.Packing.Attributes && a.Packing.Format == b.Packing.Format &&
				   a.Packing.Minimum == b.Packing.Minimum && a.Packing.Maximum == b.Packing.Maximum &&
				   SameBytes(a.Positions, b.Positions) && SameBytes(a.Normals, b.Normals) &&
				   SameBytes(a.UVs, b.UVs) && SameBytes(a.Colours, b.Colours) &&
				   SameBytes(a.Alphas, b.Alphas) && SameBytes(a.Indices, b.Indices) &&
				   SameBytes(a.Joints, b.Joints) && SameBytes(a.Weights, b.Weights) &&
				   SameBytes(a.Welds, b.Welds);
		}

		// A key that equal sources have in common. It looks at a few records only, as the
		// bytes are compared before two meshes share a conversion. Never zero.
		uint64_t KeyOf(const scene::EditableMesh &mesh) {
			constexpr size_t LOOKS = 64;
			uint64_t key = 0xcbf29ce484222325ull;
			const auto add = [&key](uint64_t value) {
				key = (key ^ value) * 0x100000001b3ull;
				key ^= key >> 29;
			};
			add(mesh.Positions.size());
			add(mesh.Indices.size());
			for (size_t at = 0; at < mesh.Positions.size(); at += mesh.Positions.size() / LOOKS + 1) {
				add(std::bit_cast<uint32_t>(mesh.Positions[at].X));
				add(std::bit_cast<uint32_t>(mesh.Positions[at].Y));
				add(std::bit_cast<uint32_t>(mesh.Positions[at].Z));
			}
			for (size_t at = 0; at < mesh.Indices.size(); at += mesh.Indices.size() / LOOKS + 1)
				add(mesh.Indices[at]);
			for (size_t at = 0; at < mesh.Colours.size(); at += mesh.Colours.size() / LOOKS + 1)
				add(std::bit_cast<uint32_t>(mesh.Colours[at].R + mesh.Colours[at].G * 3.0f));
			return key == 0 ? 1 : key;
		}

		void Run(EditableConversion &conversion) {
			try {
				(void)conversion.Finished.Set(ConvertEditableMesh(conversion.Source));
			} catch (...) {
				// Whoever wanted it hears of it and asks again.
				(void)conversion.Finished.Fail(std::current_exception());
			}
		}
	}

	PackedMeshData BuildPackedMeshData(const engine::scene::EditableMesh &mesh) {
		return mesh.Packing.Enabled() ? PackMesh(mesh, BuildMeshData(mesh)) : PackedMeshData{};
	}

	EditableSource
	EditableSourceOf(const ecs::Store &store, ecs::Entity entity, const scene::EditableMesh &mesh) {
		EditableSource source{mesh, std::nullopt, std::nullopt};
		if (const auto *fit = store.Get<scene::EditableMeshFit>(entity)) source.Fit = *fit;
		if (const auto *morphs = store.Get<scene::MorphTargets>(entity)) source.Morphs = *morphs;
		return source;
	}

	std::shared_ptr<const ConvertedMesh> ConvertEditableMesh(const EditableSource &source) {
		const scene::EditableMesh &mesh = source.Mesh;
		const scene::EditableMeshFit *const fit = source.Fit ? &*source.Fit : nullptr;
		auto made = std::make_shared<ConvertedMesh>();
		const auto built = std::make_shared<const assets::MeshData>(
			BuildMeshData(mesh, fit, source.Morphs ? &*source.Morphs : nullptr)
		);
		made->Built = built;
		// The packed format carries no skin, morphs or shader channels, so such a mesh
		// uploads in the full vertex format even when packing is on.
		made->UsesPacked =
			mesh.Packing.Enabled() && built->JointCount == 0 && built->Morphs.empty() &&
			std::ranges::all_of(built->Attributes, [](const auto &channel) { return channel.empty(); });
		if (made->UsesPacked) {
			made->Valid = built->IsValid();
		} else {
			made->Derived = DeriveMesh(*built);
			made->Valid = made->Derived.Valid;
		}
		if (!made->Valid) {
			if (!mesh.Indices.empty()) made->Refusal = WhyRefused(mesh);
			return made;
		}
		if (made->UsesPacked) {
			made->Packed = PackMesh(mesh, *built);
			if (fit != nullptr) {
				made->Packed.Minimum = fit->Minimum;
				made->Packed.Maximum = fit->Maximum;
			}
		}
		made->Bytes = built->Indices.size() * sizeof(uint32_t) +
					  (made->UsesPacked ? made->Packed.Vertices.size()
										: built->Vertices.size() * sizeof(assets::MeshVertex) +
											  made->Derived.Attributes.size() * sizeof(float));
		return made;
	}

	std::shared_ptr<EditableConversion> EditableConversions::Want(EditableSource source) {
		const uint64_t key = source.Morphs ? 0 : KeyOf(source.Mesh);
		if (key != 0) {
			const auto [first, last] = ByKey.equal_range(key);
			for (auto at = first; at != last; ++at)
				if (auto held = at->second.lock(); held != nullptr && SameSource(held->Source, source))
					return held;
		}
		auto wanted = std::make_shared<EditableConversion>();
		wanted->Source = std::move(source);
		wanted->Key = key;
		if (key != 0) {
			if (ByKey.size() >= Tidy) {
				std::erase_if(ByKey, [](const auto &entry) { return entry.second.expired(); });
				Tidy = std::max<size_t>(256, 2 * ByKey.size());
			}
			ByKey.emplace(key, wanted);
		}
		return wanted;
	}

	void EditableConversions::Start(const std::shared_ptr<EditableConversion> &conversion) {
		if (std::exchange(conversion->Started, true)) return;
		++Count;
		(void)Work.Start("editable mesh convert", [conversion] { Run(*conversion); });
	}

	void EditableConversions::Finish(std::span<const std::shared_ptr<EditableConversion>> conversions) {
		std::vector<EditableConversion *> here;
		for (const auto &conversion : conversions)
			if (!std::exchange(conversion->Started, true)) here.push_back(conversion.get());
		Count += here.size();
		if (!here.empty())
			parallel::Jobs::For(
				here.size(),
				1,
				[&here](size_t begin, size_t end) {
					for (size_t index = begin; index < end; index++)
						Run(*here[index]);
				},
				2
			);
		// The rest was with the workers before.
		if (std::ranges::any_of(conversions, [](const auto &conversion) {
				return !conversion->Finished.Ready();
			}))
			Work.Join();
	}

	void EditableConversions::Poll() {
		Work.Poll();
		++Polls;
		while (!Recent.empty() && Polls - Recent.front().Since > KEPT_POLLS) {
			RecentBytes -= Recent.front().Bytes;
			Recent.pop_front();
		}
	}

	void EditableConversions::Keep(const std::shared_ptr<EditableConversion> &conversion, size_t limit) {
		if (conversion->Key == 0 || !conversion->Finished.Ready() || conversion->Finished.Failed()) return;
		if (std::ranges::any_of(Recent, [&](const Kept &kept) { return kept.Conversion == conversion; }))
			return;
		// The converted mesh and the arrays it was made from, which the row may have left.
		const size_t bytes = 2 * conversion->Finished.Value()->Bytes;
		if (bytes > limit) return;
		Recent.push_back({conversion, bytes, Polls});
		RecentBytes += bytes;
		while (RecentBytes > limit) {
			RecentBytes -= Recent.front().Bytes;
			Recent.pop_front();
		}
	}
}
