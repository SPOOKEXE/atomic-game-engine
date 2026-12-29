#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Packet.hpp>
#include <engine/net/Wire.hpp>
#include <engine/net/quic/Tls.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/QuicSession.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <utility>

namespace engine::replication {

	namespace {
		template <class T> void Frame(std::vector<std::byte> &into, const T &message) {
			core::ByteWriter body;
			WriteAdmission(body, message);

			core::ByteWriter datagram;
			if (!FrameAdmission(datagram, body.Bytes())) {
				into.clear();
				return;
			}

			into.assign(datagram.Bytes().begin(), datagram.Bytes().end());
		}

		// How many connection ids `Listener::Routes` remembers for each peer before
		// it starts again.
		constexpr size_t MAXIMUM_ROUTES_PER_PEER = 16;

		// The most QUIC handshakes that may be unfinished before a stranger has
		// to answer a Retry first.
		//
		// **Below the slots by a wide margin, because an Initial is one spoofable
		// datagram.** Each one accepted holds a slot for the handshake timeout, so
		// without this a few packets a second from invented addresses keep a
		// server full. A quarter of a small server's slots, so there is always
		// room for somebody who answers.
		constexpr size_t MAXIMUM_UNPROVEN_HANDSHAKES = 16;
	}

	Listener::Listener(net::Transport &transport, const ListenerSettings &settings)
		: Transport_(&transport), Settings(settings), Authority_(settings.Authority),
		  Cookie_(net::Cookie::Begin(settings.Cookie)) {
		// **A QUIC listener always has an identity, because QUIC has no
		// anonymous mode.** An operator that pinned one supplied the seed; one
		// that did not gets a fresh seed for this run, which is the same
		// guarantee the datagram wire's unsigned welcome gives and is said out
		// loud rather than implied by a working connection.
		if (net::Serves(Settings.Wire, net::WireKind::Quic) && !Settings.Quic.Connection.Tls.HasSeed) {
			if (net::quic::DrawIdentitySeed(Settings.Quic.Connection.Tls.Seed)) {
				Settings.Quic.Connection.Tls.HasSeed = true;
				ENGINE_WARN(
					"replication: no server identity was supplied, so this QUIC listener drew an "
					"ephemeral one. It is encrypted against a listener and open to a relay, and it "
					"changes every run - nothing can pin it."
				);
			} else {
				ENGINE_ERROR(
					"replication: no operating system entropy for a QUIC identity, so this listener "
					"admits nobody over QUIC."
				);
			}
		}

		if (!Cookie_.has_value()) {
			ENGINE_ERROR(
				"replication: no operating system entropy for the admission challenge, so this listener "
				"admits nobody."
			);
		}

		Authority_.SetIdentityCheck([this](ClientId client, const Identify &claim) {
			Peer *peer = nullptr;
			for (Peer &candidate : Peers) {
				if (candidate.Client == client) {
					peer = &candidate;
					break;
				}
			}
			if (peer == nullptr) {
				return false;
			}

			Binding binding{};
			if (!peer->Wire->Binding(binding)) {
				// Nothing to check against. Under QUIC that means the handshake
				// has not finished, which is a claim that arrived too early
				// rather than one that failed.
				Stats_.Refused++;
				return false;
			}

			if (!assets::VerifySessionTranscript(binding, claim.Signature, claim.Key)) {
				ENGINE_WARN("replication: a client's identity claim did not verify - dropping it.");
				Stats_.Refused++;
				return false;
			}

			if (ClientPolicy && !ClientPolicy(client, claim.Key)) {
				ENGINE_INFO("replication: a client proved an identity the game does not admit.");
				Stats_.Rejected++;
				return false;
			}

			peer->Identity = claim.Key;
			ENGINE_INFO("replication: client {} proved identity {}", client.Index, claim.Key.ToHex());
			return true;
		});

		const size_t wanted = settings.Authority.MessagesPerTick + settings.Authority.ChunksPerTick;
		if (wanted > settings.Session.Link.PacketsPerTick) {
			ENGINE_WARN(
				"replication: {} delta messages plus {} snapshot chunks per tick is more than the link's "
				"{} packets, so the excess is refused rather than prioritised.",
				settings.Authority.MessagesPerTick,
				settings.Authority.ChunksPerTick,
				settings.Session.Link.PacketsPerTick
			);
		}
	}

