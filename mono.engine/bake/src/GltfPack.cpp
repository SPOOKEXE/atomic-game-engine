#include "Importers.hpp"

#include <engine/bake/GltfPack.hpp>
#include <engine/core/Base64.hpp>
#include <engine/core/Bytes.hpp>

#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <string_view>

namespace engine::bake {

	std::string UriPath(std::string_view uri) {
		const auto digit = [](char letter) {
			return letter >= '0' && letter <= '9'	? letter - '0'
				   : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
				   : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
													: -1;
		};
		std::string out;
		for (size_t at = 0; at < uri.size(); at++) {
			if (uri[at] == '%' && at + 2 < uri.size() && digit(uri[at + 1]) >= 0 && digit(uri[at + 2]) >= 0) {
				out += static_cast<char>(digit(uri[at + 1]) * 16 + digit(uri[at + 2]));
				at += 2;
			} else {
				out += uri[at];
			}
		}
		return out;
	}

	bool DataUri(std::string_view uri, std::vector<std::byte> &out) {
		const size_t comma = uri.find(";base64,");
		return uri.starts_with("data:") && comma != std::string_view::npos &&
			   core::DecodeBase64(uri.substr(comma + 8), out);
	}

	namespace {
		constexpr uint32_t GLB_MAGIC = 0x46546C67;
		constexpr uint32_t CHUNK_JSON = 0x4E4F534A;
		constexpr uint32_t CHUNK_BINARY = 0x004E4942;

		void PadChunk(std::vector<std::byte> &chunk, char with) {
			while (chunk.size() % 4 != 0)
				chunk.push_back(static_cast<std::byte>(with));
		}

		bool PackDocument(
			std::span<const std::byte> document,
			const GltfBuffer &read,
			std::vector<std::byte> &packed,
			std::string &failure
		) {
			using nlohmann::json;
			const char *text = reinterpret_cast<const char *>(document.data());
			json root = json::parse(text, text + document.size());
			if (!root.is_object() || !root.contains("buffers") || !root["buffers"].is_array()) return true;

			bool apart = false;
			for (const json &buffer : root["buffers"])
				apart = apart || (buffer.contains("uri") &&
								  !buffer["uri"].get_ref<const std::string &>().starts_with("data:"));
			if (!apart) return true;

			std::vector<std::byte> joined;
			std::vector<uint64_t> starts;
			for (const json &buffer : root["buffers"]) {
				const std::string uri = buffer.value("uri", std::string());
				std::vector<std::byte> held;
				const bool found = uri.starts_with("data:") ? DataUri(uri, held) : read(UriPath(uri), held);
				if (!found) {
					failure = "gltf: its buffer '" + uri.substr(0, 128) + "' is not beside it";
					return false;
				}
				const uint64_t stated = buffer.value("byteLength", uint64_t{0});
				if (held.size() < stated) {
					failure = "gltf: its buffer '" + uri.substr(0, 128) + "' is shorter than the file says";
					return false;
				}
				held.resize(static_cast<size_t>(stated));
				PadChunk(held, 0);
				starts.push_back(joined.size());
				joined.insert(joined.end(), held.begin(), held.end());
				if (joined.size() > std::numeric_limits<uint32_t>::max() / 2) {
					failure = "gltf: its buffers together are past what a .glb holds";
					return false;
				}
			}
			if (root.contains("bufferViews"))
				for (json &view : root["bufferViews"]) {
					const size_t buffer = view.value("buffer", size_t{0});
					const uint64_t offset = view.value("byteOffset", uint64_t{0});
					if (buffer >= starts.size() || offset > joined.size()) {
						failure = "gltf: a buffer view is outside its buffer";
						return false;
					}
					view["buffer"] = 0;
					view["byteOffset"] = starts[buffer] + offset;
				}
			root["buffers"] = json::array({{{"byteLength", joined.size()}}});

			const std::string dumped = root.dump();
			std::vector<std::byte> head(
				reinterpret_cast<const std::byte *>(dumped.data()),
				reinterpret_cast<const std::byte *>(dumped.data()) + dumped.size()
			);
			PadChunk(head, ' ');
			core::ByteWriter writer;
			writer.WriteUInt32(GLB_MAGIC);
			writer.WriteUInt32(2);
			writer.WriteUInt32(static_cast<uint32_t>(12 + 8 + head.size() + 8 + joined.size()));
			writer.WriteUInt32(static_cast<uint32_t>(head.size()));
			writer.WriteUInt32(CHUNK_JSON);
			writer.WriteRaw(head.data(), head.size());
			writer.WriteUInt32(static_cast<uint32_t>(joined.size()));
			writer.WriteUInt32(CHUNK_BINARY);
			writer.WriteRaw(joined.data(), joined.size());
			packed = writer.TakeBytes();
			return true;
		}
	}

	bool PackGltf(
		std::span<const std::byte> document,
		const GltfBuffer &read,
		std::vector<std::byte> &packed,
		std::string &failure
	) {
		packed.clear();
		// The chunks of a `.glb` are already together.
		if (document.size() >= 4 && document[0] == std::byte{'g'}) return true;
		try {
			return PackDocument(document, read, packed, failure);
		} catch (const nlohmann::json::exception &error) {
			failure = std::string("gltf: ") + error.what();
			return false;
		}
	}
}
