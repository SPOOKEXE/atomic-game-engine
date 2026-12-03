// What a method written once actually does, in both languages.
//
// **This suite is the reason the neutral layer is worth having.** One method
// table is only an improvement over two hand-written ones if something runs both
// VMs and compares the answers - otherwise it is a third place the same fact is
// written. What went before was exactly that failure without the table: Luau's
// instance methods numbered thirty and JavaScript's twenty-one, the pivot pair,
// the three tag calls and the four attribute calls were reachable from one
// language and not the other, and `mono.tools/bindings` declared every one of
// them in the TypeScript surface an author writes against.
//
// So every case here runs a real VM of each language rather than reading a
// table:
//
//   - every row in `NeutralInstanceMethods` must be a callable member in both
//   - the same script must produce the same answer in both
//   - a wrong argument must be refused by both
//
// **The answer crosses as `workspace.Name`, because a property is already
// neutral.** `Runtime::Run` reports whether a chunk ran and not what it
// evaluated to, so a value has to be written somewhere C++ can read it - and the
// property surface is the one channel this suite is not testing, which is what
// makes it usable as the wire.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/script/EcsInstanceMethods.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scripthost.scriptcall")
TEST_TIER("fast")

using engine::ecs::Store;
using engine::script::EcsInstanceMethods;
using engine::script::InstanceMethod;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::NeutralInstanceMethods;

TEST_CASE("generic GPU field authoring is transactional in both VMs", "[script][particles]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("scriptcall.gpu-field");
		const auto runtime = MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local field = Instance.new('GpuParticleField')
field.Name = 'GenericField'
field.Parent = workspace
field.Position = Vector3.new(7, 8, 9)
field.RequestedCount = 50000000
local samples = buffer.create(32)
buffer.writef32(samples, 0, 1)
buffer.writef32(samples, 4, 2)
buffer.writef32(samples, 8, 3)
buffer.writef32(samples, 12, 10)
buffer.writef32(samples, 16, 4)
buffer.writef32(samples, 20, 5)
buffer.writef32(samples, 24, 6)
buffer.writeu32(samples, 28, 2)
assert(field:SetSpawnSamples(samples))
assert(field:SetLayer(2, Color3.new(1, 0, 0), .3, 4, Vector3.new(0, -9.8, 0)))
assert(not field:SetSpawnSamples(buffer.create(31)))
buffer.writeu32(samples, 28, 3)
assert(not field:SetSpawnSamples(samples))
assert(not field:SetLayer(3, Color3.new(1, 0, 0), .3, 4, Vector3.zero))
assert(not field:SetLayer(2, Color3.new(1, 0, 0), 2, 4, Vector3.zero))
assert(not pcall(function() field:SetSpawnSamples(buffer.create(8193 * 32)) end))
assert(not workspace:SetSpawnSamples(buffer.create(0)))
)"
														: R"(
const field = Instance.new('GpuParticleField');
field.Name = 'GenericField';
field.Parent = workspace;
field.Position = Vector3.new(7, 8, 9);
field.RequestedCount = 50000000;
const samples = new ArrayBuffer(32), sampleView = new DataView(samples);
[1, 2, 3, 10, 4, 5, 6].forEach((value, index) => sampleView.setFloat32(index * 4, value, true));
sampleView.setUint32(28, 2, true);
if (!field.SetSpawnSamples(samples) || !field.SetLayer(2, Color3.new(1, 0, 0), .3, 4, Vector3.new(0, -9.8, 0))) throw new Error('valid GPU field refused');
if (field.SetSpawnSamples(new ArrayBuffer(31))) throw new Error('truncated sample accepted');
sampleView.setUint32(28, 3, true);
if (field.SetSpawnSamples(samples) || field.SetLayer(3, Color3.new(1, 0, 0), .3, 4, Vector3.zero) || field.SetLayer(2, Color3.new(1, 0, 0), 2, 4, Vector3.zero)) throw new Error('invalid authoring accepted');
let oversizedRefused = false;
try { field.SetSpawnSamples(new ArrayBuffer(8193 * 32)); } catch (_) { oversizedRefused = true; }
if (!oversizedRefused || workspace.SetSpawnSamples(new ArrayBuffer(0))) throw new Error('GPU field buffer boundary failed');
)";
		const bool ran = runtime->Run(source, "generic-gpu-field-parity");
		INFO(runtime->LastError());
		REQUIRE(ran);
		const auto entity = store.FindFirstChild(engine::scene::WorkspaceOf(store), "GenericField");
		const auto *field = store.Get<engine::scene::GpuParticleField>(entity);
		REQUIRE(field != nullptr);
		CHECK(field->RequestedCount == 50'000'000);
		REQUIRE(field->SpawnSamples.size() == 1);
		CHECK(field->SpawnSamples[0].Position == engine::core::Vector3{1, 2, 3});
		CHECK(field->SpawnSamples[0].Layer == 2);
		CHECK(field->Styles[2].Alpha == .3f);
		CHECK(field->Styles[2].Acceleration == engine::core::Vector3{0, -9.8f, 0});
		const auto before = engine::scene::GpuParticleDefinition(*field);
		store.SetAdoptOnly(true);
		const char *refusal = language == Language::Luau ? R"(
local held = workspace:FindFirstChild('GenericField')
assert(not pcall(function() held:SetSpawnSamples(buffer.create(0)) end))
assert(not pcall(function() held:SetLayer(0, Color3.new(0, 1, 0), .5, 2, Vector3.zero) end))
)"
														 : R"(
const held = workspace.FindFirstChild('GenericField');
let sharedSamplesRefused = false, sharedStyleRefused = false;
try { held.SetSpawnSamples(new ArrayBuffer(0)); } catch (_) { sharedSamplesRefused = true; }
try { held.SetLayer(0, Color3.new(0, 1, 0), .5, 2, Vector3.zero); } catch (_) { sharedStyleRefused = true; }
if (!sharedSamplesRefused || !sharedStyleRefused) throw new Error('adopted field edited');
)";
		REQUIRE(runtime->Run(refusal, "generic-gpu-field-replica-refusal"));
		CHECK(
			engine::scene::GpuParticleDefinition(*store.Get<engine::scene::GpuParticleField>(entity)) ==
			before
		);
	}
}

TEST_CASE("client-owned image and graph authoring works in both VMs", "[script][client-local][imagegraph]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("scriptcall.local-images");
		const auto workspace = engine::scene::InstallServices(store);
		const auto authorityImage =
			store.CreateInstance(engine::scene::EditableImageClass(), "AuthorityImage");
		const auto authorityGraph = store.CreateInstance(engine::scene::ImageGraphClass(), "AuthorityGraph");
		REQUIRE(store.SetParent(authorityImage, workspace));
		REQUIRE(store.SetParent(authorityGraph, workspace));
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfClient();
		store.SetAdoptOnly(true);
		const auto runtime = MakeRuntime(store, language, limits);
		const char *source = language == Language::Luau ? R"(
local image = Instance.new('EditableImage')
image.Name = 'LocalImage'
image.Parent = workspace
assert(image:Resize(1, 1))
local pixels = buffer.create(4)
buffer.writeu8(pixels, 0, 128)
buffer.writeu8(pixels, 3, 255)
assert(image:FromBuffer(pixels))
assert(image:FromBase64('gAAA/w==', 'rgba8'))
assert(buffer.readu8(image:ToBuffer(), 0) == 128)
assert(not image:FromBuffer(buffer.create(3)))
local graph = Instance.new('ImageGraph')
graph.Name = 'LocalGraph'
graph.Parent = workspace
graph.InstanceKey = 'viewer-graph'
graph.Graph = 'graphs/viewer.aimagegraph'
graph:SetInput('opacity', .5)
graph:SetInput('source', 'textures/cloud.atex')
assert(graph:GetInput('opacity') == .5)
assert(graph:GetImage() == 'imagegraph-instance://viewer-graph#image')
local field = Instance.new('GpuParticleField')
field.Name = 'LocalField'
field.Parent = workspace
local samples = buffer.create(32)
buffer.writef32(samples, 12, 10)
assert(field:SetSpawnSamples(samples))
assert(field:SetLayer(0, Color3.new(1, 0, 0), .5, 4, Vector3.zero))
assert(not pcall(function() workspace:FindFirstChild('AuthorityImage'):FromBuffer(pixels) end))
assert(not pcall(function() workspace:FindFirstChild('AuthorityGraph'):SetInput('opacity', .9) end))
)"
														: R"(
const image = Instance.new('EditableImage');
image.Name = 'LocalImage'; image.Parent = workspace;
if (!image.Resize(1, 1)) throw new Error('local resize refused');
const pixels = new Uint8Array([128, 0, 0, 255]);
if (!image.FromBuffer(pixels.buffer) || !image.FromBase64('gAAA/w==', 'rgba8')) throw new Error('local pixels refused');
if (new Uint8Array(image.ToBuffer())[0] !== 128 || image.FromBuffer(new ArrayBuffer(3))) throw new Error('local pixel transaction failed');
const graph = Instance.new('ImageGraph');
graph.Name = 'LocalGraph'; graph.Parent = workspace;
graph.InstanceKey = 'viewer-graph'; graph.Graph = 'graphs/viewer.aimagegraph';
graph.SetInput('opacity', .5); graph.SetInput('source', 'textures/cloud.atex');
if (graph.GetInput('opacity') !== .5 || graph.GetImage() !== 'imagegraph-instance://viewer-graph#image') throw new Error('local graph mismatch');
const field = Instance.new('GpuParticleField');
field.Name = 'LocalField'; field.Parent = workspace;
const samples = new ArrayBuffer(32); new DataView(samples).setFloat32(12, 10, true);
if (!field.SetSpawnSamples(samples) || !field.SetLayer(0, Color3.new(1, 0, 0), .5, 4, Vector3.zero)) throw new Error('local field authoring refused');
let imageRefused = false, graphRefused = false;
try { workspace.FindFirstChild('AuthorityImage').FromBuffer(pixels.buffer); } catch (_) { imageRefused = true; }
try { workspace.FindFirstChild('AuthorityGraph').SetInput('opacity', .9); } catch (_) { graphRefused = true; }
if (!imageRefused || !graphRefused) throw new Error('authority image or graph edited');
)";
		const bool ran = runtime->Run(source, "client-local-image-graph-authoring");
		INFO(runtime->LastError());
		REQUIRE(ran);
		const auto image = store.FindFirstChild(workspace, "LocalImage");
		const auto graph = store.FindFirstChild(workspace, "LocalGraph");
		const auto field = store.FindFirstChild(workspace, "LocalField");
		for (const auto instance : {image, graph, field}) {
			CHECK(Store::IsPredicted(instance));
			CHECK(store.Has<engine::ecs::ClientLocal>(instance));
		}
		CHECK(store.Get<engine::scene::EditableImage>(image)->Pixels == std::vector<uint8_t>{128, 0, 0, 255});
		CHECK(store.Get<engine::scene::ImageGraph>(graph)->Inputs.size() == 2);
		REQUIRE(store.Get<engine::scene::GpuParticleField>(field)->SpawnSamples.size() == 1);
		CHECK(store.Get<engine::scene::GpuParticleField>(field)->Styles[0].Alpha == .5f);
		CHECK(store.Get<engine::scene::EditableImage>(authorityImage)->Revision == 0);
		CHECK(store.Get<engine::scene::ImageGraph>(authorityGraph)->Inputs.empty());
	}
}

TEST_CASE("SetTileTextures writes a UDIM set into one MeshPart slot", "[script][udim]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("scriptcall.udim");
		const auto runtime = MakeRuntime(store, language);
		const bool ran = runtime->Run(
			language == Language::Luau
				? "local p = Instance.new('MeshPart'); p.Parent = workspace\n"
				  "p:SetTileTextures('NormalMap', { [1002] = 'editable-image://9', [1001] = 'body.1001' })\n"
				  "assert(p.NormalMap == 'udim:1001=body.1001|1002=editable-image://9')\n"
				  "assert(not pcall(function() p:SetTileTextures('NormalMap', { [7] = 'x' }) end))\n"
				  "assert(not pcall(function() p:SetTileTextures('Name', {}) end))\n"
				  "p:SetTileTextures('MaterialTexture0', { [1001] = 'thick.1001', [1007] = 'thick.1007' })\n"
				  "assert(p.MaterialTexture0 == 'udim:1001=thick.1001|1007=thick.1007')\n"
				  "p:SetTileTextures('MaterialTexture1', { [1002] = 'lobe.1002' })\n"
				  "assert(p.MaterialTexture1 == 'udim:1002=lobe.1002')\n"
				  "p:SetTileTextures('NormalMap', nil)\n"
				  "assert(not string.find(p.NormalMap or '', 'udim'))\n"
				: "const p = Instance.new('MeshPart'); p.Parent = workspace;\n"
				  "p.SetTileTextures('TextureID', { 1001: 'a', 1003: 'c' });\n"
				  "if (p.TextureID !== 'udim:1001=a|1003=c') throw new Error(p.TextureID);\n",
			"udim"
		);
		INFO(runtime->LastError());
		CHECK(ran);
	}
}

TEST_CASE("ReadImage returns a graph output's texels the same on every run", "[script][imagegraph]") {
	const std::string graphJson =
		R"({"version": 3, "precision": "byte", "parameters": [], "bindings": [], "nodes": [)"
		R"({"id": "pores", "kind": "image.voronoi", "inputs": [], "position": [0, 0], "properties": {)"
		R"("width": 32, "height": 16, "scale": 6, "randomness": 1, "feature": "f1", "seed": 4}},)"
		R"({"id": "uv", "kind": "image.mesh_attribute", "inputs": [], "position": [0, 0], "properties": {)"
		R"("width": 32, "height": 16, "mesh": "editable-mesh://7", "attribute": 1, "components": "xy",)"
		R"("tile_u": 0, "tile_v": 0, "minimum": 0, "maximum": 1, "padding": 2}}],)"
		R"("outputs": [{"name": "pores", "node": "pores", "space": "linear", "format": "rgba8"},)"
		R"({"name": "height", "node": "pores", "space": "linear", "format": "r16f"},)"
		R"({"name": "uv", "node": "uv", "space": "linear", "format": "rgba8"}]})";
	std::string quoted;
	for (const char character : graphJson)
		quoted += character == '"' ? std::string("\\\"") : std::string(1, character);
	engine::scene::RegisterSceneClasses();
	Store store("scriptcall.imagegraph.readback");
	const auto runtime = MakeRuntime(store, Language::Luau);
	const bool ran = runtime->Run(
		"local g = Instance.new('ImageGraph'); g.Parent = workspace; g.InstanceKey = 'skin'\n"
		"g:SetGraphDocument(\"" +
			quoted +
			"\")\n"
			"local first = g:ReadImage('pores')\n"
			"assert(buffer.len(first) == 32 * 16 * 4)\n"
			"assert(buffer.tostring(first) == buffer.tostring(g:ReadImage('pores')))\n"
			"assert(buffer.len(g:ReadImage('height')) == 32 * 16 * 2)\n"
			"assert(g:ReadImage('uv') == nil)\n"
			"local e = Instance.new('EditableImage'); e:Resize(2, 2)\n"
			"assert(buffer.len(e:ReadImage()) == 16)\n",
		"graph-readback"
	);
	INFO(runtime->LastError());
	CHECK(ran);
}

