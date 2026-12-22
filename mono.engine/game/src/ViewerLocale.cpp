#include <engine/core/Bytes.hpp>
#include <engine/core/Locale.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/ViewerLocale.hpp>

#include <utility>

namespace engine::game {
	std::vector<std::byte> EncodeViewerLocale(std::string_view locale) {
		const std::string canonical = core::NormalizeLocale(locale);
		if (canonical.empty()) return {};
		core::ByteWriter writer;
		writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::ViewerLocale));
		writer.WriteString(canonical);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	bool DecodeViewerLocale(std::span<const std::byte> bytes, std::string &out) {
		core::ByteReader reader(bytes);
		if (reader.ReadUInt8() != static_cast<uint8_t>(PlayMessage::ViewerLocale)) return false;
		const std::string_view text = reader.ReadString();
		if (reader.Failed() || !reader.AtEnd()) return false;
		std::string canonical = core::NormalizeLocale(text);
		if (canonical.empty()) return false;
		out = std::move(canonical);
		return true;
	}
}