	Listener::Peer *Listener::Find(const net::Endpoint &from) {
		for (Peer &peer : Peers) {
			// **Datagram peers only.** A QUIC connection is found by the
			// destination connection id in the header and not by where the
			// datagram came from, which is what lets a peer's address change
			// without the connection ending. Under `WireMode::Both` the two
			// kinds share this list, so matching a QUIC peer here would hand it
			// a packet framed by the other stack.
			if (peer.Quic == nullptr && peer.Where == from) {
				return &peer;
			}
		}
		return nullptr;
	}

	bool Listener::Route(std::span<const std::byte> datagram, double nowSeconds) {
		// The destination connection id in the header rather than the source
		// address - which is what lets a peer's address change without the
		// connection ending, and is why the id is what a table is keyed on.
		std::array<std::byte, net::quic::CONNECTION_ID_BYTES> route{};
		if (!net::quic::RouteOf(datagram, route)) {
			return false;
		}

		Peer *peer = Named(route);
		if (peer == nullptr) return false;
		peer->Wire->Receive(datagram, nowSeconds);
		Deliver(*peer);
		Announce(*peer);
		return true;
	}

	Listener::Peer *Listener::Named(const std::array<std::byte, net::quic::CONNECTION_ID_BYTES> &id) {
		const auto answers = [&id](const Peer &peer) {
			if (peer.Quic == nullptr) return false;
			const auto ids = peer.Quic->Wire().LocalIds();
			return std::ranges::find(ids, id) != ids.end();
		};
		static_assert(sizeof(id) == sizeof(uint64_t));
		const auto key = std::bit_cast<uint64_t>(id);
		if (const auto found = Routes.find(key);
			found != Routes.end() && found->second < Peers.size() && answers(Peers[found->second])) {
			return &Peers[found->second];
		}

		const auto peer = std::ranges::find_if(Peers, answers);
		if (peer == Peers.end()) return nullptr;
		// Only an id this end gave out is kept, and a connection has a handful at
		// a time. The ones it retired are cleared out together.
		if (Routes.size() >= MAXIMUM_ROUTES_PER_PEER * Peers.size()) Routes.clear();
		Routes[key] = static_cast<size_t>(peer - Peers.begin());
		return &*peer;
	}

	void
	Listener::Refuse(const net::Endpoint &from, net::WireKind opening, std::span<const std::byte> datagram) {
		// **One datagram, no state, and smaller than the question.** Both are
		// `net/AGENTS.md`'s rules for answering a stranger and both survive the
		// change of transport: nothing is remembered per refusal, however many
		// arrive, and neither reply can be amplified off this port.
		Stats_.Mismatched++;

		if (opening == net::WireKind::Quic) {
			// A Version Negotiation packet. See `quic::WriteVersionNegotiation`
			// for why it is that rather than a CONNECTION_CLOSE: it needs no
			// keys, which is the whole point when the answer is "this server
			// does not do QUIC".
			std::array<std::byte, net::quic::VERSION_NEGOTIATION_BYTES> packet{};
			const size_t written = net::quic::WriteVersionNegotiation(datagram, packet);
			if (written > 0) {
				Transport_->Send(from, std::span<const std::byte>(packet).first(written));
			}
			return;
		}

		// The datagram stack's own refusal, on its own handshake channel, saying
		// which wire this server does answer - so the client tries the right one
		// next rather than the next one in a list.
		replication::Refusal refusal;
		refusal.Wire = net::WireKind::Quic;
		Frame(Reply, refusal);
		if (!Reply.empty()) {
			Transport_->Send(from, Reply);
		}
	}

	void Listener::SetIdentity(const assets::SigningKey *key) {
		Identity = key;
	}

