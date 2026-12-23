// Hosts that start without worlds and are given them while they run.

#include <engine/core/Log.hpp>
#include <engine/world/Placement.hpp>
#include <engine/world/Supervisor.hpp>

#include <algorithm>
#include <limits>
#include <utility>

namespace engine::world {

	namespace {
		// How much saved state one call sends one host. Four pieces: enough to
		// move a large world in seconds, little enough that the next tick's
		// traffic does not wait behind it.
		constexpr size_t GRANT_BYTES_PER_CALL = CHECKPOINT_PIECE_BYTES * 4;
	}

	bool Supervisor::Join(const HostJoin &host, std::unique_ptr<parallel::Channel> channel, double now) {
		if (!host.Name.IsValid() || channel == nullptr) {
			return false;
		}
		if (const Entry *known = Find(host.Name); known != nullptr) {
			// A live one may be the same machine back before its old link was
			// missed. Two hosts under one name would each be sent half of what
			// the name is owed, so the new one waits for the old one's deadline.
			if (known->State != HostState::Failed) {
				return false;
			}
			std::erase_if(Entries, [&host](const Entry &entry) { return entry.Plan.Name == host.Name; });
		}

		Entry &entry = Entries.emplace_back();
		entry.Plan.Name = host.Name;
		entry.Joined = true;
		entry.Capacity = std::max(host.Capacity, 1u);
		entry.Address = host.Address;
		entry.ProcessIndex = ++ProcessIndices;
		entry.Link = std::make_unique<HostLink>(std::move(channel), host.Name);
		entry.State = HostState::Running;
		entry.LastHeartbeat = now;
		entry.EverBeat = true;
		entry.Ready = true;
		ENGINE_INFO(
			"host '{}' joined from {} with room for {} world(s)",
			host.Name.Text(),
			host.Address.empty() ? std::string("this machine") : host.Address,
			entry.Capacity
		);
		return true;
	}

	bool Supervisor::StartEmpty(core::Name host) {
		if (!host.IsValid() || Find(host) != nullptr) {
			return false;
		}

		// Listed before it is launched, so a launcher can `Attach` a link to it.
		Entry &entry = Entries.emplace_back();
		entry.Plan.Name = host;
		entry.AwaitsGrants = true;
		entry.ProcessIndex = ++ProcessIndices;
		if (!Launch(entry)) {
			ENGINE_ERROR("could not start host '{}'", host.Text());
			Entries.pop_back();
			return false;
		}
		entry.State = HostState::Running;
		return true;
	}

	bool Supervisor::Grant(core::Name host, core::Name world) {
		Entry *entry = Find(host);
		if (entry == nullptr || entry->State != HostState::Running || !world.IsValid()) {
			return false;
		}
		if (std::find(entry->Plan.Worlds.begin(), entry->Plan.Worlds.end(), world) ==
			entry->Plan.Worlds.end()) {
			entry->Plan.Worlds.push_back(world);
			QueueGrant(*entry, world);
		}
		return true;
	}

	void Supervisor::QueueGrant(Entry &entry, core::Name world) {
		PendingGrant grant;
		grant.World = world;
		if (const auto saved = Saved.find(world); saved != Saved.end()) {
			if (saved->second.Restored) {
				ENGINE_WARN(
					"world '{}' did not outlive the checkpoint it was restored from, so it starts again "
					"from the game.",
					world.Text()
				);
				Saved.erase(saved);
			} else {
				grant.State = saved->second.State;
				saved->second.RunningSince = std::numeric_limits<double>::infinity();
			}
		}
		entry.Grants.push_back(std::move(grant));
	}

	void Supervisor::QueueRestart(Entry &entry) {
		entry.Grants.clear();
		entry.Assembling.clear();
		const bool saved =
			std::any_of(entry.Plan.Worlds.begin(), entry.Plan.Worlds.end(), [this](core::Name world) {
				return Saved.contains(world);
			});
		if (!saved && !entry.AwaitsGrants) {
			return;
		}
		entry.AwaitsGrants = true;
		for (const core::Name world : entry.Plan.Worlds) {
			QueueGrant(entry, world);
		}
	}

	void Supervisor::Withdraw(core::Name host, core::Name world) {
		Entry *entry = Find(host);
		if (entry == nullptr) {
			return;
		}
		std::erase(entry->Plan.Worlds, world);
		std::erase_if(entry->Grants, [world](const PendingGrant &grant) { return grant.World == world; });
		entry->Assembling.erase(world);
		if (entry->Joined && entry->State == HostState::Failed && entry->Plan.Worlds.empty()) {
			std::erase_if(Entries, [host](const Entry &gone) { return gone.Plan.Name == host; });
		}
	}

	void Supervisor::GiveUp(Entry &entry) {
		entry.State = HostState::Failed;
		entry.Ready = false;
		entry.Port = 0;
		entry.Grants.clear();
		entry.Assembling.clear();
		for (const core::Name world : entry.Plan.Worlds) {
			if (const auto saved = Saved.find(world); saved != Saved.end()) {
				saved->second.RunningSince = std::numeric_limits<double>::infinity();
			}
		}

		// Its worlds may be placed elsewhere, so whatever is left of it must not
		// go on running them. A joined host stops itself when its link closes.
		if (entry.Link != nullptr) {
			entry.Link->Close();
		}
		RetireLink(entry.Plan.Name);
		if (entry.Child.Started()) {
			entry.Child.Kill();
			entry.Child.Wait();
		}
	}

