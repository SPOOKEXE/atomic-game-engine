// The shaders a frame brings are built in one batch, on a real device: the tables
// must be the ones that building them one after the other leaves.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

TEST_SUITE_ID("engine.render.shaderbuildgpu")
TEST_DEPENDS("engine.render.shaderadmission")
TEST_DEPENDS("engine.render.shaderlibrary")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	const core::Name OWNER("shader-build-owner");

	struct Pool {
		Pool() {
			parallel::Jobs::Start(4);
		}
		~Pool() {
			parallel::Jobs::Stop();
		}
	};

	// The refusals logged while it lives.
	struct Refusals {
		std::mutex Lock;
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;

		Refusals() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					if (entry.level < spdlog::level::err) return;
					const std::lock_guard guard(Lock);
					Lines.emplace_back(entry.payload.data(), entry.payload.size());
				}
			);
			core::Log::Logger().sinks().push_back(Sink);
		}
		~Refusals() {
			std::erase(core::Log::Logger().sinks(), Sink);
		}
	};

	// What a renderer holds for the owner, without the device's own pointers.
	struct Tables {
		using Impl = RendererAccess::Impl;
		std::map<uint64_t, std::tuple<assets::ContentHash, uint8_t, bool, std::vector<TargetFormats>>>
			Surfaces;
		std::map<
			uint64_t,
			std::tuple<assets::ContentHash, std::vector<core::Name>, TargetFormats, TargetFormats>>
			Passes;
		std::map<uint64_t, assets::ContentHash> RefusedSurfaces, RefusedPasses;

		explicit Tables(Renderer &renderer) {
			Impl &state = *RendererAccess::State(renderer);
			const auto formats = [](const TargetPipeline &pipeline) {
				return pipeline == nullptr ? 0 : pipeline.Formats;
			};
			for (auto &[key, variant] : state.ShaderVariants) {
				std::vector<TargetFormats> held;
				for (const TargetPipeline *pipeline : variant.Pipelines())
					held.push_back(formats(*pipeline));
				Surfaces.emplace(
					key, std::tuple{variant.CodeHash, variant.ArraySlots, variant.Deformed(), held}
				);
			}
			for (const auto &[key, pass] : state.PassPipelines)
				Passes.emplace(
					key,
					std::tuple{pass.CodeHash, pass.Images, formats(pass.Scratch), formats(pass.Composite)}
				);
			RefusedSurfaces.insert(state.ShaderRefusals[0].begin(), state.ShaderRefusals[0].end());
			RefusedPasses.insert(state.PassRefusals.begin(), state.PassRefusals.end());
		}

		bool operator==(const Tables &) const = default;
	};
}

