// The Luau adapter, used without the factory.
//
// **What this suite is for is the module boundary itself.** Every other
// scripting case reaches a VM through `scripthost::MakeRuntime`, which links
// both adapters - so a Luau adapter that had quietly come to need something out
// of `scriptjs` would still pass all of them. Here nothing but `scriptluau` and
// what it sits on is linked, so an edge that crossed to the other VM is a link
// error rather than a coupling nobody notices.
//
// The behaviour of a Luau runtime is asserted in `engine.scripthost.*`, where it
// is asserted against JavaScript's at the same time. This is deliberately thin.

#include <engine/assets/ContentHash.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/DataScriptExecutor.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scriptluau/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <luacodegen.h>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scriptluau.runtime")
TEST_TIER("fast")
// A script's vocabulary is the class tree, so a change to it has to re-run this.
TEST_DEPENDS("engine.scene.part")
TEST_DEPENDS("engine.scene.shaders")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeLuauRuntime;

namespace {
	// Registers the class tree, which is what `Instance.new` resolves against.
	// A `Store` is not movable, so this is a call rather than a factory.
	void RegisterClasses() {
		engine::scene::EnsureClassTree();
	}

	engine::ecs::Entity
	StageModule(Store &store, std::string_view path, std::string_view name, std::string_view source) {
		engine::scene::InstallServices(store);
		engine::script::RegisterScriptComponents();
		if (store.Resource<engine::script::SourceCache>() == nullptr) {
			store.SetResource(engine::script::SourceCache{});
		}
		store.ResourceMutable<engine::script::SourceCache>()->Set(engine::core::Name(path), source);
		const engine::ecs::Entity module = engine::script::MakeModule(store, path, name);
		REQUIRE(module != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(module, engine::scene::WorkspaceOf(store)));
		return module;
	}

	engine::script::DataScriptPackageRunResult RunFreshPackage(std::string_view source) {
		Store store("scriptluau_package_fresh");
		engine::scene::InstallServices(store);
		const auto runtime = MakeLuauRuntime(
			store,
			{
				.DataCapture = {},
				.DataLifecycle = {},
				.MemoryBytes = 64u * 1024u * 1024u,
				.StepBudget = 200u * 1000u * 1000u,
				.JobBudget = 100u * 1000u,
				.Role = engine::script::HostRole::OfServer(),
				.Origin = engine::script::ScriptOrigin::Game,
				.Capabilities = engine::script::ScriptCapabilities::None,
				.PackageOnly = true,
			}
		);
		engine::script::DataScriptPackage package;
		const engine::script::DataScriptPackageContext context(package, {});
		return runtime->RunDataScriptPackage(context, source, "package.luau");
	}

	void CheckPackageRefusal(std::string_view source, std::string_view reason) {
		const auto result = RunFreshPackage(source);
		CHECK(result.Terminal == engine::script::DataScriptPackageRunResult::State::Failed);
		CHECK(result.Error.find(reason) != std::string::npos);
	}
}

