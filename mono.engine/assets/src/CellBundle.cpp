#include <engine/assets/CellBundle.hpp>
#include <engine/core/Bytes.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace engine::assets {

	namespace {
		// magic, version, reserved, payload length, payload root.
		constexpr size_t CELL_HEADER_BYTES = 4 + 2 + 2 + 8 + ContentHash::BYTES;

		// Whether text is well-formed UTF-8 with no overlong or surrogate form.
		bool IsCellText(std::string_view text) {
			size_t index = 0;
			const auto tail = [&](size_t offset) {
				return index + offset < text.size() &&
					   (static_cast<unsigned char>(text[index + offset]) & 0xC0u) == 0x80u;
			};
			while (index < text.size()) {
				const auto lead = static_cast<unsigned char>(text[index]);
				if (lead == 0) return false;
				if (lead < 0x80u) {
					index += 1;
					continue;
				}
				if (lead >= 0xC2u && lead <= 0xDFu && tail(1)) {
					index += 2;
					continue;
				}
				if (lead >= 0xE0u && lead <= 0xEFu && tail(1) && tail(2)) {
					const auto second = static_cast<unsigned char>(text[index + 1]);
					if ((lead == 0xE0u && second < 0xA0u) || (lead == 0xEDu && second >= 0xA0u)) return false;
					index += 3;
					continue;
				}
				if (lead >= 0xF0u && lead <= 0xF4u && tail(1) && tail(2) && tail(3)) {
					const auto second = static_cast<unsigned char>(text[index + 1]);
					if ((lead == 0xF0u && second < 0x90u) || (lead == 0xF4u && second >= 0x90u)) return false;
					index += 4;
					continue;
				}
				return false;
			}
			return true;
		}

		CellBundleStatus CheckName(std::string_view name, bool required) {
			if (name.size() > CellBundle::MAXIMUM_NAME_BYTES) return CellBundleStatus::OverLimit;
			if ((required && name.empty()) || !IsCellText(name)) return CellBundleStatus::Malformed;
			return CellBundleStatus::Ok;
		}

		auto ReferenceKey(const CellReference &reference) {
			return std::tie(reference.Item, reference.Component, reference.Property, reference.Target);
		}

		bool IsGroupCoordinate(const std::array<int32_t, 3> &coordinate) {
			return coordinate[0] == CellBundle::GROUP_AXIS && coordinate[2] == 0 && coordinate[1] >= 1 &&
				   coordinate[1] <= CellBundle::MAXIMUM_COORDINATE;
		}

		CellBundleStatus CheckCoordinate(const std::array<int32_t, 3> &coordinate) {
			for (const int32_t axis : coordinate)
				if (axis < -CellBundle::MAXIMUM_COORDINATE || axis > CellBundle::MAXIMUM_COORDINATE)
					return CellBundleStatus::OverLimit;
			return CellBundleStatus::Ok;
		}

		// Reads a list whose count is bounded by its limit and by the fewest
		// bytes a row can take, so a huge count fails before it allocates.
		template <class Row, class ReadRow>
		CellBundleStatus ReadRows(
			core::ByteReader &reader, size_t limit, size_t smallestRow, std::vector<Row> &rows, ReadRow &&read
		) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed()) return CellBundleStatus::Malformed;
			if (count > limit) return CellBundleStatus::OverLimit;
			if (count > reader.Remaining() / smallestRow) return CellBundleStatus::Malformed;
			rows.reserve(count);
			for (uint32_t row = 0; row < count; ++row) {
				rows.push_back(read());
				if (reader.Failed()) return CellBundleStatus::Malformed;
			}
			return CellBundleStatus::Ok;
		}

		std::string ReadText(core::ByteReader &reader) {
			return std::string(reader.ReadString());
		}

		std::array<int32_t, 3> ReadAxes(core::ByteReader &reader) {
			std::array<int32_t, 3> axes{};
			for (int32_t &axis : axes)
				axis = reader.ReadInt32();
			return axes;
		}

		void WriteAxes(core::ByteWriter &writer, const std::array<int32_t, 3> &axes) {
			for (const int32_t axis : axes)
				writer.WriteInt32(axis);
		}

		bool AtWorldZero(const std::array<double, 3> &origin) {
			return origin == std::array<double, 3>{};
		}

		void WriteCellHash(core::ByteWriter &writer, const ContentHash &hash) {
			writer.WriteRaw(hash.Digest.data(), hash.Digest.size());
		}

		ContentHash ReadCellHash(core::ByteReader &reader) {
			ContentHash hash;
			(void)reader.ReadRaw(hash.Digest.data(), hash.Digest.size());
			return hash;
		}
	}

	const char *Describe(CellBundleStatus status) {
		switch (status) {
		case CellBundleStatus::Ok:
			return "ok";
		case CellBundleStatus::Malformed:
			return "malformed";
		case CellBundleStatus::UnsupportedVersion:
			return "unsupported version";
		case CellBundleStatus::RootMismatch:
			return "content root mismatch";
		case CellBundleStatus::OverLimit:
			return "over a hard limit";
		}
		return "?";
	}

	void CellBundle::Sort() {
		std::sort(RequiredCells.begin(), RequiredCells.end());
		const auto byName = [](const auto &left, const auto &right) { return left.Name < right.Name; };
		std::sort(Assets.begin(), Assets.end(), byName);
		std::sort(Roots.begin(), Roots.end(), byName);
		std::sort(Anchors.begin(), Anchors.end(), byName);
		std::sort(References.begin(), References.end(), [](const auto &left, const auto &right) {
			return ReferenceKey(left) < ReferenceKey(right);
		});
	}

	CellBundleStatus CellBundle::Validate() const {
		using enum CellBundleStatus;
		CellBundleStatus status = CheckName(Cell, true);
		if (status != Ok) return status;
		const bool group = IsGroupCoordinate(Coordinate);
		if (status = CheckCoordinate(Coordinate); !group && status != Ok) return status;
		for (const float edge : CellSize)
			if (!std::isfinite(edge) || edge <= 0.0f) return Malformed;
		for (const double axis : Origin) {
			if (!std::isfinite(axis)) return Malformed;
			if (std::abs(axis) > MAXIMUM_ORIGIN) return OverLimit;
		}
		if (EntityCount > MAXIMUM_ENTITIES || RequiredCells.size() > MAXIMUM_REQUIRED_CELLS ||
			Assets.size() > MAXIMUM_ASSETS || Roots.size() > MAXIMUM_ROOTS ||
			Anchors.size() > MAXIMUM_ANCHORS || References.size() > MAXIMUM_REFERENCES ||
			Document.size() > MAXIMUM_BYTES)
			return OverLimit;
		if (Roots.size() > EntityCount || Anchors.size() > EntityCount) return Malformed;

		const auto item = [this](uint32_t number) { return number != 0 && number <= EntityCount; };
		const auto ascending = [](const auto &rows) {
			return std::adjacent_find(rows.begin(), rows.end(), [](const auto &left, const auto &right) {
					   return !(left.Name < right.Name);
				   }) == rows.end();
		};
		for (const std::string &required : RequiredCells) {
			if (status = CheckName(required, true); status != Ok) return status;
			if (required == Cell) return Malformed;
		}
		if (std::adjacent_find(RequiredCells.begin(), RequiredCells.end(), std::greater_equal<>()) !=
			RequiredCells.end())
			return Malformed;

		if (!ascending(Assets) || !ascending(Roots) || !ascending(Anchors)) return Malformed;
		for (const CellAssetDependency &asset : Assets) {
			if (status = CheckName(asset.Name, true); status != Ok) return status;
			if (asset.Class > CellDependencyClass::Speculative) return Malformed;
		}
		for (const CellRoot &root : Roots) {
			if (status = CheckName(root.Name, true); status != Ok) return status;
			if (status = CheckName(root.Parent, true); status != Ok) return status;
			if (group) {
				// What is in a group is in no other cell, however far it sticks out.
				if (root.CoverageMinimum != Coordinate || root.CoverageMaximum != Coordinate)
					return Malformed;
			} else {
				if (status = CheckCoordinate(root.CoverageMinimum); status != Ok) return status;
				if (status = CheckCoordinate(root.CoverageMaximum); status != Ok) return status;
			}
			if (!item(root.Item)) return Malformed;
			for (size_t axis = 0; axis < 3; ++axis)
				if (root.CoverageMinimum[axis] > root.CoverageMaximum[axis]) return Malformed;
		}
		for (const CellAnchor &anchor : Anchors) {
			if (status = CheckName(anchor.Name, true); status != Ok) return status;
			if (!item(anchor.Item)) return Malformed;
		}
		for (size_t row = 0; row < References.size(); ++row) {
			const CellReference &reference = References[row];
			if (status = CheckName(reference.Property, true); status != Ok) return status;
			if (status = CheckName(reference.Component, false); status != Ok) return status;
			if (status = CheckName(reference.Target, true); status != Ok) return status;
			if (!item(reference.Item)) return Malformed;
			// One property holds one reference, so the target is not part of the
			// uniqueness test.
			if (row > 0) {
				const CellReference &before = References[row - 1];
				if (std::tie(before.Item, before.Component, before.Property) >=
					std::tie(reference.Item, reference.Component, reference.Property))
					return Malformed;
			}
		}
		return Ok;
	}

	bool CellBundle::Write(core::ByteWriter &writer, const CellBundle &bundle) {
		if (bundle.Validate() != CellBundleStatus::Ok) return false;
		core::ByteWriter payload(bundle.Document.size() + 4'096);
		payload.WriteString(bundle.Cell);
		WriteAxes(payload, bundle.Coordinate);
		for (const float edge : bundle.CellSize)
			payload.WriteFloat(edge);
		const bool atZero = AtWorldZero(bundle.Origin);
		if (!atZero)
			for (const double axis : bundle.Origin)
				payload.WriteDouble(axis);
		payload.WriteUInt32(bundle.DocumentVersion);
		payload.WriteUInt32(bundle.EntityCount);

		payload.WriteUInt32(static_cast<uint32_t>(bundle.RequiredCells.size()));
		for (const std::string &required : bundle.RequiredCells)
			payload.WriteString(required);
		payload.WriteUInt32(static_cast<uint32_t>(bundle.Assets.size()));
		for (const CellAssetDependency &asset : bundle.Assets) {
			payload.WriteString(asset.Name);
			WriteCellHash(payload, asset.Root);
			payload.WriteUInt8(static_cast<uint8_t>(asset.Class));
		}
		payload.WriteUInt32(static_cast<uint32_t>(bundle.Roots.size()));
		for (const CellRoot &root : bundle.Roots) {
			payload.WriteUInt32(root.Item);
			payload.WriteString(root.Name);
			payload.WriteString(root.Parent);
			payload.WriteUInt32(root.Order);
			WriteAxes(payload, root.CoverageMinimum);
			WriteAxes(payload, root.CoverageMaximum);
		}
		payload.WriteUInt32(static_cast<uint32_t>(bundle.Anchors.size()));
		for (const CellAnchor &anchor : bundle.Anchors) {
			payload.WriteUInt32(anchor.Item);
			payload.WriteString(anchor.Name);
		}
		payload.WriteUInt32(static_cast<uint32_t>(bundle.References.size()));
		for (const CellReference &reference : bundle.References) {
			payload.WriteUInt32(reference.Item);
			payload.WriteString(reference.Component);
			payload.WriteString(reference.Property);
			payload.WriteString(reference.Target);
		}
		payload.WriteUInt32(static_cast<uint32_t>(bundle.Document.size()));
		payload.WriteRaw(bundle.Document.data(), bundle.Document.size());
		if (payload.Size() > MAXIMUM_BYTES - CELL_HEADER_BYTES) return false;

		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(atZero ? VERSION_AT_ZERO : VERSION);
		writer.WriteUInt16(0);
		writer.WriteUInt64(payload.Size());
		WriteCellHash(writer, Hasher::Of(payload.Bytes()));
		writer.WriteRaw(payload.Bytes().data(), payload.Size());
		return true;
	}

	CellBundleStatus CellBundle::Read(std::span<const std::byte> bytes, CellBundle &out) {
		using enum CellBundleStatus;
		if (bytes.size() > MAXIMUM_BYTES) return OverLimit;
		core::ByteReader header(bytes);
		const uint32_t magic = header.ReadUInt32();
		const uint16_t version = header.ReadUInt16();
		const uint16_t reserved = header.ReadUInt16();
		if (header.Failed() || magic != MAGIC) return Malformed;
		if (version != VERSION && version != VERSION_AT_ZERO) return UnsupportedVersion;
		const uint64_t length = header.ReadUInt64();
		const ContentHash root = ReadCellHash(header);
		if (header.Failed() || reserved != 0 || length != header.Remaining()) return Malformed;
		const std::span<const std::byte> payload = bytes.subspan(header.Position());
		// Before the parse, so a damaged file is reported as damaged and not as
		// whichever field the damage landed on.
		if (Hasher::Of(payload) != root) return RootMismatch;

		core::ByteReader reader(payload);
		CellBundle bundle;
		bundle.Cell = ReadText(reader);
		bundle.Coordinate = ReadAxes(reader);
		for (float &edge : bundle.CellSize)
			edge = reader.ReadFloat();
		if (version != VERSION_AT_ZERO) {
			for (double &axis : bundle.Origin)
				axis = reader.ReadDouble();
			if (AtWorldZero(bundle.Origin)) return Malformed;
		}
		bundle.DocumentVersion = reader.ReadUInt32();
		bundle.EntityCount = reader.ReadUInt32();

		CellBundleStatus status = ReadRows(reader, MAXIMUM_REQUIRED_CELLS, 4, bundle.RequiredCells, [&] {
			return ReadText(reader);
		});
		if (status != Ok) return status;
		status = ReadRows(reader, MAXIMUM_ASSETS, 4 + ContentHash::BYTES + 1, bundle.Assets, [&] {
			CellAssetDependency asset;
			asset.Name = ReadText(reader);
			asset.Root = ReadCellHash(reader);
			asset.Class = static_cast<CellDependencyClass>(reader.ReadUInt8());
			return asset;
		});
		if (status != Ok) return status;
		status = ReadRows(reader, MAXIMUM_ROOTS, 4 * 4 + 2 * 12, bundle.Roots, [&] {
			CellRoot row;
			row.Item = reader.ReadUInt32();
			row.Name = ReadText(reader);
			row.Parent = ReadText(reader);
			row.Order = reader.ReadUInt32();
			row.CoverageMinimum = ReadAxes(reader);
			row.CoverageMaximum = ReadAxes(reader);
			return row;
		});
		if (status != Ok) return status;
		status = ReadRows(reader, MAXIMUM_ANCHORS, 8, bundle.Anchors, [&] {
			CellAnchor anchor;
			anchor.Item = reader.ReadUInt32();
			anchor.Name = ReadText(reader);
			return anchor;
		});
		if (status != Ok) return status;
		status = ReadRows(reader, MAXIMUM_REFERENCES, 16, bundle.References, [&] {
			CellReference reference;
			reference.Item = reader.ReadUInt32();
			reference.Component = ReadText(reader);
			reference.Property = ReadText(reader);
			reference.Target = ReadText(reader);
			return reference;
		});
		if (status != Ok) return status;

		const uint32_t documentBytes = reader.ReadUInt32();
		const std::span<const std::byte> document = reader.ReadRawView(documentBytes);
		if (!reader.AtEnd()) return Malformed;
		bundle.Document.assign(reinterpret_cast<const char *>(document.data()), document.size());
		if (status = bundle.Validate(); status != Ok) return status;
		out = std::move(bundle);
		return Ok;
	}

	namespace {
		constexpr std::string_view CELL_EXTENSION = ".acell";
		// Of the hash in a baked bundle's name, as many as a proxy's file has.
		constexpr size_t CELL_HASH_DIGITS = 16;
	}

	std::string CellBundleName(std::string_view world, const std::array<int32_t, 3> &coordinate) {
		constexpr std::string_view DIGITS = "0123456789ABCDEF";
		std::string name = "cells/";
		for (const char character : world) {
			const auto byte = static_cast<unsigned char>(character);
			const bool plain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
							   (byte >= '0' && byte <= '9') || byte == '_' || byte == '-';
			if (plain) {
				name.push_back(character);
			} else {
				name.push_back('%');
				name.push_back(DIGITS[byte >> 4]);
				name.push_back(DIGITS[byte & 0x0Fu]);
			}
		}
		if (IsGroupCoordinate(coordinate))
			return name.append("/group_").append(std::to_string(coordinate[1])).append(".acell");
		name.append("/").append(std::to_string(coordinate[0]));
		name.append("_").append(std::to_string(coordinate[1]));
		name.append("_").append(std::to_string(coordinate[2]));
		name.append(".acell");
		return name;
	}

	std::string BakedCellName(
		std::string_view world, const std::array<int32_t, 3> &coordinate, const ContentHash &contents
	) {
		std::string name = CellBundleName(world, coordinate);
		name.insert(name.size() - CELL_EXTENSION.size(), "." + contents.ToHex().substr(0, CELL_HASH_DIGITS));
		return name;
	}

	std::string CellContentPlace(std::string_view name) {
		if (!name.starts_with("cells/")) return {};
		std::string place(name);
		const size_t dot = name.find_last_of('.');
		if (dot == std::string_view::npos || dot <= CELL_HASH_DIGITS) return place;
		const size_t before = dot - CELL_HASH_DIGITS - 1;
		const std::string_view hash = name.substr(before + 1, CELL_HASH_DIGITS);
		if (name[before] == '.' && hash.find_first_not_of("0123456789abcdef") == std::string_view::npos)
			place.erase(before, CELL_HASH_DIGITS + 1);
		return place;
	}

	std::string CellBundleBlock(std::string_view bundle) {
		const std::string whole = CellContentPlace(bundle);
		std::string_view name = whole;
		const size_t slash = name.find_last_of('/');
		if (!name.ends_with(CELL_EXTENSION) || slash < 6) return {};
		name.remove_suffix(CELL_EXTENSION.size());
		std::string_view place = name.substr(slash + 1);
		if (place.starts_with("group_")) return std::string(name);
		std::string block(name.substr(0, slash));
		for (int axis = 0; axis < 3; axis++) {
			int32_t at = 0;
			const auto [end, failed] = std::from_chars(place.data(), place.data() + place.size(), at);
			if (failed != std::errc{}) return {};
			place.remove_prefix(static_cast<size_t>(end - place.data()));
			if (axis < 2 ? !place.starts_with('_') : !place.empty()) return {};
			if (axis < 2) place.remove_prefix(1);
			// Rounds down on both sides of the origin.
			block.append(axis == 0 ? "/" : "_").append(std::to_string(at >> 1));
		}
		return block;
	}
}