TEST_CASE(
	"a frame with many new shaders leaves what building them one by one does", "[render][shader][gpu][.]"
) {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	const Pool pool;
	FixtureDevice together, single;
	together.Initialise();
	single.Initialise();

	ecs::Store store("shader-builds");
	const auto author = [&](const char *name, const std::string &code) {
		const ecs::Entity script = store.CreateInstance(scene::ShaderScriptClass(), name);
		REQUIRE(scene::SetShaderSource(store, script, code));
		return script;
	};
	const auto surface = [](const char *red) {
		return "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(" + std::string(red) +
			   ", 0.3, 0.6); }\n";
	};
	// Reads a slot no draw binds, which only the renderer can tell.
	const std::string far = "layout(set = 3, binding = 9) uniform Far { vec4 A; } far;\n";
	const std::string whole = "#version 450\nlayout(location = 0) out vec4 colour;\n";

	std::vector<core::Name> materials, passes;
	const auto material = [&](const char *name, const std::string &code) {
		const ecs::Entity used = store.CreateInstance(scene::MaterialClass(), "Material");
		store.GetMutable<scene::MaterialRef>(used)->Shader = core::Name(name);
		materials.emplace_back(name);
		return author(name, code);
	};
	const auto pass = [&](const char *name, const std::string &code) {
		const ecs::Entity used = store.CreateInstance(scene::RenderPassClass(), "Pass");
		store.GetMutable<scene::RenderPass>(used)->Shader = core::Name(name);
		passes.emplace_back(name);
		(void)author(name, code);
	};
	const ecs::Entity first = material("First", surface("0.1"));
	(void)material("Second", surface("0.2"));
	(void)material("Moving", surface("0.3") + "void Vertex(inout VertexInput v) { v.Position.x += 1.0; }\n");
	(void)material("Whole", whole + "void main() { colour = vec4(0.5); }\n");
	(void)material("Refused", whole + far + "void main() { colour = far.A; }\n");
	pass("Tint", "vec4 Pass(PassInput i) { return vec4(i.UV, 0.0, 0.5); }");
	pass("Named", "#pragma image mark\nvec4 Pass(PassInput i) { return mark(i.UV); }");
	pass("RefusedPass", far + "vec4 Pass(PassInput i) { return far.A; }");
	// Demanded twice, as two passes with one shader are.
	passes.push_back(passes.front());
	materials.push_back(materials.front());

	ShaderLibrary library;
	const auto prepare = [&](FixtureDevice &fixture, size_t surfaces, size_t overlays) {
		return fixture.Render.PrepareShaders(
			library, std::span(materials).first(surfaces), {}, {}, OWNER, std::span(passes).first(overlays)
		);
	};
	// @param surfaces How many materials the single one starts with.
	// @param overlays How many passes it holds already.
	const auto compare = [&](size_t surfaces, size_t overlays) {
		(void)library.Refresh(store, OWNER);
		Refusals refusals;
		CHECK(prepare(together, materials.size(), passes.size()));
		const std::vector<std::string> said = refusals.Lines;
		refusals.Lines.clear();
		// Each call brings at most one new shader, which is a batch of its own.
		for (size_t count = surfaces; count <= materials.size(); ++count)
			(void)prepare(single, count, overlays);
		for (size_t count = overlays + 1; count <= passes.size(); ++count)
			(void)prepare(single, materials.size(), count);
		CHECK(refusals.Lines == said);
		const Tables tables(together.Render);
		CHECK(tables == Tables(single.Render));
		// Nothing is left to build, and a refusal is said once.
		refusals.Lines.clear();
		CHECK_FALSE(prepare(together, materials.size(), passes.size()));
		CHECK(refusals.Lines.empty());
		return std::pair{tables, said};
	};

	const auto [tables, said] = compare(1, 0);
	CHECK(tables.Surfaces.size() == 4);
	CHECK(tables.Passes.size() == 2);
	CHECK(tables.RefusedSurfaces.size() == 1);
	CHECK(tables.RefusedPasses.size() == 1);
	REQUIRE(said.size() == 2);
	CHECK(said[0].find("shader 'Refused': reads 'Far' at set 3 binding 9") != std::string::npos);
	CHECK(said[1].find("pass 'RefusedPass': reads 'Far' at set 3 binding 9") != std::string::npos);

	// An edit replaces one of them, together with a new one.
	REQUIRE(scene::SetShaderSource(store, first, surface("0.7")));
	(void)material("Late", surface("0.8"));
	const auto edited = compare(materials.size() - 1, passes.size()).first;
	const uint64_t key = Tables::Impl::ShaderVariantKey(core::Name("First"), OWNER);
	CHECK(edited.Surfaces.size() == 5);
	CHECK(std::get<0>(edited.Surfaces.at(key)) != std::get<0>(tables.Surfaces.at(key)));
	CHECK(edited.Passes == tables.Passes);

	// Off and on again, the passes of the world draw with the pipelines they had.
	const auto pipelines = [&] {
		std::map<uint64_t, const void *> held;
		for (const auto &[pass, variant] : RendererAccess::State(together.Render)->PassPipelines)
			held.emplace(pass, variant.Scratch.Handle);
		return held;
	};
	const auto built = pipelines();
	REQUIRE(built.size() == 2);
	for (const bool enabled : {false, true}) {
		store.Each<scene::RenderPass>([&](ecs::Entity, scene::RenderPass &pass) { pass.Enabled = enabled; });
		std::vector<core::Name> demanded;
		(void)scene::DemandedPassShaders(store, demanded);
		CHECK(library.Refresh(store, OWNER) == 0);
		CHECK_FALSE(together.Render.PrepareShaders(library, materials, {}, {}, OWNER, demanded));
		CHECK(pipelines() == built);
	}
}

namespace {
	// A world with a moving material and a pass, whose shaders are edited while it draws.
	struct EditedWorld {
		using Impl = RendererAccess::Impl;
		ecs::Store Store{"shader-edits"};
		ShaderLibrary Library;
		FixtureDevice Fixture;
		ecs::Entity Wall, Tint;
		const core::Name WallName{"EditedWall"}, TintName{"EditedTint"};