TEST_CASE(
	"the luau adapter opens a runtime on its own and builds into the world it was handed", "[scriptluau]"
) {
	// The luau adapter opens a runtime on its own.
	{
		RegisterClasses();
		Store store("scriptluau_test");

		const auto runtime = MakeLuauRuntime(store);
		REQUIRE(runtime != nullptr);
		CHECK(runtime->Which() == Language::Luau);
		CHECK(runtime->CanDiscardForWorldSwap());
		CHECK(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(runtime->CanDiscardForWorldSwap());
		CHECK(runtime->Run("local x = 1 + 1 assert(x == 2, 'arithmetic')"));
		CHECK_FALSE(runtime->CanDiscardForWorldSwap());
	}

	// The luau adapter builds into the world it was handed.
	{
		RegisterClasses();
		Store store("scriptluau_test");

		const auto runtime = MakeLuauRuntime(store);
		REQUIRE(runtime->Run("Instance.new('Part').Name = 'FromLuau'"));

		// Found by walking the world rather than by being handed a handle, because
		// what is being checked is that the adapter reached `script`'s object model
		// with no factory and no second VM in the process.
		engine::ecs::Entity part = engine::ecs::NULL_ENTITY;
		store.Each<const engine::scene::Transform, const engine::scene::Bounds>(
			[&](engine::ecs::Entity entity, const engine::scene::Transform &, const engine::scene::Bounds &) {
				part = entity;
			}
		);

		REQUIRE(part != engine::ecs::NULL_ENTITY);
		CHECK(store.InstanceNameOf(part).Text() == "FromLuau");
	}
}

TEST_CASE("the luau adapter exposes requested-byte allocator accounting", "[scriptluau][memory]") {
	RegisterClasses();
	Store store("scriptluau_memory");
	const auto runtime = MakeLuauRuntime(store);
	const auto snapshot = runtime->MemorySnapshot();
	CHECK(snapshot.Basis == engine::script::VmMemoryBasis::RequestedBytes);
	CHECK(snapshot.LiveBytes > 0);
	CHECK(snapshot.LiveBlocks > 0);
	REQUIRE(snapshot.PeakLiveBytes.has_value());
	CHECK(*snapshot.PeakLiveBytes >= snapshot.LiveBytes);
	CHECK(snapshot.GrowthBytes.has_value());
	CHECK(snapshot.GrowthOps.has_value());
}

TEST_CASE("retained Luau buffers raise live allocator bytes and blocks", "[scriptluau][memory]") {
	RegisterClasses();
	Store store("scriptluau_retained_memory");
	const auto runtime = MakeLuauRuntime(store);
	runtime->BeginMemoryWindow();
	const auto before = runtime->MemorySnapshot();
	REQUIRE(runtime->Run(R"(
		local retained = buffer.create(262144)
		task.defer(function() assert(buffer.len(retained) == 262144) end)
	)"));
	const auto after = runtime->MemorySnapshot();
	REQUIRE(after.PeakLiveBytes.has_value());
	REQUIRE(after.GrowthBytes.has_value());
	REQUIRE(after.GrowthOps.has_value());
	CHECK(after.LiveBytes >= before.LiveBytes + 262144);
	CHECK(after.LiveBlocks > before.LiveBlocks);
	CHECK(*after.PeakLiveBytes >= after.LiveBytes);
	CHECK(*after.GrowthBytes >= *before.GrowthBytes + 262144);
	CHECK(*after.GrowthOps > *before.GrowthOps);
}

TEST_CASE("refused Luau buffer allocation stays outside allocator counters", "[scriptluau][memory]") {
	RegisterClasses();
	Store store("scriptluau_bounded_memory");
	constexpr size_t limit = 8u * 1024u * 1024u;
	constexpr size_t refusedSize = 16u * 1024u * 1024u;
	engine::script::RuntimeLimits limits{};
	limits.MemoryBytes = limit;
	const auto runtime = MakeLuauRuntime(store, limits);
	const auto before = runtime->MemorySnapshot();
	REQUIRE(before.GrowthBytes.has_value());
	runtime->BeginMemoryWindow();
	CHECK_FALSE(runtime->Run("buffer.create(16 * 1024 * 1024)"));
	CHECK_FALSE(runtime->LastError().empty());
	const auto after = runtime->MemorySnapshot();
	REQUIRE(after.PeakLiveBytes.has_value());
	REQUIRE(after.GrowthBytes.has_value());
	CHECK(after.LiveBytes <= limit);
	CHECK(*after.PeakLiveBytes <= limit);
	// Compilation and error reporting may allocate, but the refused buffer
	// must not be charged as successful growth.
	CHECK(*after.GrowthBytes - *before.GrowthBytes < refusedSize);
	runtime->BeginMemoryWindow();
	const auto reset = runtime->MemorySnapshot();
	CHECK(reset.PeakLiveBytes == reset.LiveBytes);
	CHECK(reset.GrowthBytes == after.GrowthBytes);
}

TEST_CASE("Luau collects garbage before a heap near its limit refuses", "[scriptluau][memory]") {
	RegisterClasses();
	Store store("scriptluau_pressure");
	engine::script::RuntimeLimits limits{};
	limits.MemoryBytes = 64u * 1024u * 1024u;
	const auto runtime = MakeLuauRuntime(store, limits);
	// 40 MB stays live while 200 MB of short-lived buffers come and go.
	REQUIRE(runtime->Run(
		"local live = {}\n"
		"for i = 1, 40 do live[i] = buffer.create(1024 * 1024) end\n"
		"for i = 1, 200 do local scratch = buffer.create(1024 * 1024); buffer.writeu8(scratch, 0, i % 256) "
		"end\n"
		"assert(#live == 40)\n"
	));
	CHECK(runtime->MemorySnapshot().LiveBytes <= limits.MemoryBytes);
	// The limit still holds for memory that is live.
	CHECK_FALSE(runtime->Run("local keep = {} for i = 1, 80 do keep[i] = buffer.create(1024 * 1024) end"));
}

TEST_CASE("a data package can set a detached RigKeypoint joint", "[scriptluau][data-script-package]") {
	const auto result = RunFreshPackage(
		"local rig = Instance.new('SkinnedMeshPart')\n"
		"rig.JointCount = 1\n"
		"local nose = Instance.new('RigKeypoint')\n"
		"nose.Joint = 0\n"
		"nose.Parent = rig\n"
	);
	CHECK(result.Terminal == engine::script::DataScriptPackageRunResult::State::Completed);
	CHECK(result.Error.empty());
}

TEST_CASE(
	"a data package commits bulk mesh geometry before the call returns", "[scriptluau][data-script-package]"
) {
	engine::scene::EditableMeshClass();
	const auto result = RunFreshPackage(
		"local mesh = Instance.new('EditableMesh')\n"
		"local vertices = buffer.create(36)\n"
		"buffer.writef32(vertices, 12, 1)\n"
		"buffer.writef32(vertices, 28, 1)\n"
		"local indices = buffer.create(12)\n"
		"buffer.writeu32(indices, 4, 1)\n"
		"buffer.writeu32(indices, 8, 2)\n"
		"local layout = {VertexCount = 3, Stride = 12, Position = 0}\n"
		"assert(mesh:SetGeometryFromBuffer(layout, vertices, indices))\n"
		"assert(mesh.VertexCount == 3 and mesh.TriangleCount == 1)\n"
		// An index past the last vertex is refused and leaves the mesh as it was.
		"buffer.writeu32(indices, 8, 9)\n"
		"assert(not mesh:SetGeometryFromBuffer(layout, vertices, indices))\n"
		"assert(mesh.VertexCount == 3 and mesh.TriangleCount == 1)\n"
	);
	INFO(result.Error);
	CHECK(result.Terminal == engine::script::DataScriptPackageRunResult::State::Completed);
}

TEST_CASE("luau package runtime exposes only immutable package data", "[scriptluau][data-script-package]") {
	RegisterClasses();
	Store store("scriptluau_package");
	const auto runtime = MakeLuauRuntime(
		store,
		{
			.DataCapture = {},
			.DataLifecycle = {},
			.MemoryBytes = 64u * 1024u * 1024u,
			.StepBudget = 200u * 1000u * 1000u,
			.JobBudget = 100u * 1000u,
			.Role = engine::script::HostRole::OfServer(),
			.Origin = engine::script::ScriptOrigin::Game,
			.Capabilities = engine::script::ScriptCapabilities::None,
			.PackageOnly = true,
		}
	);
	engine::script::DataScriptPackage package;
	package.Seed = UINT64_MAX;
	package.Parameters.push_back({
		"count",
		{
			.Type = engine::script::DataScriptScalar::Kind::Integer,
			.Boolean = false,
			.Integer = INT64_MIN,
			.Number = 0.0,
			.String = {},
		},
	});
	std::vector<engine::script::DataScriptAssetInput> assets{{"input.bin", {std::byte{1}, std::byte{2}}}};
	package.Assets.push_back({"input.bin", engine::assets::Hasher::Of(assets.front().Bytes)});
	const engine::script::DataScriptPackageContext context(package, assets);
	const auto result = runtime->RunDataScriptPackage(
		context,
		"-- task.wait Promise Debris:AddItem in a harmless comment\nlocal text = 'task.wait TweenService "
		"ContextActionService RunService' assert(Package.parameters.count == '-9223372036854775808') "
		"assert(Package.seed == '18446744073709551615') assert(#Package.asset('input.bin') == 2) "
		"assert(Package.seedStream('same') == Package.seedStream('same')) "
		"local ok = pcall(function() Package.parameters.count = 5 end) assert(not ok)",
		"package.luau"
	);
	CHECK(result.Terminal == engine::script::DataScriptPackageRunResult::State::Completed);
}

TEST_CASE(
	"luau package source checking refuses syntax and strict type errors", "[scriptluau][data-script-package]"
) {
	std::string error;
	CHECK(
		engine::script::CheckLuauDataScriptPackageSource(
			"local count: number = 4\nlocal bytes: string = Package.asset('input.bin')\n"
			"local part = Instance.new('Part')\npart.Parent = workspace\nreturn count",
			"package.luau",
			error
		)
	);
	CHECK(error.empty());
	CHECK(
		engine::script::CheckLuauDataScriptPackageSource(
			"local lighting: Lighting = game:GetService('Lighting')\n"
			"lighting.Ambient = Color3.new(0.03, 0.04, 0.06)\n"
			"lighting.Brightness = 2.5\nlighting.ClockTime = 14",
			"package.luau",
			error
		)
	);
	CHECK(error.empty());

	CHECK_FALSE(engine::script::CheckLuauDataScriptPackageSource("local =", "package.luau", error));
	CHECK(error.starts_with("data-script package syntax error at "));
	CHECK(error.size() <= 512);

	CHECK_FALSE(
		engine::script::CheckLuauDataScriptPackageSource(
			"--!nonstrict\nlocal count: number = 'wrong'", "package.luau", error
		)
	);
	CHECK(error.starts_with("data-script package type error at "));
	CHECK(error.size() <= 512);
}

TEST_CASE(
	"luau package source checking matches the package-only vocabulary", "[scriptluau][data-script-package]"
) {
	std::string error;
	CHECK(
		engine::script::CheckLuauDataScriptPackageSource(
			"local axis: EnumItem = Enum.Axis.X\n"
			"local two: Vector2 = Vector2.new(1, 2)\n"
			"local vector: Vector3 = Vector3.new(1, 2, 3) + Vector3.one\n"
			"local dot: number = vector:Dot(Vector3.xAxis)\n"
			"local frame: CFrame = CFrame.new(vector)\n"
			"local size: UDim2 = UDim2.fromScale(1, 1)\n"
			"local range: NumberRange = NumberRange.new(1, 2)\n"
			"local sequence: NumberSequence = NumberSequence.new({NumberSequenceKeypoint.new(0, 1), "
			"NumberSequenceKeypoint.new(1, 0)})\n"
			"local colours: ColorSequence = ColorSequence.new(Color3.new())\n"
			"local ray: Ray = Ray.new(Vector3.zero, Vector3.one)\n"
			"local random: Random = Random.new(4)\n"
			"local date = DateTime.fromSimulated()\nlocal timestamp: number = date.UnixTimestamp\n"
			"local part = Instance.new('Part')\npart.Size = vector\npart.Anchored = true\npart.Parent = "
			"workspace\nlocal viaGame: Workspace = game:GetService('Workspace')\n"
			"return random:NextInteger(1, 2) + dot",
			"package.luau",
			error
		)
	);
	CHECK(error.empty());

	for (const std::string_view source :
		 {"return require('x')",
		  "return os.clock()",
		  "return debug.traceback()",
		  "return Scope.new()",
		  "return task.wait()",
		  "return task.cancel(nil)",
		  "return wait()",
		  "return spawn(function() end)",
		  "return delay(1, function() end)",
		  "return game:GetService('RunService')",
		  "return RunService:IsServer()"}) {
		CHECK_FALSE(engine::script::CheckLuauDataScriptPackageSource(source, "package.luau", error));
		CHECK(error.starts_with("data-script package type error at "));
	}

	std::string oversized(engine::script::DATA_SCRIPT_PACKAGE_MAX_SOURCE_BYTES + 1, ' ');
	CHECK_FALSE(engine::script::CheckLuauDataScriptPackageSource(oversized, "package.luau", error));
	CHECK(error == "data-script package source exceeds the static-check byte limit");
}

TEST_CASE(
	"luau packages refuse every deferred boundary in a fresh runtime", "[scriptluau][data-script-package]"
) {
	RegisterClasses();
	const auto lighting = RunFreshPackage(
		"local lighting = game:GetService('Lighting')\n"
		"lighting.Ambient = Color3.new(0.03, 0.04, 0.06)\n"
		"lighting.Brightness = 2.5\nlighting.ClockTime = 14\n"
		"assert(lighting.Brightness == 2.5 and lighting.ClockTime == 14)"
	);
	CHECK(lighting.Terminal == engine::script::DataScriptPackageRunResult::State::Completed);
	CheckPackageRefusal("task.wait()", "data-script packages may not schedule deferred work");
	CheckPackageRefusal("task.defer(function() end)", "data-script packages may not schedule deferred work");
	CheckPackageRefusal("task.spawn(function() end)", "data-script packages may not schedule deferred work");
	CheckPackageRefusal(
		"task.delay(1, function() end)", "data-script packages may not schedule deferred work"
	);
	CheckPackageRefusal("workspace:WaitForChild('never', 1)", "data-script packages may not suspend");
	CheckPackageRefusal(
		"workspace.ChildAdded:Connect(function() end)", "data-script packages may not retain callbacks"
	);
	CheckPackageRefusal(
		"game:GetService('Debris'):AddItem(Instance.new('Part'), 1)",
		"data-script packages may not use services"
	);
	CheckPackageRefusal(
		"game:GetService('TweenService'):Create(Instance.new('Part'), TweenInfo.new(), {})",
		"data-script packages may not use services"
	);
	CheckPackageRefusal(
		"local part = Instance.new('Part')\npart:TweenSize(Vector3.new(1, 1, 1))",
		"data-script packages may not create tweens"
	);
	CheckPackageRefusal(
		"local part = Instance.new('Part')\npart:TweenPosition(Vector3.new(1, 1, 1))",
		"data-script packages may not create tweens"
	);
	CheckPackageRefusal(
		"game:GetService('ContextActionService'):BindAction('jump', function() end, false)",
		"data-script packages may not use services"
	);
	CheckPackageRefusal(
		"game:GetService('RunService').Heartbeat:Connect(function() end)",
		"data-script packages may not use services"
	);
	const auto scope = RunFreshPackage("assert(Scope == nil)");
	CHECK(scope.Terminal == engine::script::DataScriptPackageRunResult::State::Completed);
}

TEST_CASE("the luau adapter records a completed native binding", "[scriptluau][profile]") {
	RegisterClasses();
	Store store("scriptluau_profile_test");
	const auto runtime = MakeLuauRuntime(store);

	struct Collecting {
		Collecting() {
			engine::core::FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			engine::core::FrameGraph::SetEnabled(false);
		}
	} collecting;

	engine::core::FrameGraph::BeginFrame();
	// One number, as a direct form takes the call with three and records no span.
	REQUIRE(runtime->Run(
		"local part = Instance.new('Part') part.Name = 'Profiled' local value = Color3.new(1) "
		"assert(RunService:IsServer())"
	));
	engine::core::FrameGraph::EndFrame();

	int found = 0;
	bool foundSharedSurface = false;
	for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans()) {
		if (span.Name == "binding.luau.new") {
			found++;
			CHECK(span.Category == engine::core::ProfileCategory::Script);
			CHECK_FALSE(span.Reported);
		}
		foundSharedSurface = foundSharedSurface || span.Name == "binding.luau.IsServer";
	}
	CHECK(found >= 2);
	CHECK(foundSharedSurface);
}

// Past its first calls in a frame a binding is timed on a sample, and the
// span still carries a time for all of them.
TEST_CASE("a binding called thousands of times a frame records one timed span", "[scriptluau][profile]") {
	RegisterClasses();
	Store store("scriptluau_profile_sampled");
	const auto runtime = MakeLuauRuntime(store);
	engine::core::FrameGraph::SetEnabled(true);
	engine::core::FrameGraph::BeginFrame();
	const bool ran = runtime->Run(
		"local part = Instance.new('Part') part:SetAttribute('A', 1) "
		"for _ = 1, 5000 do assert(part:GetAttribute('A') == 1) end"
	);
	engine::core::FrameGraph::EndFrame();
	int spans = 0;
	float milliseconds = 0.0f;
	for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans()) {
		if (span.Name != "binding.luau.GetAttribute") continue;
		spans++;
		milliseconds += span.Milliseconds;
	}
	engine::core::FrameGraph::SetEnabled(false);
	INFO(runtime->LastError());
	REQUIRE(ran);
	CHECK(spans == 1);
	CHECK(milliseconds > 0.0f);
}

