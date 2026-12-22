#pragma once

// Read-only replication exchange observations.
//
// Records carry only copied exchange metadata. Wire payloads and store rows
// stay behind their existing authority and permission boundaries.
//
// @tier L12 · shared

#include <engine/core/HookRing.hpp>
#include <engine/core/Name.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Replica.hpp>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <variant>

namespace engine::replication {

	// Declared replication exchange observation points. The string names are the
	// discovery and MCP contract. Do not serialize this enum's numeric value.
	enum class ReplicationHook : uint8_t {
		AuthorityPublished,
		AuthorityReceived,
		AuthorityApplied,
		AuthorityRejected,
		AuthorityRepaired,
		AuthorityDropped,
		ReplicaApplied,
		ReplicaRejected,
	};

	// Returns the stable discovery name for one hook.
	const char *Describe(ReplicationHook hook);

	// Copied identity for one exchange. A field is meaningful only when its
	// matching availability flag is true. Names are interned values whose text
	// remains stable for the process lifetime.
	struct ExchangeIdentity {
		// World that owns the exchange.
		core::Name World{};
		// Authority endpoint serving the exchange.
		core::Name Authority{};
		// Client endpoint participating in the exchange.
		ClientId Client{};
		// Baseline identifier when BaselineAvailable.
		uint64_t Baseline = 0;
		// Logical tick when TickAvailable.
		uint64_t Tick = 0;
		// Exchange round within Tick.
		uint64_t Round = 0;
		// Whether Baseline identifies this exchange.
		bool BaselineAvailable = false;
		// Whether Tick identifies this exchange.
		bool TickAvailable = false;
	};

	// One authority-to-client exchange completed at the publish boundary.
	struct AuthorityPublishedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity{};
		// Number of messages published.
		uint32_t MessageCount = 0;
		// Total bytes published.
		uint64_t ByteCount = 0;
		// Whether the publication contains a snapshot.
		bool Snapshot = false;
	};

	// One valid inbound authority message changed replication state.
	struct AuthorityAppliedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Applied inbound message kind.
		MessageKind Message = MessageKind::Applied;
		// Outcome of applying the message.
		ApplyStatus Status = ApplyStatus::Ok;
		// Bytes in the applied message.
		uint64_t ByteCount = 0;
		// Values named by the submitted delta and values refused by the ownership
		// or component gate. A successful status may still have refused values.
		uint32_t ValueCount = 0;
		// Values refused by ownership or component validation.
		uint32_t RefusedCount = 0;
	};

	// One valid inbound message was accepted for authority processing. A client
	// delta remains queued until the host calls ApplySubmitted.
	struct AuthorityReceivedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Accepted inbound message kind.
		MessageKind Message = MessageKind::Applied;
		// Bytes in the accepted message.
		uint64_t ByteCount = 0;
	};

	// One inbound authority message was refused. Its payload remains private.
	struct AuthorityRejectedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Rejected message kind when available.
		MessageKind Message = MessageKind::Applied;
		// Rejection outcome.
		ApplyStatus Status = ApplyStatus::Malformed;
		// Bytes in the rejected message.
		uint64_t ByteCount = 0;
		// Whether Message was available for the rejection.
		bool MessageAvailable = false;
	};

	// One valid audit answer scheduled rows for the existing recovery walk.
	struct AuthorityRepairedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Recovery groups scheduled by the audit.
		uint32_t GroupCount = 0;
		// Entities scheduled for recovery.
		uint32_t EntityCount = 0;
	};

	// The transport declined an already-built authority message.
	struct AuthorityDroppedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Dropped message kind when available.
		MessageKind Message = MessageKind::Applied;
		// Bytes in the dropped message.
		uint64_t ByteCount = 0;
		// Whether Message was available before dropping.
		bool MessageAvailable = false;
	};

	// One server message was applied to the replica world at its receive boundary.
	struct ReplicaAppliedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Applied server message kind.
		MessageKind Message = MessageKind::Applied;
		// Outcome of applying the message.
		ApplyStatus Status = ApplyStatus::Ok;
		// Bytes in the applied message.
		uint64_t ByteCount = 0;
	};

	// One server message was rejected before it could change the replica world.
	struct ReplicaRejectedObservation {
		// Identity of the completed exchange.
		ExchangeIdentity Identity;
		// Rejected server message kind when available.
		MessageKind Message = MessageKind::Applied;
		// Rejection outcome.
		ApplyStatus Status = ApplyStatus::Malformed;
		// Bytes in the rejected message.
		uint64_t ByteCount = 0;
		// Whether Message was available for the rejection.
		bool MessageAvailable = false;
	};

	// Variant containing the typed context for one replication hook.
	using ReplicationObservationContext = std::variant<
		AuthorityPublishedObservation,
		AuthorityReceivedObservation,
		AuthorityAppliedObservation,
		AuthorityRejectedObservation,
		AuthorityRepairedObservation,
		AuthorityDroppedObservation,
		ReplicaAppliedObservation,
		ReplicaRejectedObservation>;

	// A completed, value-only observation. Consumers may inspect the variant but
	// have no path back to an authority, replica, store, or wire payload.
	struct ReplicationObservationRecord {
		// Hook that produced Context.
		ReplicationHook Hook = ReplicationHook::AuthorityPublished;
		// Typed, value-only observation context.
		ReplicationObservationContext Context;
	};

	// The completed exchanges of one world, oldest overwritten first. Producers
	// are replication workers, so the ring sits behind a lock; nothing here runs
	// until a host points an authority or a replica at it.
	//
	// @threadsafe
	class ReplicationObservations {
	  public:
		// Maximum records retained by the bounded ring.
		static constexpr size_t MAXIMUM_RECORDS = 256;

		// Appends a completed record, replacing the oldest one when full.
		void Record(ReplicationObservationRecord record);

		// Removes the oldest completed record, if any.
		std::optional<ReplicationObservationRecord> Poll();

		// Drops every record and the overwritten count before a world or session
		// is rebound.
		void Clear();

		// How many records were replaced before anybody polled them.
		uint64_t Overwritten() const;

	  private:
		mutable std::mutex Lock;
		core::HookRing<ReplicationObservationRecord, MAXIMUM_RECORDS> Ring;
	};
}