TEST_CASE("script-authored graph documents are admitted or refused at the call", "[script][imagegraph]") {
	// regionUV from an editable mesh drives voronoi pores, a ramp colours them and a
	// multiply blend lays them over a base colour; no cook or publish step.
	const std::string graphJson =
		R"({"version": 2, "parameters": [], "bindings": [], "nodes": [)"
		R"({"id": "uv", "kind": "image.mesh_attribute", "inputs": [], "position": [0, 0], "properties": {)"
		R"("width": 64, "height": 64, "mesh": "editable-mesh://7", "attribute": 1, "components": "xy",)"
		R"("tile_u": 0, "tile_v": 0, "minimum": 0, "maximum": 1, "padding": 2}},)"
		R"({"id": "pores", "kind": "image.voronoi", "inputs": ["uv"], "position": [0, 0], "properties": {)"
		R"("width": 64, "height": 64, "scale": 12, "randomness": 1, "feature": "f1", "seed": 4}},)"
		R"({"id": "tint", "kind": "image.ramp", "inputs": ["pores"], "position": [0, 0], "properties": {)"
		R"("factor": "red", "interpolation": "linear", "stops": [)"
		R"({"position": 0, "colour": [90, 40, 40, 255]}, {"position": 1, "colour": [255, 255, 255, 255]}]}},)"
		R"({"id": "base", "kind": "image.solid", "inputs": [], "position": [0, 0], "properties": {)"
		R"("width": 64, "height": 64, "colour": [220, 170, 150, 255]}},)"
		R"({"id": "skin", "kind": "image.blend", "inputs": ["base", "tint"], "position": [0, 0], "properties": {)"
		R"("opacity": 1, "mode": "multiply"}}],)"
		R"("outputs": [{"name": "albedo", "node": "skin", "space": "srgb"}]})";
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("scriptcall.imagegraph.document");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime->Run(
			language == Language::Luau ? "local g = Instance.new('ImageGraph'); g.Name = 'Skin';"
										 "g.Parent = workspace; g.InstanceKey = 'skin'"
									   : "{ const g = Instance.new('ImageGraph'); g.Name = 'Skin';"
										 "g.Parent = workspace; g.InstanceKey = 'skin'; }",
			"graph-document-setup"
		));
		const auto graph = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Skin");
		REQUIRE(graph != engine::ecs::NULL_ENTITY);
		std::string quoted;
		for (const char character : graphJson)
			quoted += character == '"' ? std::string("\\\"") : std::string(1, character);
		const std::string call =
			language == Language::Luau
				? "local g = workspace:FindFirstChild('Skin')\n"
				  "g:SetGraphDocument(\"" +
					  quoted +
					  "\")\n"
					  "assert(g:GetImage('albedo') == 'imagegraph-instance://skin#albedo')\n"
					  "assert(#g:GetGraphDocument() > 0)\n"
					  "assert(not pcall(function() g:SetGraphDocument('{\"version\": 2}') end))\n"
					  "assert(not pcall(function() g:SetGraphDocument((string.gsub(g:GetGraphDocument(), "
					  "'f1', 'f9'))) end))\n"
				: "const g = workspace.FindFirstChild('Skin');\n"
				  "g.SetGraphDocument(\"" +
					  quoted +
					  "\");\n"
					  "if (g.GetImage('albedo') !== 'imagegraph-instance://skin#albedo') throw new "
					  "Error('name');\n"
					  "let refused = false; try { g.SetGraphDocument('{\"version\": 2}'); } catch (_) { "
					  "refused = true; }\n"
					  "if (!refused) throw new Error('bad document admitted');\n";
		const bool ran = runtime->Run(call, "graph-document");
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(store.Get<engine::scene::ImageGraph>(graph)->Document == graphJson);
		REQUIRE(runtime->Run(
			language == Language::Luau ? "workspace:FindFirstChild('Skin'):SetGraphDocument(nil)"
									   : "workspace.FindFirstChild('Skin').SetGraphDocument(null);",
			"graph-document-clear"
		));
		CHECK(store.Get<engine::scene::ImageGraph>(graph)->Document.empty());
	}
}

TEST_CASE(
	"live image graph methods preserve typed inputs and stable names in both VMs", "[script][imagegraph]"
) {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("scriptcall.imagegraph");
		const auto runtime = MakeRuntime(store, language);
		const std::string source = language == Language::Luau ? R"(
local graph = Instance.new('ImageGraph')
graph.Name = 'LiveGraph'
graph.Parent = workspace
graph.InstanceKey = 'script-weather'
graph.Graph = 'graphs/weather.aimagegraph'
graph:SetInput('opacity', .5)
graph:SetInput('opacity', .5)
graph:SetInput('enabled', true)
graph:SetInput('tint', Color3.fromRGB(128, 64, 32))
graph:SetInput('source', 'textures/cloud.png')
graph:SetInput('temporary', 1)
graph:SetInput('temporary', nil)
graph:SetInput('temporary', nil)
assert(graph:GetInput('opacity') == .5)
assert(graph:GetInput('enabled') == true)
assert(graph:GetInput('source') == 'textures/cloud.png')
assert(math.abs(graph:GetInput('tint').R - Color3.fromRGB(128, 64, 32).R) < 1e-6)
assert(graph:GetInput('temporary') == nil)
assert(graph:GetImage() == 'imagegraph-instance://script-weather#image')
assert(graph:GetImage('mask') == 'imagegraph-instance://script-weather#mask')
)"
															  : R"(
let graph = Instance.new('ImageGraph');
graph.Name = 'LiveGraph';
graph.Parent = workspace;
graph.InstanceKey = 'script-weather';
graph.Graph = 'graphs/weather.aimagegraph';
graph.SetInput('opacity', .5);
graph.SetInput('opacity', .5);
graph.SetInput('enabled', true);
graph.SetInput('tint', Color3.fromRGB(128, 64, 32));
graph.SetInput('source', 'textures/cloud.png');
graph.SetInput('temporary', 1);
graph.SetInput('temporary', null);
graph.SetInput('temporary', null);
if (graph.GetInput('opacity') !== .5 || graph.GetInput('enabled') !== true ||
    graph.GetInput('source') !== 'textures/cloud.png' || graph.GetInput('temporary') !== null ||
    Math.abs(graph.GetInput('tint').R - Color3.fromRGB(128, 64, 32).R) > 1e-6 ||
    graph.GetImage() !== 'imagegraph-instance://script-weather#image' ||
    graph.GetImage('mask') !== 'imagegraph-instance://script-weather#mask') throw new Error('graph mismatch');
)";
		const bool ran = runtime->Run(source, "imagegraph-parity");
		INFO(runtime->LastError());
		REQUIRE(ran);
		const auto entity = store.FindFirstChild(engine::scene::WorkspaceOf(store), "LiveGraph");
		const auto *graph = store.Get<engine::scene::ImageGraph>(entity);
		REQUIRE(graph != nullptr);
		CHECK(graph->Revision == 8);
		CHECK(graph->Inputs.size() == 4);
		engine::scene::ImageGraphInput tint;
		REQUIRE(engine::scene::GetImageGraphInput(store, entity, engine::core::Name("tint"), tint));
		CHECK(tint.Colour == std::array<uint8_t, 4>{128, 64, 32, 255});
		const auto before = graph->Revision;
		const std::string receiver = language == Language::Luau
										 ? "local graph = workspace:FindFirstChild('LiveGraph')\n"
										 : "var held = workspace.FindFirstChild('LiveGraph');\n";
		const std::string object = language == Language::Luau ? "graph:" : "held.";
		CHECK_FALSE(runtime->Run(receiver + object + "SetInput('opacity', 1 / 0)", "imagegraph-nonfinite"));
		CHECK(store.Get<engine::scene::ImageGraph>(entity)->Revision == before);
		CHECK_FALSE(runtime->Run(
			receiver + object + "SetInput('opacity', Instance.new('Part'))", "imagegraph-unsupported"
		));
		CHECK(store.Get<engine::scene::ImageGraph>(entity)->Revision == before);
		store.SetAdoptOnly(true);
		CHECK_FALSE(
			runtime->Run(receiver + object + "SetInput('opacity', .9)", "imagegraph-replica-refusal")
		);
		CHECK(store.Get<engine::scene::ImageGraph>(entity)->Revision == before);
	}
}

namespace {
	const std::vector<Language> LANGUAGES = {Language::Luau, Language::JavaScript};

	Store Fresh(const char *name) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();

		// **The whole class tree and not only the core of it**, which
		// `EnsureClassTree` is: `ShaderScript` and the rest arrive through
		// `RegisterSceneClasses`, and a case naming one of them without this gets
		// "not a registered class" - a chunk that fails for a reason that has
		// nothing to do with what it was asserting. Registration is process-wide
		// and idempotent, so the cost is a compare after the first call.
		engine::scene::RegisterSceneClasses();
		return Store(name);
	}

	// `a:b(...)` in Luau and `a.b(...)` in JavaScript.
	//
	// **The whole of what differs between the two halves of most cases below**,
	// which is the point: a method that is written once is called almost the same
	// way, so a case can be one string with one substitution rather than two
	// scripts somebody has to keep in step.
	std::string Send(Language language, std::string_view receiver, std::string_view call) {
		return std::string(receiver) + (language == Language::Luau ? ":" : ".") + std::string(call) + "\n";
	}

	// `local x = ...` and `let x = ...`.
	std::string Let(Language language, std::string_view name, std::string_view value) {
		return (language == Language::Luau ? "local " : "let ") + std::string(name) + " = " +
			   std::string(value) + "\n";
	}

	// `x == nil` and `x === null`.
	//
	// The two spellings of "nothing", which the adapters are deliberately
	// different about: Luau answers `nil` and JavaScript answers `null` rather
	// than `undefined`, matching every other instance method in each language.
	std::string IsNil(Language language, std::string_view expression) {
		return std::string(expression) + (language == Language::Luau ? " == nil" : " === null");
	}

	// Writes one value where the test can read it.
	std::string Say(Language language, std::string_view expression) {
		const std::string text = language == Language::Luau ? "tostring(" : "String(";
		return "workspace.Name = " + text + std::string(expression) + ")\n";
	}

	// A fresh part, which almost every case starts with.
	std::string APart(Language language) {
		return Let(language, "part", "Instance.new('Part')");
	}

	// One value as text: `tostring(x)` and `String(x)`.
	//
	// **Needed where `Cat` is not enough**, which is a boolean: JavaScript
	// concatenates one straight into a string and Luau refuses to.
	std::string Text(Language language, const std::string &expression) {
		return (language == Language::Luau ? "tostring(" : "String(") + expression + ")";
	}

	// Several expressions joined into one string, in each language's operator.
	//
	// **`..` and `+`, which is the second thing after `:` and `.` that a case
	// cannot spell once.** Writing the two halves out instead is how a probe
	// ends up asserting two different scripts.
	std::string Cat(Language language, std::initializer_list<std::string> parts) {
		const std::string glue = language == Language::Luau ? " .. " : " + ";
		std::string joined;
		for (const std::string &part : parts) {
			joined += joined.empty() ? part : glue + part;
		}
		return joined;
	}

	// What a case needs in the world before its chunk runs.
	//
	// **A callback rather than a fixture, because the service cases each want a
	// different world**: a mesh catalogue, a key held down, an input state that
	// is simply absent. Empty for every instance-method case, which is the
	// majority.
	using Setup = std::function<void(Store &)>;

	// Runs a chunk in one language and hands back what `Say` wrote.
	//
	// @param language Which VM.
	// @param source   The chunk.
	// @param beats    How many heartbeats to pump afterwards, for a case whose
	//        answer is delivered at a barrier rather than written on the spot.
	// @param setup    What the world holds before the chunk runs.
	std::string Answer(Language language, const std::string &source, int beats = 0, const Setup &setup = {}) {
		Store store = Fresh("scriptcall");

		// **Before the runtime, not after.** `MakeRuntime` installs the services
		// against this store, and a resource a service reads at install time
		// would otherwise arrive too late - `OpenWorkspace` is the one that
		// already depends on the order.
		if (setup) {
			setup(store);
		}

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		// **Held before the chunk runs, because the chunk renames it.**
		// `scene::WorkspaceOf` resolves by *class* since v0.17, so a rename no
		// longer strands it - but holding the handle is still what makes the
		// answer readable without asking a renamed world for a name it no longer
		// has. Until that fix this was load-bearing for a worse reason: the
		// lookup was by name, so asking afterwards found nothing and
		// `InstallServices` helpfully minted a second Workspace.
		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);

		INFO(source);
		const bool ok = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ok);

		for (int beat = 0; beat < beats; beat++) {
			// **The store's own boundary before the runtime's**, which is what
			// `World::Tick` does around a real one. A *property* change reaches
			// `ChangeQueue` through `Store::OnChangedComponent`, and that fires at
			// `FlushSignals` - so without this a `GetPropertyChangedSignal` case
			// beats with an empty queue and reads as a signal that never fires.
			// An attribute needs none of it, which is why the cases here got by
			// without it until a property one arrived.
			store.FlushSignals();

			const bool beaten = runtime->Heartbeat(1.0f / 60.0f);
			INFO(runtime->LastError());
			REQUIRE(beaten);
		}

		return std::string(store.InstanceNameOf(workspace).Text());
	}

	// One parity case: what to run, and what both languages must say.
	struct ParityCase {
		const char *Name;

		// Built per language, because a few of them genuinely differ - counting
		// a map's keys is a `for` loop in one and `Object.keys` in the other.
		// What is asserted is the *answer*, never the spelling.
		std::function<std::string(Language)> Body;

		const char *Expected;

		// Beats to pump before reading, for a signal that lands at a barrier.
		int Beats = 0;

		// What the world holds first, for a case that reads one.
		//
		// **Defaulted rather than left to the aggregate**: most rows stop
		// before it, and `-Wmissing-field-initializers` is fatal under the `ci`
		// preset. An empty `Setup` is "the world starts as it comes", which is
		// what a row omitting it already means.
		Setup World = {};
	};

	// Runs one case in both languages and asserts they agree with each other and
	// with the literal.
	//
	// **Both, and the literal is not redundant**: two languages that are broken
	// identically agree, and agreeing is exactly what this suite is for.
	void Both(const ParityCase &probe) {
		INFO(probe.Name);

		const std::string luau = Answer(Language::Luau, probe.Body(Language::Luau), probe.Beats, probe.World);
		const std::string javascript =
			Answer(Language::JavaScript, probe.Body(Language::JavaScript), probe.Beats, probe.World);

		INFO(luau);
		INFO(javascript);
		CHECK(luau == javascript);
		CHECK(luau == std::string(probe.Expected));
	}

	// `a:b(...)` and `a.b(...)` as an **expression** rather than a statement,
	// which is what `Say` needs and `Send` is not.
	std::string Call(Language language, std::string_view receiver, std::string_view call) {
		return std::string(receiver) + (language == Language::Luau ? ":" : ".") + std::string(call);
	}

	// How many entries a list has, in each language's own spelling.
	std::string Length(Language language, const std::string &expression) {
		return language == Language::Luau ? "#(" + expression + ")" : "(" + expression + ").length";
	}

	// The first entry of a list.
	//
	// **The one thing about a list the two languages genuinely disagree on**, and
	// it is deliberate on both sides: a Luau array is one-based because `#` and
	// `ipairs` mean one-based, and a JavaScript one is a real `Array`.
	std::string First(Language language, const std::string &expression) {
		return "(" + expression + ")" + (language == Language::Luau ? "[1]" : "[0]");
	}

	// Two meshes in the catalogue, one of which sorts first.
	void TwoMeshes(Store &store) {
		REQUIRE(engine::scene::RecordMesh(store, engine::core::Name("props/zebra.amesh"), 7));
		REQUIRE(engine::scene::RecordMesh(store, engine::core::Name("props/anvil.amesh"), 3));
	}

	void Particles(Store &store) {
		engine::effects::RegisterEffectClasses();
		REQUIRE(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")).IsValid());
		engine::effects::InstallParticles(store, 128);
	}

	// One key held down, so the first beat is its press edge.
	void KeyHeld(Store &store) {
		engine::scene::InputState input;
		input.Down.Set(engine::scene::KeyCode::E, true);
		store.SetResource(input);
	}

	// A world with a window, which is what a client's holds and a headless
	// server's does not.
	//
	// **Both resources, because `UserInputService` reads two.** The pointer and
	// the device flags come off `scene::InputState`; `MouseDeltaSensitivity` is
	// the camera controller's own number under Roblox's name, so a world without
	// one answers the default and drops a write.
	void Windowed(Store &store) {
		engine::scene::InputState input;
		input.MousePosition = engine::core::Vector2{12.0f, 34.0f};
		store.SetResource(input);
		store.SetResource(engine::scene::CameraController{});
	}

	// One key down, one button down and a pointer that moved, so the first beat
	// carries a key edge, a button edge and a motion report.
	void OneOfEverything(Store &store) {
		engine::scene::InputState input;
		input.Down.Set(engine::scene::KeyCode::E, true);
		input.Buttons = 1u << static_cast<uint8_t>(engine::scene::MouseButton::Left);
		input.MousePosition = engine::core::Vector2{12.0f, 34.0f};
		input.MouseDelta = engine::core::Vector2{3.0f, 4.0f};
		store.SetResource(input);
	}

	void ControllerConnected(Store &store) {
		Windowed(store);
		engine::scene::ControllerState controllers;
		auto &slot = controllers.Slots[0];
		slot.Connected = true;
		slot.Mapped = true;
		slot.Buttons = 1u << static_cast<uint8_t>(engine::scene::ControllerButton::A);
		slot.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftX)] = 0.75f;
		store.SetResource(controllers);
	}

	// A window that has just regained focus, which is a `PreviousFocused` of
	// false and a `Focused` of true - an edge and not a state.
	void FocusRegained(Store &store) {
		engine::scene::InputState input;
		input.Focused = true;
		input.PreviousFocused = false;
		store.SetResource(input);
	}

	// `local X = game:GetService('X')`, which is how a Roblox script reaches one.
	//
	// @param language Which VM.
	// @param name     The service, and the local it lands in.
	std::string AService(Language language, std::string_view name) {
		const std::string colon = language == Language::Luau ? ":" : ".";
		return Let(language, name, "game" + colon + "GetService('" + std::string(name) + "')");
	}

	// Two expressions as `"<left>/<right>"`, so one case can assert two answers.
	//
	// **Each half is stringified rather than the whole**, and both reasons are
	// Luau's: `..` refuses a boolean and a nil outright, and it binds tighter than
	// `==` - so a bare `a .. '/' .. b == nil` is a concatenation error *and* the
	// wrong precedence. Wrapping each side settles both, and costs the JavaScript
	// spelling nothing it was not already doing.
	std::string Join(Language language, std::string_view left, std::string_view right) {
		const std::string open = language == Language::Luau ? "tostring(" : "String(";
		const std::string glue = language == Language::Luau ? " .. '/' .. " : " + '/' + ";
		return open + std::string(left) + ")" + glue + open + std::string(right) + ")";
	}
}