TEST_CASE("the luau adapter records source profile samples and yields", "[scriptluau][profile]") {
	RegisterClasses();
	Store store("scriptluau_source_profile_test");
	const auto runtime = MakeLuauRuntime(store);
	REQUIRE(runtime != nullptr);
	runtime->SetScriptProfiling(true);

	REQUIRE(runtime->Run(
		R"(
		local function counted()
			local total = 0
			for index = 1, 128 do
				total += index
			end
			return total
		end
		assert(counted() == 8256)
		task.wait()
		local function resumed()
			local total = 0
			for index = 1, 64 do total += index end
			return total
		end
		assert(resumed() == 2080)
	)",
		"source-profile.luau"
	));
	store.AdvanceTick(store.Time().Delta);
	REQUIRE(runtime->Heartbeat(store.Time().Delta));

	bool foundFunction = false;
	bool foundResumed = false;
	bool foundYield = false;
	bool foundYieldingBinding = false;
	for (const engine::script::ScriptProfileNode &node : runtime->Profile().Nodes()) {
		foundFunction =
			foundFunction || (node.Source == "source-profile.luau" && node.Function == "counted" &&
							  node.Samples > 0 && node.SelfNanoseconds > 0);
		foundResumed = foundResumed || (node.Source == "source-profile.luau" && node.Function == "resumed" &&
										node.Samples > 0 && node.SelfNanoseconds > 0);
		foundYield = foundYield || node.Yields > 0;
		for (const engine::script::ScriptProfileNode::Binding &binding : node.Bindings) {
			foundYieldingBinding =
				foundYieldingBinding || (binding.Name == "binding.luau.wait" && binding.Yields == 1);
		}
	}
	CHECK(foundFunction);
	CHECK(foundResumed);
	CHECK(foundYield);
	CHECK(foundYieldingBinding);
}

