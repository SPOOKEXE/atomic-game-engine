// The engine's groups on `math`, from both languages.
//
// The arithmetic is asserted in `engine.core.math.*`; this suite asks whether
// each group reads the same arguments and answers the same way in Luau and in
// JavaScript, over lists and over buffers, and that a wrong argument raises.
// The answer crosses as `workspace.Name`, for `ScriptCall.cpp`'s reason.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.math")
TEST_DEPENDS("engine.core.math.triangletree")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	// Runs `source` and hands back `workspace.Name`, or the error text.
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		Store store("math");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}

	bool Raises(Language language, const std::string &source, std::string_view naming = "") {
		const std::string answer = Answer(language, source);
		INFO(answer);
		return answer.starts_with("error:") && answer.find(naming) != std::string::npos;
	}
}

TEST_CASE("shape queries answer the same in both languages", "[scripting][math]") {
	const std::string luau = Answer(Language::Luau, R"(
		local V = Vector3.new
		local a, b, c, d = V(0, 0, 0), V(2, 0, 0), V(2, 2, 0), V(0, 2, 0)
		local out = {}
		local function add(...) for _, v in { ... } do table.insert(out, tostring(v)) end end

		local distance, wa, wb, wc = math.raycast.triangle(V(0.5, 0.5, 3), V(0, 0, -1), a, b, d)
		add(distance, wa, wb, wc)
		add(math.raycast.triangle(V(0.5, 0.5, 3), V(0, 0, -1), a, b, d, 2) == nil)
		add(math.raycast.triangle(V(0.5, 0.5, -3), V(0, 0, 1), a, b, d, nil, false) == nil)
		add(math.raycast.quad(V(0.5, 1, 4), V(0, 0, -2), a, b, c, d))
		local box, at, normal = math.raycast.box(V(0, 0, 10), V(0, 0, -1), CFrame.new(0, 0, 1), V(2, 2, 2))
		add(box, at.Z, normal.Z)
		box, at, normal = math.raycast.bounds(V(-4, 0, 0), V(2, 0, 0), V(-1, -1, -1), V(1, 1, 1))
		add(box, at.X, normal.X)
		box, at, normal = math.raycast.sphere(V(0, 8, 0), V(0, -4, 0), V(0, 0, 0), 2)
		add(box, at.Y, normal.Y)
		box, at = math.raycast.plane(V(0, 3, 0), V(0, -2, 0), V(0, 1, 0), V(0, 1, 0))
		add(box, at.Y)

		local p, w1, w2, w3, squared = math.triangles.closestTo(V(1, -1, 0), a, b, d)
		add(p.X, p.Y, w1, w2, w3, squared)
		add(math.triangles.barycentric(V(0.5, 0.5, 9), a, b, d))
		add(math.triangles.evaluate(a, b, d, 0.5, 0.25, 0.25).X, math.triangles.normal(a, b, d).Z, math.triangles.area(a, b, d))
		local q, u, v, far = math.quads.closestTo(V(1, 3, 0), a, b, c, d)
		add(q.Y, u, v, far, math.quads.evaluate(a, b, c, d, 0.5, 1).Y, math.quads.normal(a, b, c, d).Z, math.quads.area(a, b, c, d))
		local s, along = math.segments.closestTo(V(1.5, 4, 0), a, b)
		add(s.X, along)
		local m, n, ma, mb = math.segments.closestBetween(a, b, V(1, -1, 1), V(1, 1, 1))
		add(m.X, n.Z, ma, mb)
		add(math.boxes.closestTo(V(5, 0, 0), CFrame.new(), V(2, 2, 2)).X, math.boxes.contains(V(0, 0.5, 0), CFrame.new(), V(2, 2, 2)), math.boxes.distance(V(0, 4, 0), CFrame.new(), V(2, 2, 2)))
		local low, high = math.boxes.bounds(CFrame.new(1, 0, 0), V(2, 4, 2))
		add(low.X, high.Y)
		add(math.planes.closestTo(V(1, 5, 1), V(0, 2, 0), V(0, 1, 0)).Y, math.planes.distance(V(0, -1, 0), V(0, 2, 0), V(0, 1, 0)))
		workspace.Name = table.concat(out, " ")
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const V = Vector3.new;
		const a = V(0, 0, 0), b = V(2, 0, 0), c = V(2, 2, 0), d = V(0, 2, 0);
		const out = [];
		const add = (...values) => out.push(...values.map(String));

		add(...math.raycast.triangle(V(0.5, 0.5, 3), V(0, 0, -1), a, b, d));
		add(math.raycast.triangle(V(0.5, 0.5, 3), V(0, 0, -1), a, b, d, 2) === null);
		add(math.raycast.triangle(V(0.5, 0.5, -3), V(0, 0, 1), a, b, d, undefined, false) === null);
		add(...math.raycast.quad(V(0.5, 1, 4), V(0, 0, -2), a, b, c, d));
		let [hit, at, normal] = math.raycast.box(V(0, 0, 10), V(0, 0, -1), CFrame.new(0, 0, 1), V(2, 2, 2));
		add(hit, at.Z, normal.Z);
		[hit, at, normal] = math.raycast.bounds(V(-4, 0, 0), V(2, 0, 0), V(-1, -1, -1), V(1, 1, 1));
		add(hit, at.X, normal.X);
		[hit, at, normal] = math.raycast.sphere(V(0, 8, 0), V(0, -4, 0), V(0, 0, 0), 2);
		add(hit, at.Y, normal.Y);
		[hit, at] = math.raycast.plane(V(0, 3, 0), V(0, -2, 0), V(0, 1, 0), V(0, 1, 0));
		add(hit, at.Y);

		const [p, w1, w2, w3, squared] = math.triangles.closestTo(V(1, -1, 0), a, b, d);
		add(p.X, p.Y, w1, w2, w3, squared);
		add(...math.triangles.barycentric(V(0.5, 0.5, 9), a, b, d));
		add(math.triangles.evaluate(a, b, d, 0.5, 0.25, 0.25).X, math.triangles.normal(a, b, d).Z, math.triangles.area(a, b, d));
		const [q, u, v, far] = math.quads.closestTo(V(1, 3, 0), a, b, c, d);
		add(q.Y, u, v, far, math.quads.evaluate(a, b, c, d, 0.5, 1).Y, math.quads.normal(a, b, c, d).Z, math.quads.area(a, b, c, d));
		const [s, along] = math.segments.closestTo(V(1.5, 4, 0), a, b);
		add(s.X, along);
		const [m, n, ma, mb] = math.segments.closestBetween(a, b, V(1, -1, 1), V(1, 1, 1));
		add(m.X, n.Z, ma, mb);
		add(math.boxes.closestTo(V(5, 0, 0), CFrame.new(), V(2, 2, 2)).X, math.boxes.contains(V(0, 0.5, 0), CFrame.new(), V(2, 2, 2)), math.boxes.distance(V(0, 4, 0), CFrame.new(), V(2, 2, 2)));
		const [low, high] = math.boxes.bounds(CFrame.new(1, 0, 0), V(2, 4, 2));
		add(low.X, high.Y);
		add(math.planes.closestTo(V(1, 5, 1), V(0, 2, 0), V(0, 1, 0)).Y, math.planes.distance(V(0, -1, 0), V(0, 2, 0), V(0, 1, 0)));
		workspace.Name = out.join(" ");
	)");
	CHECK(
		luau == "3 0.5 0.25 0.25 true true 2 0.25 0.5 8 2 1 1.5 -1 -1 1.5 2 1 1 1 "
				"1 0 0.5 0.5 0 1 0.5 0.25 0.25 0.5 1 2 2 0.5 1 1 2 1 4 1.5 0.75 1 1 0.5 0.5 "
				"1 true 3 0 2 2 -3"
	);
	CHECK(javascript == luau);
}