TEST_CASE("every shared Instance method is a member in both languages", "[scripting][scriptcall]") {
	// **The structural half, and the one that would have caught the drift.** A
	// method missing from a language is `undefined` in JavaScript and a missing
	// member in Luau, and neither says anything until a script reaches it - which
	// is how nine methods stayed absent from one VM across two versions with the
	// type declarations claiming all nine.
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall_members");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		auto requireMember = [&](const char *rawName) {
			// **No local, because every JavaScript chunk shares one global
			// scope** - a second `let part` in the same VM is a `SyntaxError`
			// before a line of it runs, which would fail this case for a reason
			// that has nothing to do with the method being asked about.
			const std::string name(rawName);
			const std::string subject = "Instance.new('Part')." + name;
			const std::string source =
				language == Language::Luau
					? "assert(type(" + subject + ") == 'function', '" + name + " is missing')\n"
					: "if (typeof " + subject + " !== 'function') { throw new Error('" + name +
						  " is missing') }\n";

			INFO(rawName);
			const bool ok = runtime->Run(source.c_str());
			INFO(runtime->LastError());
			CHECK(ok);
		};

		for (const InstanceMethod &method : NeutralInstanceMethods()) {
			requireMember(method.Name);
		}
		for (const auto &method : EcsInstanceMethods()) {
			requireMember(method.Name);
		}
	}
}

TEST_CASE("a neutral method answers the same in both languages", "[scripting][scriptcall]") {
	// **The case that matters most.** Everything else about the layer is
	// arrangement; this is the property it exists to buy, and it is asserted
	// against a literal as well as against the other language so that a method
	// broken identically in both still fails.
	const std::vector<ParityCase> CASES = {
		{"ParticleEmitter accepts one-shot bursts and clearing",
		 [](Language language) {
			 return Let(language, "emitter", "Instance.new('ParticleEmitter')") +
					"emitter.Enabled = false\n" + Send(language, "emitter", "Emit(7)") +
					Send(language, "emitter", "Clear()") + Say(language, "emitter.Enabled");
		 },
		 "false",
		 0,
		 Particles},

		{"GetPivot reads a placement",
		 [](Language language) {
			 return APart(language) + "part.Position = Vector3.new(3, 4, 5)\n" +
					Say(language,
						language == Language::Luau ? "part:GetPivot().Position.X"
												   : "part.GetPivot().Position.X");
		 },
		 "3"},

		{"PivotTo writes one",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "PivotTo(CFrame.new(1, 2, 3))") +
					Say(language, "part.Position.Y");
		 },
		 "2"},

		{"BulkMoveTo places every part in the list",
		 [](Language language) {
			 // **Two parts and two calls.** The second call proves the runtime's
			 // retained marshalling buffers are cleared and refilled rather than
			 // handing the first batch back again. The sum also catches a length
			 // or off-by-one bug that placed only the first part.
			 const bool luau = language == Language::Luau;
			 const std::string parts = luau ? "{part, other}" : "[part, other]";
			 const std::string frames = luau ? "{CFrame.new(0, 2, 0), CFrame.new(0, 5, 0)}"
											 : "[CFrame.new(0, 2, 0), CFrame.new(0, 5, 0)]";
			 const std::string next = luau ? "{CFrame.new(0, 7, 0), CFrame.new(0, 11, 0)}"
										   : "[CFrame.new(0, 7, 0), CFrame.new(0, 11, 0)]";

			 return APart(language) + Let(language, "other", "Instance.new('Part')") +
					Send(language, "workspace", "BulkMoveTo(" + parts + ", " + frames + ")") +
					Send(language, "workspace", "BulkMoveTo(" + parts + ", " + next + ")") +
					Say(language, "part.Position.Y + other.Position.Y");
		 },
		 "18"},

		{"BulkPivotTo respects the offset",
		 [](Language language) {
			 // The single-instance pair's own difference, over a list: a part
			 // with no `Pivot` is its own handle, so this is `BulkMoveTo`'s
			 // answer - and a version that quietly called the wrong one of the
			 // two would still pass. What it pins is that the method exists and
			 // moves, which is what a batch for models needs.
			 const bool luau = language == Language::Luau;
			 const std::string parts = luau ? "{part}" : "[part]";
			 const std::string targets = luau ? "{CFrame.new(0, 9, 0)}" : "[CFrame.new(0, 9, 0)]";

			 return APart(language) +
					Send(language, "workspace", "BulkPivotTo(" + parts + ", " + targets + ")") +
					Say(language, "part.Position.Y");
		 },
		 "9"},

		{"AddTag answers whether it took",
		 [](Language language) {
			 return APart(language) +
					Say(language, language == Language::Luau ? "part:AddTag('door')" : "part.AddTag('door')");
		 },
		 "true"},

		{"HasTag finds one that was added",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "AddTag('door')") +
					Say(language, language == Language::Luau ? "part:HasTag('door')" : "part.HasTag('door')");
		 },
		 "true"},

		{"RemoveTag takes it back",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "AddTag('door')") +
					Send(language, "part", "RemoveTag('door')") +
					Say(language, language == Language::Luau ? "part:HasTag('door')" : "part.HasTag('door')");
		 },
		 "false"},

		{"an attribute round-trips as a number",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "SetAttribute('Health', 75)") +
					Say(language,
						language == Language::Luau ? "part:GetAttribute('Health')"
												   : "part.GetAttribute('Health')");
		 },
		 "75"},

		{"as a string",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "SetAttribute('Faction', 'red')") +
					Say(language,
						language == Language::Luau ? "part:GetAttribute('Faction')"
												   : "part.GetAttribute('Faction')");
		 },
		 "red"},

		{"as a boolean",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "SetAttribute('Alive', true)") +
					Say(language,
						language == Language::Luau ? "part:GetAttribute('Alive')"
												   : "part.GetAttribute('Alive')");
		 },
		 "true"},

		{"and as a datatype",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "SetAttribute('Home', Vector3.new(1, 2, 3))") +
					Say(language,
						language == Language::Luau ? "part:GetAttribute('Home').Z"
												   : "part.GetAttribute('Home').Z");
		 },
		 "3"},

		{"an attribute nobody set is nothing",
		 [](Language language) {
			 return APart(language) + Say(language,
										  IsNil(
											  language,
											  language == Language::Luau ? "part:GetAttribute('Health')"
																		 : "part.GetAttribute('Health')"
										  ));
		 },
		 "true"},

		// **The optional argument, which is the one shape `IsNil` exists for.**
		// `SetAttribute(name)` and `SetAttribute(name, nil)` both remove, and an
		// adapter that read a missing argument as anything else would make the
		// first of the two silently do nothing.
		{"an omitted value removes",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "SetAttribute('Health', 75)") +
					Send(language, "part", "SetAttribute('Health')") +
					Say(language,
						IsNil(
							language,
							language == Language::Luau ? "part:GetAttribute('Health')"
													   : "part.GetAttribute('Health')"
						));
		 },
		 "true"},

		{"GetAttributes answers every name",
		 [](Language language) {
			 const std::string set = Send(language, "part", "SetAttribute('a', 1)") +
									 Send(language, "part", "SetAttribute('b', 2)");
			 if (language == Language::Luau) {
				 return APart(language) + set +
						"local all = part:GetAttributes()\n"
						"local seen = 0\n"
						"for _ in pairs(all) do seen += 1 end\n" +
						Say(language, "seen");
			 }
			 return APart(language) + set + "let all = part.GetAttributes()\n" +
					Say(language, "Object.keys(all).length");
		 },
		 "2"},

		// **The empty return, which is its own case rather than a corollary.** A
		// map built and never filled is where a `nullptr` for "nothing" would
		// surface, and it is what a script iterating an untouched instance gets.
		{"GetAttributes on an instance with none is empty",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return APart(language) +
						"local seen = 0\n"
						"for _ in pairs(part:GetAttributes()) do seen += 1 end\n" +
						Say(language, "seen");
			 }
			 return APart(language) + Say(language, "Object.keys(part.GetAttributes()).length");
		 },
		 "0"},

		// **The signal, which is the return the two VMs build differently.** One
		// mints a tagged userdata and the other an object of a registered class,
		// and what has to be the same is that both name the entry in one
		// `SignalTable` and are delivered by one barrier.
		{"GetAttributeChangedSignal delivers at the barrier",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return APart(language) + "part.Parent = workspace\n"
										  "part:GetAttributeChangedSignal('Score'):Connect(function()\n"
										  "	workspace.Name = 'fired'\n"
										  "end)\n"
										  "part:SetAttribute('Score', 1)\n";
			 }
			 return APart(language) + "part.Parent = workspace\n"
									  "part.GetAttributeChangedSignal('Score').Connect(function () {\n"
									  "	workspace.Name = 'fired'\n"
									  "})\n"
									  "part.SetAttribute('Score', 1)\n";
		 },
		 "fired",
		 1},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("the player pair answers the same in both languages", "[scripting][scriptcall]") {
	// **The first two methods written *only* once**, where the nine before them
	// were migrations of code that already existed twice. `Players:
	// GetPlayerFromCharacter` and `Player:LoadCharacter` have never had a
	// per-language binding and now never will.
	//
	// Its own case rather than rows in the parity list above, because both need
	// a player in the world first and that setup is three lines neither of the
	// others wants.
	const std::vector<ParityCase> PROBES = {
		{"a fresh player has no body",
		 [](Language language) {
			 return Let(language,
						"players",
						"game" + std::string(language == Language::Luau ? ":" : ".") +
							"GetService('Players')") +
					Say(language, IsNil(language, "players.LocalPlayer"));
		 },
		 "true"},

		{"a body knows whose it is",
		 [](Language language) {
			 // **The round trip is the assertion.** `LoadCharacter` hands back
			 // the model and `GetPlayerFromCharacter` hands the player back, so
			 // the two are each other's inverse or this says false.
			 const std::string colon = language == Language::Luau ? ":" : ".";
			 return Let(language, "players", "game" + colon + "GetService('Players')") +
					Let(language, "who", "Instance.new('Player')") + "who.Parent = players\n" +
					Let(language, "body", "who" + colon + "LoadCharacter()") +
					// **`Equals` and not `==`**, which is the whole reason that
					// method now exists: JavaScript builds a fresh handle per
					// call, so `===` on two handles to one player is always
					// false. The first version of this case used `==` and caught
					// exactly that.
					Say(language, "who" + colon + "Equals(who" + colon + "GetPlayerFromCharacter(body))");
		 },
		 "true"},

		{"a model nobody drives belongs to nobody",
		 [](Language language) {
			 // **Nil for an NPC, which is Roblox's answer too**, and the reason
			 // `Character::Owner` is read rather than every player being walked.
			 const std::string colon = language == Language::Luau ? ":" : ".";
			 return Let(language, "loose", "Instance.new('Model')") +
					Say(language, IsNil(language, "loose" + colon + "GetPlayerFromCharacter(loose)"));
		 },
		 "true"},
	};

	for (const ParityCase &probe : PROBES) {
		INFO(probe.Name);
		const std::string luau = Answer(Language::Luau, probe.Body(Language::Luau), probe.Beats);
		const std::string javascript =
			Answer(Language::JavaScript, probe.Body(Language::JavaScript), probe.Beats);

		INFO(luau);
		INFO(javascript);
		CHECK(luau == javascript);
		CHECK(luau == std::string(probe.Expected));
	}
}

