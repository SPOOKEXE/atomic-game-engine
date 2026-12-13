// The shop demo, read off its draw list: one press on its language button and
// everything on screen is in the next language.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.localization")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.localization_service")

using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;

namespace {
	struct StagedShopAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedShopAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~StagedShopAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Shop {
		StagedShopAssets Assets;
		engine::ecs::Store World{"examples.localization"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;
		engine::gui::CompileRequest Request;
		engine::gui::Compiled Compiled;
		engine::gui::Router Router;
		Entity Screen = NULL_ENTITY;

		bool Load(std::string_view systemLocale, std::string &error) {
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			if (!engine::examples::LoadScene(
					World,
					Systems,
					engine::examples::ExamplePath("Localization.luau"),
					error,
					&Runtime,
					&limits
				))
				return false;
			const auto *local = World.Resource<engine::scene::LocalPlayer>();
			if (Runtime == nullptr || local == nullptr) return false;
			if (!engine::scene::InstallLocalizationViewer(World, systemLocale)) return false;
			const Entity playerGui = World.FindFirstChild(local->Instance, "PlayerGui");
			World.EachChild(playerGui, [&](Entity child) {
				if (World.InstanceNameOf(child) == Name("ShopScreen")) Screen = child;
			});
			Request.ScreenGuis = engine::gui::ScreenGuiSource::PlayerGui;
			Request.Viewer = local->Instance;
			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;
			if (Screen == NULL_ENTITY || !Runtime->Heartbeat(0.0f)) return false;
			Draw();
			return true;
		}

		// What a host does each frame.
		void Draw() {
			Request.Catalogue = &engine::gui::WorldLocalization(World);
			Request.Locale = engine::scene::ViewerLocale(World);
			Request.Hovered = Router.Hovered();
			Request.Pressed = Router.Pressed();
			Compiled.Rebuild(World, Request);
		}

		Entity Find(std::string_view name) const {
			Entity found = NULL_ENTITY;
			World.EachDescendant(Screen, [&](Entity entity) {
				if (found == NULL_ENTITY && World.InstanceNameOf(entity) == Name(name)) found = entity;
			});
			return found;
		}

		// The text the draw list holds for an element.
		std::string Shown(std::string_view name) const {
			const Entity entity = Find(name);
			std::string text;
			for (const engine::gui::DrawCommand &command : Compiled.Commands().Commands)
				if (command.Source == entity && !command.Text.empty()) text = command.Text;
			return text;
		}

		bool Click(std::string_view name) {
			const auto *box = World.Get<engine::gui::Resolved>(Find(name));
			if (box == nullptr) return false;
			for (const bool down : {true, false}) {
				engine::gui::Pointer pointer;
				pointer.Position = {
					box->AbsolutePosition.X + box->AbsoluteSize.X * 0.5f,
					box->AbsolutePosition.Y + box->AbsoluteSize.Y * 0.5f
				};
				pointer.Down = down;
				pointer.ScreenOnly = true;
				const auto events = Router.Update(World, Compiled.Commands(), pointer);
				const std::vector<engine::gui::GuiEvent> copied(events.begin(), events.end());
				Runtime->DeliverGuiEvents(copied);
				Draw();
			}
			// One beat runs the handler, the next hears the change it made.
			bool beat = true;
			for (int step = 0; step < 2; step++) {
				World.FlushSignals();
				beat = Runtime->Heartbeat(0.0f) && beat;
			}
			Draw();
			return beat;
		}

		std::string Spoken() const {
			engine::ecs::AttributeValue value;
			return engine::ecs::GetAttribute(World, Screen, Name("Spoken"), value) ? value.String
																				   : std::string();
		}
	};
}

TEST_CASE("switching the language changes everything on screen", "[examples][localization][e2e]") {
	Shop shop;
	std::string error;
	const bool loaded = shop.Load("en", error);
	INFO(error);
	INFO((shop.Runtime != nullptr ? shop.Runtime->LastError() : std::string()));
	REQUIRE(loaded);

	struct Expected {
		const char *Locale;
		const char *Title;
		const char *Buy;
		const char *Coins;
		const char *Total;
		const char *Sale;
	};
	const auto check = [&](const Expected &expected) {
		INFO(expected.Locale);
		INFO(shop.Runtime->LastError());
		CHECK(engine::scene::ViewerLocale(shop.World) == expected.Locale);
		CHECK(shop.Shown("Title") == expected.Title);
		CHECK(shop.Shown("Buy") == expected.Buy);
		CHECK(shop.Shown("Coins") == expected.Coins);
		CHECK(shop.Shown("Total") == expected.Total);
		CHECK(shop.Shown("Sale") == expected.Sale);
		CHECK(shop.Shown("Next") == expected.Locale);
		CHECK(shop.Shown("Seller") == "Shop");
		CHECK(shop.Spoken() == expected.Coins);
	};

	check({"en", "Shop", "Buy a coin", "No coins", "Total 0 on 12/31/2026", "Sale: 25% off"});
	for (int coin = 0; coin < 3; coin++)
		REQUIRE(shop.Click("Buy"));
	check({"en", "Shop", "Buy a coin", "3 coins", "Total 3,703.5 on 12/31/2026", "Sale: 25% off"});

	REQUIRE(shop.Click("Next"));
	check(
		{"fr", "Boutique", "Acheter une pièce", "3 pièces", "Total 3 703,5 le 31/12/2026", "Solde : -25 %"}
	);
	REQUIRE(shop.Click("Next"));
	check({"de", "Laden", "Münze kaufen", "3 Münzen", "Summe 3.703,5 am 31.12.2026", "Sale: 25% off"});
	REQUIRE(shop.Click("Next"));
	check({"pl", "Sklep", "Kup monetę", "3 monety", "Razem 3703,5 dnia 31.12.2026", "Sale: 25% off"});

	// An edited table reaches the screen without a restart.
	const Entity table = engine::gui::LocalizationTables(shop.World).front();
	engine::gui::LocalizationDocument document;
	std::string source;
	engine::gui::DocumentReport report;
	REQUIRE(engine::gui::ReadLocalizationTable(shop.World, table, document, source, report));
	CHECK(document.Locales == std::vector<std::string>{"ar", "de", "fr", "pl"});
	REQUIRE(document.SetValue("Shop", "pl", "Sklepik"));
	REQUIRE(engine::gui::WriteLocalizationTable(shop.World, table, document));
	shop.Draw();
	CHECK(shop.Shown("Title") == "Sklepik");
}
