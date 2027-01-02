#pragma once

// The files of the page, built into the program from `web/`.

#include <span>
#include <string_view>

namespace engine::dashboard {
	struct PageFile {
		// Such as `app.js`. `index.html` also answers for `/`.
		std::string_view Name;
		std::string_view Text;
	};

	std::span<const PageFile> PageFiles();
}
