// The reader for HTTP answers over plain bytes. Every answer is read whole, cut
// in two at each place, and byte by byte: a server decides where its packets
// end.

#include "../src/fetch/Answer.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.net.fetch.answer")

namespace {
	using namespace engine::net::fetch;
	using State = AnswerReader::State;

	constexpr AnswerLimits LIMITS{.HeaderBytes = 512, .HeaderCount = 8, .BodyBytes = 64};

	std::span<const std::byte> AsBytes(std::string_view text) {
		return std::as_bytes(std::span(text));
	}

	// How the connection ended after the bytes.
	enum class Ending { Open, Whole, Cut };

	// What a reader made of it, as one line of text.
	std::string Verdict(const std::vector<std::string_view> &pieces, Ending ending, bool isHead) {
		AnswerReader reader(LIMITS, isHead);
		State state = State::NeedMore;
		for (const std::string_view piece : pieces) {
			state = reader.Read(AsBytes(piece));
		}
		if (state == State::NeedMore && ending != Ending::Open) {
			state = reader.End(ending == Ending::Whole);
		}
		switch (state) {
		case State::NeedMore:
			return "waiting";
		case State::Failed:
			return "failed: " + reader.Error();
		case State::Done:
			break;
		}
		const Answer answer = reader.Take();
		std::string text = std::to_string(answer.Status) + " [" + answer.Reason + "]";
		for (const auto &header : answer.Headers) {
			text += " " + header.Name + "=" + header.Value;
		}
		return text + " <" +
			   std::string(reinterpret_cast<const char *>(answer.Body.data()), answer.Body.size()) + ">";
	}

	void CheckEverySplit(
		std::string_view answer, std::string_view expected, Ending ending = Ending::Open, bool isHead = false
	) {
		INFO(answer);
		CHECK(Verdict({answer}, ending, isHead) == expected);
		std::vector<std::string_view> bytes;
		for (size_t at = 0; at < answer.size(); at++) {
			CHECK(Verdict({answer.substr(0, at), answer.substr(at)}, ending, isHead) == expected);
			bytes.push_back(answer.substr(at, 1));
		}
		CHECK(Verdict(bytes, ending, isHead) == expected);
	}
}

TEST_CASE("http answers are read the same however they are split", "[net][fetch]") {
	CheckEverySplit(
		"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Two:  a b\t\r\nContent-Length: 5\r\n\r\nhello",
		"200 [OK] content-type=text/plain x-two=a b content-length=5 <hello>"
	);
	// No words, no space before them, and the old version.
	CheckEverySplit("HTTP/1.1 404 \r\nContent-Length: 0\r\n\r\n", "404 [] content-length=0 <>");
	CheckEverySplit("HTTP/1.0 200\r\nContent-Length: 1\r\n\r\nx", "200 [] content-length=1 <x>");
	// Chunks with extensions and a trailer that is dropped.
	CheckEverySplit(
		"HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n"
		"5\r\nhello\r\n00A;name=\"v\" \r\n, 10 bytes\r\n0\r\nX-Late: 1\r\n\r\n",
		"200 [OK] transfer-encoding=Chunked <hello, 10 bytes>"
	);
	// An interim answer, and what follows a whole one.
	CheckEverySplit(
		"HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\nHTTP/1.1 201 Made\r\nContent-Length: "
		"2\r\n\r\nokHTTP/1.1",
		"201 [Made] content-length=2 <ok>"
	);
	// Answers that have no body, whatever they say about one.
	CheckEverySplit("HTTP/1.1 204 No Content\r\n\r\n", "204 [No Content] <>");
	CheckEverySplit("HTTP/1.1 304 Same\r\nContent-Length: 900\r\n\r\n", "304 [Same] content-length=900 <>");
	CheckEverySplit(
		"HTTP/1.1 200 OK\r\nContent-Length: 900\r\n\r\n", "200 [OK] content-length=900 <>", Ending::Open, true
	);
	// A body that ends with the connection needs proof that it did end.
	constexpr std::string_view UNSIZED = "HTTP/1.1 200 OK\r\n\r\nall of it";
	CheckEverySplit(UNSIZED, "200 [OK] <all of it>", Ending::Whole);
	CheckEverySplit(UNSIZED, "waiting");
	CheckEverySplit(
		UNSIZED,
		"failed: the answer gives no length and the connection ended, so it may have been cut short",
		Ending::Cut
	);
}

