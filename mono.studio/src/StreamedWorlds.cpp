#include "StreamedWorlds.hpp"

#include "StreamingCells.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <studio/Commands.hpp>

namespace studio {

	bool FinishCellBake(
		engine::ecs::Store &store,
		engine::game::CellBaker &baker,
		const std::filesystem::path &baked,
		std::string_view world,
		std::string &error
	) {
		return baker.Complete(store, error) &&
			   engine::game::WriteBakedCells(baked, world, baker.Report(), error) &&
			   baker.Finish(store, error);
	}

	WorldBake::WorldBake() = default;
	WorldBake::~WorldBake() = default;
	WorldBake::WorldBake(WorldBake &&) noexcept = default;
	WorldBake &WorldBake::operator=(WorldBake &&) noexcept = default;

	WorldBake BeginWorldBake(engine::ecs::Store &store, std::string place, uint64_t history, bool writes) {
		WorldBake bake;
		bake.World = store.Identity();
		bake.History = history;
		bake.Place = std::move(place);
		bake.Writes = writes;
		bake.Baker = std::make_unique<engine::game::CellBaker>(store, bake.Place);
		return bake;
	}

	WorldBakeStep StepWorldBake(
		WorldBake &bake,
		engine::ecs::Store &store,
		uint64_t history,
		const std::filesystem::path &baked,
		double seconds,
		std::string &error
	) {
		if (bake.World != store.Identity() || bake.History != history) {
			error = "the world was edited while it was baked";
			return WorldBakeStep::Failed;
		}
		const double until = engine::core::Clock::Seconds() + seconds;
		while (bake.Baker->Done() < bake.Baker->Total()) {
			if (!bake.Baker->Refusal().empty()) break;
			bake.Baker->Advance(store, 1);
			if (engine::core::Clock::Seconds() >= until && bake.Baker->Done() < bake.Baker->Total())
				return WorldBakeStep::Working;
		}
		const bool whole = bake.Writes ? FinishCellBake(store, *bake.Baker, baked, bake.Place, error)
									   : bake.Baker->Complete(store, error);
		return whole ? WorldBakeStep::Done : WorldBakeStep::Failed;
	}

	bool IsStored(std::string_view name) {
		return !engine::assets::FindInStore(engine::assets::DefaultLocalPaths(), name).empty();
	}

	// Reads each file once. A null is a name no file answers to.
	struct WorldProxyBake::Content {
		template <class Data, class Format>
		static const Data *
		Read(std::map<engine::core::Name, std::unique_ptr<Data>> &held, engine::core::Name name, Format) {
			const auto [found, fresh] = held.try_emplace(name);
			if (!fresh) return found->second.get();
			std::ifstream file(
				engine::assets::FindInStore(engine::assets::DefaultLocalPaths(), name.Text()),
				std::ios::binary
			);
			const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
			engine::core::ByteReader reader(std::as_bytes(std::span(bytes)));
			auto data = std::make_unique<Data>();
			if (!bytes.empty() && Format::Read(reader, *data)) found->second = std::move(data);
			return found->second.get();
		}
		std::map<engine::core::Name, std::unique_ptr<engine::assets::MeshData>> Meshes;
		std::map<engine::core::Name, std::unique_ptr<engine::assets::TextureData>> Textures;
	};

	WorldProxyBake::WorldProxyBake() = default;
	WorldProxyBake::~WorldProxyBake() = default;
	WorldProxyBake::WorldProxyBake(WorldProxyBake &&) noexcept = default;
	WorldProxyBake &WorldProxyBake::operator=(WorldProxyBake &&) noexcept = default;

	WorldProxyBake BeginProxyBake(
		engine::ecs::Store &store,
		std::string_view place,
		uint64_t history,
		const std::filesystem::path &baked,
		bool all
	) {
		WorldProxyBake bake;
		bake.World = store.Identity();
		bake.History = history;
		bake.Source = std::make_unique<WorldProxyBake::Content>();
		WorldProxyBake::Content &content = *bake.Source;
		engine::game::CellProxyOptions options;
		options.All = all;
		bake.Baker = std::make_unique<engine::game::CellProxyBaker>(
			store,
			place,
			engine::game::CellProxySources{
				[&content](engine::core::Name name) {
					return WorldProxyBake::Content::Read(content.Meshes, name, engine::assets::Mesh{});
				},
				[&content](engine::core::Name name) {
					return WorldProxyBake::Content::Read(content.Textures, name, engine::assets::Texture{});
				},
				[baked](std::string_view name) {
					std::error_code code;
					return std::filesystem::is_regular_file(baked / name, code) || IsStored(name);
				}
			},
			options
		);
		return bake;
	}

