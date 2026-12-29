// The value types' functions have two forms: a binding with a call frame, and a
// direct form the VM runs on the caller's stack slots. A script cannot tell which
// one ran, so these cases drive both and compare the answers.
//
// A surplus argument makes the direct form decline, so `a:Dot(b)` runs one and
// `a:Dot(b, nil)` the other. Making many values does the same for operators: when
// a collection is due, the binding makes the value.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/scriptluau/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scripthost.directcalls")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	void Prepare(Store &store) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
	}

	void MustRun(engine::script::Runtime &runtime, std::string_view source) {
		const bool ran = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ran);
	}

	// Components that no rounding leaves alone, so two ways to one answer differ
	// in the last bit unless they are the same arithmetic.
	constexpr std::string_view VALUES = R"(
		local a, b = Vector3.new(1.1, -2.3, 3.7), Vector3.new(-0.3, 5.9, 0.77)
		local p, q = Vector2.new(3.3, -4.1), Vector2.new(0.7, 1.9)
		local c, d = Color3.new(0.9, 0.5, 0.1), Color3.new(0.2, 0.7, 1)
		local f, g = CFrame.new(1.1, 2.2, 3.3) * CFrame.Angles(0.1, 0.7, -0.3), CFrame.lookAt(a, b)
		local u, v = UDim2.new(0.1, 7, 0.3, -9), UDim2.new(1.7, 1, 0.9, 2)
	)";
}

