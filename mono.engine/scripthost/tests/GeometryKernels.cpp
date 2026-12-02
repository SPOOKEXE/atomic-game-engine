// `GeometryKernels` against the Luau geometry nodes they stand in for: the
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

TEST_SUITE_ID("engine.scripthost.geometrykernels")

TEST_CASE("each geometry kernel matches its Luau node exactly", "[scripting][geometrykernels]") {
	engine::scene::EnsureClassTree();
	engine::scene::RegisterSceneComponents();
	engine::ecs::Store store("geometrykernels");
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
			GeometryKernels.Tube(pb, pts(path), #path, 0.4, 1.7, 7, closed)
			GeometryKernels.Bands(ib, #path, 7, closed)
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
			GeometryKernels.Lathe(pb, nums(pr), 3, 9, o[1], o[2], o[3])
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
			GeometryKernels.Cap(pb, ib, pts(loop), n, height, rings, flip)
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
			GeometryKernels.Stitch(pb, pts(loop), #loop, pts(b), #b, count)
			table.insert(results, same(pb, out))
		end

		local gp, gi = { 0, 0, 0, 1, 0.3, 0, 0.2, 1.1, 0.4, 1.3, 1.2, -0.2 }, { 0, 1, 2, 1, 3, 2 }
		do
			local out, ind = table.clone(gp), table.clone(gi)
			for i = 0, 3 do table.move({ -gp[i * 3 + 1], gp[i * 3 + 2], gp[i * 3 + 3] }, 1, 3, #out + 1, out) end
			for t = 0, 1 do table.move({ gi[t * 3 + 1] + 4, gi[t * 3 + 3] + 4, gi[t * 3 + 2] + 4 }, 1, 3, #ind + 1, ind) end
			local pb, ib = buffer.create(8 * 24), buffer.create(12 * 4)
			GeometryKernels.Mirror(pb, ib, nums(gp), 4, idx(gi), 6)
			table.insert(results, same(pb, out) and sameIdx(ib, ind))
			local mp, mi = buffer.create(8 * 24), buffer.create(12 * 4)
			GeometryKernels.Merge(mp, mi, nums(gp), 4, idx(gi), 6, nums(gp), 4, idx(gi), 6)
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
			local count = GeometryKernels.Subdivide(pb, ib, nums(gp), 4, idx(gi), 6)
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
	CHECK(std::string(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text()) == "true true true true true true true true true");
}
