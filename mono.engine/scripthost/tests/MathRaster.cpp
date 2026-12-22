// `math.raster` against the Luau loop it stands in for: the character
// creator plugin's skin detail rasteriser, here over a small two-tile mesh
// with capsules of every kind crossing it, must give the same bytes in plain
// and channel modes. A refusal writes nothing and answers nil, and JavaScript
// paints what Luau paints.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.math.raster")
TEST_DEPENDS("engine.core.math.raster")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("raster");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}

	// One blob holding the mesh streams (triangles at 0, corner vertices,
	// corner UVs, positions), hair values, capsules and the kind rows, as
	// Luau globals `blob`, `streams`, `values`, `capsules`, `count`, `kinds`.
	const char *MESH = R"(
		local CELL = 2
		-- A bent 4 x 3 grid of vertices; corners are vertices, two triangles a
		-- cell; the right half of the cells sit in tile 1.
		local vertices = {}
		for y = 0, 2 do
			for x = 0, 3 do
				table.insert(vertices, { x * 1.7, y * 1.3, math.sin(x + y) * 0.6 })
			end
		end
		local triangles, uvs = {}, {}
		for y = 0, 1 do
			for x = 0, 2 do
				local a, b, c, d = y * 4 + x, y * 4 + x + 1, (y + 1) * 4 + x, (y + 1) * 4 + x + 1
				for _, v in { a, b, c, b, d, c } do
					table.insert(triangles, #uvs)
					local vx, vy = v % 4, v // 4
					local tile = if x >= 2 then 1 else 0
					table.insert(uvs, { tile + math.min(vx, 3) / 3.2 * 0.9 + 0.03, vy / 2.1 + 0.02, v })
				end
			end
		end
		local corners = #uvs
		local blob = buffer.create(#triangles * 4 + corners * 4 + corners * 8 + #vertices * 12)
		local tri, corner, uv, pos = 0, #triangles * 4, #triangles * 4 + corners * 4, #triangles * 4 + corners * 12
		for i, c in triangles do buffer.writeu32(blob, tri + (i - 1) * 4, c) end
		for i, e in uvs do
			buffer.writeu32(blob, corner + (i - 1) * 4, e[3])
			buffer.writef32(blob, uv + (i - 1) * 8, e[1])
			buffer.writef32(blob, uv + (i - 1) * 8 + 4, e[2])
		end
		for i, v in vertices do
			for k = 1, 3 do buffer.writef32(blob, pos + (i - 1) * 12 + (k - 1) * 4, v[k]) end
		end
		streams = { Triangles = tri, TriangleCount = #triangles // 3, CornerVertex = corner, CornerUV = uv, Positions = pos }
		values = buffer.create(#vertices * 4)
		for v = 0, #vertices - 1 do buffer.writef32(values, v * 4, if v % 3 == 0 then 0 else (v % 5) / 5) end
		local list = {
			{ 0.2, 0.1, 0.0, 4.5, 2.4, 0.3, 0.9, 0.8, 1 },
			{ 3.0, 0.5, 0.2, 3.1, 0.6, 0.1, 0.7, 1.0, 2 },
			{ 1.0, 1.9, 0.4, 1.0, 1.9, 0.4, 0.5, 0.6, 3 },
			{ 4.4, 2.6, -0.2, 0.3, 2.5, 0.5, 1.4, 0.35, 2 },
			{ 2.2, 1.2, 0.0, 2.6, 1.4, 0.2, 0.25, 1.0, 0 },
		}
		count = #list
		capsules = buffer.create(count * 36)
		for i, f in list do for k = 1, 9 do buffer.writef32(capsules, ((i - 1) * 9 + k - 1) * 4, f[k]) end end
		local KINDS = { [0] = { 0, 0.2, -0.4 }, { 0, 0, 1 }, { -0.45, -0.1, -0.35 }, { 0.4, 0.75, 0 } }
		kinds = buffer.create(4 * 24)
		for id = 0, 3 do for k = 1, 3 do buffer.writef64(kinds, id * 24 + (k - 1) * 8, KINDS[id][k]) end end

		-- The plugin's loop (render/SkinDetail.luau `rasterise`), on these streams.
		function luau(pixels, width, height, tile, channels)
			local touched = false
			local cells = {}
			local function key(ix, iy, iz) return (ix + 512) + (iy + 512) * 1024 + (iz + 512) * 1048576 end
			for i = 0, count - 1 do
				local at = i * 36
				local r = buffer.readf32(capsules, at + 24)
				local lx = math.min(buffer.readf32(capsules, at), buffer.readf32(capsules, at + 12)) - r
				local ly = math.min(buffer.readf32(capsules, at + 4), buffer.readf32(capsules, at + 16)) - r
				local lz = math.min(buffer.readf32(capsules, at + 8), buffer.readf32(capsules, at + 20)) - r
				local hx = math.max(buffer.readf32(capsules, at), buffer.readf32(capsules, at + 12)) + r
				local hy = math.max(buffer.readf32(capsules, at + 4), buffer.readf32(capsules, at + 16)) + r
				local hz = math.max(buffer.readf32(capsules, at + 8), buffer.readf32(capsules, at + 20)) + r
				for ix = math.floor(lx / CELL), math.floor(hx / CELL) do
					for iy = math.floor(ly / CELL), math.floor(hy / CELL) do
						for iz = math.floor(lz / CELL), math.floor(hz / CELL) do
							local k = key(ix, iy, iz)
							cells[k] = cells[k] or {}
							table.insert(cells[k], i)
						end
					end
				end
			end
			local px, py, pz, pu, pv, ph = {}, {}, {}, {}, {}, {}
			for t = 0, streams.TriangleCount - 1 do
				local first = buffer.readu32(blob, streams.Triangles + t * 12)
				if math.floor(buffer.readf32(blob, streams.CornerUV + first * 8)) ~= tile then continue end
				for c = 1, 3 do
					local r = buffer.readu32(blob, streams.Triangles + t * 12 + (c - 1) * 4)
					local v = buffer.readu32(blob, streams.CornerVertex + r * 4)
					px[c] = buffer.readf32(blob, streams.Positions + v * 12)
					py[c] = buffer.readf32(blob, streams.Positions + v * 12 + 4)
					pz[c] = buffer.readf32(blob, streams.Positions + v * 12 + 8)
					local u, w = buffer.readf32(blob, streams.CornerUV + r * 8) - tile, buffer.readf32(blob, streams.CornerUV + r * 8 + 4)
					pu[c], pv[c] = u * width - 0.5, w * height - 0.5
					ph[c] = buffer.readf32(values, v * 4)
				end
				local near = nil
				local lx, ly, lz = math.min(px[1], px[2], px[3]), math.min(py[1], py[2], py[3]), math.min(pz[1], pz[2], pz[3])
				local hx, hy, hz = math.max(px[1], px[2], px[3]), math.max(py[1], py[2], py[3]), math.max(pz[1], pz[2], pz[3])
				for ix = math.floor(lx / CELL), math.floor(hx / CELL) do
					for iy = math.floor(ly / CELL), math.floor(hy / CELL) do
						for iz = math.floor(lz / CELL), math.floor(hz / CELL) do
							local list = cells[key(ix, iy, iz)]
							if list then
								near = near or {}
								for _, f in list do
									if not table.find(near, f) then table.insert(near, f) end
								end
							end
						end
					end
				end
				local hairless = ph[1] == 0 and ph[2] == 0 and ph[3] == 0
				if channels and near == nil then continue end
				if near ~= nil or not hairless then
					local x0 = math.max(math.floor(math.min(pu[1], pu[2], pu[3])), 0)
					local x1 = math.min(math.ceil(math.max(pu[1], pu[2], pu[3])), width - 1)
					local y0 = math.max(math.floor(math.min(pv[1], pv[2], pv[3])), 0)
					local y1 = math.min(math.ceil(math.max(pv[1], pv[2], pv[3])), height - 1)
					local area = (pu[2] - pu[1]) * (pv[3] - pv[1]) - (pu[3] - pu[1]) * (pv[2] - pv[1])
					if math.abs(area) > 1e-12 then
						for y = y0, y1 do
							for x = x0, x1 do
								local w1 = ((pu[2] - x) * (pv[3] - y) - (pu[3] - x) * (pv[2] - y)) / area
								local w2 = ((pu[3] - x) * (pv[1] - y) - (pu[1] - x) * (pv[3] - y)) / area
								local w3 = 1 - w1 - w2
								if w1 >= -0.02 and w2 >= -0.02 and w3 >= -0.02 then
									local at = (y * width + x) * 4
									local h, pig, tint = 0, 0, 0
									if near then
										local qx = px[1] * w1 + px[2] * w2 + px[3] * w3
										local qy = py[1] * w1 + py[2] * w2 + py[3] * w3
										local qz = pz[1] * w1 + pz[2] * w2 + pz[3] * w3
										for _, f in near do
											local fa = f * 36
											local ax, ay, az = buffer.readf32(capsules, fa), buffer.readf32(capsules, fa + 4), buffer.readf32(capsules, fa + 8)
											local sx, sy, sz = buffer.readf32(capsules, fa + 12) - ax, buffer.readf32(capsules, fa + 16) - ay, buffer.readf32(capsules, fa + 20) - az
											local ll = sx * sx + sy * sy + sz * sz
											local s = if ll > 0 then math.clamp(((qx - ax) * sx + (qy - ay) * sy + (qz - az) * sz) / ll, 0, 1) else 0
											local dx, dy, dz = qx - ax - sx * s, qy - ay - sy * s, qz - az - sz * s
											local radius = buffer.readf32(capsules, fa + 24)
											local d2 = dx * dx + dy * dy + dz * dz
											if d2 < radius * radius then
												local k = 1 - math.sqrt(d2) / radius
												k = k * k * (3 - 2 * k) * buffer.readf32(capsules, fa + 28)
												local id = buffer.readf32(capsules, fa + 32)
												if channels then
													local channel = at + id
													local value = math.clamp(math.floor(255 * k + 0.5), 0, 255)
													if value > buffer.readu8(pixels, channel) then
														buffer.writeu8(pixels, channel, value)
														touched = true
													end
												else
													local kh, kp, kt = buffer.readf64(kinds, id * 24), buffer.readf64(kinds, id * 24 + 8), buffer.readf64(kinds, id * 24 + 16)
													h = if kh < 0 then math.min(h, kh * k) else math.max(h, kh * k)
													pig = math.max(pig, kp * k)
													tint = if math.abs(kt * k) > math.abs(tint) then kt * k else tint
												end
											end
										end
									end
									if not channels then
										touched = true
										buffer.writeu8(pixels, at, math.clamp(math.floor(128 + 127 * h + 0.5), 0, 255))
										buffer.writeu8(pixels, at + 1, math.clamp(math.floor(255 * pig + 0.5), 0, 255))
										buffer.writeu8(pixels, at + 2, math.clamp(math.floor(128 + 127 * tint + 0.5), 0, 255))
										buffer.writeu8(pixels, at + 3, math.clamp(math.floor(255 * (ph[1] * w1 + ph[2] * w2 + ph[3] * w3) + 0.5), 0, 255))
									end
								end
							end
						end
					end
				end
			end
			return touched
		end
	)";
}

TEST_CASE("capsules paints the bytes the Luau rasteriser paints", "[scripting][math]") {
	const std::string answer = Answer(Language::Luau, std::string(MESH) + R"(
		local results = {}
		for _, tile in { 0, 1 } do
			for _, channels in { false, true } do
				local size = 37
				local a, b = buffer.create(size * size * 4), buffer.create(size * size * 4)
				local fill = if channels then 0 else 0x00800080
				for i = 0, size * size - 1 do buffer.writeu32(a, i * 4, fill); buffer.writeu32(b, i * 4, fill) end
				local touched = luau(a, size, size, tile, channels)
				local native = math.raster.capsules(b, size, size, tile, blob, streams, values, capsules, count, kinds, CELL, channels)
				table.insert(results, `{touched == native and buffer.tostring(a) == buffer.tostring(b)}`)
			end
		end
		-- A capsule naming a kind with no row is refused and paints nothing.
		buffer.writef32(capsules, 8 * 4, 9)
		local pixels = buffer.create(16 * 16 * 4)
		local refused = math.raster.capsules(pixels, 16, 16, 0, blob, streams, values, capsules, count, kinds, CELL, false) == nil
		table.insert(results, `{refused and buffer.tostring(pixels) == string.rep("\0", 16 * 16 * 4)}`)
		workspace.Name = table.concat(results, " ")
	)");
	CHECK(answer == "true true true true true");
}

TEST_CASE("JavaScript paints the bytes Luau paints", "[scripting][math]") {
	// One capsule over one triangle, both languages.
	const std::string luau = Answer(Language::Luau, R"(
		local mesh = buffer.create(12 + 12 + 24 + 36)
		for i = 0, 2 do buffer.writeu32(mesh, i * 4, i); buffer.writeu32(mesh, 12 + i * 4, i) end
		local uv = { 0.1, 0.1, 0.9, 0.1, 0.1, 0.9 }
		for i, v in uv do buffer.writef32(mesh, 24 + (i - 1) * 4, v) end
		local p = { 0, 0, 0, 4, 0, 0, 0, 4, 0 }
		for i, v in p do buffer.writef32(mesh, 48 + (i - 1) * 4, v) end
		local caps = buffer.create(36)
		for i, v in { 0, 0, 0, 2, 2, 0, 1.5, 1, 0 } do buffer.writef32(caps, (i - 1) * 4, v) end
		local kinds = buffer.create(24)
		buffer.writef64(kinds, 0, 0.5)
		local pixels = buffer.create(8 * 8 * 4)
		math.raster.capsules(pixels, 8, 8, 0, mesh, { Triangles = 0, TriangleCount = 1, CornerVertex = 12, CornerUV = 24, Positions = 48 }, buffer.create(12), caps, 1, kinds, 2, false)
		local sum = 0
		for i = 0, 8 * 8 * 4 - 1 do sum += buffer.readu8(pixels, i) * (i % 7 + 1) end
		workspace.Name = `{sum}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const mesh = new ArrayBuffer(84);
		new Uint32Array(mesh, 0, 6).set([0, 1, 2, 0, 1, 2]);
		new Float32Array(mesh, 24, 6).set([0.1, 0.1, 0.9, 0.1, 0.1, 0.9]);
		new Float32Array(mesh, 48, 9).set([0, 0, 0, 4, 0, 0, 0, 4, 0]);
		const caps = new Float32Array([0, 0, 0, 2, 2, 0, 1.5, 1, 0]);
		const kinds = new Float64Array([0.5, 0, 0]);
		const pixels = new Uint8Array(8 * 8 * 4);
		math.raster.capsules(pixels, 8, 8, 0, mesh, { Triangles: 0, TriangleCount: 1, CornerVertex: 12, CornerUV: 24, Positions: 48 }, new Float32Array(3), caps, 1, kinds, 2, false);
		let sum = 0;
		for (let i = 0; i < pixels.length; i++) sum += pixels[i] * (i % 7 + 1);
		workspace.Name = `${sum}`;
	)");
	CHECK(luau != "0");
	CHECK(javascript == luau);
}