TEST_CASE("http answers that break a rule are refused whole", "[net][fetch]") {
	const std::string chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
	const std::string sized = "HTTP/1.1 200 OK\r\nContent-Length: ";
	const std::string many = [] {
		std::string text = "HTTP/1.1 200 OK\r\n";
		for (int count = 0; count < 9; count++) {
			text += "A: b\r\n";
		}
		return text;
	}();
	std::string interim;
	for (int count = 0; count < 9; count++) {
		interim += "HTTP/1.1 100 Continue\r\n\r\n";
	}
	const std::vector<std::pair<std::string, std::string>> refused{
		{"SSH-2.0-OpenSSH\r\n", "did not answer with HTTP/1.1"},
		{"HTTP/2.0 200 OK\r\n", "did not answer with HTTP/1.1"},
		{"HTTP/1.1 20 OK\r\n", "did not answer with HTTP/1.1"},
		{"HTTP/1.1 2000 OK\r\n", "did not answer with HTTP/1.1"},
		{"HTTP/1.1 099 OK\r\n", "did not answer with HTTP/1.1"},
		{"HTTP/1.1 200 OK\nContent-Length: 0\n\n", "CR LF"},
		{"HTTP/1.1 200 OK\r\nA: b\rc\r\n", "control character"},
		{std::string("HTTP/1.1 200 OK\r\nA: b\0c\r\n", 25), "control character"},
		{"HTTP/1.1 101 Switching Protocols\r\n\r\n", "switched protocols"},
		{interim, "interim answers"},
		{"HTTP/1.1 200 OK\r\nA: b\r\n folded\r\n", "malformed header"},
		{"HTTP/1.1 200 OK\r\nA : b\r\n", "malformed header"},
		{"HTTP/1.1 200 OK\r\nno colon\r\n", "malformed header"},
		{"HTTP/1.1 200 OK\r\n: b\r\n", "malformed header"},
		{many, "too many header"},
		{"HTTP/1.1 200 OK\r\nA: " + std::string(600, 'x'), "header is too large"},
		// Two ways to say where the body ends.
		{sized + "5\r\nContent-Length: 5\r\n\r\n", "length twice"},
		{sized + "5\r\nTransfer-Encoding: chunked\r\n\r\n", "disagree"},
		{"HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n", "disagree"},
		{"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n", "twice"},
		{"HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", "disagree"},
		// Lengths that are not one.
		{sized + "5, 5\r\n\r\n", "not a number"},
		{sized + "+5\r\n\r\n", "not a number"},
		{sized + "-1\r\n\r\n", "not a number"},
		{sized + "0x5\r\n\r\n", "not a number"},
		{sized + "\r\n\r\n", "not a number"},
		{sized + "99999999999999999999\r\n\r\n", "not a number"},
		{sized + "65\r\n\r\n", "too large"},
		// Chunks.
		{chunked + "x\r\n", "malformed chunk"},
		{chunked + "\r\n", "malformed chunk"},
		{chunked + "-1\r\n", "malformed chunk"},
		{chunked + " 5\r\n", "malformed chunk"},
		{chunked + "5\r\nhelloX\r\n", "malformed chunk"},
		{chunked + "5\nhello", "CR LF"},
		{chunked + "41\r\n", "too large"},
		{chunked + "FFFFFFFFFFFFFFFF\r\n", "too large"},
		{chunked + "5\r\nhello\r\n3C\r\n", "too large"},
		{chunked + "0\r\nbad trailer\r\n", "malformed header"},
		{chunked + "1;" + std::string(1100, 'x'), "too large"},
	};
	for (const auto &[answer, why] : refused) {
		INFO(answer);
		const std::string whole = Verdict({answer}, Ending::Open, false);
		CHECK(whole.starts_with("failed: "));
		CHECK(whole.find(why) != std::string::npos);
		std::vector<std::string_view> bytes;
		for (size_t at = 0; at < answer.size(); at++) {
			bytes.push_back(std::string_view(answer).substr(at, 1));
		}
		CHECK(Verdict(bytes, Ending::Open, false) == whole);
	}

	// An end of the connection in the middle is never a whole answer, with proof
	// or without.
	const std::vector<std::string> early{
		"",
		"HTTP/1.1 2",
		sized + "5\r\n",
		sized + "5\r\n\r\nhell",
		chunked + "5\r\nhel",
		chunked + "5\r\nhello\r\n",
		chunked + "0\r\n",
	};
	for (const std::string &answer : early) {
		INFO(answer);
		for (const Ending ending : {Ending::Whole, Ending::Cut}) {
			CHECK(Verdict({answer}, ending, false).find("hung up") != std::string::npos);
		}
	}

	// Chunk framing that outweighs the body it carries.
	AnswerReader reader({.BodyBytes = 1u << 20u}, false);
	CHECK(reader.Read(AsBytes(chunked)) == State::NeedMore);
	const std::string padded = "1;" + std::string(1000, 'x') + "\r\ny\r\n";
	State state = State::NeedMore;
	for (int count = 0; count < 100 && state == State::NeedMore; count++) {
		state = reader.Read(AsBytes(padded));
	}
	CHECK(state == State::Failed);

	// What a script may put into a request.
	CHECK((IsFieldName("X-Api-Key") && IsFieldName("a!#$%&'*+-.^_`|~9")));
	for (const std::string_view name : {"", "a b", "a:", "a\r\nb", "\xC3\xA9", "a/b"}) {
		CHECK_FALSE(IsFieldName(name));
	}
	CHECK((IsFieldValue("") && IsFieldValue("a\tb \xC3\xA9")));
	for (const std::string_view value : {"a\rb", "a\nb", "\x7F", "\x01"}) {
		CHECK_FALSE(IsFieldValue(value));
	}
	CHECK_FALSE(IsFieldValue(std::string_view("a\0b", 3)));
}