	void Supervisor::TrustSettledCheckpoints(double now) {
		for (auto &[world, saved] : Saved) {
			if (saved.Restored && now - saved.RunningSince >= SETTLED_SECONDS) {
				saved.Restored = false;
			}
		}
	}

	void Supervisor::SendGrants(double now) {
		TrustSettledCheckpoints(now);
		for (Entry &entry : Entries) {
			if (entry.Grants.empty() || entry.Grants.front().Sent || entry.State != HostState::Running ||
				!entry.Ready || entry.Link == nullptr || !entry.Link->Connected()) {
				continue;
			}

			PendingGrant &grant = entry.Grants.front();
			const uint64_t total = grant.State == nullptr ? 0 : grant.State->State.size();
			size_t sent = 0;
			bool full = false;
			while (grant.Offset < total && sent < GRANT_BYTES_PER_CALL && !full) {
				CheckpointPiece piece = CutCheckpoint(*grant.State, grant.Offset);
				const size_t size = piece.Bytes.size();
				full = !entry.Link->SendCheckpoint(std::move(piece));
				if (!full) {
					grant.Offset += size;
					sent += size;
				}
			}
			if (full || grant.Offset < total) {
				continue;
			}

			HostFrame frame;
			frame.Signal = HostSignal::Grant;
			frame.World = grant.World;
			frame.Tick = grant.State == nullptr ? 0 : grant.State->Tick;
			if (entry.Link->Send(frame)) {
				grant.Sent = true;
				grant.Deadline = now + Settings_.GrantSeconds;

				// Not before: a world still queued behind another has not been
				// near its copy when that one takes the host down.
				if (const auto saved = Saved.find(grant.World); saved != Saved.end()) {
					saved->second.Restored = saved->second.State == grant.State;
					saved->second.RunningSince = std::numeric_limits<double>::infinity();
				}
			}
		}
	}

	void Supervisor::AnswerGrant(Entry &entry, const HostFrame &frame, double now) {
		if (entry.Grants.empty() || !entry.Grants.front().Sent || entry.Grants.front().World != frame.World) {
			ENGINE_WARN(
				"host '{}' answered for world '{}', which it was not granted.",
				entry.Plan.Name.Text(),
				frame.World.Text()
			);
			return;
		}
		entry.Grants.erase(entry.Grants.begin());
		if (frame.Signal == HostSignal::Granted) {
			entry.Port = frame.Port;
			if (const auto saved = Saved.find(frame.World); saved != Saved.end()) {
				saved->second.RunningSince = now;
			}
			ENGINE_INFO(
				"host '{}' holds world '{}' from tick {}",
				entry.Plan.Name.Text(),
				frame.World.Text(),
				frame.Tick
			);
			return;
		}
		std::erase(entry.Plan.Worlds, frame.World);
		if (entry.OnDemand) {
			// Its only world. The driver dismisses the host for holding nothing.
			Saved.erase(frame.World);
		}
		Refusals.push_back({entry.Plan.Name, entry.ProcessIndex, frame.World});
		ENGINE_WARN("host '{}' could not build world '{}'.", entry.Plan.Name.Text(), frame.World.Text());
	}

	std::vector<HostGrantRefusal> Supervisor::TakeRefusals() {
		return std::exchange(Refusals, {});
	}

	void Supervisor::KeepCheckpoint(Entry &entry, CheckpointPiece piece) {
		const core::Name world = piece.World;

		// Tick zero means "no checkpoint" on the way back, and a world that has
		// not ticked has nothing the game file does not.
		if (piece.Tick == 0 || !Holds(entry.Plan.Name, world)) {
			return;
		}
		CheckpointAssembly &assembly = entry.Assembling[world];
		if (assembly.Add(std::move(piece))) {
			Saved[world] = {std::make_shared<const Checkpoint>(assembly.Take()), false};
		}
	}

	bool Supervisor::Holds(core::Name host, core::Name world) const {
		const Entry *entry = Find(host);
		if (entry == nullptr || std::find(entry->Plan.Worlds.begin(), entry->Plan.Worlds.end(), world) ==
									entry->Plan.Worlds.end()) {
			return false;
		}
		return std::none_of(entry->Grants.begin(), entry->Grants.end(), [world](const PendingGrant &grant) {
			return grant.World == world && !grant.Sent;
		});
	}

	uint64_t Supervisor::CheckpointTick(core::Name world) const {
		const auto saved = Saved.find(world);
		return saved == Saved.end() ? 0 : saved->second.State->Tick;
	}

	uint64_t Supervisor::CheckpointApplied(core::Name world) const {
		const auto saved = Saved.find(world);
		return saved == Saved.end() ? 0 : saved->second.State->Applied;
	}
}