	WorldBakeStep StepProxyBake(
		WorldProxyBake &bake,
		engine::ecs::Store &store,
		uint64_t history,
		const std::filesystem::path &baked,
		double seconds,
		std::string &error
	) {
		if (bake.World != store.Identity() || bake.History != history) {
			error = "the world was edited while its proxies were baked";
			return WorldBakeStep::Failed;
		}
		// As many as there are cores to make them on.
		constexpr size_t AT_ONCE = 16;
		const double until = engine::core::Clock::Seconds() + seconds;
		while (bake.Baker->Done() < bake.Baker->Total()) {
			bake.Baker->Advance(AT_ONCE);
			if (engine::core::Clock::Seconds() >= until && bake.Baker->Done() < bake.Baker->Total())
				return WorldBakeStep::Working;
		}
		return engine::game::WriteBakedProxies(baked, bake.Baker->Report(), error) ? WorldBakeStep::Done
																				   : WorldBakeStep::Failed;
	}

	bool FinishProxyBake(
		WorldProxyBake &bake,
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		std::string &error
	) {
		constexpr const char *DESCRIPTION = "Bake cell proxies";
		const engine::game::CellProxyEdits edits{
			[&](engine::ecs::Entity made) { commands.RecordCreate(store, world, made, DESCRIPTION); },
			[&](engine::ecs::Entity doomed) {
				commands.RecordDestroy(store, world, doomed, DESCRIPTION);
				(void)store.DestroyAuthored(doomed);
			},
			[&](engine::ecs::Entity row, engine::core::Name property, engine::ecs::Entity target) {
				(void)PointRecorded(store, world, row, property.Text(), target, DESCRIPTION, commands);
			}
		};
		return bake.Baker->Finish(store, edits, error);
	}

