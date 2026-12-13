// `math.deform` against the Luau loops it stands in for: each function and
// the plain Luau loop it replaces (the character creator plugin's cloth links,
// soft-tissue shape matching and soft-bone skinning) run over the same doubles
// and must agree bit for bit. A refusal writes nothing.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.math.deform")
TEST_DEPENDS("engine.core.math.deform")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("deform");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("each deform function matches the Luau loop it replaces exactly", "[scripting][math]") {
	const std::string answer = Answer(Language::Luau, R"(
		local function pack(values) local b = buffer.create(#values * 8) for i, v in values do buffer.writef64(b, (i - 1) * 8, v) end return b end
		local function same(b, values) for i, v in values do if buffer.readf64(b, (i - 1) * 8) ~= v then return false end end return true end

		-- Links: a bent chain of five with a pinned end, stretch and squash.
		local p = { 0, 0, 0, 1.3, 0.2, 0, 2.1, -0.4, 0.3, 3.4, 0.1, -0.2, 3.9, 1.0, 0.4 }
		local w = { 0, 1, 1, 1, 0.5 }
		local links = { { 0, 1, 1, 0.001, 0.01 }, { 1, 2, 1, 0.0, 0.0 }, { 2, 3, 1, 0.002, 0.02 }, { 3, 4, 1, 0.0, 0.5 }, { 0, 2, 2, 0.3, 0.6 } }
		local q = table.clone(p)
		for _ = 1, 3 do
			for _, link in links do
				local a, b, rest = link[1], link[2], link[3]
				local wa, wb = w[a + 1], w[b + 1]
				if wa + wb == 0 then continue end
				local oa, ob = a * 3, b * 3
				local dx, dy, dz = q[ob + 1] - q[oa + 1], q[ob + 2] - q[oa + 2], q[ob + 3] - q[oa + 3]
				local d = math.sqrt(dx * dx + dy * dy + dz * dz)
				if d < 1e-9 then continue end
				local compliance = if d < rest then link[5] else link[4]
				local lambda = (d - rest) / (wa + wb + compliance)
				local fx, fy, fz = dx / d * lambda, dy / d * lambda, dz / d * lambda
				q[oa + 1] += fx * wa; q[oa + 2] += fy * wa; q[oa + 3] += fz * wa
				q[ob + 1] -= fx * wb; q[ob + 2] -= fy * wb; q[ob + 3] -= fz * wb
			end
		end
		local lb = buffer.create(#links * 32)
		for i, link in links do
			buffer.writeu32(lb, (i - 1) * 32, link[1]); buffer.writeu32(lb, (i - 1) * 32 + 4, link[2])
			buffer.writef64(lb, (i - 1) * 32 + 8, link[3]); buffer.writef64(lb, (i - 1) * 32 + 16, link[4]); buffer.writef64(lb, (i - 1) * 32 + 24, link[5])
		end
		local pb = pack(p)
		local ok = math.deform.solveLinks(pb, pack(w), lb, #links, 3)
		local linksMatch = ok and same(pb, q)
		local refused = not math.deform.solveLinks(pb, pack(w), lb, #links + 1, 1)

		-- Shape matching: two overlapping clusters, one particle pinned.
		local s = { 0, 0, 0, 1.2, 0.1, 0, 0.1, 0.9, 0.2, 1.1, 1.3, -0.1 }
		local pinned = { false, true, false, false }
		local clusters = { { 0, 1, 2 }, { 1, 2, 3 } }
		local restOffsets = { -0.3, -0.3, 0, 0.6, -0.3, 0, -0.3, 0.6, 0, -0.4, -0.2, 0.1, 0.1, 0.5, 0, 0.3, -0.3, -0.1 }
		local share = 0.37
		local t = table.clone(s)
		local o = 0
		for _, cluster in clusters do
			local cx, cy, cz = 0, 0, 0
			for _, i in cluster do cx, cy, cz = cx + t[i * 3 + 1], cy + t[i * 3 + 2], cz + t[i * 3 + 3] end
			local inv = 1 / #cluster
			cx, cy, cz = cx * inv, cy * inv, cz * inv
			for _, i in cluster do
				if not pinned[i + 1] then
					t[i * 3 + 1] += (cx + restOffsets[o + 1] - t[i * 3 + 1]) * share
					t[i * 3 + 2] += (cy + restOffsets[o + 2] - t[i * 3 + 2]) * share
					t[i * 3 + 3] += (cz + restOffsets[o + 3] - t[i * 3 + 3]) * share
				end
				o += 3
			end
		end
		local sb = pack(s)
		local pin = buffer.create(4); buffer.writeu8(pin, 1, 1)
		local offs = buffer.create(12); buffer.writeu32(offs, 4, 3); buffer.writeu32(offs, 8, 6)
		local members = buffer.create(24)
		for k, v in { 0, 1, 2, 1, 2, 3 } do buffer.writeu32(members, (k - 1) * 4, v) end
		local matchOk = math.deform.shapeMatch(sb, pin, offs, members, pack(restOffsets), 2, share)
		local shapeMatch = matchOk and same(sb, t)

		-- Skinning: one bone with stretch, girth and a turn; two vertices.
		local head, dir, len, stretch = { 0, 0, 0 }, { 0, 1, 0 }, 2, 1.25
		local qw, qx, qy, qz = math.cos(0.2), 0, 0, math.sin(0.2)
		local qv = { qw, qx, qy, qz, -0.05, 0.1, 0.02, -0.03 }
		local rest = { 0.5, 1, 0, 0.2, 3, 0.1 }
		local weights = { { 1, 0.7 }, { 1, 0.4 } }
		local girth = 1.1
		local function rotate(w, x, y, z, vx, vy, vz)
			local tx, ty, tz = 2 * (y * vz - z * vy), 2 * (z * vx - x * vz), 2 * (x * vy - y * vx)
			return vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz), vz + w * tz + (x * ty - y * tx)
		end
		local expect = {}
		for i = 0, 1 do
			local px, py, pz = rest[i * 3 + 1], rest[i * 3 + 2], rest[i * 3 + 3]
			local wt = weights[i + 1][2]
			local vx, vy, vz = px - head[1], py - head[2], pz - head[3]
			local a = vx * dir[1] + vy * dir[2] + vz * dir[3]
			local along = if a < 0 then a elseif a > len then len * stretch + (a - len) else a * stretch
			local ax = (head[1] + dir[1] * along + (vx - dir[1] * a) * girth) * wt
			local ay = (head[2] + dir[2] * along + (vy - dir[2] * a) * girth) * wt
			local az = (head[3] + dir[3] * along + (vz - dir[3] * a) * girth) * wt
			local sgn = if qv[1] < 0 then -wt else wt
			local b = {}
			for k = 1, 8 do b[k] = 0 + qv[k] * sgn end
			local still = 1 - wt
			ax, ay, az = ax + px * still, ay + py * still, az + pz * still
			b[1] += still
			local l = math.sqrt(b[1] * b[1] + b[2] * b[2] + b[3] * b[3] + b[4] * b[4])
			for k = 1, 8 do b[k] = b[k] / l end
			local tx = 2 * (-b[5] * b[2] + b[6] * b[1] - b[7] * b[4] + b[8] * b[3])
			local ty = 2 * (-b[5] * b[3] + b[6] * b[4] + b[7] * b[1] - b[8] * b[2])
			local tz = 2 * (-b[5] * b[4] - b[6] * b[3] + b[7] * b[2] + b[8] * b[1])
			local rx, ry, rz = rotate(b[1], b[2], b[3], b[4], ax, ay, az)
			table.insert(expect, rx + tx); table.insert(expect, ry + ty); table.insert(expect, rz + tz)
		end
		local bones = pack({ head[1], head[2], head[3], dir[1], dir[2], dir[3], len, stretch, qv[1], qv[2], qv[3], qv[4], qv[5], qv[6], qv[7], qv[8] })
		local inf = buffer.create(24)
		for k = 0, 1 do buffer.writeu32(inf, k * 12, 0); buffer.writef64(inf, k * 12 + 4, weights[k + 1][2]) end
		local skinOffsets = buffer.create(12); buffer.writeu32(skinOffsets, 4, 1); buffer.writeu32(skinOffsets, 8, 2)
		local out = buffer.create(48)
		local skinOk = math.deform.dualQuaternionSkin(out, pack(rest), bones, 1, skinOffsets, inf, 2, girth)
		workspace.Name = `{linksMatch} {refused} {shapeMatch} {skinOk and same(out, expect)}`
	)");
	CHECK(answer == "true true true true");
}

TEST_CASE(
	"JavaScript solves links over a Float64Array as Luau does over a buffer", "[scripting][math]"
) {
	const std::string luau = Answer(Language::Luau, R"(
		local p = buffer.create(48)
		buffer.writef64(p, 24, 3)
		local w = buffer.create(16)
		buffer.writef64(w, 8, 1)
		local l = buffer.create(32)
		buffer.writeu32(l, 4, 1)
		buffer.writef64(l, 8, 1)
		math.deform.solveLinks(p, w, l, 1, 1)
		workspace.Name = `{buffer.readf64(p, 24)}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const p = new Float64Array([0, 0, 0, 3, 0, 0]);
		const w = new Float64Array([0, 1]);
		const l = new ArrayBuffer(32);
		new Uint32Array(l, 0, 2).set([0, 1]);
		new Float64Array(l, 8, 3).set([1, 0, 0]);
		math.deform.solveLinks(p, w, l, 1, 1);
		workspace.Name = `${p[3]}`;
	)");
	CHECK(luau == "1");
	CHECK(javascript == luau);
}