TEST_CASE("the source profile nests required modules under their caller", "[scriptluau][profile]") {
	RegisterClasses();
	Store store("scriptluau_required_profile_test");
	StageModule(
		store,
		"profiled-module.luau",
		"ProfiledModule",
		R"(
			local function moduleWork()
				local total = 0
				for index = 1, 128 do total += index end
				return total
			end
			return { Work = moduleWork }
		)"
	);
	const auto runtime = MakeLuauRuntime(store);
	REQUIRE(runtime != nullptr);
	runtime->SetScriptProfiling(true);
	REQUIRE(runtime->Run(
		"local module = require(workspace.ProfiledModule) assert(module.Work() == 8256)", "caller.luau"
	));

	bool nestedModule = false;
	for (const engine::script::ScriptProfileNode &node : runtime->Profile().Nodes()) {
		if (node.Source != "profiled-module.luau" || node.Parent == UINT32_MAX) {
			continue;
		}
		const engine::script::ScriptProfileNode &parent = runtime->Profile().Nodes()[node.Parent];
		nestedModule = parent.Source == "caller.luau";
		if (nestedModule) {
			break;
		}
	}
	CHECK(nestedModule);
}

TEST_CASE("luau refuses virtual classes and still creates their leaves", "[scriptluau]") {
	RegisterClasses();
	Store store("scriptluau_virtual_classes");

	const auto runtime = MakeLuauRuntime(store);
	CHECK_FALSE(runtime->Run("Instance.new('BasePart')"));
	CHECK(runtime->Run("assert(Instance.new('Part'):IsA('BasePart'))"));
}

