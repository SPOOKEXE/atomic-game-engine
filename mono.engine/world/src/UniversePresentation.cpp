#include <engine/world/Universe.hpp>

#include <utility>

namespace engine::world {
	bool Universe::PreparePresentationReplacement(const Universe &source, core::Name affected) {
		RequireDriverThread("PreparePresentationReplacement");
		source.RequireDriverThread("PreparePresentationReplacement");
		if (&source == this || !affected.IsValid() || Ticking || source.Ticking || TickExchangeFrameOpen() ||
			source.TickExchangeFrameOpen() || EntryDepth != 0 || source.EntryDepth != 0 ||
			source.PresentationMessages.Staging ||
			(RetainedSourceRevision != 0 &&
			 (RetainedSource != &source || source.MutationRevision() != RetainedSourceRevision))) {
			return false;
		}
		if (source.Find(affected).IsValid() && !source.PresentationMessages.CanReplaceWorld(affected))
			return false;

		PresentationBus prepared = source.PresentationMessages;
		prepared.BeginStaging();
		if (source.Find(affected).IsValid()) prepared.RemoveWorld(affected);
		if (RetainedSourceRevision != 0 &&
			(RetainedSource != &source || source.MutationRevision() != RetainedSourceRevision))
			return false;
		NoteGlobalMutation();
		PresentationMessages = std::move(prepared);
		return true;
	}

	WorldId Universe::FindPresentationWorld(std::string_view name) const {
		// Control-plane lookup only. Untrusted wire names are never interned.
		for (const auto &world : Registry) {
			if (world != nullptr && world->Name().Text() == name) {
				return world->Id();
			}
		}
		return {};
	}

	bool Universe::ConfigurePresentation(uint64_t session, const PresentationLimits &limits) {
		RequireDriverThread("ConfigurePresentation");
		NoteGlobalMutation();
		return !Ticking && PresentationMessages.Reset(session, limits);
	}
	PresentationOpen Universe::OpenPresentation(WorldId world, core::Name channel) {
		RequireDriverThread("OpenPresentation");
		NoteGlobalMutation();
		if (Ticking || Reach(world) == nullptr || IsRemote(world)) {
			return {PresentationStatus::WrongHost, {}};
		}
		return PresentationMessages.Open(NameOf(world), channel);
	}
	PresentationAddress Universe::LookupPresentation(WorldId world, std::string_view channel) const {
		RequireDriverThread("LookupPresentation");
		const auto name = NameOf(world);
		return name.IsValid() ? PresentationMessages.Lookup(name.Text(), channel) : PresentationAddress{};
	}

	PresentationStatus
	Universe::RegisterRemotePresentation(core::Name host, const PresentationAddress &address) {
		RequireDriverThread("RegisterRemotePresentation");
		NoteGlobalMutation();
		if (Ticking || !host.IsValid() || HostOf(FindPresentationWorld(address.World)) != host) {
			return PresentationStatus::WrongHost;
		}
		return PresentationMessages.RegisterRemote(host, address);
	}
	PresentationDirectory Universe::LocalPresentationDirectory() const {
		RequireDriverThread("LocalPresentationDirectory");
		return PresentationMessages.LocalDirectory();
	}
	void Universe::RetirePresentationHost(core::Name host) {
		RequireDriverThread("RetirePresentationHost");
		NoteGlobalMutation();
		if (!Ticking && host.IsValid()) PresentationMessages.RetireHost(host);
	}
	void Universe::ForgetPresentationHost(core::Name host) {
		RequireDriverThread("ForgetPresentationHost");
		NoteGlobalMutation();
		if (!Ticking && host.IsValid()) PresentationMessages.ForgetHost(host);
	}
	PresentationDirectory Universe::PresentationRoutesFor(core::Name consumer) const {
		RequireDriverThread("PresentationRoutesFor");
		return PresentationMessages.RoutesFor(consumer);
	}
	PresentationStatus Universe::AcceptPresentationRoutesFromDriver(const PresentationDirectory &directory) {
		RequireDriverThread("AcceptPresentationRoutesFromDriver");
		NoteGlobalMutation();
		if (Ticking) return PresentationStatus::WrongHost;
		for (const auto &address : directory.Endpoints) {
			const auto world = FindPresentationWorld(address.World);
			if (!world.IsValid() || !IsRemote(world)) return PresentationStatus::WrongHost;
		}
		return PresentationMessages.ApplyRoutesFromDriver(directory);
	}
	PresentationStatus
	Universe::ApplyPresentationDirectory(core::Name host, const PresentationDirectory &directory) {
		RequireDriverThread("ApplyPresentationDirectory");
		NoteGlobalMutation();
		if (Ticking || !host.IsValid()) return PresentationStatus::WrongHost;
		for (const auto &address : directory.Endpoints) {
			if (HostOf(FindPresentationWorld(address.World)) != host) return PresentationStatus::WrongHost;
		}
		return PresentationMessages.ApplyDirectory(host, directory);
	}
	PresentationStatus Universe::ClosePresentation(const PresentationAddress &address) {
		RequireDriverThread("ClosePresentation");
		NoteGlobalMutation();
		return Ticking ? PresentationStatus::Invalid : PresentationMessages.Close(address);
	}
	PresentationStatus Universe::SendPresentation(
		WorldId source,
		const PresentationAddress &from,
		const PresentationAddress &to,
		uint64_t correlation,
		std::span<const std::byte> payload,
		PresentationPriority priority,
		std::optional<std::span<const std::string_view>> worldReferences
	) {
		RequireDriverThread("SendPresentation");
		NoteGlobalMutation();
		if (Ticking || NameOf(source).Text() != from.World || IsRemote(source)) {
			return PresentationStatus::WrongHost;
		}
		return PresentationMessages.Send(from, to, correlation, payload, priority, worldReferences);
	}
	PresentationStatus Universe::IngestPresentation(core::Name host, const PresentationMessage &message) {
		RequireDriverThread("IngestPresentation");
		NoteGlobalMutation();
		if (Ticking || !host.IsValid()) {
			return PresentationStatus::WrongHost;
		}
		return PresentationMessages.Receive(host, message);
	}
	PresentationStatus Universe::AcceptPresentationFromDriver(const PresentationMessage &message) {
		RequireDriverThread("AcceptPresentationFromDriver");
		NoteGlobalMutation();
		if (Ticking) {
			return PresentationStatus::WrongHost;
		}
		return PresentationMessages.ReceiveFromDriver(message);
	}
	std::vector<PresentationMessage> Universe::TakePresentation(const PresentationAddress &address) {
		RequireDriverThread("TakePresentation");
		NoteGlobalMutation();
		return Ticking ? std::vector<PresentationMessage>{} : PresentationMessages.Take(address);
	}
	std::vector<PresentationOutbound> Universe::TakePresentationOutbound() {
		RequireDriverThread("TakePresentationOutbound");
		NoteGlobalMutation();
		return Ticking ? std::vector<PresentationOutbound>{} : PresentationMessages.TakeOutbound();
	}
	PresentationQueueSize Universe::PresentationQueueUsage() const {
		RequireDriverThread("PresentationQueueUsage");
		return PresentationMessages.Queued();
	}
	PresentationTraffic Universe::PresentationTrafficCounts() const {
		RequireDriverThread("PresentationTrafficCounts");
		return PresentationMessages.Traffic();
	}

}