namespace {
	// A furnished world holding one occupant, with a template in each of the
	// three containers a `Starter*` service copies from.
	//
	// **Through `scene::AddPlayer` rather than `Instance.new('Player')`**,
	// because the containers and the two join-time copies are what that function
	// *is*: a player parented in by hand is a row with nothing under it, which is
	// exactly the state the pipeline exists to stop a host reaching.
	void OneOccupant(Store &store) {
		engine::scene::RegisterSceneClasses();
		REQUIRE(engine::scene::InstallServices(store) != engine::ecs::NULL_ENTITY);

		const auto plain = engine::ecs::Classes::Find(engine::core::Name("Instance"));
		const engine::ecs::Entity starterPlayer = store.FindFirstRoot("StarterPlayer");

		store.SetParent(
			store.CreateInstance(plain, "CameraScript"),
			store.FindFirstChild(starterPlayer, "StarterPlayerScripts")
		);
		store.SetParent(
			store.CreateInstance(plain, "Animate"),
			store.FindFirstChild(starterPlayer, "StarterCharacterScripts")
		);
		store.SetParent(store.CreateInstance(plain, "Sword"), store.FindFirstRoot("StarterPack"));

		// Local, so `Players.LocalPlayer` answers - the probe below is the other
		// half of the one three cases up, which asserts it is nil where nobody
		// is looking.
		REQUIRE(engine::scene::AddPlayer(store, "Ada", true, 99) != engine::ecs::NULL_ENTITY);
	}
}

TEST_CASE("the whole player surface answers the same in both languages", "[scripting][scriptcall]") {
	// **Every member the join pipeline added, read through a real VM of each
	// language.** A property is neutral by construction and a method is neutral
	// because `ScriptMethods.cpp` is one table - but "by construction" is what
	// the twenty-one hand-written JavaScript methods were also said to be, so
	// this runs both and compares.
	const auto players = [](Language language) {
		return Let(language, "players", Call(language, "game", "GetService('Players')"));
	};

	const auto ada = [&](Language language) {
		return players(language) + Let(language, "ada", "players.LocalPlayer");
	};

	const std::vector<ParityCase> PROBES = {
		{"the service carries its four settings",
		 [&](Language language) {
			 return players(language) + Say(language,
											Cat(language,
												{"players.MaxPlayers",
												 "'/'",
												 "players.NumPlayers",
												 "'/'",
												 "players.RespawnTime",
												 "'/'",
												 Text(language, "players.CharacterAutoLoads")}));
		 },
		 "50/1/5/true",
		 0,
		 OneOccupant},

		{"the occupant carries an identity",
		 [&](Language language) {
			 return ada(language) + Say(language,
										Cat(language,
											{"ada.Name",
											 "'/'",
											 "ada.DisplayName",
											 "'/'",
											 "ada.UserId",
											 "'/'",
											 "ada.RespawnTime"}));
		 },
		 "Ada/Ada/99/5",
		 0,
		 OneOccupant},

		{"the four containers are reachable by name",
		 [&](Language language) {
			 return ada(language) + Say(language,
										Cat(language,
											{"ada.PlayerGui.Name",
											 "'/'",
											 "ada.PlayerScripts.Name",
											 "'/'",
											 "ada.Backpack.Name",
											 "'/'",
											 "ada.StarterGear.Name"}));
		 },
		 "PlayerGui/PlayerScripts/Backpack/StarterGear",
		 0,
		 OneOccupant},

		{"the join copied the scripts and the gear, and left the backpack empty",
		 [&](Language language) {
			 return ada(language) +
					Say(language,
						Cat(language,
							{Call(language, "ada.PlayerScripts", "FindFirstChild('CameraScript')") + ".Name",
							 "'/'",
							 Call(language, "ada.StarterGear", "FindFirstChild('Sword')") + ".Name",
							 "'/'",
							 Length(language, Call(language, "ada.Backpack", "GetChildren()"))}));
		 },
		 "CameraScript/Sword/0",
		 0,
		 OneOccupant},

		{"a spawn copies the character scripts and fills the backpack",
		 [&](Language language) {
			 return ada(language) + Let(language, "body", Call(language, "ada", "LoadCharacter()")) +
					Say(language,
						Cat(language,
							{Call(language, "body", "FindFirstChild('Animate')") + ".Name",
							 "'/'",
							 Call(language, "ada.Backpack", "FindFirstChild('Sword')") + ".Name"}));
		 },
		 "Animate/Sword",
		 0,
		 OneOccupant},

		{"the service lists and finds its occupants",
		 [&](Language language) {
			 return players(language) +
					Say(language,
						Cat(language,
							{Length(language, Call(language, "players", "GetPlayers()")),
							 "'/'",
							 First(language, Call(language, "players", "GetPlayers()")) + ".Name",
							 "'/'",
							 Call(language, "players", "GetPlayerByUserId(99)") + ".Name"}));
		 },
		 "1/Ada/Ada",
		 0,
		 OneOccupant},

		{"a number nobody holds is nil rather than an error",
		 [&](Language language) {
			 return players(language) +
					Say(language, IsNil(language, Call(language, "players", "GetPlayerByUserId(7)")));
		 },
		 "true",
		 0,
		 OneOccupant},

		{"LocalPlayer is whoever this host is looking through",
		 [&](Language language) { return players(language) + Say(language, "players.LocalPlayer.Name"); },
		 "Ada",
		 0,
		 OneOccupant},

		{"CharacterAdded arrives at the barrier with the body",
		 [&](Language language) {
			 if (language == Language::Luau) {
				 return ada(language) +
						"ada.CharacterAdded:Connect(function(model) workspace.Name = model.Name end)\n"
						"ada:LoadCharacter()\n";
			 }
			 return ada(language) +
					"ada.CharacterAdded.Connect(function (model) { workspace.Name = model.Name })\n"
					"ada.LoadCharacter()\n";
		 },
		 "Ada",
		 1,
		 OneOccupant},
	};

	for (const ParityCase &probe : PROBES) {
		Both(probe);
	}
}

TEST_CASE("two lives fire both character signals, in both languages", "[scripting][scriptcall]") {
	// **Two spawns, and they have to be two *ticks*, which is what the parity
	// harness cannot express.** A body that arrives and goes inside one barrier
	// is one no handler could act on, so the arrival is dropped - the sequence
	// only reads as a life when there is a beat between the two.
	//
	// **And the two signals arrive by two different routes**, which is the thing
	// this case exists to hold. `CharacterAdded` is queued by
	// `scene::SetPlayerCharacter` and delivered at the barrier;
	// `CharacterRemoving` is dispatched synchronously from
	// `Store::OnDescendantRemoving`, because dying here *is* being destroyed and
	// a queue drained a tick later would hand a handler a model it cannot read a
	// property off. A version that queued both fired `CharacterRemoving` with a
	// dead handle and the Luau half raised "'Name' is not a valid member of this
	// instance" - which is how the split was found.
	//
	// The log rides an **attribute** rather than a local, because each chunk runs
	// on its own sandboxed thread and its globals are its own; the world is the
	// only thing three chunks share.
	for (const Language language : LANGUAGES) {
		INFO(std::string(language == Language::Luau ? "luau" : "javascript"));

		Store store = Fresh("scriptcall.lives");
		OneOccupant(store);

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const std::string connect =
			language == Language::Luau
				? "local ada = game:GetService('Players').LocalPlayer\n"
				  "local function note(mark)\n"
				  "	workspace:SetAttribute('log', (workspace:GetAttribute('log') or '') .. mark)\n"
				  "end\n"
				  "ada.CharacterAdded:Connect(function(model) note('+' .. model.Name) end)\n"
				  "ada.CharacterRemoving:Connect(function(model) note('-' .. model.Name) end)\n"
				  "ada:LoadCharacter()\n"
				: "let ada = game.GetService('Players').LocalPlayer\n"
				  "function note(mark) {\n"
				  "	workspace.SetAttribute('log', (workspace.GetAttribute('log') || '') + mark)\n"
				  "}\n"
				  "ada.CharacterAdded.Connect(function (model) { note('+' + model.Name) })\n"
				  "ada.CharacterRemoving.Connect(function (model) { note('-' + model.Name) })\n"
				  "ada.LoadCharacter()\n";

		INFO(runtime->LastError());
		REQUIRE(runtime->Run(connect.c_str()));
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

		// The second life. The removal fires inside this chunk, while the old
		// body is still whole - which is exactly what the handler reads.
		const std::string again = language == Language::Luau
									  ? "game:GetService('Players').LocalPlayer:LoadCharacter()\n"
									  : "game.GetService('Players').LocalPlayer.LoadCharacter()\n";
		REQUIRE(runtime->Run(again.c_str()));
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

		const std::string report = language == Language::Luau
									   ? "workspace.Name = workspace:GetAttribute('log')\n"
									   : "workspace.Name = workspace.GetAttribute('log')\n";
		REQUIRE(runtime->Run(report.c_str()));

		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);
		CHECK(std::string(store.InstanceNameOf(workspace).Text()) == "+Ada-Ada+Ada");
	}
}

TEST_CASE("who you are is not yours to assign, in both languages", "[scripting][scriptcall]") {
	// **`UserId` is read-only and `LocalPlayer` is read-only, and the refusal is
	// the point.** A script that could write either could claim to be somebody
	// else - which is the one thing a shared world must not let a game script do
	// by accident. `PropertyDescriptor::Writable` is the whole enforcement, so a
	// test that only read them would pass against a surface that let both be set.
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall.readonly");
		OneOccupant(store);

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const std::string colon = language == Language::Luau ? ":" : ".";
		const std::string players = "game" + colon + "GetService('Players')";

		CHECK_FALSE(runtime->Run((players + ".LocalPlayer.UserId = 5\n").c_str()));
		CHECK_FALSE(runtime->Run((players + ".LocalPlayer = nil\n").c_str()));
		CHECK_FALSE(runtime->Run((players + ".NumPlayers = 9\n").c_str()));
		CHECK_FALSE(runtime->Run((players + ".LocalPlayer.Backpack = nil\n").c_str()));

		// The writable half still writes, or the four above would pass against a
		// surface that refused everything.
		CHECK(runtime->Run((players + ".MaxPlayers = 8\n").c_str()));

		int32_t seats = 0;
		REQUIRE(store.GetProperty(
			engine::scene::PlayersOf(store), engine::core::Name("MaxPlayers"), &seats, sizeof(seats)
		));
		CHECK(seats == 8);
	}
}

TEST_CASE(
	"BulkMoveTo refreshes locality and refuses mixed batches before moving",
	"[scripting][scriptcall][client-local]"
) {
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall.bulk-locality");
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfServer();
		const auto runtime = MakeRuntime(store, language, limits);
		REQUIRE(runtime != nullptr);
		const char *source = language == Language::Luau ? R"(
local first = Instance.new('Part')
first.Name = 'BulkFirst'
first.Parent = workspace
local second = Instance.new('Part')
second.Name = 'BulkSecond'
second.Parent = workspace
local step = 0
game:GetService('RunService').Heartbeat:Connect(function()
    step += 1
    workspace:BulkMoveTo({first, second}, {CFrame.new(step, 0, 0), CFrame.new(step, 1, 0)})
end)
)"
														: R"(
