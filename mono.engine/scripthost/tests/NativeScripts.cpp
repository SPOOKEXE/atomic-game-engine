// A game script runs as bytecode or, when it asks with `--!native`, as machine
// code. A server and its clients build one world from one script and may differ in
// which of the two they run, so the answers have to be the same to the last bit.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scripthost.nativescripts")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	struct Outcome {
		std::string Said;
		uint64_t Steps = 0;
		bool Native = false;
	};

	// Runs `source`, which sets the attribute `Said` on the workspace.
	Outcome RunScript(std::string_view header, std::string_view source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		Store store("native_scripts");
		engine::scene::InstallServices(store);
		const auto runtime = MakeRuntime(store, Language::Luau);
		REQUIRE(runtime != nullptr);
		const uint64_t before = runtime->StepsTaken();
		const bool ran = runtime->Run(std::string(header) + std::string(source));
		INFO(runtime->LastError());
		REQUIRE(ran);
		engine::ecs::AttributeValue said;
		REQUIRE(
			engine::ecs::GetAttribute(
				store, engine::scene::WorkspaceOf(store), engine::core::Name("Said"), said
			)
		);
		return {said.String, runtime->StepsTaken() - before, runtime->NativeCode()};
	}

	// Every number function over operands that round, overflow and are not numbers.
	// `note` takes the bits of an answer into a digest and keeps the digest of each
	// function, so a difference names its function.
	constexpr std::string_view NUMBERS = R"(
local bits = buffer.create(24)
local said, hash = {}, 5381
local function note(value: any)
	if type(value) == 'number' then
		-- One NaN is as good as another: the CPU picks its sign.
		buffer.writef64(bits, 0, if value ~= value then 0 else value)
		hash = (hash * 33 + buffer.readu32(bits, 0)) % 4294967296
		hash = (hash * 33 + buffer.readu32(bits, 4) + (if value ~= value then 1 else 0)) % 4294967296
	elseif typeof(value) == 'Vector3' then
		note(value.X) note(value.Y) note(value.Z)
	else
		hash = (hash * 33 + (if value then 7 else 3)) % 4294967296
	end
end
local function finish(name: string) table.insert(said, name .. '=' .. hash) hash = 5381 end

local N = { 0, -0, 1, -1, 0.1, 1 / 3, -2.5, 0.5, 1.5, 2, 3, 7.77, 1e-9, 1e9, 123456.789, -98765.4321, 2 ^ 31, 2 ^ 53, 1e300, 5e-324, math.pi, math.huge, -math.huge, 0 / 0 }
for _, name in { 'abs', 'acos', 'asin', 'atan', 'ceil', 'cos', 'cosh', 'deg', 'exp', 'floor', 'log', 'log10', 'rad', 'round', 'sign', 'sin', 'sinh', 'sqrt', 'tan', 'tanh' } do
	for _, x in N do note((math :: any)[name](x)) end
	finish(name)
