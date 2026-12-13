// See `engine/scene/deform/MeshTracker.hpp`.

#include "../PropertyTags.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/MeshTracker.hpp>

#include <cmath>

namespace engine::scene {

	using core::CFrame;
	using core::Color3;
	using core::Vector2;
	using core::Vector3;

	std::optional<MeshPoint> EvaluateTracked(const ecs::Store &store, ecs::Entity tracked) {
		const MeshTracker *tracker = store.Get<MeshTracker>(store.ParentOf(tracked));
		if (tracker == nullptr) return std::nullopt;
		if (const TrackedVertex *vertex = store.Get<TrackedVertex>(tracked)) {
			if (vertex->Vertex < 0) return std::nullopt;
			return EvaluateMeshVertex(
				store, tracker->Mesh, uint32_t(vertex->Vertex), tracker->TrackNormals, tracker->TrackColors
			);
		}
		if (const TrackedTriangle *triangle = store.Get<TrackedTriangle>(tracked)) {
			if (triangle->Triangle < 0) return std::nullopt;
			return EvaluateMeshTriangle(
				store,
				tracker->Mesh,
				uint32_t(triangle->Triangle),
				triangle->Weights,
				triangle->NormalOffset,
				tracker->TrackNormals,
				tracker->TrackColors
			);
		}
		return std::nullopt;
	}

	ecs::ClassId MeshTrackerClass() {
		return ecs::Classes::Find(core::Name("MeshTracker"));
	}

	ecs::ClassId TrackedVertexClass() {
		return ecs::Classes::Find(core::Name("TrackedVertex"));
	}

	ecs::ClassId TrackedTriangleClass() {
		return ecs::Classes::Find(core::Name("TrackedTriangle"));
	}

	void RegisterMeshTrackerComponents() {
		ecs::Components::Register<MeshTracker>("scene.MeshTracker");
		ecs::Components::Register<TrackedVertex>("scene.TrackedVertex");
		ecs::Components::Register<TrackedTriangle>("scene.TrackedTriangle");
	}

	namespace {
		// A read-only computed property of a tracked point. `Field` picks the
		// value out of the evaluated point; `Valid` is the only one that answers
		// when evaluation fails.
		template <class Value, ecs::PropertyType Type, Value (*Field)(const MeshPoint &), class Row>
		ecs::PropertyDescriptor Tracked(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = Type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern(
				{ecs::Components::Of<Row>(), ecs::Components::Of<ecs::Hierarchy>()}
			);
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Writable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const std::optional<MeshPoint> point = EvaluateTracked(store, instance);
				*static_cast<Value *>(out) = point ? Field(*point) : Value{};
				return true;
			};
			return property;
		}

		Vector3 PositionOf(const MeshPoint &p) {
			return p.Position;
		}
		Vector3 NormalOf(const MeshPoint &p) {
			return p.Normal;
		}
		CFrame FrameOf(const MeshPoint &p) {
			return p.Frame();
		}
		Vector2 UVOf(const MeshPoint &p) {
			return p.UV;
		}
		Color3 ColorOf(const MeshPoint &p) {
			return p.Color;
		}
		float TransparencyOf(const MeshPoint &p) {
			return p.Transparency;
		}
		float RoughnessOf(const MeshPoint &p) {
			return p.Roughness;
		}
		float MetalnessOf(const MeshPoint &p) {
			return p.Metalness;
		}

