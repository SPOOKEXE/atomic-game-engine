// What a script paints, asks and generates through `MaskService`, in both
// languages: the same calls, the same numbers and the same refusals.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.maskservice")
TEST_DEPENDS("engine.scene.surface-masks")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	// Registered before the store exists, so no resource is met before its
	// explicit name.
	Store Fresh(const char *name) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		return Store(name);
	}

	void MustRun(Runtime &runtime, const char *source) {
		INFO(source);
		const bool ok = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ok);
	}
}

TEST_CASE("Luau paints, asks and scatters", "[scripting][surface-masks]") {
	Store store = Fresh("mask_service_luau");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, R"(
		local masks = game:GetService('MaskService')
		local up = Vector3.new(0, 1, 0)
		local part = Instance.new('Part')
		part.Size = Vector3.new(40, 2, 40)
		part.Anchored = true
		part.Parent = workspace

		assert(masks:Paint(part, Vector3.new(0, 1, 0), 4, 1, 'Grass') == 1)
		assert(masks:Sample(part, 'Grass', Vector3.new(0, 1, 0), up) == 1)
		assert(masks:Sample(part, 'Grass', Vector3.new(9, 1, 0), up) == 0)
		assert(masks:PaintStroke(nil, {Vector3.new(8, 1, 0), Vector3.new(10, 1, 0)}, 2, 1, 'Grass', {Hardness = 1}) == 1)
		assert(masks:Sample(part, 'Grass', Vector3.new(9, 1, 0)) == 1)
		assert(masks:Erase(part, Vector3.new(0, 1, 0), 1, 1, 'Grass') == 1)
		local weights = masks:SamplePoints(part, 'Grass', {Vector3.new(0, 1, 0), Vector3.new(9, 1, 0)}, up)
		assert(buffer.len(weights) == 8 and buffer.readf32(weights, 0) == 0 and buffer.readf32(weights, 4) == 1)
		assert(masks:Fill(part, 'Rock', 0.5, up))
		assert(math.abs(masks:GetArea(part, 'Rock') - 800) < 8, 'half of 1600 square metres')

		local names = masks:GetMasks()
		assert(#names == 2 and names[1] == 'Grass' and names[2] == 'Rock')
		assert(#masks:GetMasks(part) == 2 and #masks:GetPainted('Rock') == 1 and masks:GetPainted('Rock')[1] == part)
		assert(masks:SetMaskColor('Grass', Color3.new(1, 0, 0)))
		assert(masks:GetMaskColor('Grass') == Color3.new(1, 0, 0))

		local options = {Spacing = 1, Seed = 3, MaxSlope = 40, Min = Vector3.new(-20, -5, -20), Max = Vector3.new(20, 5, 20)}
		local points = masks:Scatter('Rock', options)
		assert(#points > 300 and #points < 550, 'about half of 0.53 a square metre, got ' .. #points)
		assert(points[1].Instance == part and points[1].Normal == up and #points[1].Key == 16)
		local packed = masks:ScatterBuffer('Rock', options, part)
		assert(packed.Count == #points and buffer.len(packed.Points) == packed.Count * 28)
		assert(buffer.readf32(packed.Points, 0) == points[1].Position.X)
		options.MaxPoints = 10
		assert(#masks:Scatter('Rock', options) == 10 and #masks:Scatter('Nobody') == 0)

		assert(masks:Clear(part, 'Rock') and not masks:Clear(part, 'Rock') and masks:Clear(part))
		local function refused(text, call, ...)
			local ok, why = pcall(call, masks, ...)
			assert(not ok and string.find(tostring(why), text, 1, true), text .. ' was expected, got ' .. tostring(why))
		end
		refused('needs a name', masks.Paint, part, up, 1, 1, '')
		refused('radius', masks.Paint, part, up, -1, 1, 'Grass')
		refused('strength', masks.Paint, part, up, 1, 2, 'Grass')
		refused("no option named 'Hardnes'", masks.Paint, part, up, 1, 1, 'Grass', {Hardnes = 1})
		refused("'Spacing' must be a number", masks.Scatter, 'Grass', {Spacing = 'far'})
		refused('0.05', masks.Scatter, 'Grass', {Spacing = 0.01})
		refused('can be painted', masks.Fill, Instance.new('Folder'), 'Grass')
	)");
}

TEST_CASE("JavaScript paints, asks and scatters", "[scripting][surface-masks]") {
	Store store = Fresh("mask_service_js");
	const auto runtime = MakeRuntime(store, Language::JavaScript);
	REQUIRE(runtime != nullptr);
	MustRun(*runtime, R"({
		const must = (ok, why) => { if (!ok) throw new Error(why); };
		const masks = game.GetService('MaskService');
		const up = Vector3.new(0, 1, 0);
		const part = Instance.new('Part');
		part.Size = Vector3.new(40, 2, 40);
		part.Anchored = true;
		part.Parent = workspace;
		must(masks.Paint(part, Vector3.new(0, 1, 0), 4, 1, 'Grass', {Hardness: 1}) === 1, 'paint');
		must(masks.Sample(part, 'Grass', Vector3.new(1, 1, 0), up) === 1, 'sample');
		must(masks.PaintStroke(null, [Vector3.new(8, 1, 0)], 2, 1, 'Grass') === 1, 'stroke');
		const weights = masks.SamplePoints(part, 'Grass', [up, Vector3.new(-15, 1, 0)], up);
		must(weights.byteLength === 8, 'two floats, got ' + weights.byteLength);
		must(masks.Fill(part, 'Rock', 1, up), 'fill');
		const options = {Spacing: 1, Seed: 3};
		const points = masks.Scatter('Rock', options);
		must(points.length > 750 && points.length < 950, 'points ' + points.length);
		must(points[0].Instance === part || points[0].Instance.Name === part.Name, 'instance');
		must(masks.ScatterBuffer('Rock', options).Count === points.length, 'packed');
		must(masks.GetMasks().join() === 'Grass,Rock', 'names');
		let why = '';
		try { masks.Scatter('Rock', {Space: 1}); } catch (error) { why = String(error); }
		must(why.includes("no option named 'Space'"), why);
	})");
}

TEST_CASE("a mask's changed signal names the instance once a barrier", "[scripting][surface-masks]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "Luau" : "JavaScript"));
		const bool luau = language == Language::Luau;
		Store store = Fresh("mask_service_signals");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		MustRun(
			*runtime,
			luau ? R"(
			workspace:SetAttribute('heard', '')
			local masks = game:GetService('MaskService')
			local part = Instance.new('Part')
			part.Name = 'Hill'
			part.Parent = workspace
			masks:GetMaskChangedSignal('Grass'):Connect(function(instance)
				workspace:SetAttribute('heard', workspace:GetAttribute('heard') .. (instance and instance.Name or 'gone') .. ';')
			end)
			masks:GetMaskChangedSignal('Rock'):Connect(function() workspace:SetAttribute('heard', 'wrong mask') end)
			masks:Fill(part, 'Grass', 0.5)
			masks:Fill(part, 'Grass')
			assert(workspace:GetAttribute('heard') == '', 'nothing fires before the barrier')
		)"
				 : R"({
			workspace.SetAttribute('heard', '');
			const masks = game.GetService('MaskService');
			const part = Instance.new('Part');
			part.Name = 'Hill';
			part.Parent = workspace;
			masks.GetMaskChangedSignal('Grass').Connect((instance) =>
				workspace.SetAttribute('heard', workspace.GetAttribute('heard') + (instance ? instance.Name : 'gone') + ';'));
			masks.GetMaskChangedSignal('Rock').Connect(() => workspace.SetAttribute('heard', 'wrong mask'));
			masks.Fill(part, 'Grass', 0.5);
			masks.Fill(part, 'Grass');
		})"
		);
		runtime->Heartbeat(1.0f / 60.0f);
		MustRun(
			*runtime,
			luau ? R"(
			assert(workspace:GetAttribute('heard') == 'Hill;', workspace:GetAttribute('heard'))
			workspace.Hill:Destroy()
		)"
				 : R"({
			if (workspace.GetAttribute('heard') !== 'Hill;') throw new Error(workspace.GetAttribute('heard'));
			workspace.FindFirstChild('Hill').Destroy();
		})"
		);
		runtime->Heartbeat(1.0f / 60.0f);
		runtime->Heartbeat(1.0f / 60.0f);
		MustRun(
			*runtime,
			luau ? R"(
			assert(workspace:GetAttribute('heard') == 'Hill;gone;', workspace:GetAttribute('heard'))
		)"
				 : R"({
			if (workspace.GetAttribute('heard') !== 'Hill;gone;') throw new Error(workspace.GetAttribute('heard'));
		})"
		);
	}
}
