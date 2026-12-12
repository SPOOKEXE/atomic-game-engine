#include "Dial.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/SecureWipe.hpp>
#include <engine/orchestration/Join.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#include <utility>

namespace engine::orchestration {

	using parallel::ChannelStatus;

	namespace {
		// The first byte of each message, so one is never read as the other.
		enum class JoinMessage : uint8_t {
			Offer = 1,
			Welcome = 2,
		};

		bool Fits(const HostOffer &offer) {
			return offer.Name.size() <= HostOffer::MAXIMUM_NAME &&
				   offer.Version.size() <= HostOffer::MAXIMUM_VERSION &&
				   offer.ContentDigest.size() <= HostOffer::MAXIMUM_DIGEST;
		}

		bool Fits(const HostWelcome &welcome) {
			return welcome.Refusal.size() <= HostWelcome::MAXIMUM_REFUSAL &&
				   welcome.ObservedAddress.size() <= HostWelcome::MAXIMUM_ADDRESS &&
				   std::isfinite(welcome.TickRate) && std::isfinite(welcome.PhysicsTickRate) &&
				   std::isfinite(welcome.ReplicationTickRate) && std::isfinite(welcome.WallClock) &&
				   std::isfinite(welcome.CheckpointSeconds);
		}

		// Sleeps a moment between two polls.
		//
		// @return `false`, without sleeping, once the deadline has passed.
		bool WaitUntil(std::chrono::steady_clock::time_point deadline) {
			if (std::chrono::steady_clock::now() >= deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			return true;
		}
	}

	std::optional<std::vector<std::byte>> EncodeOffer(const HostOffer &offer) {
		if (!Fits(offer)) {
			return std::nullopt;
		}
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(JoinMessage::Offer));
		writer.WriteString(offer.Name);
		writer.WriteString(offer.Version);
		writer.WriteString(offer.ContentDigest);
		writer.WriteUInt32(offer.Capacity);
		writer.WriteBool(offer.Listening);
		return writer.TakeBytes();
	}