TEST_CASE("a direct call answers what the binding answers", "[scripting][directcalls]") {
	Store store("direct_calls");
	Prepare(store);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, std::string(VALUES) + R"(
		local function same(what, direct, bound)
			assert(typeof(direct) == typeof(bound), what .. ' changes type')
			assert(direct == bound, what .. ': ' .. tostring(direct) .. ' and ' .. tostring(bound))
		end

		same('Abs', a:Abs(), a:Abs(nil))
		same('Ceil', a:Ceil(), a:Ceil(nil))
		same('Floor', a:Floor(), a:Floor(nil))
		same('Sign', a:Sign(), a:Sign(nil))
		same('Cross', a:Cross(b), a:Cross(b, nil))
		same('Dot', a:Dot(b), a:Dot(b, nil))
		same('Max', a:Max(b), a:Max(b, nil))
		same('Min', a:Min(b), a:Min(b, nil))
		same('Lerp', a:Lerp(b, 0.37), a:Lerp(b, 0.37, nil))
		same('Lerp to the end', a:Lerp(b, 1), a:Lerp(b, 1, nil))
		same('Angle', a:Angle(b), a:Angle(b, nil))
		same('signed Angle', a:Angle(b, Vector3.yAxis), a:Angle(b, Vector3.yAxis, nil))
		same('FuzzyEq', a:FuzzyEq(b), a:FuzzyEq(b, nil))
		same('FuzzyEq far', a:FuzzyEq(b, 100), a:FuzzyEq(b, 100, nil))
		same('Vector2 Dot', p:Dot(q), p:Dot(q, nil))
		same('Vector2 Lerp', p:Lerp(q, 0.37), p:Lerp(q, 0.37, nil))
		same('Color3 Lerp', c:Lerp(d, 0.37), c:Lerp(d, 0.37, nil))
		same('Inverse', f:Inverse(), f:Inverse(nil))
		same('Orthonormalize', f:Orthonormalize(), f:Orthonormalize(nil))
		same('CFrame Lerp', f:Lerp(g, 0.37), f:Lerp(g, 0.37, nil))
		same('ToWorldSpace', f:ToWorldSpace(g), f:ToWorldSpace(g, nil))
		same('ToObjectSpace', f:ToObjectSpace(g), f:ToObjectSpace(g, nil))
		same('PointToWorldSpace', f:PointToWorldSpace(a), f:PointToWorldSpace(a, nil))
		same('PointToObjectSpace', f:PointToObjectSpace(a), f:PointToObjectSpace(a, nil))
		same('VectorToWorldSpace', f:VectorToWorldSpace(a), f:VectorToWorldSpace(a, nil))
		same('VectorToObjectSpace', f:VectorToObjectSpace(a), f:VectorToObjectSpace(a, nil))
		same('AngleBetween', f:AngleBetween(g), f:AngleBetween(g, nil))
		same('UDim2 Lerp', u:Lerp(v, 0.37), u:Lerp(v, 0.37, nil))
		same('PointAt', Ray.new(a, b):PointAt(2.5), Ray.new(a, b, nil):PointAt(2.5, nil))

		local fade = NumberSequence.new(0.2, 0.9)
		same('NumberSequence', fade:Evaluate(0.37), fade:Evaluate(0.37, nil))
		local tint = ColorSequence.new(c, d)
		same('ColorSequence', tint:Evaluate(0.37), tint:Evaluate(0.37, nil))
		local ease = TweenInfo.new(2, Enum.EasingStyle.Quad)
		same('TweenInfo', ease:Evaluate(0.37), ease:Evaluate(0.37, nil))

		same('Vector2.new', Vector2.new(1.1, 2.2), Vector2.new(1.1, 2.2, nil))
		same('Color3.new', Color3.new(0.1, 0.2, 0.3), Color3.new(0.1, 0.2, 0.3, nil))
		same('fromRGB', Color3.fromRGB(1, 2, 3), Color3.fromRGB(1, 2, 3, nil))
		same('fromHSV', Color3.fromHSV(0.1, 0.2, 0.3), Color3.fromHSV(0.1, 0.2, 0.3, nil))
		same('CFrame.new', CFrame.new(1.1, 2.2, 3.3), CFrame.new(1.1, 2.2, 3.3, nil))
		same('CFrame.new at', CFrame.new(a), CFrame.new(a, nil))
		for _, name in { 'Angles', 'fromEulerAnglesXYZ', 'fromEulerAnglesYXZ', 'fromOrientation' } do
			local make = (CFrame :: any)[name]
			same(name, make(0.1, 0.7, -0.3), make(0.1, 0.7, -0.3, nil))
		end
		same('lookAt', CFrame.lookAt(a, b), CFrame.lookAt(a, b, nil))
		same('lookAt up', CFrame.lookAt(a, b, Vector3.xAxis), CFrame.lookAt(a, b, Vector3.xAxis, nil))
		same('lookAlong', CFrame.lookAlong(a, b), CFrame.lookAlong(a, b, nil))
		same('lookAlong up', CFrame.lookAlong(a, b, Vector3.xAxis), CFrame.lookAlong(a, b, Vector3.xAxis, nil))
		same('fromAxisAngle', CFrame.fromAxisAngle(a, 0.7), CFrame.fromAxisAngle(a, 0.7, nil))
		same('fromMatrix', CFrame.fromMatrix(a, b, a), CFrame.fromMatrix(a, b, a, nil))
		same('fromMatrix of four', CFrame.fromMatrix(a, b, a, b), CFrame.fromMatrix(a, b, a, b, nil))
		same('between', CFrame.fromRotationBetweenVectors(a, b), CFrame.fromRotationBetweenVectors(a, b, nil))
		same('UDim.new', UDim.new(0.1, 2), UDim.new(0.1, 2, nil))
		same('UDim2.new', UDim2.new(0.1, 2, 0.3, 4), UDim2.new(0.1, 2, 0.3, 4, nil))
		same('UDim2 of UDims', UDim2.new(u.X, u.Y), UDim2.new(u.X, u.Y, nil))
		same('fromScale', UDim2.fromScale(0.1, 0.2), UDim2.fromScale(0.1, 0.2, nil))
		same('fromOffset', UDim2.fromOffset(1, 2), UDim2.fromOffset(1, 2, nil))
		same('Rect.new', Rect.new(1, 2, 3, 4), Rect.new(1, 2, 3, 4, nil))
		same('Rect of corners', Rect.new(p, q), Rect.new(p, q, nil))
		same('Region3.new', Region3.new(a, b), Region3.new(a, b, nil))

		-- Both forms take from one stream, and each draw moves it on once.
		local direct, bound = Random.new(7), Random.new(7)
		for _ = 1, 50 do
			same('NextNumber', direct:NextNumber(), bound:NextNumber(nil))
			same('NextNumber between', direct:NextNumber(-3, 9), bound:NextNumber(-3, 9, nil))
			same('NextInteger', direct:NextInteger(-3, 9), bound:NextInteger(-3, 9, nil))
			same('NextUnitVector2', direct:NextUnitVector2(), bound:NextUnitVector2(nil))
			same('NextUnitVector3', direct:NextUnitVector3(), bound:NextUnitVector3(nil))
		end
	)");

	// Fields and operators, over enough values that collections fall due.
	MustRun(*runtime, std::string(VALUES) + R"(
		local x, y, z = a.X, a.Y, a.Z
		assert(math.abs(a.Magnitude - math.sqrt(x * x + y * y + z * z)) < 1e-6)
		local rotation, unit, turned = f.Rotation, p.Unit, f * g
		local moved, back = f + a, f - a
		assert(moved.Position == f.Position + a and moved.Rotation == rotation)
		assert(back.Position == f.Position - a and back.Rotation == rotation)
		assert(f * a == f:PointToWorldSpace(a))
		for _ = 1, 20000 do
			assert(f.Rotation == rotation and p.Unit == unit and f * g == turned)
			assert(f + a == moved and f - a == back)
			assert(p + q == Vector2.new(p.X + q.X, p.Y + q.Y) and p - q == -(q - p))
			assert(p * 2 == p + p and 2 * p == p * 2 and p / 0.5 == p * 2)
			assert((u + v) - v ~= nil and u.X == u.Width and u.Y == u.Height)
			assert(p ~= q and c ~= d and f ~= g and u ~= v)
		end
		assert(Region3.new(a, a).CFrame.Position == a)
		assert(Rect.new(p, q).Min == p and Rect.new(p, q).Max == q)
		assert(a // b == Vector3.new((a / b).X // 1, (a / b).Y // 1, (a / b).Z // 1))
	)");
}

