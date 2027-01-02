// The saved-address book: what it accepts, what it keeps, and what a
// damaged file does to it.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <launcher/AddressBook.hpp>
#include <string>

TEST_SUITE_ID("launcher.address-book")

using namespace launcher;

namespace {
	std::filesystem::path TempPath(const std::string &name) {
		return std::filesystem::temp_directory_path() / ("atomic-address-book-" + name + ".json");
	}

	void Clean(const std::filesystem::path &path) {
		std::error_code error;
		std::filesystem::remove(path, error);
		std::filesystem::remove(path.string() + ".tmp", error);
	}
}

TEST_CASE("an address is added once, and its name can be refreshed") {
	AddressBook book;
	CHECK(book.Add("home", "192.168.1.10:7777"));
	CHECK_FALSE(book.Add("home", "192.168.1.10:7777"));
	CHECK(book.Add("house", "192.168.1.10:7777"));
	CHECK(book.Entries().size() == 1);
	CHECK(book.Entries().front().Name == "house");
	CHECK(book.Entries().front().Address == "192.168.1.10:7777");
}

TEST_CASE("an address that is not an address and a port is refused") {
	AddressBook book;
	CHECK_FALSE(book.Add("friend", "example.com:7777"));
	CHECK_FALSE(book.Add("friend", "192.168.1.10"));
	CHECK_FALSE(book.Add("friend", "192.168.1.10:notaport"));
	CHECK(book.Entries().empty());
}

TEST_CASE("removing an entry drops it, and an out-of-range index does nothing") {
	AddressBook book;
	CHECK(book.Add("one", "10.0.0.1:7777"));
	CHECK(book.Add("two", "10.0.0.2:7777"));
	CHECK_FALSE(book.Remove(2));
	CHECK(book.Remove(0));
	REQUIRE(book.Entries().size() == 1);
	CHECK(book.Entries().front().Address == "10.0.0.2:7777");
}

TEST_CASE("a saved book loads back, and a missing one is empty") {
	const std::filesystem::path path = TempPath("round-trip");
	Clean(path);

	AddressBook book;
	CHECK(book.Add("home", "192.168.1.10:7777"));
	CHECK(book.Add("", "10.0.0.2:7777"));
	REQUIRE(book.Save(path));

	const AddressBook loaded = AddressBook::Load(path);
	REQUIRE(loaded.Entries().size() == 2);
	CHECK(loaded.Entries()[0].Name == "home");
	CHECK(loaded.Entries()[0].Address == "192.168.1.10:7777");
	CHECK(loaded.Entries()[1].Name.empty());
	CHECK(loaded.Entries()[1].Address == "10.0.0.2:7777");

	Clean(path);
	CHECK(AddressBook::Load(path).Entries().empty());
}

TEST_CASE("a malformed book is an empty book, not a refusal") {
	const std::filesystem::path path = TempPath("malformed");
	Clean(path);
	{
		std::ofstream output(path);
		output << "{ this is not json";
	}
	CHECK(AddressBook::Load(path).Entries().empty());

	{
		std::ofstream output(path, std::ios::trunc);
		output
			<< R"([{"name": "broken", "address": "not an address"}, {"name": "kept", "address": "10.0.0.3:7777"}])";
	}
	const AddressBook loaded = AddressBook::Load(path);
	REQUIRE(loaded.Entries().size() == 1);
	CHECK(loaded.Entries().front().Name == "kept");
	Clean(path);
}
