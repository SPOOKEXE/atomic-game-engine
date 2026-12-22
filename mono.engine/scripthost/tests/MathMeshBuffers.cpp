// The `Into` functions of `math.mesh`, and `math.triangles.nearest` and
// `facing`, against the Luau geometry nodes they stand in for: the
// character creator plugin's tube, lathe, cap, stitch, mirror, merge and
// subdivide, with its ring, bands, resample, centre and loop-normal helpers
// copied as they are, must give the same doubles and indices bit for bit.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.math.mesh")
TEST_DEPENDS("engine.core.math.meshbuffers")

TEST_CASE("each Into function matches its Luau node exactly", "[scripting][math]") {
	engine::scene::EnsureClassTree();
	engine::scene::RegisterSceneComponents();
	engine::ecs::Store store("mesh");
	const auto runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau);
	REQUIRE(runtime != nullptr);
	const bool ran = runtime->Run(R"LUAU(
		local function same(b, values) if buffer.len(b) ~= #values * 8 then return false end for i, v in values do if buffer.readf64(b, (i - 1) * 8) ~= v then return false end end return true end
		local function sameIdx(b, values) if buffer.len(b) ~= #values * 4 then return false end for i, v in values do if buffer.readu32(b, (i - 1) * 4) ~= v then return false end end return true end
		local function pts(list) local b = buffer.create(#list * 24) for i, p in list do for k = 1, 3 do buffer.writef64(b, (i - 1) * 24 + (k - 1) * 8, p[k]) end end return b end
		local function nums(list) local b = buffer.create(#list * 8) for i, v in list do buffer.writef64(b, (i - 1) * 8, v) end return b end
		local function idx(list) local b = buffer.create(#list * 4) for i, v in list do buffer.writeu32(b, (i - 1) * 4, v) end return b end
local function centre(points)
	local x, y, z = 0, 0, 0
	for _, p in points do
		x, y, z = x + p[1], y + p[2], z + p[3]
	end
	return x / #points, y / #points, z / #points
end

local function loopNormal(points)
	local nx, ny, nz = 0, 0, 0
	for i = 1, #points do
		local a, b = points[i], points[i % #points + 1]
		nx += (a[2] - b[2]) * (a[3] + b[3])
		ny += (a[3] - b[3]) * (a[1] + b[1])
		nz += (a[1] - b[1]) * (a[2] + b[2])
	end
	local l = math.sqrt(nx * nx + ny * ny + nz * nz)
	if l < 1e-9 then
		return 0, 0, 1
	end
	return nx / l, ny / l, nz / l
end

local function resample(points, count)
	local lengths, total = {}, 0
	for i = 1, #points do
		local a, b = points[i], points[i % #points + 1]
		lengths[i] = math.sqrt((b[1] - a[1]) ^ 2 + (b[2] - a[2]) ^ 2 + (b[3] - a[3]) ^ 2)
		total += lengths[i]
	end
	local out = {}
	local seg, along = 1, 0
	for k = 0, count - 1 do
		local target = total * k / count
		while seg < #points and along + lengths[seg] < target do
			along += lengths[seg]
			seg += 1
		end
		local a, b = points[seg], points[seg % #points + 1]
		local t = if lengths[seg] > 0 then (target - along) / lengths[seg] else 0
		table.insert(out, { a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t, a[3] + (b[3] - a[3]) * t })
	end
	return out
end

local function ring(p, t, radius, sides, out)
	local tx, ty, tz = t[1], t[2], t[3]
	local ux, uy, uz = 0, 1, 0
	if math.abs(ty) > 0.9 then
		ux, uy, uz = 1, 0, 0
	end
	local d = ux * tx + uy * ty + uz * tz
	ux, uy, uz = ux - tx * d, uy - ty * d, uz - tz * d
	local l = math.sqrt(ux * ux + uy * uy + uz * uz)
	ux, uy, uz = ux / l, uy / l, uz / l
	local vx, vy, vz = ty * uz - tz * uy, tz * ux - tx * uz, tx * uy - ty * ux
	for k = 0, sides - 1 do
		local a = k / sides * 2 * math.pi
		local c, s = math.cos(a) * radius, math.sin(a) * radius
		table.move({ p[1] + ux * c + vx * s, p[2] + uy * c + vy * s, p[3] + uz * c + vz * s }, 1, 3, #out + 1, out)
	end
end

local function bands(rings, sides, closed, out)
	for r = 0, (if closed then rings else rings - 1) - 1 do
		local next_ = (r + 1) % rings
		for k = 0, sides - 1 do
			local a, b = r * sides + k, r * sides + (k + 1) % sides
			local c, d = next_ * sides + k, next_ * sides + (k + 1) % sides
			table.move({ a, c, b, b, c, d }, 1, 6, #out + 1, out)
		end
	end
end

		local results = {}
		local path = { { 0, 0, 0 }, { 0.3, 1.1, 0.2 }, { -0.2, 2.3, 0.7 }, { 0.5, 3.1, 0.4 } }
		for _, closed in { false, true } do
			local out, ind = {}, {}
			for i, p in path do
				local a, b = path[math.max(i - 1, 1)], path[math.min(i + 1, #path)]
				if closed then a, b = path[(i - 2) % #path + 1], path[i % #path + 1] end
				local tx, ty, tz = b[1] - a[1], b[2] - a[2], b[3] - a[3]
				local l = math.sqrt(tx * tx + ty * ty + tz * tz)
				if l < 1e-9 then tx, ty, tz, l = 0, 1, 0, 1 end
				local f = (i - 1) / math.max(#path - 1, 1)
				ring(p, { tx / l, ty / l, tz / l }, 0.4 * (1 + (1.7 - 1) * f), 7, out)
			end
			bands(#path, 7, closed, ind)
			local pb, ib = buffer.create(#path * 7 * 24), buffer.create(#ind * 4)
			math.mesh.tubeInto(pb, pts(path), #path, 0.4, 1.7, 7, closed)
			math.mesh.bandsInto(ib, #path, 7, closed)
			table.insert(results, same(pb, out) and sameIdx(ib, ind))
		end

		do
			local pr, o, out = { 1, 0, 1.3, 0.7, 0.4, 2.2 }, { 0.5, -1, 2 }, {}
			for r = 0, 2 do
				local radius, h = pr[r * 2 + 1], pr[r * 2 + 2]
				for k = 0, 8 do
					local a = k / 9 * 2 * math.pi
					table.move({ o[1] + math.cos(a) * radius, o[2] + h, o[3] + math.sin(a) * radius }, 1, 3, #out + 1, out)
				end
			end
			local pb = buffer.create(27 * 24)
			math.mesh.latheInto(pb, nums(pr), 3, 9, o[1], o[2], o[3])
			table.insert(results, same(pb, out))
		end

		local loop = { { 1, 0, 0.1 }, { 0.2, 0.1, 1.1 }, { -0.9, -0.1, 0.3 }, { -0.3, 0, -1 }, { 0.8, 0.2, -0.7 } }
		for _, flip in { false, true } do
			local n, rings, height = #loop, 3, 0.8
			local cx, cy, cz = centre(loop)
			local nx, ny, nz = loopNormal(loop)
			if flip then nx, ny, nz = -nx, -ny, -nz end
			local out, ind = {}, {}
			for r = 0, rings - 1 do
				local s = 1 - r / rings
				local lift = height * math.sqrt(math.max(0, 1 - s * s))
				for _, p in loop do table.move({ cx + (p[1] - cx) * s + nx * lift, cy + (p[2] - cy) * s + ny * lift, cz + (p[3] - cz) * s + nz * lift }, 1, 3, #out + 1, out) end
			end
			local tip = rings * n
			table.move({ cx + nx * height, cy + ny * height, cz + nz * height }, 1, 3, #out + 1, out)
			for r = 0, rings - 2 do
				for i = 0, n - 1 do
					local a, b = r * n + i, r * n + (i + 1) % n
					local c, d = a + n, b + n
					table.move(if flip then { a, c, b, b, c, d } else { a, b, c, b, d, c }, 1, 6, #ind + 1, ind)
				end
			end
			for i = 0, n - 1 do
				local a, b = (rings - 1) * n + i, (rings - 1) * n + (i + 1) % n
				table.move(if flip then { a, tip, b } else { a, b, tip }, 1, 3, #ind + 1, ind)
			end
			local pb, ib = buffer.create((rings * n + 1) * 24), buffer.create(#ind * 4)
			math.mesh.capInto(pb, ib, pts(loop), n, height, rings, flip)
			table.insert(results, same(pb, out) and sameIdx(ib, ind))
		end

		do
			local b = { { 2, 1, 0 }, { 0, 1.2, 2 }, { -2, 0.9, 0 }, { 0, 1, -2.1 } }
			local count = 11
			local ra, rb = resample(loop, count), resample(b, count)
			local best, shift = math.huge, 0
			for k = 1, count do
				local d = (ra[1][1] - rb[k][1]) ^ 2 + (ra[1][2] - rb[k][2]) ^ 2 + (ra[1][3] - rb[k][3]) ^ 2
				if d < best then best, shift = d, k - 1 end
			end
			local out = {}
			for _, p in ra do table.move(p, 1, 3, #out + 1, out) end
			for k = 0, count - 1 do table.move(rb[(k + shift) % count + 1], 1, 3, #out + 1, out) end
			local pb = buffer.create(count * 48)
			math.mesh.stitchInto(pb, pts(loop), #loop, pts(b), #b, count)
			table.insert(results, same(pb, out))
		end

		local gp, gi = { 0, 0, 0, 1, 0.3, 0, 0.2, 1.1, 0.4, 1.3, 1.2, -0.2 }, { 0, 1, 2, 1, 3, 2 }
		do
			local out, ind = table.clone(gp), table.clone(gi)
			for i = 0, 3 do table.move({ -gp[i * 3 + 1], gp[i * 3 + 2], gp[i * 3 + 3] }, 1, 3, #out + 1, out) end
			for t = 0, 1 do table.move({ gi[t * 3 + 1] + 4, gi[t * 3 + 3] + 4, gi[t * 3 + 2] + 4 }, 1, 3, #ind + 1, ind) end
			local pb, ib = buffer.create(8 * 24), buffer.create(12 * 4)
			math.mesh.mirrorInto(pb, ib, nums(gp), 4, idx(gi), 6)
			table.insert(results, same(pb, out) and sameIdx(ib, ind))
			local mp, mi = buffer.create(8 * 24), buffer.create(12 * 4)
			math.mesh.mergeInto(mp, mi, nums(gp), 4, idx(gi), 6, nums(gp), 4, idx(gi), 6)
			local merged = table.clone(gi)
			for _, v in gi do table.insert(merged, v + 4) end
			local both = table.clone(gp)
			table.move(gp, 1, #gp, #both + 1, both)
			table.insert(results, same(mp, both) and sameIdx(mi, merged))
		end

		do
			local g = { positions = table.clone(gp), indices = table.clone(gi) }
			local midpoints = {}
			local function mid(a, b)
				local key = if a < b then a .. "," .. b else b .. "," .. a
				if midpoints[key] then return midpoints[key] end
				local p = g.positions
				local i = #p // 3
				table.move({ (p[a * 3 + 1] + p[b * 3 + 1]) / 2, (p[a * 3 + 2] + p[b * 3 + 2]) / 2, (p[a * 3 + 3] + p[b * 3 + 3]) / 2 }, 1, 3, #p + 1, p)
				midpoints[key] = i
				return i
			end
			local ind = {}
			for t = 0, #g.indices // 3 - 1 do
				local a, b, c = g.indices[t * 3 + 1], g.indices[t * 3 + 2], g.indices[t * 3 + 3]
				local ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
				table.move({ a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca }, 1, 12, #ind + 1, ind)
			end
			local pb, ib = buffer.create((4 + 6) * 24), buffer.create(2 * 48)
			local count = math.mesh.subdivideInto(pb, ib, nums(gp), 4, idx(gi), 6)
			local trimmed = buffer.create(count * 24)
			buffer.copy(trimmed, 0, pb, 0, count * 24)
			table.insert(results, same(trimmed, g.positions) and sameIdx(ib, ind))
		end

		local text = {}
		for _, r in results do table.insert(text, tostring(r)) end
		workspace.Name = table.concat(text, " ")
)LUAU");
	INFO(runtime->LastError());
	REQUIRE(ran);
	CHECK(
		std::string(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text()) ==
		"true true true true true true true true true"
	);
}

// `math.triangles.nearest` and `facing` against the plugin's
// `RestSurface.project` and `RestSurface.facing`, copied as they are, on a
// bumpy grid split into two groups.
TEST_CASE("facing and nearest match RestSurface's Luau exactly", "[scripting][math]") {
	engine::scene::EnsureClassTree();
	engine::scene::RegisterSceneComponents();
	engine::ecs::Store store("restsurface");
	const auto runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau);
	REQUIRE(runtime != nullptr);
	const bool ran = runtime->Run(R"LUAU(
		local FACING = 0.15
		-- A 9 x 9 grid with a bump; vertices left of x = 4 are group 1, the rest group 2.
		local n, positions, groups, values = 81, {}, {}, {}
		for y = 0, 8 do
			for x = 0, 8 do
				table.insert(positions, { x * 1.1, math.sin(x * 0.7) * math.cos(y * 0.5) * 1.3, y * 0.9 })
				table.insert(groups, if x < 4 then 1 else 2)
				table.insert(values, (x * 7 + y * 3) % 11 / 10)
			end
		end
		local tris = {}
		for y = 0, 7 do
			for x = 0, 7 do
				local a = y * 9 + x
				table.insert(tris, { a, a + 9, a + 1 })
				table.insert(tris, { a + 1, a + 9, a + 10 })
			end
		end
		local mesh = buffer.create(n * 12 + #tris * 12 + n)
		for i, p in positions do for k = 1, 3 do buffer.writef32(mesh, (i - 1) * 12 + (k - 1) * 4, p[k]) end end
		for i, t in tris do for k = 1, 3 do buffer.writeu32(mesh, n * 12 + (i - 1) * 12 + (k - 1) * 4, t[k]) end end
		for i, g in groups do buffer.writeu8(mesh, n * 12 + #tris * 12 + i - 1, g) end
		local function rest(v) return buffer.readf32(mesh, v * 12), buffer.readf32(mesh, v * 12 + 4), buffer.readf32(mesh, v * 12 + 8) end
		local fats = buffer.create(n * 8)
		for i, v in values do buffer.writef64(fats, (i - 1) * 8, v) end

		local function closestOnTriangle(x, y, z, t)
			local ax, ay, az = t[1], t[2], t[3]
			local ux, uy, uz = t[4] - ax, t[5] - ay, t[6] - az
			local vx, vy, vz = t[7] - ax, t[8] - ay, t[9] - az
			local px, py, pz = x - ax, y - ay, z - az
			local uu, uv, vv = ux * ux + uy * uy + uz * uz, ux * vx + uy * vy + uz * vz, vx * vx + vy * vy + vz * vz
			local pu, pv = px * ux + py * uy + pz * uz, px * vx + py * vy + pz * vz
			local det = uu * vv - uv * uv
			if det > 1e-12 then
				local a, b = (vv * pu - uv * pv) / det, (uu * pv - uv * pu) / det
				if a >= 0 and b >= 0 and a + b <= 1 then
					return ax + ux * a + vx * b, ay + uy * a + vy * b, az + uz * a + vz * b
				end
			end
			local bestX, bestY, bestZ, best = ax, ay, az, math.huge
			for e = 0, 2 do
				local i, j = e * 3, ((e + 1) % 3) * 3
				local ex, ey, ez = t[j + 1] - t[i + 1], t[j + 2] - t[i + 2], t[j + 3] - t[i + 3]
				local ll = ex * ex + ey * ey + ez * ez
				local s = if ll > 0 then math.clamp(((x - t[i + 1]) * ex + (y - t[i + 2]) * ey + (z - t[i + 3]) * ez) / ll, 0, 1) else 0
				local qx, qy, qz = t[i + 1] + ex * s, t[i + 2] + ey * s, t[i + 3] + ez * s
				local d = (x - qx) ^ 2 + (y - qy) ^ 2 + (z - qz) ^ 2
				if d < best then
					bestX, bestY, bestZ, best = qx, qy, qz, d
				end
			end
			return bestX, bestY, bestZ
		end
		local function facing(ids, ox, oy, oz)
			local list = {}
			for _, tri in tris do
				local a, b, c = tri[1], tri[2], tri[3]
				if ids[groups[a + 1]] then
					local ax, ay, az = rest(a)
					local bx, by, bz = rest(b)
					local cx, cy, cz = rest(c)
					local nx = (by - ay) * (cz - az) - (bz - az) * (cy - ay)
					local ny = (bz - az) * (cx - ax) - (bx - ax) * (cz - az)
					local nz = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
					local l = math.sqrt(nx * nx + ny * ny + nz * nz)
					if l > 0 and (nx * ox + ny * oy + nz * oz) / l > FACING then
						table.insert(list, { ax, ay, az, bx, by, bz, cx, cy, cz, values[a + 1], l / 2 })
					end
				end
			end
			return list
		end
		local function project(triangles, x, y, z)
			local bx, by, bz, fat, best = x, y, z, 0, math.huge
			for _, t in triangles do
				local corner = math.sqrt((t[1] - x) ^ 2 + (t[2] - y) ^ 2 + (t[3] - z) ^ 2) - 4
				if corner < 0 or corner * corner < best then
					local qx, qy, qz = closestOnTriangle(x, y, z, t)
					local d = (qx - x) ^ 2 + (qy - y) ^ 2 + (qz - z) ^ 2
					if d < best then
						bx, by, bz, fat, best = qx, qy, qz, t[10], d
					end
				end
			end
			return bx, by, bz, fat
		end

		local results = {}
		local streams = { Positions = 0, Triangles = n * 12, TriangleCount = #tris, Groups = n * 12 + #tris * 12 }
		for _, case in { { { [1] = true }, 0, 1, 0.2 }, { { [2] = true }, 0.3, 1, -0.4 }, { { [1] = true, [2] = true }, 0.9, 1, 0.3 } } do
			local list = facing(case[1], case[2], case[3], case[4])
			local selected = buffer.create(256)
			for id in case[1] do buffer.writeu8(selected, id, 1) end
			local kept = math.triangles.facing(mesh, streams, selected, fats, case[2], case[3], case[4], FACING)
			local same = kept ~= nil and buffer.len(kept) == #list * 88
			if same then
				for i, t in list do for k = 1, 11 do same = same and buffer.readf64(kept, ((i - 1) * 11 + k - 1) * 8) == t[k] end end
			end
			-- Points above, below and beside the surface.
			if same and #list > 0 then
				for _, p in { { 2, 3, 2 }, { 7.4, -2, 5.1 }, { -3, 0.4, 9.9 }, { 4.4, 0.1, 3.3 } } do
					local ax, ay, az, af = project(list, p[1], p[2], p[3])
					local bx, by, bz, bf = math.triangles.nearest(kept, #list, 11, p[1], p[2], p[3], 4)
					same = same and ax == bx and ay == by and az == bz and af == bf
				end
			end
			table.insert(results, `{same}:{#list}`)
		end
		workspace.Name = table.concat(results, " ")
	)LUAU");
	INFO(runtime->LastError());
	REQUIRE(ran);
	const std::string answer(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text());
	INFO(answer);
	CHECK(answer.find("false") == std::string::npos);
	CHECK(answer.find(":0") == std::string::npos);
}
