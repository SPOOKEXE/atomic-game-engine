#pragma once

// The container half of the FBX reader: one node tree from either spelling.
//
// FBX has a binary form of length-prefixed records and a text form, and they
// hold the same tree. Both parse into `FbxNode`, so `Fbx.cpp` interprets one
// thing. Arrays stay where they are in the file until they are asked for: a
// scene is mostly animation curves nobody reads.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::bake::detail {

	// One property of a record.
	struct FbxValue {
		enum class Kind : uint8_t { Integer, Real, Text, Array };
		Kind Type = Kind::Integer;

		int64_t Integer = 0;
		double Real = 0.0;

		// The text of a string, or the stored bytes of an array.
		std::string_view Bytes;

		// Array facts. `Element` is the binary type letter, or 't' for a run of
		// text numbers.
		//@{
		char Element = 0;
		bool Deflated = false;
		uint32_t Count = 0;
		//@}

		double Number() const {
			return Type == Kind::Real ? Real : static_cast<double>(Integer);
		}
	};

	struct FbxNode {
		std::string_view Name;
		std::vector<FbxValue> Values;
		std::vector<FbxNode> Children;

		// The first child with this name, or null.
		const FbxNode *Child(std::string_view name) const;

		// A value as text, or empty.
		std::string_view Text(size_t index = 0) const;

		// A value as a whole number.
		int64_t Integer(size_t index = 0, int64_t fallback = 0) const;
	};

	class FbxFile {
	  public:
		// What one array may inflate to, and what all the arrays a reader opens
		// may inflate to together.
		static constexpr size_t MAXIMUM_ARRAY_BYTES = size_t{512} << 20;
		static constexpr size_t MAXIMUM_INFLATED_BYTES = size_t{1} << 30;
		static constexpr size_t MAXIMUM_NODES = 4u << 20;
		static constexpr int MAXIMUM_DEPTH = 64;

		// Parses the tree. `bytes` must outlive this.
		bool Open(std::span<const std::byte> bytes, std::string &failure);

		const FbxNode &Root() const {
			return Tree;
		}

		// 7400 for 7.4.
		int64_t Version() const {
			return Format;
		}

		// The numbers of `node`'s array, whichever way the file spelled it.
		//
		// @return `false` when the array is damaged or past a ceiling.
		//@{
		bool Reals(const FbxNode *node, std::vector<double> &out);
		bool Integers(const FbxNode *node, std::vector<int64_t> &out);
		//@}

	  private:
		bool OpenBinary(std::string &failure);
		bool OpenText(std::string &failure);
		bool ReadRecords(size_t &at, size_t end, int depth, std::vector<FbxNode> &out, std::string &failure);
		bool ReadValues(size_t &at, size_t end, size_t count, FbxNode &node);
		template <typename Value> bool Numbers(const FbxNode *node, std::vector<Value> &out);

		std::span<const std::byte> Bytes;
		FbxNode Tree;
		int64_t Format = 0;
		size_t Nodes = 0;
		size_t Inflated = 0;
	};
}
