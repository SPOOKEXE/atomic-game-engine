// Stacks of biomes as tables through `ScatterService`, in both languages: read, write, mix, take
// apart and ask, and what is refused.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>

TEST_SUITE_ID("engine.scripthost.scatterservice")
TEST_DEPENDS("engine.scene.scatterstyle")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	void MustRunScatter(Language language, const char *name, const char *source) {
		engine::scene::RegisterSceneClasses();
		const auto store = std::make_unique<Store>(name);
		engine::scene::InstallServices(*store);
		const auto runtime = MakeRuntime(*store, language);
		REQUIRE(runtime != nullptr);
		const bool ok = runtime->Run(source);
		INFO(runtime->LastError());
		REQUIRE(ok);
	}
}

TEST_CASE("Luau makes, mixes and asks a stack of biomes", "[scripting][scatter]") {
	MustRunScatter(Language::Luau, "scatter_service_luau", R"(
		local scatter = game:GetService('ScatterService')
		local presets = scatter:GetPresets()
		assert(#presets >= 8 and presets[1].Size > 0 and presets[1].Height > 0)
		for _, preset in presets do
			local text = scatter:Write(preset.Name)
			assert(scatter:Write(scatter:Read(text)) == text, preset.Name .. ' comes back the same')
		end

		-- What is left out has its default, and a choice is an enum, or the name of its member.
		local stack = scatter:Read({
			Layers = 32,
			Biomes = {{Name = 'Meadow', Noise = Enum.ShellNoise.Everywhere}, {Name = 'Path', In = 'Meadow', Noise = 'Ridges', Cover = 0.3, Claim = 1}},
			Pieces = {{Name = 'Grass', In = 'Meadow', Shape = Enum.ShellShape.Tuft, Tip = Color3.new(0.5, 0.25, 0), Show = false}},
		})
		assert(stack.Layers == 32 and stack.Fins == scatter:Read({}).Fins)
		assert(stack.Biomes[2].Noise == Enum.ShellNoise.Ridges and stack.Pieces[1].Shape == Enum.ShellShape.Tuft and stack.Biomes[2].In == 'Meadow' and stack.Biomes[1].In == nil)
		assert(stack.Pieces[1].Show == false and stack.Pieces[1].Tip.R == 0.5)
		assert(scatter:Write(stack) == 'scatter:layers=32|biome=Meadow;noise=Everywhere'
			.. '|biome=Path;in=Meadow;noise=Ridges;cover=0.3;claim=1'
			.. '|piece=Grass;in=Meadow;tip=0.5,0.25,0;show=0', scatter:Write(stack))

		-- A stack in a stack: the preset is one biome that lies in the meadow.
		local mixed = scatter:Add(stack, 'Mushroom glade', {Name = 'Fairy ring', In = 'Meadow', Scale = 0.25, Amount = 0.5})
		assert(#stack.Biomes == 2, 'the one given is left alone')
		local ring
		for _, biome in mixed.Biomes do
			if biome.Name == 'Fairy ring' then ring = biome end
		end
		assert(ring and ring.In == 'Meadow' and ring.Scale == 0.25 and ring.Amount == 0.5)
		local out = scatter:Take(mixed, 'Fairy ring')
		assert(#out.Pieces == #scatter:Read('Mushroom glade').Pieces, 'and it comes out whole')

		-- What a claimer takes, the ones before it do not have.
		local onPath, offPath = 0, 0
		for step = 0, 200 do
			local there = scatter:Sample(stack, Vector3.new(step * 0.173, 0, step * 0.311))
			assert(there.Meadow + there.Path <= 1.001 and there.Path >= 0)
			if there.Path > 0.9 then onPath += 1 elseif there.Path < 0.1 then offPath += 1 end
		end
		assert(onPath > 20 and offPath > 80, onPath .. ' on, ' .. offPath .. ' off')

		-- A part that wears one answers for places in the world, wherever it stands.
		local material = Instance.new('Material')
		material.Shader = 'engine.Scatter'
		material.Parent = workspace
		material:SetMaterialParameter('size', 2)
		material:SetMaterialTexture('scatter', scatter:Write(stack))
		local part = Instance.new('Part')
		part.Size = Vector3.new(20, 2, 20)
		part.Position = Vector3.new(30, 5, 0)
		part.Parent = workspace
		assert(scatter:GetBiomesAt(part, part.Position) == nil, 'it wears none yet')
		part.MaterialInstance = material
		local worn = scatter:GetBiomesAt(part, part.Position + Vector3.new(3, 1, 4), Vector3.new(0, 2, 0))
		local same = scatter:Sample(stack, Vector3.new(1.5, 0.5, 2))
		assert(math.abs(worn.Path - same.Path) < 1e-4 and math.abs(worn.Meadow - same.Meadow) < 1e-4)

		local function refused(text, call, ...)
			local ok, why = pcall(call, scatter, ...)
			assert(not ok and string.find(tostring(why), text, 1, true), text .. ' was expected, got ' .. tostring(why))
		end
		refused("no stack named 'Medow'", scatter.Read, 'Medow')
		refused("no field 'Covver'", scatter.Read, {Biomes = {{Name = 'A', Covver = 1}}})
		refused('must be a Color3', scatter.Read, {Pieces = {{Name = 'A', Tip = 1}}})
		refused("'Shape' must be an Enum.ShellShape: Tuft, Ring, Bloom, Cap, Dome, Scale", scatter.Write, {Pieces = {{Name = 'A', Shape = 1}}})
		refused('must be an Enum.ShellShape', scatter.Write, {Pieces = {{Name = 'A', Shape = 'tuft'}}})
		refused('must be an Enum.ShellShape', scatter.Write, {Pieces = {{Name = 'A', Shape = Enum.ShellNoise.Cells}}})
		refused("'Show' must be a boolean", scatter.Write, {Pieces = {{Name = 'A', Show = 'yes'}}})
		refused('must be a list', scatter.Write, {Biomes = {Name = 'A'}})
		refused("no biome 'Sea'", scatter.Take, stack, 'Sea')
		refused("no option named 'Skale'", scatter.Add, stack, 'Lawn', {Skale = 2})
		refused('Vector3 expected', scatter.Sample, stack, 3)
		refused('normal must not be zero', scatter.GetBiomesAt, part, part.Position, Vector3.new())
	)");
}

TEST_CASE("JavaScript makes, mixes and asks a stack of biomes", "[scripting][scatter]") {
	MustRunScatter(Language::JavaScript, "scatter_service_js", R"({
		const must = (ok, why) => { if (!ok) throw new Error(why); };
		const scatter = game.GetService('ScatterService');
		must(scatter.GetPresets().some((preset) => preset.Name === 'Meadow'), 'presets');
		const stack = scatter.Read({
			Biomes: [{Name: 'Meadow', Noise: Enum.ShellNoise.Everywhere}, {Name: 'Path', In: 'Meadow', Cover: 0.3, Claim: 1}],
			Pieces: [{Name: 'Grass', In: 'Meadow', Tip: Color3.new(0.5, 0.25, 0)}],
		});
		must(stack.Biomes[1].Cover > 0.29 && stack.Pieces[0].Shape === Enum.ShellShape.Tuft && stack.Pieces[0].Show === true, 'read');
		must(scatter.Write(scatter.Write(stack)) === scatter.Write(stack), 'write');
		const mixed = scatter.Add(stack, 'Lawn', {In: 'Path', Scale: 0.5});
		must(mixed.Biomes.length > 2 && stack.Biomes.length === 2, 'add');
		must(scatter.Take(mixed, 'Path').Biomes.length === mixed.Biomes.length - 1, 'take');
		must(scatter.Sample(stack, Vector3.new(1, 0, 1)).Meadow >= 0, 'sample');
		const part = Instance.new('Part');
		part.Parent = workspace;
		must(scatter.GetBiomesAt(part, part.Position) == null, 'none');
		let why = '';
		try { scatter.Read({Layerz: 3}); } catch (error) { why = String(error); }
		must(why.includes("no field 'Layerz'"), why);
	})");
}