end
-- Again by their own names, which the compiler knows.
for _, x: number in N do
	note(math.abs(x)) note(math.ceil(x)) note(math.floor(x)) note(math.round(x)) note(math.sign(x)) note(math.sqrt(x))
	note(math.sin(x)) note(math.cos(x)) note(math.exp(x)) note(math.log(x)) note(-x)
	note(x ^ 2) note(x ^ 0.5) note(x ^ 3) note(x / 2) note(x * 0.1) note(x + 0) note(x - 0) note(x // 1) note(x % 1)
end
finish('unary')
for _, a: number in N do
	for _, b: number in N do
		note(a + b) note(a - b) note(a * b) note(a / b) note(a % b) note(a // b) note(a ^ b)
		note(a < b) note(a <= b) note(a == b)
		note(math.min(a, b)) note(math.max(a, b)) note(math.atan2(a, b)) note(math.pow(a, b)) note(math.fmod(a, b))
		note(a * b + a) note(a * b - b)
	end
end
finish('binary')
for _, a: number in N do
	for _, b: number in N do
		for _, t: number in { 0, 1, 0.1, 1 / 3, 0.7, -0.4, 1.9 } do
			note(math.lerp(a, b, t)) note(math.map(t, 0, 1, a, b))
		end
	end
end
finish('lerp')
local W = { 0, 1, 2, 31, 32, 255, 65535, 2 ^ 31, 2 ^ 32 - 1, 123456789 }
for _, a in W do
	note(bit32.bnot(a)) note(bit32.countlz(a)) note(bit32.countrz(a)) note(bit32.byteswap(a))
	for _, b in W do
		note(bit32.band(a, b)) note(bit32.bor(a, b)) note(bit32.bxor(a, b)) note(bit32.btest(a, b))
		note(bit32.lshift(a, b % 40)) note(bit32.rshift(a, b % 40)) note(bit32.arshift(a, b % 40)) note(bit32.lrotate(a, b % 32)) note(bit32.rrotate(a, b % 32))
	end
	note(bit32.extract(a, 3, 7)) note(bit32.replace(a, 5, 3, 7))
end
finish('bit32')

-- Vectors, with types the compiler is told and with none.
local V = { Vector3.zero, Vector3.one, Vector3.new(1.1, -2.3, 3.7), Vector3.new(-0.3, 5.9, 0.77), Vector3.new(1e-7, 3e5, -1 / 3), Vector3.new(0.5, -1.5, 2.5), Vector3.new(-0, math.huge, 0 / 0), Vector3.new(-1, -2, -3), Vector3.new(-0, -0, -0) }
local function told(a: Vector3, b: Vector3, t: number)
	note(a + b) note(a - b) note(a * b) note(a / b) note(a // b) note(-a) note(a * t) note(t * a) note(a / t) note(t / a) note(a // t) note(t // a) note(a == b)
	note(a:Dot(b)) note(a:Cross(b)) note(a.Magnitude) note(a:Lerp(b, t)) note(a:Min(b)) note(a:Max(b)) note(a:Abs()) note(a:Floor())
	note(a:Ceil()) note(a:Sign()) note(a:Angle(b)) note((a + Vector3.new(9, 8, 7)).Unit)
	note(vector.dot(a :: any, b :: any)) note(vector.cross(a :: any, b :: any)) note(vector.magnitude(a :: any)) note(vector.normalize(a :: any))
	note(vector.lerp(a :: any, b :: any, t)) note(vector.floor(a :: any)) note(vector.min(a :: any, b :: any)) note(vector.clamp(a :: any, vector.zero, vector.one))
	note(Vector3.new(t, a.X * t, b.Y + t)) note((a * t + b * (1 - t)).X)
end
local function untold(a, b, t) note(a + b * t) note((a - b):Cross(b):Dot(a)) note(a.Magnitude * t) note(a:Lerp(b, t)) end
for _, a in V do
	for _, b in V do
		for _, t in { 0, 1, 0.1, 1 / 3, 0.7, -0.4 } do told(a, b, t) untold(a, b, t) end
	end
end
finish('vector')
local at, to = CFrame.new(1.1, 2.2, 3.3) * CFrame.Angles(0.1, 0.7, -0.3), CFrame.lookAt(V[3], V[4])
for step = 0, 20 do
	local turned = at:Lerp(to, step / 20) * CFrame.Angles(0, step * 0.1, 0)
	note(turned.Position) note(turned.LookVector) note(turned:PointToWorldSpace(V[5])) note(turned:Inverse() * V[3])
	local flat = Vector2.new(step * 0.1, 1 / (step + 1)) + Vector2.one * 0.3
	note(flat.X) note(flat.Y) note(flat.Magnitude) note(flat.Unit.X)
end
finish('cframe')

-- Memory, as the mesh builders of the demos write it.
local raw = buffer.create(4096)
for index = 0, 1023 do
	buffer.writef32(raw, index * 4, math.sin(index) * 1.7 + index / 3)
end
for index = 0, 1023 do note(buffer.readf32(raw, index * 4)) note(buffer.readi16(raw, index * 4)) note(buffer.readu8(raw, index * 4 + 1)) end
buffer.writei32(raw, 0, -7) note(buffer.readu32(raw, 0)) buffer.writeu8(raw, 0, 300) note(buffer.readi8(raw, 0))
finish('buffer')
local dice, spun = Random.new(7), 0
for _ = 1, 200 do spun += dice:NextNumber() * dice:NextInteger(-5, 9) note(spun) note(math.noise(spun, 0.3, 1.7)) note(math.random()) end
finish('random')
workspace:SetAttribute('Said', table.concat(said, '\n'))
)";

	// What a script sees of its own running: errors, lines, order, coroutines.
	constexpr std::string_view RUNNING = R"(
local said = {}
local function say(...) local parts = { ... } for index, part in parts do parts[index] = tostring(part) end table.insert(said, table.concat(parts, ' ')) end
local function broken(value: any) return value.Missing.Deeper end
say(pcall(broken, {}))
say(pcall(broken, Vector3.one))
say(pcall(function() return (Vector3.zero :: any).Unit end))
say(pcall(function() return (Vector3.one :: any):Dot('text') end))
say(pcall(function() return buffer.readf32(buffer.create(2), 0) end))
say(pcall(function() return 1 + ({} :: any) end))
say(pcall(error, 'plain', 0))
local function deep(count: number): number if count == 0 then error('bottom') end return deep(count - 1) + 1 end
say(xpcall(deep, function(why) return why .. debug.traceback() end, 4))
say(debug.info(deep, 'n'), debug.info(deep, 'l'), debug.info(1, 'l'))
local weave = coroutine.wrap(function(first)
	local total = first
	for step = 1, 5 do total += coroutine.yield(total * step) end
	return 'done', total
end)
for step = 1, 6 do say(weave(step)) end
local list = {}
for index = 1, 100 do list[index] = (index * 7919) % 101 end
table.sort(list, function(a, b) return a > b end)
say(table.unpack(list, 1, 12))
local keyed = setmetatable({}, { __index = function(_, key) return key .. '?' end, __call = function(_, a, b) return b, a end })
say(keyed.anything, keyed(1, 2))
for key, value in { a = 1, b = 2, 10, 20, 30 } do say(key, value) end
say(select('#', table.unpack({ 1, nil, 3 }, 1, 3)), string.format('%.17g %d %s', 0.1 + 0.2, 7, 'x'))
local up = 0
local function bump() up += 1 return up end
say(bump(), bump(), (bump()))
say(script == nil, typeof(workspace), workspace.Name)
workspace:SetAttribute('Said', table.concat(said, '\n'))
)";
}

