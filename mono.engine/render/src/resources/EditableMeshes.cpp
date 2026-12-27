#include <engine/assets/Mesh.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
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
	}

	namespace {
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
	}

	engine::assets::MeshData BuildMeshData(
		const engine::scene::EditableMesh &mesh,
		const engine::scene::EditableMeshFit *fit,
		const engine::scene::MorphTargets *morphs
	) {
		// **Built once per semantic revision rather than maintained beside the
		// scene arrays.** `EditableMeshUploader` records both drawable and
		// incomplete revisions, and bulk transactions advance one revision for a
		// complete terrain-sized result. A second packed copy here would be shared
		// storage for data the ECS already owns.
		engine::assets::MeshData built;
		std::vector<std::byte> packed;
		std::vector<float> decoded;
		const auto quantized = [&](engine::scene::EditablePackingAttribute attribute,
								   std::span<const float> values) {
			if (!mesh.Packing.Enabled() || (mesh.Packing.Attributes & static_cast<uint8_t>(attribute)) == 0)
				return values;
			if (!engine::scene::PackEditableValues(values, mesh.Packing, packed) ||
				!engine::scene::UnpackEditableValues(packed, values.size(), mesh.Packing, decoded))
				return values;
			return std::span<const float>(decoded);
		};
		// Sized by the positions: a vertex with no normal or UV takes the value
		// a new vertex would have (up, and zero), so a short array cannot be
		// read past its end below.
		std::vector<float> positions(mesh.Positions.size() * 3);
		std::vector<float> normals(mesh.Positions.size() * 3, 0.0f);
		std::vector<float> uvs(mesh.Positions.size() * 2, 0.0f);
		for (size_t index = mesh.Normals.size(); index < mesh.Positions.size(); index++)
			normals[index * 3 + 1] = 1.0f;
		for (size_t index = 0; index < mesh.Positions.size(); index++) {
			positions[index * 3] = mesh.Positions[index].X;
			positions[index * 3 + 1] = mesh.Positions[index].Y;
			positions[index * 3 + 2] = mesh.Positions[index].Z;
		}
		for (size_t index = 0; index < std::min(mesh.Normals.size(), mesh.Positions.size()); index++) {
			normals[index * 3] = mesh.Normals[index].X;
			normals[index * 3 + 1] = mesh.Normals[index].Y;
			normals[index * 3 + 2] = mesh.Normals[index].Z;
		}
		for (size_t index = 0; index < std::min(mesh.UVs.size(), mesh.Positions.size()); index++) {
			uvs[index * 2] = mesh.UVs[index].X;
			uvs[index * 2 + 1] = mesh.UVs[index].Y;
		}
		const std::span<const float> packedPositions =
			quantized(engine::scene::EditablePackingAttribute::Position, positions);
		const std::vector<float> positionCopy(packedPositions.begin(), packedPositions.end());
		const std::span<const float> packedNormals =
			quantized(engine::scene::EditablePackingAttribute::Normal, normals);
		const std::vector<float> normalCopy(packedNormals.begin(), packedNormals.end());
		const std::span<const float> packedUVs = quantized(engine::scene::EditablePackingAttribute::UV, uvs);
		const std::vector<float> uvCopy(packedUVs.begin(), packedUVs.end());
		built.Vertices.reserve(mesh.Positions.size());
		for (size_t index = 0; index < mesh.Positions.size(); index++) {
			engine::assets::MeshVertex vertex{};
			vertex.Position[0] = positionCopy[index * 3];
			vertex.Position[1] = positionCopy[index * 3 + 1];
			vertex.Position[2] = positionCopy[index * 3 + 2];
			vertex.Normal[0] = normalCopy[index * 3];
			vertex.Normal[1] = normalCopy[index * 3 + 1];
			vertex.Normal[2] = normalCopy[index * 3 + 2];
			vertex.TexCoord[0] = uvCopy[index * 2];
			vertex.TexCoord[1] = uvCopy[index * 2 + 1];
			built.Vertices.push_back(vertex);
		}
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

			std::vector<float> colourValues(mesh.Colours.size() * 3);
			for (size_t index = 0; index < mesh.Colours.size(); ++index) {
				colourValues[index * 3] = mesh.Colours[index].R;
				colourValues[index * 3 + 1] = mesh.Colours[index].G;
				colourValues[index * 3 + 2] = mesh.Colours[index].B;
			}
			std::vector<float> alphaValues(mesh.Alphas.begin(), mesh.Alphas.end());
			std::vector<float> colourDecoded;
			std::vector<float> alphaDecoded;
			if (mesh.Packing.Enabled() &&
				(mesh.Packing.Attributes &
				 static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour)) != 0 &&
				engine::scene::PackEditableValues(colourValues, mesh.Packing, packed) &&
				engine::scene::UnpackEditableValues(packed, colourValues.size(), mesh.Packing, colourDecoded))
				colourValues = std::move(colourDecoded);
			if (mesh.Packing.Enabled() &&
				(mesh.Packing.Attributes &
				 static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Alpha)) != 0 &&
				engine::scene::PackEditableValues(alphaValues, mesh.Packing, packed) &&
				engine::scene::UnpackEditableValues(packed, alphaValues.size(), mesh.Packing, alphaDecoded))
				alphaValues = std::move(alphaDecoded);

			const auto channel = [&](size_t vertex, size_t offset) -> float {
				if (vertex >= mesh.Colours.size()) {
					return 1.0f;
				}
				return colourValues[vertex * 3 + offset];
			};
			const auto alpha = [&](size_t vertex) -> float {
				return vertex < alphaValues.size() ? alphaValues[vertex] : 0.0f;
			};
			const auto quantise = [](float value) -> uint32_t {
				const float clamped = std::clamp(value, 0.0f, 1.0f);
				return static_cast<uint32_t>(clamped * 255.0f + 0.5f);
			};

			for (size_t first = 0; first + 2 < built.Indices.size(); first += 3) {
				const uint32_t a = built.Indices[first];
				const uint32_t b = built.Indices[first + 1];
				const uint32_t c = built.Indices[first + 2];

				float components[4]{};
				for (size_t offset = 0; offset < 3; offset++) {
					components[offset] =
						(channel(a, offset) + channel(b, offset) + channel(c, offset)) / 3.0f;
				}
				// Stored as opacity, which is what `BaseColour`'s fourth channel
				// means; `EditableMesh::Alphas` holds transparency.
				components[3] = 1.0f - (alpha(a) + alpha(b) + alpha(c)) / 3.0f;

				const uint32_t key = (quantise(components[0]) << 24) | (quantise(components[1]) << 16) |
									 (quantise(components[2]) << 8) | quantise(components[3]);

				const auto found = slots.find(key);
				size_t slot = 0;
				if (found == slots.end()) {
					slot = runs.size();
					slots.emplace(key, slot);
					ColourRun run;
					run.Red = components[0];
					run.Green = components[1];
					run.Blue = components[2];
					run.Alpha = components[3];
					runs.push_back(std::move(run));
				} else {
					slot = found->second;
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

	PackedMeshData BuildPackedMeshData(const engine::scene::EditableMesh &mesh) {
		constexpr uint8_t allAttributes =
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Position) |
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Normal) |
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::UV) |
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Colour) |
			static_cast<uint8_t>(engine::scene::EditablePackingAttribute::Alpha);
		if (!mesh.Packing.Enabled() || (mesh.Packing.Attributes & ~allAttributes) != 0) return {};

		const engine::assets::MeshData expanded = BuildMeshData(mesh);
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

	namespace {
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

		// Sends the streams `mesh.StreamChanges` names, over its vertex range,
		// to the resident copy.
		bool PatchResident(
			Renderer &renderer,
			core::Name name,
			const engine::scene::EditableMesh &mesh,
			core::Name owner,
			const engine::scene::EditableMeshFit *fit
		) {
			using engine::scene::EditableStreamBit;
			using engine::scene::EditableVertexStream;
			const engine::scene::EditableStreamChanges &changes = mesh.StreamChanges;
			if (changes.End > mesh.Positions.size() || changes.First > changes.End) return false;
			const size_t first = changes.First;
			const size_t count = changes.End - changes.First;
			std::vector<float> positions;
			std::vector<float> normals;
			std::vector<float> texCoords;
			std::array<std::vector<float>, engine::scene::EDITABLE_ATTRIBUTE_CHANNELS> channels;
			// A number less itself is zero unless it is not finite. Such a patch is left to
			// the rebuild, which refuses it and says so.
			bool finite = true;
			// Raw pointers: a drawn cloth's mesh is patched whole every frame.
			const auto vector3 = [&](const std::vector<engine::core::Vector3> &from,
									 std::vector<float> &into) {
				into.resize(count * 3);
				const engine::core::Vector3 *source = from.data() + first;
				float *target = into.data();
				for (size_t record = 0; record < count; record++) {
					target[record * 3] = source[record].X;
					target[record * 3 + 1] = source[record].Y;
					target[record * 3 + 2] = source[record].Z;
					const float sum = target[record * 3] + target[record * 3 + 1] + target[record * 3 + 2];
					finite &= sum - sum == 0.0f;
				}
			};
			MeshVertexPatch patch;
			patch.First = static_cast<uint32_t>(first);
			patch.Count = static_cast<uint32_t>(count);
			if (fit) patch.Fit = std::pair(fit->Minimum, fit->Maximum);
			if (changes.Streams & EditableStreamBit(EditableVertexStream::Position)) {
				vector3(mesh.Positions, positions);
				patch.Positions = positions;
			}
			if (changes.Streams & EditableStreamBit(EditableVertexStream::Normal)) {
				vector3(mesh.Normals, normals);
				patch.Normals = normals;
			}
			if (changes.Streams & EditableStreamBit(EditableVertexStream::UV)) {
				texCoords.resize(count * 2);
				for (size_t record = 0; record < count; record++) {
					texCoords[record * 2] = mesh.UVs[first + record].X;
					texCoords[record * 2 + 1] = mesh.UVs[first + record].Y;
					const float sum = texCoords[record * 2] + texCoords[record * 2 + 1];
					finite &= sum - sum == 0.0f;
				}
				patch.TexCoords = texCoords;
			}
			if (!finite) return false;
			for (size_t channel = 0; channel < channels.size(); channel++) {
				const auto stream = static_cast<EditableVertexStream>(
					static_cast<uint8_t>(EditableVertexStream::Attribute0) + channel
				);
				if ((changes.Streams & EditableStreamBit(stream)) == 0) continue;
				if (mesh.Attributes[channel].size() != mesh.Positions.size()) return false;
				channels[channel].resize(count * 4);
				for (size_t record = 0; record < count; record++)
					std::copy_n(
						mesh.Attributes[channel][first + record].data(),
						4,
						channels[channel].data() + record * 4
					);
				patch.Attributes[channel] = channels[channel];
			}
			return renderer.PatchMesh(name, patch, owner);
		}

		// Calls `visit` with every mesh name a row of the world draws.
		template <class Visit> void EachDrawnMesh(engine::ecs::Store &store, Visit &&visit) {
			using engine::ecs::Entity;
			store.Each<const engine::scene::Visual>([&](Entity, const engine::scene::Visual &row) {
				visit(row.Mesh);
			});
			store.Each<const engine::scene::LODAuto>([&](Entity, const engine::scene::LODAuto &row) {
				std::ranges::for_each(row.Meshes, visit);
			});
			store.Each<const engine::scene::LODCustom>([&](Entity, const engine::scene::LODCustom &row) {
				std::ranges::for_each(row.Meshes, visit);
			});
			store.Each<const engine::scene::FoliageSpecies>([&](Entity,
																const engine::scene::FoliageSpecies &row) {
				std::ranges::for_each(row.Meshes, visit);
			});
			store.Each<const engine::effects::ParticleMesh>([&](Entity,
																const engine::effects::ParticleMesh &row) {
				visit(row.Mesh);
				visit(row.FarMesh);
			});
		}

		// Changes whenever a row `EachDrawnMesh` reads does. Never zero.
		uint64_t DrawnMeshesVersion(engine::ecs::Store &store) {
			uint64_t version = 1;
			const auto fold = [&]<class Row>(std::type_identity<Row>) {
				store.Observe<Row>();
				version = engine::scene::MixSignature(version, store.ComponentChangeVersion<Row>());
				version = engine::scene::MixSignature(version, store.ComponentMembershipVersion<Row>());
			};
			fold(std::type_identity<engine::scene::Visual>{});
			fold(std::type_identity<engine::scene::LODAuto>{});
			fold(std::type_identity<engine::scene::LODCustom>{});
			fold(std::type_identity<engine::scene::FoliageSpecies>{});
			fold(std::type_identity<engine::effects::ParticleMesh>{});
			return version == 0 ? 1 : version;
		}
	}

	void EditableMeshUploader::ReleaseGone(
		UploadScope &scope, engine::ecs::Store &store, Renderer &renderer, size_t live
	) {
		// The rows are watched only for a mesh that is gone and still drawn, which few
		// worlds ever have: watching moves every row there is once.
		if (!scope.Gone.empty() && (scope.Naming == 0 || scope.Naming != DrawnMeshesVersion(store))) {
			std::unordered_set<uint32_t> spare;
			for (const auto &[entity, name] : scope.Gone)
				spare.insert(name.Id());
			EachDrawnMesh(store, [&](core::Name name) { spare.erase(name.Id()); });
			std::erase_if(scope.Gone, [&](const auto &gone) {
				if (!spare.contains(gone.second.Id())) return false;
				// Two worlds of one owner that count their entities alike share the mesh.
				if (std::ranges::none_of(Scopes, [&](const UploadScope &other) {
						return &other != &scope && other.Owner == scope.Owner &&
							   other.Revisions.contains(gone.first);
					})) {
					(void)renderer.DropMesh(gone.second, scope.Owner);
					(void)scene::ForgetMesh(store, gone.second);
				}
				return true;
			});
			scope.Naming = scope.Gone.empty() ? 0 : DrawnMeshesVersion(store);
		}
		if (live == scope.Revisions.size()) return;
		// Not before the next refresh: this frame's view may be collected already.
		std::erase_if(scope.Revisions, [&](const auto &held) {
			if (store.Get<engine::scene::EditableMesh>(engine::ecs::Entity(held.first)) != nullptr)
				return false;
			scope.Gone.emplace_back(held.first, held.second.Name);
			scope.Naming = 0;
			return true;
		});
	}

	size_t EditableMeshUploader::Refresh(
		engine::ecs::Store &store, engine::render::Renderer &renderer, core::Name owner
	) {
		auto foundScope = std::find_if(Scopes.begin(), Scopes.end(), [&](const UploadScope &scope) {
			return scope.World == store.Identity() && scope.Owner == owner;
		});
		if (foundScope == Scopes.end()) {
			foundScope = Scopes.emplace(Scopes.end());
			foundScope->World = store.Identity();
			foundScope->Owner = owner;
		}
		auto &uploadedRevisions = foundScope->Revisions;
		size_t uploaded = 0;
		const size_t held = uploadedRevisions.size();
		size_t live = 0;

		LookedAt = 0;
		const auto epochs = [&] {
			return std::array<uint64_t, 3>{
				store.ComponentChangeVersion<engine::scene::EditableMesh>(),
				store.ComponentMembershipVersion<engine::scene::EditableMesh>(),
				foundScope->Hidden ? store.ComponentChangeVersion<engine::scene::Visual>() : 1,
			};
		};
		const std::array<uint64_t, 3> before = epochs();
		if (before == foundScope->Settled && std::ranges::find(before, 0u) == before.end()) {
			ReleaseGone(*foundScope, store, renderer, held);
			return Lods.Refresh(store, renderer, owner);
		}
		const uint64_t shown = store.ComponentChangeVersion<engine::scene::Visual>();
		foundScope->Hidden = false;
		// Whether the renderer took all it was given. One it had no room for is tried again.
		bool whole = true;

		store.Each<const engine::scene::EditableMesh>([&](engine::ecs::Entity entity,
														  const engine::scene::EditableMesh &mesh) {
			++LookedAt;
			// A split collision cell is a piece of its owner's mesh for physics
			// only: positions and indices, never drawn.
			if (store.Has<engine::scene::SplitCollisionCell>(entity)) return;
			const auto found = uploadedRevisions.find(entity.Id);
			if (found != uploadedRevisions.end()) ++live;
			// Smooth ground is drawn from its own chunks, and these only stop things. A
			// table that took them would grow for as long as somebody travels.
			if (store.Has<engine::scene::TerrainChunk>(entity)) {
				const auto *visual = store.Get<engine::scene::Visual>(entity);
				if (visual != nullptr && !visual->Visible) {
					foundScope->Hidden = true;
					return;
				}
			}
			UploadScope::Revision revision{mesh.Revision, mesh.Packing.Revision, {}, false};
			if (found != uploadedRevisions.end() && found->second == revision) {
				// The steady state: an integer compare, for
				// `ShaderLibrary::Refresh`'s exact reason.
				return;
			}

			const engine::core::Name name = engine::scene::EditableMeshContentName(store, entity);
			revision.Name = name;
			const engine::scene::EditableMeshFit *fit = store.Get<engine::scene::EditableMeshFit>(entity);
			const engine::scene::MorphTargets *morphs = store.Get<engine::scene::MorphTargets>(entity);
			if (found != uploadedRevisions.end() && found->second.Patchable &&
				found->second.Packing == mesh.Packing.Revision && !mesh.Packing.Enabled() &&
				mesh.StreamChanges.Covers(found->second.Mesh, mesh.Revision) &&
				PatchResident(renderer, name, mesh, owner, fit)) {
				size_t levels = 0;
				if (Lods.FollowSource(store, renderer, name, mesh, fit, owner, levels)) {
					found->second.Mesh = mesh.Revision;
					uploaded += 1 + levels;
					return;
				}
				// A level that cannot follow is rebuilt from the patched mesh.
				found->second.Mesh = mesh.Revision;
				uploaded++;
				uploaded += Lods.RefreshSource(
					store, renderer, name, BuildMeshData(mesh, fit, morphs), owner, mesh.Welds
				);
				return;
			}

			engine::assets::MeshData built = BuildMeshData(mesh, fit, morphs);
			if (!built.IsValid()) {
				// An author mid-edit - vertices added, no triangle yet -
				// is the ordinary state right after `Instance.
				// new("EditableMesh")` and must not be reported as a
				// failure. Remembering the revision is important: otherwise an
				// unchanged half-built mesh pays the full conversion every presented
				// frame. The next edit advances the revision and retries it.
				//
				// One that has its triangles is not half-built: it is said once, until
				// an edit mends it, since an animated mesh has a revision a frame.
				revision.Refused = !mesh.Indices.empty();
				if (revision.Refused && (found == uploadedRevisions.end() || !found->second.Refused)) {
					const engine::ecs::Entity parent = store.ParentOf(entity);
					ENGINE_WARN(
						"mesh '{}' in '{}' is not drawn: {}",
						store.InstanceNameOf(entity).Text(),
						parent == engine::ecs::NULL_ENTITY ? std::string_view("nothing")
														   : store.InstanceNameOf(parent).Text(),
						WhyRefused(mesh)
					);
				}
				uploadedRevisions[entity.Id] = revision;
				return;
			}

			// The packed format carries no skin, morphs or shader channels, so such a mesh
			// uploads in the full vertex format even when packing is on.
			const bool extras =
				built.JointCount != 0 || !built.Morphs.empty() ||
				std::any_of(built.Attributes.begin(), built.Attributes.end(), [](const auto &channel) {
					return !channel.empty();
				});
			PackedMeshData packed;
			if (mesh.Packing.Enabled() && !extras) {
				packed = BuildPackedMeshData(mesh);
				if (fit) {
					packed.Minimum = fit->Minimum;
					packed.Maximum = fit->Maximum;
				}
			}
			const bool accepted = mesh.Packing.Enabled() && !extras
									  ? renderer.AddPackedMesh(name, packed, owner)
									  : renderer.AddMesh(name, built, owner);
			whole = whole && accepted;
			if (accepted) {
				UploadScope::Revision stored = revision;
				stored.Patchable = !mesh.Packing.Enabled();
				uploadedRevisions[entity.Id] = stored;
				uploaded++;
				uploaded += Lods.RefreshSource(store, renderer, name, built, owner, mesh.Welds);
			}
		});

		foundScope->Settled = whole ? std::array{before[0], before[1], foundScope->Hidden ? shown : 1}
									: std::array<uint64_t, 3>{};
		// Those added just now are not among the ones held before.
		ReleaseGone(*foundScope, store, renderer, live + (uploadedRevisions.size() - held));
		return uploaded + Lods.Refresh(store, renderer, owner);
	}

	size_t EditableMeshUploader::RefreshLods(ecs::Store &store, Renderer &renderer, core::Name owner) {
		return Lods.Refresh(store, renderer, owner, false);
	}
	void EditableMeshUploader::ForgetWorld(uint64_t identity) {
		std::erase_if(Scopes, [identity](const UploadScope &scope) { return scope.World == identity; });
		Lods.ForgetWorld(identity);
	}

	void EditableMeshUploader::ForgetOwner(core::Name owner) {
		std::erase_if(Scopes, [owner](const UploadScope &scope) { return scope.Owner == owner; });
		Lods.ForgetOwner(owner);
	}

}
