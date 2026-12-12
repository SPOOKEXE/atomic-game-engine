#pragma once

// `KinematicsService`'s solvers live in `core/Kinematics.hpp`; this name keeps
// the service's spelling.
//
// @tier L9 · shared

#include <engine/core/Kinematics.hpp>

namespace engine::script {
	namespace kinematics = core::kinematics;
}