	void Listener::SetClientPolicy(std::function<bool(ClientId, const assets::PublicKey &)> policy) {
		ClientPolicy = std::move(policy);
	}

	void Listener::SetWithheld(std::function<bool(ClientId)> withheld) {
		Withheld = std::move(withheld);
	}

	void Listener::RequireClientIdentity(bool required) {
		RequireIdentity = required;
	}

	std::optional<assets::PublicKey> Listener::IdentityOf(ClientId client) const {
		for (const Peer &peer : Peers) {
			if (peer.Client == client) {
				return peer.Identity;
			}
		}
		return std::nullopt;
	}

	void Listener::SetAdmission(AdmissionPolicy policy) {
		Policy = std::move(policy);
	}

	void Listener::OnUserMessage(std::function<void(ClientId, std::span<const std::byte>)> handler) {
		UserMessages = std::move(handler);
	}

	bool Listener::SendTo(ClientId client, std::span<const std::byte> message, double nowSeconds) {
		for (Peer &peer : Peers) {
			if (!(peer.Client == client) || peer.Wire == nullptr) {
				continue;
			}
			core::ByteWriter writer;
			User payload;
			payload.Bytes.assign(message.begin(), message.end());
			WriteMessage(writer, payload);
			return peer.Send(writer.Bytes(), nowSeconds);
		}
		return false;
	}

	bool Listener::SendAfterWorld(ClientId client, std::span<const std::byte> message, double nowSeconds) {
		const std::optional<uint64_t> stamp = Authority_.MessageStamp(client, message.size());
		if (!stamp) return false;
		const auto peer = std::ranges::find(Peers, client, &Peer::Client);
		if (peer == Peers.end() || peer->Wire == nullptr) return false;
		core::ByteWriter writer;
		User payload;
		payload.Bytes.assign(message.begin(), message.end());
		payload.After = *stamp;
		WriteMessage(writer, payload);
		if (!peer->Send(writer.Bytes(), nowSeconds)) return false;
		Authority_.NoteMessage(client, *stamp, message.size());
		return true;
	}

	bool Listener::SetSimulatedLatency(ClientId client, double milliseconds) {
		for (Peer &peer : Peers) {
			if (peer.Client == client && peer.Wire != nullptr) {
				peer.Wire->SetSimulatedLatency(milliseconds);
				return true;
			}
		}
		return false;
	}

	size_t Listener::Broadcast(std::span<const std::byte> message, double nowSeconds, ClientId except) {
		// Encoded once for everybody. The envelope is the same bytes whoever it
		// goes to, and re-encoding per client would be the same work done once
		// per person in the session.
		core::ByteWriter writer;
		User payload;
		payload.Bytes.assign(message.begin(), message.end());
		WriteMessage(writer, payload);

		size_t taken = 0;
		for (Peer &peer : Peers) {
			if (peer.Wire == nullptr || peer.Client == except) {
				continue;
			}
			if (peer.Send(writer.Bytes(), nowSeconds)) {
				taken++;
			}
		}
		return taken;
	}

	bool Listener::BroadcastEntityState(
		const ecs::Store &store,
		ecs::Entity entity,
		std::span<const std::byte> message,
		double nowSeconds,
		uint64_t publication
	) {
		core::ByteWriter writer;
		User payload;
		payload.Bytes.assign(message.begin(), message.end());
		WriteMessage(writer, payload);
		bool accepted = true;
		const core::Name world(store.Name());
		for (Peer &peer : Peers) {
			if (!peer.Wire || !peer.Wire->Carrying() || !Authority_.Interested(peer.Client, entity, store))
				continue;
			Peer::EntityStateReceipt *receipt = nullptr;
			if (publication != 0) {
				for (size_t index = 0; index < peer.EntityStateReceiptCount; ++index) {
					auto &held = peer.EntityStateReceipts[index];
					if (held.World == world && held.Entity == entity) {
						receipt = &held;
						break;
					}
				}
				if (receipt && receipt->Publication == publication) continue;
				if (!receipt) {
					for (size_t index = 0; index < peer.EntityStateReceiptCount; ++index) {
						auto &held = peer.EntityStateReceipts[index];
						if (held.World == world &&
							(!store.Alive(held.Entity) || held.Publication != publication)) {
							receipt = &held;
							break;
						}
					}
					if (!receipt && peer.EntityStateReceiptCount < peer.EntityStateReceipts.size())
						receipt = &peer.EntityStateReceipts[peer.EntityStateReceiptCount++];
					if (!receipt) {
						accepted = false;
						continue;
					}
					*receipt = {world, entity, 0};
				}
			}
			if (peer.Send(writer.Bytes(), nowSeconds)) {
				if (receipt) *receipt = {world, entity, publication};
			} else {
				accepted = false;
			}
		}
		return accepted;
	}

