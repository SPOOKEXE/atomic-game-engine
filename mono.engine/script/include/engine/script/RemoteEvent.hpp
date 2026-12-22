#pragma once

// RemoteEvent calls between an authority and its clients, over replication's
// opaque user lane. This module owns the queues, the envelope and who may name
// what; a host only carries the bytes.
//
// One path for every host and both languages:
//
//     FireServer -> outbox -> host sends -> AcceptRemoteEvent -> Heartbeat fires OnServerEvent
//     FireClient -> outbox -> host sends -> AcceptRemoteEvent -> Heartbeat fires OnClientEvent
//
// A RemoteFunction travels the same queues as a question and, later, its answer:
//
//     InvokeServer -> question -> Heartbeat calls OnServerInvoke -> AnswerRemoteFunction
//     -> answer -> Heartbeat of the asking end resumes the caller
//
// The asking end keeps each question until its answer, so an answer nobody
// asked for, or one from another peer than the one asked, is dropped.
//
// A combined host has no link, so its Heartbeat moves its own outboxes across.
//
// @tier L9 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {

	class ScriptCall;
	struct HostRole;

	// Most argument bytes in one client request. An authority accepts these from
	// peers it does not trust.
	inline constexpr size_t REMOTE_EVENT_MAXIMUM_REQUEST_BYTES = 4096;
	// Most argument bytes in one authority push.
	inline constexpr size_t REMOTE_EVENT_MAXIMUM_PUSH_BYTES = CODEC_MAX_BYTES;
	// Most calls one queue keeps. Past it the oldest is dropped with a warning.
	inline constexpr size_t REMOTE_EVENT_MAXIMUM_WAITING = 4096;
	// Most calls from one client an authority keeps for events nothing listens to.
	inline constexpr size_t REMOTE_EVENT_MAXIMUM_WAITING_PER_SENDER = 256;

	// Most questions one end may have open at once.
	inline constexpr size_t REMOTE_FUNCTION_MAXIMUM_OPEN = 1024;

	// What one call is. Explicit values: they are part of the envelope.
	enum class RemoteCallKind : uint8_t {
		// A RemoteEvent fired.
		Fire = 0,
		// A RemoteFunction invoked, awaiting an answer.
		Ask = 1,
		// What the callback returned.
		Answer = 2,
		// Why there is no answer, as one string.
		Failure = 3,
	};

	// One call ready to hand to a runtime's listeners.
	struct RemoteEventArrival {
		// Fires a signal, calls a callback or resumes a caller.
		RemoteCallKind Kind = RemoteCallKind::Fire;
		// Names the question, for `Ask`, `Answer` and `Failure`.
		uint64_t Question = 0;
		// The event or function it was sent through.
		ecs::Entity Event = ecs::NULL_ENTITY;
		// The calling player for `OnServerEvent`. Null on the client signal.
		ecs::Entity Sender = ecs::NULL_ENTITY;
		// Which way it went: true calls `OnServerEvent` or `OnServerInvoke`.
		bool ToServer = false;
		// The arguments after the player, always a `ValueTag::Array`.
		ScriptValue Arguments = {};
	};

	// Registers the world's transient call queues.
	void RegisterRemoteEventComponents();

	// `remote:FireServer(...)`, client only.
	void FireServerMethod(ScriptCall &call);
	// `remote:FireClient(player, ...)`, server only.
	void FireClientMethod(ScriptCall &call);
	// `remote:FireAllClients(...)`, server only.
	void FireAllClientsMethod(ScriptCall &call);

	// `remote:InvokeServer(...)`, client only. Suspends the caller.
	void InvokeServerMethod(ScriptCall &call);
	// `remote:InvokeClient(player, ...)`, server only. Suspends the caller.
	void InvokeClientMethod(ScriptCall &call);

	// Sends what a callback answered back to whoever asked.
	//
	// @param store The answering end's world.
	// @param question The `Ask` this answers.
	// @param answered Whether the callback returned rather than failed.
	// @param values A `ValueTag::Array`: the results, or one string saying why.
	void AnswerRemoteFunction(
		ecs::Store &store, const RemoteEventArrival &question, bool answered, ScriptValue &values
	);

	// Lets go of a question whose caller is gone. Its answer is then dropped.
	void ForgetRemoteQuestion(ecs::Store &store, uint64_t question);

	// Frames one call as a user-lane message.
	//
	// @param event The event both ends name by the same handle.
	// @param toServer Whether a client sends it, which also picks the byte limit.
	// @param arguments A `ValueTag::Array`. Its maps come back sorted.
	// @param out Receives the message. Empty on refusal.
	// @return Whether the arguments fit and every value may cross.
	bool
	EncodeRemoteEvent(ecs::Entity event, bool toServer, ScriptValue &arguments, std::vector<std::byte> &out);

	// Sends a client's waiting requests in order.
	//
	// @param store The client's world.
	// @param send Carries one envelope. `false` keeps it and the rest for later.
	void SubmitRemoteEvents(ecs::Store &store, const std::function<bool(std::span<const std::byte>)> &send);

	// Sends one player's waiting pushes in order.
	//
	// @param store The authority's world.
	// @param player The admitted player behind the link.
	// @param send Carries one envelope. `false` keeps it and the rest for later.
	void DeliverRemoteEvents(
		ecs::Store &store, ecs::Entity player, const std::function<bool(std::span<const std::byte>)> &send
	);

	// Queues one arrived envelope for the next Heartbeat.
	//
	// @param store The receiving world.
	// @param message The complete user-lane message.
	// @param sender The admitted player it came from, which the host takes from its
	//               link and never from the message. Null on a client.
	// @return `false` when the message is no RemoteEvent envelope for this host.
	bool AcceptRemoteEvent(
		ecs::Store &store, std::span<const std::byte> message, ecs::Entity sender = ecs::NULL_ENTITY
	);

	// Takes the calls a runtime should fire now, in arrival order.
	//
	// A call waits here while its event has not arrived or nothing is connected
	// to it, so a push sent before the client's scripts ran is not lost.
	//
	// @param store The world.
	// @param role The host's role. A combined host also receives its own outboxes.
	// @param connected Whether an event's `OnServerEvent` (true) or `OnClientEvent`
	//                  (false) has a listener, or a function's callback is set.
	// @return Calls whose arguments are decoded and whose instances are live or nil.
	std::vector<RemoteEventArrival> TakeRemoteEvents(
		ecs::Store &store, const HostRole &role, const std::function<bool(ecs::Entity, bool)> &connected
	);
}
