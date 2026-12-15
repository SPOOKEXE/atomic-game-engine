// See `MeshTrackerMethods.hpp`.

#include "MeshTrackerMethods.hpp"

#include <engine/core/math/Mesh.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <string>

namespace engine::script {

	namespace {
		const scene::MeshTracker &RequireTracker(ScriptCall &call, const char *method) {
			const scene::MeshTracker *tracker = call.World().Get<scene::MeshTracker>(call.Subject());
			if (tracker == nullptr) call.Raise((std::string(method) + " needs a MeshTracker").c_str());
			return *tracker;
		}

		// The part a mesh question is asked of.
		ecs::Entity RequireMesh(ScriptCall &call, const char *method) {
			const ecs::Entity part = call.Subject();
			if (!call.World().Has<scene::Visual>(part) && !call.World().Has<scene::EditableMesh>(part))
				call.Raise((std::string(method) + " needs a MeshPart").c_str());
			return part;
		}

		int32_t Index(ScriptCall &call, size_t argument, const char *what) {
			const double value = call.AsNumber(argument);
			if (!(value >= 0.0) || value > 2147483647.0 || std::floor(value) != value)
				call.Raise((std::string(what) + " must be a whole number from 0").c_str());
			return int32_t(value);
		}

		ScriptValue Argument(ScriptCall &call, size_t argument) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(argument, value, why)) call.Raise(Describe(why));
			return value;
		}

		core::Vector3 VectorArgument(ScriptCall &call, size_t argument) {
			const ScriptValue value = Argument(call, argument);
			if (value.Tag != ValueTag::Vector3)
				call.Raise(("argument " + std::to_string(argument + 1) + " must be a Vector3").c_str());
			return value.Vector;
		}

		// A child of the tracker, made as `Instance.new` would make it here.
		ecs::Entity Child(ScriptCall &call, const char *className) {
			const bool client = call.Role().Client && !call.Role().Server;
			const InstanceCreateResult made =
				CreateScriptInstance(call.World(), className, call.Subject(), client);
			if (made.Instance == ecs::NULL_ENTITY)
				call.Raise((std::string("could not create a ") + className).c_str());
			return made.Instance;
		}

		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}
	}

	void TrackerTrackVertex(ScriptCall &call) {
		RequireTracker(call, "TrackVertex");
		const int32_t vertex = Index(call, 0, "vertex");
		const ecs::Entity tracked = Child(call, "TrackedVertex");
		call.World().GetMutable<scene::TrackedVertex>(tracked)->Vertex = vertex;
		call.ReturnInstance(tracked);
	}

	void TrackerTrackTriangle(ScriptCall &call) {
		RequireTracker(call, "TrackTriangle");
		const int32_t triangle = Index(call, 0, "triangle");
		core::Vector3 weights(1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f);
		if (!call.IsNil(1)) weights = VectorArgument(call, 1);
		const float offset = call.IsNil(2) ? 0.0f : float(call.AsNumber(2));
		const ecs::Entity tracked = Child(call, "TrackedTriangle");
		auto *row = call.World().GetMutable<scene::TrackedTriangle>(tracked);
		row->Triangle = triangle;
		row->Weights = weights;
		row->NormalOffset = offset;
		call.ReturnInstance(tracked);
	}

	void TrackerTrackClosest(ScriptCall &call) {
		const scene::MeshTracker &tracker = RequireTracker(call, "TrackClosest");
		const auto hit = scene::ClosestOnMesh(call.World(), tracker.Mesh, VectorArgument(call, 0));
		if (!hit) {
			call.ReturnNil();
			return;
		}
		const ecs::Entity tracked = Child(call, "TrackedTriangle");
		auto *row = call.World().GetMutable<scene::TrackedTriangle>(tracked);
		row->Triangle = int32_t(hit->Triangle);
		row->Weights = core::Vector3(hit->Weights.A, hit->Weights.B, hit->Weights.C);
		call.ReturnInstance(tracked);
	}

	void TrackerTrackSurface(ScriptCall &call) {
		const scene::MeshTracker &tracker = RequireTracker(call, "TrackSurface");
		const double count = call.AsNumber(0);
		if (!(count >= 0) || count > 10000 || std::floor(count) != count)
			call.Raise("TrackSurface's count is 0 to 10000");
		const uint32_t seed = call.IsNil(1) ? 0u : uint32_t(call.AsNumber(1));
		const ecs::Entity mesh = tracker.Mesh;
		scene::MeshTopology topology;
		if (!scene::TopologyOf(call.World(), mesh, topology))
			call.Raise("TrackSurface: the mesh has no geometry here");
		const core::math::mesh::Mesh shape{topology.Positions, topology.Indices};
		std::vector<ecs::Entity> made;
		for (const core::math::mesh::SurfacePoint &point :
			 core::math::mesh::Scatter(shape, uint32_t(count), seed)) {
			const ecs::Entity tracked = Child(call, "TrackedTriangle");
			auto *row = call.World().GetMutable<scene::TrackedTriangle>(tracked);
			row->Triangle = int32_t(point.Triangle);
			row->Weights = core::Vector3(point.Weights.A, point.Weights.B, point.Weights.C);
			made.push_back(tracked);
		}
		call.ReturnInstances(made);
	}

	void MeshRaycast(ScriptCall &call) {
		const ecs::Entity part = RequireMesh(call, "RaycastMesh");
		const float limit = call.IsNil(2) ? INFINITY : float(call.AsNumber(2));
		// The colour at the hit comes from the part's Material, which a server
		// resolves only when asked. Cheap while nothing moved.
		(void)scene::SyncMaterials(call.World());
		const auto hit =
			scene::RaycastMesh(call.World(), part, VectorArgument(call, 0), VectorArgument(call, 1), limit);
		if (!hit) {
			call.ReturnNil();
			return;
		}
		ScriptValue out(ValueTag::Map);
		out.Entries.emplace_back("Triangle", Number(hit->Triangle));
		out.Entries.emplace_back("A", Number(hit->Weights.A));
		out.Entries.emplace_back("B", Number(hit->Weights.B));
		out.Entries.emplace_back("C", Number(hit->Weights.C));
		out.Entries.emplace_back("Distance", Number(hit->Distance));
		ScriptValue position(ValueTag::Vector3), normal(ValueTag::Vector3), color(ValueTag::Color3);
		position.Vector = hit->Point.Position;
		normal.Vector = hit->Point.Normal;
		color.Colour = hit->Point.Color;
		out.Entries.emplace_back("Position", std::move(position));
		out.Entries.emplace_back("Normal", std::move(normal));
		out.Entries.emplace_back("U", Number(hit->Point.UV.X));
		out.Entries.emplace_back("V", Number(hit->Point.UV.Y));
		out.Entries.emplace_back("Color", std::move(color));
		call.ReturnValue(out);
	}

	void MeshGetVertexPosition(ScriptCall &call) {
		const ecs::Entity part = RequireMesh(call, "GetVertexPosition");
		const int32_t vertex = Index(call, 0, "vertex");
		std::vector<core::Vector3> posed;
		if (!scene::PoseMesh(call.World(), part, posed) || size_t(vertex) >= posed.size()) {
			call.ReturnNil();
			return;
		}
		call.ReturnVector3(posed[size_t(vertex)]);
	}

	void MeshGetVertexPositions(ScriptCall &call) {
		const ecs::Entity part = RequireMesh(call, "GetVertexPositions");
		std::vector<core::Vector3> posed;
		ScriptValue out(ValueTag::Array);
		if (scene::PoseMesh(call.World(), part, posed)) {
			out.Items.reserve(posed.size());
			for (const core::Vector3 &p : posed) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = p;
				out.Items.push_back(std::move(item));
			}
		}
		call.ReturnValue(out);
	}

	void MeshGetTriangleVertices(ScriptCall &call) {
		const ecs::Entity part = RequireMesh(call, "GetTriangleVertices");
		const int32_t triangle = Index(call, 0, "triangle");
		scene::MeshTopology topology;
		if (!scene::TopologyOf(call.World(), part, topology) ||
			size_t(triangle) * 3 + 2 >= topology.Indices.size()) {
			call.ReturnNil();
			return;
		}
		ScriptValue out(ValueTag::Array);
		for (size_t k = 0; k < 3; ++k)
			out.Items.push_back(Number(topology.Indices[size_t(triangle) * 3 + k]));
		call.ReturnValue(out);
	}
}