const first = Instance.new('Part');
first.Name = 'BulkFirst'; first.Parent = workspace;
const second = Instance.new('Part');
second.Name = 'BulkSecond'; second.Parent = workspace;
let step = 0;
game.GetService('RunService').Heartbeat.Connect(() => {
    ++step;
    workspace.BulkMoveTo([first, second], [CFrame.new(step, 0, 0), CFrame.new(step, 1, 0)]);
});
)";
		REQUIRE(runtime->Run(source, "bulk-locality"));
		const auto workspace = engine::scene::WorkspaceOf(store);
		const auto first = store.FindFirstChild(workspace, "BulkFirst");
		const auto second = store.FindFirstChild(workspace, "BulkSecond");
		REQUIRE(first != engine::ecs::NULL_ENTITY);
		REQUIRE(second != engine::ecs::NULL_ENTITY);
		REQUIRE_FALSE(engine::ecs::HasClientLocalInstances(store));
		const auto checkX = [&](float expected) {
			CHECK(store.Get<engine::scene::Transform>(first)->Frame.Position.X == expected);
			CHECK(store.Get<engine::scene::Transform>(second)->Frame.Position.X == expected);
		};
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(1);
		const auto camera = store.CreatePredictedInstance(engine::scene::CameraClass(), "unrelated-camera");
		REQUIRE(camera != engine::ecs::NULL_ENTITY);
		REQUIRE_FALSE(store.Has<engine::ecs::ClientLocal>(camera));
		REQUIRE(engine::ecs::HasClientLocalInstances(store));
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(2);

		store.Set(second, engine::ecs::ClientLocal{});
		CHECK_FALSE(runtime->Heartbeat(1.0f / 30));
		checkX(2);
		store.Remove<engine::ecs::ClientLocal>(second);
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(4);

		const auto otherClass =
			engine::ecs::Classes::Register("ScriptCallBulkOtherPart", engine::scene::PartClass(), {});
		store.Set(second, engine::ecs::InstanceClass{otherClass});
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(5);
		engine::ecs::Classes::SetRuntimeLocal(otherClass, true);
		const bool acceptedLocalClass = runtime->Heartbeat(1.0f / 30);
		engine::ecs::Classes::SetRuntimeLocal(otherClass, false);
		CHECK_FALSE(acceptedLocalClass);
		checkX(5);
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(7);

		const auto descendant = store.CreateInstance(engine::scene::PartClass(), "local-descendant");
		REQUIRE(store.SetParent(descendant, second));
		store.Set(descendant, engine::ecs::ClientLocal{});
		CHECK_FALSE(runtime->Heartbeat(1.0f / 30));
		checkX(7);
		store.Remove<engine::ecs::ClientLocal>(descendant);
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(9);

		const auto localClass = engine::ecs::Classes::Register(
			"ScriptCallBulkRuntimeLocal", engine::ecs::Classes::RegisterInstanceRoot(), {}
		);
		engine::ecs::Classes::SetRuntimeLocal(localClass, true);
		const auto local = store.CreatePredictedInstance(localClass, "local-without-marker");
		REQUIRE_FALSE(store.Has<engine::ecs::ClientLocal>(local));
		REQUIRE(store.SetParent(second, local));
		CHECK_FALSE(runtime->Heartbeat(1.0f / 30));
		checkX(9);
		REQUIRE(store.SetParent(second, workspace));
		store.Destroy(local);
		REQUIRE(runtime->Heartbeat(1.0f / 30));
		checkX(11);
	}
}

TEST_CASE("bulk arrays refresh only builtin Workspace across calls", "[scripting][scriptcall]") {
	using namespace engine;
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall.bulk-workspace");
		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfServer();
		const auto runtime = MakeRuntime(store, language, limits);
		REQUIRE(runtime != nullptr);
		const char *source = language == Language::Luau ? R"(
local held = workspace
local alias = game:GetService('Workspace')
local bulk = workspace.BulkMoveTo
local live = Instance.new('Part', workspace)
live.Name = 'BulkLive'
local stale = Instance.new('Part', workspace)
stale.Name = 'BulkStale'
local phase = 0
game:GetService('RunService').Heartbeat:Connect(function()
    phase += 1
    bulk(live, {held, live, alias, stale}, {
        CFrame.new(phase * 10 + 1, 0, 0), CFrame.new(phase * 10 + 2, 0, 0),
        CFrame.new(phase * 10 + 3, 0, 0), CFrame.new(phase * 10 + 4, 0, 0)
    })
end)
)"
														: R"(
const held = workspace;
const alias = game.GetService('Workspace');
const bulk = workspace.BulkMoveTo;
const live = Instance.new('Part', workspace);
live.Name = 'BulkLive';
const stale = Instance.new('Part', workspace);
stale.Name = 'BulkStale';
let phase = 0;
game.GetService('RunService').Heartbeat.Connect(() => {
    ++phase;
    bulk.call(live, [held, live, alias, stale], [
        CFrame.new(phase * 10 + 1, 0, 0), CFrame.new(phase * 10 + 2, 0, 0),
        CFrame.new(phase * 10 + 3, 0, 0), CFrame.new(phase * 10 + 4, 0, 0)
    ]);
});
)";
		REQUIRE(runtime->Run(source, "bulk-workspace"));
		auto workspace = scene::WorkspaceOf(store);
		const auto live = store.FindFirstChild(workspace, "BulkLive");
		const auto stale = store.FindFirstChild(workspace, "BulkStale");
		REQUIRE(live != ecs::NULL_ENTITY);
		REQUIRE(stale != ecs::NULL_ENTITY);
		store.DestroyInstance(stale);
		const auto replacement = store.CreateInstance(scene::PartClass(), "Replacement");
		REQUIRE(replacement != stale);
		REQUIRE_FALSE(store.Alive(stale));
		for (int phase = 1; phase <= 2; phase++) {
			const auto previous = workspace;
			if (!store.Has<scene::Transform>(previous)) store.Set(previous, scene::Transform{});
			const float previousX = store.Get<scene::Transform>(previous)->Frame.Position.X;
			// Keep a live decoy at the old handle while the canonical service changes.
			store.Set(previous, ecs::InstanceClass{scene::PartClass()});
			store.Remove<scene::ServiceComponent>(previous);
			workspace = store.CreateInstance(ecs::Classes::Find(core::Name("Workspace")), "Workspace");
			REQUIRE(workspace != ecs::NULL_ENTITY);
			store.Set(workspace, scene::Transform{});
			const bool moved = runtime->Heartbeat(1.0f / 30);
			INFO(runtime->LastError());
			REQUIRE(moved);
			CHECK(store.Get<scene::Transform>(workspace)->Frame.Position.X == phase * 10 + 3);
			CHECK(store.Get<scene::Transform>(live)->Frame.Position.X == phase * 10 + 2);
			CHECK(store.Get<scene::Transform>(previous)->Frame.Position.X == previousX);
			CHECK(store.Get<scene::Transform>(replacement)->Frame.Position.X == 0);
		}
	}
}

TEST_CASE("bulk arrays validate every value before placing any part", "[scripting][scriptcall]") {
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall.bulk-types");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		const auto first = store.CreateInstance(engine::scene::PartClass(), "BulkFirst");
		const auto second = store.CreateInstance(engine::scene::PartClass(), "BulkSecond");
		REQUIRE(store.SetParent(first, workspace));
		REQUIRE(store.SetParent(second, workspace));
		const bool luau = language == Language::Luau;
		const std::string prefix =
			Let(language,
				"first",
				luau ? "workspace:FindFirstChild('BulkFirst')" : "workspace.FindFirstChild('BulkFirst')") +
			Let(language,
				"second",
				luau ? "workspace:FindFirstChild('BulkSecond')" : "workspace.FindFirstChild('BulkSecond')");
		const auto withParts = [&](const std::string &body) {
			return std::string(luau ? "do\n" : "{\n") + prefix + body + (luau ? "end\n" : "}\n");
		};
		const std::string valid = luau ? R"(
local traps = {__index = function() error('array metamethod invoked') end,
               __len = function() error('array metamethod invoked') end}
workspace:BulkMoveTo(setmetatable({first, second}, traps),
    setmetatable({CFrame.new(1, 0, 0), CFrame.new(2, 0, 0)}, traps))
)"
									   : "workspace.BulkMoveTo([first, second], [CFrame.new(1, 0, 0), "
										 "CFrame.new(2, 0, 0)]);";
		const bool placed = runtime->Run(withParts(valid), "bulk-raw-arrays");
		INFO(runtime->LastError());
		REQUIRE(placed);
		std::vector<std::pair<std::string, std::string>> invalid = {
			{luau ? "BulkMoveTo({first, CFrame.new()}, {CFrame.new(9, 0, 0), CFrame.new()})"
				  : "BulkMoveTo([first, CFrame.new()], [CFrame.new(9, 0, 0), CFrame.new()])",
			 "Instance"},
			{luau ? "BulkMoveTo({first, second}, {CFrame.new(9, 0, 0), second})"
				  : "BulkMoveTo([first, second], [CFrame.new(9, 0, 0), second])",
			 "CFrame"},
		};
		if (luau) {
			invalid.push_back(
				{"BulkMoveTo(setmetatable({first, nil, second}, {__index = function() "
				 "error('array metamethod invoked') end}), {CFrame.new(), CFrame.new(), CFrame.new()})",
				 "Instance"}
			);
			invalid.push_back(
				{"BulkMoveTo({first, second, first}, setmetatable({CFrame.new(9, 0, 0), nil, CFrame.new()}, "
				 "{__index = function() error('array metamethod invoked') end}))",
				 "CFrame"}
			);
		}
		for (const auto &[probe, expected] : invalid) {
			CHECK_FALSE(runtime->Run(withParts(Send(language, "workspace", probe)), "bulk-invalid-array"));
			CHECK(runtime->LastError().find(expected) != std::string::npos);
			CHECK(runtime->LastError().find("array metamethod invoked") == std::string::npos);
			CHECK(store.Get<engine::scene::Transform>(first)->Frame.Position.X == 1);
			CHECK(store.Get<engine::scene::Transform>(second)->Frame.Position.X == 2);
		}
	}
}

TEST_CASE("BulkMoveTo refuses lists of different lengths", "[scripting][scriptcall]") {
	// **Refused rather than truncated**, and the reason is in `ScriptMethods`:
	// `scene::BulkMoveTo` takes the shorter of two spans because a C++ caller
	// has already decided what it means, where a script that built two tables of
	// different lengths has made a mistake - and moving half the parts hides it
	// until somebody notices the other half never left.
	//
	// A list literal is the one thing the parity harness cannot spell for both
	// languages at once, which is why this is its own case rather than a probe.
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall_bulk_lengths");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const bool luau = language == Language::Luau;
		const std::string parts = luau ? "{part, part}" : "[part, part]";
		const std::string frames = luau ? "{CFrame.new(0, 1, 0)}" : "[CFrame.new(0, 1, 0)]";

		const std::string source =
			APart(language) + Send(language, "workspace", "BulkMoveTo(" + parts + ", " + frames + ")");

		INFO(source);
		CHECK_FALSE(runtime->Run(source.c_str()));
		CHECK_FALSE(runtime->LastError().empty());
	}
}

TEST_CASE("a wrong argument type is refused in both languages", "[scripting][scriptcall]") {
	// **A reader raises rather than answering**, which is what lets a neutral
	// method body read its arguments straight through. The two idioms are
	// different - a Luau error and a thrown `TypeError` - and what has to match
	// is that neither one quietly does the wrong thing.
	//
	// `AddTag` is here beside `PivotTo` for a reason: `JS_ToCString` will turn an
	// object into `"[object Object]"` quite happily, so a string reader that let
	// it decide would tag a part `[object Object]` where Luau refuses.
	const std::vector<const char *> PROBES = {
		"PivotTo(5)",
		"AddTag({})",

		// **An instance reader refuses a string**, which the JavaScript side did
		// not until this method existed: `JsEntityOf` answers a null entity for
		// anything at all, so a script passing the wrong thing would have been
		// reading whatever row zero happens to be rather than being told.
		"GetPlayerFromCharacter('nobody')",
	};

	for (const Language language : LANGUAGES) {
		for (const char *probe : PROBES) {
			Store store = Fresh("scriptcall_refusal");
			const auto runtime = MakeRuntime(store, language);
			REQUIRE(runtime != nullptr);

			const std::string source = APart(language) + Send(language, "part", probe);

			INFO(source);
			CHECK_FALSE(runtime->Run(source.c_str()));
			CHECK_FALSE(runtime->LastError().empty());
		}
	}
}