		EditedWorld() {
			gui::RegisterGuiClasses();
			scene::RegisterSceneClasses();
			Fixture.Initialise();
			Wall = Material("EditedWall", Surface(1));
			const ecs::Entity used = Store.CreateInstance(scene::RenderPassClass(), "Pass");
			Store.GetMutable<scene::RenderPass>(used)->Shader = TintName;
			Tint = Author("EditedTint", Pass(1));
		}
		ecs::Entity Author(const char *name, const std::string &code) {
			const ecs::Entity script = Store.CreateInstance(scene::ShaderScriptClass(), name);
			REQUIRE(scene::SetShaderSource(Store, script, code));
			return script;
		}
		// A script that a material names, and a surface drawn with it unless `worn` is false.
		ecs::Entity Material(const char *name, const std::string &code, bool worn = true) {
			const ecs::Entity used = Store.CreateInstance(scene::MaterialClass(), "Material");
			Store.GetMutable<scene::MaterialRef>(used)->Shader = core::Name(name);
			if (worn) Wear(name);
			return Author(name, code);
		}
		void Wear(const char *name) {
			Store.Set(Store.Create(), scene::SurfaceAppearance{.Shader = core::Name(name)});
		}
		// Red for an odd number and green for an even one. The hook gives it every pipeline there is.
		static std::string Surface(int number) {
			const std::string far = std::to_string(number) + ".0e-6";
			return "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = " +
				   (number % 2 == 1 ? "vec3(0.9, " + far + ", 0.0)" : "vec3(0.0, 0.9, " + far + ")") +
				   "; }\nvoid Vertex(inout VertexInput v) { v.Position.x += " + far + "; }\n";
		}
		static std::string Pass(int number) {
			return "vec4 Pass(PassInput i) { return vec4(0.0, 0.0, 0.0, " + std::to_string(number) +
				   ".0e-6); }";
		}
		bool Prepare(ShaderEdits edits = ShaderEdits::Behind) {
			return PrepareWorldShaders(Store, OWNER, Library, Fixture.Render, nullptr, false, edits);
		}
		Impl &State() {
			return *RendererAccess::State(Fixture.Render);
		}
		// What the material draws with, and the two pipelines of the pass after it. The four
		// for display colour are left out, as nothing here draws materials straight to that, and
		// the four for fins, as this material has no layers.
		std::vector<const void *> Drawn() {
			std::vector<const void *> held;
			auto &variant = State().ShaderVariants.at(Impl::ShaderVariantKey(WallName, OWNER));
			const std::array unused{
				&variant.Opaque,
				&variant.Transparent,
				&variant.PackedOpaque,
				&variant.PackedTransparent,
				&variant.Fin,
				&variant.PackedFin,
				&variant.FinGBuffer,
				&variant.PackedFinGBuffer
			};
			for (const TargetPipeline *pipeline : variant.Pipelines())
				if (std::ranges::find(unused, pipeline) == unused.end()) held.push_back(pipeline->Handle);
			const auto &pass = State().PassPipelines.at(Impl::ShaderVariantKey(TintName, OWNER));
			held.insert(held.end(), {pass.Scratch.Handle, pass.Composite.Handle});
			return held;
		}
		assets::ContentHash DrawnHash(core::Name name) {
			const uint64_t key = Impl::ShaderVariantKey(name, OWNER);
			return name == WallName ? State().ShaderVariants.at(key).CodeHash
									: State().PassPipelines.at(key).CodeHash;
		}
		// Whether the library has words the device does not draw yet.
		bool Making(core::Name name) {
			return Library.Find(name, OWNER)->CodeHash != DrawnHash(name);
		}
		// Whether the material and the pass have pipelines at all.
		bool Ready() {
			return Fixture.Render.HasShader(WallName, OWNER) && Fixture.Render.HasPassShader(TintName, OWNER);
		}
		size_t Edits(Impl::ShaderFamily family) {
			return State().EditsOf(family).size();
		}
		// Whether what is drawn is what the script says now.
		bool Newest(core::Name name) {
			return Library.Find(name, OWNER)->Revision == scene::ShaderTextOf(Store, name).Revision &&
				   !Making(name);
		}
		// Prepares until `done`, and says whether that came. The limit only ends a run that hangs: on a
		// busy machine one shader may take most of a minute.
		template <class F> bool Until(F &&done) {
			const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(180);
			while (!done()) {
				if (std::chrono::steady_clock::now() > end) return false;
				(void)Prepare();
				if (parallel::Jobs::WorkerCount() > 0)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return true;
		}
	};
}

TEST_CASE(
	"an edited shader draws with its last pipelines until all the new ones are there",
	"[render][shader][gpu][reload][.]"
) {
	// The pipelines of the material, which come before those of the pass.
	constexpr size_t SURFACES = 10;
	EditedWorld world;
	ecs::Store &store = world.Store;
	const auto wall = [&](const std::string &code) {
		REQUIRE(scene::SetShaderSource(store, world.Wall, code));
	};
	const auto tint = [&](int number) {
		REQUIRE(scene::SetShaderSource(store, world.Tint, EditedWorld::Pass(number)));
	};
	// What was never built is not waited for either, though it is drawn with.
	CHECK_FALSE(world.Prepare());
	CHECK_FALSE(world.Ready());
	REQUIRE(world.Until([&] { return world.Ready(); }));
	REQUIRE(world.Drawn().size() == SURFACES + 2);
	CHECK(std::ranges::count(world.Drawn(), nullptr) == 0);
	CHECK_FALSE(world.Prepare());
	FixtureDevice waited;
	waited.Initialise();

	// Once without workers, where a task runs in the call after the one that started it.
	for (const bool workers : {false, true}) {
		INFO("workers " << workers);
		if (workers) parallel::Jobs::Start(4);
		const int from = workers ? 100 : 0;

		// The words change first, and the pipelines later: the material's all in one call, and the pass's.
		const auto first = world.Drawn();
		wall(EditedWorld::Surface(from + 2));
		CHECK(world.Until([&] { return world.Making(world.WallName); }));
		CHECK(world.Drawn() == first);
		tint(from + 2);
		size_t surfaces = 0, passes = 0;
		for (auto last = first; !world.Newest(world.WallName) || !world.Newest(world.TintName);) {
			const bool changed = world.Prepare();
			const auto now = world.Drawn();
			const auto kept = [&](size_t begin, size_t end) {
				size_t same = 0;
				for (size_t index = begin; index < end; ++index)
					same += now[index] == last[index];
				return same;
			};
			CHECK((kept(0, SURFACES) == SURFACES || kept(0, SURFACES) == 0));
			CHECK((kept(SURFACES, SURFACES + 2) == 2 || kept(SURFACES, SURFACES + 2) == 0));
			CHECK(changed == (now != last));
			surfaces += kept(0, SURFACES) == 0;
			passes += kept(SURFACES, SURFACES + 2) == 0;
			last = now;
			std::this_thread::sleep_for(std::chrono::milliseconds(workers ? 1 : 0));
			if (surfaces + passes > 2) break;
		}
		CHECK(surfaces == 1);
		CHECK(passes == 1);
		CHECK(std::ranges::count(world.Drawn(), nullptr) == 0);
		// They are the ones that waiting for them leaves.
		{
			(void)PrepareWorldShaders(store, OWNER, world.Library, waited.Render, nullptr, false);
			CHECK(Tables(waited.Render) == Tables(world.Fixture.Render));
		}

		// Two quick edits and one more while the first is made: the newest is what stays.
		tint(from + 3);
		CHECK(world.Until([&] { return world.Making(world.TintName); }));
		tint(from + 4);
		(void)world.Prepare();
		tint(from + 5);
		CHECK(world.Until([&] { return world.Newest(world.TintName); }));
		const auto kept = world.Drawn();
		for (int call = 0; call < 30; ++call)
			CHECK_FALSE(world.Prepare());
		CHECK(world.Drawn() == kept);

		// Taken back while it is made: what is made goes, and nothing changes.
		wall(EditedWorld::Surface(from + 6));
		CHECK(world.Until([&] { return world.Making(world.WallName); }));
		wall(EditedWorld::Surface(from + 2));
		(void)world.Library.Refresh(store, OWNER);
		for (int call = 0; call < 30; ++call)
			(void)world.Prepare();
		CHECK(world.Drawn() == kept);

		// One the device's rules refuse keeps the last one and says why, once.
		{
			Refusals refusals;
			wall(
				"#version 450\nlayout(location = 0) out vec4 colour;\n"
				"layout(set = 3, binding = 9) uniform Far { vec4 A; } far;\nvoid main() { colour = far.A; }\n"
			);
			CHECK(world.Until([&] { return !refusals.Lines.empty(); }));
			for (int call = 0; call < 30; ++call)
				CHECK_FALSE(world.Prepare());
			CHECK(world.Drawn() == kept);
			REQUIRE(refusals.Lines.size() == 1);
			CHECK(refusals.Lines[0].find("shader 'EditedWall': reads 'Far'") != std::string::npos);
		}

		// A new shader comes later too, also beside one that is made; a caller that waits gets both.
		wall(EditedWorld::Surface(from + 8));
		CHECK(world.Until([&] { return world.Making(world.WallName); }));
		const std::string fresh = "EditedFresh" + std::to_string(workers);
		(void)world.Material(
			fresh.c_str(),
			"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.1 * i.UV.x); }\n"
		);
		(void)world.Prepare();
		CHECK_FALSE(world.Fixture.Render.HasShader(core::Name(fresh), OWNER));
		CHECK(world.Until([&] { return world.Fixture.Render.HasShader(core::Name(fresh), OWNER); }));
		wall(EditedWorld::Surface(from + 12));
		CHECK(world.Prepare(ShaderEdits::Finish));
		CHECK(world.Newest(world.WallName));
		CHECK(world.State().ShaderRefusals[0].empty());

		// Who drags a value gives a new text every frame and still sees it move.
		// By the clock and not by frames: on a busy machine a build takes many more of them.
		size_t moved = 0;
		const auto patience = std::chrono::steady_clock::now() + std::chrono::seconds(60);
		for (int step = 0; moved < 3 && std::chrono::steady_clock::now() < patience; ++step) {
			tint(from + 10 + step);
			moved += world.Prepare();
			std::this_thread::sleep_for(std::chrono::milliseconds(workers ? 1 : 0));
		}
		CHECK(moved == 3);
		CHECK(world.Until([&] { return world.Newest(world.TintName); }));
		if (!workers) continue;

		// Its world goes while it is made, and comes back with all it had.
		wall(EditedWorld::Surface(from + 14));
		CHECK(world.Until([&] { return world.Making(world.WallName); }));
		world.Fixture.Render.DropContentOwner(OWNER);
		CHECK(world.State().ShaderVariants.empty());
		CHECK_FALSE(world.Prepare());
		CHECK(world.Until([&] { return world.Ready(); }));
		CHECK(world.Until([&] { return world.Newest(world.WallName); }));
		parallel::Jobs::Stop();
	}
}

TEST_CASE(
	"no call that goes on drawing waits for a shader it never had", "[render][shader][gpu][reload][.]"
) {
	EditedWorld world;
	CHECK(world.Prepare(ShaderEdits::Finish));
	FixtureDevice waited;
	waited.Initialise();
	using Family = EditedWorld::Impl::ShaderFamily;
	const auto has = [&](const std::string &name) {
		return world.Fixture.Render.HasShader(core::Name(name), OWNER);
	};
	// Once without workers, where a task runs in the call after the one that started it.
	for (const bool workers : {false, true}) {
		INFO("workers " << workers);
		if (workers) parallel::Jobs::Start(4);
		const std::string tail = std::to_string(workers);
		int from = workers ? 40 : 20;

		// No call has it at once, whether something wears it or not, and all of it comes in one.
		for (const bool worn : {false, true}) {
			const std::string early = (worn ? "FirstWorn" : "FirstIdle") + tail;
			(void)world.Material(early.c_str(), EditedWorld::Surface(from++), worn);
			CHECK_FALSE(world.Prepare());
			CHECK_FALSE(has(early));
			CHECK(world.Until([&] { return has(early); }));
			CHECK_FALSE(world.Prepare());
			CHECK(world.Edits(Family::Surface) == 0);
		}

		// Whoever needs the exact picture has it at once, and not after other work behind the frame.
		const std::string exact = "FirstExact" + tail;
		(void)world.Material(exact.c_str(), EditedWorld::Surface(from++));
		CHECK(world.Until([&] { return world.Edits(Family::Surface) != 0 || has(exact); }));
		std::atomic<bool> enough = false;
		std::atomic<int> busy = 0;
		if (workers) {
			REQUIRE(world.State().ShaderTasks != nullptr);
			++busy;
			(void)world.State().ShaderTasks->Start("test.long-shader", [&] {
				const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
				while (!enough && std::chrono::steady_clock::now() < end)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				--busy;
			});
		}
		(void)world.Prepare(ShaderEdits::Finish);
		CHECK(has(exact));
		CHECK(world.Edits(Family::Surface) == 0);
		CHECK(busy == int(workers));
		enough = true;
		if (workers) world.State().ShaderTasks->Join();

		// So with a pass, on or off.
		for (const bool enabled : {false, true}) {
			const std::string pass = (enabled ? "FirstOn" : "FirstOff") + tail;
			const auto made = [&] { return world.Fixture.Render.HasPassShader(core::Name(pass), OWNER); };
			const ecs::Entity used = world.Store.CreateInstance(scene::RenderPassClass(), "Pass");
			*world.Store.GetMutable<scene::RenderPass>(used) = {
				.Shader = core::Name(pass), .Enabled = enabled
			};
			(void)world.Author(pass.c_str(), EditedWorld::Pass(from++));
			CHECK_FALSE(world.Prepare());
			CHECK_FALSE(made());
			CHECK(world.Until(made));
			CHECK(world.Edits(Family::Pass) == 0);
		}
		// They are the ones that waiting for them leaves.
		(void)PrepareWorldShaders(world.Store, OWNER, world.Library, waited.Render, nullptr, false);
		CHECK(Tables(waited.Render) == Tables(world.Fixture.Render));

		// Its material goes while its pipelines are made, and nothing is left of it.
		const std::string gone = "FirstGone" + tail;
		const ecs::Entity chosen = world.Store.CreateInstance(scene::MaterialClass(), "Material");
		world.Store.GetMutable<scene::MaterialRef>(chosen)->Shader = core::Name(gone);
		(void)world.Author(gone.c_str(), EditedWorld::Surface(from++));
		CHECK(world.Until([&] { return world.Edits(Family::Surface) != 0 || has(gone); }));
		world.Store.DestroyInstance(chosen);
		(void)world.Prepare();
		CHECK(world.Edits(Family::Surface) == 0);
		CHECK_FALSE(has(gone));
		if (workers) parallel::Jobs::Stop();
	}
}

TEST_CASE(
	"a lens, a grade, a content hook and a compute pass are made behind like a material",
	"[render][shader][gpu][reload][.]"
) {
	const Pool pool;
	EditedWorld world;
	ecs::Store &store = world.Store;
	const core::Name lens("BehindLens"), grade("BehindGrade"), hook("BehindHook"), scatter("BehindScatter");
	const auto whole = [](const char *red) {
		return "#version 450\nlayout(location = 0) out vec4 colour;\nvoid main() { colour = vec4(" +
			   std::string(red) + ", 0.0, 0.0, 1.0); }\n";
	};
	const ecs::Entity lensScript = store.CreateInstance(scene::LensShaderClass(), lens.Text());
	REQUIRE(scene::SetShaderSource(store, lensScript, whole("0.25")));
	const ecs::Entity effect = store.CreateInstance(ecs::Classes::Find(core::Name("ShaderLens")), "Lens");
	store.GetMutable<scene::ShaderLens>(effect)->Shader = lens;
	const ecs::Entity gradeScript = world.Author("BehindGrade", whole("0.5"));
	scene::SetPostProcessShader(store, grade);
	(void)world.Material("BehindHook", "vec4 Content(ContentInput i) { return vec4(0.0, 0.0, 1.0, 1.0); }\n");
	const ecs::Entity used = store.CreateInstance(scene::RenderPassClass(), "Pass");
	store.GetMutable<scene::RenderPass>(used)->Shader = scatter;
	(void)world.Author(
		"BehindScatter", "void Compute(PassInput i, ivec2 pixel) { Store(pixel, vec4(i.UV, 0.0, 1.0)); }\n"
	);
	const auto prepare = [&](Renderer &renderer, ShaderEdits edits) {
		return PrepareWorldShaders(store, OWNER, world.Library, renderer, nullptr, true, edits);
	};
	Renderer &renderer = world.Fixture.Render;
	const uint64_t hookKey = EditedWorld::Impl::ShaderVariantKey(hook, OWNER);
	const auto count = [&] {
		return int(renderer.HasLensShader(lens, OWNER)) +
			   int(renderer.PostProcessShaderName(OWNER) == grade) +
			   int(renderer.HasPassShader(scatter, OWNER)) +
			   int(world.State().ContentVariants.contains(hookKey));
	};
	const auto until = [&](const auto &done) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!done() && std::chrono::steady_clock::now() < end) {
			(void)prepare(renderer, ShaderEdits::Behind);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return done();
	};
	const Refusals refusals;
	CHECK_FALSE(prepare(renderer, ShaderEdits::Behind));
	CHECK(count() == 0);
	CHECK(until([&] { return count() == 4 && world.Ready(); }));
	CHECK_FALSE(prepare(renderer, ShaderEdits::Behind));