		template <class Row> ecs::PropertyDescriptor ValidProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Valid");
			property.Type = ecs::PropertyType::Bool;
			property.Size = sizeof(bool);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern(
				{ecs::Components::Of<Row>(), ecs::Components::Of<ecs::Hierarchy>()}
			);
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Writable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				*static_cast<bool *>(out) = EvaluateTracked(store, instance).has_value();
				return true;
			};
			return property;
		}

		template <class Row> void DeclarePointProperties(ecs::ClassId owner) {
			using T = ecs::PropertyType;
			ecs::Classes::Computed(owner, Tracked<Vector3, T::Vector3, PositionOf, Row>("Position"));
			ecs::Classes::Computed(owner, Tracked<Vector3, T::Vector3, NormalOf, Row>("Normal"));
			ecs::Classes::Computed(owner, Tracked<CFrame, T::CFrame, FrameOf, Row>("Frame"));
			ecs::Classes::Computed(owner, Tracked<Vector2, T::Vector2, UVOf, Row>("UV"));
			ecs::Classes::Computed(owner, Tracked<Color3, T::Color3, ColorOf, Row>("Color"));
			ecs::Classes::Computed(owner, Tracked<float, T::Float, TransparencyOf, Row>("Transparency"));
			ecs::Classes::Computed(owner, Tracked<float, T::Float, RoughnessOf, Row>("Roughness"));
			ecs::Classes::Computed(owner, Tracked<float, T::Float, MetalnessOf, Row>("Metalness"));
			ecs::Classes::Computed(owner, ValidProperty<Row>());
		}

		ecs::PropertyDescriptor MeshAliveProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("MeshAlive");
			property.Type = ecs::PropertyType::Bool;
			property.Size = sizeof(bool);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MeshTracker>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Writable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const MeshTracker *tracker = store.Get<MeshTracker>(instance);
				*static_cast<bool *>(out) = tracker != nullptr && MeshAlive(store, tracker->Mesh);
				return true;
			};
			return property;
		}

		template <uint32_t (*Count)(const ecs::Store &, ecs::Entity)>
		ecs::PropertyDescriptor CountProperty(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MeshTracker>()});
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Writable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const MeshTracker *tracker = store.Get<MeshTracker>(instance);
				*static_cast<int32_t *>(out) = tracker ? int32_t(Count(store, tracker->Mesh)) : 0;
				return true;
			};
			return property;
		}
	}

	void RegisterMeshTrackerClasses(ecs::ClassId instance) {
		const ecs::ClassId tracker =
			ecs::Classes::Register("MeshTracker", instance, std::array{ecs::Components::Of<MeshTracker>()});
		ecs::Classes::Property<&MeshTracker::Mesh>(tracker, "Mesh");
		ecs::Classes::Property<&MeshTracker::TrackNormals>(tracker, "TrackNormals");
		ecs::Classes::Property<&MeshTracker::TrackColors>(tracker, "TrackColors");
		ecs::Classes::Computed(tracker, MeshAliveProperty());
		ecs::Classes::Computed(tracker, CountProperty<MeshVertexCount>("VertexCount"));
		ecs::Classes::Computed(tracker, CountProperty<MeshTriangleCount>("TriangleCount"));
		TagDeclaredProperties(tracker, core::Name("Geometry"));

		constexpr ecs::PropertyDoc TRACKER_PROPERTY_DOCS[] = {
			{"Mesh", "The MeshPart, SkinnedMeshPart or EditableMesh part whose points the children track."},
			{"TrackNormals", "Compute normals for tracked points; off skips that work."},
			{"TrackColors", "Compute colour and material values for tracked points; off skips that work."},
			{"MeshAlive", "Whether Mesh exists and has geometry on this machine, read-only."},
			{"VertexCount", "Vertices in Mesh, read-only."},
			{"TriangleCount", "Triangles in Mesh, read-only."},
		};
		ecs::Classes::Document(tracker, TRACKER_PROPERTY_DOCS);

		const ecs::ClassId vertex = ecs::Classes::Register(
			"TrackedVertex", instance, std::array{ecs::Components::Of<TrackedVertex>()}
		);
		ecs::Classes::Property<&TrackedVertex::Vertex>(vertex, "Vertex");
		DeclarePointProperties<TrackedVertex>(vertex);
		TagDeclaredProperties(vertex, core::Name("Geometry"));

		constexpr ecs::PropertyDoc VERTEX_PROPERTY_DOCS[] = {
			{"Vertex", "Index of the tracked vertex in the MeshTracker's mesh."},
			{"Position", "Where the point is now, in world space, read-only."},
			{"Normal", "The surface normal there now, in world space, read-only."},
			{"Frame", "A frame at Position whose up vector is Normal, read-only."},
			{"UV", "The mesh's texture coordinate there, read-only."},
			{"Color",
			 "Vertex colour times the part's tint, surface colour and EditableImage colour map, read-only."},
			{"Transparency", "How see-through the surface is there, read-only."},
			{"Roughness", "Surface roughness there, from the roughness map when there is one, read-only."},
			{"Metalness", "Surface metalness there, from the metalness map when there is one, read-only."},
			{"Valid", "False when the mesh is gone or the index is out of range, read-only."},
		};
		ecs::Classes::Document(vertex, VERTEX_PROPERTY_DOCS);

		const ecs::ClassId triangle = ecs::Classes::Register(
			"TrackedTriangle", instance, std::array{ecs::Components::Of<TrackedTriangle>()}
		);
		ecs::Classes::Property<&TrackedTriangle::Triangle>(triangle, "Triangle");
		ecs::Classes::Property<&TrackedTriangle::Weights>(triangle, "Weights");
		ecs::Classes::Property<&TrackedTriangle::NormalOffset>(triangle, "NormalOffset");
		DeclarePointProperties<TrackedTriangle>(triangle);
		TagDeclaredProperties(triangle, core::Name("Geometry"));

		constexpr ecs::PropertyDoc TRIANGLE_PROPERTY_DOCS[] = {
			{"Triangle", "Index of the tracked triangle in the MeshTracker's mesh."},
			{"Weights", "Barycentric weights of the spot on the triangle, normalised on read."},
			{"NormalOffset", "How far the point is lifted off the surface along its normal, in metres."},
			{"Position", "Where the point is now, in world space, read-only."},
			{"Normal", "The surface normal there now, in world space, read-only."},
			{"Frame", "A frame at Position whose up vector is Normal, read-only."},
			{"UV", "The mesh's texture coordinate there, read-only."},
			{"Color",
			 "Vertex colour times the part's tint, surface colour and EditableImage colour map, read-only."},
			{"Transparency", "How see-through the surface is there, read-only."},
			{"Roughness", "Surface roughness there, from the roughness map when there is one, read-only."},
			{"Metalness", "Surface metalness there, from the metalness map when there is one, read-only."},
			{"Valid", "False when the mesh is gone or the index is out of range, read-only."},
		};
		ecs::Classes::Document(triangle, TRIANGLE_PROPERTY_DOCS);
	}
}