	void
	Listener::SetForeign(std::function<bool(std::span<const std::byte>, const net::Endpoint &)> handler) {
		Foreign = std::move(handler);
	}

	void Listener::Greet(const net::Endpoint &from, std::span<const std::byte> datagram, double nowSeconds) {
		core::ByteReader reader(datagram);
		const std::optional<net::Packet::Inbound> packet = net::Packet::Read(reader);
		if (!packet.has_value()) {
			Stats_.Refused++;
			return;
		}

		core::ByteReader body(packet->Payload);
		Admission message;
		if (!ReadAdmission(body, message)) {
			Stats_.Refused++;
			return;
		}

		if (Peer *peer = Find(from); peer != nullptr) {
			Repeat(*peer, message);
			return;
		}

		switch (message.Kind) {
		case AdmissionKind::Hello:
			Challenge(from, message.Hello, nowSeconds);
			return;

		case AdmissionKind::Answer:
			Accept(from, message.Answer, nowSeconds);
			return;

		case AdmissionKind::Challenge:
		case AdmissionKind::Welcome:
		case AdmissionKind::Refuse:
			// All three are a server's to send. One arriving here is a client
			// pretending to be one, or a reflected copy of this listener's own
			// answer.
			Stats_.Refused++;
			return;
		}

		Stats_.Refused++;
	}

	void Listener::Challenge(const net::Endpoint &from, const replication::Hello &hello, double nowSeconds) {
		if (!Cookie_.has_value()) {
			Stats_.Refused++;
			return;
		}

		replication::Challenge reply;
		reply.Cookie = Cookie_->Issue(nowSeconds, from, hello.PublicKey);

		Frame(Reply, reply);
		Transport_->Send(from, Reply);
		Stats_.Challenged++;
	}

