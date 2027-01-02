// A web page's datagrams through a WebTransport session: the certificate, the request, and the gate that
// stands in front of a server's socket. The page here is this module's own QUIC with `RawStreams`.

#include "../src/tls/Library.hpp"
#include "../src/webtransport/Gate.hpp"
#include "../src/webtransport/Http3.hpp"

#include <engine/core/Random.hpp>
#include <engine/net/quic/Certificate.hpp>
#include <engine/net/quic/Connection.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <mbedtls/x509_crt.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.net.webtransport")
TEST_DEPENDS("engine.net.quic.connection")
TEST_DEPENDS("engine.net.transport")
TEST_DEPENDS("engine.core.random")

namespace {
	using namespace engine::net;
	using engine::core::Random;
	using Bytes = std::vector<std::byte>;

	// 2026-12-30 12:00:00.
	constexpr int64_t TODAY = 1798632000;

	std::array<std::byte, 32> Seed(uint8_t flavour = 3) {
		std::array<std::byte, 32> seed{};
		for (size_t index = 0; index < seed.size(); index++)
			seed[index] = static_cast<std::byte>(index * 11 + flavour);
		return seed;
	}

	Bytes Hex(std::string_view text) {
		Bytes bytes;
		const auto digit = [](char letter) { return letter <= '9' ? letter - '0' : letter - 'a' + 10; };
		for (size_t at = 0; at + 1 < text.size(); at += 2)
			bytes.push_back(static_cast<std::byte>(digit(text[at]) << 4 | digit(text[at + 1])));
		return bytes;
	}

	Bytes Text(std::string_view text) {
		const auto bytes = std::as_bytes(std::span(text));
		return {bytes.begin(), bytes.end()};
	}

	std::string Read(std::span<const std::byte> bytes) {
		return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
	}

	webtransport::Request Asking(std::string origin = "https://play.example.com") {
		return {"CONNECT", "webtransport", "https", "203.0.113.7:27015", "/", std::move(origin)};
	}

	// A wire that loses every datagram whose turn a seeded draw picks, whatever its size.
	class Leaky final : public Transport {
	  public:
		Leaky(std::unique_ptr<Transport> inner, float loss, uint32_t seed)
			: Inner(std::move(inner)), Loss(loss), Seed(seed) {}

		TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
			Largest = std::max(Largest, datagram.size());
			if (float(Random::Bits(Turn++, Seed) >> 8) / float(1 << 24) < Loss) return TransportStatus::Ok;
			return Inner->Send(to, datagram);
		}
		Inbound Receive(Bytes &datagram) override {
			return Inner->Receive(datagram);
		}
		Endpoint Local() const override {
			return Inner->Local();
		}
		bool Open() const override {
			return Inner->Open();
		}
		void Close() override {
			Inner->Close();
		}

		size_t Largest = 0;

