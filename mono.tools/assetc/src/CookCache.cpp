#include "CookCache.hpp"

#include <engine/core/Bytes.hpp>

#include <assetc/ImageGraph.hpp>
#include <fstream>

namespace assetc {

	namespace fs = std::filesystem;

	namespace {
		using engine::assets::ContentHash;
		using engine::assets::Hasher;
		using engine::core::ByteReader;
		using engine::core::ByteWriter;

		// More rows, notes or files than one source can honestly have. A count
		// over it is a damaged record.
		constexpr uint32_t MAXIMUM_ENTRIES = 1u << 20;
		constexpr std::streamoff MAXIMUM_RECORD_BYTES = 256ll * 1024 * 1024;

		void WriteHash(ByteWriter &writer, const ContentHash &hash) {
			writer.WriteRaw(hash.Digest.data(), hash.Digest.size());
		}

		ContentHash ReadHash(ByteReader &reader) {
			ContentHash hash;
			(void)reader.ReadRaw(hash.Digest.data(), hash.Digest.size());
			return hash;
		}

		ContentHash LedgerKey(const fs::path &output) {
			std::error_code error;
			fs::path whole = fs::weakly_canonical(output, error);
			if (error) whole = output.lexically_normal();
			ByteWriter key;
			key.WriteString("outputs");
			key.WriteString(whole.generic_string());
			return Hasher::Of(key.Bytes());
		}

		// Hashes the names as well as the states, so a cook that read one more
		// file never answers for one that read one less.
		class ResultKey {
		  public:
			explicit ResultKey(const ContentHash &action) {
				Writer.WriteString("result");
				WriteHash(Writer, action);
			}
			void Add(const Dependency &dependency, const ContentHash &state) {
				Writer.WriteUInt8(static_cast<uint8_t>(dependency.Kind));
				Writer.WriteString(dependency.Name);
				WriteHash(Writer, state);
			}
			ContentHash Finish() const {
				return Hasher::Of(Writer.Bytes());
			}

		  private:
			ByteWriter Writer;
		};
	}

	std::optional<CookCache> CookCache::Open(const fs::path &directory) {
		auto chunks = engine::assets::ChunkStore::Open(directory / "objects", true);
		std::error_code error;
		fs::create_directories(directory / "records", error);
		if (!chunks || error) return std::nullopt;
		return CookCache(directory / "records", std::move(*chunks));
	}

	fs::path CookCache::PathOf(const ContentHash &key) const {
		const std::string name = key.ToHex();
		return Records / name.substr(0, 2) / name;
	}

	std::optional<std::vector<std::byte>> CookCache::ReadRecord(const ContentHash &key) const {
		std::ifstream file(PathOf(key), std::ios::binary | std::ios::ate);
		if (!file) return std::nullopt;
		const std::streamoff length = file.tellg();
		if (length < static_cast<std::streamoff>(ContentHash::BYTES) || length > MAXIMUM_RECORD_BYTES)
			return std::nullopt;
		std::vector<std::byte> bytes(static_cast<size_t>(length));
		file.seekg(0);
		file.read(reinterpret_cast<char *>(bytes.data()), length);
		if (file.gcount() != length) return std::nullopt;

		ByteReader reader(bytes);
		const ContentHash claimed = ReadHash(reader);
		bytes.erase(bytes.begin(), bytes.begin() + ContentHash::BYTES);
		if (Hasher::Of(bytes) != claimed) return std::nullopt;
		return bytes;
	}

	bool CookCache::WriteRecord(const ContentHash &key, std::span<const std::byte> body) const {
		ByteWriter writer;
		WriteHash(writer, Hasher::Of(body));
		writer.WriteRaw(body.data(), body.size());
		std::string ignored;
		return PublishImageGraphTexture(PathOf(key), writer.Bytes(), ignored);
	}