	// They are what waiting for them leaves.
	FixtureDevice waited;
	waited.Initialise();
	CHECK(prepare(waited.Render, ShaderEdits::Finish));
	CHECK(waited.Render.LensShaderHash(lens, OWNER) == renderer.LensShaderHash(lens, OWNER));
	auto &exact = *RendererAccess::State(waited.Render);
	CHECK(
		exact.PostProcessPipelines.at(OWNER.Id()).CodeHash ==
		world.State().PostProcessPipelines.at(OWNER.Id()).CodeHash
	);
	const auto shape = [&](auto &state) {
		const auto &content = state.ContentVariants.at(hookKey);
		std::vector<bool> held{content.Clouds != nullptr, content.WeatherClouds != nullptr};
		for (const auto &pipelines :
			 {std::span<const TargetPipeline>(content.Particle),
			  std::span<const TargetPipeline>(content.Field),
			  std::span<const TargetPipeline>(&content.WeatherFallback, 1)})
			for (const TargetPipeline &pipeline : pipelines)
				held.push_back(pipeline != nullptr);
		held.push_back(!content.LayerSpirV.empty());
		return std::pair{content.CodeHash, held};
	};
	CHECK(shape(exact) == shape(world.State()));
	CHECK(std::ranges::count(shape(world.State()).second, false) == 0);
	CHECK(
		world.State().PassPipelines.at(EditedWorld::Impl::ShaderVariantKey(scatter, OWNER)).Compute != nullptr
	);

