// The upscaling lists, clicked through without a window.

#include "../src/UpscaleWidgets.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <imgui.h>
#include <imgui_internal.h>
#include <vector>

TEST_SUITE_ID("studio.upscalewidgets")
TEST_DEPENDS("engine.scene.upscale-options")

using engine::scene::UpscaleOptions;
using engine::scene::Upscaler;

namespace {
	// One ImGui context and the mouse in it.
	struct Screen {
		ImGuiContext *Handle = ImGui::CreateContext();
		std::function<void()> Body;
		// Where the combo last drawn alone in the window is.
		ImVec2 Combo{};

		Screen() {
			ImGui::SetCurrentContext(Handle);
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = {1280.0f, 720.0f};
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.DeltaTime = 1.0f / 60.0f;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
			unsigned char *pixels = nullptr;
			int width = 0, height = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
		}
		~Screen() {
			ImGui::DestroyContext(Handle);
		}

		void Frame() {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({40.0f, 30.0f});
			ImGui::SetNextWindowSize({600.0f, 400.0f});
			ImGui::Begin("host", nullptr, ImGuiWindowFlags_NoTitleBar);
			Combo = ImGui::GetCursorScreenPos();
			Body();
			ImGui::End();
			ImGui::Render();
		}
		void Click(ImVec2 at) {
			ImGuiIO &io = ImGui::GetIO();
			io.AddMousePosEvent(at.x, at.y);
			Frame();
			io.AddMouseButtonEvent(0, true);
			Frame();
			io.AddMouseButtonEvent(0, false);
			Frame();
			Frame();
		}
		// Opens the first combo of the window and clicks one of its rows.
		void Pick(size_t row) {
			Frame();
			Click({Combo.x + 10.0f, Combo.y + 8.0f});
			const ImGuiWindow *list = ImGui::FindWindowByName("##Combo_00");
			REQUIRE(list != nullptr);
			REQUIRE(list->WasActive);
			Click(
				{list->Pos.x + 20.0f,
				 list->Pos.y + list->WindowPadding.y +
					 (static_cast<float>(row) + 0.4f) * ImGui::GetTextLineHeightWithSpacing()}
			);
		}
	};
}

TEST_CASE("the upscaler list offers what runs here and greys the rest", "[studio][upscale]") {
	Screen screen;
	UpscaleOptions options;
	size_t changes = 0;
	const std::vector<client::UpscalerChoice> choices{
		{Upscaler::Default, {}},
		{Upscaler::None, {}},
		{Upscaler::FSR2, {}},
		{Upscaler::DLSS, "the card is not one of NVIDIA's"},
	};
	screen.Body = [&] {
		changes += studio::DrawUpscaleSettings(options, choices, {1920, 1080}, "the game") ? 1 : 0;
	};
	screen.Pick(2);
	CHECK(options.Method == Upscaler::FSR2);
	CHECK(changes == 1);
	screen.Pick(3);
	CHECK(options.Method == Upscaler::FSR2);
	CHECK(changes == 1);
	// One that was chosen elsewhere is shown and kept, and nothing is written by looking at it.
	options.Method = Upscaler::DLSS;
	screen.Frame();
	screen.Frame();
	CHECK(options.Method == Upscaler::DLSS);
	CHECK(changes == 1);
}

TEST_CASE("the size lists hold what the upscaler takes", "[studio][upscale]") {
	Screen screen;
	float scale = 0.0f;
	Upscaler upscaler = Upscaler::FSR2;
	screen.Body = [&] { (void)studio::DrawRenderScale("##v", scale, upscaler, 1440, {1920, 1080}); };
	screen.Pick(4);
	CHECK(scale == 0.5f);
	screen.Pick(0);
	CHECK(scale == 0.0f);
	upscaler = Upscaler::Neural;
	screen.Pick(1);
	CHECK(scale == 0.5f);
	// No upscaler yet: every size there is.
	upscaler = Upscaler::Default;
	screen.Pick(7);
	CHECK(scale == 0.25f);

	int32_t lines = 0;
	screen.Body = [&] { (void)studio::DrawUpscaleTarget("##v", lines, {}); };
	screen.Pick(3);
	CHECK(lines == 1440);
	screen.Pick(0);
	CHECK(lines == 0);
}