TEST_CASE("a neutral service method answers the same in both languages", "[scripting][scriptcall]") {
	// **The five services that stopped being Luau's at v0.16**, each asked the
	// same question in each VM. Before the neutral layer reached
	// `ServiceSurface`, half of these scripts were a `TypeError` in JavaScript
	// because the global did not exist at all - which is what makes this the
	// case that matters rather than a coverage exercise.
	const std::vector<ParityCase> CASES = {
		// --- ContentService ------------------------------------------------
		//
		// **Seeded, because an empty catalogue is the same answer for the right
		// answer and the wrong one.** A world with nothing registered answers
		// zero to every question here, so a binding that returned an empty list
		// unconditionally would pass an unseeded case in both languages.
		{"GetMeshes counts what arrived",
		 [](Language language) {
			 return Say(language, Length(language, Call(language, "ContentService", "GetMeshes()")));
		 },
		 "2",
		 0,
		 TwoMeshes},

		// **Sorted, which is what makes a layout reproducible** - and the index
		// is the one place the two languages genuinely differ, because a Luau
		// array is one-based and a JavaScript one is not.
		{"and hands them back sorted",
		 [](Language language) {
			 return Say(language, First(language, Call(language, "ContentService", "GetMeshes()")));
		 },
		 "props/anvil.amesh",
		 0,
		 TwoMeshes},

		{"GetTriangleCount answers about a mesh rather than a part",
		 [](Language language) {
			 return Say(language, Call(language, "ContentService", "GetTriangleCount('props/anvil.amesh')"));
		 },
		 "3",
		 0,
		 TwoMeshes},

		{"a mesh nothing recorded counts zero",
		 [](Language language) {
			 return Say(language, Call(language, "ContentService", "GetTriangleCount('props/never.amesh')"));
		 },
		 "0"},

		// **The record return, which is the one `ScriptValue` decision this work
		// had to take.** Three numbers under three names go through
		// `ReturnValue`, so a table in one language and an object in the other
		// have to read the same way.
		{"GetFlipbook answers a record of three numbers",
		 [](Language language) {
			 return Say(
				 language, Call(language, "ContentService", "GetFlipbook('fx/fire.atex')") + ".Frames"
			 );
		 },
		 "9",
		 0,
		 [](Store &store) {
			 REQUIRE(
				 engine::scene::RecordTexture(
					 store,
					 engine::core::Name("fx/fire.atex"),
					 engine::scene::FlipbookFacts{
						 .Side = 3,
						 .Frames = 9,
						 .FrameRate = 12.0f,
						 .FrameDurations = {},
						 .CumulativeEnds = {}
					 }
				 )
			 );
		 }},

		{"a still image has no flipbook",
		 [](Language language) {
			 return Say(
				 language, IsNil(language, Call(language, "ContentService", "GetFlipbook('fx/none.atex')"))
			 );
		 },
		 "true"},

		// --- CollectionService ----------------------------------------------
		{"GetTagged finds what AddTag put there",
		 [](Language language) {
			 return APart(language) + "part.Parent = workspace\n" +
					Send(language, "CollectionService", "AddTag(part, 'door')") +
					Say(language, Length(language, Call(language, "CollectionService", "GetTagged('door')")));
		 },
		 "1"},

		// **The two spellings are one call**, which is what the file header
		// claimed before there was a layer that could make it true: the instance
		// method tags it and the service finds it.
		{"the instance method and the service are one mechanism",
		 [](Language language) {
			 return APart(language) + "part.Parent = workspace\n" + Send(language, "part", "AddTag('door')") +
					Say(language, Call(language, "CollectionService", "HasTag(part, 'door')"));
		 },
		 "true"},

		{"GetTags answers what one instance carries, sorted",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "AddTag('zebra')") +
					Send(language, "part", "AddTag('anvil')") +
					Say(language, First(language, Call(language, "CollectionService", "GetTags(part)")));
		 },
		 "anvil"},

		{"an unregistered tag is an empty list rather than an error",
		 [](Language language) {
			 return Say(
				 language, Length(language, Call(language, "CollectionService", "GetTagged('nobody')"))
			 );
		 },
		 "0"},

		// --- HttpService -----------------------------------------------------
		//
		// **The encoder's rules are the codec's, so one table must be one
		// document in both VMs** - a map's keys sorted, an array one-based in
		// Luau and zero-based here, and the same text out of each.
		{"JSONEncode writes one document from either language",
		 [](Language language) {
			 const std::string table = language == Language::Luau ? "{b = 2, a = 1}" : "{b: 2, a: 1}";
			 return Say(language, Call(language, "HttpService", "JSONEncode(" + table + ")"));
		 },
		 R"({"a":1,"b":2})"},

		{"an array survives the round trip one-based",
		 [](Language language) {
			 const std::string list = language == Language::Luau ? "{10, 20, 30}" : "[10, 20, 30]";
			 return Say(
				 language,
				 Call(
					 language,
					 "HttpService",
					 "JSONDecode(" + Call(language, "HttpService", "JSONEncode(" + list + ")") + ")"
				 ) + (language == Language::Luau ? "[2]" : "[1]")
			 );
		 },
		 "20"},

		{"JSONDecode reads an object",
		 [](Language language) {
			 return Say(language, Call(language, "HttpService", R"(JSONDecode('{"score":42}'))") + ".score");
		 },
		 "42"},

		// **A GUID is deterministic, which is what makes this a parity case at
		// all.** `core::Random` over a draw index and a salt from the world's
		// name gives the same sixteen bytes in both VMs - so the two answers are
		// compared against each other *and* against a literal, and a binding that
		// drew from a clock would fail both.
		{"GenerateGUID draws the same sequence in both",
		 [](Language language) {
			 return Say(language, Call(language, "HttpService", "GenerateGUID(false)"));
		 },
		 "C03C1E18-C515-4449-AA47-612C9B59D267"},

		// **An empty table is `{}` and not `[]` in both**, which is `Codec.hpp`'s
		// choice rather than JSON's: Lua cannot tell an empty list from an empty
		// map, so one of the two has to be picked and the bus's pick is the one a
		// document has to agree with. JavaScript *can* tell them apart, so
		// `JSONEncode([])` there answers `[]` - an asymmetry the languages
		// genuinely have and not one either binding invented.
		{"an empty table is an object in both",
		 [](Language language) { return Say(language, Call(language, "HttpService", "JSONEncode({})")); },
		 "{}"},

		{"UrlEncode escapes to RFC 3986",
		 [](Language language) {
			 return Say(language, Call(language, "HttpService", "UrlEncode('a b/c~d')"));
		 },
		 "a%20b%2Fc~d"},

		// --- CrossWorldService ------------------------------------------------
		//
		// **`OpenChannel` is the member this suite can reach, and `SendAsync` is
		// not.** A send suspends on a reply the barrier decides, so against a bare
		// store with no router around it there is nothing to resume - which is
		// what `engine.script.crossworldservice` exists for, over a real
		// `Universe` with two worlds in it.
		//
		// What is pinned here is that both VMs hand back a *signal* rather than
		// nil or a table: a connection object means `ReturnSignal` carried the
		// channel's name through, which is the mechanism the per-channel delivery
		// turns on.
		{"OpenChannel hands back a connectable signal in both",
		 [](Language language) {
			 const std::string connect =
				 language == Language::Luau
					 ? "CrossWorldService:OpenChannel('c'):Connect(function() end) ~= nil"
					 : "CrossWorldService.OpenChannel('c').Connect(function () {}) !== undefined";
			 return Say(language, connect);
		 },
		 "true"},

		// --- ContextActionService ---------------------------------------------
		//
		// **The pump is half the assertion.** A bound action that is never called
		// is the failure this engine refuses twice over, and this language had no
		// input pump at all until the service crossed - so the case holds a key
		// down, beats once, and asserts the handler ran *and* was handed Roblox's
		// three arguments.
		{"a bound action fires with a name, a state and an InputObject",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return "ContextActionService:BindAction('open', function(name, state, input)\n"
						"	workspace.Name = name .. '/' .. state.Name .. '/' .. input.KeyCode.Name\n"
						"end, false, Enum.KeyCode.E)\n";
			 }
			 return "ContextActionService.BindAction('open', function (name, state, input) {\n"
					"	workspace.Name = name + '/' + state.Name + '/' + input.KeyCode.Name\n"
					"}, false, Enum.KeyCode.E)\n";
		 },
		 "open/Begin/E",
		 1,
		 KeyHeld},

		// **The highest claim wins and the rest never see it**, which is the rule
		// `ActionStack` holds and the reason the stack had to become shared
		// rather than be written twice.
		{"the highest priority claim takes the key",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return "ContextActionService:BindActionAtPriority('low', function()\n"
						"	workspace.Name = 'low'\n"
						"end, false, 1, Enum.KeyCode.E)\n"
						"ContextActionService:BindActionAtPriority('high', function()\n"
						"	workspace.Name = 'high'\n"
						"end, false, 9, Enum.KeyCode.E)\n";
			 }
			 return "ContextActionService.BindActionAtPriority('low', function () {\n"
					"	workspace.Name = 'low'\n"
					"}, false, 1, Enum.KeyCode.E)\n"
					"ContextActionService.BindActionAtPriority('high', function () {\n"
					"	workspace.Name = 'high'\n"
					"}, false, 9, Enum.KeyCode.E)\n";
		 },
		 "high",
		 1,
		 KeyHeld},

		// **Unbinding has to release the handler and stop the call**, and the
		// second half is what a test can see: the name the world starts with is
		// what it still has after the beat.
		{"an unbound action does not fire",
		 [](Language language) {
			 const std::string bind =
				 language == Language::Luau
					 ? "ContextActionService:BindAction('open', function()\n	workspace.Name = "
					   "'fired'\nend, "
					   "false, Enum.KeyCode.E)\n"
					 : "ContextActionService.BindAction('open', function () {\n	workspace.Name = 'fired'\n}, "
					   "false, Enum.KeyCode.E)\n";
			 return bind + Send(language, "ContextActionService", "UnbindAllActions()") +
					Say(language, "'quiet'");
		 },
		 "quiet",
		 1,
		 KeyHeld},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("an optional flag reads each language's own truthiness", "[scripting][scriptcall]") {
	// **The one place a ported method deliberately answers differently, pinned
	// rather than left to be rediscovered.** `GenerateGUID(wrapInCurlyBraces)`
	// is read with `ScriptCall::OptionalBoolean`, which is `lua_toboolean` on one
	// side and `JS_ToBool` on the other - and only `nil` and `false` are falsy in
	// Luau where `0`, `""` and `NaN` are falsy in JavaScript. So `GenerateGUID(0)`
	// wraps in one and does not in the other.
	//
	// A strict reader that raised for a non-boolean would agree in both and would
	// refuse the `if x then`-shaped code every Lua author writes. The engine takes
	// the language, and this case is the record of that - with the *rest* of the
	// answer identical, which is what says the divergence is the flag and nothing
	// else.
	const std::string luau = Answer(Language::Luau, Say(Language::Luau, "HttpService:GenerateGUID(0)"));
	const std::string javascript =
		Answer(Language::JavaScript, Say(Language::JavaScript, "HttpService.GenerateGUID(0)"));

	CHECK(luau == "{" + javascript + "}");
	CHECK(javascript == "C03C1E18-C515-4449-AA47-612C9B59D267");
}

TEST_CASE("a wrong argument to a service method is refused in both", "[scripting][scriptcall]") {
	// **A service reader raises exactly as an instance one does**, which is the
	// property that lets a neutral body read straight through. `AsNumber` is here
	// because `JS_ToFloat64` would take `"5"` and `[]` quite happily where
	// `luaL_checknumber` refuses a table - the same class of coercion `AddTag({})`
	// caught on the instance side.
	const std::vector<std::pair<const char *, const char *>> PROBES = {
		{"CollectionService", "AddTag('notaninstance', 'door')"},
		{"CollectionService", "GetTags(5)"},
		{"HttpService", "UrlEncode({})"},
		{"ContentService", "GetTriangleCount({})"},
		{"ContextActionService", "BindAction('open', 'notafunction', false)"},
		{"ContextActionService", "BindActionAtPriority('open', function() end, false, {})"},

		// **A numeric string is a string in both, which it was not.**
		// `luaL_checknumber` accepts `"5"` and `JS_IsNumber` does not, so this
		// call bound at priority five in one language and threw in the other
		// until `AsNumber` was made an exact type check - the same divergence
		// `ReadLuauAttribute` closed for `SetAttribute("n", "5")`.
		{"ContextActionService", "BindActionAtPriority('open', function() end, false, '5')"},
	};

	for (const Language language : LANGUAGES) {
		for (const auto &[service, probe] : PROBES) {
			Store store = Fresh("scriptcall_service_refusal");
			const auto runtime = MakeRuntime(store, language);
			REQUIRE(runtime != nullptr);

			// The one probe whose *body* differs, because an empty function is
			// spelled differently and only one of the six contains one.
			std::string source = Send(language, service, probe);
			if (language == Language::JavaScript) {
				source = Send(language, service, probe);
				const size_t at = source.find("function() end");
				if (at != std::string::npos) {
					source.replace(at, std::string("function() end").size(), "function () {}");
				}
			}

			INFO(source);
			CHECK_FALSE(runtime->Run(source.c_str()));
			CHECK_FALSE(runtime->LastError().empty());
		}
	}
}

TEST_CASE("a service property is live in both languages", "[scripting][scriptcall]") {
	// **The case the whole property mechanism exists to make true, and it is the
	// one that has already failed once.** A Luau service is a *userdata* because
	// `luaL_sandbox` enables `safeenv`, which compiles a field read off a
	// constant global table into a `GETIMPORT` resolved once and cached - so the
	// first read of `MouseBehavior` won forever and a live value read as a frozen
	// one. JavaScript has no such caching, but a property installed as a plain
	// value rather than an accessor would reproduce the bug exactly.
	//
	// So every case here **reads, writes and reads again**, and asserts the
	// second read moved. A binding that snapshots would pass the first half of
	// each string and fail the second, in whichever language did it.
	const std::vector<ParityCase> CASES = {
		{"Volume sees its own write",
		 [](Language language) {
			 return AService(language, "SoundService") + Let(language, "before", "SoundService.Volume") +
					"SoundService.Volume = 0.25\n" +
					Say(language, Join(language, "before", "SoundService.Volume"));
		 },
		 "1/0.25"},

		// Above 1 is legal for `Sound.Volume`'s reason: a mixer sums, and the
		// clamp happens once at the output stage.
		{"and keeps a value above one",
		 [](Language language) {
			 return AService(language, "SoundService") + "SoundService.Volume = 2\n" +
					Say(language, "SoundService.Volume");
		 },
		 "2"},

		// **An enum-valued property, which is the one that could genuinely have
		// failed to cross.** `ScriptCall::ReturnEnum` is what lets it: the two
		// VMs spell an `EnumItem` differently and each builds its own, where a
		// `ScriptValue` - which crosses a world - has no tag for one and must not
		// gain one.
		{"MouseBehavior round-trips as an EnumItem",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Let(language, "before", "UserInputService.MouseBehavior.Name") +
					"UserInputService.MouseBehavior = Enum.MouseBehavior.LockCenter\n" +
					Say(language, Join(language, "before", "UserInputService.MouseBehavior.Name"));
		 },
		 "Default/LockCenter",
		 0,
		 Windowed},

		// **A bare string where an `EnumItem` is expected**, which is the same
		// latitude `part.AlphaMode = "Transparency"` has and which `ScriptCall::ReadEnum`
		// gives both languages from one reader.
		{"and takes a bare member name",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					"UserInputService.MouseBehavior = 'LockCurrentPosition'\n" +
					Say(language, "UserInputService.MouseBehavior.Name");
		 },
		 "LockCurrentPosition",
		 0,
		 Windowed},

		{"MouseDeltaSensitivity sees its own write",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Let(language, "before", "UserInputService.MouseDeltaSensitivity") +
					"UserInputService.MouseDeltaSensitivity = 2\n" +
					Say(language, Join(language, "before", "UserInputService.MouseDeltaSensitivity"));
		 },
		 "1/2",
		 0,
		 Windowed},

		{"KeyboardEnabled is true on a world with a window",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						Join(language, "UserInputService.KeyboardEnabled", "UserInputService.MouseEnabled"));
		 },
		 "true/true",
		 0,
		 Windowed},

		// **The headless answer, which is the ordinary one on a server.** A world
		// with no input state is a world nobody is typing at, and both languages
		// have to say so rather than raise.
		{"and false on one without",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, "UserInputService.KeyboardEnabled");
		 },
		 "false"},

		// **Present and false, which is better than absent**: a Roblox place
		// branches on these to pick a control scheme.
		{"the devices this engine does not have are present and false",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						Join(language, "UserInputService.TouchEnabled", "UserInputService.VREnabled"));
		 },
		 "false/false",
		 0,
		 Windowed},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("an instance property is live in both languages", "[scripting][scriptcall]") {
	const ParityCase pan{
		"Sound Pan remains a signed live property",
		[](Language language) {
			return Let(language, "sound", "Instance.new('Sound')") + Let(language, "before", "sound.Pan") +
				   "sound.Pan = -0.75\n" + Say(language, Join(language, "before", "sound.Pan"));
		},
		"0/-0.75",
	};
	Both(pan);

	const ParityCase rigKeypointJoint{
		"a detached RigKeypoint can be assigned before it is parented",
		[](Language language) {
			return Let(language, "rig", "Instance.new('SkinnedMeshPart')") + "rig.JointCount = 1\n" +
				   Let(language, "nose", "Instance.new('RigKeypoint')") + "nose.Joint = 0\n" +
				   "nose.Parent = rig\n" + Say(language, "nose.Joint");
		},
		"0",
	};
	Both(rigKeypointJoint);
}

