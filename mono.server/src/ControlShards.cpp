// What an operator can ask and order about a world that is split over several shards.

#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/world/CellMover.hpp>

#include <cmath>
#include <nlohmann/json.hpp>
#include <optional>
#include <server/Server.hpp>

namespace server {

	using engine::control::Tool;
	using engine::world::CellUnit;
	using nlohmann::json;

	namespace {
		json CellJson(const CellUnit &unit) {
			return json::array({unit.X, unit.Y, unit.Z});
		}

		// Three whole numbers that name a cell of the grid.
		std::optional<CellUnit> CellOf(const json &value) {
			if (!value.is_array() || value.size() != 3) return std::nullopt;
			int32_t axes[3] = {};
			for (size_t at = 0; at < 3; at++) {
				if (!value[at].is_number_integer()) return std::nullopt;
				const auto number = value[at].get<int64_t>();
				if (number < INT32_MIN || number > INT32_MAX) return std::nullopt;
				axes[at] = static_cast<int32_t>(number);
			}
			const CellUnit unit{axes[0], axes[1], axes[2]};
			return engine::world::IsValid(unit) ? std::optional(unit) : std::nullopt;
		}
	}

	void Server::RegisterShardTools(engine::control::HookRegistration &registration) {
		Server *host = this;

		registration.Add(
			Tool{
				"shard_status",
				"The world --split-world cut into shards: which host runs each one and under which grant, "
				"what has crossed between them, and the cells that move. With --shard-budget also what each "
				"shard and the cells at its border cost. Empty when no world is split.",
				[] { return json{{"type", "object"}}; },
				[host](const json &, std::string &) {
					json answer{{"split", host->Split.has_value()}};
					if (!host->Split || host->IsHost()) return answer;
					const engine::core::Name world = host->Split->World();
					const engine::world::Driver &driver = *host->Hosts();
					json shards = json::array();
					for (const auto &place : driver.Shards())
						shards.push_back(
							json{
								{"world", place.World.Text()},
								{"host", place.Host.Text()},
								{"grant", place.Run}
							}
						);
					answer["world"] = world.Text();
					answer["shards"] = std::move(shards);
					if (const auto *log = driver.TransfersOf(world))
						answer["log"] = json{
							{"transfers", log->Sequence()}, {"kept", log->Entries()}, {"bytes", log->Bytes()}
						};
					json costs = json::array();
					for (const auto &load : driver.LoadsOf(world)) {
						json cells = json::array();
						for (const auto &cell : load.Cells)
							cells.push_back(
								json{
									{"cell", CellJson(cell.Unit)},
									{"milliseconds", cell.Milliseconds},
									{"players", cell.Players},
									{"resting", cell.Resting},
								}
							);
						costs.push_back(
							json{
								{"world", load.World}, {"milliseconds", load.Milliseconds}, {"border", cells}
							}
						);
					}
					if (!costs.empty()) answer["costs"] = std::move(costs);
					const auto *moves = driver.MovesOf(world);
					if (moves == nullptr) return answer;
					json waiting = json::array(), done = json::array();
					for (const auto &order : moves->Orders())
						waiting.push_back(
							json{{"order", order.Number}, {"cell", CellJson(order.Unit)}, {"to", order.To}}
						);
					for (const auto &outcome : moves->Outcomes())
						done.push_back(
							json{
								{"order", outcome.Asked.Number},
								{"cell", CellJson(outcome.Asked.Unit)},
								{"from", outcome.From},
								{"to", outcome.Asked.To},
								{"moved", outcome.Moved},
								{"reason", outcome.Reason},
								{"bytes", outcome.Bytes},
								{"closedTicks", outcome.ClosedTicks},
							}
						);
					answer["waiting"] = std::move(waiting);
					answer["done"] = std::move(done);
					if (const auto now = moves->Current())
						answer["moving"] = json{
							{"order", now->first.Number},
							{"cell", CellJson(now->first.Unit)},
							{"to", now->first.To},
							{"step", engine::world::Describe(now->second)},
						};
					return answer;
				},
			}
		);

		registration.Add(
			Tool{
				"shard_move_cell",
				"Gives one cell of a split world to another shard, while the game runs. It goes once all "
				"that is in it rests, so nobody may be near it, and is out of the world for some ticks. "
				"With busy it does not wait: the players in it are handed over first. "
				"The answer is the number of the order. Ask shard_status what became of it.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 json{
							 {"cell",
							  json{
								  {"type", "array"},
								  {"items", json{{"type", "integer"}}},
								  {"minItems", 3},
								  {"maxItems", 3},
								  {"description", "The cell's place in the grid: its corner over CellSize"}
							  }},
							 {"shard",
							  json{
								  {"type", "integer"}, {"minimum", 0}, {"description", "0 is the home shard"}
							  }},
							 {"busy",
							  json{{"type", "boolean"}, {"description", "Whether players may be in it"}}},
						 }},
						{"required", json::array({"cell", "shard"})},
					};
				},
				[host](const json &arguments, std::string &failure) -> json {
					if (!host->Split || host->IsHost()) {
						failure = "no world of this server is split. Start it with --split-world.";
						return nullptr;
					}
					const auto unit =
						arguments.contains("cell") ? CellOf(arguments["cell"]) : std::optional<CellUnit>{};
					if (!unit) {
						failure = "cell must be three whole numbers inside the grid.";
						return nullptr;
					}
					if (!arguments.contains("shard") || !arguments["shard"].is_number_unsigned() ||
						arguments["shard"].get<uint64_t>() >= host->Split->ShardCount()) {
						failure =
							"shard must be a number below " + std::to_string(host->Split->ShardCount()) + ".";
						return nullptr;
					}
					if (arguments.contains("busy") && !arguments["busy"].is_boolean()) {
						failure = "busy must be true or false.";
						return nullptr;
					}
					const auto order = host->Hosts()->MoveCell(
						host->Split->World(),
						*unit,
						arguments["shard"].get<uint32_t>(),
						failure,
						arguments.value("busy", false)
					);
					if (!order) return nullptr;
					return json{{"order", *order}};
				},
			}
		);
	}
}
