#pragma once

// The container half of the `.blend` reader: blocks, the file's own structure
// table and typed access through it. `Blend.cpp` decides what the data means.
//
// A `.blend` file is a memory dump that describes itself. Its `DNA1` block lists
// every structure the writing version had, with the type and name of each field,
// so a reader that asks for `totvert` by name works on a file whose `Mesh` has
// another layout. Nothing here holds an offset of its own.
//
// Every span, count and pointer comes from the file and is checked on use. A
// missing field, a dangling pointer and a short block all read as absent, and
// the caller decides which of those it can live without.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::bake::detail {

	// One field of a structure, as the file's table describes it.
	struct BlendField {
		uint32_t Offset = 0;
		// Index into the type table.
		uint32_t Type = 0;
		// Elements over every array dimension.
		uint32_t Count = 1;
		// How many levels of pointer it is. Zero is a value.
		uint32_t Pointers = 0;
	};

	// One structure of the file's table.
	struct BlendStruct {
		std::string Name;
		uint32_t Size = 0;
		std::unordered_map<std::string, BlendField> Fields;
	};

	// One block as it was written.
	struct BlendBlock {
		uint32_t Code = 0;
		uint32_t Struct = 0;
		uint64_t Address = 0;
		size_t Offset = 0;
		size_t Length = 0;
		uint64_t Count = 0;
		// The datablock this was written with. A datablock owns itself.
		//
		// `DATA` addresses are unique only inside one datablock, so a pointer is
		// followed from its owner and never through one file-wide table.
		uint32_t Owner = 0;
	};

	// A four letter block code.
	constexpr uint32_t BlendCode(char a, char b, char c = 0, char d = 0) {
		return static_cast<uint32_t>(static_cast<unsigned char>(a)) |
			   static_cast<uint32_t>(static_cast<unsigned char>(b)) << 8 |
			   static_cast<uint32_t>(static_cast<unsigned char>(c)) << 16 |
			   static_cast<uint32_t>(static_cast<unsigned char>(d)) << 24;
	}

	class BlendFile;

	// One structure value inside the file. Cheap to copy; borrows the file.
	//
	// A default one is absent, and every read of an absent one answers the
	// fallback, so a chain of pointers needs one check at its end.
	class BlendView {
	  public:
		BlendView() = default;
		BlendView(
			const BlendFile &file, uint32_t owner, const BlendStruct &type, size_t offset, uint64_t address
		)
			: File(&file), Type(&type), Offset(offset), At(address), Owner(owner) {}

		explicit operator bool() const {
			return File != nullptr;
		}

		// Where the writer had this value, which is what other pointers name.
		uint64_t Address() const {
			return At;
		}

		std::string_view TypeName() const {
			return Type == nullptr ? std::string_view{} : std::string_view(Type->Name);
		}

		bool Has(const std::string &field) const;

		// A number of any stored width. `index` addresses an array field.
		double Number(const std::string &field, double fallback = 0.0, uint32_t index = 0) const;
		int64_t Integer(const std::string &field, int64_t fallback = 0, uint32_t index = 0) const;

		// A `char` array up to its terminator.
		std::string Text(const std::string &field) const;

		// The stored address, zero for null or a missing field.
		uint64_t Pointer(const std::string &field, uint32_t index = 0) const;

		// The structure a pointer field leads to.
		BlendView Follow(const std::string &field) const;

		// A structure stored inside this one.
		BlendView Inner(const std::string &field) const;

		// Every element of a `ListBase` field, in list order. A cycle ends the
		// walk at the first repeat.
		//
		// @param field The list.
		// @param base  The member holding `next` for elements that wrap a shared
		//              head, as every modifier does.
		std::vector<BlendView> List(const std::string &field, const std::string &base = {}) const;

		// The block a pointer field leads to.
		const BlendBlock *Block(const std::string &field) const;

		uint32_t OwnerIndex() const {
			return Owner;
		}

	  private:
		const BlendField *Field(const std::string &name, uint32_t index) const;

		const BlendFile *File = nullptr;
		const BlendStruct *Type = nullptr;
		size_t Offset = 0;
		uint64_t At = 0;
		uint32_t Owner = 0;
	};

	// A parsed container. Owns the inflated bytes.
	class BlendFile {
	  public:
		// The most a compressed file may inflate to. A scene past it holds
		// packed media, which belongs beside the file.
		static constexpr size_t MAXIMUM_INFLATED_BYTES = size_t{1} << 30;

		// The most the structure table and one name in it may take. Reading the
		// table costs many times its bytes. Blender 5.3 writes 132 KB and names
		// of up to 45 bytes.
		static constexpr size_t MAXIMUM_TABLE_BYTES = size_t{1} << 20;
		static constexpr size_t MAXIMUM_NAME_BYTES = 255;

		// Inflates, indexes the blocks and parses the structure table.
		//
		// @return `false` with a reason for anything that is not a whole file.
		bool Open(std::span<const std::byte> bytes, std::string &failure);

		// The writing version as `major * 100 + minor`: 279, 306, 503.
		int Version() const {
			return SavedBy;
		}

		// Every datablock with this code, in file order.
		std::vector<BlendView> Datablocks(uint32_t code) const;

		// The value a pointer names, seen from the datablock that holds it.
		BlendView Resolve(uint32_t owner, uint64_t address) const;
		const BlendBlock *Find(uint32_t owner, uint64_t address) const;

		// One element of a block read as `type`, whatever type the block claims.
		// Arrays of plain numbers are written with no structure at all.
		BlendView Element(const BlendBlock &block, const std::string &type, uint64_t index) const;

		// How many of them the block holds.
		uint64_t Elements(const BlendBlock &block, const std::string &type) const;

		// Raw numbers out of a block. Zero past its end.
		float Real(const BlendBlock &block, uint64_t index) const;
		int32_t Word(const BlendBlock &block, uint64_t index) const;
		uint8_t Byte(const BlendBlock &block, uint64_t index) const;
		uint64_t Address(const BlendBlock &block, uint64_t index) const;
		std::string Text(const BlendBlock &block) const;
		std::span<const std::byte> Contents(const BlendBlock &block) const;

		const BlendStruct *Structure(const std::string &name) const;

	  private:
		friend class BlendView;

		bool Index(std::string &failure);
		bool ReadTable(const BlendBlock &block, std::string &failure);
		uint64_t Unsigned(size_t offset, size_t width) const;
		double Value(size_t offset, uint32_t type) const;

		std::vector<std::byte> Owned;
		std::span<const std::byte> Bytes;
		std::vector<BlendBlock> Blocks;
		// Block positions ordered by owner, then address.
		std::vector<uint32_t> ByAddress;
		// The datablocks alone, ordered by address.
		std::vector<uint32_t> Named;
		// List elements this reader may still visit. A list element belongs to
		// one list, so an honest file spends a small multiple of its blocks and a
		// file of lists that share one tail runs out.
		mutable size_t ListSteps = 0;
		std::vector<std::string> Types;
		std::vector<uint32_t> TypeSizes;
		std::vector<BlendStruct> Structs;
		std::unordered_map<std::string, uint32_t> StructByName;
		int SavedBy = 0;
		size_t PointerBytes = 8;
		bool Swapped = false;
		bool LargeHeads = false;
		size_t HeaderBytes = 12;
	};
}
