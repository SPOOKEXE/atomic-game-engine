#include <engine/assets/Bundle.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>

#include <cstdint>
#include <emscripten/em_js.h>
#include <fstream>
#include <functional>
#include <set>
#include <string>

// The demo assets lie beside the page as `demoassets/...`, and mono.browserclient packs the list
// of their names. A request that holds up its thread is allowed in a worker, and every thread of
// the client is one. The browser keeps what it fetched.
//
// Fetches and answers how many bytes there are, or below zero.
// clang-format off
EM_JS(double, atomic_demo_fetch, (const char *name), {
	const path = UTF8ToString(name).split("/").map(encodeURIComponent).join("/");
	try {
		const request = new XMLHttpRequest();
		request.open("GET", new URL(path, globalThis.location.href), false);
		request.responseType = "arraybuffer";
		request.send();
		if (request.status !== 200) return -1;
		globalThis.atomicDemo = new Uint8Array(request.response);
		return globalThis.atomicDemo.length;
	} catch {
		return -1;
	}
});

EM_JS(void, atomic_demo_take, (void *bytes), {
	HEAPU8.set(globalThis.atomicDemo, bytes);
	globalThis.atomicDemo = undefined;
});
// clang-format on

namespace engine::assets {
	namespace {
		const std::set<std::string, std::less<>> &Names() {
			static const std::set<std::string, std::less<>> names = [] {
				std::set<std::string, std::less<>> read;
				std::ifstream file(core::Paths::Base() / "demoassets.txt");
				for (std::string line; std::getline(file, line);)
					read.insert(line);
				return read;
			}();
			return names;
		}

		bool Has(std::string_view name) {
			return Names().contains(name);
		}

		std::optional<std::vector<std::byte>> Read(std::string_view name) {
			const double size = atomic_demo_fetch(std::string(name).c_str());
			if (size < 0) {
				ENGINE_WARN("the page's server did not send {}", name);
				return std::nullopt;
			}
			std::vector<std::byte> bytes(static_cast<size_t>(size));
			atomic_demo_take(bytes.data());
			return bytes;
		}
	}

	BundleArchives LinkedBundle() {
		return {.Remote = {.Has = Has, .Read = Read}};
	}
}