// Scripts key tables by instance, so every path back to one entity must hand
// over the same userdata, and a weak-keyed entry must live while it is held.
TEST_CASE("every path to an instance returns one Luau value", "[scriptluau]") {
	RegisterClasses();
	Store store("scriptluau_instance_identity");

	const auto runtime = MakeLuauRuntime(store);
	const bool ran = runtime->Run(R"(
local m = Instance.new('Model')
m.Name = 'Held'
m.Parent = workspace
local found = workspace:FindFirstChildOfClass('Model')
assert(rawequal(found, m) and found == m)
assert(({ [m] = true })[workspace:FindFirstChild('Held')])
local listed = false
for _, child in workspace:GetChildren() do
    listed = listed or rawequal(child, m)
end
assert(listed)
assert(rawequal(m.Parent, workspace) and rawequal(game.Workspace, workspace))
local weak = setmetatable({}, { __mode = 'k' })
weak[m] = 1
found = nil
for _ = 1, 200000 do local _ = {} end
assert(weak[workspace.Held] == 1)
)");
	INFO(runtime->LastError());
	CHECK(ran);
}

TEST_CASE("luau creates shader scripts and writes their source", "[scriptluau][shaders]") {
	RegisterClasses();
	engine::scene::ShaderScriptClass();
	Store store("scriptluau_shader_test");

	const auto runtime = MakeLuauRuntime(store);
	REQUIRE(runtime->Run(R"(
		local shader = Instance.new("ShaderScript")
		shader.Name = "Generated"
		local before = shader.Revision
		shader.Source = "#version 450\nvoid main() {}"
		assert(shader.Source == "#version 450\nvoid main() {}", "source did not round-trip")
		assert(shader.Revision > before, "source write did not move the revision")
	)"));

	const engine::scene::ShaderText shader =
		engine::scene::ShaderTextOf(store, engine::core::Name("Generated"));
	REQUIRE(shader.Found);
	CHECK(shader.Code == "#version 450\nvoid main() {}");
	CHECK(shader.Revision > 0);
}

TEST_CASE("module factories and deferred Luau work keep their caller side", "[scriptluau][client]") {
	using namespace engine;
	RegisterClasses();
	Store store("scriptluau_module_ownership");
	StageModule(store, "factory.luau", "Factory", R"(
local server = game:GetService('RunService'):IsServer()
local initial = Instance.new('Part', workspace)
initial.Name = server and 'ServerModuleInit' or 'ClientModuleInit'
return function(name)
    assert(game:GetService('RunService'):IsServer() == server)
    local part = Instance.new('Part', workspace)
    part.Name = name
end
)");
	const std::string_view source = R"(
local server = game:GetService('RunService'):IsServer()
local prefix = server and 'ServerModule' or 'ClientModule'
local make = require(workspace.Factory)
make(prefix)
task.defer(function() make(prefix .. 'Deferred') end)
local changedEnvironment = function()
    local part = Instance.new('Part', workspace)
    part.Name = prefix .. 'Environment'
end
assert(not pcall(function()
    setfenv(changedEnvironment, {Instance = Instance, workspace = workspace})
end))
changedEnvironment()
)";
	const auto runtime = MakeLuauRuntime(store, {.Role = script::HostRole::OfBoth()});
	REQUIRE(runtime != nullptr);
	for (const bool client : {false, true}) {
		const auto path = client ? "client-module.luau" : "server-module.luau";
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), source);
		const auto instance = script::MakeScript(store, path, client ? "Client" : "Server", client);
		REQUIRE(instance != ecs::NULL_ENTITY);
		const bool ran = runtime->RunInstance(instance);
		INFO(runtime->LastError());
		REQUIRE(ran);
	}
	const bool ticked = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(ticked);
	for (const std::string_view suffix : {"", "Init", "Deferred", "Environment"}) {
		const auto client =
			store.FindFirstChild(scene::WorkspaceOf(store), "ClientModule" + std::string(suffix));
		const auto server =
			store.FindFirstChild(scene::WorkspaceOf(store), "ServerModule" + std::string(suffix));
		REQUIRE(client != ecs::NULL_ENTITY);
		REQUIRE(server != ecs::NULL_ENTITY);
		CHECK(ecs::Store::IsPredicted(client));
		CHECK(store.Has<ecs::ClientLocal>(client));
		CHECK_FALSE(ecs::Store::IsPredicted(server));
	}
}

TEST_CASE("copies of one script share a chunk and each reads its own script", "[scriptluau]") {
	using namespace engine;
	RegisterClasses();
	Store store("scriptluau_shared_chunk");
	store.SetResource(script::SourceCache{});
	store.ResourceMutable<script::SourceCache>()->Set(core::Name("copied.luau"), R"(
local name = script.Name
Instance.new('Part', workspace).Name = 'Ran' .. name
game:GetService('RunService').Heartbeat:Once(function()
	Instance.new('Part', workspace).Name = 'Beat' .. script.Name
end)
)");
	const auto runtime = MakeLuauRuntime(store);
	REQUIRE(runtime != nullptr);
	for (const std::string_view name : {"First", "Second"}) {
		const auto instance = script::MakeScript(store, "copied.luau", name);
		REQUIRE(instance != ecs::NULL_ENTITY);
		const bool ran = runtime->RunInstance(instance);
		INFO(runtime->LastError());
		REQUIRE(ran);
	}
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	for (const std::string_view name : {"RanFirst", "RanSecond", "BeatFirst", "BeatSecond"}) {
		INFO(name);
		CHECK(store.FindFirstChild(scene::WorkspaceOf(store), std::string(name)) != ecs::NULL_ENTITY);
	}
}