	void Listener::Accept(const net::Endpoint &from, const replication::Answer &answer, double nowSeconds) {
		if (!Cookie_.has_value()) {
			Stats_.Refused++;
			return;
		}

		if (!Cookie_->Answers(nowSeconds, from, answer.PublicKey, answer.Cookie)) {
			Stats_.Refused++;
			return;
		}

		if (Peers.size() >= Settings.MaximumClients) {
			Stats_.Turned++;
			return;
		}

		if (Policy && !Policy(Applicant{from, Peers.size(), nowSeconds})) {
			Stats_.Rejected++;
			return;
		}

		std::optional<net::Handshake> exchange = net::Handshake::Begin(net::HandshakeRole::Responder);
		if (!exchange.has_value() || !exchange->Consume(answer.PublicKey)) {
			Stats_.Refused++;
			return;
		}

		Welcome welcome;
		const std::span<const std::byte> mine = exchange->Message();
		std::copy(mine.begin(), mine.end(), welcome.PublicKey.begin());

		std::optional<net::Handshake::Session> keys = exchange->TakeKeys();
		if (!keys.has_value()) {
			Stats_.Refused++;
			return;
		}

		const auto transcript = AdmissionTranscript(answer.PublicKey, welcome.PublicKey, answer.Cookie);
		const std::optional<net::Cipher::Sealed> sealed = keys->Sending.Seal({}, transcript);
		if (!sealed.has_value() || sealed->Bytes.size() != welcome.Confirmation.size()) {
			Stats_.Refused++;
			return;
		}

		welcome.Counter = sealed->Counter;
		std::copy(sealed->Bytes.begin(), sealed->Bytes.end(), welcome.Confirmation.begin());

		if (Identity != nullptr) {
			const assets::SignatureBytes signature = Identity->SignSessionTranscript(transcript);
			for (size_t index = 0; index < signature.Value.size(); index++) {
				welcome.Identity[index] = static_cast<std::byte>(signature.Value[index]);
			}
		}

		Peer peer;
		peer.Where = from;
		peer.PublicKey = answer.PublicKey;
		peer.Client = Authority_.Admit();

		auto session = std::make_unique<Session>(
			*Transport_, from, net::ConnectionId{NextConnection++, 1}, nowSeconds, Settings.Session
		);
		session->Link().CompleteHandshake(nowSeconds);
		session->SetBinding(transcript);

		if (!session->AdoptKeys(std::move(*keys))) {
			Authority_.Remove(peer.Client);
			Stats_.Refused++;
			return;
		}
		peer.Wire = std::move(session);
		peer.Announced = true;

		Frame(peer.Welcome, welcome);
		if (peer.Welcome.empty()) {
			Authority_.Remove(peer.Client);
			Stats_.Refused++;
			return;
		}

		Transport_->Send(from, peer.Welcome);

		const ClientId admitted = peer.Client;
		Peers.push_back(std::move(peer));
		Stats_.Admitted++;

		ENGINE_INFO("replication: admitted {} ({} connected)", from.Text(), Peers.size());

		// After the peer is in the list, so a handler that asks this listener
		// about the client it was just handed gets an answer.
		if (Admitted_) {
			Admitted_(admitted);
		}
	}

	void Listener::Repeat(Peer &peer, const Admission &message) {
		if (message.Kind != AdmissionKind::Answer || message.Answer.PublicKey != peer.PublicKey) {
			Stats_.Refused++;
			return;
		}

		Transport_->Send(peer.Where, peer.Welcome);
	}

	void Listener::Drop(size_t index) {
		// **Before the handle is retired**, so a host can still use it to find
		// whatever it hung off this client - the `Player` instance, most
		// obviously, which has to be destroyed rather than leaked.
		if (Dropped_) {
			Dropped_(Peers[index].Client);
		}

		Authority_.Remove(Peers[index].Client);

		ENGINE_INFO("replication: dropped {} ({} connected)", Peers[index].Where.Text(), Peers.size() - 1);

		Peers[index] = std::move(Peers.back());
		Peers.pop_back();
		Stats_.Dropped++;
	}

	void Listener::Disconnect(ClientId client, double nowSeconds) {
		const auto found = std::ranges::find(Peers, client, &Peer::Client);
		if (found == Peers.end()) return;
		found->Wire->Disconnect(nowSeconds);
		Drop(static_cast<size_t>(found - Peers.begin()));
	}

	void Listener::DisconnectAll(double nowSeconds) {
		while (!Peers.empty()) {
			Peers.back().Wire->Disconnect(nowSeconds);
			Drop(Peers.size() - 1);
		}
	}

	void Listener::OnAdmitted(std::function<void(ClientId)> handler) {
		Admitted_ = std::move(handler);
	}

	void Listener::OnDropped(std::function<void(ClientId)> handler) {
		Dropped_ = std::move(handler);
	}

	void Listener::ApplyOwnedState(ecs::Store &store) {
		for (const Peer &peer : Peers) {
			Authority_.ApplySubmitted(peer.Client, store);
		}
	}

	void Listener::Deliver(Peer &peer) {
		for (const std::vector<std::byte> &message : peer.Wire->Inbound()) {
			peer.Received.Count(message);
			// **Routed before the authority sees it.** A user message is
			// not this module's, and handing one to `Authority::Receive`
			// parses fine and then falls off the end of its switch - so the
			// message would look delivered while a refusal counter an
			// operator reads climbed.
			if (PeekMessageKind(message) == MessageKind::User) {
				if (UserMessages) {
					core::ByteReader reader(message);
					Message read;
					if (ReadMessage(reader, read, MessageNames::Known)) {
						UserMessages(peer.Client, read.User.Bytes);
					}
				}
				continue;
			}
			Authority_.Receive(peer.Client, message);
		}
		peer.Wire->ClearInbound();
	}

