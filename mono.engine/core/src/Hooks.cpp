#include <engine/core/Hooks.hpp>
#include <engine/core/TestHook.hpp>

#include <type_traits>

// Compiled in every preset, so a build with `MONO_TEST_HOOKS` off that still
// holds a test hook fails here rather than shipping one.
namespace engine::core {

#if ENGINE_TEST_HOOKS
	static_assert(HookMask(HookFamily::Test).Has(HookFamily::Test));
#else
	static_assert(std::is_empty_v<TestHook>);
	static_assert(!TestHook{}.Armed() && !TestHook{}.ArmedWith(0) && !TestHook{}.Consume());
	static_assert(HookMask(HookFamily::Test).IsEmpty());
#endif
}