	  private:
		std::unique_ptr<Transport> Inner;
		float Loss;
		uint32_t Seed;
		uint32_t Turn = 0;
	};

	struct Net {
		double Now = 1.0;
		int64_t Date = TODAY;
		std::vector<std::unique_ptr<Transport>> Ends;
		std::unique_ptr<Transport> Server;
		Leaky *ServerWire = nullptr;
		float Loss = 0.0f;

		explicit Net(size_t ends, float loss = 0.0f, size_t maximumPages = 64) : Loss(loss) {
			TransportSettings wide;
			wide.MaximumDatagram = Transport::MAXIMUM_WRAPPED_BYTES;
			Ends = MakeLoopbackTransport(ends, wide);
			for (size_t index = 0; index < Ends.size(); index++)
				Ends[index] = std::make_unique<Leaky>(std::move(Ends[index]), loss, uint32_t(index + 1));
			ServerWire = static_cast<Leaky *>(Ends[0].get());
			PageSettings settings;
			settings.Origins = {"https://play.example.com"};
			settings.MaximumPages = maximumPages;
			settings.Datagrams =
				WebTransportSettings{Seed(), [this] { return Now; }, [this] { return Date; }};
			Server = webtransport::MakeGate(std::move(Ends[0]), settings);
			REQUIRE(Server != nullptr);
		}

		// Answers everything that reached the server with itself. The senders, in order.
		std::vector<Endpoint> Echo() {
			std::vector<Endpoint> from;
			Bytes datagram;
			while (true) {
				const Transport::Inbound inbound = Server->Receive(datagram);
				if (inbound.Status != TransportStatus::Ok) return from;
				from.push_back(inbound.From);
				Server->Send(inbound.From, datagram);
			}
		}
	};

	// What a browser does for `new WebTransport(...)`.
	struct Page {
		Net &World;
		Transport &Wire;
		std::unique_ptr<quic::Connection> Session;
		int64_t Stream = -1;
		Bytes Answered;
		std::vector<Bytes> Heard;

		Page(Net &world, size_t end, const webtransport::Request &request = Asking(), uint8_t seed = 3)
			: World(world), Wire(*world.Ends[end]), Wanted(request) {
			quic::ConnectionSettings settings;
			settings.Tls.Protocol = "h3";
			settings.Tls.Certificate = quic::PageCertificate::Make(Seed(seed), world.Date);
			settings.RawStreams = true;
			Session = quic::Connection::Connect(Wire, world.Server->Local(), world.Now, settings);
			REQUIRE(Session != nullptr);
		}

		bool Opened() const {
			return Answered == webtransport::Answer(true);
		}

		void Poll() {
			if (Session->State() == quic::ConnectionState::Established && Stream < 0) {
				Stream = Session->UseTwoWayStream(0);
				if (Stream >= 0) Session->Send(0, webtransport::WriteRequest(Wanted), World.Now);
			}
			Session->Flush(World.Now);
			Bytes datagram;
			while (Wire.Receive(datagram).Status == TransportStatus::Ok)
				Session->Receive(datagram, World.Now);
			for (const quic::Arrival &arrival : Session->Inbound()) {
				if (!arrival.Reliable) {
					std::span<const std::byte> rest(arrival.Bytes);
					REQUIRE(webtransport::TakeNumber(rest) == uint64_t(Stream) / 4);
					Heard.emplace_back(rest.begin(), rest.end());
				} else if (arrival.Stream == Stream) {
					Answered.insert(Answered.end(), arrival.Bytes.begin(), arrival.Bytes.end());
				}
			}
			Session->ClearInbound();
		}

		void Say(std::span<const std::byte> datagram) {
			Bytes wrapped;
			webtransport::PutNumber(wrapped, uint64_t(Stream) / 4);
			wrapped.insert(wrapped.end(), datagram.begin(), datagram.end());
			CHECK(Session->SendUnreliable(0, wrapped, World.Now));
		}

		webtransport::Request Wanted;
	};
}

TEST_CASE(
	"a certificate for pages is the same after a restart and good for the week", "[net][webtransport]"
) {
	const auto made = quic::PageCertificate::Make(Seed(), TODAY);
	REQUIRE(made != nullptr);
	const auto again = quic::PageCertificate::Make(Seed(), made->ShownUntil() - 1);
	const auto next = quic::PageCertificate::Make(Seed(), made->ShownUntil());
	const auto other = quic::PageCertificate::Make(Seed(4), TODAY);
	REQUIRE((again != nullptr && next != nullptr && other != nullptr));
	CHECK(made->Hash() == again->Hash());
	CHECK(made->Hash() != next->Hash());
	CHECK(made->Hash() != other->Hash());

	REQUIRE(tls::LibraryFailure().empty());
	// Browsers want each length in the fewest bytes, which other readers do not ask for: here one of two
	// bytes around the whole, and one of one around what is signed.
	const std::span<const std::byte> der = made->Bytes();
	CHECK((der[1] == std::byte{0x82} && der[2] != std::byte{0}));
	CHECK((der[4] == std::byte{0x30} && der[5] == std::byte{0x81} && der[6] >= std::byte{0x80}));
	// What another X.509 reader makes of it, for every week of a few years, over the turn of 2050 too.
	for (const int64_t from : {int64_t(0), TODAY, int64_t(2524608000 - 4 * 604800)}) {
		for (int64_t week = 0; week < 12; week++) {
			const int64_t at = from + week * quic::PageCertificate::PERIOD_SECONDS;
			const auto certificate = quic::PageCertificate::Make(Seed(uint8_t(week)), at);
			REQUIRE(certificate != nullptr);
			mbedtls_x509_crt read;
			mbedtls_x509_crt_init(&read);
			REQUIRE(
				mbedtls_x509_crt_parse_der(
					&read,
					reinterpret_cast<const unsigned char *>(certificate->Bytes().data()),
					certificate->Bytes().size()
				) == 0
			);
			CHECK(read.version == 3);
			// Chrome refuses a certificate without extensions.
			CHECK(read.v3_ext.len > 0);
			const auto days = [](const mbedtls_x509_time &time) {
				const std::chrono::year_month_day date{
					std::chrono::year(time.year),
					std::chrono::month(unsigned(time.mon)),
					std::chrono::day(unsigned(time.day))
				};
				return std::chrono::sys_days(date).time_since_epoch().count();
			};
			// Browsers take two weeks and no more, and both ends of the week are inside.
			CHECK(days(read.valid_to) - days(read.valid_from) <= 14);
			CHECK(days(read.valid_from) * 86400 <= at);
			CHECK(days(read.valid_to) * 86400 > certificate->ShownUntil());
			mbedtls_x509_crt_free(&read);
		}
	}

	const Bytes content = Text("what a handshake signs");
	const Bytes signature = made->Sign(content);
	CHECK(made->Verifies(content, signature));
	CHECK_FALSE(made->Verifies(Text("something else"), signature));
	CHECK_FALSE(other->Verifies(content, signature));
	for (size_t size = 0; size < signature.size(); size++)
		CHECK_FALSE(made->Verifies(content, std::span(signature).first(size)));

	CHECK(quic::PageCertificate::Make({}, TODAY) == nullptr);
	CHECK(quic::PageCertificate::Make(Seed(), -1) == nullptr);
	CHECK(quic::PageCertificate::Make(Seed(), 253402300800) == nullptr);
}

