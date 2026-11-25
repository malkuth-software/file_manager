"""build_native.py takes GUI.Forms as the prebuilt SDK of the submodule's commit; it never builds it."""
from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_native


class PrebuiltSdkTests(unittest.TestCase):
    def test_resolves_the_submodule_commit_and_fetches_its_sdk(self) -> None:
        scratch_name: str
        with tempfile.TemporaryDirectory() as scratch_name:
            harness: Path = Path(scratch_name)
            (harness / 'resolve_gui_forms.py').write_text('', encoding='utf-8')
            commands: list[tuple[object, ...]] = []
            with patch.object(build_native, 'HARNESS_TOOLS', harness), \
                    patch.object(build_native, 'run', lambda *arguments, **options: commands.append(arguments)), \
                    patch.object(build_native, 'git_output', return_value='b' * 40):
                toolkit: build_native.ToolkitSource = build_native.submodule_source(None, 'linux-x64')
            self.assertEqual(len(commands), 2)
            self.assertEqual(list(commands[0][3:]), ['resolve', '--devkit', build_native.DEVKIT_PIN, '--workspace',
                                                     build_native.ROOT, '--revision', 'b' * 40])
            self.assertEqual(list(commands[1][3:]), ['fetch', '--platform', 'linux-x64', '--workspace',
                                                     build_native.ROOT])
            self.assertEqual(toolkit.sdk, build_native.PREBUILT_SDK)
            self.assertEqual(toolkit.font_dir, build_native.PREBUILT_SDK / 'share/GUIForms/fonts')
            self.assertEqual(toolkit.toolchain_file, build_native.TOOLCHAIN_FILE)
            self.assertEqual(toolkit.revision, 'b' * 40)
            self.assertFalse(any('ci_build.py' in str(part) for command in commands for part in command))

    def test_a_supplied_sdk_fetches_nothing(self) -> None:
        commands: list[tuple[object, ...]] = []
        with patch.object(build_native, 'run', lambda *arguments, **options: commands.append(arguments)), \
                patch.object(build_native, 'git_output', return_value='c' * 40):
            toolkit: build_native.ToolkitSource = build_native.submodule_source(Path('supplied'), 'macos-arm64')
        self.assertEqual(commands, [])
        self.assertEqual(toolkit.sdk, Path('supplied').resolve())
        self.assertEqual(toolkit.description, 'externally supplied')

    def test_missing_harness_is_refused(self) -> None:
        with patch.object(build_native, 'HARNESS_TOOLS', Path('/nonexistent/harness')):
            with self.assertRaisesRegex(RuntimeError, 'devkit harness'):
                build_native.fetch_prebuilt_sdk('d' * 40, 'windows-x64')


if __name__ == '__main__':
    unittest.main()
