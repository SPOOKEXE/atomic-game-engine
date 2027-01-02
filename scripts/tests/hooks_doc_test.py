#!/usr/bin/env python3
"""Focused checks for the hook registry checker, against a synthetic tree."""

from __future__ import annotations

import contextlib
import json
import sys
import tempfile
import unittest
from importlib.util import module_from_spec, spec_from_file_location
from io import StringIO
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = spec_from_file_location("hooks_doc", ROOT / "scripts" / "checks" / "hooks-doc.py")
if SPEC is None or SPEC.loader is None:
	raise RuntimeError("could not load scripts/checks/hooks-doc.py")
MODULE = module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

RENDER_SITE = "mono.engine/render/src/RenderHooks.hpp"
TEST_SITE = "mono.engine/render/src/Faults.hpp"

REGISTRY = f"""
summary = "Synthetic."
rule = []
[[family]]
name = "render"
prefixes = ["render."]
shipped = true
switch = "a consumer"
sites = ["{RENDER_SITE}"]
readers = []
tests = []
summary = "Render."
[[family]]
name = "test"
prefixes = ["test."]
shipped = false
switch = "a test"
sites = []
readers = []
tests = []
summary = "Test."
[[hook]]
family = "render"
name = "render.frame"
boundary = "After the frame"
[[hook]]
family = "test"
name = "test.submit-failure"
boundary = "Before submission"
"""


class HooksDocTest(unittest.TestCase):
	def setUp(self) -> None:
		temporary = tempfile.TemporaryDirectory()
		self.addCleanup(temporary.cleanup)
		self.root = Path(temporary.name)
		self.write(
			MODULE.FAMILIES_HPP,
			'case HookFamily::Render:\n\treturn "render";\ncase HookFamily::Test:\n\treturn "test";\n',
		)
		self.write(MODULE.SOURCE, REGISTRY)
		self.write(RENDER_SITE, 'constexpr std::string_view FRAME = "render.frame";\n')
		self.write(TEST_SITE, 'ENGINE_TEST_HOOK(SubmitFailure, "test.submit-failure");\n')
		self.presets(release="OFF")
		(self.root / MODULE.PAGE).parent.mkdir(parents=True, exist_ok=True)
		self.assertEqual(self.run_tool()[0], 0)

	def write(self, path: str, text: str) -> None:
		target = self.root / path
		target.parent.mkdir(parents=True, exist_ok=True)
		target.write_text(text, encoding="utf-8")

	def presets(self, release: str) -> None:
		rows = [{"name": name} for name in ("dev", "ci")]
		rows.append({"name": "release", "cacheVariables": {"MONO_TEST_HOOKS": release}})
		rows += [{"name": name, "inherits": "release"} for name in ("dist-dev", "windows-cross")]
		for name in ("bench", "release-tests"):
			rows.append({"name": name, "inherits": ["release"], "cacheVariables": {"MONO_TEST_HOOKS": "ON"}})
		self.write(MODULE.PRESETS, json.dumps({"configurePresets": rows}))

	def run_tool(self, *arguments: str) -> tuple[int, str]:
		errors = StringIO()
		with contextlib.redirect_stderr(errors), contextlib.redirect_stdout(StringIO()):
			status = MODULE.main(list(arguments), root=self.root)
		return status, errors.getvalue()

	def test_a_name_missing_from_either_side_fails_in_every_family(self) -> None:
		self.assertEqual(self.run_tool("--check"), (0, ""))

		self.write(RENDER_SITE, '"render.frame" "render.shadow"\n')
		self.write(TEST_SITE, 'ENGINE_TEST_HOOK(\n\tSubmit,\n\t"test.other"\n);\n')
		status, errors = self.run_tool("--check")
		self.assertEqual(status, 1)
		self.assertIn("render: registered in code, missing from docs/hooks.toml: render.shadow", errors)
		self.assertIn("test: registered in code, missing from docs/hooks.toml: test.other", errors)
		self.assertIn("test: in docs/hooks.toml, not registered in code: test.submit-failure", errors)

		(self.root / RENDER_SITE).unlink()
		self.assertIn("registration site is missing", self.run_tool("--check")[1])

	def test_a_misnamed_hook_and_a_stale_page_fail(self) -> None:
		self.write(MODULE.SOURCE, REGISTRY.replace("After the frame", "After every frame"))
		self.assertIn("docs/engine/HOOKS.md is stale", self.run_tool("--check")[1])
		self.assertEqual(self.run_tool()[0], 0)
		self.assertEqual(self.run_tool("--check")[0], 0)

		self.write(TEST_SITE, 'ENGINE_TEST_HOOK(Submit, "submit-failure");\n')
		self.assertIn("is not <prefix><boundary>", self.run_tool("--check")[1])

	def test_a_shipped_preset_or_program_with_test_hooks_fails(self) -> None:
		self.presets(release="ON")
		errors = self.run_tool("--check")[1]
		for preset in MODULE.SHIPPED_PRESETS:
			self.assertIn(f"preset {preset} ships", errors)

		program = self.root / "client"
		program.write_bytes(b"\x7fELF render.frame")
		self.assertEqual(self.run_tool("--absent-from", str(program)), (0, ""))
		program.write_bytes(b"\x7fELF test.submit-failure\0")
		self.assertIn("contains the test hook test.submit-failure", self.run_tool("--absent-from", str(program))[1])

	def test_the_commit_gate_only_runs_for_a_registration_file(self) -> None:
		self.write(MODULE.PAGE, "stale")
		self.assertEqual(self.run_tool("--check", "--staged", "mono.engine/render/src/Other.cpp")[0], 0)
		for path in (MODULE.SOURCE, RENDER_SITE, TEST_SITE):
			self.assertEqual(self.run_tool("--check", "--staged", path)[0], 1, path)


if __name__ == "__main__":
	unittest.main()
