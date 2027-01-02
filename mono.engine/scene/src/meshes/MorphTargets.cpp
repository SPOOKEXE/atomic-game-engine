#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>

namespace engine::scene {
	namespace {
		bool FiniteVertex(const MorphVertex &vertex) {
			return std::isfinite(vertex.Position.X) && std::isfinite(vertex.Position.Y) &&
				   std::isfinite(vertex.Position.Z) && std::isfinite(vertex.Normal.X) &&
				   std::isfinite(vertex.Normal.Y) && std::isfinite(vertex.Normal.Z);
		}

		void WriteShapes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const MorphTargets *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt16(static_cast<uint16_t>(rows[index].Shapes.size()));
				for (const MorphShape &shape : rows[index].Shapes) {
					writer.WriteName(shape.Name);
					writer.WriteFloat(shape.DefaultWeight);
					writer.WriteUInt32(static_cast<uint32_t>(shape.Vertices.size()));
					for (const MorphVertex &vertex : shape.Vertices) {
						writer.WriteUInt32(vertex.Vertex);
						for (const core::Vector3 &value : {vertex.Position, vertex.Normal}) {
							writer.WriteFloat(value.X);
							writer.WriteFloat(value.Y);
							writer.WriteFloat(value.Z);
						}
					}
				}
			}
		}

		core::Vector3 ReadOffset(core::ByteReader &reader) {
			core::Vector3 value;
			value.X = reader.ReadFloat();
			value.Y = reader.ReadFloat();
			value.Z = reader.ReadFloat();
			return value;
		}

		void ReadShapes(core::ByteReader &reader, void *destination, size_t count) {
			constexpr size_t VERTEX_BYTES = 28;
			auto *rows = static_cast<MorphTargets *>(destination);
			for (size_t index = 0; index < count; index++) {
				MorphTargets &row = rows[index];
				row = {};
				const uint16_t shapes = reader.ReadUInt16();
				if (shapes > MorphTargets::MAXIMUM_TARGETS) reader.Fail();
				size_t total = 0;
				for (uint16_t at = 0; at < shapes && !reader.Failed(); at++) {
					MorphShape shape;
					shape.Name = reader.ReadName();
					shape.DefaultWeight = reader.ReadFloat();
					const uint32_t vertices = reader.ReadUInt32();
					total += vertices;
					if (reader.Failed() || !shape.Name.IsValid() || !std::isfinite(shape.DefaultWeight) ||
						total > MorphTargets::MAXIMUM_VERTICES ||
						vertices > reader.Remaining() / VERTEX_BYTES) {
						reader.Fail();
						break;
					}
					shape.Vertices.resize(vertices);
					for (size_t vertex = 0; vertex < vertices; vertex++) {
						MorphVertex &moved = shape.Vertices[vertex];
						moved.Vertex = reader.ReadUInt32();
						moved.Position = ReadOffset(reader);
						moved.Normal = ReadOffset(reader);
						if (!FiniteVertex(moved) ||
							(vertex > 0 && moved.Vertex <= shape.Vertices[vertex - 1].Vertex))
							reader.Fail();
					}
					row.Shapes.push_back(std::move(shape));
				}
				if (reader.Failed()) {
					row = {};
					return;
				}
			}
		}
	}

	bool SetMorphShape(
		ecs::Store &store, ecs::Entity mesh, core::Name name, std::span<const MorphVertex> vertices
	) {
		const EditableMesh *shape = store.Get<EditableMesh>(mesh);
		if (shape == nullptr || !name.IsValid() ||
			!std::ranges::all_of(vertices, [&](const MorphVertex &vertex) {
				return FiniteVertex(vertex) && vertex.Vertex < shape->Positions.size();
			}))
			return false;
		const MorphTargets *held = store.Get<MorphTargets>(mesh);
		MorphTargets next = held != nullptr ? *held : MorphTargets{};
		const auto found = std::ranges::find(next.Shapes, name, &MorphShape::Name);
		if (vertices.empty()) {
			if (found == next.Shapes.end()) return true;
			next.Shapes.erase(found);
		} else {
			MorphShape made{name, 0.0f, {vertices.begin(), vertices.end()}};
			std::ranges::sort(made.Vertices, {}, &MorphVertex::Vertex);
			if (std::ranges::adjacent_find(made.Vertices, {}, &MorphVertex::Vertex) != made.Vertices.end())
				return false;
			if (found != next.Shapes.end())
				*found = std::move(made);
			else
				next.Shapes.push_back(std::move(made));
			size_t total = 0;
			for (const MorphShape &each : next.Shapes)
				total += each.Vertices.size();
			if (next.Shapes.size() > MorphTargets::MAXIMUM_TARGETS || total > MorphTargets::MAXIMUM_VERTICES)
				return false;
		}
		store.Set(mesh, std::move(next));
		// The same vertices with other targets is another mesh to whoever draws it.
		store.GetMutable<EditableMesh>(mesh)->Revision++;
		return true;
	}

	std::span<const MorphShape> MorphShapesOf(const ecs::Store &store, ecs::Entity part) {
		if (store.Has<EditableMesh>(part)) {
			const MorphTargets *own = store.Get<MorphTargets>(part);
			return own != nullptr ? std::span<const MorphShape>(own->Shapes) : std::span<const MorphShape>();
		}
		const Visual *visual = store.Get<Visual>(part);
		if (visual == nullptr || !visual->Mesh.IsValid()) return {};
		if (const std::shared_ptr<const MeshSource> source = MeshSourceOf(store, visual->Mesh))
			return source->Morphs;
		std::span<const MorphShape> shapes;
		const_cast<ecs::Store &>(store).Query<const MorphTargets>().Each([&](ecs::Entity mesh,
																			 const MorphTargets &row) {
			if (shapes.empty() && EditableMeshContentName(store, mesh) == visual->Mesh) shapes = row.Shapes;
		});
		return shapes;
	}

	std::span<const MorphWeight> ShownMorphWeights(const ecs::Store &store, ecs::Entity part) {
		if (const MorphPoses *poses = store.Resource<MorphPoses>()) {
			const auto found = poses->Parts.find(part);
			if (found != poses->Parts.end()) return found->second;
		}
		const MorphWeights *authored = store.Get<MorphWeights>(part);
		return authored != nullptr ? std::span<const MorphWeight>(authored->Targets)
								   : std::span<const MorphWeight>();
	}

	void RegisterMorphTargetComponents() {
		ecs::Components::Register<MorphTargets>("scene.MorphTargets", WriteShapes, ReadShapes);
	}
}