TEST_CASE("a direct call fits every shape of call", "[scripting][directcalls]") {
	Store store("direct_shapes");
	Prepare(store);

	constexpr std::string_view SHAPES = R"(
		-- As many results as are asked for, no matter how they are asked for.
		assert(select('#', a:Dot(b)) == 1 and select('#', Vector2.new(1, 2)) == 1)
		local first, second = a:Dot(b)
		assert(first == a:Dot(b) and second == nil)
		local list = { a:Dot(b), a:Cross(b), a:Dot(b) }
		assert(#list == 3 and list[1] == list[3])
		a:Dot(b)
		CFrame.new(1, 2, 3)

		-- Arguments that are themselves the results of a call or a `...`.
		local function both() return b, 0.5 end
		assert(a:Lerp(both()) == a:Lerp(b, 0.5))
		local function through(...) return a:Lerp(...) end
		assert(through(b, 0.5) == a:Lerp(b, 0.5))
		assert(CFrame.new(1, table.unpack({ 2, 3 })) == CFrame.new(1, 2, 3))

		-- The result may take the place of an operand.
		local w = a
		w = w:Cross(b)
		assert(w == a:Cross(b))
		w = w.Unit
		assert(math.abs(w.Magnitude - 1) < 1e-6)
		local r = p
		r += q
		r = r.Unit
		assert(r == (p + q).Unit)
		local product = a:Cross(b)
		assert(a:Cross(b):Dot(a) == product:Dot(a) and a:Cross(b).Unit:Dot(b) == product.Unit:Dot(b))
		local undone = f:Inverse()
		assert(f:Inverse():PointToWorldSpace(a) == undone:PointToWorldSpace(a))
		local function last() return a:Cross(b):Dot(b) end
		assert(last() == product:Dot(b) and select('#', last()) == 1)

		-- As values, by a name made while the script runs, and in a coroutine.
		local dot = a.Dot
		assert(dot(a, b) == a:Dot(b))
		local name = 'Uni' .. string.char(116)
		assert((a :: any)[name] == a.Unit and (p :: any)[name] == p.Unit)
		assert(select(2, pcall(Vector2.new, 1, 2)) == Vector2.new(1, 2))
		local late = coroutine.wrap(function(value)
			value = coroutine.yield(value:Dot(b))
			return value.Unit
		end)
		assert(late(a) == a:Dot(b) and late(a) == a.Unit)

		-- What a binding takes and a direct form does not: text for a number, and
		-- arguments left out.
		assert(Vector2.new('1', '2') == Vector2.new(1, 2))
		assert(CFrame.new() == CFrame.identity and Vector2.new() == Vector2.zero)
		assert(Color3.new(1) == Color3.new(1, 0, 0))
		assert(#{ f:GetComponents() } == 12 and select('#', c:ToHSV()) == 3)
	)";

	const std::string source = std::string(VALUES) + std::string(SHAPES);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, source);

	// Native code makes its calls another way, and has to agree.
	MustRun(*runtime, "--!native\n" + source);
	const auto plugin =
		engine::script::MakeLuauRuntime(store, {.Role = {}, .Origin = engine::script::ScriptOrigin::Plugin});
	REQUIRE(plugin != nullptr);
	MustRun(*plugin, source);
	MustRun(*plugin, "--!native\n" + source);
}

TEST_CASE("a refused direct call raises the binding's error", "[scripting][directcalls]") {
	Store store("direct_errors");
	Prepare(store);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, std::string(VALUES) + R"(
		local function refuses(text, run)
			local ok, message = pcall(run)
			assert(not ok and string.find(message, text, 1, true), text .. ': ' .. tostring(message))
		end
		refuses('zero vector has no Unit', function() return Vector3.zero.Unit end)
		refuses('Vector3 expected', function() return (a :: any):Dot(2) end)
		refuses('Vector3 expected', function() return (a :: any):Dot() end)
		refuses('Vector3 expected', function() return (a :: any):Cross(p) end)
		refuses('Vector2 expected', function() return p + (c :: any) end)
		refuses('has no member', function() return (a :: any):Dit(b) end)
		refuses('has no member', function() return (f :: any).Unit end)
		refuses('has no member', function() return (p :: any).Rotation end)
		refuses('call a number', function() return (a :: any):Magnitude() end)
		refuses('maximum is below', function() return Random.new(1):NextInteger(5, 1) end)

		-- The line of the call, not of a frame that was never made.
		local ok, message = pcall(function()
			local fine = a:Dot(b)
			return fine, (a :: any):Dot('x')
		end)
		assert(not ok and string.find(message, ':%d+:'), message)
	)");

	// A loop of nothing but direct calls still runs out of budget.
	CHECK_FALSE(runtime->Run("local a = Vector3.one while true do a = a:Cross(a) end"));
	MustRun(*runtime, "assert(Vector3.xAxis:Dot(Vector3.xAxis) == 1)");
}