TEST_CASE("a page's request is read however it was cut, and nothing else is one", "[net][webtransport]") {
	using webtransport::RequestReader;
	const Bytes whole = webtransport::WriteRequest(Asking());
	for (size_t cut = 1; cut <= whole.size(); cut++) {
		// A frame of a kind nobody defined comes first, as browsers send one to keep servers honest.
		Bytes stream =
			Hex("4021"
				"03"
				"616263");
		stream.insert(stream.end(), whole.begin(), whole.end());
		RequestReader reader;
		RequestReader::State state = RequestReader::State::NeedMore;
		for (std::span<const std::byte> rest(stream); !rest.empty();) {
			CHECK(state == RequestReader::State::NeedMore);
			const auto piece = rest.first(std::min(cut, rest.size()));
			state = reader.Read(piece);
			rest = rest.subspan(piece.size());
		}
		REQUIRE(state == RequestReader::State::Ready);
		CHECK(reader.Taken().Method == "CONNECT");
		CHECK(reader.Taken().Protocol == "webtransport");
		CHECK(reader.Taken().Authority == "203.0.113.7:27015");
		CHECK(reader.Taken().Origin == "https://play.example.com");
	}

	// Rows of the static table and Huffman codes, as browsers write them: `:method CONNECT`,
	// `:scheme https`, `:path /`, then `origin` by its row with a coded value.
	const Bytes coded =
		Hex("0000"
			"cf"
			"d7"
			"c1"
			"5f4b"
			"9b"
			"9d29ad171862ba07e972f91d35d055c87a6e3cd34cb108fffbff3f");
	const auto fields = webtransport::ReadFields(coded);
	REQUIRE(fields.has_value());
	CHECK(fields->Method == "CONNECT");
	CHECK(fields->Scheme == "https");
	CHECK(fields->Path == "/");
	CHECK(fields->Origin == "https://play.example.com:8443/Aa~|");

	for (const std::string_view bad : {
			 "", // no prefix
			 "0000"
			 "80",	 // a row of the dynamic table
			 "0100", // a block that waits for one
			 "0000"
			 "ff24", // row 99, past the end
			 "0000"
			 "cf"
			 "cf", // the method twice
			 "0000"
			 "5f4b"
			 "9b"
			 "9d", // a value shorter than it says
			 "0000"
			 "5f4b"
			 "81"
			 "ff", // eight ones, which end no code
			 "0000"
			 "5f4b"
			 "84"
			 "fffffffc", // the end mark inside a text
			 "0000"
			 "5f4b"
			 "7f"
			 "ffffffff7f", // a length without end
			 "0000"
			 "10", // rows added later
		 })
		CHECK_FALSE(webtransport::ReadFields(Hex(bad)).has_value());

	// Whatever a stranger sends, the answer comes inside the limit and does not depend on the cuts.
	for (uint32_t round = 0; round < 3000; round++) {
		uint32_t turn = 0;
		const auto draw = [&] { return Random::Bits(turn++, round); };
		Bytes noise = whole;
		for (uint32_t change = 0; change < 1 + round % 7; change++)
			noise[draw() % noise.size()] = static_cast<std::byte>(draw() >> 24);
		if (round % 3 == 0) noise.resize(draw() % noise.size());
		RequestReader atOnce;
		const auto expected = atOnce.Read(noise);
		RequestReader cut;
		auto state = RequestReader::State::NeedMore;
		for (std::span<const std::byte> rest(noise); !rest.empty();) {
			const auto piece = rest.first(std::min<size_t>(1 + draw() % 9, rest.size()));
			state = cut.Read(piece);
			rest = rest.subspan(piece.size());
		}
		CHECK(state == expected);
		CHECK(cut.Taken().Origin == atOnce.Taken().Origin);
	}
	RequestReader endless;
	CHECK(
		endless.Read(Bytes(webtransport::MAXIMUM_REQUEST_BYTES - 1, std::byte{0x3f})) ==
		RequestReader::State::NeedMore
	);
	CHECK(endless.Read(Bytes(9)) == RequestReader::State::Broken);

	const std::array<std::string, 1> origins{"https://play.example.com"};
	const std::array<std::string, 1> any{"*"};
	CHECK(webtransport::Admits(origins, "https://Play.Example.com"));
	CHECK_FALSE(webtransport::Admits(origins, "https://play.example.com.evil"));
	CHECK(webtransport::Admits(any, "null"));
	CHECK(webtransport::Admits(origins, ""));
}