TEST_CASE("meshes are built and queried as lists and as buffers alike", "[scripting][math]") {
	const std::string luau = Answer(Language::Luau, R"(
		local V, M = Vector3.new, math.mesh
		local function packed(points)
			local out = buffer.create(#points * 12)
			for i, p in points do
				buffer.writef32(out, i * 12 - 12, p.X) buffer.writef32(out, i * 12 - 8, p.Y) buffer.writef32(out, i * 12 - 4, p.Z)
			end
			return out
		end
		local path, loop = { V(0, 0, 0), V(0, 2, 0) }, { V(1, 0, 0), V(0, 0, -1), V(-1, 0, 0) }
		local tube = M.tube(path, 0.5, 6)
		local merged = M.merge(tube, M.cap(loop, 0.2))
		local split = M.subdivide(merged)
		local flat = M.tube(packed(path), 0.5, 6)
		local flatSplit = M.subdivide(M.merge(flat, M.cap(packed(loop), 0.2)))
		local welded = M.weld(M.mirror(M.lathe({ V(1, 0, 0), V(1, 1, 0) }, 8), "Y"))
		local band = M.stitch(loop, { V(1, 2, 0), V(0, 2, -1), V(-1, 2, 0) })

		local same = flatSplit.VertexCount == #split.Positions and flatSplit.IndexCount == #split.Indices
		for i, p in split.Positions do
			same = same and buffer.readf32(flatSplit.Positions, i * 12 - 12) == p.X
		end
		for i, index in split.Indices do same = same and buffer.readu32(flatSplit.Indices, i * 4 - 4) == index end
		local normals, flatNormals = M.normals(tube), M.normals(flat)
		same = same and #normals == 12 and buffer.len(flatNormals) == 144 and buffer.readf32(flatNormals, 0) == normals[1].X

		-- A tree, the buffers and the lists find the same triangle.
		local tree = M.buildTree(flat)
		local hits = {}
		for _, on in { tree, flat, tube } do
			local hit = math.raycast.nearest(on, V(0.1, 1, 5), V(0, 0, -1))
			local near = M.closestTo(on, V(0.1, 1, 5))
			table.insert(hits, `{hit.Triangle}:{hit.Distance}:{near.Triangle}:{near.Position.Z}:{#math.raycast.all(on, V(0.1, 1, 5), V(0, 0, -1))}`)
		end
		local agree = hits[1] == hits[2] and hits[2] == hits[3]
		local miss = math.raycast.nearest(tube, V(0, 1, 5), V(0, 0, 1)) == nil and M.closestTo(tube, V(0, 1, 5), 1) == nil
		local points = M.scatter(merged, 5, 1)

		local drawn = Instance.new("EditableMesh")
		local applied = drawn:SetGeometryFromMesh(split)
		workspace.Name = `{#tube.Positions} {#merged.Positions} {#welded.Positions} {#band.Indices} {same} {agree} {miss} {#points} {M.treeTriangleCount(tree)} {applied} {drawn.VertexCount}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const V = Vector3.new, M = math.mesh;
		const packed = (points) => new Float32Array(points.flatMap((p) => [p.X, p.Y, p.Z]));
		const path = [V(0, 0, 0), V(0, 2, 0)], loop = [V(1, 0, 0), V(0, 0, -1), V(-1, 0, 0)];
		const tube = M.tube(path, 0.5, 6);
		const merged = M.merge(tube, M.cap(loop, 0.2));
		const split = M.subdivide(merged);
		const flat = M.tube(packed(path), 0.5, 6);
		const flatSplit = M.subdivide(M.merge(flat, M.cap(packed(loop), 0.2)));
		const welded = M.weld(M.mirror(M.lathe([V(1, 0, 0), V(1, 1, 0)], 8), "Y"));
		const band = M.stitch(loop, [V(1, 2, 0), V(0, 2, -1), V(-1, 2, 0)]);

		let same = flatSplit.VertexCount === split.Positions.length && flatSplit.IndexCount === split.Indices.length;
		const positions = new Float32Array(flatSplit.Positions), indices = new Uint32Array(flatSplit.Indices);
		split.Positions.forEach((p, i) => { same = same && positions[i * 3] === p.X; });
		split.Indices.forEach((index, i) => { same = same && indices[i] === index; });
		const normals = M.normals(tube), flatNormals = new Float32Array(M.normals(flat));
		same = same && normals.length === 12 && flatNormals.length === 36 && flatNormals[0] === normals[0].X;

		const tree = M.buildTree(flat);
		const hits = [tree, flat, tube].map((on) => {
			const hit = math.raycast.nearest(on, V(0.1, 1, 5), V(0, 0, -1));
			const near = M.closestTo(on, V(0.1, 1, 5));
			return `${hit.Triangle}:${hit.Distance}:${near.Triangle}:${near.Position.Z}:${math.raycast.all(on, V(0.1, 1, 5), V(0, 0, -1)).length}`;
		});
		const agree = hits[0] === hits[1] && hits[1] === hits[2];
		const miss = math.raycast.nearest(tube, V(0, 1, 5), V(0, 0, 1)) === null && M.closestTo(tube, V(0, 1, 5), 1) === null;
		const points = M.scatter(merged, 5, 1);

		const drawn = Instance.new("EditableMesh");
		const applied = drawn.SetGeometryFromMesh(split);
		workspace.Name = `${tube.Positions.length} ${merged.Positions.length} ${welded.Positions.length} ${band.Indices.length} ${same} ${agree} ${miss} ${points.length} ${M.treeTriangleCount(tree)} ${applied} ${drawn.VertexCount}`;
	)");
	CHECK(luau == "12 16 24 18 true true true 5 12 true 46");
	CHECK(javascript == luau);
}

TEST_CASE("isBufferCompatible and validate judge the same layouts", "[scripting][math]") {
	const std::string luau = Answer(Language::Luau, R"(
		local M = math.mesh
		local positions, indices = buffer.create(96), buffer.create(12)
		buffer.writeu16(indices, 2, 1) buffer.writeu16(indices, 4, 2)
		-- Interleaved 32-byte vertices and 16-bit indices, read in place.
		local mesh = { Positions = positions, PositionStride = 32, Indices = indices, IndexType = "u16", IndexCount = 3 }
		local far = table.clone(mesh)
		far.VertexCount = 4
		local doubles = { Positions = positions, PositionType = "f64", Indices = indices, IndexCount = 3 }
		local lists = { Positions = { Vector3.new() }, Indices = { 0, 0, 1 } }
		local out = {}
		for _, case in { mesh, far, doubles, lists, { Positions = positions, Indices = indices, PositionType = "half" }, {}, 5 } :: { any } do
			table.insert(out, `{M.isBufferCompatible(case)}:{M.validate(case) == nil}`)
		end
		workspace.Name = table.concat(out, " ")
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const M = math.mesh;
		const positions = new ArrayBuffer(96), indices = new ArrayBuffer(12);
		new Uint16Array(indices).set([0, 1, 2]);
		const mesh = { Positions: positions, PositionStride: 32, Indices: indices, IndexType: "u16", IndexCount: 3 };
		const far = { ...mesh, VertexCount: 4 };
		const doubles = { Positions: positions, PositionType: "f64", Indices: indices, IndexCount: 3 };
		const lists = { Positions: [Vector3.new(0, 0, 0)], Indices: [0, 0, 1] };
		const cases = [mesh, far, doubles, lists, { Positions: positions, Indices: indices, PositionType: "half" }, {}, 5];
		workspace.Name = cases.map((each) => `${M.isBufferCompatible(each)}:${M.validate(each) === null}`).join(" ");
	)");
	// Read as u32, the packed u16 indices name no vertex: the layout fits and
	// the mesh is not whole.
	CHECK(luau == "true:true false:false true:false false:false false:false false:false false:false");
	CHECK(javascript == luau);
}

TEST_CASE("streams and smoothing write the caller's bytes", "[scripting][math]") {
	const std::string luau = Answer(Language::Luau, R"(
		local function f32(values) local b = buffer.create(#values * 4) for i, v in values do buffer.writef32(b, i * 4 - 4, v) end return b end
		local function u32(values) local b = buffer.create(#values * 4) for i, v in values do buffer.writeu32(b, i * 4 - 4, v) end return b end
		local function text(b) local out = {} for i = 0, buffer.len(b) // 4 - 1 do table.insert(out, buffer.readf32(b, i * 4)) end return table.concat(out, ",") end
		local out, x = f32({ 1, 2, 3 }), f32({ 10, 20, 30 })
		local ok = math.streams.axpy(out, 0.5, x, 3)
		local refused = math.streams.axpy(out, 1, x, 4)
		local picked, spread = f32({ 0, 0 }), f32({ 0, 0, 0 })
		math.streams.gather(picked, x, u32({ 2, 0 }), 1)
		math.streams.scatter(spread, picked, u32({ 1, 2 }), 1)
		math.streams.weightedAxpy(spread, f32({ 1, 2, 0 }), x, 3, 1)
		local bytes = buffer.create(3)
		math.streams.interleave(bytes, { Offset = 0, Stride = 1, Type = "u8" }, x, { Offset = 0, Stride = 4, Type = "f32" }, 1, 3, nil, nil, 2, 1)
		local positions = f32({ 0, 0, 0, 1, 1, 0, 2, 0, 0 })
		local smoothed = math.mesh.smoothInto(positions, positions, u32({ 0, 1, 3, 4 }), u32({ 1, 0, 2, 1 }), nil, 1, 0.5)
		workspace.Name = `{ok} {refused} {text(out)} {text(picked)} {text(spread)} {buffer.readu8(bytes, 2)} {smoothed} {buffer.readf32(positions, 16)}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const out = new Float32Array([1, 2, 3]), x = new Float32Array([10, 20, 30]);
		const ok = math.streams.axpy(out, 0.5, x, 3);
		const refused = math.streams.axpy(out.buffer, 1, x, 4);
		const picked = new Float32Array(2), spread = new Float32Array(3);
		math.streams.gather(picked, x, new Uint32Array([2, 0]), 1);
		math.streams.scatter(spread, picked, new Uint32Array([1, 2]), 1);
		math.streams.weightedAxpy(spread, new Float32Array([1, 2, 0]), x, 3, 1);
		const bytes = new Uint8Array(3);
		math.streams.interleave(bytes, { Offset: 0, Stride: 1, Type: "u8" }, x, { Offset: 0, Stride: 4, Type: "f32" }, 1, 3, null, null, 2, 1);
		const positions = new Float32Array([0, 0, 0, 1, 1, 0, 2, 0, 0]);
		const smoothed = math.mesh.smoothInto(positions, positions, new Uint32Array([0, 1, 3, 4]), new Uint32Array([1, 0, 2, 1]), null, 1, 0.5);
		workspace.Name = `${ok} ${refused} ${[...out]} ${[...picked]} ${[...spread]} ${bytes[2]} ${smoothed} ${positions[4]}`;
	)");
	CHECK(luau == "true false 6,12,18 30,10 10,70,10 60 true 0.5");
	CHECK(javascript == luau);
}

TEST_CASE("kinematics solve chains with the same answers", "[scripting][math]") {
	const std::string luau = Answer(Language::Luau, R"(
		local V, K = Vector3.new, math.kinematics
		local worlds = K.forward(CFrame.new(), { CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0) })
		local locals = K.toLocal(CFrame.new(), worlds)
		local leg = K.twoBone(V(0, 0, 0), V(0, -1, 0), V(0, -2, 0), V(0, -1, 1), V(0, 0, 5))
		local joints = { V(0, 0, 0), V(0, 1, 0), V(0, 2, 0) }
		local chain = K.fabrik(joints, V(1, 1, 0), { Iterations = 32 })
		local turned = K.ccd(CFrame.new(), { CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0) }, V(1, 1, 0), { Iterations = 64 })
		workspace.Name = `{worlds[3].Position.Y} {locals[3].Position.Y} {leg.Reached} {math.round(leg.Tip.Z * 100)} {#chain.Joints} {chain.Error < 0.01} {turned.Error < 0.05}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const V = Vector3.new, K = math.kinematics;
		const worlds = K.forward(CFrame.new(), [CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0)]);
		const locals = K.toLocal(CFrame.new(), worlds);
		const leg = K.twoBone(V(0, 0, 0), V(0, -1, 0), V(0, -2, 0), V(0, -1, 1), V(0, 0, 5));
		const joints = [V(0, 0, 0), V(0, 1, 0), V(0, 2, 0)];
		const chain = K.fabrik(joints, V(1, 1, 0), { Iterations: 32 });
		const turned = K.ccd(CFrame.new(), [CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0)], V(1, 1, 0), { Iterations: 64 });
		workspace.Name = `${worlds[2].Position.Y} ${locals[2].Position.Y} ${leg.Reached} ${Math.round(leg.Tip.Z * 100)} ${chain.Joints.length} ${chain.Error < 0.01} ${turned.Error < 0.05}`;
	)");
	CHECK(luau == "2 1 true 100 3 true true");
	CHECK(javascript == luau);
}

TEST_CASE("a wrong argument raises, naming what was expected", "[scripting][math]") {
	using enum Language;
	CHECK(Raises(Luau, "math.streams.gather({}, buffer.create(4), buffer.create(4), 1)"));
	CHECK(Raises(JavaScript, "math.streams.gather({}, new ArrayBuffer(4), new ArrayBuffer(4), 1);"));
	CHECK(Raises(Luau, "math.streams.axpy(buffer.create(4), 1, buffer.create(4), -1)"));
	CHECK(Raises(
		Luau, "math.raycast.nearest(buffer.create(16), Vector3.new(), Vector3.new(0, 0, 1))", "buildTree"
	));
	CHECK(Raises(
		JavaScript,
		"math.raycast.nearest(new ArrayBuffer(16), Vector3.new(0, 0, 0), Vector3.new(0, 0, 1));",
		"buildTree"
	));
	CHECK(Raises(Luau, "math.mesh.subdivide({ Positions = { Vector3.new() }, Indices = { 0, 1, 2 } })"));
	CHECK(Raises(
		Luau,
		"Instance.new('EditableMesh'):SetGeometryFromMesh({ Positions = { Vector3.new() }, Indices = { 0, 0, "
		"1 } })",
		"Indices"
	));
	CHECK(Raises(Luau, "math.raycast.plane(1, 2, 3, 4)"));
}

TEST_CASE("the groups sit beside Luau's own math and neither can be changed", "[scripting][math]") {
	CHECK(Answer(Language::Luau, R"(
			local changed = pcall(function() (math :: any).mesh.tube = nil end) or pcall(function() (math :: any).extra = 1 end)
			workspace.Name = `{math.floor(2.5)} {math.clamp(5, 0, 1)} {math.sqrt(16)} {changed}`
		)") == "2 1 4 false");
	CHECK(Answer(Language::JavaScript, R"(
			"use strict";
			let changed = true;
			try { math.mesh.tube = null; } catch { changed = math.mesh.tube === null; }
			workspace.Name = `${Math.floor(2.5)} ${changed}`;
		)") == "2 false");
}

TEST_CASE("a hostile layout is refused and leaves its buffers alone", "[scripting][math]") {
	// 2^53 times 2048 is 2^64, and an offset is a whole number up to 2^53.
	CHECK(Answer(Language::Luau, R"(
		local from, to, rows = buffer.create(16), buffer.create(16), buffer.create(4)
		buffer.writeu32(from, 0, 0xFFFFFFFF)
		buffer.writeu32(rows, 0, 2048)
		local near = { Offset = 0, Stride = 4, Type = "u32" }
		local far = { Offset = 0, Stride = 2 ^ 53, Type = "u32" }
		local read = math.streams.interleave(to, near, from, far, 1, 1, rows)
		local write = math.streams.interleave(to, far, from, near, 1, 2049)
		workspace.Name = `{read} {write} {buffer.readu32(to, 0)}`
	)") == "false false 0");
	CHECK(Answer(Language::JavaScript, R"(
		const near = { Offset: 0, Stride: 4, Type: "u32" }, far = { Offset: 0, Stride: 2 ** 53, Type: "u32" };
		const rows = new Uint32Array([2048]);
		workspace.Name = `${math.streams.interleave(new Uint32Array(4), near, new Uint32Array(4), far, 1, 1, rows)}`;
	)") == "false");

	// A getter that runs while the record is read takes the vertices away.
	CHECK(Answer(Language::JavaScript, R"(
		const positions = new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]), indices = new Uint32Array([0, 1, 2]);
		const mesh = {
			Positions: positions, Indices: indices,
			get VertexCount() { positions.buffer.transfer?.(); this.Positions = null; return 3; },
		};
		let said = "answered";
		try { math.mesh.normals(mesh); } catch (_) { said = "raised"; }
		workspace.Name = "survived " + (said === "answered" || said === "raised");
	)") == "survived true");

	const std::string ring = "local path = table.create(20000, Vector3.zero) ";
	CHECK(Raises(Language::Luau, ring + "math.mesh.tube(path, 1, 256)", "4194304"));
	CHECK(Raises(Language::Luau, ring + "math.mesh.lathe(path, 256)", "4194304"));
}