TEST_CASE("http answers with random damage are read the same however they are cut", "[net][fetch]") {
	const std::vector<std::string> answers{
		"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\n\r\nhello",
		"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\nA;x=y\r\n, 10 bytes\r\n0\r\nT: "
		"1\r\n\r\n",
		"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 404 \r\nContent-Length: 0\r\n\r\n",
		"HTTP/1.0 200 OK\r\nX: y\r\n\r\nto the end",
	};
	// What a header parser has rules about.
	constexpr std::string_view MARKS = "\r\n\t :;,0123456789abfxABF+-\x7F";
	std::mt19937 random(9112);
	const auto below = [&](size_t bound) {
		return std::uniform_int_distribution<size_t>(0, bound - 1)(random);
	};
	size_t done = 0;
	size_t failed = 0;
	for (int round = 0; round < 8000; round++) {
		std::string answer = answers[below(answers.size())];
		for (size_t count = below(3); count > 0; count--) {
			const size_t at = below(answer.size());
			const std::string mark(1, MARKS[below(MARKS.size())]);
			switch (below(3)) {
			case 0:
				answer.replace(at, 1, mark);
				break;
			case 1:
				answer.insert(at, mark);
				break;
			default:
				answer.erase(at, 1 + below(4));
				break;
			}
		}
		const auto ending = static_cast<Ending>(below(3));
		const bool isHead = below(8) == 0;
		std::vector<std::string_view> pieces;
		for (size_t at = 0; at < answer.size();) {
			const size_t size = 1 + below(30);
			pieces.push_back(std::string_view(answer).substr(at, size));
			at += size;
		}
		const std::string verdict = Verdict({answer}, ending, isHead);
		INFO(answer);
		CHECK(Verdict(pieces, ending, isHead) == verdict);
		// Nothing in a line of the answer can end it early for whoever reads on.
		const std::string head = verdict.substr(0, verdict.find('<'));
		CHECK(head.find_first_of("\r\n\x7F") == std::string::npos);
		done += verdict.starts_with("failed") || verdict == "waiting" ? 0u : 1u;
		failed += verdict.starts_with("failed") ? 1u : 0u;
	}
	CHECK((done > 1000 && failed > 1000));
}
