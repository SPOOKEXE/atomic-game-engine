// The device bridge's socket half. The way it is polled is `Server.cpp`'s: asio with
// no thread, one `poll` per frame, and so nothing to wake or join at the end.

#include <engine/control/DeviceBridge.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <asio.hpp>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace engine::control {
	namespace {
		// Answers a client has not read. Past this it is not listening, and it is cut.
		constexpr size_t MAX_BRIDGE_OUTGOING = 64u * 1024u;
		constexpr size_t BRIDGE_READ_BYTES = 16u * 1024u;
		constexpr size_t SHORTEST_BRIDGE_TOKEN = 16;

		// Compares without telling by its time how much was right.
		bool SameToken(std::string_view given, std::string_view wanted) {
			unsigned int different = given.size() == wanted.size() ? 0u : 1u;
			for (size_t index = 0; index < given.size(); index++) {
				different |= static_cast<unsigned int>(
					static_cast<unsigned char>(given[index]) ^
					static_cast<unsigned char>(wanted[index % wanted.size()])
				);
			}
			return different == 0;
		}

		std::string NewToken() {
			std::random_device random;
			std::string token;
			for (int word = 0; word < 4; word++) {
				const auto bits = static_cast<uint32_t>(random());
				for (int nibble = 0; nibble < 8; nibble++)
					token += "0123456789abcdef"[(bits >> (nibble * 4)) & 15u];
			}
			return token;
		}

		std::optional<std::string> ReadToken(const std::filesystem::path &path) {
			std::ifstream file(path, std::ios::binary);
			std::string token;
			if (!file || !std::getline(file, token)) return std::nullopt;
			if (!token.empty() && token.back() == '\r') token.pop_back();
			return token;
		}

		// Writes the token to a new file that nobody else can open.
		bool WriteToken(const std::filesystem::path &path, const std::string &token) {
			std::error_code failed;
			// A name that is there already may be somebody else's link.
			std::filesystem::remove(path, failed);
			const std::string text = token + '\n';
#if defined(_WIN32)
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file << text;
			return static_cast<bool>(file.flush());
#else
			// Private from the moment it exists: a mode set later leaves a moment in which
			// another user may open it and keep it open.
			const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			if (file < 0) return false;
			const bool written = ::write(file, text.data(), text.size()) == static_cast<ssize_t>(text.size());
			return ::close(file) == 0 && written;
#endif
		}
	}

	std::filesystem::path DefaultDeviceTokenPath(uint16_t port) {
#if defined(_WIN32)
		constexpr const char *PRIVATE_FOLDER = "LOCALAPPDATA";
#elif defined(__APPLE__)
		constexpr const char *PRIVATE_FOLDER = "TMPDIR";
#else
		constexpr const char *PRIVATE_FOLDER = "XDG_RUNTIME_DIR";
#endif
		// arch-waiver environment-read: the system's private folder for this user
		const char *folder = std::getenv(PRIVATE_FOLDER);
		if (folder == nullptr || *folder == '\0') return {};
		return std::filesystem::path(folder) / ("atomic-devices-" + std::to_string(port) + ".token");
	}

	struct DeviceBridge::Impl {
		using Tcp = asio::ip::tcp;

		struct Client {
			explicit Client(Tcp::socket socket) : Socket(std::move(socket)) {}

			Tcp::socket Socket;
			std::array<char, BRIDGE_READ_BYTES> Chunk{};
			std::string Incoming;
			// The write under way, which asio reads from, and what waits behind it.
			std::string Writing;
			std::string Outgoing;
			// Read and not delivered, in the order they came: samples and ends.
			std::deque<script::DeviceFeedLine> Waiting;
			// The last refusal told for each source, so that a stream of bad samples is
			// answered once and not once each.
			std::map<std::string, scene::VirtualDeviceRefusal, std::less<>> Told;
			std::string Name;
			std::string Session;
			// When it connected, and when it began to close.
			std::optional<double> Since;
			std::optional<double> ClosingSince;
			bool Welcome = false;
			bool Reading = false;
			// No more is read. What was read is still delivered.
			bool Ended = false;
			// Closed once the last answer is out.
			bool Closing = false;
		};
		using ClientRef = std::shared_ptr<Client>;

		asio::io_context Context;
		std::unique_ptr<Tcp::acceptor> Acceptor;
		std::vector<ClientRef> Clients;
		std::string Token;
		std::filesystem::path TokenPath;
		bool OwnsToken = false;
		uint16_t Bound = 0;
		uint64_t Sessions = 0;
		DeviceBridgeStatistics Counts;

		void Accept() {
			Acceptor->async_accept([this](const asio::error_code &failed, Tcp::socket socket) {
				if (failed) return;
				asio::error_code ignored;
				if (Clients.size() >= MAX_DEVICE_BRIDGE_CLIENTS) {
					socket.close(ignored);
					ENGINE_WARN("devices: refused a connection, {} are open", Clients.size());
				} else {
					socket.set_option(Tcp::no_delay(true), ignored);
					Clients.push_back(std::make_shared<Client>(std::move(socket)));
				}
				Accept();
			});
		}

		// Reads on while there is room for what a line may hold.
		void Read(const ClientRef &client) {
			if (client->Reading || client->Ended || client->Waiting.size() >= MAX_DEVICE_BRIDGE_WAITING)
				return;
			client->Reading = true;
			client->Socket.async_read_some(
				asio::buffer(client->Chunk), [this, client](const asio::error_code &failed, size_t count) {
					client->Reading = false;
					if (failed) {
						client->Ended = true;
						client->Closing = true;
						return;
					}
					client->Incoming.append(client->Chunk.data(), count);
					Split(*client);
				}
			);
		}

		// Takes whole lines off the front until the client has enough waiting.
		void Split(Client &client) {
			size_t from = 0;
			while (!client.Ended && client.Waiting.size() < MAX_DEVICE_BRIDGE_WAITING) {
				const size_t end = client.Incoming.find('\n', from);
				if (end == std::string::npos) {
					if (client.Incoming.size() - from > script::MAX_DEVICE_FEED_LINE)
						Refuse(client, "the line is longer than 65536 bytes");
					break;
				}
				std::string_view line(client.Incoming.data() + from, end - from);
				from = end + 1;
				if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
				if (!line.empty()) Take(client, line);
			}
			client.Incoming.erase(0, from);
		}

		void Take(Client &client, std::string_view line) {
			script::DeviceFeedLine message;
			std::string reason;
			if (!script::ReadDeviceFeedLine(line, message, reason)) {
				Refuse(client, reason);
				return;
			}
			auto *hello = std::get_if<script::DeviceFeedHello>(&message);
			if (client.Welcome == (hello != nullptr)) {
				Refuse(
					client, client.Welcome ? "a connection says hello once" : "the first message is hello"
				);
				return;
			}
			if (hello != nullptr) {
				if (!SameToken(hello->Token, Token)) {
					Refuse(client, "the token is wrong");
					return;
				}
				client.Welcome = true;
				client.Name = std::move(hello->Name);
				client.Session = "bridge-" + std::to_string(++Sessions);
				Say(client,
					{{"type", "welcome"},
					 {"version", script::DEVICE_FEED_VERSION},
					 {"session", client.Session},
					 {"line_bytes", script::MAX_DEVICE_FEED_LINE}});
				ENGINE_INFO("devices: '{}' connected as {}", client.Name, client.Session);
			} else {
				client.Waiting.push_back(std::move(message));
			}
		}

		// Tells a client what was wrong and closes it. A producer that sends something
		// else than it means to is not worth guessing about.
		void Refuse(Client &client, std::string_view reason) {
			Counts.Malformed++;
			ENGINE_WARN("devices: closed {}: {}", client.Welcome ? client.Session : "a connection", reason);
			Say(client, {{"type", "error"}, {"reason", reason}});
			client.Ended = true;
			client.Closing = true;
		}

		void Say(Client &client, const nlohmann::json &answer) {
			// A producer's own bytes may be in the answer.
			std::string line = answer.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
			if (client.Outgoing.size() + line.size() > MAX_BRIDGE_OUTGOING) {
				client.Ended = true;
				client.Closing = true;
				client.Outgoing.clear();
				return;
			}
			client.Outgoing += line;
			client.Outgoing += '\n';
		}

		void Write(const ClientRef &client) {
			if (!client->Writing.empty() || client->Outgoing.empty()) return;
			client->Writing.swap(client->Outgoing);
			asio::async_write(
				client->Socket,
				asio::buffer(client->Writing),
				[client](const asio::error_code &failed, size_t) {
					client->Writing.clear();
					if (!failed) return;
					client->Outgoing.clear();
					client->Ended = true;
					client->Closing = true;
				}
			);
		}

		void Close(Client &client) {
			asio::error_code ignored;
			client.Socket.shutdown(Tcp::socket::shutdown_both, ignored);
			client.Socket.close(ignored);
		}

		void Drop() {
			for (const ClientRef &client : Clients)
				Close(*client);
			// The cancelled reads and writes let go of their clients here.
			Context.restart();
			Context.poll();
			for (const ClientRef &client : Clients)
				if (client->Welcome) Gone.push_back(client->Session);
			Clients.clear();
		}

		// Sessions that ended and whose devices have not been told.
		std::vector<std::string> Gone;
		// The world `Serve` fed last.
		world::WorldId Served;
	};

	DeviceBridge::DeviceBridge() : State(std::make_unique<Impl>()) {}

	DeviceBridge::~DeviceBridge() {
		Stop();
	}

	bool DeviceBridge::Start(const DeviceBridgeOptions &options, std::string &failure) {
		if (Running()) return true;
		Impl &state = *State;
		auto acceptor = std::make_unique<Impl::Tcp::acceptor>(state.Context);
		asio::error_code failed;
		const Impl::Tcp::endpoint local(asio::ip::address_v4::loopback(), options.Port);
		(void)acceptor->open(local.protocol(), failed);
#if !defined(_WIN32)
		// Windows reads this option as leave to share a port that is in use.
		if (!failed) (void)acceptor->set_option(Impl::Tcp::acceptor::reuse_address(true), failed);
#endif
		if (!failed) (void)acceptor->bind(local, failed);
		if (!failed) (void)acceptor->listen(asio::socket_base::max_listen_connections, failed);
		if (failed) {
			failure =
				"could not listen on 127.0.0.1:" + std::to_string(options.Port) + ": " + failed.message();
			return false;
		}
		const uint16_t port = acceptor->local_endpoint().port();

		state.TokenPath = options.TokenFile.empty() ? DefaultDeviceTokenPath(port) : options.TokenFile;
		if (state.TokenPath.empty()) {
			failure = "this system names no private folder for the token, so name a file for it";
			return false;
		}
		state.OwnsToken = false;
		const auto kept = options.TokenFile.empty() ? std::nullopt : ReadToken(state.TokenPath);
		if (kept && !kept->empty()) {
			if (kept->size() < SHORTEST_BRIDGE_TOKEN || kept->size() > script::MAX_DEVICE_FEED_TOKEN) {
				failure = "the token in '" + state.TokenPath.string() + "' is not 16 to 128 bytes long";
				return false;
			}
			state.Token = *kept;
		} else {
			state.Token = NewToken();
			if (!WriteToken(state.TokenPath, state.Token)) {
				failure = "could not write the token to '" + state.TokenPath.string() + "'";
				return false;
			}
			state.OwnsToken = true;
		}

		state.Bound = port;
		state.Acceptor = std::move(acceptor);
		state.Context.restart();
		state.Accept();
		ENGINE_INFO("devices: listening on 127.0.0.1:{}, token in {}", port, state.TokenPath.string());
		return true;
	}

	void DeviceBridge::Stop() {
		Impl &state = *State;
		if (state.Acceptor == nullptr) return;
		asio::error_code ignored;
		state.Acceptor->close(ignored);
		state.Drop();
		state.Acceptor.reset();
		state.Bound = 0;
		if (state.OwnsToken) {
			std::error_code failed;
			std::filesystem::remove(state.TokenPath, failed);
			state.OwnsToken = false;
		}
		state.Token.clear();
	}

	bool DeviceBridge::Running() const {
		return State->Acceptor != nullptr;
	}

	uint16_t DeviceBridge::Port() const {
		return State->Bound;
	}

	const std::filesystem::path &DeviceBridge::TokenFile() const {
		return State->TokenPath;
	}

	void DeviceBridge::Poll(double now) {
		if (!Running()) return;
		ENGINE_PROFILE_CAT("device bridge poll", core::ProfileCategory::Network);
		Impl &state = *State;
		state.Context.restart();
		// Twice, so that what a read brought in is answered in the same frame.
		for (int round = 0; round < 2; round++) {
			for (const auto &client : state.Clients) {
				// Lines that had no room last time.
				if (!client->Incoming.empty()) state.Split(*client);
				state.Read(client);
				state.Write(client);
			}
			state.Context.poll();
		}

		std::erase_if(state.Clients, [&](const Impl::ClientRef &client) {
			if (!client->Since) client->Since = now;
			if (!client->Welcome && !client->Ended && now - *client->Since > DEVICE_BRIDGE_HELLO_SECONDS)
				state.Refuse(*client, "no hello came");
			if (!client->Closing || !client->Waiting.empty()) return false;
			if (!client->ClosingSince) client->ClosingSince = now;
			// A program that does not read its last answer does not keep its place.
			const bool said = client->Outgoing.empty() && client->Writing.empty();
			if (!said && now - *client->ClosingSince <= DEVICE_BRIDGE_HELLO_SECONDS) return false;
			state.Close(*client);
			if (client->Welcome) {
				ENGINE_INFO("devices: '{}' ({}) disconnected", client->Name, client->Session);
				state.Gone.push_back(client->Session);
			}
			return true;
		});
	}

	void DeviceBridge::Deliver(ecs::Store &store) {
		Impl &state = *State;
		if (state.Clients.empty() && state.Gone.empty()) return;
		ENGINE_PROFILE_CAT("device bridge deliver", core::ProfileCategory::Network);
		for (const auto &client : state.Clients) {
			while (!client->Waiting.empty()) {
				script::DeviceFeedLine next = std::move(client->Waiting.front());
				client->Waiting.pop_front();
				if (const auto *end = std::get_if<script::DeviceFeedEnd>(&next)) {
					(void)script::EndDeviceFeed(store, client->Session, end->Source, "SourceEnded");
					continue;
				}
				script::DeviceFeedSample sample = std::move(std::get<script::DeviceFeedSample>(next));
				const std::string source = sample.Source;
				const auto sequence = sample.Sequence;
				const auto refusal = script::FeedDevice(store, std::move(sample), client->Session);
				auto told = client->Told.find(source);
				if (refusal == scene::VirtualDeviceRefusal::None) {
					state.Counts.Accepted++;
					if (told != client->Told.end()) client->Told.erase(told);
					continue;
				}
				state.Counts.Refused++;
				if (told != client->Told.end() && told->second == refusal) continue;
				// A producer that makes names up does not fill the memory with them.
				if (told == client->Told.end() && client->Told.size() >= scene::MAX_VIRTUAL_DEVICES)
					client->Told.clear();
				client->Told[source] = refusal;
				nlohmann::json answer{
					{"type", "refused"}, {"source", source}, {"reason", scene::Describe(refusal)}
				};
				if (sequence) answer["sequence"] = *sequence;
				state.Say(*client, answer);
			}
		}
		for (const std::string &session : state.Gone)
			(void)script::EndDeviceFeed(store, session, {}, "SourceLost");
		state.Gone.clear();
	}

	void DeviceBridge::Serve(world::Universe &universe, world::WorldId played, double now) {
		if (!Running()) return;
		Poll(now);
		if (State->Served.IsValid() && State->Served != played && universe.NameOf(State->Served).IsValid())
			(void)universe.Enter(State->Served, [this](ecs::Store &store) { Leave(store); });
		State->Served = played;
		if (played.IsValid()) (void)universe.Enter(played, [this](ecs::Store &store) { Deliver(store); });
	}

	void DeviceBridge::Leave(ecs::Store &store) {
		for (const auto &client : State->Clients)
			if (client->Welcome) (void)script::EndDeviceFeed(store, client->Session, {}, "SourceLost");
		for (const std::string &session : State->Gone)
			(void)script::EndDeviceFeed(store, session, {}, "SourceLost");
	}

	DeviceBridgeStatistics DeviceBridge::Statistics() const {
		DeviceBridgeStatistics counts = State->Counts;
		counts.Connected = static_cast<size_t>(
			std::count_if(State->Clients.begin(), State->Clients.end(), [](const auto &client) {
				return client->Welcome && !client->Ended;
			})
		);
		return counts;
	}
}
