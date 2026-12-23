#pragma once

// The cook's command line, once for every tool that has one.

#include <assetc/Bake.hpp>
#include <string>

namespace engine::core {
	class Arguments;
}

namespace assetc {

	// Adds `--cache`, `--profiles`, `--mobile-texture`, `--mesh-lods` and
	// `--report`.
	//
	// @since v0.28
	void DeclareCookOptions(engine::core::Arguments &arguments);

	// Reads them into `settings`, leaving what was not given as it was.
	//
	// @return `false` with the option and the reason in `failure`.
	// @since v0.28
	bool ReadCookOptions(const engine::core::Arguments &arguments, Settings &settings, std::string &failure);

	// Logs what the run found and counted, and writes `--report` when it was
	// asked for.
	//
	// @return `false` when the report file could not be written.
	// @since v0.28
	bool FinishCook(const engine::core::Arguments &arguments, const Report &report);
}
