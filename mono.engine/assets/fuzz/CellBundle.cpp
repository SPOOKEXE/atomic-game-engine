#include <engine/assets/CellBundle.hpp>
#include <engine/core/Bytes.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <utility>

namespace {
	using namespace engine;
	using assets::CellBundle;
	using assets::CellBundleStatus;

	constexpr size_t ROOT_OFFSET = 16;
	constexpr size_t PAYLOAD_OFFSET = ROOT_OFFSET + assets::ContentHash::BYTES;

	void Require(bool condition) {
		if (!condition) std::abort();
	}

	CellBundle Seed() {
		CellBundle bundle;
		bundle.Cell = "Town/cell/-1/0/2";
		bundle.Coordinate = {-1, 0, 2};
		bundle.CellSize = {64.0f, 64.0f, 64.0f};
		bundle.DocumentVersion = 1;
		bundle.EntityCount = 3;
		bundle.RequiredCells = {"Town/cell/0/0/2"};
		bundle.Assets = {
			{"mesh/house.amesh", assets::Hasher::Of({}), assets::CellDependencyClass::FirstFrame}
		};
		bundle.Roots = {{1, "Workspace/House", "Workspace", 4, {-1, 0, 2}, {0, 0, 2}}};
		bundle.Anchors = {{2, "Workspace/House/Door"}};
		bundle.References = {{3, "Target", "", "Workspace/Gate"}};
		bundle.Document = "<Forest/>";
		return bundle;
	}

	std::vector<std::byte> Encode(const CellBundle &bundle) {
		core::ByteWriter writer;
		Require(CellBundle::Write(writer, bundle));
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	void Check(std::span<const std::byte> bytes) {
		const CellBundle before = Seed();
		CellBundle parsed = before;
		if (CellBundle::Read(bytes, parsed) != CellBundleStatus::Ok) {
			Require(parsed == before);
			return;
		}
		const std::vector<std::byte> canonical = Encode(parsed);
		Require(std::equal(canonical.begin(), canonical.end(), bytes.begin(), bytes.end()));
	}

	// The same payload under a header that matches it, so a mutation reaches the
	// fields and is not stopped at the root.
	std::vector<std::byte> Sealed(std::span<const std::byte> payload, uint16_t version) {
		core::ByteWriter writer;
		writer.WriteUInt32(CellBundle::MAGIC);
		writer.WriteUInt16(version);
		writer.WriteUInt16(0);
		writer.WriteUInt64(payload.size());
		const assets::ContentHash root = assets::Hasher::Of(payload);
		writer.WriteRaw(root.Digest.data(), root.Digest.size());
		writer.WriteRaw(payload.data(), payload.size());
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	void
	Write(const std::filesystem::path &directory, std::string_view name, std::span<const std::byte> bytes) {
		std::ofstream file(directory / name, std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		Require(file.good());
	}
}

extern "C" int LLVMFuzzerInitialize(int *argumentCount, char ***arguments) {
	if (*argumentCount != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	CellBundle empty;
	empty.Cell = "W/cell/0/0/0";
	empty.CellSize = {4.0f, 4.0f, 4.0f};
	CellBundle far = Seed();
	far.Origin = {1'048'576.0, 0.0, -4'096.0};
	for (const auto &[name, bundle] :
		 {std::pair{"empty", empty}, std::pair{"mixed", Seed()}, std::pair{"far", far}}) {
		const std::vector<std::byte> bytes = Encode(bundle);
		Check(bytes);
		// Seeds are payloads: the target seals them.
		Write(directory, name, std::span(bytes).subspan(PAYLOAD_OFFSET));
		Write(directory, std::string(name) + ".whole", bytes);
	}
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	const std::span<const std::byte> bytes = std::as_bytes(std::span(input, size));
	Check(bytes);
	for (const uint16_t version : {CellBundle::VERSION_AT_ZERO, CellBundle::VERSION})
		Check(Sealed(bytes, version));
	return 0;
}