	// An edit of a drawn one leaves it as it was until the new one is there.
	const assets::ContentHash before = renderer.LensShaderHash(lens, OWNER);
	const void *const graded = world.State().PostProcessPipelines.at(OWNER.Id()).Pipeline.Handle;
	REQUIRE(scene::SetShaderSource(store, lensScript, whole("0.75")));
	REQUIRE(scene::SetShaderSource(store, gradeScript, whole("0.125")));
	CHECK_FALSE(prepare(renderer, ShaderEdits::Behind));
	CHECK(renderer.LensShaderHash(lens, OWNER) == before);
	CHECK(world.State().PostProcessPipelines.at(OWNER.Id()).Pipeline.Handle == graded);
	CHECK(until([&] {
		return renderer.LensShaderHash(lens, OWNER) != before &&
			   world.State().PostProcessPipelines.at(OWNER.Id()).Pipeline.Handle != graded;
	}));
	CHECK(refusals.Lines.empty());
}

TEST_CASE("owners that draw the same words share one set of pipelines", "[render][shader][gpu][reload][.]") {
	const Pool pool;
	EditedWorld world;
	using Impl = EditedWorld::Impl;
	const core::Name replica("shader-build-replica");
	const auto prepare = [&](core::Name owner) {
		(void)PrepareWorldShaders(
			world.Store, owner, world.Library, world.Fixture.Render, nullptr, false, ShaderEdits::Behind
		);
	};
	const auto until = [&](const auto &done) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!done() && std::chrono::steady_clock::now() < end)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return done();
	};
	const auto wall = [&](core::Name owner) -> const void * {
		const auto found = world.State().ShaderVariants.find(Impl::ShaderVariantKey(world.WallName, owner));
		return found == world.State().ShaderVariants.end() ? nullptr : found->second.HdrOpaque.Handle;
	};
	const auto tint = [&](core::Name owner) -> const void * {
		const auto found = world.State().PassPipelines.find(Impl::ShaderVariantKey(world.TintName, owner));
		return found == world.State().PassPipelines.end() ? nullptr : found->second.Scratch.Handle;
	};
	const auto same = [&] {
		return wall(OWNER) != nullptr && tint(OWNER) != nullptr && wall(OWNER) == wall(replica) &&
			   tint(OWNER) == tint(replica);
	};

	// Both ask at once, and one of them makes.
	CHECK(until([&] {
		prepare(OWNER);
		prepare(replica);
		return same();
	}));
	const void *const first = wall(OWNER);

	// The one that began is not drawn any more: the other goes on without it.
	REQUIRE(scene::SetShaderSource(world.Store, world.Wall, EditedWorld::Surface(2)));
	CHECK(until([&] {
		prepare(OWNER);
		return world.Edits(Impl::ShaderFamily::Surface) != 0;
	}));
	CHECK(until([&] {
		prepare(replica);
		return wall(replica) != first;
	}));
	prepare(OWNER);
	CHECK(same());

	// One owner goes, and the other keeps drawing with what they shared.
	const void *const shared = wall(replica);
	world.Fixture.Render.DropContentOwner(OWNER);
	CHECK(wall(OWNER) == nullptr);
	CHECK(wall(replica) == shared);
	CHECK(
		world.State().ShaderVariants.at(Impl::ShaderVariantKey(world.WallName, replica)).Users.use_count() ==
		1
	);
	// And who comes back takes it, in the first call.
	prepare(OWNER);
	CHECK(same());
}