	bool BakeStreamedWorlds(
		engine::world::Universe &universe,
		const std::filesystem::path &baked,
		size_t &cells,
		std::string &error
	) {
		cells = 0;
		for (const engine::world::WorldId id : universe.Worlds()) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool written = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				if (!engine::scene::StreamingSettingsOf(store).Enabled) return;
				(void)engine::scene::DeclareCells(store);
				engine::game::CellBaker baker(store, name);
				baker.Advance(store, baker.Total());
				written = FinishCellBake(store, baker, baked, name, error);
				if (written) cells += baker.Report().Cells.size();
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				written = false;
			}
			if (written) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}

	FetchedCells::FetchedCells() = default;
	FetchedCells::~FetchedCells() = default;
	FetchedCells::FetchedCells(FetchedCells &&) noexcept = default;
	FetchedCells &FetchedCells::operator=(FetchedCells &&) noexcept = default;

	std::vector<std::string>
	MissingCellBundles(engine::world::Universe &universe, std::span<const engine::world::WorldId> worlds) {
		std::vector<std::string> names;
		for (const engine::world::WorldId id : worlds) {
			if (universe.IsRemote(id)) continue;
			(void)universe.Enter(id, [&](engine::ecs::Store &store) {
				if (store.Resource<engine::game::CellPartition>() == nullptr) return;
				store.Each<const engine::scene::StreamingCellDeclaration>(
					[&](engine::ecs::Entity, const engine::scene::StreamingCellDeclaration &cell) {
						if (cell.IsBaked()) names.emplace_back(cell.Bundle.Text());
					}
				);
			});
		}
		std::ranges::sort(names);
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	bool FetchCellBundles(
		std::span<const std::string> names,
		const ContentSources &content,
		const std::function<bool(float)> &progress,
		FetchedCells &out
	) {
		using engine::game::CellFetch;
		// Requests on their way at once.
		constexpr size_t WINDOW = 64;
		out = {};
		size_t settled = 0;
		const auto tell = [&] {
			return progress(
				names.empty() ? 1.0f : static_cast<float>(settled) / static_cast<float>(names.size())
			);
		};
		if (!tell()) return false;
		const auto settings = content.ToSettings();
		if (names.empty() || !settings.IsValid()) return true;
		out.Client = engine::delivery::MakeAssetClient(settings);
		engine::game::CellPatience patience;
		while (!out.Client->Ready()) {
			if (!tell()) return false;
			if (!patience.Wait(out.Client->Pump() != 0)) return true;
		}
		const engine::game::CellSource source = engine::game::CellSourceOf(*out.Client);
		std::vector<std::pair<size_t, uint64_t>> flying;
		size_t next = 0;
		while (settled < names.size()) {
			for (; next < names.size() && flying.size() < WINDOW; next++) {
				if (source.Knows(names[next]))
					flying.emplace_back(next, source.Request(names[next]));
				else
					settled++;
			}
			std::erase_if(flying, [&](const std::pair<size_t, uint64_t> &fetch) {
				const CellFetch state = source.StateOf(fetch.second);
				if (state == CellFetch::Pending) return false;
				auto bytes = source.Take(fetch.second);
				if (state == CellFetch::Ready && bytes)
					out.Bundles.emplace(names[fetch.first], std::move(*bytes));
				settled++;
				return true;
			});
			const bool wanted = tell();
			if (settled < names.size() && (!wanted || !patience.Wait(out.Client->Pump() != 0))) {
				for (const auto &fetch : flying)
					source.Cancel(fetch.second);
				// A silent source leaves the rest out; a caller who gave up is told.
				return wanted;
			}
			if (!wanted) return false;
		}
		return true;
	}

	namespace {
		// `source` with the bundles in `shelf` in front of it, each handed out once.
		engine::game::CellSource
		ShelfBefore(engine::game::CellSource source, FetchedCells &shelf, std::vector<std::string> &asked) {
			using engine::game::CellFetch;
			// No client counts this far.
			constexpr uint64_t SHELF = uint64_t{1} << 63;
			return {
				.Knows = [&shelf, knows = std::move(source.Knows)](
							 std::string_view name
						 ) { return shelf.Bundles.contains(name) || knows(name); },
				.Request =
					[&shelf, &asked, request = std::move(source.Request)](std::string_view name) {
						if (!shelf.Bundles.contains(name)) return request(name);
						asked.emplace_back(name);
						return SHELF | (asked.size() - 1);
					},
				.StateOf = [state = std::move(source.StateOf)](
							   uint64_t id
						   ) { return (id & SHELF) != 0 ? CellFetch::Ready : state(id); },
				.Take = [&shelf, &asked, take = std::move(source.Take)](uint64_t id)
					-> std::optional<std::vector<std::byte>> {
					if ((id & SHELF) == 0) return take(id);
					auto node = shelf.Bundles.extract(asked[id & ~SHELF]);
					if (node.empty()) return std::nullopt;
					return std::move(node.mapped());
				},
				.Cancel =
					[cancel = std::move(source.Cancel)](uint64_t id) {
						if ((id & SHELF) == 0) cancel(id);
					},
			};
		}

		// `FillStreamedWorld` over a client several worlds may share, made when
		// the first one needs it.
		bool FillWorldCells(
			engine::ecs::Store &store,
			std::string_view place,
			const ContentSources &content,
			std::unique_ptr<engine::delivery::AssetClient> &client,
			const std::function<bool(float)> &progress,
			std::string &error,
			FetchedCells *fetched = nullptr
		) {
			namespace game = engine::game;
			if (store.Resource<game::CellPartition>() == nullptr) return true;
			if (const auto settings = content.ToSettings(); client == nullptr && settings.IsValid())
				client = engine::delivery::MakeAssetClient(settings);

			size_t total = 0;
			store.Each<const engine::scene::StreamingCellDeclaration>(
				[&](engine::ecs::Entity, const engine::scene::StreamingCellDeclaration &cell) {
					total += cell.IsBaked() ? 1 : 0;
				}
			);
			size_t taken = 0;
			bool wanted = true;
			const auto tell = [&] {
				if (progress && wanted)
					wanted =
						progress(total == 0 ? 1.0f : static_cast<float>(taken) / static_cast<float>(total));
				return wanted;
			};
			game::CellPatience patience;
			const auto pump = [&] { return tell() && patience.Wait(client->Pump() != 0); };
			// Which bundles there are is known only from a catalogue.
			while (client != nullptr && !client->Ready() && pump()) {}
			const bool ready = client != nullptr && client->Ready();
			game::CellSource source = ready ? game::CellSourceOf(*client) : game::CellSource{};
			std::vector<std::string> asked;
			if (ready && fetched != nullptr) source = ShelfBefore(std::move(source), *fetched, asked);
			if (ready)
				source.Take = [&, take = std::move(source.Take)](uint64_t request) {
					auto bytes = take(request);
					taken += bytes ? 1 : 0;
					(void)tell();
					return bytes;
				};
			game::CellOpenReport report;
			const bool whole =
				game::OpenStreamedWorld(store, place, ready ? &source : nullptr, pump, false, report, error);
			if (!whole && !wanted) error = "cancelled";
			return whole;
		}
	}

	bool FillStreamedWorld(
		engine::ecs::Store &store,
		std::string_view place,
		const ContentSources &content,
		const std::function<bool(float)> &progress,
		std::string &error
	) {
		std::unique_ptr<engine::delivery::AssetClient> client;
		return FillWorldCells(store, place, content, client, progress, error);
	}

	bool RestoreStreamedWorlds(
		engine::world::Universe &universe,
		std::span<const engine::world::WorldId> worlds,
		const ContentSources &content,
		std::string &error,
		FetchedCells *fetched
	) {
		std::unique_ptr<engine::delivery::AssetClient> client;
		if (fetched != nullptr) client = std::move(fetched->Client);
		for (const engine::world::WorldId id : worlds) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			bool whole = true;
			const auto entered = universe.Enter(id, [&](engine::ecs::Store &store) {
				whole = FillWorldCells(store, name, content, client, {}, error, fetched);
			});
			if (entered != engine::world::WorldStatus::Ok) {
				error = "the world is busy";
				whole = false;
			}
			if (whole) continue;
			error = "world '" + name + "': " + error;
			return false;
		}
		return true;
	}

	std::pair<size_t, size_t> CellBundlesIn(const AssetGrounding &grounding) {
		std::pair<size_t, size_t> cells;
		for (const GroundedAssetRequest &request : grounding.Requests)
			if (std::string_view(request.Entry.Name).ends_with(".acell")) {
				cells.first++;
				cells.second += request.Complete ? 1 : 0;
			}
		return cells;
	}
}
