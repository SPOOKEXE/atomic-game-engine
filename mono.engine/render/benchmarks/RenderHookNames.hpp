#pragma once

#include <engine/render/pipeline/PipelineReaders.hpp>

#include <initializer_list>
#include <string>

namespace engine::render::bench {
	// The hooks a report's numbers were read from, printed beside them:
	// ` hooks=render.pass-gpu,render.particles`. Recording them costs a little CPU
	// time in the frames measured.
	inline std::string HookNames(std::initializer_list<RenderBoundary> boundaries) {
		std::string names = " hooks=";
		for (const RenderBoundary boundary : boundaries) {
			if (names.back() != '=') names += ',';
			names += Describe(boundary);
		}
		return names;
	}
}