// Frames go on while pipelines are made and replaced, two of them on the device at a time.
TEST_CASE("a part is drawn with one text of its shader or the next", "[render][shader][gpu][reload][.]") {
	const Pool pool;
	EditedWorld world;
	REQUIRE(world.Prepare(ShaderEdits::Finish));
	scene::DrawInstance row;
	row.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	row.Shader = world.WallName;
	row.HalfExtent = {4.0f, 4.0f, 0.5f};
	row.Frame.Position = {0.0f, 0.0f, -6.0f};
	SceneTarget target{65, 33};
	View view;
	view.World = 57;
	view.WorldName = view.ContentOwner = OWNER;
	view.Target = &target;
	view.Instances = std::span(&row, 1);
	scene::WorldLighting lighting;
	lighting.Ambient = {1, 1, 1};
	view.Lighting = lighting;
	world.Fixture.Render.SetLighting(lighting);
	const auto draw = [&] {
		OverlayImage overlay;
		view.Damage.Scene = true;
		(void)world.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	};
	// Whether the middle is the odd texts' red, or nothing where it is neither colour.
	const auto red = [&]() -> std::optional<bool> {
		const auto image = CapturePresentationResource(
			world.Fixture.Render, core::Name("composed-image"), view.Slot, 65, 33
		);
		const size_t middle = 16 * image.RowStrideBytes + 32 * 4;
		const int first = std::to_integer<int>(image.Bytes[middle]);
		const int second = std::to_integer<int>(image.Bytes[middle + 1]);
		if (std::abs(first - second) < 40) return {};
		return first > second;
	};
	draw();
	REQUIRE(red() == true);
	for (int edit = 2; edit <= 7; ++edit) {
		const bool now = edit % 2 == 1;
		const auto before = world.Drawn();
		REQUIRE(scene::SetShaderSource(world.Store, world.Wall, EditedWorld::Surface(edit)));
		size_t meanwhile = 0;
		CHECK(world.Until([&] {
			const bool same = world.Drawn()[0] == before[0];
			if (!same) return true;
			draw();
			// Reading the picture waits for the device, so most frames are left on their way.
			if (world.Making(world.WallName) && ++meanwhile % 8 == 1) CHECK(red() == !now);
			return false;
		}));
		INFO("edit " << edit);
		CHECK(meanwhile > 0);
		draw();
		draw();
		CHECK(red() == now);
	}
}