TEST_CASE("the two input surfaces answer the same in both languages", "[scripting][scriptcall]") {
	// **The methods that came across with the properties.** Four of the six on
	// `UserInputService` needed a return this interface did not have -
	// `ReturnVector2` for the pointer pair, `ReturnEnums` for the key list and
	// `ReturnInputObjects` for the button list - and each is here because its
	// caller asked, which is the rule `ScriptCall.hpp` states.
	const std::vector<ParityCase> CASES = {
		{"IsKeyDown finds a held key",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, Call(language, "UserInputService", "IsKeyDown(Enum.KeyCode.E)"));
		 },
		 "true",
		 0,
		 KeyHeld},

		{"and not one nobody pressed",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, Call(language, "UserInputService", "IsKeyDown(Enum.KeyCode.Q)"));
		 },
		 "false",
		 0,
		 KeyHeld},

		{"IsMouseButtonPressed finds a held button",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						Call(
							language,
							"UserInputService",
							"IsMouseButtonPressed(Enum.UserInputType.MouseButton1)"
						));
		 },
		 "true",
		 0,
		 OneOfEverything},

		// **`Enum.UserInputType` names three sources that are not buttons**, and
		// "is `MouseMovement` pressed" is a question with no answer. False in
		// both rather than a cast past the end of the button bits.
		{"and answers false for a member that is not a button",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						Call(
							language,
							"UserInputService",
							"IsMouseButtonPressed(Enum.UserInputType.MouseMovement)"
						));
		 },
		 "false",
		 0,
		 OneOfEverything},

		{"GetMouseLocation answers a Vector2",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, Call(language, "UserInputService", "GetMouseLocation()") + ".Y");
		 },
		 "34",
		 0,
		 Windowed},

		{"GetMouseDelta answers this frame's motion",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, Call(language, "UserInputService", "GetMouseDelta()") + ".X");
		 },
		 "3",
		 0,
		 OneOfEverything},

		// **A list of `EnumItem`s and not of strings**, so what comes out is what
		// `IsKeyDown` takes - the round trip a surface owes.
		{"GetKeysPressed answers what IsKeyDown would take",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						First(language, Call(language, "UserInputService", "GetKeysPressed()")) + ".Name");
		 },
		 "E",
		 0,
		 KeyHeld},

		{"and is empty on a world with no window",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language, Length(language, Call(language, "UserInputService", "GetKeysPressed()")));
		 },
		 "0"},

		// **`InputObject`s and not `EnumItem`s**, which is Roblox's shape: the
		// object carries where the pointer was as well as which button it is.
		{"GetMouseButtonsPressed answers InputObjects",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						First(language, Call(language, "UserInputService", "GetMouseButtonsPressed()")) +
							".UserInputType.Name");
		 },
		 "MouseButton1",
		 0,
		 OneOfEverything},

		{"and carries where the pointer was",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						First(language, Call(language, "UserInputService", "GetMouseButtonsPressed()")) +
							".Position.X");
		 },
		 "12",
		 0,
		 OneOfEverything},

		{"GetConnectedGamepads returns stable input types",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						First(language, Call(language, "UserInputService", "GetConnectedGamepads()")) +
							".Name");
		 },
		 "Gamepad1",
		 0,
		 ControllerConnected},

		{"IsGamepadButtonDown reads standardized buttons",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						Call(
							language,
							"UserInputService",
							"IsGamepadButtonDown(Enum.UserInputType.Gamepad1, Enum.KeyCode.ButtonA)"
						));
		 },
		 "true",
		 0,
		 ControllerConnected},

		{"GetGamepadState carries analog positions",
		 [](Language language) {
			 return AService(language, "UserInputService") +
					Say(language,
						First(
							language,
							Call(language, "UserInputService", "GetGamepadState(Enum.UserInputType.Gamepad1)")
						) + ".KeyCode.Name");
		 },
		 "ButtonA",
		 0,
		 ControllerConnected},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("the listener pair reads the same in both languages", "[scripting][scriptcall]") {
	// **The one method on either surface that answers twice**, and therefore the
	// one place a caller writes two different lines. Luau takes two values and
	// JavaScript destructures the array `ScriptCall` packs them into - the same
	// class of difference as a Luau array being one-based, which is why the
	// bodies below differ and the *answers* do not.
	const std::vector<ParityCase> CASES = {
		{"a world nobody told listens through the camera",
		 [](Language language) {
			 const std::string take = language == Language::Luau
										  ? "local mode, ear = SoundService:GetListener()\n"
										  : "let [mode, ear] = SoundService.GetListener()\n";
			 return AService(language, "SoundService") + take +
					Say(language, Join(language, "mode.Name", IsNil(language, "ear")));
		 },
		 "Camera/true"},

		{"and keeps what SetListener was given",
		 [](Language language) {
			 const std::string take = language == Language::Luau
										  ? "local mode, ear = SoundService:GetListener()\n"
										  : "let [mode, ear] = SoundService.GetListener()\n";
			 return AService(language, "SoundService") + APart(language) + "part.Name = 'Ear'\n" +
					"part.Parent = workspace\n" +
					Send(language, "SoundService", "SetListener(Enum.ListenerType.ObjectPosition, part)") +
					take + Say(language, Join(language, "mode.Name", "ear.Name"));
		 },
		 "ObjectPosition/Ear"},

		// **Nil for an instance that has gone away**, rather than a handle to a
		// dead row - `client::SoundStage` falls back to the camera for the same
		// case, so the two agree about what the setting now means.
		{"a destroyed listener reads as nothing",
		 [](Language language) {
			 const std::string take = language == Language::Luau
										  ? "local mode, ear = SoundService:GetListener()\n"
										  : "let [mode, ear] = SoundService.GetListener()\n";
			 return AService(language, "SoundService") + APart(language) + "part.Parent = workspace\n" +
					Send(language, "SoundService", "SetListener(Enum.ListenerType.ObjectPosition, part)") +
					Send(language, "part", "Destroy()") + take +
					Say(language, Join(language, "mode.Name", IsNil(language, "ear")));
		 },
		 "ObjectPosition/true"},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("an input signal delivers the same report in both languages", "[scripting][scriptcall]") {
	// **A binding is not a pump, and shipping one without the other is the
	// failure this module names twice.** `UserInputService`'s six signals became
	// reachable from JavaScript with the service; a signal that exists and never
	// fires reads as a broken engine rather than an unfinished one, so
	// `PumpJsInput` grew the whole of `PumpInput`'s signal half at the same time.
	const std::vector<ParityCase> CASES = {
		{"InputBegan carries the key that moved",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return AService(language, "UserInputService") +
						"UserInputService.InputBegan:Connect(function(input)\n"
						"	workspace.Name = input.KeyCode.Name\n"
						"end)\n";
			 }
			 return AService(language, "UserInputService") +
					"UserInputService.InputBegan.Connect(function (input) {\n"
					"	workspace.Name = input.KeyCode.Name\n"
					"})\n";
		 },
		 "E",
		 1,
		 KeyHeld},

		// **`InputChanged` was reachable and silent for six versions in Luau and
		// would have been born silent here.** Motion and the wheel are the two
		// things this engine can report changing.
		{"InputChanged carries the pointer's motion",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return AService(language, "UserInputService") +
						"UserInputService.InputChanged:Connect(function(input)\n"
						"	workspace.Name = input.Delta.Y .. '/' .. input.UserInputType.Name\n"
						"end)\n";
			 }
			 return AService(language, "UserInputService") +
					"UserInputService.InputChanged.Connect(function (input) {\n"
					"	workspace.Name = input.Delta.Y + '/' + input.UserInputType.Name\n"
					"})\n";
		 },
		 "4/MouseMovement",
		 1,
		 OneOfEverything},

		// **The focus pair is called with nothing**, which is Roblox's signature
		// and the reason `FireInputSignal` takes a null report.
		{"WindowFocused fires with no argument",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return AService(language, "UserInputService") +
						"UserInputService.WindowFocused:Connect(function()\n"
						"	workspace.Name = 'focused'\n"
						"end)\n";
			 }
			 return AService(language, "UserInputService") +
					"UserInputService.WindowFocused.Connect(function () {\n"
					"	workspace.Name = 'focused'\n"
					"})\n";
		 },
		 "focused",
		 1,
		 FocusRegained},

		// **The six share one `SignalKind` and are told apart by name**, so a
		// listener on one must not hear another's edge. This is the case that
		// would fail if the name filter were dropped.
		{"a listener on one signal does not hear another",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return AService(language, "UserInputService") +
						"UserInputService.InputEnded:Connect(function()\n"
						"	workspace.Name = 'ended'\n"
						"end)\n" +
						Say(language, "'quiet'");
			 }
			 return AService(language, "UserInputService") +
					"UserInputService.InputEnded.Connect(function () {\n"
					"	workspace.Name = 'ended'\n"
					"})\n" +
					Say(language, "'quiet'");
		 },
		 "quiet",
		 1,
		 KeyHeld},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("a service property refuses the same writes in both languages", "[scripting][scriptcall]") {
	// **A read-only property refuses by name in both**, which is what the null
	// setter on a `ServiceProperty` row means. On the Luau side that falls out of
	// the userdata's `__newindex`; on this one the accessor pair is installed
	// with a setter that raises, because leaving it undefined would drop the
	// write silently in sloppy mode.
	//
	// **The unknown name is here too, and it needed the object sealed.** A Luau
	// service with properties is a userdata and a userdata has no fields, so a
	// typo raises; an extensible JavaScript object would have kept it as a new
	// property and read the typo back forever.
	const std::vector<std::pair<const char *, const char *>> PROBES = {
		{"UserInputService", "TouchEnabled = true"},
		{"UserInputService", "KeyboardEnabled = false"},
		{"SoundService", "AmbientReverb = 1"},

		// **A Roblox member this engine deliberately does not have**, which is
		// the more useful unknown-name probe than a typo: `MouseIcon` is a cursor
		// *image* and nothing in `render` produces one, so it must raise rather
		// than being kept as a new property nobody reads. It replaced
		// `MouseIconEnabled`, which sat here until that one became a real
		// writable row - an absent member turning into a present one is exactly
		// the change this case should notice.
		{"UserInputService", "MouseIcon = 'cursor'"},

		// A wrong type for a property that *is* writable, which is the reader
		// raising rather than the row refusing.
		{"SoundService", "Volume = {}"},
		{"UserInputService", "MouseBehavior = 5"},
	};

	for (const Language language : LANGUAGES) {
		for (const auto &[service, probe] : PROBES) {
			Store store = Fresh("scriptcall_property_refusal");
			const auto runtime = MakeRuntime(store, language);
			REQUIRE(runtime != nullptr);

			const std::string source =
				AService(language, service) + std::string(service) + "." + probe + "\n";

			INFO(source);
			CHECK_FALSE(runtime->Run(source.c_str()));
			CHECK_FALSE(runtime->LastError().empty());
		}
	}
}

