#include "PlanetPanel.hpp"

#include "EditorState.hpp"
#include "RecordedWrite.hpp"
#include "SliderBoard.hpp"

#include <engine/assets/ContentForm.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <client/ContentDemand.hpp>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <imgui.h>
#include <iterator>
#include <numbers>
#include <random>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>
#include <system_error>
#include <utility>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::scene::PlanetGround;
	using engine::scene::PlanetMap;
	using engine::scene::TerrainPlanet;

	namespace {
		constexpr std::array<uint32_t, 5> SIDES{256, 512, 1024, 2048, 4096};
		constexpr const char *GLOBE_TEXTURE = "studio.planet/globe";
		constexpr uint32_t WIDEST_GLOBE = 1024;

		size_t MapBytes(uint32_t side) {
			return size_t(side) * side * PlanetMap::FACES * sizeof(engine::scene::PlanetCell);
		}

		// A planet's numbers without those that no land comes from, so that moving it is no new look.
		TerrainPlanet LandOnly(TerrainPlanet planet) {
			const TerrainPlanet usual;
			planet.Position = usual.Position;
			planet.Gravity = usual.Gravity;
			return planet;
		}

		// A property written by its number, whatever width it is declared with.
		bool PutNumber(
			Store &store,
			engine::world::WorldId world,
			Entity planet,
			std::string_view name,
			double number,
			CommandLog &commands
		) {
			using engine::ecs::PropertyType;
			for (const auto &property : store.PropertiesOf(planet)) {
				if (property.Name != Name(name)) continue;
				engine::game::PropertyValue value;
				value.Type = property.Type;
				if (property.Type == PropertyType::Int32)
					value.Int32 = int32_t(uint32_t(number));
				else if (property.Type == PropertyType::Int64)
					value.Int64 = int64_t(number);
				else if (property.Type == PropertyType::Float)
					value.Float = float(number);
				else
					return false;
				return WriteRecorded(store, world, planet, property, value, "Bake planet", &commands);
			}
			return false;
		}

		std::string Megabytes(size_t bytes) {
			std::array<char, 32> text{};
			(void)std::snprintf(text.data(), text.size(), "%.1f MB", double(bytes) / 1.0e6);
			return text.data();
		}

		// A label at the left and a number at the right of a line.
		void Fact(const char *label, const std::string &value) {
			const float from = ImGui::GetCursorPosX(), wide = ImGui::GetContentRegionAvail().x;
			ImGui::TextDisabled("%s", label);
			ImGui::SameLine();
			ImGui::SetCursorPosX(
				std::max(from + wide - ImGui::CalcTextSize(value.c_str()).x, ImGui::GetCursorPosX())
			);
			ImGui::TextUnformatted(value.c_str());
		}
		template <class... T> std::string Text(const char *format, T... values) {
			std::array<char, 128> text{};
			(void)std::snprintf(text.data(), text.size(), format, values...);
			return text.data();
		}

		// A bar of a layer's colours from `least` to `most`, with what its ends are.
		template <class Cell>
		void Scale(
			const PlanetGlobe &globe,
			GlobeLayer layer,
			const std::string &least,
			const std::string &most,
			Cell &&cell
		) {
			constexpr int STEPS = 48;
			const ImVec2 from = ImGui::GetCursorScreenPos();
			const float wide = ImGui::GetContentRegionAvail().x, high = engine::ui::Scaled(8.0f);
			ImGui::Dummy({wide, high});
			for (int step = 0; step < STEPS; ++step)
				ImGui::GetWindowDrawList()->AddRectFilled(
					{from.x + wide * float(step) / STEPS, from.y},
					{from.x + wide * float(step + 1) / STEPS, from.y + high},
					CellColour(globe, cell((float(step) + 0.5f) / STEPS), layer)
				);
			Fact(least.c_str(), most);
		}

		// What the colours of the globe mean.
		void DrawLegend(const PlanetGlobe &globe, GlobeLayer layer) {
			switch (layer) {
			case GlobeLayer::Height: {
				const float zero = globe.SeaLevel;
				Scale(globe, layer, Text("%.0f m", double(globe.Lowest)), "sea", [&](float share) {
					GlobeCell cell;
					cell.Sea = true;
					cell.Height = globe.Lowest + (zero - globe.Lowest) * share;
					return cell;
				});
				Scale(globe, layer, "shore", Text("%.0f m", double(globe.Highest)), [&](float share) {
					GlobeCell cell;
					cell.Height = zero + (globe.Highest - zero) * share;
					return cell;
				});
				break;
			}
			case GlobeLayer::Climate:
				for (const bool wet : {false, true})
					Scale(globe, layer, wet ? "wet, -25 C" : "dry, -25 C", "30 C", [&](float share) {
						GlobeCell cell;
						cell.Temperature = -25.0f + 55.0f * share;
						cell.Moisture = wet ? 255 : 0;
						return cell;
					});
				break;
			case GlobeLayer::Flow:
				Scale(globe, layer, "1 m3/s", "16000 m3/s", [&](float share) {
					GlobeCell cell;
					cell.Flow = PlanetMap::FlowCode(std::exp2(double(share) * 14.0));
					return cell;
				});
				break;
			case GlobeLayer::Plates:
				ImGui::TextDisabled("Darker under the sea");
				break;
			case GlobeLayer::Biomes: {
				const auto table = engine::scene::PlanetBiomeTable();
				for (size_t biome = 0; biome < table.size(); ++biome) {
					const float high = ImGui::GetTextLineHeight(), mark = engine::ui::Scaled(9.0f);
					const ImVec2 from = ImGui::GetCursorScreenPos();
					const float top = from.y + std::floor((high - mark) * 0.5f);
					ImGui::GetWindowDrawList()->AddRectFilled(
						{from.x, top}, {from.x + mark, top + mark}, BiomeColour(biome)
					);
					ImGui::Dummy({mark + engine::ui::Scaled(2.0f), high});
					ImGui::SameLine();
					Fact(
						std::string(table[biome].Name).c_str(),
						Text("%.1f %%", double(globe.BiomeShares[biome]) * 100.0)
					);
				}
				break;
			}
			}
		}
	}

	bool SameBake(const TerrainPlanet &one, const TerrainPlanet &other) {
		TerrainPlanet a = LandOnly(one), b = LandOnly(other);
		a.Map = b.Map = {};
		return a == b;
	}

	bool PutBake(
		Store &store,
		engine::world::WorldId world,
		Entity planet,
		const TerrainPlanet &numbers,
		std::string_view content,
		CommandLog &commands
	) {
		if (!store.Alive(planet) || !store.Has<TerrainPlanet>(planet)) return false;
		engine::game::PropertyValue map;
		map.Type = engine::ecs::PropertyType::Name;
		map.Name = Name(content);
		bool changed = WriteRecorded(store, world, planet, "Map", map, "Bake planet", commands);
		changed |= PutNumber(store, world, planet, "Seed", double(numbers.Seed), commands);
		changed |= PutNumber(store, world, planet, "Plates", double(numbers.Plates), commands);
		changed |= PutNumber(store, world, planet, "LandShare", double(numbers.LandShare), commands);
		changed |= PutNumber(store, world, planet, "Age", double(numbers.Age), commands);
		return changed;
	}

	std::filesystem::path LocalPlanetMaps::PathOf(const std::filesystem::path &baked, std::string_view name) {
		if (engine::assets::FormOfName(name) != engine::assets::ContentForm::Planet ||
			engine::assets::IsPackagedName(name))
			return {};
		const std::filesystem::path relative(name);
		// A place somebody sent must not name a file of this machine.
		if (relative.is_absolute() || relative.has_root_name() ||
			std::ranges::find(relative, std::filesystem::path("..")) != relative.end())
			return {};
		return baked / relative;
	}

	void LocalPlanetMaps::Keep(Name content, size_t bytes) {
		std::erase_if(Held, [&](const auto &held) { return held.first == content; });
		Held.emplace_back(content, bytes);
		Asked.insert(content);
	}

	std::vector<Name> LocalPlanetMaps::TakeSpare() {
		const auto named = [&](Name content) {
			return std::ranges::any_of(Named, [&](const auto &world) {
				return std::ranges::find(world.second, content) != world.second.end();
			});
		};
		size_t spare = 0;
		std::vector<Name> gone;
		// From the newest, so that the oldest goes first.
		for (auto at = Held.rbegin(); at != Held.rend(); ++at)
			if (!named(at->first) && (spare += at->second) > SPARE_BYTES) gone.push_back(at->first);
		std::erase_if(Held, [&](const auto &held) {
			return std::ranges::find(gone, held.first) != gone.end();
		});
		for (const Name content : gone)
			Asked.erase(content);
		return gone;
	}

	PlanetPanel::PlanetPanel() : ShellPicture("studio.planet", "", 0.5f, 0.35f) {}

	std::filesystem::path PlanetPanel::Baked() const {
		return Folder.empty() ? engine::assets::DefaultLocalPaths().Baked : Folder;
	}

	bool PlanetPanel::Paint(uint32_t side) {
		if (Globe == nullptr || side == 0) return false;
		uint64_t key = uint64_t(std::bit_cast<uintptr_t>(Globe.get())) ^ uint64_t(Layer) << 56 ^ side;
		for (const float value : {Orbit, Tip, Near})
			key = Fold(key, value);
		if (key == PixelKey && PixelsFine) return false;
		// What changed since the last frame may be changing still.
		const bool fine = key == PixelKey;
		Pixels.resize(size_t(side) * side * 4);
		DrawGlobe(*Globe, View(), Layer, side, fine, Pixels);
		PixelKey = key;
		PixelsFine = fine;
		PixelSide = side;
		return true;
	}

	bool PlanetPanel::AskPreview() {
		if (Planet == NULL_ENTITY || Waiting != nullptr || !Work.Preview(Draft)) return false;
		For = {World, Planet, Name, Draft, false};
		Status.clear();
		return true;
	}

	bool PlanetPanel::AskBake() {
		if (Planet == NULL_ENTITY || Waiting != nullptr) return false;
		// Nobody waits twice for the preview that is on show already.
		const bool known = Globe != nullptr && Tried && SameBake(*Tried, Draft);
		if (!Work.Bake(Draft, Side, Name, Baked(), known ? 0 : PLANET_PREVIEW_SIDE)) return false;
		For = {World, Planet, Name, Draft, true};
		Status.clear();
		return true;
	}

	void PlanetPanel::Forget(std::optional<engine::world::WorldId> world) {
		if (!world || For.World == *world) {
			if (Work.Running()) Work.Cancel();
			Waiting.reset();
		}
		if (!world || World == *world) {
			Looks.Cancel();
			Planet = NULL_ENTITY;
			World = {};
			Globe.reset();
			Shown.clear();
			Looked = 0;
			Last.reset();
			Status.clear();
		}
		if (world) {
			Maps.Named.erase(world->Index);
			Maps.ReadAt.erase(world->Index);
		} else {
			Maps.Named.clear();
			Maps.ReadAt.clear();
		}
	}

	void PlanetPanel::End() {
		Work.End();
		Looks.End();
		Waiting.reset();
		Maps.Readings.clear();
		Maps.Work.reset();
	}

	void Editor::KeepPlanetMap(Name content, const std::shared_ptr<const PlanetMap> &map) {
		engine::scene::SetPlanetMap(State->ContentPlanetMaps, content, map);
		EachOpenWorld([&](Store &store) { engine::scene::SetPlanetMap(store, content, map); });
	}

	void Editor::PumpLocalPlanetMaps() {
		PlanetPanel &panel = State->Planets;
		LocalPlanetMaps &maps = panel.Maps;
		bool changed = false;
		for (const WorldId world : Universe->Worlds())
			Universe->Enter(world, [&](Store &store) {
				const uint64_t revision = client::WantedContentRevision(store);
				const auto [read, fresh] = maps.ReadAt.try_emplace(world.Index, revision);
				if (!fresh && read->second == revision) return;
				read->second = revision;
				std::vector<Name> &named = maps.Named[world.Index];
				named.clear();
				store.Each<const TerrainPlanet>([&](Entity, const TerrainPlanet &planet) {
					if (planet.Map.IsValid()) named.push_back(planet.Map);
				});
				changed = true;
			});
		if (changed) {
			for (const auto &[world, named] : maps.Named)
				for (const Name content : named) {
					const auto &held = State->ContentPlanetMaps.Rows;
					if (std::ranges::find(held, content, &engine::scene::PlanetMaps::Row::Name) !=
							held.end() ||
						!maps.Asked.insert(content).second)
						continue;
					const std::filesystem::path path = LocalPlanetMaps::PathOf(panel.Baked(), content.Text());
					std::error_code ignored;
					if (path.empty() || !std::filesystem::is_regular_file(path, ignored)) continue;
					if (maps.Work == nullptr)
						maps.Work = std::make_unique<engine::parallel::TaskScope>(
							"studio.planet-maps",
							engine::parallel::TaskLane::Background,
							engine::core::ProfileCategory::Assets
						);
					maps.Readings.push_back(
						{content, maps.Work->Start("studio.planet-map", [path] {
							 std::ifstream file(path, std::ios::binary);
							 const std::string bytes((std::istreambuf_iterator<char>(file)), {});
							 std::string why;
							 auto map = PlanetMap::Read(
								 std::as_bytes(std::span(bytes.data(), bytes.size())),
								 &why,
								 PLANET_LARGEST_SIDE
							 );
							 if (map == nullptr) ENGINE_WARN("planets: {} {}", path.string(), why);
							 return map;
						 })}
					);
				}
			for (const Name content : maps.TakeSpare())
				KeepPlanetMap(content, nullptr);
		}
		if (maps.Work == nullptr) return;
		maps.Work->Poll();
		std::erase_if(maps.Readings, [&](LocalPlanetMaps::Reading &reading) {
			if (!reading.Map.Ready()) return false;
			if (const auto &map = reading.Map.Value(); map != nullptr) {
				KeepPlanetMap(reading.Content, map);
				maps.Keep(reading.Content, MapBytes(map->About().Side));
			}
			return true;
		});
		if (maps.Readings.empty()) maps.Work.reset();
	}

	void Editor::PumpPlanets() {
		if (Universe == nullptr) return;
		PlanetPanel &panel = State->Planets;
		PumpLocalPlanetMaps();
		if (auto globe = panel.Work.TakeGlobe()) {
			// Another planet may be on show by now.
			if (panel.For.World == panel.World && panel.For.Planet == panel.Planet) {
				panel.Globe = std::move(globe);
				panel.Shown = "seed " + std::to_string(panel.For.Numbers.Seed) + ", as it would be";
				panel.Tried = panel.For.Numbers;
			}
		}
		if (panel.Work.Poll()) {
			panel.Waiting = panel.Work.TakeBaked();
			const std::string &failure = panel.Work.Failure();
			if (panel.Work.Stopped())
				panel.Status = "stopped, nothing was changed";
			else if (!failure.empty())
				panel.Status = "not baked: " + failure;
			if (!failure.empty() && !panel.Work.Stopped()) ENGINE_WARN("planets: {}", failure);
		}
		if (panel.Waiting != nullptr) LandPlanet();
		if (panel.Looks.Poll() && panel.Looks.Stopped()) panel.Looked = 0;
	}

	void Editor::LandPlanet() {
		PlanetPanel &panel = State->Planets;
		const PlanetPanel::Order order = panel.For;
		const auto drop = [&](std::string why) {
			panel.Waiting.reset();
			panel.Status = "not used: " + std::move(why);
		};
		const auto worlds = Universe->Worlds();
		if (std::ranges::find(worlds, order.World) == worlds.end()) return drop("its world is closed");
		if (IsRunning(order.World)) {
			// Stop throws away what a run changed, and gives every instance its handle back.
			panel.Status = "baked, and goes on the planet at Stop";
			return;
		}
		bool there = false;
		Universe->Enter(order.World, [&](Store &store) {
			there = store.Alive(order.Planet) && store.Has<TerrainPlanet>(order.Planet);
		});
		if (!there) return drop(order.Name + " is gone");
		if (Commands == nullptr || AuthorityOf(order.World) != EditAuthority::Authoritative)
			return drop("this world is not edited here");
		const auto recording = Commands->TryBeginRecording("Bake planet");
		if (!recording) {
			panel.Status = "baked, and waits for the active edit to end";
			return;
		}
		std::string error;
		if (!panel.Waiting->Keep(error)) {
			FinishRecording(*recording, FinishOperation::Cancel);
			return drop(std::move(error));
		}
		const std::unique_ptr<BakedPlanet> baked = std::move(panel.Waiting);
		// First the map and then its name, so that the ground is made once.
		KeepPlanetMap(Name(baked->Content), baked->Map);
		panel.Maps.Keep(Name(baked->Content), MapBytes(baked->Map->About().Side));
		bool changed = false;
		Universe->Enter(order.World, [&](Store &store) {
			changed = PutBake(store, order.World, order.Planet, baked->Numbers, baked->Content, *Commands);
		});
		FinishRecording(*recording, changed ? FinishOperation::Commit : FinishOperation::Cancel);
		if (changed) MarkModified();
		panel.Last = {baked->Content, baked->Bytes, baked->Seconds, baked->Report};
		// The globe on show is of this very bake, and knows its plates.
		if (panel.World == order.World && panel.Planet == order.Planet) {
			panel.Looked = PlanetGround::Make(
							   [&] {
								   TerrainPlanet now = panel.Held;
								   now.Seed = baked->Numbers.Seed, now.Plates = baked->Numbers.Plates;
								   now.LandShare = baked->Numbers.LandShare, now.Age = baked->Numbers.Age;
								   now.Map = Name(baked->Content);
								   return LandOnly(now);
							   }(),
							   baked->Map
			)
							   ->Signature();
			panel.Shown = baked->Content;
		}
		if (!changed) panel.Status = "the planet has it already";
		ENGINE_INFO(
			"planets: {} baked in {:.1f} s, {}", baked->Content, baked->Seconds, Megabytes(baked->Bytes)
		);
	}

	void Editor::OpenPlanetPanel() {
		ShowPlanet = true;
		ImGui::SetWindowFocus("Planet");
	}

	void Editor::DrawPlanetPanel() {
		if (!ShowPlanet || Universe == nullptr) return;
		PlanetPanel &panel = State->Planets;
		ImGui::SetNextWindowSize(
			{engine::ui::Scaled(820.0f), engine::ui::Scaled(580.0f)}, ImGuiCond_FirstUseEver
		);
		if (!BeginPanel("Planet", &ShowPlanet)) {
			ImGui::End();
			return;
		}

		// --- read ---------------------------------------------------------------
		const WorldId world = SelectionWorld.IsValid() ? static_cast<WorldId>(SelectionWorld) : Active;
		Entity chosen = NULL_ENTITY;
		TerrainPlanet held;
		std::shared_ptr<const PlanetMap> map;
		bool smooth = true;
		if (world.IsValid())
			Universe->Enter(world, [&](Store &store) {
				const auto planet = [&](Entity entity) {
					return store.Alive(entity) && store.Has<TerrainPlanet>(entity);
				};
				for (const Entity selected : Selection)
					if (chosen == NULL_ENTITY && planet(selected)) chosen = selected;
				// Selecting something else keeps the one that was shown, or the world's first.
				if (chosen == NULL_ENTITY && panel.World == world && planet(panel.Planet))
					chosen = panel.Planet;
				if (chosen == NULL_ENTITY)
					store.Each<const TerrainPlanet>([&](Entity entity, const TerrainPlanet &) {
						if (chosen == NULL_ENTITY || entity.Id < chosen.Id) chosen = entity;
					});
				if (chosen == NULL_ENTITY) return;
				held = engine::scene::SanitizedPlanet(*store.Get<TerrainPlanet>(chosen));
				map = engine::scene::PlanetMapOf(store, held.Map);
				panel.Name = std::string(store.InstanceNameOf(chosen).Text());
				smooth = engine::scene::HasSmoothTerrain(store);
			});
		if (chosen == NULL_ENTITY) {
			panel.Planet = NULL_ENTITY;
			panel.Globe.reset();
			ImGui::TextWrapped("No TerrainPlanet in this world. Insert one under Workspace.Terrain.");
			if (!panel.Status.empty()) ImGui::TextWrapped("%s", panel.Status.c_str());
			ImGui::End();
			return;
		}
		const bool other = panel.Planet != chosen || panel.World != world;
		if (other) {
			panel.Planet = chosen;
			panel.World = world;
			panel.Globe.reset();
			panel.Shown.clear();
			panel.Looked = 0;
			if (panel.For.World != world || panel.For.Planet != chosen) panel.Last.reset();
		}
		// The numbers follow the planet until somebody changes them here, and the rest always does.
		if (other || !SameBake(held, panel.Held) || !(held.Map == panel.Held.Map)) {
			const TerrainPlanet mine = panel.Draft;
			const bool edited = !other && !SameBake(mine, panel.Held);
			panel.Draft = held;
			if (edited && held.Seed == panel.Held.Seed && held.Plates == panel.Held.Plates &&
				held.LandShare == panel.Held.LandShare && held.Age == panel.Held.Age) {
				panel.Draft.Seed = mine.Seed, panel.Draft.Plates = mine.Plates;
				panel.Draft.LandShare = mine.LandShare, panel.Draft.Age = mine.Age;
			}
		}
		panel.Held = held;
		TerrainPlanet &draft = panel.Draft;
		const bool edited = !SameBake(draft, held);
		const bool busy = panel.Work.Running(), mine = panel.For.World == world && panel.For.Planet == chosen;
		const auto ground = PlanetGround::Make(LandOnly(held), map);
		if (panel.Looked != ground->Signature() && !(busy && mine) && !edited) {
			if (panel.Looks.Running())
				panel.Looks.Cancel();
			else if (panel.Looks.Look(ground))
				panel.Looked = ground->Signature();
		}
		if (auto globe = panel.Looks.TakeGlobe()) {
			panel.Globe = std::move(globe);
			panel.Tried.reset();
			panel.Shown = map != nullptr	   ? std::string(held.Map.Text())
						  : held.Map.IsValid() ? "noise, as its map is not here"
											   : "noise, as it has no map";
		}

		// --- the numbers ----------------------------------------------------------
		const float gap = engine::ui::Scaled(4.0f);
		const ImVec2 room = ImGui::GetContentRegionAvail();
		const bool beside = room.x >= engine::ui::Scaled(520.0f);
		const float board = beside ? engine::ui::Scaled(230.0f) : room.x;
		ImGui::BeginChild("numbers", {board, beside ? 0.0f : engine::ui::Scaled(320.0f)});
		ImGui::TextUnformatted(panel.Name.c_str());
		ImGui::SameLine();
		ImGui::TextDisabled("%.6g km", double(held.Radius) / 1000.0);
		ImGui::SetItemTooltip(
			"Radius, SeaLevel, Temperature and HasAir count in the bake as well. They are in Properties"
		);
		ImGui::PushItemWidth(-1.0f);
		const TerrainPlanet usual;
		{
			const float dice = ImGui::CalcTextSize("Random").x + engine::ui::Scaled(16.0f);
			ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - dice - gap);
			ImGui::InputScalar("##seed", ImGuiDataType_U32, &draft.Seed, nullptr, nullptr, "seed %u");
			ImGui::SetItemTooltip("Another seed, another planet. 0 to 4294967295");
			ImGui::SameLine(0.0f, gap);
			if (BarChip("Random", false, "Another seed")) draft.Seed = std::random_device{}() % 1'000'000u;
		}
		float plates = float(draft.Plates), land = draft.LandShare * 100.0f;
		if (BarSlider(
				"##plates",
				"Plates",
				plates,
				float(engine::scene::PLANET_PLATES[0]),
				float(engine::scene::PLANET_PLATES[1]),
				float(usual.Plates),
				"%.0f",
				"How many there are at first. Few give large continents, many give islands"
			))
			draft.Plates = uint32_t(std::lround(plates));
		if (BarSlider(
				"##land", "Land", land, 0.0f, 100.0f, usual.LandShare * 100.0f, "%.0f %%", "Of the surface"
			))
			draft.LandShare = land / 100.0f;
		(void)BarSlider(
			"##age",
			"Age",
			draft.Age,
			engine::scene::PLANET_AGE[0],
			engine::scene::PLANET_AGE[1],
			usual.Age,
			"%.0f My",
			"For how many million years the plates move"
		);
		ImGui::PopItemWidth();
		draft = engine::scene::SanitizedPlanet(draft);
		for (const uint32_t side : SIDES) {
			if (side != SIDES.front()) ImGui::SameLine(0.0f, gap);
			if (BarChip(
					std::to_string(side).c_str(), panel.Side == side, "Cells along each of the six faces"
				))
				panel.Side = side;
		}
		ImGui::TextDisabled(
			"%.4g m a cell, %s in memory",
			double(held.Radius) * std::numbers::pi * 0.5 / panel.Side,
			Megabytes(MapBytes(panel.Side)).c_str()
		);

		// --- the work ---------------------------------------------------------------
		const bool editable = Commands != nullptr && AuthorityOf(world) == EditAuthority::Authoritative;
		if (busy) {
			ImGui::ProgressBar(
				panel.Work.Fraction(),
				{-1.0f, ImGui::GetTextLineHeight() + gap},
				Text(
					"%.0f %%  %s  %.0f s",
					double(panel.Work.Fraction()) * 100.0,
					panel.Work.Stage().c_str(),
					panel.Work.Seconds()
				)
					.c_str()
			);
			ImGui::BeginDisabled(panel.Work.Stopped());
			if (ImGui::Button("Cancel")) panel.Work.Cancel();
			ImGui::EndDisabled();
			if (panel.Work.Stopped()) {
				ImGui::SameLine();
				ImGui::TextDisabled("stopping");
			} else if (!mine) {
				ImGui::SameLine();
				ImGui::TextDisabled("%s", panel.For.Name.c_str());
			}
		} else {
			ImGui::BeginDisabled(panel.Waiting != nullptr);
			if (ImGui::Button("Preview")) (void)panel.AskPreview();
			ImGui::SetItemTooltip("Bakes it with 256 cells a face to look at, and changes nothing");
			ImGui::SameLine(0.0f, gap);
			ImGui::BeginDisabled(!editable);
			if (ImGui::Button("Bake")) (void)panel.AskBake();
			ImGui::EndDisabled();
			ImGui::SetItemTooltip(
				editable
					? "A preview first, then the map. It goes on the planet with these numbers, as one step"
					: "This world is not edited here"
			);
			ImGui::EndDisabled();
			if (edited) {
				ImGui::SameLine(0.0f, gap);
				if (ImGui::Button("Reset")) {
					draft = held;
					panel.Looked = 0;
				}
				ImGui::SetItemTooltip("The numbers the planet has");
			}
		}
		if (!panel.Status.empty()) ImGui::TextWrapped("%s", panel.Status.c_str());
		if (!smooth) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextWrapped("Terrain.Smooth is off, so the world does not show it");
			ImGui::PopStyleColor();
		}

		// --- what is known ------------------------------------------------------------
		// An undo takes a bake off its planet, and what is known of it with it.
		const bool baked = panel.Last && held.Map.Text() == panel.Last->Content;
		if (panel.Globe != nullptr || baked) ImGui::Separator();
		if (baked) {
			const PlanetPanel::Result &last = *panel.Last;
			Fact("Baked in", Text("%.1f s", last.Seconds));
			Fact("File", Megabytes(last.Bytes));
			ImGui::SetItemTooltip("%s", (panel.Baked() / last.Content).string().c_str());
			Fact("Lakes", Text("%zu, %zu of them salt", last.Report.Lakes, last.Report.SaltLakes));
			ImGui::TextDisabled("Publish the content to share it");
		}
		if (panel.Globe != nullptr) {
			const PlanetGlobe &globe = *panel.Globe;
			Fact("Land", Text("%.1f %%", double(globe.LandShare) * 100.0));
			if (!globe.Shows(panel.Layer)) panel.Layer = GlobeLayer::Height;
			DrawLegend(globe, panel.Layer);
		}
		ImGui::EndChild();
		if (beside) ImGui::SameLine();

		// --- the globe ------------------------------------------------------------------
		ImGui::BeginChild("globe", {0.0f, 0.0f}, 0, ImGuiWindowFlags_NoScrollbar);
		for (const GlobeLayer layer : GLOBE_LAYERS) {
			if (layer != GLOBE_LAYERS.front()) ImGui::SameLine(0.0f, gap);
			const bool shows = panel.Globe != nullptr && panel.Globe->Shows(layer);
			ImGui::BeginDisabled(!shows);
			if (BarChip(
					Describe(layer),
					panel.Layer == layer,
					shows						  ? ""
					: layer == GlobeLayer::Plates ? "Only a bake knows them. Press Preview"
												  : "Only a map has it"
				))
				panel.Layer = layer;
			ImGui::EndDisabled();
		}
		const float line = ImGui::GetTextLineHeightWithSpacing();
		const ImVec2 left = ImGui::GetContentRegionAvail();
		const float side = std::floor(std::min(left.x, left.y - line * 2.0f));
		if (side > 8.0f) {
			// In steps, so that a panel dragged wider does not make a new texture each frame.
			const uint32_t wanted = std::min((uint32_t(side) + 63u) / 64u * 64u, WIDEST_GLOBE);
			if (panel.Paint(wanted) && Renderer.Backend().Device != nullptr) {
				ENGINE_PROFILE_CAT("planet globe", engine::core::ProfileCategory::Interface);
				engine::assets::TextureData shape;
				shape.Width = shape.Height = wanted;
				// The interface writes what it samples, so a decoded texture would come out too dark.
				shape.Format = engine::assets::TextureFormat::RGBA8_LINEAR;
				if (Renderer.RefillTexture(Name(GLOBE_TEXTURE), shape, panel.Pixels))
					panel.PictureHandle = Renderer.TextureHandle(Name(GLOBE_TEXTURE));
			}
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((left.x - side) * 0.5f));
			const ImVec2 corner = ImGui::GetCursorScreenPos();
			std::string place;
			if (panel.Globe != nullptr) {
				panel.ShowPicture(side);
				const ImVec2 mouse = ImGui::GetIO().MousePos;
				if (ImGui::IsItemHovered())
					if (const auto under = GlobePlaceAt(
							panel.View(), (mouse.x - corner.x) / side, (mouse.y - corner.y) / side
						))
						place = DescribePlace(*panel.Globe, *under);
			} else {
				ImGui::Dummy({side, side});
			}
			ImGui::TextUnformatted(
				!place.empty()			 ? place.c_str()
				: panel.Globe != nullptr ? panel.Shown.c_str()
										 : "looking"
			);
			ImGui::TextDisabled("%s", panel.Globe != nullptr ? "Drag to turn, wheel to come nearer" : "");
		}
		ImGui::EndChild();
		ImGui::End();
	}
}