	void Listener::Announce(Peer &peer) {
		// **Once the handshake is behind it and not before.** A QUIC connection
		// exists before it is authenticated, and telling a host it has a player
		// at that point is a player that vanishes when the handshake fails.
		if (peer.Announced || !peer.Wire->Carrying()) {
			return;
		}
		peer.Announced = true;
		Stats_.Admitted++;

		ENGINE_INFO("replication: admitted {} ({} connected)", peer.Where.Text(), Peers.size());
		if (Admitted_) {
			Admitted_(peer.Client);
		}
	}

	void Listener::Arrive(const net::Endpoint &from, std::span<const std::byte> datagram, double nowSeconds) {
		// Somebody opening a connection. `Route` has already had this datagram
		// and did not claim it, and `net::WireOf` said it is an Initial packet -
		// so what is left is standing a connection up. That is state for a sender
		// who has proved nothing, so only a few are allowed at once; past that
		// the answer is a Retry, which costs this end zero bytes.
		if (Peers.size() >= Settings.MaximumClients) {
			Stats_.Turned++;
			return;
		}

		std::optional<net::quic::RetryAnswer> retried;
		if (Cookie_.has_value()) {
			retried = net::quic::AnswersRetry(datagram, from, nowSeconds, *Cookie_);
		}
		const auto unproven = std::ranges::count_if(Peers, [](const Peer &peer) {
			return peer.Quic != nullptr && !peer.Announced;
		});
		if (!retried.has_value() && static_cast<size_t>(unproven) >=
										std::min(MAXIMUM_UNPROVEN_HANDSHAKES, Settings.MaximumClients / 4)) {
			std::array<std::byte, net::quic::RETRY_BYTES> packet{};
			const size_t written =
				Cookie_.has_value() ? net::quic::WriteRetry(datagram, from, nowSeconds, *Cookie_, packet) : 0;
			if (written == 0) {
				Stats_.Refused++;
				return;
			}
			Transport_->Send(from, std::span<const std::byte>(packet).first(written));
			Stats_.Challenged++;
			return;
		}

		if (Policy && !Policy(Applicant{from, Peers.size(), nowSeconds})) {
			Stats_.Rejected++;
			return;
		}

		std::unique_ptr<QuicSession> session =
			QuicSession::Accept(*Transport_, from, datagram, nowSeconds, Settings.Quic, retried);
		if (session == nullptr) {
			Stats_.Refused++;
			return;
		}

		Peer peer;
		peer.Where = from;
		peer.Quic = session.get();
		peer.Client = Authority_.Admit();
		peer.Wire = std::move(session);

		Peers.push_back(std::move(peer));
		Deliver(Peers.back());
		Announce(Peers.back());
	}