TEST_CASE("a native game script answers what bytecode answers", "[scripting][native]") {
	for (const std::string_view source : {NUMBERS, RUNNING}) {
		const Outcome bytecode = RunScript("--!strict\n", source);
		CHECK(bytecode.Said.size() > 200);
		// The same lines, so that errors name the same ones.
		CHECK(RunScript("--!native\n", source).Said == bytecode.Said);
		// The compiler inlines at the level native code is made with. Its lines and
		// answers stay, but not the names of inlined functions in a traceback.
		if (source == NUMBERS) CHECK(RunScript("--!optimize 2\n", source).Said == bytecode.Said);
	}
}

TEST_CASE("a native game script does run as native code", "[scripting][native]") {
	// Native code takes a step for a direct call and the interpreter takes none,
	// which is all that can be seen from outside.
	constexpr std::string_view CALLS = R"(
local sum = 0
for index = 1, 1000 do sum += Vector2.new(index, 1).X end
workspace:SetAttribute('Said', tostring(sum))
)";
	const Outcome bytecode = RunScript("\n", CALLS);
	const Outcome native = RunScript("--!native\n", CALLS);
	CHECK(native.Said == bytecode.Said);
	if (native.Native) {
		CHECK(native.Steps >= bytecode.Steps + 1000);
	} else {
		CHECK(native.Steps == bytecode.Steps);
	}

	// One function of a script that is otherwise bytecode.
	const Outcome one = RunScript("\n", R"(
@native
local function add(count: number): number
	local sum = 0
	for index = 1, count do sum += Vector2.new(index, 1).X end
	return sum
end
workspace:SetAttribute('Said', tostring(add(1000)))
)");
	CHECK(one.Said == bytecode.Said);
	if (one.Native) CHECK(one.Steps >= bytecode.Steps + 1000);
}

TEST_CASE("a native game script keeps to its limits", "[scripting][native]") {
	engine::scene::EnsureClassTree();
	engine::scene::RegisterSceneComponents();
	Store store("native_limits");
	engine::scene::InstallServices(store);
	engine::script::RuntimeLimits limits;
	limits.StepBudget = 200'000;
	const auto runtime = MakeRuntime(store, Language::Luau, limits);
	REQUIRE(runtime != nullptr);

	for (const std::string_view endless :
		 {"while true do end",
		  "local n = 0 while true do n += 1 end",
		  "for i = 1, math.huge do end",
		  "local a = Vector3.one while true do a = a:Cross(a) end",
		  "while true do pcall(function() while true do end end) end"}) {
		CAPTURE(endless);
		CHECK_FALSE(runtime->Run("--!native\n" + std::string(endless)));
		CHECK(runtime->LastError().find("step budget") != std::string::npos);
	}
	CHECK_FALSE(runtime->Run("--!native\nlocal function again() return again() end again()"));
	CHECK(runtime->LastError().find("stack overflow") != std::string::npos);
	// Nothing of that is left behind, and the same text twice shares its code.
	for (int turn = 0; turn < 3; turn++)
		CHECK(runtime->Run("--!native\nlocal t = {} for i = 1, 100 do t[i] = i * i end assert(#t == 100)"));
}