TEST_CASE("pages and clients share a port, and datagrams cross whole under loss", "[net][webtransport]") {
	Net net(4, 0.1f);
	Page first(net, 1);
	Page second(net, 2);
	// A client of this engine on the same port: what it sends comes up untouched.
	Transport &client = *net.Ends[3];

	uint32_t fromClient = 0;
	std::vector<Endpoint> pages;
	const auto step = [&] {
		net.Now += 1.0 / 60.0;
		first.Poll();
		second.Poll();
		client.Send(net.Server->Local(), Text("plain"));
		for (const Endpoint &from : net.Echo()) {
			if (webtransport::IsBehindGate(from)) {
				if (std::ranges::find(pages, from) == pages.end()) pages.push_back(from);
			} else {
				CHECK(from == client.Local());
				fromClient++;
			}
		}
		Bytes heard;
		while (client.Receive(heard).Status == TransportStatus::Ok)
			CHECK(Read(heard) == "plain");
	};
	for (int tick = 0; tick < 600 && !(first.Opened() && second.Opened()); tick++)
		step();
	REQUIRE(first.Opened());
	REQUIRE(second.Opened());

	// The largest datagram there is, both ways, with a tenth lost each way.
	const Bytes largest(Transport::MAXIMUM_DATAGRAM_BYTES, std::byte{0x5a});
	const Bytes small = Text("second");
	for (int tick = 0; tick < 300; tick++) {
		first.Say(largest);
		second.Say(small);
		step();
	}
	for (int tick = 0; tick < 20; tick++)
		step();
	CHECK(first.Heard.size() > 200);
	CHECK(first.Heard.size() < 300);
	CHECK(second.Heard.size() > 200);
	CHECK(std::ranges::all_of(first.Heard, [&](const Bytes &heard) { return heard == largest; }));
	CHECK(std::ranges::all_of(second.Heard, [&](const Bytes &heard) { return heard == small; }));
	CHECK(fromClient > 200);
	REQUIRE(pages.size() == 2);
	CHECK(pages[0].Text().starts_with("[::ffff:0:"));

	// One past the largest is refused, and never reaches the network in pieces.
	const Bytes tooLarge(Transport::MAXIMUM_DATAGRAM_BYTES + 1);
	CHECK(net.Server->Send(pages[0], tooLarge) == TransportStatus::TooLarge);
	CHECK(net.ServerWire->Largest <= Transport::MAXIMUM_WRAPPED_BYTES);

	// More than the congestion window holds comes back as not sent.
	const std::vector<std::span<const std::byte>> flood(2000, std::span<const std::byte>(largest));
	const Transport::Handed handed = net.Server->SendAll(pages[0], flood);
	CHECK(handed.Status == TransportStatus::Full);
	CHECK(handed.Count < flood.size());

	// A page that closes is gone, and what is sent to it is lost like any datagram.
	first.Session->Close(net.Now);
	for (int tick = 0; tick < 10; tick++) {
		net.Now += 1.0 / 60.0;
		second.Poll();
		net.Echo();
	}
	second.Heard.clear();
	for (int tick = 0; tick < 30; tick++) {
		second.Say(small);
		step();
	}
	CHECK_FALSE(second.Heard.empty());
}