	void Listener::Poll(double nowSeconds) {
		ENGINE_PROFILE_CAT("Listener::Poll", core::ProfileCategory::Network);

		for (size_t taken = 0; taken < net::Transport::MAXIMUM_DATAGRAMS_PER_POLL; ++taken) {
			const net::Transport::Inbound inbound = Transport_->Receive(Datagram);
			if (inbound.Status != net::TransportStatus::Ok) {
				break;
			}

			// Before the handshake check and before the source check. A
			// rendezvous message comes from a coordination point this listener
			// has never heard of and would otherwise be counted as a refusal.
			if (Foreign && Foreign(Datagram, inbound.From)) {
				continue;
			}

			// **Before the discriminator, because a 1-RTT packet cannot be
			// told apart by its first byte and does not need to be.** It
			// belongs to a connection and carries the id of one, so it is
			// routed rather than classified - see `net::WireOf` for the bit
			// positions and for why that leaves the two *opening* forms
			// unambiguous.
			if (net::Serves(Settings.Wire, net::WireKind::Quic) && Route(Datagram, nowSeconds)) {
				continue;
			}

			const std::optional<net::WireKind> opening = net::WireOf(Datagram);
			if (!opening.has_value()) {
				Stats_.Refused++;
				continue;
			}

			if (*opening == net::WireKind::Quic) {
				if (!net::Serves(Settings.Wire, net::WireKind::Quic)) {
					Refuse(inbound.From, net::WireKind::Quic, Datagram);
					continue;
				}
				Arrive(inbound.From, Datagram, nowSeconds);
				continue;
			}

			if (net::Packet::PeekChannel(Datagram) == net::ChannelKind::Handshake) {
				if (!net::Serves(Settings.Wire, net::WireKind::Datagram)) {
					Refuse(inbound.From, net::WireKind::Datagram, Datagram);
					continue;
				}
				Greet(inbound.From, Datagram, nowSeconds);
				continue;
			}

			// A payload packet. **Not answered with a refusal even when this
			// listener does not serve the stack**: a refusal is owed to
			// somebody trying to connect, and a payload packet from a peer that
			// is not in the table is a stale link or a probe.
			Peer *peer = Find(inbound.From);
			if (peer == nullptr) {
				Stats_.Refused++;
				continue;
			}

			peer->Wire->Receive(Datagram, nowSeconds);
			Deliver(*peer);
		}
	}

	size_t Listener::Flush(double nowSeconds) {
		size_t busy = 0;
		for (Peer &peer : Peers) {
			if (peer.Wire != nullptr && peer.Wire->Flush(nowSeconds) > 0) {
				busy++;
			}
		}
		return busy;
	}

	void Listener::Advance(double nowSeconds) {
		ENGINE_PROFILE_CAT("Listener::Advance", core::ProfileCategory::Network);

		for (size_t index = Peers.size(); index > 0; index--) {
			Peer &peer = Peers[index - 1];
			peer.Wire->Advance(nowSeconds);

			// **Right after the budget is reset, because that is where the
			// number is decided.** The allowance is a function of one tick's
			// worth of observation, and reading it anywhere else in the tick
			// reads whatever is left of it rather than what it was.
			//
			// No reordering was needed to make this current: `Advance` runs
			// after `Publish`, so what the next `Publish` reads is the allowance
			// this tick's observations produced. See `Authority::SetAllowance`.
			Authority_.SetAllowance(
				peer.Client, peer.Wire->SendAllowanceBytes(), peer.Wire->JoinAllowanceBytes()
			);

			// A QUIC peer may finish its handshake on a tick where nothing
			// arrived, since its own timers are what drive the last flight.
			Announce(peer);
			Deliver(peer);

			if (!peer.Wire->Live()) {
				Drop(index - 1);
			}
		}
	}

	void Listener::Publish(ecs::Store &store, uint64_t tick, double nowSeconds) {
		Authority_.Publish(store, tick);
		Offered += Authority_.Stats().Offered;

		// **One span for every peer's sending rather than one per peer.**
		// `FrameGraph::MAXIMUM_SPANS` is 4096 and a span per client would spend
		// most of it on a two-hundred-client host, so the frame that a
		// flamegraph is of would be the frame the instrumentation overflowed.
		// What a reader wants here is the split between building a tick and
		// putting it on the wire, and that is two spans whatever the client
		// count.
		ENGINE_PROFILE_CAT("Listener::Send", core::ProfileCategory::Network);

		if (Departures.size() < Peers.size()) Departures.resize(Peers.size());
		for (size_t index = 0; index < Peers.size(); index++) {
			// **The identity gate, and it is here rather than in `Accept`.** A
			// claim arrives *after* admission - `SetIdentityCheck` is what fills
			// `Peer::Identity`, and it runs on a message the client sends once
			// the session exists. Refusing at admission would refuse everybody,
			// because nobody has proved anything yet at that point.
			//
			// So the gate is on what a peer is *given*: an unidentified client
			// holds a session and receives no world state. It still ages out
			// through `Advance`'s ordinary link timeout if it never identifies,
			// which is why this needs no deadline of its own.
			const Peer &peer = Peers[index];
			Departure &departure = Departures[index];
			departure.Messages = Authority_.Outgoing(peer.Client);
			departure.Held =
				(RequireIdentity && !peer.Identity.has_value()) || (Withheld && Withheld(peer.Client));
			departure.Refused.clear();
			departure.Unreliable.clear();
		}

		// **Framing and sealing run for several clients at once.** They are most
		// of what a client costs here, and a QUIC session keeps its keys, its
		// packet numbers and its packets to itself. A datagram session sends as
		// it is offered to, so it waits for the pass below.
		constexpr size_t WORTH_SHARING = 2;
		parallel::Jobs::For(
			Peers.size(),
			1,
			[this, nowSeconds](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++)
					if (Peers[index].Quic != nullptr) Offer(Peers[index], Departures[index], nowSeconds);
			},
			WORTH_SHARING
		);

