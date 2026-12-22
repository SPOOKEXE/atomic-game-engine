#pragma once

// The engine's additions to the scripts' `math`: `math.raycast`,
// `math.triangles`, `math.mesh` and the rest, over `engine/core/math`.
//
// Each function is written once here, against a `Call` that reads arguments
// and pushes results. The Luau and the JavaScript adapter each supply a `Call`
// and instantiate the list at the bottom, so a call goes straight to the C++
// function with no dispatch between.
//
// A `Call` provides, with slots counted from 0:
//
//   Absent(slot)                 nil, null, undefined or past the arguments
//   Vector, Frame, Number, Count, Flag(slot, fallback), Text
//                                one value, raising when it is another type
//   IsBytes, IsTable, Stream     a buffer, by the bytes it covers
//   Whole(slot, most, out), TryText(slot, out), List(slot, out)
//                                false instead of raising
//   Get(slot, name)              reads a field into a new slot; Drop(n) frees n
//   Fail(slot, expected), Fail(message)
//   Push(value), PushNil, PushBytes
//   NewList(size), NewRecord(fields), SetItem(index), SetField(name)
//                                the last two pop the newest result into the one
//                                beneath it
//
// A function returns how many of the newest results are its answer. Luau hands
// them back as several values; JavaScript as an array, or alone when there is
// one, and `null` when there are none.
//
// `docs/engine/MATH.md` is the reference for script authors.
//
// @tier L9 · shared