TEST_CASE("a second world loads the byte code the first one compiled", "[scriptluau][cache]") {
	using namespace engine;
	RegisterClasses();
	script::RegisterScriptComponents();
	// Not text any other case compiles, so the counts below are this case's.
	constexpr std::string_view PROGRAM = "Instance.new('Part', workspace).Name = 'SharedCode'";
	constexpr std::string_view LIBRARY = "return 'SharedLibrary'";
	constexpr std::string_view BROKEN = "local = 'shared code'";

	const auto start = [&](std::string_view name, script::ScriptOrigin origin) {
		Store store(name);
		scene::InstallServices(store);
		store.SetResource(script::SourceCache{});
		auto &cache = *store.ResourceMutable<script::SourceCache>();
		cache.Set(core::Name("shared_code.luau"), PROGRAM);
		cache.Set(core::Name("shared_library.luau"), LIBRARY);
		cache.Set(core::Name("shared_broken.luau"), BROKEN);
		const auto good = script::MakeScript(store, "shared_code.luau", "Good");
		const auto broken = script::MakeScript(store, "shared_broken.luau", "Broken");
		REQUIRE(store.SetParent(good, scene::WorkspaceOf(store)));
		REQUIRE(store.SetParent(broken, scene::WorkspaceOf(store)));
		const auto runtime = MakeLuauRuntime(store, {.Role = script::HostRole::OfServer(), .Origin = origin});
		REQUIRE(runtime != nullptr);
		CHECK(runtime->RunWorldScripts() == 1);
		// Text that does not compile is reported by the script that runs it, in
		// the second world as in the first.
		CHECK(runtime->LastError().find("shared_broken") != std::string::npos);
		CHECK(store.FindFirstChild(scene::WorkspaceOf(store), "SharedCode") != ecs::NULL_ENTITY);
	};

	const bool started = parallel::Jobs::WorkerCount() == 0;
	if (started) parallel::Jobs::Start(2);
	const uint64_t before = script::CompiledLuauChunks();
	start("scriptluau_code_first", script::ScriptOrigin::Game);
	const uint64_t first = script::CompiledLuauChunks();
	// The library too, which nothing required yet: it was compiled on the pool.
	CHECK(first == before + 3);
	start("scriptluau_code_second", script::ScriptOrigin::Game);
	CHECK(script::CompiledLuauChunks() == first);
	// A plugin compiles at another level, so it may not have the game's code.
	start("scriptluau_code_plugin", script::ScriptOrigin::Plugin);
	CHECK(script::CompiledLuauChunks() == first + 3);
	if (started) parallel::Jobs::Stop();
}

namespace {
	// A skinning loop over a 4096-vertex buffer that raises a digest of its
	// output bytes as its error, since a joined client may write nothing to the
	// world. `header` goes first, so `--!native` opts the whole chunk in.
	std::string SkinDigest(std::string_view header) {
		return std::string(header) + R"(
local count = 4096
local input, out = buffer.create(count * 12), buffer.create(count * 12)
for i = 0, count * 3 - 1 do buffer.writef32(input, i * 4, (i % 97) * 0.013 - 0.5) end
local function skin(m: {number})
	for v = 0, count - 1 do
		local o = v * 12
		local x, y, z = buffer.readf32(input, o), buffer.readf32(input, o + 4), buffer.readf32(input, o + 8)
		buffer.writef32(out, o, m[1] * x + m[2] * y + m[3] * z + m[4])
		buffer.writef32(out, o + 4, m[5] * x + m[6] * y + m[7] * z + m[8])
		buffer.writef32(out, o + 8, m[9] * x + m[10] * y + m[11] * z + m[12])
	end
end
skin({0.9, 0.1, 0, 0.2, -0.1, 0.95, 0.05, 0, 0, 0, 1.1, -0.3})
local hash = 5381
for i = 0, count * 12 - 1 do hash = (hash * 33 + buffer.readu8(out, i)) % 4294967296 end
local v = vector.create(1, 2, 3)
error(`{hash} {vector.dot(v, v)}`, 0)
)";
	}

	std::string RunDigest(
		engine::script::ScriptOrigin origin,
		std::string_view header,
		bool &native,
		engine::script::HostRole role = {}
	) {
		RegisterClasses();
		Store store("luau_native");
		engine::scene::InstallServices(store);
		const auto runtime = MakeLuauRuntime(store, {.Role = role, .Origin = origin});
		REQUIRE(runtime != nullptr);
		native = runtime->NativeCode();
		REQUIRE_FALSE(runtime->Run(SkinDigest(header)));
		const std::string said(runtime->LastError());
		return said.substr(0, said.find('\n'));
	}
}

TEST_CASE(
	"every runtime but a joined client's runs native code, and it agrees with bytecode",
	"[script][luau][native]"
) {
	using engine::script::HostRole;
	using engine::script::ScriptOrigin;
	const bool supported = luau_codegen_supported() != 0;
	bool native = false;
	const std::string interpreted = RunDigest(ScriptOrigin::Game, "", native);
	CHECK(interpreted.ends_with(" 14"));

	const struct {
		ScriptOrigin Origin;
		HostRole Role;
		bool Native;
	} HOSTS[] = {
		{ScriptOrigin::Plugin, {}, true},
		{ScriptOrigin::Game, HostRole::OfServer(), true},
		{ScriptOrigin::Game, HostRole::OfBoth(), true},
		{ScriptOrigin::Game, {.Server = false, .Client = true, .Studio = true}, true},
		// Its scripts came from a server somebody else may run.
		{ScriptOrigin::Game, HostRole::OfClient(), false},
	};
	for (const auto &host : HOSTS) {
		CHECK(RunDigest(host.Origin, "--!native", native, host.Role) == interpreted);
		CHECK(native == (host.Native && supported));
	}
}

