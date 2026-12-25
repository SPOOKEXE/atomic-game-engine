// The shaders a frame brings are built in one batch, on a real device: the tables
// must be the ones that building them one after the other leaves.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <span>
#include <string>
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
