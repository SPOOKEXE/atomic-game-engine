#include "resources/ShaderPrograms.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/Version.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <random>
#include <span>
#include <spirv-tools/libspirv.h>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// Raise it when `ShaderCompiler` makes other words of the same text, or a file is laid
		// out in another way. The engine's and the tools' versions are in the key beside it.
		constexpr uint32_t RECIPE = 1;

		constexpr uint32_t PROGRAM_MAGIC = 0x50534741u;

		// More than any program has. A longer file is not one of ours.
		constexpr uint64_t MAXIMUM_FILE_BYTES = uint64_t(16) << 20;

		// What a trim leaves of the limit, so that the next write does not trim again.
		constexpr double TRIMMED = 0.75;

		constexpr std::string_view SUFFIX = ".program";

		std::filesystem::path FileOf(const std::filesystem::path &folder, const assets::ContentHash &key) {
			const std::string name = key.ToHex();
			// Two letters a folder, as some file systems are slow with thousands in one.
			return folder / name.substr(0, 2) / (name + std::string(SUFFIX));
		}

		// A name no other writer has, in this process or another.
		std::filesystem::path StagingFor(const std::filesystem::path &path) {
			static const uint32_t process = std::random_device{}();
			static std::atomic<uint64_t> serial{0};
			std::filesystem::path staging = path;
			staging += "." + std::to_string(process) + "-" + std::to_string(++serial) + ".partial";
			return staging;
		}

		size_t BytesOf(const ShaderCompilation &program) {
			return sizeof(program) + program.SpirV.size() * sizeof(uint32_t);
		}
	}

	ShaderPrograms::ShaderPrograms(Limits limits) : Held(limits) {}

	const std::shared_ptr<ShaderPrograms> &ShaderPrograms::Shared() {
		static const std::shared_ptr<ShaderPrograms> shared = std::make_shared<ShaderPrograms>();
		return shared;
	}

	assets::ContentHash
	ShaderPrograms::KeyOf(ShaderStage stage, std::string_view source, ShaderEffort effort) {
		static const std::string maker = std::to_string(RECIPE) + '\n' + std::string(core::Version()) + '\n' +
										 spvSoftwareVersionDetailsString() + '\n';
		assets::Hasher hasher;
		const std::byte kind[] = {static_cast<std::byte>(stage), static_cast<std::byte>(effort)};
		hasher.Update(std::as_bytes(std::span(maker)));
		hasher.Update(kind);
		hasher.Update(std::as_bytes(std::span(source)));
		return hasher.Finish();
	}

	void ShaderPrograms::Keep(std::filesystem::path folder) {
		const std::scoped_lock lock(FolderMutex, Mutex);
		Root = std::move(folder);
		Counted = false;
		FolderBytes = 0;
	}

	std::filesystem::path ShaderPrograms::Folder() const {
		const std::scoped_lock lock(Mutex);
		return Root;
	}

	void ShaderPrograms::Warm() {
		(void)Compiler.Compile("#version 450\nvoid main() {}\n", ShaderStage::Fragment, "warmup");
	}

	size_t ShaderPrograms::Compiled() const {
		const std::scoped_lock lock(Mutex);
		return CompiledCount;
	}

	std::shared_ptr<const ShaderCompilation> ShaderPrograms::Find(const assets::ContentHash &key) {
		const std::scoped_lock lock(Mutex);
		const auto found = Entries.find(key);
		if (found == Entries.end() || found->second.Program == nullptr) return nullptr;
		found->second.Used = ++Clock;
		return found->second.Program;
	}

	std::shared_ptr<const ShaderCompilation> ShaderPrograms::Make(
		ShaderStage stage, std::string_view source, std::string_view name, ShaderEffort effort
	) {
		const assets::ContentHash key = KeyOf(stage, source, effort);
		{
			std::unique_lock lock(Mutex);
			for (;;) {
				const auto [entry, mine] = Entries.try_emplace(key);
				if (mine) break;
				if (entry->second.Program != nullptr) {
					entry->second.Used = ++Clock;
					core::Metrics::Count("shader.programs.shared", 1);
					return entry->second.Program;
				}
				// Gone when that thread's failed. This one then makes its own, for its own name.
				ENGINE_PROFILE_CAT("shader made elsewhere", core::ProfileCategory::Idle);
				Arrived.wait(lock);
			}
		}

		std::shared_ptr<const ShaderCompilation> program;
		bool compiled = false;
		try {
			program = Read(key);
			if (program == nullptr) {
				program =
					std::make_shared<const ShaderCompilation>(Compiler.Compile(source, stage, name, effort));
				compiled = true;
			}
		} catch (...) {
			// Whoever waits for it would wait without end.
			const std::scoped_lock lock(Mutex);
			Entries.erase(key);
			Arrived.notify_all();
			throw;
		}
		core::Metrics::Count(compiled ? "shader.programs.compiled" : "shader.programs.read", 1);
		{
			const std::scoped_lock lock(Mutex);
			CompiledCount += compiled ? 1 : 0;
			if (program->Failed) {
				Entries.erase(key);
			} else {
				Entry &entry = Entries[key];
				entry = {program, BytesOf(*program), ++Clock};
				Bytes += entry.Bytes;
				while (Bytes > Held.Memory) {
					auto oldest = Entries.end();
					for (auto other = Entries.begin(); other != Entries.end(); ++other)
						if (other->second.Program != nullptr && other->first != key &&
							(oldest == Entries.end() || other->second.Used < oldest->second.Used))
							oldest = other;
					if (oldest == Entries.end()) break;
					Bytes -= oldest->second.Bytes;
					Entries.erase(oldest);
				}
			}
			Arrived.notify_all();
		}
		// After it was handed out, as nobody waits for a file.
		if (compiled && !program->Failed) Write(key, *program);
		return program;
	}

	std::shared_ptr<const ShaderCompilation> ShaderPrograms::Read(const assets::ContentHash &key) const {
		const std::filesystem::path folder = Folder();
		if (folder.empty()) return nullptr;
		ENGINE_PROFILE_CAT("shader read", core::ProfileCategory::Assets);
		const std::filesystem::path path = FileOf(folder, key);
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		if (!file) return nullptr;
		const std::streamoff size = file.tellg();
		if (size <= 0 || static_cast<uint64_t>(size) > MAXIMUM_FILE_BYTES) return nullptr;
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		file.seekg(0);
		file.read(reinterpret_cast<char *>(bytes.data()), size);
		if (!file) return nullptr;

		// The hash says that the file is whole. The words in it passed `AdmitShaderModule`
		// before they were optimised and written, and only this class writes here, so they
		// are not validated again.
		core::ByteReader reader(bytes);
		assets::ContentHash hash, named;
		if (reader.ReadUInt32() != PROGRAM_MAGIC || !reader.ReadRaw(hash.Digest.data(), hash.Digest.size()))
			return nullptr;
		const size_t head = sizeof(uint32_t) + hash.Digest.size();
		if (assets::Hasher::Of(std::span<const std::byte>(bytes).subspan(head)) != hash ||
			!reader.ReadRaw(named.Digest.data(), named.Digest.size()) || named != key)
			return nullptr;

		ShaderCompilation program;
		const uint32_t steps = reader.ReadUInt32();
		if (steps > reader.Remaining()) return nullptr;
		for (uint32_t index = 0; index < steps; ++index) {
			ShaderOptimizationStep &step = program.Optimizations.emplace_back();
			step.Kind = static_cast<ShaderOptimizationKind>(reader.ReadUInt8());
			step.BeforeInstructions = reader.ReadUInt32();
			step.AfterInstructions = reader.ReadUInt32();
			step.Changed = reader.ReadBool();
		}
		const uint32_t words = reader.ReadUInt32();
		if (reader.Failed() || words == 0 || reader.Remaining() != size_t(words) * sizeof(uint32_t))
			return nullptr;
		program.SpirV.resize(words);
		for (uint32_t &word : program.SpirV)
			word = reader.ReadUInt32();
		program.Capabilities = InspectShaderCapabilities(program.SpirV);
		file.close();
		// The date says which files are in use, for `Trim`.
		std::error_code ignored;
		std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), ignored);
		return std::make_shared<const ShaderCompilation>(std::move(program));
	}

	void ShaderPrograms::Write(const assets::ContentHash &key, const ShaderCompilation &program) {
		const std::filesystem::path folder = Folder();
		if (folder.empty()) return;
		ENGINE_PROFILE_CAT("shader write", core::ProfileCategory::Assets);
		core::ByteWriter body;
		body.WriteRaw(key.Digest.data(), key.Digest.size());
		body.WriteUInt32(static_cast<uint32_t>(program.Optimizations.size()));
		for (const ShaderOptimizationStep &step : program.Optimizations) {
			body.WriteUInt8(static_cast<uint8_t>(step.Kind));
			body.WriteUInt32(step.BeforeInstructions);
			body.WriteUInt32(step.AfterInstructions);
			body.WriteBool(step.Changed);
		}
		body.WriteUInt32(static_cast<uint32_t>(program.SpirV.size()));
		for (const uint32_t word : program.SpirV)
			body.WriteUInt32(word);
		const assets::ContentHash hash = assets::Hasher::Of(body.Bytes());
		core::ByteWriter head;
		head.WriteUInt32(PROGRAM_MAGIC);
		head.WriteRaw(hash.Digest.data(), hash.Digest.size());

		// Written beside it and moved into place, as another program may read it meanwhile.
		// A folder that cannot be written costs the next run its time and nothing else.
		const std::filesystem::path path = FileOf(folder, key);
		const std::filesystem::path staging = StagingFor(path);
		std::error_code failure;
		std::filesystem::create_directories(path.parent_path(), failure);
		{
			std::ofstream file(staging, std::ios::binary | std::ios::trunc);
			for (const std::span<const std::byte> part : {head.Bytes(), body.Bytes()})
				file.write(
					reinterpret_cast<const char *>(part.data()), static_cast<std::streamsize>(part.size())
				);
			file.close();
			if (!file) failure = std::make_error_code(std::errc::io_error);
		}
		if (!failure) std::filesystem::rename(staging, path, failure);
		if (failure) {
			ENGINE_DEBUG("a compiled shader was not kept in {}: {}", folder.string(), failure.message());
			std::filesystem::remove(staging, failure);
			return;
		}

		const std::scoped_lock lock(FolderMutex);
		FolderBytes += head.Bytes().size() + body.Bytes().size();
		if (!Counted || FolderBytes > Held.Folder) Trim(folder);
	}

	void ShaderPrograms::Trim(const std::filesystem::path &folder) {
		ENGINE_PROFILE_CAT("shader folder trim", core::ProfileCategory::Assets);
		struct File {
			std::filesystem::file_time_type Used;
			uint64_t Bytes = 0;
			std::filesystem::path Path;
		};
		// A file another program removes meanwhile is one less, and no failure.
		std::vector<File> files;
		uint64_t total = 0;
		std::error_code failure;
		for (std::filesystem::recursive_directory_iterator entry(folder, failure), end;
			 !failure && entry != end;
			 entry.increment(failure)) {
			std::error_code gone;
			if (!entry->is_regular_file(gone) || gone) continue;
			File file{entry->last_write_time(gone), 0, entry->path()};
			if (!gone) file.Bytes = entry->file_size(gone);
			if (gone) continue;
			total += file.Bytes;
			files.push_back(std::move(file));
		}
		if (total > Held.Folder) {
			std::ranges::sort(files, {}, &File::Used);
			const auto left = static_cast<uint64_t>(static_cast<double>(Held.Folder) * TRIMMED);
			for (const File &file : files) {
				if (total <= left) break;
				std::error_code ignored;
				if (std::filesystem::remove(file.Path, ignored)) total -= file.Bytes;
			}
		}
		Counted = true;
		FolderBytes = total;
	}
}