	std::optional<CookResult> CookCache::Find(const ContentHash &action, const StateOf &state) const {
		const auto listed = ReadRecord(action);
		if (!listed) return std::nullopt;
		ResultKey key(action);
		ByteReader names(*listed);
		const uint32_t count = names.ReadUInt32();
		if (count > MAXIMUM_ENTRIES) return std::nullopt;
		for (uint32_t index = 0; index < count; index++) {
			Dependency dependency;
			const uint8_t kind = names.ReadUInt8();
			dependency.Name = names.ReadString();
			if (names.Failed() || kind > static_cast<uint8_t>(Dependency::Way::Answer)) return std::nullopt;
			dependency.Kind = static_cast<Dependency::Way>(kind);
			key.Add(dependency, state(dependency));
		}
		if (names.Failed() || !names.AtEnd()) return std::nullopt;

		const auto record = ReadRecord(key.Finish());
		if (!record) return std::nullopt;
		ByteReader reader(*record);
		CookResult result;
		result.SourceBytes = reader.ReadUInt64();
		result.DanglingTextures = static_cast<size_t>(reader.ReadUInt64());
		const uint32_t rows = reader.ReadUInt32();
		if (rows > MAXIMUM_ENTRIES) return std::nullopt;
		for (uint32_t index = 0; index < rows && !reader.Failed(); index++) {
			Baked row;
			row.Source = reader.ReadString();
			row.Output = reader.ReadString();
			row.Kind = static_cast<engine::assets::AssetKind>(reader.ReadUInt8());
			row.Profile = static_cast<engine::assets::DeliveryProfile>(reader.ReadUInt8());
			row.Bytes = reader.ReadUInt64();
			const ContentHash payload = ReadHash(reader);
			// A row without its bytes is a cook that has to happen again.
			if (reader.Failed() || !Chunks.Contains(payload)) return std::nullopt;
			result.Rows.push_back(std::move(row));
			result.Payloads.push_back(payload);
		}
		const uint32_t notes = reader.ReadUInt32();
		if (notes > MAXIMUM_ENTRIES) return std::nullopt;
		for (uint32_t index = 0; index < notes && !reader.Failed(); index++) {
			Note note;
			note.Severity = static_cast<engine::bake::ImportSeverity>(reader.ReadUInt8());
			note.File = reader.ReadString();
			note.Node = reader.ReadString();
			note.Reason = reader.ReadString();
			result.Notes.push_back(std::move(note));
		}
		if (reader.Failed() || !reader.AtEnd()) return std::nullopt;
		return result;
	}

	OutputLedger CookCache::ReadOutputs(const fs::path &output) const {
		OutputLedger ledger;
		const auto record = ReadRecord(LedgerKey(output));
		if (!record) return ledger;
		ByteReader reader(*record);
		const uint32_t count = reader.ReadUInt32();
		for (uint32_t index = 0; index < count && !reader.Failed(); index++) {
			WrittenOutput &entry = ledger[std::string(reader.ReadString())];
			entry.Hash = ReadHash(reader);
			const uint32_t sources = reader.ReadUInt32();
			for (uint32_t source = 0; source < sources && !reader.Failed(); source++)
				entry.Sources.emplace(reader.ReadString());
		}
		if (reader.Failed() || !reader.AtEnd()) return {};
		return ledger;
	}

	bool CookCache::WriteOutputs(const fs::path &output, const OutputLedger &ledger) const {
		ByteWriter writer;
		writer.WriteUInt32(static_cast<uint32_t>(ledger.size()));
		for (const auto &[name, entry] : ledger) {
			writer.WriteString(name);
			WriteHash(writer, entry.Hash);
			writer.WriteUInt32(static_cast<uint32_t>(entry.Sources.size()));
			for (const std::string &source : entry.Sources)
				writer.WriteString(source);
		}
		return WriteRecord(LedgerKey(output), writer.Bytes());
	}

	bool CookCache::Store(
		const ContentHash &action, const std::map<Dependency, ContentHash> &reads, const CookResult &result
	) {
		ByteWriter record;
		record.WriteUInt64(result.SourceBytes);
		record.WriteUInt64(result.DanglingTextures);
		record.WriteUInt32(static_cast<uint32_t>(result.Rows.size()));
		for (size_t index = 0; index < result.Rows.size(); index++) {
			const Baked &row = result.Rows[index];
			// Payloads first and the record last, so a run that stops half way
			// leaves nothing that claims to be whole.
			if (!Chunks.Write(result.Payloads[index], row.Payload)) return false;
			record.WriteString(row.Source);
			record.WriteString(row.Output);
			record.WriteUInt8(static_cast<uint8_t>(row.Kind));
			record.WriteUInt8(static_cast<uint8_t>(row.Profile));
			record.WriteUInt64(row.Bytes);
			WriteHash(record, result.Payloads[index]);
		}
		record.WriteUInt32(static_cast<uint32_t>(result.Notes.size()));
		for (const Note &note : result.Notes) {
			record.WriteUInt8(static_cast<uint8_t>(note.Severity));
			record.WriteString(note.File);
			record.WriteString(note.Node);
			record.WriteString(note.Reason);
		}

		ResultKey key(action);
		ByteWriter listed;
		listed.WriteUInt32(static_cast<uint32_t>(reads.size()));
		for (const auto &[dependency, state] : reads) {
			key.Add(dependency, state);
			listed.WriteUInt8(static_cast<uint8_t>(dependency.Kind));
			listed.WriteString(dependency.Name);
		}
		return WriteRecord(key.Finish(), record.Bytes()) && WriteRecord(action, listed.Bytes());
	}
}