TEST_CASE("a page that may not connect gets no session", "[net][webtransport]") {
	Net net(5);
	Page stranger(net, 1, Asking("https://evil.example"));
	webtransport::Request get = Asking();
	get.Method = "GET";
	get.Protocol.clear();
	Page browsing(net, 2, get);
	// One that was told another server's certificate, and one that says nothing after its handshake.
	Page misled(net, 3, Asking(), 9);
	Page silent(net, 4);
	silent.Stream = 0;

	for (int tick = 0; tick < 60 * 12; tick++) {
		net.Now += 1.0 / 60.0;
		for (Page *page : {&stranger, &browsing, &misled, &silent})
			page->Poll();
		if (stranger.Stream >= 0 && stranger.Session->State() == quic::ConnectionState::Established)
			stranger.Say(Text("hello"));
		// Late packets of a connection that has ended go up as anything unknown does. No page does.
		CHECK(std::ranges::none_of(net.Echo(), webtransport::IsBehindGate));
	}
	CHECK_FALSE(stranger.Opened());
	CHECK_FALSE(browsing.Opened());
	CHECK(stranger.Heard.empty());
	for (const Page *page : {&stranger, &browsing, &misled, &silent})
		CHECK(page->Session->State() == quic::ConnectionState::Closed);
}

TEST_CASE("strangers in a crowd prove their address, and junk costs nothing", "[net][webtransport]") {
	constexpr size_t CROWD = 40;
	Net net(CROWD + 2, 0.0f, 32);
	std::vector<std::unique_ptr<Page>> crowd;
	for (size_t index = 0; index < CROWD; index++) {
		crowd.push_back(std::make_unique<Page>(net, index + 1));
		crowd.back()->Session->Flush(net.Now);
	}
	Transport &junk = *net.Ends[CROWD + 1];
	const Bytes request = webtransport::WriteRequest(Asking());
	for (uint32_t tick = 0; tick < 240; tick++) {
		net.Now += 1.0 / 60.0;
		for (const auto &page : crowd)
			page->Poll();
		// Packets that look like a browser's first, down to the version, and are not.
		for (uint32_t index = 0; index < 20; index++) {
			Bytes noise(20 + Random::Bits(index, tick) % 1232);
			for (size_t at = 0; at < noise.size(); at++)
				noise[at] = static_cast<std::byte>(Random::Bits(uint32_t(at), tick * 20 + index) >> 24);
			if (index % 2 == 0) {
				const Bytes head = Hex("c00000000108");
				std::ranges::copy(head, noise.begin());
				noise[14] = std::byte{0};
			}
			junk.Send(net.Server->Local(), noise);
		}
		// What is no page's goes up, for the listener to refuse. None of it is as large as a page's may be.
		Bytes datagram;
		while (net.Server->Receive(datagram).Status == TransportStatus::Ok)
			CHECK(datagram.size() <= Transport::MAXIMUM_DATAGRAM_BYTES);
	}
	const auto opened = std::ranges::count_if(crowd, [](const auto &page) { return page->Opened(); });
	// All that there is room for, though each came at once with the junk.
	CHECK(opened >= 24);
	CHECK(opened <= 32);

	// The certificate of the next week is shown to those who come then.
	net.Date += quic::PageCertificate::PERIOD_SECONDS;
	for (const auto &page : crowd)
		page->Session->Close(net.Now);
	for (int tick = 0; tick < 5; tick++)
		net.Echo();
	Page later(net, 1);
	for (int tick = 0; tick < 60 && !later.Opened(); tick++) {
		net.Now += 1.0 / 60.0;
		later.Poll();
		net.Echo();
	}
	CHECK(later.Opened());
}
