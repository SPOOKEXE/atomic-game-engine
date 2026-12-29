#include "LuauCode.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/scriptluau/Runtime.hpp>

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace engine::script {

	namespace {
		// Text and byte code held before the cache starts again, which costs a
		// recompile and nothing else.
		constexpr size_t MAXIMUM_BYTES = 64u * 1024u * 1024u;

		struct CodeCache {
			std::mutex Lock;
			// The settings byte, then the whole text: a hash alone could hand one
			// script the code of another.
			std::unordered_map<std::string, std::shared_ptr<const std::string>> Code;
			size_t Bytes = 0;
			std::atomic<uint64_t> Compiled{0};
		};

		CodeCache &Cache() {
			static CodeCache cache;
			return cache;
		}
	}

	std::shared_ptr<const std::string>
	SharedLuauCode(std::string_view source, uint8_t settings, const std::function<std::string()> &compile) {
		CodeCache &cache = Cache();
		std::string key;
		key.reserve(source.size() + 1);
		key.append(1, static_cast<char>(settings)).append(source);
		{
			const std::scoped_lock held(cache.Lock);
			if (const auto found = cache.Code.find(key); found != cache.Code.end()) return found->second;
		}

		std::string made = compile();
		if (made.empty()) return nullptr;
		cache.Compiled.fetch_add(1, std::memory_order_relaxed);
		core::FrameGraph::Count("scripts compiled", core::ProfileCategory::Script, 1.0);
		auto code = std::make_shared<const std::string>(std::move(made));

		const size_t bytes = key.size() + code->size();
		if (bytes > MAXIMUM_BYTES) return code;
		const std::scoped_lock held(cache.Lock);
		if (cache.Bytes + bytes > MAXIMUM_BYTES) {
			cache.Code.clear();
			cache.Bytes = 0;
		}
		const auto [kept, added] = cache.Code.try_emplace(std::move(key), std::move(code));
		if (added) cache.Bytes += bytes;
		return kept->second;
	}

	uint64_t CompiledLuauChunks() {
		return Cache().Compiled.load(std::memory_order_relaxed);
	}
}