// A plugin times its own work, so its `os.clock()` measures a loop. A game's
// only orders its reads on the per-tick sample, which keeps a replay exact.
TEST_CASE("only a plugin's os.clock measures work within a tick", "[scriptluau][clock]") {
	constexpr std::string_view source = R"(
local before = os.clock()
local sum = 0
for i = 1, 1000000 do sum += i end
local after = os.clock()
workspace.Name = after - before > 1e-5 and 'moved' or 'held'
)";
	for (const auto origin : {engine::script::ScriptOrigin::Game, engine::script::ScriptOrigin::Plugin}) {
		RegisterClasses();
		Store store("luau_clock");
		engine::scene::InstallServices(store);
		const auto runtime = MakeLuauRuntime(store, {.Role = {}, .Origin = origin});
		REQUIRE(runtime != nullptr);
		const bool ran = runtime->Run(source);
		INFO(runtime->LastError());
		REQUIRE(ran);
		const bool plugin = origin == engine::script::ScriptOrigin::Plugin;
		CHECK(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text() == (plugin ? "moved" : "held"));
	}
}

// Value fields and methods the VM reaches without `__index`: number fields
// read directly, methods dispatched by atom. Both must answer what `__index`
// answers, interpreted and native, including the failures.
TEST_CASE("value fields and methods answer the same through the VM's direct paths", "[scriptluau][values]") {
	constexpr std::string_view source = R"(
local v, w = Vector3.new(3, 4, 12), Vector3.new(1, 0, 0)
assert(v.X == 3 and v.y == 4 and v.Z == 12 and v.Magnitude == 13)
assert(v:Dot(w) == 3 and v:Cross(w) == Vector3.new(0, 12, -4))
local dot = v.Dot
assert(dot(v, w) == 3)
local c = Color3.new(0.25, 0.5, 1)
assert(c.R == 0.25 and c.g == 0.5 and c.B == 1 and c:Lerp(Color3.new(0.25, 0.5, 0), 0.5).B == 0.5)
local f = CFrame.new(1, 2, 3)
assert(f.X == 1 and f.y == 2 and f.Z == 3 and f:Inverse().X == -1)
-- One call site sees three types, then a table with a method of the same name.
local seen = {}
for _, value in {v, c, f, {Lerp = function() return 'table' end}} do
	seen[#seen + 1] = typeof(value:Lerp(value, 0))
end
assert(table.concat(seen, ',') == 'Vector3,Color3,CFrame,string', table.concat(seen, ','))
local function fails(call, needle)
	local ok, message = pcall(call)
	assert(not ok and string.find(tostring(message), needle, 1, true), tostring(message))
end
fails(function() return v:Nope() end, "Vector3 has no member 'Nope'")
fails(function() return v:Magnitude() end, 'attempt to call')
fails(function() return v:Dot(5) end, "'Dot'")
fails(function() return c:Dot(w) end, "Color3 has no member 'Dot'")
-- A Vector3 is a native vector that still names itself Vector3.
assert(typeof(v) == 'Vector3' and type(v) == 'vector')
assert(tostring(Vector3.new(1, 2, 3)) == '1.000000, 2.000000, 3.000000', tostring(Vector3.new(1, 2, 3)))
local keyed = {[Vector3.new(1, 2, 3)] = 'found'}
assert(keyed[Vector3.new(1, 2, 3)] == 'found', 'a Vector3 key is found by value')
assert(Vector3.new() == Vector3.zero and Vector3.new(4) == Vector3.new(4, 0, 0) and Vector3.new('1', 2) == Vector3.new(1, 2, 0))
assert((v - w) * 2 / 2 == Vector3.new(2, 4, 12) and -w == Vector3.new(-1, 0, 0) and v // Vector3.new(2, 2, 5) == Vector3.new(1, 2, 2))
fails(function() return v + 1 end, 'Vector3')
-- Every other value type: a field read directly, the same field by a name made as it runs, and a method both ways.
local spline = Spline.new({Vector3.zero, Vector3.xAxis, Vector3.new(1, 2, 0)})
local fields = {
	{Vector2.new(3, 4), {X = 3, x = 3, Y = 4, y = 4, Magnitude = 5}},
	{UDim.new(0.5, 7), {Scale = 0.5, Offset = 7}},
	{Rect.new(1, 2, 4, 8), {Width = 3, Height = 6}},
	{Region3.new(Vector3.zero, Vector3.new(2, 4, 6)), {Size = Vector3.new(2, 4, 6)}},
	{NumberRange.new(2, 5), {Min = 2, Max = 5}},
	{NumberSequenceKeypoint.new(0.5, 3, 0.25), {Time = 0.5, Value = 3, Envelope = 0.25}},
	{ColorSequenceKeypoint.new(0.5, c), {Time = 0.5, Value = c}},
	{TweenInfo.new(2, 'Linear', 'In', 3, true, 0.5), {Time = 2, DelayTime = 0.5, RepeatCount = 3, Reverses = true}},
	{Ray.new(v, Vector3.new(0, 0, 9)), {Origin = v, Direction = Vector3.zAxis}},
	{CFrame.new(1, 2, 3) * CFrame.Angles(0, 1, 0), {Position = Vector3.new(1, 2, 3), p = Vector3.new(1, 2, 3)}},
	{spline, {Length = spline:DistanceAtParameter(spline.SegmentCount)}},
}
for _, row in fields do
	local value: any, answers: any = row[1], row[2]
	for name, answer in answers do
		local made = string.sub('_' .. name, 2)
		assert(value[made] == answer, typeof(value) .. '.' .. name .. ' is ' .. tostring(value[made]))
	end
end
local a2, range, stop: any, info, ray = fields[1][1] :: any, fields[5][1] :: any, fields[6][1], fields[8][1] :: any, fields[9][1] :: any
assert(a2.X == 3 and a2.y == 4 and a2.Magnitude == 5 and range.Min == 2 and range.Max == 5 and stop.Envelope == 0.25)
assert(info.Time == 2 and info.RepeatCount == 3 and info.Reverses == true and ray.Origin == v and ray.Direction == Vector3.zAxis)
local turned: any = fields[10][1]
assert(turned.Position.Y == 2 and turned.ZVector == -turned.LookVector and turned.XVector == turned.RightVector and turned.YVector == turned.UpVector)
assert((turned.LookVector - turned:VectorToWorldSpace(-Vector3.zAxis)).Magnitude < 1e-5)
local methods = {
	{a2, 'Dot', Vector2.new(2, 1)},
	{UDim2.new(1, 2, 3, 4), 'Lerp', UDim2.new(0, 0, 0, 0), 0.5},
	{NumberSequence.new(1, 3), 'Evaluate', 0.5},
	{ColorSequence.new(c), 'Evaluate', 0.5},
	{info, 'Evaluate', 0.5},
	{ray, 'PointAt', 2},
	{spline, 'Tangent', 0.5},
	{DateTime.fromUnixTimestamp(5), 'ToIsoDate'},
}
local called = {
	a2:Dot(Vector2.new(2, 1)), UDim2.new(1, 2, 3, 4):Lerp(UDim2.new(0, 0, 0, 0), 0.5), NumberSequence.new(1, 3):Evaluate(0.5),
	ColorSequence.new(c):Evaluate(0.5), info:Evaluate(0.5), ray:PointAt(2), spline:Tangent(0.5), DateTime.fromUnixTimestamp(5):ToIsoDate(),
}
for index, row: any in methods do
	assert(row[1][row[2]](row[1], row[3], row[4]) == called[index], row[2])
	fails(function() return row[1]:Nope() end, typeof(row[1]) .. " has no member 'Nope'")
	fails(function() return row[1].Nope end, typeof(row[1]) .. " has no member 'Nope'")
end
local dice, same = Random.new(9), Random.new(9)
for _ = 1, 20 do
	assert(dice:NextNumber() == same.NextNumber(same) and dice:NextInteger(1, 6) == same.NextInteger(same, 1, 6))
end
fails(function() return dice.NextNumber(a2) end, 'Random')
fails(function() return a2:NextNumber() end, "Vector2 has no member 'NextNumber'")
workspace.Name = 'ok'
)";
	const struct {
		engine::script::ScriptOrigin Origin;
		std::string_view Header;
	} RUNS[] = {
		{engine::script::ScriptOrigin::Game, ""},
		{engine::script::ScriptOrigin::Plugin, "--!native\n"},
	};
	for (const auto &run : RUNS) {
		RegisterClasses();
		Store store("luau_value_direct");
		engine::scene::InstallServices(store);
		const auto runtime = MakeLuauRuntime(store, {.Role = {}, .Origin = run.Origin});
		REQUIRE(runtime != nullptr);
		const bool ran = runtime->Run(std::string(run.Header) + std::string(source));
		INFO(runtime->LastError());
		REQUIRE(ran);
		CHECK(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text() == "ok");
	}
}

// An instance method found by atom must be what the full `__index` lookup
// answers: a child cannot shadow it, `game` and a destroyed instance keep the
// full lookup, and a method read as a value is the same closure.
TEST_CASE("instance methods reached by atom answer what the full lookup answers", "[scriptluau][values]") {
	RegisterClasses();
	Store store("luau_instance_routes");
	engine::scene::InstallServices(store);
	const auto runtime = MakeLuauRuntime(store);
	REQUIRE(runtime != nullptr);
	const bool ran = runtime->Run(R"(
local part = Instance.new('Part')
part.Parent = workspace
local shadow = Instance.new('Folder')
shadow.Name = 'GetAttribute'
shadow.Parent = part
part:SetAttribute('Phase', 0)
for _ = 1, 50 do part:SetAttribute('Phase', part:GetAttribute('Phase') + 1) end
assert(part:GetAttribute('Phase') == 50)
assert(part.GetAttribute == part.GetAttribute and part.GetAttribute(part, 'Phase') == 50)
assert(part:FindFirstChild('GetAttribute') == shadow)
-- A method only the Workspace has, and no other instance.
assert(workspace.Blockcast == workspace.Blockcast and pcall(function() return workspace:Raycast(Vector3.zero, Vector3.xAxis) end))
for _, other in {part, shadow} do
	local found, refusal = pcall(function() return (other :: any):Raycast(Vector3.zero, Vector3.xAxis) end)
	assert(not found and string.find(refusal, 'Raycast', 1, true))
end
assert(game:GetService('Workspace') == workspace and workspace:FindFirstChild(part.Name) == part)
local ok = pcall(function() return part:Name() end)
assert(not ok)
local missing, why = pcall(function() return part:NoSuchMethod() end)
assert(not missing and string.find(why, 'NoSuchMethod', 1, true))
local function nameOf(x) return x.Name end
assert(nameOf({ Name = 'table' }) == 'table' and nameOf(part) == 'Part' and nameOf({ Name = 'again' }) == 'again')
for index = 1, 50 do
	part.Transparency = index / 100
	assert(math.abs(part.Transparency - index / 100) < 1e-6)
	part.Name = 'Part' .. index
end
assert(part.Name == 'Part50' and part:FindFirstChild('GetAttribute') == shadow)
local readOnly, refused = pcall(function() part.ClassName = 'Folder' end)
assert(not readOnly and string.find(refused, 'read-only', 1, true))
local wrong, rejected = pcall(function() part.Transparency = 'clear' end)
assert(not wrong and string.find(rejected, 'number expected', 1, true))
assert(typeof(part.Changed) == 'RBXScriptSignal')
part:Destroy()
assert(part.Parent == nil)
part.Transparency = 1
workspace.Name = 'ok'
)");
	INFO(runtime->LastError());
	REQUIRE(ran);
	CHECK(store.InstanceNameOf(engine::scene::WorkspaceOf(store)).Text() == "ok");
}
