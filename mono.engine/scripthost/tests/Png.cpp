// `Png` from both languages: each pixel shape round-trips through PNG bytes,
// the shapes agree with each other, and refused bytes answer the documented
// way. The codec itself is asserted in `engine.imagecodec.image`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.png")
TEST_DEPENDS("engine.imagecodec.image")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("png");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("every pixel shape round-trips through PNG bytes in both languages", "[scripting][png]") {
	const std::string luau = Answer(Language::Luau, R"(
		local pixels = buffer.create(2 * 2 * 4)
		for i = 0, 15 do buffer.writeu8(pixels, i, i * 16) end
		local png = Png.Encode(pixels, 2, 2)
		local back, w, h = Png.Decode(png)
		local flat = Png.ToArray(Png.FromArray({ 1, 2, 3, 4, 5, 6, 7, 8 }, 2, 1))
		local rows = Png.ToArray2D(Png.FromArray2D({ { { 9, 8, 7 } } }))
		local bad, reason = Png.Decode(buffer.create(4))
		workspace.Name = `{buffer.tostring(back) == buffer.tostring(pixels)} {w} {h} {flat[5]} {#flat} {rows[1][1][3]} {rows[1][1][4]} {bad == nil} {type(reason)}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const pixels = new Uint8Array(16);
		for (let i = 0; i < 16; ++i) pixels[i] = i * 16;
		const back = Png.Decode(Png.Encode(pixels, 2, 2));
		const same = new Uint8Array(back.Pixels).every((v, i) => v === pixels[i]);
		const flat = Png.ToArray(Png.FromArray([1, 2, 3, 4, 5, 6, 7, 8], 2, 1)).Pixels;
		const rows = Png.ToArray2D(Png.FromArray2D([[[9, 8, 7]]]));
		let threw = false;
		try { Png.Decode(new ArrayBuffer(4)); } catch (e) { threw = true; }
		workspace.Name = `${same} ${back.Width} ${back.Height} ${flat[4]} ${flat.length} ${rows[0][0][2]} ${rows[0][0][3]} ${threw} string`;
	)");
	CHECK(luau == "true 2 2 5 8 7 255 true string");
	CHECK(javascript == luau);
}

TEST_CASE("a pixel count that disagrees with the size raises", "[scripting][png]") {
	CHECK(Answer(Language::Luau, "Png.FromArray({1, 2, 3}, 1, 1)").starts_with("error:"));
	CHECK(Answer(Language::JavaScript, "Png.FromArray([1, 2, 3], 1, 1);").starts_with("error:"));
}
