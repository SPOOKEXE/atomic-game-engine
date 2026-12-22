#include <engine/replication/Observation.hpp>

#include <utility>

namespace engine::replication {

	const char *Describe(ReplicationHook hook) {
		switch (hook) {
		case ReplicationHook::AuthorityPublished:
			return "replication.authority.published";
		case ReplicationHook::AuthorityReceived:
			return "replication.authority.received";
		case ReplicationHook::AuthorityApplied:
			return "replication.authority.applied";
		case ReplicationHook::AuthorityRejected:
			return "replication.authority.rejected";
		case ReplicationHook::AuthorityRepaired:
			return "replication.authority.repaired";
		case ReplicationHook::AuthorityDropped:
			return "replication.authority.dropped";
		case ReplicationHook::ReplicaApplied:
			return "replication.replica.applied";
		case ReplicationHook::ReplicaRejected:
			return "replication.replica.rejected";
		}
		return "";
	}

	void ReplicationObservations::Record(ReplicationObservationRecord record) {
		const std::lock_guard held(Lock);
		Ring.Append(std::move(record));
	}

	std::optional<ReplicationObservationRecord> ReplicationObservations::Poll() {
		const std::lock_guard held(Lock);
		return Ring.Take();
	}

	void ReplicationObservations::Clear() {
		const std::lock_guard held(Lock);
		Ring.Clear();
	}

	uint64_t ReplicationObservations::Overwritten() const {
		const std::lock_guard held(Lock);
		return Ring.Overwritten();
	}
}
