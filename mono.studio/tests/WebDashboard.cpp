// The Web Dashboard panel: its buttons, its port, and its row in the menu.

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <string_view>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.web_dashboard")
TEST_DEPENDS("engine.dashboard.page")

namespace studio {
	struct WebDashboardProbe {
		static EditorState &State(Editor &editor) {
			return *editor.State;
		}
		static void Draw(Editor &editor) {
			editor.DrawDashboard();
		}
	};
}

using studio::WebDashboardProbe;

namespace {
	// The middle of the button that starts and stops, below the status and the port.
	ImVec2 ToggleAt() {
		const ImGuiWindow *window = ImGui::FindWindowByName("Web Dashboard");
		REQUIRE(window != nullptr);
		const ImGuiStyle &style = ImGui::GetStyle();
		return {
			window->InnerRect.Min.x + style.WindowPadding.x + 60.0f,
			window->InnerRect.Min.y + style.WindowPadding.y + ImGui::GetTextLineHeight() +
				style.ItemSpacing.y * 2.0f + ImGui::GetFrameHeight() * 1.5f
		};
	}
}

TEST_CASE("the web dashboard panel starts and stops the page", "[studio][dashboard]") {
	panelpicture::Context context({700.0f, 260.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	studio::EditorState &state = WebDashboardProbe::State(editor);
	const auto draw = [&] { WebDashboardProbe::Draw(editor); };

	// A closed panel draws nothing and opens no port.
	panelpicture::Frame(draw);
	CHECK(ImGui::FindWindowByName("Web Dashboard") == nullptr);

	state.ShowWeb = true;
	state.WebPort = 0;
	panelpicture::Frame(draw);
	panelpicture::Frame(draw);
	CHECK_FALSE(state.Web.IsRunning());
	panelpicture::SavePanelPicture("web-dashboard-stopped");

	panelpicture::Click(draw, ToggleAt());
	REQUIRE(state.Web.IsRunning());
	CHECK(state.Web.Port() != 0);
	// The choice of a free port stays one.
	CHECK(state.WebPort == 0);
	CHECK(state.Web.Due());
	CHECK_FALSE(state.Web.Address().empty());
	panelpicture::SavePanelPicture("web-dashboard-running");

	// Closing the panel leaves the page running.
	state.ShowWeb = false;
	panelpicture::Frame(draw);
	CHECK(state.Web.IsRunning());
	state.ShowWeb = true;

	// The same port can be opened again straight after.
	const uint16_t port = state.Web.Port();
	panelpicture::Click(draw, ToggleAt());
	REQUIRE_FALSE(state.Web.IsRunning());
	state.WebPort = port;
	panelpicture::Click(draw, ToggleAt());
	REQUIRE(state.Web.IsRunning());
	CHECK(state.Web.Port() == port);

#if !defined(_WIN32)
	// A taken port is said and not opened. The next start that works clears it.
	studio::Editor other;
	studio::EditorState &refused = WebDashboardProbe::State(other);
	refused.ShowWeb = true;
	refused.WebPort = port;
	const auto drawOther = [&] { WebDashboardProbe::Draw(other); };
	panelpicture::Click(drawOther, ToggleAt());
	CHECK_FALSE(refused.Web.IsRunning());
	CHECK_FALSE(refused.WebFailure.empty());
	panelpicture::SavePanelPicture("web-dashboard-refused");
	refused.WebPort = 0;
	panelpicture::Click(drawOther, ToggleAt());
	CHECK(refused.Web.IsRunning());
	CHECK(refused.WebFailure.empty());
#endif
}

TEST_CASE("the web dashboard has its row below the control panel's", "[studio][dashboard]") {
	studio::Editor editor;
	const auto rows = editor.TopbarItems("Windows");
	for (size_t row = 0; row < rows.size(); row++) {
		if (std::string_view(rows[row].Label) != "Control (MCP)") continue;
		REQUIRE(row + 1 < rows.size());
		CHECK(std::string_view(rows[row + 1].Label) == "Web Dashboard");
		CHECK(rows[row + 1].Toggle == &WebDashboardProbe::State(editor).ShowWeb);
		return;
	}
	FAIL("no row for the control panel");
}
