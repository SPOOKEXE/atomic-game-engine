#pragma once

// The asset import job's control tools: `asset_import`, `asset_import_status`
// and `asset_import_cancel`. They drive the object the assets panel drives, so
// an import started by either one is seen, counted and stopped by both.

#include "AssetImport.hpp"

#include <engine/control/Surface.hpp>

#include <studio/ContentSources.hpp>
#include <vector>

namespace studio {

	// @param imports Outlives the tools.
	// @param content Read at each call, for the copies and levels a request does
	//                not state itself. Outlives the tools.
	std::vector<engine::control::Tool> AssetImportTools(AssetImports &imports, const ContentSources &content);
}
