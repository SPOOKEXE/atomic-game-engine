#pragma once

// What a program's connection is doing, and the network it simulates, as two
// control tools.
//
// `network_inspect` reads the same `replication::LinkHistory` the panels draw.
// `network_conditions` reads and changes the simulated network, and is refused
// in a build without test hooks, as `--net-profile` is.
//
// The host owns everything and hands over functions, so the client, the server
// and Studio answer in one shape whatever they hold a connection in.
//
// @tier L13 · shared

#include <engine/control/Surface.hpp>
#include <engine/core/Hooks.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Listener.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::control {

	// What a host lets these tools reach. Called on the thread that pumps the
	// surface.
	struct NetworkToolHost {
		// The record of this program's connections, or null while it has none.
		std::function<const replication::LinkHistory *()> History;

		// Each client of a server. Empty for a program that is not one.
		std::function<std::vector<replication::Listener::ClientLink>()> Clients;

		// The simulated network in force.
		std::function<const net::NetworkSetup &()> Network;

		// Changes it, on the open connections and those opened later.
		std::function<void(const net::NetworkProfile &)> Change;

		// Loses everything both ways for this long.
		std::function<void(double)> Interrupt;
	};

	namespace network_detail {
		using nlohmann::json;

		// The longest window the history holds, in seconds.
		inline constexpr double MAXIMUM_WINDOW =
			replication::LinkHistory::INTERVAL_SECONDS *
			static_cast<double>(replication::LinkHistory::MAXIMUM_SAMPLES);

		// The most clients one answer names.
		inline constexpr size_t MAXIMUM_CLIENTS = 256;

		inline json Conditions(const net::DirectionConditions &conditions) {
			json fields = json::object();
			for (const net::ConditionField &field : net::ConditionFields())
				fields[std::string(field.Key)] = field.Read(conditions);
			return fields;
		}

		inline json Profile(const net::NetworkSetup &network) {
			return {
				{"profile", network.Profile.Name},
				{"active", network.Profile.Active()},
				{"seed", network.Seed},
				{"up", Conditions(network.Profile.Up)},
				{"down", Conditions(network.Profile.Down)},
			};
		}

		inline json Traffic(const replication::TrafficBreakdown &traffic) {
			json kinds = json::object();
			for (size_t kind = 0; kind < replication::MESSAGE_KINDS; kind++) {
				if (traffic.Messages[kind] == 0) continue;
				kinds[replication::Describe(static_cast<replication::MessageKind>(kind))] = {
					{"messages", traffic.Messages[kind]}, {"bytes", traffic.Bytes[kind]}
				};
			}
			if (traffic.UnknownMessages != 0)
				kinds["unknown"] = {{"messages", traffic.UnknownMessages}, {"bytes", traffic.UnknownBytes}};
			const auto channel = [&](net::ChannelKind which) {
				const replication::ChannelTraffic on = replication::TrafficOn(traffic, which);
				return json{{"messages", on.Messages}, {"bytes", on.Bytes}};
			};
			return {
				{"bytes", traffic.TotalBytes()},
				{"kinds", std::move(kinds)},
				{"channels",
				 {{"reliable", channel(net::ChannelKind::Reliable)},
				  {"unreliable", channel(net::ChannelKind::Unreliable)}}},
			};
		}

		inline json Conditioned(const net::LossStatistics &counters) {
			return {
				{"offered", counters.Arrived},
				{"delivered", counters.Delivered},
				{"lost", counters.Dropped},
				{"lost_in_burst", counters.DroppedInBurst},
				{"lost_at_queue", counters.DroppedInQueue},
				{"lost_interrupted", counters.DroppedInterrupted},
				{"duplicated", counters.Duplicated},
				{"reordered", counters.Reordered},
				{"waiting", counters.Waiting},
				{"waiting_bytes", counters.WaitingBytes},
			};
		}

		inline json Link(const net::ConnectionStats &link) {
			return {
				{"bytes_sent", link.BytesSent},
				{"bytes_received", link.BytesReceived},
				{"packets_sent", link.PacketsSent},
				{"packets_received", link.PacketsReceived},
				{"packets_refused", link.PacketsRefused},
				{"packets_stale", link.PacketsStale},
				{"lost_receiving", link.PacketsLost},
				{"lost_sending", link.SendsLost},
				{"sends_over_budget", link.SendsOverBudget},
				{"sends_over_allowance", link.SendsOverAllowance},
				{"round_trip_ms", link.RoundTripMilliseconds},
				{"round_trip_variance_ms", link.RoundTripVarianceMilliseconds},
				{"queue_ms", link.QueueMilliseconds},
				{"send_allowance_bytes", link.SendAllowanceBytes},
			};
		}

		// A sample or a difference of two: the reader says which by the key.
		inline json Sample(const replication::LinkSample &sample) {
			const replication::PredictionTotals &prediction = sample.Prediction;
			return {
				{"seconds", sample.AtSeconds},
				{"ticks", sample.Tick},
				{"link", Link(sample.Link)},
				{"sent", Traffic(sample.Sent)},
				{"received", Traffic(sample.Received)},
				{"simulated",
				 {{"arriving", Conditioned(sample.Arriving)}, {"leaving", Conditioned(sample.Leaving)}}},
				{"replication",
				 {{"rows", sample.Rows},
				  {"rows_behind", sample.RowsBehind},
				  {"incomplete_ticks", sample.Incomplete},
				  {"stale_messages", sample.Stale}}},
				{"prediction",
				 {{"reconciles", prediction.Reconciles},
				  {"corrections", prediction.Corrections},
				  {"snaps", prediction.Snaps},
				  {"distance", prediction.Distance},
				  {"furthest", prediction.Furthest}}},
			};
		}

		// Refuses an argument the schema does not name. The schema is advice to
		// a caller and not a check on it.
		inline bool OnlyKnown(
			const json &arguments, std::initializer_list<std::string_view> known, std::string &failure
		) {
			if (!arguments.is_object()) {
				failure = "validation_failed: arguments must be an object";
				return false;
			}
			for (const auto &[key, value] : arguments.items()) {
				if (std::ranges::find(known, std::string_view(key)) != known.end()) continue;
				failure = "validation_failed: unknown argument: " + key;
				return false;
			}
			return true;
		}

		// A number in `[0, most]`, or nothing when it is absent.
		inline bool Number(
			const json &arguments,
			const char *name,
			double most,
			std::optional<double> &into,
			std::string &failure
		) {
			const auto found = arguments.find(name);
			if (found == arguments.end()) return true;
			if (!found->is_number() || !std::isfinite(found->get<double>()) || found->get<double>() < 0.0 ||
				found->get<double>() > most) {
				failure = "validation_failed: " + std::string(name) + " must be a number from 0 to " +
						  std::to_string(static_cast<int64_t>(most));
				return false;
			}
			into = found->get<double>();
			return true;
		}
	}

	// Reads the connections. `host.Clients` may be empty; the rest may not.
	inline Tool NetworkInspectTool(NetworkToolHost host) {
		using nlohmann::json;
		return Tool{
			"network_inspect",
			"Reads this program's network connections: traffic by message kind and by channel, round trip, "
			"loss, queue, replicated rows, prediction corrections and what the simulated network did. "
			"`recent` is what changed over the last `seconds`, `total` is since the connection opened. "
			"Ten samples a second are kept for a minute; `series` lists them, oldest first. A server adds "
			"one row for each client.",
			[] {
				return json{
					{"type", "object"},
					{"properties",
					 {{"seconds",
					   {{"type", "number"},
						{"minimum", 0},
						{"maximum", network_detail::MAXIMUM_WINDOW},
						{"description", "The window of `recent` and `series`. Default 5."}}},
					  {"series",
					   {{"type", "boolean"}, {"description", "List the samples. Default false."}}}}},
					{"additionalProperties", false}
				};
			},
			[host](const json &arguments, std::string &failure) -> json {
				if (!network_detail::OnlyKnown(arguments, {"seconds", "series"}, failure)) return nullptr;
				std::optional<double> asked;
				if (!network_detail::Number(
						arguments, "seconds", network_detail::MAXIMUM_WINDOW, asked, failure
					))
					return nullptr;
				bool series = false;
				if (const auto found = arguments.find("series"); found != arguments.end()) {
					if (!found->is_boolean()) {
						failure = "validation_failed: series must be true or false";
						return nullptr;
					}
					series = found->get<bool>();
				}
				const double seconds = asked.value_or(5.0);

				const replication::LinkHistory *history = host.History();
				json result{
					{"connected", history != nullptr && history->Size() > 0},
					{"network", network_detail::Profile(host.Network())},
				};
				if (history != nullptr && history->Size() > 0) {
					result["total"] = network_detail::Sample(history->Ago(0));
					result["recent"] = network_detail::Sample(history->Over(seconds));
					if (series) {
						json rows = json::array();
						const double newest = history->Ago(0).AtSeconds;
						size_t from = history->Size() - 1;
						while (from > 0 && newest - history->Ago(from).AtSeconds > seconds)
							from--;
						for (size_t ago = from + 1; ago-- > 0;) {
							const replication::LinkSample &sample = history->Ago(ago);
							rows.push_back(
								{{"seconds_ago", newest - sample.AtSeconds},
								 {"bytes_sent", sample.Link.BytesSent},
								 {"bytes_received", sample.Link.BytesReceived},
								 {"round_trip_ms", sample.Link.RoundTripMilliseconds},
								 {"queue_ms", sample.Link.QueueMilliseconds},
								 {"lost_receiving", sample.Link.PacketsLost},
								 {"lost_sending", sample.Link.SendsLost},
								 {"rows", sample.Rows},
								 {"corrections", sample.Prediction.Corrections}}
							);
						}
						result["series"] = std::move(rows);
					}
				}
				if (host.Clients) {
					json clients = json::array();
					const auto links = host.Clients();
					for (const auto &client : links) {
						if (clients.size() == network_detail::MAXIMUM_CLIENTS) break;
						clients.push_back(
							{{"slot", client.Client.Index},
							 {"generation", client.Client.Generation},
							 {"link", network_detail::Link(client.Link)},
							 {"sent", network_detail::Traffic(client.Sent)},
							 {"received", network_detail::Traffic(client.Received)}}
						);
					}
					result["client_count"] = links.size();
					result["clients"] = std::move(clients);
				}
				return result;
			}
		};
	}

	// Reads and changes the simulated network.
	//
	// @param host    What to read and change. `History` and `Clients` are unused.
	// @param allowed Whether this program may change it.
	inline Tool NetworkConditionsTool(NetworkToolHost host, bool allowed) {
		using nlohmann::json;
		return Tool{
			"network_conditions",
			"Reads or changes the network this program simulates. `profile` is a name, optionally with "
			"changes after commas: `mobile` or `mobile,latency-ms=120,down.loss-percent=5`; `off` ends it. "
			"It applies at once to open connections. `interrupt_seconds` loses everything both ways for "
			"that long. With no argument it only answers what is in force and which names are known. Up "
			"is client to server. A shipping build refuses a change.",
			[] {
				return json{
					{"type", "object"},
					{"properties",
					 {{"profile", {{"type", "string"}, {"minLength", 1}, {"maxLength", 1024}}},
					  {"interrupt_seconds", {{"type", "number"}, {"minimum", 0}, {"maximum", 600}}}}},
					{"additionalProperties", false}
				};
			},
			[host, allowed](const json &arguments, std::string &failure) -> json {
				if (!network_detail::OnlyKnown(arguments, {"profile", "interrupt_seconds"}, failure))
					return nullptr;
				std::optional<double> interrupt;
				if (!network_detail::Number(arguments, "interrupt_seconds", 600.0, interrupt, failure))
					return nullptr;
				const auto spec = arguments.find("profile");
				if ((spec != arguments.end() || interrupt) && !allowed) {
					failure = "unavailable: this build has no test hooks and cannot simulate a network";
					return nullptr;
				}
				if (spec != arguments.end()) {
					if (!spec->is_string()) {
						failure = "validation_failed: profile must be text";
						return nullptr;
					}
					std::string error;
					const std::optional<net::NetworkProfile> profile = net::ParseProfileSpec(
						spec->get_ref<const std::string &>(), host.Network().Extra, error
					);
					if (!profile) {
						failure = "validation_failed: " + error;
						return nullptr;
					}
					host.Change(*profile);
				}
				if (interrupt) host.Interrupt(*interrupt);

				json known = json::array();
				for (const net::NetworkProfile &profile : host.Network().Extra)
					known.push_back(profile.Name);
				for (const net::NetworkProfile &profile : net::PresetProfiles())
					known.push_back(profile.Name);
				json result = network_detail::Profile(host.Network());
				result["allowed"] = allowed;
				result["known"] = std::move(known);
				return result;
			}
		};
	}

	// Adds both. The developer tools pass `true` for `allowed`.
	inline void
	AddNetworkTools(Surface &surface, const NetworkToolHost &host, bool allowed = core::TEST_HOOKS_COMPILED) {
		surface.Add(NetworkInspectTool(host));
		surface.Add(NetworkConditionsTool(host, allowed));
	}
}
