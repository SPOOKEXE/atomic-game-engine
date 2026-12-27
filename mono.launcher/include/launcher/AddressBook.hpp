#pragma once

// Addresses a person has saved, so a remote server is a name rather than
// something typed from memory every time.
//
// The book is a plain list of name and address pairs, kept as JSON beside
// the user's home directory. It holds no secrets: a session key still
// comes from the Join form, because an address book that quietly carried
// keys would be a password store wearing a different name.
//
// @tier L13 · client
// @since v0.29

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

	// One saved address.
	struct AddressEntry {
		// What the person calls it. May be empty, in which case the address
		// is the label.
		std::string Name;

		// `host:port`, as the client's `--connect` takes it.
		std::string Address;
	};

	// The saved addresses, in the order they were added.
	class AddressBook {
	  public:
		// Adds an address, or refreshes the name of one already saved.
		//
		// @param name    What to call it. Empty keeps the existing name, or
		//                leaves the entry unnamed for a new one.
		// @param address `host:port`. Refused when it is not an address and
		//                a port - a name is not resolved here, for the same
		//                reason `Endpoint::Parse` refuses one.
		// @return Whether the book changed.
		bool Add(std::string name, std::string address);

		// Removes the entry at `index`.
		//
		// @param index The row. Out of range does nothing.
		// @return Whether an entry was removed.
		bool Remove(size_t index);

		// Every entry, in the order added.
		const std::vector<AddressEntry> &Entries() const {
			return Rows;
		}

		// Reads a book from a JSON file. A missing file is an empty book;
		// a malformed one is an empty book rather than a refusal, because
		// the file is a convenience and a corrupt one should not stop a
		// person joining a server.
		//
		// @param path The file to read.
		// @return The book it held.
		static AddressBook Load(const std::filesystem::path &path);

		// Writes the book as JSON, replacing the file atomically.
		//
		// @param path The file to write.
		// @return Whether it was written.
		bool Save(const std::filesystem::path &path) const;

		// Where the book lives by default: `~/.atomic/address-book.json`.
		//
		// @return The path, or empty when no home directory can be found.
		static std::filesystem::path DefaultPath();

	  private:
		std::vector<AddressEntry> Rows;
	};
}
