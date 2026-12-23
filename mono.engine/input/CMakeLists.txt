# L12 [client]. Presentation-side, so it is absent from the server binary
# entirely - a server-side script that reaches for input fails because the class
# was never registered into that binary, not because a check rejected it.

mono_add_library(input
	TIER client
	DEPS
		Engine::core

		# **L7, `shared`, and it is a public dependency.** `Translate.hpp` writes
		# `scene::InputState` and names it in its own signature, because that is
		# the whole job: this module is where an SDL keycode becomes a name, and
		# the name lives on a resource a script can reach. That is what is left
		# here after v0.19 moved `Action` to `mono.client`, and it is the half
		# that is genuinely the engine's.
		Engine::scene

		# Public for the same reason: `Devices.hpp` turns those events into
		# `inputactions::PhysicalEvent`s and the devices that made them.
		Engine::inputactions

	# SDL_Event appears in the public header: this module translates events, it
	# does not own the loop that pumps them.
	VENDOR_PUBLIC SDL3::SDL3
)