namespace {
	// How many of SDL's allocations are not given back yet, a pipeline and a shader being one or
	// more each. SDL's own count is not in this build.
	struct SdlMemory {
		static inline std::atomic<int64_t> Held = 0;
		static inline SDL_malloc_func Malloc = nullptr;
		static inline SDL_calloc_func Calloc = nullptr;
		static inline SDL_realloc_func Realloc = nullptr;
		static inline SDL_free_func Free = nullptr;

		SdlMemory() {
			SDL_GetMemoryFunctions(&Malloc, &Calloc, &Realloc, &Free);
			REQUIRE(SDL_SetMemoryFunctions(
				[](size_t size) { return ++Held, Malloc(size); },
				[](size_t count, size_t size) { return ++Held, Calloc(count, size); },
				[](void *memory, size_t size) { return Held += memory == nullptr, Realloc(memory, size); },
				[](void *memory) { Held -= memory != nullptr, Free(memory); }
			));
		}
		~SdlMemory() {
			SDL_SetMemoryFunctions(Malloc, Calloc, Realloc, Free);
		}
	};
}

TEST_CASE(
	"closing waits for the pipelines that are made and keeps none", "[render][shader][gpu][reload][.]"
) {
	const Pool pool;
	const SdlMemory memory;
	const auto left = [](bool edited) {
		const int64_t before = SdlMemory::Held;
		{
			EditedWorld world;
			REQUIRE(world.Prepare(ShaderEdits::Finish));
			if (edited) {
				REQUIRE(scene::SetShaderSource(world.Store, world.Wall, EditedWorld::Surface(2)));
				CHECK(world.Until([&] { return world.Making(world.WallName); }));
				// The programs are there and some of the pipelines, but not all.
				REQUIRE(world.State().ShaderTasks != nullptr);
				const auto &tasks = *world.State().ShaderTasks;
				const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
				while (tasks.Outstanding() < 2 && std::chrono::steady_clock::now() < end)
					std::this_thread::yield();
				while (tasks.Outstanding() > 12 && std::chrono::steady_clock::now() < end)
					std::this_thread::yield();
				CHECK(tasks.Outstanding() > 1);
			}
			const auto start = std::chrono::steady_clock::now();
			world.Fixture.Render.Shutdown();
			CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
		}
		return SdlMemory::Held - before;
	};
	// The first device leaves what SDL keeps for the whole program.
	(void)left(false);
	const int64_t plain = left(false);
	const int64_t edited = left(true);
	INFO(plain << " left without an edit, " << edited << " with");
	CHECK(edited <= plain);
}
