// `GeometryService`: geometry nodes in both languages. The operations are
// `core/MeshOps.hpp`'s; this file reads and writes mesh tables:
//
//   mesh = { Positions = { Vector3 }, Indices = { number } }   -- 0-based
//
//   Tube(path, radius, sides?, closed?)    Lathe(profile, sides?)
//   Cap(loop, dome?)                       Stitch(loopA, loopB)
//   Merge(a, b)    Subdivide(mesh)    Mirror(mesh, axis?)    Weld(mesh, tolerance?)
//   Scatter(mesh, count, seed?) -> { { Triangle, A, B, C, Position } }
//   ApplyTo(mesh, editableMesh) -> boolean, replacing its geometry
//
// A mesh whose indices name no vertex raises.

#include <engine/core/math/Mesh.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <array>
#include <cmath>
#include <string>

namespace engine::script {

	namespace {
		namespace ops = core::math::mesh;
		using core::Vector3;

		constexpr size_t MAXIMUM_VERTICES = 1u << 20;

		ScriptValue Argument(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(index, value, why)) call.Raise(Describe(why));
			return value;
		}

		const ScriptValue *Field(const ScriptValue &map, std::string_view key) {
			for (const auto &[name, value] : map.Entries)
				if (name == key) return &value;
			return nullptr;
		}

		std::vector<Vector3> Points(ScriptCall &call, const ScriptValue &value, const char *what) {
			std::vector<Vector3> out;
			if (value.Tag == ValueTag::Map && value.Entries.empty()) return out;
			if (value.Tag != ValueTag::Array || value.Items.size() > MAXIMUM_VERTICES)
				call.Raise((std::string(what) + " must be an array of Vector3").c_str());
			for (const ScriptValue &item : value.Items) {
				if (item.Tag != ValueTag::Vector3)
					call.Raise((std::string(what) + " must be an array of Vector3").c_str());
				out.push_back(item.Vector);
			}
			return out;
		}