TEST_CASE("the migrated tree methods answer the same in both languages", "[scripting][scriptcall]") {
	// **The last twenty, and this is the case that has to exist for the migration
	// to have been worth doing.** Each of these was two functions in two files
	// until v0.18, and two of them had already drifted: `GetPropertyChangedSignal`
	// honoured `PropertyDescriptor::Scriptable` in one language and ignored it in
	// the other, and `SetNetworkOwner` raised for a non-instance in one and read a
	// null entity out of anything at all in the other.
	const std::vector<ParityCase> CASES = {
		{"IsA walks the class tree, and an unknown class is a no rather than an error",
		 [](Language language) {
			 return APart(language) + Say(language,
										  Join(
											  language,
											  Call(language, "part", "IsA('BasePart')"),
											  Call(language, "part", "IsA('Nonsense')")
										  ));
		 },
		 "true/false"},

		{"Clone copies, and the copy is a different instance",
		 [](Language language) {
			 return APart(language) + "part.Name = 'original'\n" +
					Let(language, "copy", Call(language, "part", "Clone()")) +
					Say(language, Join(language, "copy.Name", Call(language, "part", "Equals(copy)")));
		 },
		 "original/false"},

		{"GetChildren counts what is parented and GetDescendants reaches deeper",
		 [](Language language) {
			 return APart(language) + "part.Parent = workspace\n" +
					Let(language, "child", "Instance.new('Part')") + "child.Parent = part\n" +
					Let(language, "grandchild", "Instance.new('Part')") + "grandchild.Parent = child\n" +
					Say(language,
						Join(
							language,
							Length(language, Call(language, "part", "GetChildren()")),
							Length(language, Call(language, "part", "GetDescendants()"))
						));
		 },
		 "1/2"},

		// **The recursive flag, which both halves used to read and ignore.** The
		// two answers differ, so a binding that dropped the argument fails the
		// second half while passing the first.
		{"FindFirstChild answers the question it was asked",
		 [](Language language) {
			 return APart(language) + Let(language, "child", "Instance.new('Model')") +
					"child.Parent = part\n" + Let(language, "deep", "Instance.new('Part')") +
					"deep.Name = 'Buried'\n"
					"deep.Parent = child\n" +
					Say(language,
						Join(
							language,
							IsNil(language, Call(language, "part", "FindFirstChild('Buried')")),
							IsNil(language, Call(language, "part", "FindFirstChild('Buried', true)"))
						));
		 },
		 "true/false"},

		{"the class lookups find by exact class and by kind",
		 [](Language language) {
			 return APart(language) + Let(language, "child", "Instance.new('Model')") +
					"child.Parent = part\n" +
					Say(language,
						Join(
							language,
							IsNil(language, Call(language, "part", "FindFirstChildOfClass('BasePart')")),
							IsNil(language, Call(language, "part", "FindFirstChildWhichIsA('PVInstance')"))
						));
		 },
		 "true/false"},

		// A Folder carries no `scene.Visual`, so only the recursive walk finds the
		// Part under it, and a list naming an undeclared component matches nothing.
		{"the component lookups find a child carrying every named component",
		 [](Language language) {
			 const auto list = [language](const std::string &items) {
				 return language == Language::Luau ? "{" + items + "}" : "[" + items + "]";
			 };
			 const auto has = [language](const std::string &args) {
				 return Call(language, "part", "FindFirstChildWhichHasComponent(" + args + ")");
			 };
			 const auto hasAll = [language, list](const std::string &items) {
				 return Call(language, "part", "FindFirstChildWhichHasComponents(" + list(items) + ", true)");
			 };
			 return APart(language) + Let(language, "child", "Instance.new('Folder')") +
					"child.Parent = part\n" + Let(language, "deep", "Instance.new('Part')") +
					"deep.Name = 'Buried'\n"
					"deep.Parent = child\n" +
					Say(language,
						Join(
							language,
							Join(
								language,
								IsNil(language, has("EngineComponents.Visual")),
								has("'scene.Visual', true") + ".Name"
							),
							Join(
								language,
								hasAll("EngineComponents.Visual") + ".Name",
								IsNil(language, hasAll("EngineComponents.Visual, 'nope.Missing'"))
							)
						));
		 },
		 "true/Buried/Buried/true"},

		{"the ancestor lookups climb by name and by class",
		 [](Language language) {
			 return APart(language) +
					"part.Name = 'Root'\n"
					"part.Parent = workspace\n" +
					Let(language, "child", "Instance.new('Part')") + "child.Parent = part\n" +
					Say(language,
						Join(
							language,
							Call(language, "child", "FindFirstAncestor('Root')") + ".Name",
							Call(language, "child", "FindFirstAncestorWhichIsA('BasePart')") + ".Name"
						));
		 },
		 "Root/Root"},

		{"GetFullName spells the path from the root",
		 [](Language language) {
			 return APart(language) +
					"part.Name = 'Door'\n"
					"part.Parent = workspace\n" +
					Say(language, Call(language, "part", "GetFullName()"));
		 },
		 "Workspace.Door"},

		// **`IsAncestorOf` is `IsDescendantOf` with the arguments swapped**, and
		// Roblox has both - this engine had one until v0.18. Asserted as a pair so
		// a binding that answered the same thing to both fails.
		{"the two containment questions are each other's inverse",
		 [](Language language) {
			 return APart(language) + "part.Parent = workspace\n" +
					Let(language, "child", "Instance.new('Part')") + "child.Parent = part\n" +
					Say(language,
						Cat(language,
							{Text(language, Call(language, "child", "IsDescendantOf(part)")),
							 "'/'",
							 Text(language, Call(language, "part", "IsAncestorOf(child)")),
							 "'/'",
							 Text(language, Call(language, "child", "IsAncestorOf(part)"))}));
		 },
		 "true/true/false"},

		{"Destroy takes the subtree and ClearAllChildren takes only the children",
		 [](Language language) {
			 return APart(language) + "part.Parent = workspace\n" +
					Let(language, "keep", "Instance.new('Part')") + "keep.Parent = part\n" +
					Let(language, "gone", "Instance.new('Part')") + "gone.Parent = keep\n" +
					Send(language, "part", "ClearAllChildren()") +
					Let(language,
						"terrain",
						Call(language, "workspace", "FindFirstChildOfClass('Terrain')")) +
					(language == Language::Luau ? "assert(terrain ~= nil and terrain.Name == 'Terrain', "
												  "'generated Terrain missing')\n"
												: "if (!terrain || terrain.Name !== 'Terrain') throw new "
												  "Error('generated Terrain missing');\n") +
					Say(language,
						Join(
							language,
							Length(language, Call(language, "part", "GetChildren()")),
							Length(language, Call(language, "workspace", "GetChildren()"))
						));
		 },
		 "0/3"},

		{"GetTags answers what one instance carries, sorted",
		 [](Language language) {
			 return APart(language) + Send(language, "part", "AddTag('zebra')") +
					Send(language, "part", "AddTag('anvil')") +
					Say(language,
						Join(
							language,
							Length(language, Call(language, "part", "GetTags()")),
							First(language, Call(language, "part", "GetTags()"))
						));
		 },
		 "2/anvil"},

		// **An instance with no tags at all**, which is where a null `Tags`
		// component would otherwise surface as a crash rather than an empty list.
		{"and an empty list for an instance nobody tagged",
		 [](Language language) {
			 return APart(language) + Say(language, Length(language, Call(language, "part", "GetTags()")));
		 },
		 "0"},

		{"SetNetworkOwner hands a body over and nil takes it back",
		 [](Language language) {
			 return APart(language) +
					"part.Anchored = false\n"
					"part.Parent = workspace\n" +
					Let(language, "who", "Instance.new('Player')") +
					"who.Parent = " + Call(language, "game", "GetService('Players')") + "\n" +
					Send(language, "part", "SetNetworkOwner(who)") +
					Let(language, "owned", Call(language, "part", "GetNetworkOwner()") + ".Name") +
					Send(language, "part", "SetNetworkOwner(nil)") +
					Say(
						language,
						Join(language, "owned", IsNil(language, Call(language, "part", "GetNetworkOwner()")))
					);
		 },
		 "Player/true"},

		// **The signal, which now filters on the same rule in both.** Its refusal
		// half is the case below; this is the half that has to keep working.
		{"GetPropertyChangedSignal delivers at the barrier",
		 [](Language language) {
			 if (language == Language::Luau) {
				 return APart(language) + "part.Parent = workspace\n"
										  "part:GetPropertyChangedSignal('Transparency'):Connect(function()\n"
										  "	workspace.Name = 'fired'\n"
										  "end)\n"
										  "part.Transparency = 0.5\n";
			 }
			 return APart(language) + "part.Parent = workspace\n"
									  "part.GetPropertyChangedSignal('Transparency').Connect(function () {\n"
									  "	workspace.Name = 'fired'\n"
									  "})\n"
									  "part.Transparency = 0.5\n";
		 },
		 "fired",
		 1},
	};

	for (const ParityCase &probe : CASES) {
		Both(probe);
	}
}

TEST_CASE("body velocity and impulse methods share one physics surface", "[scripting][scriptcall]") {
	const ParityCase probe{
		"a dynamic body exposes velocity and receives an impulse",
		[](Language language) {
			return APart(language) +
				   "part.Anchored = false\n"
				   "part.Parent = workspace\n" +
				   Send(language, "part", "SetLinearVelocity(Vector3.new(1, 2, 3))") +
				   Send(language, "part", "SetAngularVelocity(Vector3.new(0, 4, 0))") +
				   Send(language, "part", "ApplyImpulse(Vector3.new(2, 0, 0))") +
				   Send(language, "part", "SetAppliedForce(Vector3.new(5, 0, 0))") +
				   Send(language, "part", "SetAppliedTorque(Vector3.new(0, 6, 0))") +
				   Say(language,
					   Cat(language,
						   {Text(language, Call(language, "part", "GetLinearVelocity()") + ".X"),
							"'/'",
							Text(language, Call(language, "part", "GetLinearVelocity()") + ".Y"),
							"'/'",
							Text(language, Call(language, "part", "GetLinearVelocity()") + ".Z"),
							"'/'",
							Text(language, Call(language, "part", "GetAngularVelocity()") + ".Y"),
							"'/'",
							Text(language, Call(language, "part", "GetAppliedForce()") + ".X"),
							"'/'",
							Text(language, Call(language, "part", "GetAppliedTorque()") + ".Y")}));
		},
		"3/2/3/4/5/6",
		0,
		[](Store &store) { engine::physics::PreparePhysicsWorld(store); },
	};

	Both(probe);
}

TEST_CASE("a break group releases its anchored descendants in both languages", "[scripting][scriptcall]") {
	const ParityCase probe{
		"a break group reports newly released pieces and leaves them dynamic",
		[](Language language) {
			return Let(language, "group", "Instance.new('BreakGroup')") +
				   Let(language, "first", "Instance.new('Part')") +
				   Let(language, "second", "Instance.new('Part')") +
				   "first.Parent = group\n"
				   "second.Parent = group\n"
				   "group.Parent = workspace\n" +
				   Let(language, "released", Call(language, "group", "Break()")) +
				   Say(language,
					   Cat(language,
						   {Text(language, "released"),
							"'/'",
							Text(language, "first.Anchored"),
							"'/'",
							Text(language, "second.Anchored"),
							"'/'",
							Text(language, Call(language, "group", "Break()"))}));
		},
		"2/false/false/0",
	};

	Both(probe);
}

TEST_CASE("invalid shared calls are refused in both languages", "[scripting][scriptcall]") {
	// `SetNetworkOwner` once read a null entity out of anything in JavaScript, so
	// `SetNetworkOwner(5)` was a silent hand-back to the server where Luau raised.
	// `IsNil` then `AsInstance` is one body that refuses in both. Unknown
	// properties likewise remain hidden from both signal adapters.
	//
	// Written as receiver-and-call pairs rather than a parity list because what is
	// asserted is a refusal, and `Answer` requires the chunk to run.
	const std::vector<std::pair<const char *, const char *>> PROBES = {
		{"Instance.new('Part')", "GetPropertyChangedSignal('Nonsense')"},
		{"Instance.new('Part')", "SetNetworkOwner(5)"},
		{"Instance.new('Part')", "SetNetworkOwner('nobody')"},
	};

	for (const Language language : LANGUAGES) {
		for (const auto &[receiver, probe] : PROBES) {
			Store store = Fresh("scriptcall.refusals");
			const auto runtime = MakeRuntime(store, language);
			REQUIRE(runtime != nullptr);

			const std::string source = Let(language, "subject", receiver) + Send(language, "subject", probe);

			INFO(source);
			CHECK_FALSE(runtime->Run(source.c_str()));
			CHECK_FALSE(runtime->LastError().empty());
		}
	}

	// The writable half still works, or the probes above would pass against a
	// binding that refused everything.
	for (const Language language : LANGUAGES) {
		Store store = Fresh("scriptcall.refusals.ok");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const std::string source = Let(language, "ok", "Instance.new('Part')") +
								   Send(language, "ok", "SetNetworkOwner()") +
								   Send(language, "ok", "GetPropertyChangedSignal('Transparency')");
		INFO(runtime->LastError());
		CHECK(runtime->Run(source.c_str()));
	}
}

TEST_CASE("the neutral table holds no duplicate names", "[scripting][scriptcall]") {
	// **Two rows for one name is one row nothing installs.** Both would be
	// walked, the second would overwrite the first, and the method a script
	// reached would be whichever came last - while the table read as offering
	// both. Cheap to check and impossible to see by reading the list.
	for (const InstanceMethod &left : NeutralInstanceMethods()) {
		size_t seen = 0;
		for (const InstanceMethod &right : NeutralInstanceMethods()) {
			seen += std::string(left.Name) == right.Name ? 1u : 0u;
		}
		INFO(left.Name);
		CHECK(seen == 1);
	}
}

TEST_CASE(
	"both VMs equip a real accessory through matching attachments", "[scripting][scriptcall][accessory]"
) {
	for (const auto language : LANGUAGES) {
		Store store = Fresh("scriptcall-accessory");
		engine::scene::InstallServices(store);
		const auto player = engine::scene::AddPlayer(store, "player", true);
		const auto character = engine::scene::LoadCharacter(store, player);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto source =
			Let(language, "players", Call(language, "game", "GetService('Players')")) +
			Let(language, "character", "players.LocalPlayer.Character") +
			Let(language, "humanoid", Call(language, "character", "FindFirstChild('Humanoid')")) +
			Let(language, "head", Call(language, "character", "FindFirstChild('Head')")) +
			Let(language, "hat", "Instance.new('Accessory')") +
			Let(language, "handle", "Instance.new('Part')") +
			"handle.Name = 'Handle'\nhandle.Parent = hat\n" +
			Let(language, "mount", "Instance.new('Attachment')") +
			"mount.Name = 'HatAttachment'\nmount.CFrame = CFrame.new(0, 0.25, 0)\nmount.Parent = handle\n" +
			Let(language, "target", "Instance.new('Attachment')") +
			"target.Name = 'HatAttachment'\ntarget.CFrame = CFrame.new(0, 0.5, 0)\ntarget.Parent = "
			"head\n" +
			Say(language, Call(language, "humanoid", "AddAccessory(hat)"));
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text() == "true");
		const auto hat = store.FindFirstChildWhichIsA(character, engine::scene::AccessoryClass());
		REQUIRE(hat != engine::ecs::NULL_ENTITY);
		engine::scene::PoseCharacters(store);
		const auto points = *store.Get<engine::scene::Accessory>(hat);
		CHECK(
			(engine::scene::ResolveAttachment(store, points.HandleAttachment).Position -
			 engine::scene::ResolveAttachment(store, points.CharacterAttachment).Position)
				.Magnitude() < .0001f
		);
		const auto detach = Let(language,
								"release",
								Call(language, "game", "GetService('Players')") + ".LocalPlayer.Character") +
							Let(language,
								"accessoryToRelease",
								Call(language, "release", "FindFirstChildWhichIsA('Accessory')")) +
							"accessoryToRelease.Parent = workspace\n";
		REQUIRE(runtime->Run(detach.c_str()));
		engine::scene::PoseCharacters(store);
		REQUIRE_FALSE(store.Has<engine::scene::CharacterLimb>(store.ParentOf(points.HandleAttachment)));
	}
}

TEST_CASE(
	"both VMs cut camera pose and its previous sample together", "[scripting][scriptcall][camera-cut]"
) {
	for (const auto language : LANGUAGES) {
		Store store = Fresh("scriptcall-camera-cut");
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfClient();
		const auto runtime = MakeRuntime(store, language, limits);
		REQUIRE(runtime != nullptr);
		const auto source =
			Let(language, "camera", "Instance.new('Camera')") +
			"camera.Name = 'CutCamera'\ncamera.Parent = workspace\n" +
			(language == Language::Luau
				 ? "assert(camera:CutTo(CFrame.new(7, 8, 9)))\n"
				 : "if (!camera.CutTo(CFrame.new(7, 8, 9))) throw new Error('cut refused');\n");
		const bool ran = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ran);
		const auto workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(store.InstanceNameOf(workspace).Text() == "Workspace");
		const auto camera = store.FindFirstChild(workspace, "CutCamera");
		REQUIRE(camera != engine::ecs::NULL_ENTITY);
		CHECK(Store::IsPredicted(camera));
		CHECK(engine::ecs::IsClientLocalInstance(store, camera));
		REQUIRE(
			store.Get<engine::scene::Transform>(camera)->Frame.Position == engine::core::Vector3(7, 8, 9)
		);
		REQUIRE(
			store.Get<engine::scene::PreviousTransform>(camera)->Frame.Position ==
			engine::core::Vector3(7, 8, 9)
		);
	}
}

TEST_CASE(
	"an inline signal callback remains alive after disconnecting itself", "[scripting][signals][lifetime]"
) {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Store store = Fresh("scriptcall.self-disconnect");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const char *source = language == Language::Luau ? R"(
local connection
connection = game:GetService('RunService').Heartbeat:Connect(function()
    connection:Disconnect()
    workspace.Name = 'callback survived disconnect'
end)
)"
														: R"(
let connection;
connection = game.GetService('RunService').Heartbeat.Connect(() => {
    connection.Disconnect();
    workspace.Name = 'callback survived disconnect';
});
)";
		REQUIRE(runtime->Run(source));
		const bool first = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		REQUIRE(first);
		const auto workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);
		CHECK(store.InstanceNameOf(workspace).Text() == "callback survived disconnect");
		REQUIRE(runtime->Run("workspace.Name = 'disconnected callback stayed stopped'"));
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(store.InstanceNameOf(workspace).Text() == "disconnected callback stayed stopped");
	}
}
