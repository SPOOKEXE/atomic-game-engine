#pragma once

// Shared by the suites that feed a reader files it did not write.

#include <engine/core/Random.hpp>
#include <engine/testing/SourceRoot.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace engine::bake::testing {

	// The bytes of a file under `tests/fixtures`.
	inline std::vector<std::byte> Fixture(const std::string &name) {
		const std::filesystem::path path =
			engine::testing::SourceRoot() / "mono.engine" / "bake" / "tests" / "fixtures" / name;
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		REQUIRE(file.good());
		std::vector<std::byte> bytes(static_cast<size_t>(file.tellg()));
		file.seekg(0);
		file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		REQUIRE(file.good());
		return bytes;
	}

	// Calls `read` on `rounds` copies of `whole`, each with one to four damaged
	// places, and one in four cut short as well. What it returns is not judged:
	// the sanitizer and the reader's own bounds are.
	template <typename Read> void Corrupt(std::span<const std::byte> whole, size_t rounds, Read &&read) {
		uint32_t drawn = 0;
		const auto next = [&drawn] { return core::Random::Bits(drawn++, 0x5EEDu); };
		static constexpr uint32_t EDGES[] = {
			0u, 1u, 0x7Fu, 0x80u, 0xFFu, 0xFFFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu
		};
		std::vector<std::byte> copy;
		for (size_t round = 0; round < rounds; round++) {
			copy.assign(whole.begin(), whole.end());
			const uint32_t places = 1 + next() % 4;
			for (uint32_t place = 0; place < places; place++) {
				const size_t at = static_cast<size_t>(next() % copy.size());
				if (next() % 2 == 0) {
					copy[at] = static_cast<std::byte>(next());
					continue;
				}
				// A count at the edge of its type finds more than noise does.
				const uint32_t value = EDGES[next() % std::size(EDGES)];
				for (size_t byte = 0; byte < 4 && at + byte < copy.size(); byte++)
					copy[at + byte] = static_cast<std::byte>(value >> (byte * 8));
			}
			if (next() % 4 == 0) copy.resize(static_cast<size_t>(next() % copy.size()));
			(void)read(std::span<const std::byte>(copy));
		}
	}
}