		// The socket has one owner, and so has the authority. In the order of
		// `Peers`, whoever finished first above.
		for (size_t index = 0; index < Peers.size(); index++) {
			Peer &peer = Peers[index];
			Departure &departure = Departures[index];
			if (peer.Quic == nullptr) Offer(peer, departure, nowSeconds);
			for (const size_t refused : departure.Refused)
				Authority_.Unsent(peer.Client, refused);
			peer.Wire->SendWritten(nowSeconds);

			// A path that would not take the tail of the tick refused it, though
			// only once it was asked to carry it.
			std::vector<size_t> &unreliable = departure.Unreliable;
			for (size_t dropped = peer.Wire->DroppedAtFlush(); dropped > 0 && !unreliable.empty();
				 dropped--) {
				Authority_.Unsent(peer.Client, unreliable.back());
				unreliable.pop_back();
			}
			departure.Messages = {};
		}
	}

	void Listener::Offer(Peer &peer, Departure &departure, double nowSeconds) {
		for (size_t index = 0; index < departure.Messages.size(); index++) {
			const std::vector<std::byte> &message = departure.Messages[index];
			// Publishing has already advanced the authority's cursors. Every
			// withheld message goes back, or a world that existed before the
			// identity claim is silently consumed and never reaches this peer.
			if (departure.Held || !peer.Send(message, nowSeconds)) {
				departure.Refused.push_back(index);
				continue;
			}
			const auto kind = PeekMessageKind(message);
			if (kind && !QuicRouteFor(*kind).Reliable) departure.Unreliable.push_back(index);
		}
		peer.Wire->Write(nowSeconds);
	}

	bool Listener::Peer::Send(std::span<const std::byte> message, double nowSeconds) {
		if (!Wire->Send(message, nowSeconds)) return false;
		Sent.Count(message);
		return true;
	}

	std::vector<Listener::ClientLink> Listener::Links() const {
		std::vector<ClientLink> links;
		links.reserve(Peers.size());
		for (const Peer &peer : Peers)
			links.push_back({peer.Client, peer.Where, peer.Wire->LinkStats(), peer.Sent, peer.Received});
		return links;
	}

	size_t Listener::Carrying() const {
		size_t ready = 0;
		for (const Peer &peer : Peers) {
			if (peer.Wire != nullptr && peer.Wire->Carrying()) {
				ready++;
			}
		}
		return ready;
	}

	std::vector<Listener::Submission> Listener::Inputs() const {
		std::vector<Submission> submissions;
		submissions.reserve(Peers.size());

		for (const Peer &peer : Peers) {
			const std::span<const Input> inputs = Authority_.Inputs(peer.Client);
			if (!inputs.empty()) {
				submissions.push_back(Submission{peer.Client, inputs});
			}
		}
		return submissions;
	}

	float Listener::RoundTripMilliseconds(ClientId client) const {
		for (const Peer &peer : Peers) {
			if (peer.Client == client && peer.Wire != nullptr) {
				return peer.Wire->RoundTripMilliseconds();
			}
		}
		return 0.0f;
	}

	void Listener::ClearInputs() {
		for (const Peer &peer : Peers) {
			Authority_.ClearInputs(peer.Client);
		}
	}
}