	std::optional<HostOffer> DecodeOffer(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(JoinMessage::Offer)) {
			return std::nullopt;
		}
		HostOffer offer;
		offer.Name = reader.ReadString();
		offer.Version = reader.ReadString();
		offer.ContentDigest = reader.ReadString();
		offer.Capacity = reader.ReadUInt32();
		offer.Listening = reader.ReadBool();
		if (!reader.AtEnd() || !Fits(offer)) {
			return std::nullopt;
		}
		return offer;
	}

	std::optional<std::vector<std::byte>> EncodeWelcome(const HostWelcome &welcome) {
		if (!Fits(welcome)) {
			return std::nullopt;
		}
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(JoinMessage::Welcome));
		writer.WriteBool(welcome.Accepted);
		writer.WriteString(welcome.Refusal);
		writer.WriteString(welcome.ObservedAddress);
		writer.WriteDouble(welcome.TickRate);
		writer.WriteDouble(welcome.PhysicsTickRate);
		writer.WriteDouble(welcome.ReplicationTickRate);
		writer.WriteDouble(welcome.WallClock);
		writer.WriteDouble(welcome.CheckpointSeconds);
		writer.WriteBool(welcome.CoordinateTicks);
		writer.WriteBool(welcome.Chatter);
		return writer.TakeBytes();
	}

	std::optional<HostWelcome> DecodeWelcome(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(JoinMessage::Welcome)) {
			return std::nullopt;
		}
		HostWelcome welcome;
		welcome.Accepted = reader.ReadBool();
		welcome.Refusal = reader.ReadString();
		welcome.ObservedAddress = reader.ReadString();
		welcome.TickRate = reader.ReadDouble();
		welcome.PhysicsTickRate = reader.ReadDouble();
		welcome.ReplicationTickRate = reader.ReadDouble();
		welcome.WallClock = reader.ReadDouble();
		welcome.CheckpointSeconds = reader.ReadDouble();
		welcome.CoordinateTicks = reader.ReadBool();
		welcome.Chatter = reader.ReadBool();
		if (!reader.AtEnd() || !Fits(welcome)) {
			return std::nullopt;
		}
		return welcome;
	}

	HostGate::HostGate(std::unique_ptr<HostListener> listener, const HostSecret &secret, HostWelcome terms)
		: Listener(std::move(listener)), Secret(secret), Terms(std::move(terms)) {}

	HostGate::~HostGate() {
		core::SecureWipe(Secret);
	}

	std::vector<JoinRequest> HostGate::Pump(double now) {
		std::vector<JoinRequest> arrived;
		if (Listener == nullptr) {
			return arrived;
		}

		for (AcceptedSocket &accepted : Listener->Accept(MAXIMUM_PENDING - Admissions.size())) {
			Admissions.push_back(
				{std::make_unique<SealedChannel>(
					 std::move(accepted.Channel), net::HandshakeRole::Responder, Secret
				 ),
				 std::move(accepted.Address),
				 now + ADMISSION_SECONDS}
			);
		}

		for (auto entry = Admissions.begin(); entry != Admissions.end();) {
			if (Advance(*entry, now, arrived)) {
				entry = Admissions.erase(entry);
			} else {
				++entry;
			}
		}
		return arrived;
	}

	bool HostGate::Advance(Admission &admission, double now, std::vector<JoinRequest> &arrived) {
		std::vector<std::byte> frame;
		const ChannelStatus status = admission.Channel->Receive(frame);
		if (status == ChannelStatus::Closed) {
			// `SealedChannel` logged the reason when the peer was at fault.
			core::Metrics::Count("orchestration.admission.dropped", 1.0);
			return true;
		}
		if (status == ChannelStatus::Ok) {
			JoinRequest request{std::move(admission.Channel), {}, std::move(admission.Address)};
			if (std::optional<HostOffer> offer = DecodeOffer(frame)) {
				request.Offer = std::move(*offer);
				arrived.push_back(std::move(request));
			} else {
				Refuse(request, "the offer could not be read");
			}
			return true;
		}
		if (now >= admission.Deadline) {
			core::Metrics::Count("orchestration.admission.late", 1.0);
			ENGINE_WARN_EVERY(1.0, "dropped a connection from {} that never joined", admission.Address);
			return true;
		}
		return false;
	}

	bool HostGate::Welcome(JoinRequest &request) {
		if (request.Channel == nullptr) {
			return false;
		}
		HostWelcome welcome = Terms;
		welcome.Accepted = true;
		welcome.Refusal.clear();
		welcome.ObservedAddress = request.Address;
		const std::optional<std::vector<std::byte>> bytes = EncodeWelcome(welcome);
		if (!bytes) {
			ENGINE_ERROR("the terms for host '{}' cannot be encoded", request.Offer.Name);
			return false;
		}
		return request.Channel->Send(*bytes) == ChannelStatus::Ok;
	}

	void HostGate::Refuse(JoinRequest &request, std::string reason) {
		if (request.Channel == nullptr) {
			return;
		}
		ENGINE_WARN("refused host '{}' from {}: {}", request.Offer.Name, request.Address, reason);
		// The reason and nothing else: a host that was turned away is not told
		// how the ones that were not are run.
		HostWelcome welcome;
		reason.resize(std::min(reason.size(), HostWelcome::MAXIMUM_REFUSAL));
		welcome.Refusal = std::move(reason);
		if (const std::optional<std::vector<std::byte>> bytes = EncodeWelcome(welcome)) {
			request.Channel->Send(*bytes);
		}
		request.Channel.reset();
	}

	std::optional<JoinedDriver> JoinDriver(
		std::string_view address,
		const HostSecret &secret,
		const HostOffer &offer,
		double timeoutSeconds,
		std::string &error
	) {
		const std::optional<std::vector<std::byte>> bytes = EncodeOffer(offer);
		if (!bytes) {
			error = "this host's offer is over a size limit";
			return std::nullopt;
		}

		const auto deadline = DeadlineAfter(timeoutSeconds);
		std::optional<AcceptedSocket> dialled = Dial(address, deadline, error);
		if (!dialled) {
			return std::nullopt;
		}

		auto channel = std::make_unique<SealedChannel>(
			std::move(dialled->Channel), net::HandshakeRole::Initiator, secret
		);
		while (channel->State() == SealedState::Handshaking && WaitUntil(deadline)) {}
		if (channel->State() == SealedState::Handshaking) {
			error = "'" + std::string(address) + "' did not finish the handshake in time";
			return std::nullopt;
		}
		if (channel->State() != SealedState::Established || channel->Send(*bytes) != ChannelStatus::Ok) {
			error = "'" + std::string(address) + "' closed during the handshake, or holds another secret";
			return std::nullopt;
		}

		std::vector<std::byte> frame;
		ChannelStatus status = channel->Receive(frame);
		while (status == ChannelStatus::Empty && WaitUntil(deadline)) {
			status = channel->Receive(frame);
		}
		if (status != ChannelStatus::Ok) {
			error = "'" + std::string(address) + "' " +
					(status == ChannelStatus::Empty ? "did not answer the offer in time"
													: "closed without answering the offer");
			return std::nullopt;
		}
		std::optional<HostWelcome> welcome = DecodeWelcome(frame);
		if (!welcome) {
			error = "'" + std::string(address) + "' sent an answer that could not be read";
			return std::nullopt;
		}
		if (!welcome->Accepted) {
			error = "'" + std::string(address) + "' refused this host: " + welcome->Refusal;
			return std::nullopt;
		}
		return JoinedDriver{std::move(channel), std::move(*welcome), std::move(dialled->Address)};
	}
}
