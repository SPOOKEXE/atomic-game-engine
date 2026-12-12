#pragma once

// What a host and a client do about a teleport, written once for every program
// that plays either part.
//
// The server host answers requests and reports progress; the client host sends
// the requests, shows the progress and follows the player to the next server.
// Studio plays both parts in one process. Each of them supplies a way to send
// bytes and nothing else: who may go where is decided by the game's
// `TeleportService.TeleportRequested`, and which server to dial is decided by
// the server.
//
// @tier L12 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/game/Play.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/Teleport.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}
namespace engine::script {
	class Runtime;
}

namespace engine::game {

	// --- the server's part -------------------------------------------------

	// Answers one request from the client that owns `player`.
	//
	// Asks the world's `TeleportRequested` handler, and only a `Processed`
	// decision moves anybody. The handler's word is not enough on its own: the
	// teleport still runs every check a script's own call would, and a refusal
	// there turns the answer into `Denied`.
	//
	// @param runtime The world's script runtime, or null when it has none.
	// @param store   The authoritative world.
	// @param player  The player this connection owns. Null when it owns none.
	// @param payload What arrived.
	// @return The reply to send back, or nothing when `payload` is not a
	//         teleport request.
	std::optional<std::vector<std::byte>> AnswerTeleportRequest(
		script::Runtime *runtime, ecs::Store &store, ecs::Entity player, std::span<const std::byte> payload
	);

	// Every teleport step logged since `cursor`, framed for the client each one
	// is about. Moves `cursor` to the log's end.
	std::vector<std::pair<ecs::Entity, std::vector<std::byte>>>
	TeleportNoticeMessages(const ecs::Store &store, uint64_t &cursor);

	// --- the client's part --------------------------------------------------

	// Sends every queued request. Stops at the first one the transport refuses,
	// which stays queued with the rest.
	void
	SubmitTeleportRequests(ecs::Store &store, const std::function<bool(std::span<const std::byte>)> &send);

	// Applies a server's answer or progress report to the client's world.
	//
	// @param runtime The client's script runtime, or null when it has none.
	// @return `false` when `payload` is neither.
	bool
	AcceptTeleportMessage(script::Runtime *runtime, ecs::Store &store, std::span<const std::byte> payload);

	// What a client takes from one server's world to the next, where nothing
	// else of the old world survives.
	struct TeleportLuggage {
		// The `ScreenGui` from `SetTeleportGui`, as an instance document. Empty
		// when none was set.
		std::string Gui;
		// `SetTeleportSetting` values.
		std::map<std::string, script::ScriptValue> Settings;
	};

	// Reads the luggage out of the world being left.
	TeleportLuggage PackTeleportLuggage(ecs::Store &leaving);

	// Puts luggage down in the world arrived at. The gui is rebuilt with no
	// parent, as a viewer-local instance: the arriving script shows it through
	// `GetArrivingTeleportGui`, and the server never hears of it.
	void UnpackTeleportLuggage(ecs::Store &arriving, const TeleportLuggage &luggage);

	// A server a client can dial.
	struct PlayRoute {
		// Address and port, as the client's dial command takes them.
		std::string Address;
		// Hex of the key the server must prove, or empty for any.
		std::string ServerKey;
	};

	// A client's way to the server its player was sent to, and back again if
	// that server does not take it.
	//
	// It dials nothing. The host asks `Next` once per poll and dials what it
	// returns, sends `Admission` once the new server has admitted the
	// connection, and reports what happened. One teleport at a time: a handoff
	// that arrives during another is the older server's mistake and is ignored.
	//
	// @threadsafety None. It belongs to the thread that polls the connection.
	class TeleportFollow {
	  public:
		// How long the old world keeps running after the handoff arrives, so its
		// scripts can act on `TeleportState.InProgress`.
		static constexpr double LEAVING_SECONDS = 0.1;
		// How long the destination has to admit the player. Covers a handshake
		// and an answer, and stays inside the time the destination holds them.
		static constexpr double CLAIM_SECONDS = 20.0;

		// Takes a handoff.
		//
		// @param destination Where `handoff` points, resolved by the host.
		// @param back        The server being left, to rejoin on failure.
		void Offer(const TeleportHandoff &handoff, PlayRoute destination, PlayRoute back, double nowSeconds);

		// The server to dial now, if any. Returned once. A dial that fails is
		// reported with `Fail`, and the next call returns the way back.
		std::optional<PlayRoute> Next(double nowSeconds);

		// The current step did not work: the dial failed, the claim was refused
		// or the connection was lost. Does nothing when no step is running.
		void Fail(std::string_view why);

		// The first message for a server that has admitted the connection: the
		// claim when following, otherwise an ordinary fresh admission.
		std::vector<std::byte> Admission() const;

		// The server gave this client its player.
		void Admitted();

		// Forgets the teleport. For a person who connects or leaves by hand.
		void Cancel();

		// Whether a teleport is between its handoff and its `Admitted`. The host
		// leaves a lost connection to `Fail` while it is.
		bool Active() const {
			return Step != Phase::Idle;
		}

		// Why the last teleport failed, once the client is back where it came
		// from. The host logs it in the rejoined world, where `TeleportInitFailed`
		// and `Player.OnTeleport` then report it.
		std::optional<script::TeleportNotice> TakeFailure();

	  private:
		enum class Phase : uint8_t {
			Idle,
			// The handoff arrived and the old world is still running.
			Leaving,
			// The destination has been dialled and has not given us the player.
			Claiming,
			// The server left has been dialled again.
			Returning,
		};

		Phase Step = Phase::Idle;
		std::string Place;
		std::string Token;
		PlayRoute Destination;
		PlayRoute Back;
		// When `Leaving` ends, or when `Claiming` gives up.
		double Until = 0.0;
		// Set by `Fail` while claiming; `Next` then turns back.
		std::string FailedWith;
		std::optional<script::TeleportNotice> Failure;
	};
}