#include <engine/core/math/Boxes.hpp>
#include <engine/core/math/Deform.hpp>
#include <engine/core/math/Kinematics.hpp>
#include <engine/core/math/Mesh.hpp>
#include <engine/core/math/MeshBuffers.hpp>
#include <engine/core/math/MeshView.hpp>
#include <engine/core/math/Planes.hpp>
#include <engine/core/math/Quads.hpp>
#include <engine/core/math/Raster.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/Segments.hpp>
#include <engine/core/math/Shapes.hpp>
#include <engine/core/math/Streams.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::script::mathlib {
	namespace cm = core::math;
	using core::CFrame;
	using core::Ray;
	using core::Vector3;

	// --- arguments several functions share ---

	// How far a ray or a search reaches; everywhere when left out.
	template <class Call> float Limit(Call &call, int slot) {
		return call.Absent(slot) ? std::numeric_limits<float>::infinity() : float(call.Number(slot));
	}

	template <class Call> cm::Triangle TriangleAt(Call &call, int slot) {
		return {call.Vector(slot), call.Vector(slot + 1), call.Vector(slot + 2)};
	}

	template <class Call> cm::Quad QuadAt(Call &call, int slot) {
		return {call.Vector(slot), call.Vector(slot + 1), call.Vector(slot + 2), call.Vector(slot + 3)};
	}

	template <class Call> Ray RayAt(Call &call, int slot) {
		return Ray(call.Vector(slot), call.Vector(slot + 1));
	}

	// A frame and a full size, as a part has them.
	template <class Call> cm::OrientedBox BoxAt(Call &call, int slot) {
		return {call.Frame(slot), call.Vector(slot + 1) * 0.5f};
	}

	template <class Call> std::optional<cm::ConstBytes> OptionalStream(Call &call, int slot) {
		if (call.Absent(slot)) return std::nullopt;
		return cm::ConstBytes(call.Stream(slot));
	}

	// A whole number field of the record at `slot`.
	template <class Call> uint64_t WholeField(Call &call, int slot, const char *name, double most) {
		const int field = call.Get(slot, name);
		uint64_t out = 0;
		if (!call.Whole(field, most, out)) call.Fail(field, "a whole number from 0");
		call.Drop(1);
		return out;
	}

	// --- meshes ---

	// A mesh argument: lists, which are copied, or buffers, which are viewed
	// where they are.
	struct MeshInput {
		cm::MeshView View;
		// True when the record holds buffers; a mesh answered for it does too.
		bool Buffers = false;
		std::vector<Vector3> Positions;
		std::vector<uint32_t> Indices;
	};

	// Reads `{ Positions, Indices, ... }` without checking that it fits.
	//
	// @return Null, or what is wrong with the record.
	template <class Call> const char *ReadMesh(Call &call, int slot, MeshInput &mesh) {
		if (!call.IsTable(slot)) return "a mesh record { Positions, Indices }";
		constexpr double MOST = 4294967295.0;
		constexpr double MOST_OFFSET = 9007199254740992.0;

		const int positions = call.Get(slot, "Positions"), indices = call.Get(slot, "Indices");
		mesh.Buffers = call.IsBytes(positions);
		if (!mesh.Buffers) {
			const bool read = call.List(positions, mesh.Positions) && call.List(indices, mesh.Indices);
			call.Drop(2);
			if (!read)
				return "Positions as a list of Vector3 and Indices as a list of vertex numbers, or both as "
					   "buffers";
			mesh.View = cm::ViewOf(mesh.Positions, mesh.Indices);
			return nullptr;
		}
		if (!call.IsBytes(indices)) {
			call.Drop(2);
			return "Indices as a buffer, because Positions is one";
		}
		cm::MeshView &view = mesh.View;
		const char *wrong = nullptr;
		// An absent field keeps what the view holds and answers false.
		const auto whole = [&](const char *name, double most, auto &out) {
			const int field = call.Get(slot, name);
			uint64_t value = 0;
			const bool given = !call.Absent(field);
			if (given && !call.Whole(field, most, value))
				wrong = "whole numbers from 0 for its counts, offsets and stride";
			if (given) out = static_cast<std::remove_reference_t<decltype(out)>>(value);
			call.Drop(1);
			return given;
		};
		const auto word = [&](const char *name) {
			const int field = call.Get(slot, name);
			std::string text;
			if (!call.Absent(field) && !call.TryText(field, text)) text = "?";
			call.Drop(1);
			return text;
		};
		const std::string positionType = word("PositionType"), indexType = word("IndexType");
		if (positionType == "f64")
			view.PositionFormat = cm::PositionType::F64;
		else if (!positionType.empty() && positionType != "f32")
			return "PositionType \"f32\" or \"f64\"";
		if (indexType == "u16")
			view.IndexFormat = cm::IndexType::U16;
		else if (!indexType.empty() && indexType != "u32")
			return "IndexType \"u16\" or \"u32\"";

		whole("PositionOffset", MOST_OFFSET, view.PositionOffset);
		whole("PositionStride", MOST, view.PositionStride);
		whole("IndexOffset", MOST_OFFSET, view.IndexOffset);
		const bool vertices = whole("VertexCount", MOST, view.VertexCount);
		const bool corners = whole("IndexCount", MOST, view.IndexCount);

		// Only now, and with the two buffers left where `Get` put them: in
		// JavaScript a field can be a getter, which may detach a buffer already
		// looked at or answer one that nothing else holds.
		view.Positions = call.Stream(positions);
		view.Indices = call.Stream(indices);
		// Counts left out are what the buffers hold from their offsets on.
		if (!vertices) {
			const uint64_t row = 3 * cm::SizeOf(view.PositionFormat), size = view.Positions.size();
			view.VertexCount = size < view.PositionOffset + row
								   ? 0
								   : uint32_t(1 + (size - view.PositionOffset - row) / view.Stride());
		}
		if (!corners) {
			const uint64_t size = view.Indices.size();
			view.IndexCount = size < view.IndexOffset
								  ? 0
								  : uint32_t((size - view.IndexOffset) / cm::SizeOf(view.IndexFormat));
		}
		return wrong;
	}

	// A mesh that is whole: it fits its buffers and every index names a vertex.
	template <class Call> MeshInput MeshAt(Call &call, int slot) {
		MeshInput mesh;
		if (const char *wrong = ReadMesh(call, slot, mesh)) call.Fail(slot, wrong);
		if (const cm::MeshFault fault = cm::Validate(mesh.View); fault != cm::MeshFault::None)
			call.Fail(std::string(cm::Describe(fault)).c_str());
		return mesh;
	}

	// The same, as lists.
	template <class Call> cm::mesh::Mesh OwnedMeshAt(Call &call, int slot, bool &buffers) {
		MeshInput mesh = MeshAt(call, slot);
		buffers = mesh.Buffers;
		if (mesh.Buffers) return cm::mesh::FromView(mesh.View);
		return {std::move(mesh.Positions), std::move(mesh.Indices)};
	}

	// A run of points: a list of Vector3, or a buffer of tightly packed f32 x 3.
	template <class Call> std::vector<Vector3> PointsAt(Call &call, int slot, bool &buffers) {
		std::vector<Vector3> points;
		buffers = call.IsBytes(slot);
		if (buffers) {
			const cm::ConstBytes bytes = call.Stream(slot);
			if (bytes.size() % sizeof(Vector3) != 0) call.Fail(slot, "a buffer of f32 x 3 points");
			points.resize(bytes.size() / sizeof(Vector3));
			if (!points.empty()) std::memcpy(points.data(), bytes.data(), bytes.size());
		} else if (!call.List(slot, points)) {
			call.Fail(slot, "a list of Vector3, or a buffer of f32 x 3 points");
		}
		return points;
	}

	template <class Call, class T> void PushList(Call &call, const std::vector<T> &values) {
		call.NewList(values.size());
		for (size_t at = 0; at < values.size(); ++at) {
			if constexpr (std::is_arithmetic_v<T>)
				call.Push(double(values[at]));
			else
				call.Push(values[at]);
			call.SetItem(at);
		}
	}

	template <class Call> void PushPoints(Call &call, const std::vector<Vector3> &points, bool buffers) {
		if (buffers)
			call.PushBytes(std::as_bytes(std::span(points)));
		else
			PushList(call, points);
	}

	// `{ Positions, Indices }`, with the counts as well when they are buffers.
	template <class Call> int PushMesh(Call &call, const cm::mesh::Mesh &mesh, bool buffers) {
		call.NewRecord(buffers ? 4 : 2);
		PushPoints(call, mesh.Positions, buffers);
		call.SetField("Positions");
		if (buffers)
			call.PushBytes(std::as_bytes(std::span(mesh.Indices)));
		else
			PushList(call, mesh.Indices);
		call.SetField("Indices");
		if (buffers) {
			call.Push(double(mesh.Positions.size()));
			call.SetField("VertexCount");
			call.Push(double(mesh.Indices.size()));
			call.SetField("IndexCount");
		}
		return 1;
	}

	// `{ Triangle, Distance, Position, A, B, C }`; triangles count from 0, like
	// the indices they are made of.
	template <class Call> void PushTriangleHit(Call &call, const cm::tree::Hit &hit) {
		call.NewRecord(6);
		call.Push(double(hit.Triangle));
		call.SetField("Triangle");
		call.Push(double(hit.Distance));
		call.SetField("Distance");
		call.Push(hit.Position);
		call.SetField("Position");
		call.Push(double(hit.Weights.A));
		call.SetField("A");
		call.Push(double(hit.Weights.B));
		call.SetField("B");
		call.Push(double(hit.Weights.C));
		call.SetField("C");
	}

	template <class Call> int PushWeights(Call &call, const cm::Barycentric &weights) {
		call.Push(double(weights.A));
		call.Push(double(weights.B));
		call.Push(double(weights.C));
		return 3;
	}

	// Runs `query` on a tree from `math.mesh.buildTree`, or on a mesh itself.
	template <class Call, class Query> auto OnTriangles(Call &call, int slot, Query &&query) {
		if (call.IsBytes(slot)) {
			const cm::ConstBytes tree = call.Stream(slot);
			if (!cm::tree::IsTree(tree)) call.Fail(slot, "a tree from math.mesh.buildTree, or a mesh");
			return query(tree);
		}
		const MeshInput mesh = MeshAt(call, slot);
		return query(mesh.View);
	}

	// --- math.raycast ---

	template <class Call> int RaycastTriangle(Call &call) {
		const auto hit =
			cm::raycast::Triangle(RayAt(call, 0), TriangleAt(call, 2), Limit(call, 5), call.Flag(6, true));
		if (!hit) return 0;
		call.Push(double(hit->Distance));
		return 1 + PushWeights(call, hit->Weights);
	}

	template <class Call> int RaycastQuad(Call &call) {
		const auto hit =
			cm::raycast::Quad(RayAt(call, 0), QuadAt(call, 2), Limit(call, 6), call.Flag(7, true));
		if (!hit) return 0;
		call.Push(double(hit->Distance));
		call.Push(double(hit->U));
		call.Push(double(hit->V));
		return 3;
	}

	template <class Call> int PushSolidHit(Call &call, const Ray &ray, const cm::raycast::Hit &hit) {
		if (!hit.Touched) return 0;
		call.Push(double(hit.Distance));
		call.Push(ray.Origin + ray.Direction * hit.Distance);
		call.Push(hit.Normal);
		return 3;
	}

	template <class Call> int RaycastBox(Call &call) {
		const Ray ray = RayAt(call, 0);
		return PushSolidHit(call, ray, cm::raycast::Box(ray, BoxAt(call, 2), Limit(call, 4)));
	}

	template <class Call> int RaycastBounds(Call &call) {
		const Ray ray = RayAt(call, 0);
		const core::AABB box{call.Vector(2), call.Vector(3)};
		return PushSolidHit(call, ray, cm::raycast::Box(ray, box, Limit(call, 4)));
	}

	template <class Call> int RaycastSphere(Call &call) {
		const Ray ray = RayAt(call, 0);
		const cm::Sphere sphere{call.Vector(2), float(call.Number(3))};
		const float limit = Limit(call, 4), length = ray.Direction.Magnitude();
		if (!(length > 0.0f)) return 0;
		// The sphere test needs a unit direction; distances stay in multiples
		// of the one given.
		cm::raycast::Hit hit =
			cm::raycast::Sphere({ray.Origin, ray.Direction / length}, sphere, limit * length);
		hit.Distance /= length;
		return PushSolidHit(call, ray, hit);
	}

	template <class Call> int RaycastPlane(Call &call) {
		const Ray ray = RayAt(call, 0);
		const auto distance = cm::raycast::Plane(ray, {call.Vector(2), call.Vector(3)}, Limit(call, 4));
		if (!distance) return 0;
		call.Push(double(*distance));
		call.Push(ray.Origin + ray.Direction * *distance);
		return 2;
	}

	template <class Call> int RaycastNearest(Call &call) {
		const Ray ray = RayAt(call, 1);
		const float limit = Limit(call, 3);
		const bool twoSided = call.Flag(4, true);
		const auto hit = OnTriangles(call, 0, [&](const auto &triangles) {
			return cm::tree::Cast(triangles, ray.Origin, ray.Direction, limit, twoSided);
		});
		if (!hit) return 0;
		PushTriangleHit(call, *hit);
		return 1;
	}

	template <class Call> int RaycastAll(Call &call) {
		const Ray ray = RayAt(call, 1);
		const float limit = Limit(call, 3);
		const bool twoSided = call.Flag(4, true);
		const auto hits = OnTriangles(call, 0, [&](const auto &triangles) {
			return cm::tree::CastAll(triangles, ray.Origin, ray.Direction, limit, twoSided);
		});
		call.NewList(hits.size());
		for (size_t at = 0; at < hits.size(); ++at) {
			PushTriangleHit(call, hits[at]);
			call.SetItem(at);
		}
		return 1;
	}

	// --- math.triangles ---

	template <class Call> int TrianglesClosestTo(Call &call) {
		const Vector3 point = call.Vector(0);
		const cm::Triangle triangle = TriangleAt(call, 1);
		const cm::Barycentric weights = cm::triangles::Closest(point, triangle).Weights;
		const Vector3 nearest = cm::triangles::Evaluate(triangle, weights);
		call.Push(nearest);
		PushWeights(call, weights);
		call.Push(double((nearest - point).MagnitudeSquared()));
		return 5;
	}

	template <class Call> int TrianglesBarycentric(Call &call) {
		return PushWeights(call, cm::triangles::WeightsOf(call.Vector(0), TriangleAt(call, 1)));
	}

	template <class Call> int TrianglesEvaluate(Call &call) {
		const cm::Barycentric weights{float(call.Number(3)), float(call.Number(4)), float(call.Number(5))};
		call.Push(cm::triangles::Evaluate(TriangleAt(call, 0), weights));
		return 1;
	}

	template <class Call> int TrianglesNormal(Call &call) {
		call.Push(cm::triangles::Normal(TriangleAt(call, 0)));
		return 1;
	}

	template <class Call> int TrianglesArea(Call &call) {
		call.Push(double(cm::triangles::Area(TriangleAt(call, 0))));
		return 1;
	}

	template <class Call> int TrianglesNearest(Call &call) {
		const auto found = cm::triangles::NearestInRows(
			call.Stream(0),
			call.Count(1),
			call.Count(2),
			call.Number(3),
			call.Number(4),
			call.Number(5),
			call.Number(6)
		);
		if (!found) return 0;
		for (const double value : *found)
			call.Push(value);
		return 4;
	}

	template <class Call> int TrianglesFacing(Call &call) {
		constexpr double MOST = 4294967295.0;
		cm::triangles::GroupedMesh streams;
		streams.Positions = uint32_t(WholeField(call, 1, "Positions", MOST));
		streams.Triangles = uint32_t(WholeField(call, 1, "Triangles", MOST));
		streams.TriangleCount = uint32_t(WholeField(call, 1, "TriangleCount", MOST));
		streams.Groups = uint32_t(WholeField(call, 1, "Groups", MOST));
		const auto kept = cm::triangles::Facing(
			call.Stream(0),
			streams,
			call.Stream(2),
			call.Stream(3),
			call.Number(4),
			call.Number(5),
			call.Number(6),
			call.Number(7)
		);
		if (!kept) return 0;
		call.PushBytes(std::as_bytes(std::span(*kept)));
		return 1;
	}

	// --- math.quads ---

	template <class Call> int QuadsClosestTo(Call &call) {
		const Vector3 point = call.Vector(0);
		const cm::quads::Nearest nearest = cm::quads::Closest(point, QuadAt(call, 1));
		call.Push(nearest.Position);
		call.Push(double(nearest.U));
		call.Push(double(nearest.V));
		call.Push(double((nearest.Position - point).MagnitudeSquared()));
		return 4;
	}

	template <class Call> int QuadsEvaluate(Call &call) {
		call.Push(cm::quads::Evaluate(QuadAt(call, 0), float(call.Number(4)), float(call.Number(5))));
		return 1;
	}

	template <class Call> int QuadsNormal(Call &call) {
		call.Push(cm::quads::Normal(QuadAt(call, 0)));
		return 1;
	}

	template <class Call> int QuadsArea(Call &call) {
		call.Push(double(cm::quads::Area(QuadAt(call, 0))));
		return 1;
	}

	// --- math.segments ---

	template <class Call> int SegmentsClosestTo(Call &call) {
		const cm::Segment segment{call.Vector(1), call.Vector(2)};
		const float along = cm::segments::Closest(call.Vector(0), segment);
		call.Push(cm::segments::PointAt(segment, along));
		call.Push(double(along));
		return 2;
	}

	template <class Call> int SegmentsClosestBetween(Call &call) {
		const cm::Segment first{call.Vector(0), call.Vector(1)}, second{call.Vector(2), call.Vector(3)};
		const cm::segments::Pair pair = cm::segments::ClosestBetween(first, second);
		call.Push(cm::segments::PointAt(first, pair.First));
		call.Push(cm::segments::PointAt(second, pair.Second));
		call.Push(double(pair.First));
		call.Push(double(pair.Second));
		return 4;
	}

	// --- math.boxes ---

	template <class Call> int BoxesClosestTo(Call &call) {
		call.Push(cm::boxes::Closest(call.Vector(0), BoxAt(call, 1)));
		return 1;
	}

	template <class Call> int BoxesContains(Call &call) {
		call.Push(cm::boxes::Contains(BoxAt(call, 1), call.Vector(0)));
		return 1;
	}

	template <class Call> int BoxesDistance(Call &call) {
		const Vector3 point = call.Vector(0);
		call.Push(double((cm::boxes::Closest(point, BoxAt(call, 1)) - point).Magnitude()));
		return 1;
	}

	template <class Call> int BoxesBounds(Call &call) {
		const core::AABB bounds = cm::boxes::Bounds(BoxAt(call, 0));
		call.Push(bounds.Minimum);
		call.Push(bounds.Maximum);
		return 2;
	}

	// --- math.planes ---

	template <class Call> int PlanesClosestTo(Call &call) {
		call.Push(cm::planes::Closest(call.Vector(0), {call.Vector(1), call.Vector(2).Unit()}));
		return 1;
	}

	template <class Call> int PlanesDistance(Call &call) {
		call.Push(double(cm::planes::Distance(call.Vector(0), {call.Vector(1), call.Vector(2).Unit()})));
		return 1;
	}

	// --- math.mesh ---

	// Sides to each of `rings` rings. The mesh is built outside the VM's memory
	// limit, so it may hold no more vertices than an `EditableMesh` could take.
	template <class Call> uint32_t Sides(Call &call, int slot, size_t rings) {
		constexpr size_t MOST_VERTICES = size_t(4) << 20;
		const double asked = call.Absent(slot) ? 16.0 : call.Number(slot);
		if (!(asked >= -1e9)) call.Fail(slot, "a number of sides");
		const uint32_t sides = uint32_t(std::clamp(asked, 3.0, 256.0));
		if (rings > MOST_VERTICES / sides) call.Fail("the mesh would hold more than 4194304 vertices");
		return sides;
	}

	template <class Call> int MeshTube(Call &call) {
		bool buffers = false;
		const std::vector<Vector3> path = PointsAt(call, 0, buffers);
		return PushMesh(
			call,
			cm::mesh::Tube(path, float(call.Number(1)), Sides(call, 2, path.size()), call.Flag(3, false)),
			buffers
		);
	}

	template <class Call> int MeshLathe(Call &call) {
		bool buffers = false;
		const std::vector<Vector3> profile = PointsAt(call, 0, buffers);
		return PushMesh(call, cm::mesh::Lathe(profile, Sides(call, 1, profile.size())), buffers);
	}

	template <class Call> int MeshCap(Call &call) {
		bool buffers = false;
		const std::vector<Vector3> loop = PointsAt(call, 0, buffers);
		const float dome = call.Absent(1) ? 0.0f : float(call.Number(1));
		return PushMesh(call, cm::mesh::Cap(loop, dome), buffers);
	}

	template <class Call> int MeshStitch(Call &call) {
		bool buffers = false, others = false;
		const std::vector<Vector3> a = PointsAt(call, 0, buffers), b = PointsAt(call, 1, others);
		return PushMesh(call, cm::mesh::Stitch(a, b), buffers);
	}

	template <class Call> int MeshMerge(Call &call) {
		bool buffers = false, others = false;
		const cm::mesh::Mesh a = OwnedMeshAt(call, 0, buffers), b = OwnedMeshAt(call, 1, others);
		return PushMesh(call, cm::mesh::Merge(a, b), buffers);
	}

	template <class Call> int MeshSubdivide(Call &call) {
		bool buffers = false;
		const cm::mesh::Mesh mesh = OwnedMeshAt(call, 0, buffers);
		return PushMesh(call, cm::mesh::Subdivide(mesh), buffers);
	}

	template <class Call> int MeshMirror(Call &call) {
		bool buffers = false;
		const cm::mesh::Mesh mesh = OwnedMeshAt(call, 0, buffers);
		int axis = 0;
		if (!call.Absent(1)) {
			const std::string name = call.Text(1);
			if (name != "X" && name != "Y" && name != "Z") call.Fail(1, "\"X\", \"Y\" or \"Z\"");
			axis = name[0] - 'X';
		}
		return PushMesh(call, cm::mesh::Mirror(mesh, axis), buffers);
	}

	template <class Call> int MeshWeld(Call &call) {
		bool buffers = false;
		const cm::mesh::Mesh mesh = OwnedMeshAt(call, 0, buffers);
		const float tolerance = call.Absent(1) ? 1e-4f : float(call.Number(1));
		return PushMesh(call, cm::mesh::Weld(mesh, tolerance), buffers);
	}

	template <class Call> int MeshScatter(Call &call) {
		bool buffers = false;
		const cm::mesh::Mesh mesh = OwnedMeshAt(call, 0, buffers);
		const double count = call.Number(1);
		if (!(count >= 0.0) || count > 100000.0) call.Fail(1, "a count from 0 to 100000");
		const uint32_t seed = call.Absent(2) ? 0u : call.Count(2);
		const std::vector<cm::mesh::SurfacePoint> points = cm::mesh::Scatter(mesh, uint32_t(count), seed);
		call.NewList(points.size());
		for (size_t at = 0; at < points.size(); ++at) {
			const cm::mesh::SurfacePoint &point = points[at];
			const uint32_t *corner = &mesh.Indices[size_t(point.Triangle) * 3];
			call.NewRecord(5);
			call.Push(double(point.Triangle));
			call.SetField("Triangle");
			call.Push(double(point.Weights.A));
			call.SetField("A");
			call.Push(double(point.Weights.B));
			call.SetField("B");
			call.Push(double(point.Weights.C));
			call.SetField("C");
			call.Push(
				cm::triangles::Evaluate(
					{mesh.Positions[corner[0]], mesh.Positions[corner[1]], mesh.Positions[corner[2]]},
					point.Weights
				)
			);
			call.SetField("Position");
			call.SetItem(at);
		}
		return 1;
	}

	template <class Call> int MeshNormals(Call &call) {
		bool buffers = false;
		const cm::mesh::Mesh mesh = OwnedMeshAt(call, 0, buffers);
		std::vector<Vector3> normals = cm::mesh::NormalSums(mesh.Positions, mesh.Indices);
		for (Vector3 &normal : normals) {
			const float length = normal.Magnitude();
			normal = length > 0.0f ? normal / length : Vector3{};
		}
		PushPoints(call, normals, buffers);
		return 1;
	}

	template <class Call> int MeshBuildTree(Call &call) {
		const auto tree = cm::tree::Build(MeshAt(call, 0).View);
		if (!tree) return 0;
		call.PushBytes(*tree);
		return 1;
	}

	template <class Call> int MeshTreeTriangleCount(Call &call) {
		const cm::ConstBytes tree = call.Stream(0);
		if (!cm::tree::IsTree(tree)) call.Fail(0, "a tree from math.mesh.buildTree");
		call.Push(double(cm::tree::TriangleCount(tree)));
		return 1;
	}

	template <class Call> int MeshClosestTo(Call &call) {
		const Vector3 point = call.Vector(1);
		const float limit = Limit(call, 2);
		const auto hit = OnTriangles(call, 0, [&](const auto &triangles) {
			return cm::tree::Closest(triangles, point, limit);
		});
		if (!hit) return 0;
		PushTriangleHit(call, *hit);
		return 1;
	}

	// Whether the functions here can read the mesh where it is: buffers, and a
	// layout that fits them. Says nothing about what the indices name.
	template <class Call> int MeshIsBufferCompatible(Call &call) {
		MeshInput mesh;
		call.Push(ReadMesh(call, 0, mesh) == nullptr && mesh.Buffers && cm::IsBufferCompatible(mesh.View));
		return 1;
	}

	// What is wrong with a mesh, or nothing.
	template <class Call> int MeshValidate(Call &call) {
		MeshInput mesh;
		if (const char *wrong = ReadMesh(call, 0, mesh)) {
			call.Push(std::string_view(std::string("expected ") + wrong));
			return 1;
		}
		const cm::MeshFault fault = cm::Validate(mesh.View);
		if (fault == cm::MeshFault::None) return 0;
		call.Push(cm::Describe(fault));
		return 1;
	}

	template <class Call> int Answer(Call &call, bool written) {
		call.Push(written);
		return 1;
	}

	template <class Call> int MeshBandsInto(Call &call) {
		return Answer(
			call, cm::mesh::BandsInto(call.Stream(0), call.Count(1), call.Count(2), call.Flag(3, false))
		);
	}

	template <class Call> int MeshTubeInto(Call &call) {
		return Answer(
			call,
			cm::mesh::TubeInto(
				call.Stream(0),
				call.Stream(1),
				call.Count(2),
				call.Number(3),
				call.Number(4),
				call.Count(5),
				call.Flag(6, false)
			)
		);
	}

	template <class Call> int MeshLatheInto(Call &call) {
		return Answer(
			call,
			cm::mesh::LatheInto(
				call.Stream(0),
				call.Stream(1),
				call.Count(2),
				call.Count(3),
				call.Number(4),
				call.Number(5),
				call.Number(6)
			)
		);
	}

	template <class Call> int MeshCapInto(Call &call) {
		return Answer(
			call,
			cm::mesh::CapInto(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Count(3),
				call.Number(4),
				call.Count(5),
				call.Flag(6, false)
			)
		);
	}

	template <class Call> int MeshStitchInto(Call &call) {
		return Answer(
			call,
			cm::mesh::StitchInto(
				call.Stream(0), call.Stream(1), call.Count(2), call.Stream(3), call.Count(4), call.Count(5)
			)
		);
	}

	template <class Call> int MeshMirrorInto(Call &call) {
		return Answer(
			call,
			cm::mesh::MirrorInto(
				call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3), call.Stream(4), call.Count(5)
			)
		);
	}

	// The vertex count, or false.
	template <class Call> int MeshSubdivideInto(Call &call) {
		const int64_t count = cm::mesh::SubdivideInto(
			call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3), call.Stream(4), call.Count(5)
		);
		if (count < 0) return Answer(call, false);
		call.Push(double(count));
		return 1;
	}

	template <class Call> int MeshMergeInto(Call &call) {
		return Answer(
			call,
			cm::mesh::MergeInto(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Count(3),
				call.Stream(4),
				call.Count(5),
				call.Stream(6),
				call.Count(7),
				call.Stream(8),
				call.Count(9)
			)
		);
	}

	template <class Call> int MeshSkinInto(Call &call) {
		return Answer(
			call,
			cm::mesh::Skin(
				call.Stream(0), call.Stream(1), call.Stream(2), call.Stream(3), call.Stream(4), call.Count(5)
			)
		);
	}

	template <class Call> int MeshNormalsInto(Call &call) {
		return Answer(
			call,
			cm::mesh::Normals(
				call.Stream(0), call.Stream(1), call.Stream(2), OptionalStream(call, 3), call.Count(4)
			)
		);
	}

	template <class Call> int MeshSmoothInto(Call &call) {
		return Answer(
			call,
			cm::mesh::Smooth(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Stream(3),
				OptionalStream(call, 4),
				call.Count(5),
				float(call.Number(6))
			)
		);
	}

	template <class Call> int MeshDepthInto(Call &call) {
		return Answer(
			call,
			cm::mesh::Depth(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Stream(3),
				call.Count(4),
				call.Count(5),
				call.Stream(6),
				call.Number(7),
				call.Number(8),
				call.Number(9)
			)
		);
	}

	// --- math.streams ---

	template <class Call> int StreamsAxpy(Call &call) {
		return Answer(
			call, cm::streams::Axpy(call.Stream(0), float(call.Number(1)), call.Stream(2), call.Count(3))
		);
	}

	template <class Call> int StreamsWeightedAxpy(Call &call) {
		return Answer(
			call,
			cm::streams::WeightedAxpy(
				call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3), call.Count(4)
			)
		);
	}

	template <class Call> int StreamsGather(Call &call) {
		return Answer(
			call, cm::streams::Gather(call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3))
		);
	}

	template <class Call> int StreamsScatter(Call &call) {
		return Answer(
			call, cm::streams::Scatter(call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3))
		);
	}

	// `{ Offset, Stride, Type }`.
	template <class Call> cm::streams::Field FieldAt(Call &call, int slot) {
		constexpr double MOST = 9007199254740992.0;
		cm::streams::Field field;
		field.Offset = WholeField(call, slot, "Offset", MOST);
		field.Stride = WholeField(call, slot, "Stride", MOST);
		const int at = call.Get(slot, "Type");
		std::string type;
		(void)call.TryText(at, type);
		if (type == "u8")
			field.Type = cm::streams::FieldType::U8;
		else if (type == "u16")
			field.Type = cm::streams::FieldType::U16;
		else if (type == "u32")
			field.Type = cm::streams::FieldType::U32;
		else if (type == "f32")
			field.Type = cm::streams::FieldType::F32;
		else
			call.Fail(at, "\"u8\", \"u16\", \"u32\" or \"f32\"");
		call.Drop(1);
		return field;
	}

	template <class Call> int StreamsInterleave(Call &call) {
		const cm::streams::Field to = FieldAt(call, 1), from = FieldAt(call, 3);
		return Answer(
			call,
			cm::streams::Interleave(
				call.Stream(0),
				to,
				call.Stream(2),
				from,
				call.Count(4),
				call.Count(5),
				OptionalStream(call, 6),
				call.Absent(7) ? 0 : call.Count(7),
				call.Absent(8) ? 1.0 : call.Number(8),
				call.Absent(9) ? 1.0 : call.Number(9)
			)
		);
	}

	// --- math.deform ---

	template <class Call> int DeformSolveLinks(Call &call) {
		return Answer(
			call,
			cm::deform::SolveLinks(
				call.Stream(0), call.Stream(1), call.Stream(2), call.Count(3), call.Count(4)
			)
		);
	}

	template <class Call> int DeformShapeMatch(Call &call) {
		return Answer(
			call,
			cm::deform::ShapeMatch(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Stream(3),
				call.Stream(4),
				call.Count(5),
				call.Number(6)
			)
		);
	}

	template <class Call> int DeformDualQuaternionSkin(Call &call) {
		return Answer(
			call,
			cm::deform::DualQuaternionSkin(
				call.Stream(0),
				call.Stream(1),
				call.Stream(2),
				call.Count(3),
				call.Stream(4),
				call.Stream(5),
				call.Count(6),
				call.Number(7)
			)
		);
	}

	// --- math.raster ---

	template <class Call> int RasterCapsules(Call &call) {
		constexpr double MOST = 4294967295.0;
		cm::raster::SurfaceStreams mesh;
		mesh.Triangles = uint32_t(WholeField(call, 5, "Triangles", MOST));
		mesh.TriangleCount = uint32_t(WholeField(call, 5, "TriangleCount", MOST));
		mesh.CornerVertex = uint32_t(WholeField(call, 5, "CornerVertex", MOST));
		mesh.CornerUV = uint32_t(WholeField(call, 5, "CornerUV", MOST));
		mesh.Positions = uint32_t(WholeField(call, 5, "Positions", MOST));
		const std::optional<bool> touched = cm::raster::Capsules(
			call.Stream(0),
			call.Count(1),
			call.Count(2),
			call.Count(3),
			call.Stream(4),
			mesh,
			call.Stream(6),
			call.Stream(7),
			call.Count(8),
			call.Stream(9),
			call.Number(10),
			call.Flag(11, false)
		);
		if (!touched) return 0;
		return Answer(call, *touched);
	}

	// --- math.kinematics ---

	template <class T, class Call> std::vector<T> ChainAt(Call &call, int slot, const char *expected) {
		// Far past any skeleton, so a solver's iterations stay bounded.
		constexpr size_t MAXIMUM_JOINTS = 4096;
		std::vector<T> chain;
		if (!call.List(slot, chain) || chain.size() > MAXIMUM_JOINTS) call.Fail(slot, expected);
		return chain;
	}

	template <class Call> std::vector<CFrame> FramesAt(Call &call, int slot) {
		return ChainAt<CFrame>(call, slot, "a list of up to 4096 CFrame");
	}

	template <class Call> std::vector<Vector3> JointsAt(Call &call, int slot) {
		return ChainAt<Vector3>(call, slot, "a list of up to 4096 Vector3");
	}

	// `{ Iterations?, Tolerance?, Pole?, MaxBend? }`.
	template <class Call> cm::kinematics::ChainOptions OptionsAt(Call &call, int slot) {
		cm::kinematics::ChainOptions options;
		if (call.Absent(slot)) return options;
		if (!call.IsTable(slot)) call.Fail(slot, "an options record");
		if (const int at = call.Get(slot, "Iterations"); !call.Absent(at))
			options.Iterations = int(std::clamp(call.Number(at), 1.0, 1000.0));
		call.Drop(1);
		if (const int at = call.Get(slot, "Tolerance"); !call.Absent(at))
			options.Tolerance = float(call.Number(at));
		call.Drop(1);
		if (const int at = call.Get(slot, "Pole"); !call.Absent(at)) options.Pole = call.Vector(at);
		call.Drop(1);
		if (const int at = call.Get(slot, "MaxBend"); !call.Absent(at) && !call.List(at, options.MaxBend))
			call.Fail(at, "a list of angles in radians");
		call.Drop(1);
		return options;
	}

	template <class Call> int KinematicsForward(Call &call) {
		PushList(call, cm::kinematics::Forward(call.Frame(0), FramesAt(call, 1)));
		return 1;
	}

	template <class Call> int KinematicsToLocal(Call &call) {
		PushList(call, cm::kinematics::ToLocal(call.Frame(0), FramesAt(call, 1)));
		return 1;
	}

	template <class Call> int KinematicsTwoBone(Call &call) {
		std::optional<Vector3> pole;
		if (!call.Absent(4)) pole = call.Vector(4);
		const cm::kinematics::TwoBoneResult result =
			cm::kinematics::TwoBone(call.Vector(0), call.Vector(1), call.Vector(2), call.Vector(3), pole);
		call.NewRecord(3);
		call.Push(result.Mid);
		call.SetField("Mid");
		call.Push(result.Tip);
		call.SetField("Tip");
		call.Push(result.Reached);
		call.SetField("Reached");
		return 1;
	}

	// `{ [name], Error, Iterations }`.
	template <class Call, class T>
	int PushChain(Call &call, const char *name, const std::vector<T> &chain, float error, int iterations) {
		call.NewRecord(3);
		PushList(call, chain);
		call.SetField(name);
		call.Push(double(error));
		call.SetField("Error");
		call.Push(double(iterations));
		call.SetField("Iterations");
		return 1;
	}

	template <class Call> int KinematicsFabrik(Call &call) {
		const auto result = cm::kinematics::Fabrik(JointsAt(call, 0), call.Vector(1), OptionsAt(call, 2));
		return PushChain(call, "Joints", result.Joints, result.Error, result.Iterations);
	}

	template <class Call> int KinematicsCcd(Call &call) {
		const auto result =
			cm::kinematics::Ccd(call.Frame(0), FramesAt(call, 1), call.Vector(2), OptionsAt(call, 3));
		return PushChain(call, "Locals", result.Locals, result.Error, result.Iterations);
	}

	template <class Call> int KinematicsAim(Call &call) {
		const std::vector<CFrame> worlds = FramesAt(call, 0);
		const std::vector<Vector3> joints = JointsAt(call, 1);
		PushList(call, cm::kinematics::Aim(worlds, joints));
		return 1;
	}

	// --- the library ---

	// Adds every group to a host's `math`.
	//
	// @tparam Call The host's argument reader and result stack, described above.
	// @param host  `Group(name, fill)` makes `math.<name>` from what `fill`
	//              adds; `Add<Body, Arity>(name)` adds a function that reads at
	//              most `Arity` arguments.
	template <class Call, class Host> void Install(Host &host) {
		host.Group("raycast", [&] {
			host.template Add<RaycastTriangle<Call>, 7>("triangle");
			host.template Add<RaycastQuad<Call>, 8>("quad");
			host.template Add<RaycastBox<Call>, 5>("box");
			host.template Add<RaycastBounds<Call>, 5>("bounds");
			host.template Add<RaycastSphere<Call>, 5>("sphere");
			host.template Add<RaycastPlane<Call>, 5>("plane");
			host.template Add<RaycastNearest<Call>, 5>("nearest");
			host.template Add<RaycastAll<Call>, 5>("all");
		});

		host.Group("triangles", [&] {
			host.template Add<TrianglesClosestTo<Call>, 4>("closestTo");
			host.template Add<TrianglesBarycentric<Call>, 4>("barycentric");
			host.template Add<TrianglesEvaluate<Call>, 6>("evaluate");
			host.template Add<TrianglesNormal<Call>, 3>("normal");
			host.template Add<TrianglesArea<Call>, 3>("area");
			host.template Add<TrianglesNearest<Call>, 7>("nearest");
			host.template Add<TrianglesFacing<Call>, 8>("facing");
		});

		host.Group("quads", [&] {
			host.template Add<QuadsClosestTo<Call>, 5>("closestTo");
			host.template Add<QuadsEvaluate<Call>, 6>("evaluate");
			host.template Add<QuadsNormal<Call>, 4>("normal");
			host.template Add<QuadsArea<Call>, 4>("area");
		});

		host.Group("segments", [&] {
			host.template Add<SegmentsClosestTo<Call>, 3>("closestTo");
			host.template Add<SegmentsClosestBetween<Call>, 4>("closestBetween");
		});

		host.Group("boxes", [&] {
			host.template Add<BoxesClosestTo<Call>, 3>("closestTo");
			host.template Add<BoxesContains<Call>, 3>("contains");
			host.template Add<BoxesDistance<Call>, 3>("distance");
			host.template Add<BoxesBounds<Call>, 2>("bounds");
		});

		host.Group("planes", [&] {
			host.template Add<PlanesClosestTo<Call>, 3>("closestTo");
			host.template Add<PlanesDistance<Call>, 3>("distance");
		});

		host.Group("mesh", [&] {
			host.template Add<MeshTube<Call>, 4>("tube");
			host.template Add<MeshLathe<Call>, 2>("lathe");
			host.template Add<MeshCap<Call>, 2>("cap");
			host.template Add<MeshStitch<Call>, 2>("stitch");
			host.template Add<MeshMerge<Call>, 2>("merge");
			host.template Add<MeshSubdivide<Call>, 1>("subdivide");
			host.template Add<MeshMirror<Call>, 2>("mirror");
			host.template Add<MeshWeld<Call>, 2>("weld");
			host.template Add<MeshScatter<Call>, 3>("scatter");
			host.template Add<MeshNormals<Call>, 1>("normals");
			host.template Add<MeshBuildTree<Call>, 1>("buildTree");
			host.template Add<MeshTreeTriangleCount<Call>, 1>("treeTriangleCount");
			host.template Add<MeshClosestTo<Call>, 3>("closestTo");
			host.template Add<MeshIsBufferCompatible<Call>, 1>("isBufferCompatible");
			host.template Add<MeshValidate<Call>, 1>("validate");
			host.template Add<MeshBandsInto<Call>, 4>("bandsInto");
			host.template Add<MeshTubeInto<Call>, 7>("tubeInto");
			host.template Add<MeshLatheInto<Call>, 7>("latheInto");
			host.template Add<MeshCapInto<Call>, 7>("capInto");
			host.template Add<MeshStitchInto<Call>, 6>("stitchInto");
			host.template Add<MeshMirrorInto<Call>, 6>("mirrorInto");
			host.template Add<MeshSubdivideInto<Call>, 6>("subdivideInto");
			host.template Add<MeshMergeInto<Call>, 10>("mergeInto");
			host.template Add<MeshSkinInto<Call>, 6>("skinInto");
			host.template Add<MeshNormalsInto<Call>, 5>("normalsInto");
			host.template Add<MeshSmoothInto<Call>, 7>("smoothInto");
			host.template Add<MeshDepthInto<Call>, 10>("depthInto");
		});

		host.Group("streams", [&] {
			host.template Add<StreamsAxpy<Call>, 4>("axpy");
			host.template Add<StreamsWeightedAxpy<Call>, 5>("weightedAxpy");
			host.template Add<StreamsGather<Call>, 4>("gather");
			host.template Add<StreamsScatter<Call>, 4>("scatter");
			host.template Add<StreamsInterleave<Call>, 10>("interleave");
		});

		host.Group("deform", [&] {
			host.template Add<DeformSolveLinks<Call>, 5>("solveLinks");
			host.template Add<DeformShapeMatch<Call>, 7>("shapeMatch");
			host.template Add<DeformDualQuaternionSkin<Call>, 8>("dualQuaternionSkin");
		});

		host.Group("raster", [&] { host.template Add<RasterCapsules<Call>, 12>("capsules"); });

		host.Group("kinematics", [&] {
			host.template Add<KinematicsForward<Call>, 2>("forward");
			host.template Add<KinematicsToLocal<Call>, 2>("toLocal");
			host.template Add<KinematicsTwoBone<Call>, 5>("twoBone");
			host.template Add<KinematicsFabrik<Call>, 3>("fabrik");
			host.template Add<KinematicsCcd<Call>, 4>("ccd");
			host.template Add<KinematicsAim<Call>, 2>("aim");
		});
	}
}
