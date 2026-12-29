#pragma once

// Compiled GLSL, held under the text it was compiled from.
//
// Every library of a process shares one of these, so a text that several worlds or views
// draw with is compiled once, whichever asks first. With a folder it also outlives the
// process: the next run, and any other program of this build, reads what was made before.
//
// A key holds everything the words depend on, so an entry is never wrong, only unused.
//
// @tier L12 · client

#include <engine/assets/ContentHash.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>

namespace engine::render {
	class ShaderPrograms {
	  public:
		// What stays in memory and in the folder. The one used longest ago goes first.
		struct Limits {
			size_t Memory = size_t(64) << 20;
			uint64_t Folder = uint64_t(256) << 20;
		};

		ShaderPrograms() : ShaderPrograms(Limits{}) {}
		explicit ShaderPrograms(Limits limits);

		// The one every library uses unless it is given another.
		static const std::shared_ptr<ShaderPrograms> &Shared();

		// What a text of one stage is held under: the stage, the text, the effort, and what
		// compiled it.
		static assets::ContentHash
		KeyOf(ShaderStage stage, std::string_view source, ShaderEffort effort = ShaderEffort::Folded);

		// Reads and writes programs in `folder` from now on. Empty stops that.
		// @threadsafe
		void Keep(std::filesystem::path folder);

		// What is in memory. Does not look at the folder, and waits for nobody.
		//
		// @return Null when it is not there.
		// @threadsafe
		std::shared_ptr<const ShaderCompilation> Find(const assets::ContentHash &key);

		// The program of this text: from memory, from the folder, or compiled. A
		// text that another thread is making is waited for. A failure is not kept.
		//
		// @param name As for `ShaderCompiler::Compile`; it is no part of the key.
		// @threadsafe
		std::shared_ptr<const ShaderCompilation> Make(
			ShaderStage stage,
			std::string_view source,
			std::string_view name,
			ShaderEffort effort = ShaderEffort::Folded
		);

		// Compiles next to nothing, for what glslang builds on the first call in a process.
		// @threadsafe
		void Warm();

		// How many texts `Make` gave to the compiler.
		size_t Compiled() const;

	  private:
		struct Entry {
			// Null while a thread makes it.
			std::shared_ptr<const ShaderCompilation> Program;
			size_t Bytes = 0;
			uint64_t Used = 0;
		};

		// The program in the folder, or null.
		std::shared_ptr<const ShaderCompilation> Read(const assets::ContentHash &key) const;
		void Write(const assets::ContentHash &key, const ShaderCompilation &program);
		// Removes the files read longest ago until the folder is well within its limit.
		void Trim(const std::filesystem::path &folder);
		std::filesystem::path Folder() const;

		const Limits Held;
		ShaderCompiler Compiler;

		mutable std::mutex Mutex;
		std::condition_variable Arrived;
		std::map<assets::ContentHash, Entry> Entries;
		size_t Bytes = 0;
		uint64_t Clock = 0;
		size_t CompiledCount = 0;
		std::filesystem::path Root;

		// Guards what is known of the folder's size, which is counted at the first write.
		std::mutex FolderMutex;
		bool Counted = false;
		uint64_t FolderBytes = 0;
	};
}