		ops::Mesh MeshArgument(ScriptCall &call, size_t index) {
			const ScriptValue value = Argument(call, index);
			if (value.Tag != ValueTag::Map) call.Raise("a mesh is { Positions, Indices }");
			ops::Mesh mesh;
			const ScriptValue *positions = Field(value, "Positions");
			const ScriptValue *indices = Field(value, "Indices");
			if (positions == nullptr || indices == nullptr) call.Raise("a mesh is { Positions, Indices }");
			mesh.Positions = Points(call, *positions, "Positions");
			if (indices->Tag == ValueTag::Array) {
				for (const ScriptValue &item : indices->Items) {
					if (item.Tag != ValueTag::Number || item.Number < 0 ||
						std::floor(item.Number) != item.Number)
						call.Raise("Indices must be whole numbers from 0");
					mesh.Indices.push_back(uint32_t(item.Number));
				}
			}
			if (core::math::Validate(mesh.View()) != core::math::MeshFault::None)
				call.Raise("Indices must be whole triangles naming vertices that exist");
			return mesh;
		}

		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		void ReturnMesh(ScriptCall &call, const ops::Mesh &mesh) {
			ScriptValue positions(ValueTag::Array), indices(ValueTag::Array);
			for (const Vector3 &p : mesh.Positions) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = p;
				positions.Items.push_back(std::move(item));
			}
			for (const uint32_t i : mesh.Indices)
				indices.Items.push_back(Number(i));
			ScriptValue out(ValueTag::Map);
			out.Entries.emplace_back("Positions", std::move(positions));
			out.Entries.emplace_back("Indices", std::move(indices));
			call.ReturnValue(out);
		}

		uint32_t Sides(ScriptCall &call, size_t index) {
			return call.IsNil(index) ? 16u : uint32_t(std::clamp(call.AsNumber(index), 3.0, 256.0));
		}

		void Tube(ScriptCall &call) {
			const std::vector<Vector3> path = Points(call, Argument(call, 0), "path");
			const bool closed = !call.IsNil(3) && Argument(call, 3).Tag == ValueTag::True;
			ReturnMesh(call, ops::Tube(path, float(call.AsNumber(1)), Sides(call, 2), closed));
		}

		void Lathe(ScriptCall &call) {
			ReturnMesh(call, ops::Lathe(Points(call, Argument(call, 0), "profile"), Sides(call, 1)));
		}

		void Cap(ScriptCall &call) {
			const float dome = call.IsNil(1) ? 0.0f : float(call.AsNumber(1));
			ReturnMesh(call, ops::Cap(Points(call, Argument(call, 0), "loop"), dome));
		}

		void Stitch(ScriptCall &call) {
			ReturnMesh(
				call,
				ops::Stitch(Points(call, Argument(call, 0), "loop"), Points(call, Argument(call, 1), "loop"))
			);
		}

		void Merge(ScriptCall &call) {
			ReturnMesh(call, ops::Merge(MeshArgument(call, 0), MeshArgument(call, 1)));
		}

		void Subdivide(ScriptCall &call) {
			ReturnMesh(call, ops::Subdivide(MeshArgument(call, 0)));
		}

		void Mirror(ScriptCall &call) {
			int axis = 0;
			if (!call.IsNil(1)) {
				const std::string name = call.AsString(1);
				if (name == "X")
					axis = 0;
				else if (name == "Y")
					axis = 1;
				else if (name == "Z")
					axis = 2;
				else
					call.Raise("Mirror's axis is \"X\", \"Y\" or \"Z\"");
			}
			ReturnMesh(call, ops::Mirror(MeshArgument(call, 0), axis));
		}

		void Weld(ScriptCall &call) {
			const float tolerance = call.IsNil(1) ? 1e-4f : float(call.AsNumber(1));
			ReturnMesh(call, ops::Weld(MeshArgument(call, 0), tolerance));
		}

		void Scatter(ScriptCall &call) {
			const ops::Mesh mesh = MeshArgument(call, 0);
			const double count = call.AsNumber(1);
			if (!(count >= 0) || count > 100000) call.Raise("Scatter's count is 0 to 100000");
			const uint32_t seed = call.IsNil(2) ? 0u : uint32_t(call.AsNumber(2));
			ScriptValue out(ValueTag::Array);
			for (const ops::SurfacePoint &p : ops::Scatter(mesh, uint32_t(count), seed)) {
				const Vector3 position = core::math::triangles::Evaluate(
					{mesh.Positions[mesh.Indices[p.Triangle * 3]],
					 mesh.Positions[mesh.Indices[p.Triangle * 3 + 1]],
					 mesh.Positions[mesh.Indices[p.Triangle * 3 + 2]]},
					p.Weights
				);
				ScriptValue row(ValueTag::Map), at(ValueTag::Vector3);
				at.Vector = position;
				row.Entries.emplace_back("Triangle", Number(p.Triangle));
				row.Entries.emplace_back("A", Number(p.Weights.A));
				row.Entries.emplace_back("B", Number(p.Weights.B));
				row.Entries.emplace_back("C", Number(p.Weights.C));
				row.Entries.emplace_back("Position", std::move(at));
				out.Items.push_back(std::move(row));
			}
			call.ReturnValue(out);
		}

		void ApplyTo(ScriptCall &call) {
			const ops::Mesh mesh = MeshArgument(call, 0);
			const ecs::Entity target = call.AsInstance(1);
			if (call.World().Get<scene::EditableMesh>(target) == nullptr)
				call.Raise("ApplyTo needs an EditableMesh");
			scene::EditableMeshGeometry geometry;
			geometry.Positions = mesh.Positions;
			geometry.Normals.assign(mesh.Positions.size(), Vector3(0, 1, 0));
			geometry.UVs.assign(mesh.Positions.size(), core::Vector2());
			geometry.Colours.assign(mesh.Positions.size(), core::Color3(1, 1, 1));
			geometry.Alphas.assign(mesh.Positions.size(), 0.0f); // transparency: opaque
			geometry.Indices = mesh.Indices;
			const auto result = scene::ReplaceEditableMesh(call.World(), target, std::move(geometry));
			const bool ok = result == scene::EditableMeshCommit::Applied ||
							result == scene::EditableMeshCommit::Unchanged;
			if (ok) (void)scene::RecalculateEditableMeshNormals(call.World(), target);
			call.ReturnBoolean(ok);
		}

		// Every method but ApplyTo computes from its arguments alone.
		constexpr std::array<ServiceMethod, 10> GEOMETRY_METHODS{{
			{"Tube", Tube, true},
			{"Lathe", Lathe, true},
			{"Cap", Cap, true},
			{"Stitch", Stitch, true},
			{"Merge", Merge, true},
			{"Subdivide", Subdivide, true},
			{"Mirror", Mirror, true},
			{"Weld", Weld, true},
			{"Scatter", Scatter, true},
			{"ApplyTo", ApplyTo},
		}};
	}

	const ServiceSurface &GeometryServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "GeometryService";
			surface.Methods = GEOMETRY_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
