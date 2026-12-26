"""Generated-fixture checks; no SDK, real application or distribution writes."""
from __future__ import annotations

import hashlib
import io
import json
from pathlib import Path
import platform
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import collect_diagnostics
import native_build_support
import native_macos_package
import package_native
import build_native

class BoundedStream(io.BytesIO):
    def __init__(self, contents: bytes) -> None:
        super().__init__(contents)
        self.largest_request: int = 0

    def readinto(self, destination: bytearray) -> int:
        self.largest_request = max(self.largest_request, len(destination))
        count: int = super().readinto(destination)
        return count

class OwnedProcess:
    """Named fake child whose lifetime events remain inspectable."""
    def __init__(self) -> None:
        self.events: list[str] = []
        self.killed: bool = False

    def poll(self) -> int | None:
        self.events.append('poll')
        return None

    def terminate(self) -> None:
        self.events.append('terminate')

    def kill(self) -> None:
        self.events.append('kill')
        self.killed = True

    def wait(self, timeout: float | None = None) -> int:
        self.events.append('wait')
        if not self.killed:
            raise subprocess.TimeoutExpired('fixture-child', timeout)
        return 0

class NativeToolTests(unittest.TestCase):
    def test_bounded_hash_and_empty_scratch(self) -> None:
        contents: bytes = b'fixture\x00' * 400000
        stream: BoundedStream = BoundedStream(contents)
        scratch: bytearray = bytearray(4096)
        expected: str = hashlib.sha256(contents).hexdigest()
        actual: str = native_build_support.stream_sha256(stream, scratch)
        self.assertEqual(actual, expected)
        self.assertEqual(stream.largest_request, 4096)
        with self.assertRaises(ValueError):
            native_build_support.stream_sha256(stream, bytearray())

    def test_sdk_fingerprint_compatibility_and_change(self) -> None:
        temporary: str
        with tempfile.TemporaryDirectory() as temporary:
            root: Path = Path(temporary)
            header: Path = root / 'include' / 'unicode-Ω.hpp'
            header.parent.mkdir()
            header.write_bytes(b'abc\x00def')
            expected_input: bytes = 'include/unicode-Ω.hpp'.encode('utf-8') + b'\0abc\x00def\0'
            expected: str = hashlib.sha256(expected_input).hexdigest()
            self.assertEqual(native_build_support.sdk_fingerprint(root), expected)
            header.write_bytes(b'changed')
            self.assertNotEqual(native_build_support.sdk_fingerprint(root), expected)

    def test_diagnostic_boundary_hashes_and_exclusive_output(self) -> None:
        temporary: str
        with tempfile.TemporaryDirectory() as temporary:
            root: Path = Path(temporary).resolve()
            fixture: Path = root / 'one.txt'
            fixture.write_bytes(b'fixture')
            expected: str = hashlib.sha256(b'fixture').hexdigest()
            checks: dict[str, str] = collect_diagnostics.verify_files(root, {'one.txt': expected, 'missing': expected})
            self.assertEqual(checks, {'one.txt': 'matched', 'missing': 'missing'})
            fixture.write_bytes(b'changed')
            self.assertEqual(collect_diagnostics.verify_files(root, {'one.txt': expected}), {'one.txt': 'mismatch'})
            with self.assertRaises(RuntimeError):
                collect_diagnostics.verify_files(root, {'../outside': expected})
            report: Path = root / 'report.json'
            collect_diagnostics.write_report(report, {'schema': 1})
            with self.assertRaises(FileExistsError):
                collect_diagnostics.write_report(report, {'schema': 2})
            self.assertEqual(json.loads(report.read_text()), {'schema': 1})

    def test_child_shutdown_escalates_and_reaps(self) -> None:
        process: OwnedProcess = OwnedProcess()
        collect_diagnostics.stop_owned_process(process)
        self.assertEqual(process.events, ['poll', 'terminate', 'wait', 'kill', 'wait'])

    def test_real_owned_child_is_reaped(self) -> None:
        command: list[str] = [sys.executable, '-c', 'import time; time.sleep(60)']
        process: subprocess.Popen[bytes] = subprocess.Popen(command)
        try:
            collect_diagnostics.stop_owned_process(process)
            self.assertIsNotNone(process.poll())
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_smoke_exception_reaps_owned_child(self) -> None:
        process: OwnedProcess = OwnedProcess()
        # Patching package_native's Popen replaces the shared subprocess.Popen.
        # On Windows the first platform.system() runs `ver` through it, so
        # fill platform's cache before the fixture takes over.
        platform.system()
        with patch('package_native.subprocess.Popen', return_value=process):
            with patch.object(process, 'wait', side_effect=[OSError('fixture failure'), subprocess.TimeoutExpired('fixture-child', 10), 0]):
                with self.assertRaises(OSError):
                    package_native.smoke_package(Path('unused'), Path.cwd())
        self.assertIn('terminate', process.events)
        self.assertIn('kill', process.events)

    def test_archive_readback_and_negative_hash_permissions(self) -> None:
        temporary: str
        with tempfile.TemporaryDirectory() as temporary:
            root: Path = Path(temporary)
            contents: bytes = b'archive fixture' * 100000
            expected: str = hashlib.sha256(contents).hexdigest()
            archive: Path = root / 'fixture.zip'
            packed_zip: zipfile.ZipFile
            with zipfile.ZipFile(archive, 'w') as packed_zip:
                packed_zip.writestr('FileManager/app', contents)
            package_native.verify_archive(archive, 'windows', {'app': expected}, 'app')
            with self.assertRaises(RuntimeError):
                package_native.verify_archive(archive, 'windows', {'app': 'wrong'}, 'app')
            packed_tar: tarfile.TarFile
            mode: int
            for mode in [0o755, 0o644]:
                tar_path: Path = root / ('fixture-' + str(mode) + '.tar.gz')
                member: tarfile.TarInfo = tarfile.TarInfo('FileManager/app')
                member.size = len(contents)
                member.mode = mode
                with tarfile.open(tar_path, 'w:gz') as packed_tar:
                    packed_tar.addfile(member, io.BytesIO(contents))
                if mode == 0o755:
                    package_native.verify_archive(tar_path, 'linux', {'app': expected}, 'app')
                else:
                    with self.assertRaises(RuntimeError):
                        package_native.verify_archive(tar_path, 'linux', {'app': expected}, 'app')

    def test_macos_version_parsing(self) -> None:
        commands: str = 'Load command 0\n cmd LC_BUILD_VERSION\n minos 26.0\nLoad command 1\n cmd LC_VERSION_MIN_MACOSX\n version 11.0.0\n'
        self.assertEqual(native_macos_package.deployment_versions(commands), ['26.0', '11.0.0'])
        self.assertEqual(native_macos_package.version_key('13.0'), native_macos_package.version_key('13.0.0'))
        self.assertGreater(native_macos_package.version_key('26.0'), native_macos_package.version_key('11.0.0'))


class LockstepRecordTests(unittest.TestCase):
    """build_native.lockstep_source accepts only a record that matches this host, clone and compiler."""

    def setUp(self) -> None:
        self.scratch: tempfile.TemporaryDirectory[str] = tempfile.TemporaryDirectory()
        root: Path = Path(self.scratch.name)
        self.source: Path = root / 'gui_forms'
        self.source.mkdir()
        (self.source / 'marker.txt').write_text('lockstep fixture\n', encoding='utf-8')
        git: list[str] = ['git', '-C', str(self.source), '-c', 'user.name=fixture', '-c', 'user.email=fixture@invalid']
        subprocess.run(git[:3] + ['init', '-q'], check=True)
        subprocess.run(git + ['add', 'marker.txt'], check=True)
        subprocess.run(git + ['commit', '-q', '-m', 'fixture'], check=True)
        completed: subprocess.CompletedProcess[str] = subprocess.run(
            git[:3] + ['rev-parse', 'HEAD'], check=True, capture_output=True, text=True)
        self.commit: str = completed.stdout.strip()
        self.compiler: Path = root / 'clang.exe'
        self.compiler.write_bytes(b'fixture compiler')
        self.other_compiler: Path = root / 'other-clang.exe'
        self.other_compiler.write_bytes(b'another compiler')
        self.prefix: Path = root / 'prefix'
        self.configuration: build_native.HostConfiguration = build_native.HostConfiguration(
            host='windows', architecture='x64')
        self.record: dict[str, object] = {
            'schema': 1, 'commit': self.commit, 'target': 'windows-x64', 'features': 'all',
            'toolchain_identity': 'fixture',
            'compiler': str(self.compiler), 'prefix': str(self.prefix),
            'package_dir': str(self.prefix / 'lib/cmake/GUIForms'), 'source': str(self.source),
            'toolchain_file': str(self.source / 'cmake/llvm-windows-msvc.cmake'),
            'font_dir': str(self.prefix / 'share/GUIForms/fonts'), 'llvm_runtime': '',
            'ccache_dir': str(root / 'ccache'), 'ccache_basedir': str(root), 'lang': 'en_US.UTF-8',
            'harness': 'f' * 40}
        self.record_path: Path = root / 'current-windows-x64.json'
        self.lang: str = ''

    def tearDown(self) -> None:
        self.scratch.cleanup()

    def read(self) -> build_native.ToolkitSource:
        """Read the record with clang on PATH resolving to the fixture compiler and LANG=C before."""
        self.record_path.write_text(json.dumps(self.record), encoding='utf-8')
        with patch.object(build_native.shutil, 'which', return_value=str(self.compiler)):
            with patch.dict(build_native.os.environ, {'LANG': 'C'}):
                result: build_native.ToolkitSource = build_native.lockstep_source(
                    self.record_path, self.configuration)
                self.lang = build_native.os.environ['LANG']
        return result

    def test_accepted_record(self) -> None:
        toolkit: build_native.ToolkitSource = self.read()
        self.assertEqual(toolkit.revision, self.commit)
        self.assertEqual(toolkit.sdk, self.prefix)
        self.assertEqual(toolkit.source, self.source)
        self.assertEqual(toolkit.font_dir, self.prefix / 'share/GUIForms/fonts')
        self.assertEqual(self.lang, 'en_US.UTF-8')
        self.assertIn('harness ' + 'f' * 40, toolkit.description)
        del self.record['harness']
        self.assertIn('harness none', self.read().description)

    def test_refused_records(self) -> None:
        refusals: list[tuple[str, object]] = [
            ('schema', 2), ('target', 'linux-x64'), ('features', 'core'), ('features', None),
            ('commit', '0' * 40),
            ('package_dir', str(self.prefix / 'lib')), ('compiler', str(self.other_compiler)),
            ('font_dir', None), ('harness', 7)]
        field: str
        value: object
        for field, value in refusals:
            original: object = self.record[field]
            self.record[field] = value
            with self.subTest(field=field):
                with self.assertRaises(RuntimeError):
                    self.read()
                self.assertEqual(self.lang, '')
            self.record[field] = original


class RuntimeSelectionTests(unittest.TestCase):
    """The runtime both toolchain files link, and the own runtime a Windows configure needs.

    The class of fault: GUI.Forms' toolchain file and the harness's read
    different variables (GUI_FORMS_LLVM_RUNTIME, FILE_MANAGER_LLVM_RUNTIME), so
    a selection that sets one of them, or skips a source, links the toolkit and
    the frontend against different runtimes; and a Windows configure that
    drops one of the three own runtime settings links another C runtime.
    """
    CLEARED: dict[str, str] = {'GUI_FORMS_LLVM_RUNTIME': '', 'FILE_MANAGER_LLVM_RUNTIME': ''}

    def toolkit(self, llvm_runtime: str) -> build_native.ToolkitSource:
        result: build_native.ToolkitSource = build_native.ToolkitSource(
            source=Path('gui_forms'), toolchain_file=build_native.TOOLCHAIN_FILE, font_dir=Path('fonts'),
            revision='0' * 40, sdk=None, llvm_runtime=llvm_runtime, description='fixture')
        return result

    def select(self, host: str, record: str, environment: dict[str, str]) -> tuple[str, str, list[str]]:
        """Both variables after select_runtime, and the verifier it ran."""
        calls: list[str] = []
        with patch.dict(build_native.os.environ, {**self.CLEARED, **environment}):
            for name, value in {**self.CLEARED, **environment}.items():
                if not value:
                    build_native.os.environ.pop(name)
            with patch.object(build_native, 'run', side_effect=lambda *arguments: calls.append(str(arguments[1]))):
                build_native.select_runtime(host, self.toolkit(record))
            gui_forms: str = build_native.os.environ.get('GUI_FORMS_LLVM_RUNTIME', '')
            file_manager: str = build_native.os.environ.get('FILE_MANAGER_LLVM_RUNTIME', '')
        return gui_forms, file_manager, calls

    def test_one_prefix_in_precedence_order(self) -> None:
        cases: list[tuple[str, dict[str, str], str]] = [
            ('/record', {'GUI_FORMS_LLVM_RUNTIME': '/gui', 'FILE_MANAGER_LLVM_RUNTIME': '/fm'}, '/record'),
            ('', {'GUI_FORMS_LLVM_RUNTIME': '/gui', 'FILE_MANAGER_LLVM_RUNTIME': '/fm'}, '/gui'),
            ('', {'FILE_MANAGER_LLVM_RUNTIME': '/fm'}, '/fm')]
        host: str
        for host in ('macos', 'linux'):
            verifier: str = 'macos_runtime_manifest.py' if host == 'macos' else 'linux_runtime_manifest.py'
            record: str
            environment: dict[str, str]
            expected: str
            for record, environment, expected in cases:
                with self.subTest(host=host, expected=expected):
                    gui_forms, file_manager, calls = self.select(host, record, environment)
                    self.assertEqual((gui_forms, file_manager), (expected, expected))
                    self.assertEqual([Path(call).name for call in calls], [verifier])
            with self.subTest(host=host, expected='default'):
                default: str = str(build_native.default_runtime(host))
                gui_forms, file_manager, calls = self.select(host, '', {})
                self.assertEqual((gui_forms, file_manager), (default, default))
                self.assertIn('llvm-23.1.7-', Path(default).name)
        # The negative control: Windows links the own runtime and names no prefix.
        gui_forms, file_manager, calls = self.select('windows', '/record', {})
        self.assertEqual((gui_forms, file_manager, calls), ('', '', []))

    def test_windows_configure_carries_every_own_runtime_setting(self) -> None:
        noisy: list[str] = ['own runtime: built (STXlib 0000000, LLVM 23.1.7, x64)', 'OTHER=1',
                            'GUI_FORMS_OWN_RUNTIME_SOURCE=C:/s', 'GUI_FORMS_OWN_RUNTIME_PREFIX=C:/p',
                            'GUI_FORMS_LIBCXX_PREFIX=C:/c']
        settings: dict[str, str] = build_native.printed_settings(noisy)
        self.assertEqual(sorted(settings), sorted(build_native.OWN_RUNTIME_SETTINGS))
        windows: build_native.HostConfiguration = build_native.HostConfiguration(host='windows', architecture='x64')
        toolkit: build_native.ToolkitSource = self.toolkit('')
        with patch.object(build_native, 'host_configuration', return_value=windows):
            with patch.dict(build_native.os.environ, settings):
                options: list[str] = build_native.toolchain_options(toolkit)
            self.assertIn('-DGUI_FORMS_MSVC_RUNTIME=OWN', options)
            name: str
            for name in build_native.OWN_RUNTIME_SETTINGS:
                self.assertIn(f'-D{name}=' + settings[name], options)
            # The negative control: a missing setting stops the configure.
            partial: dict[str, str] = dict(settings)
            del partial['GUI_FORMS_LIBCXX_PREFIX']
            with patch.dict(build_native.os.environ, partial, clear=True):
                with self.assertRaises(KeyError):
                    build_native.toolchain_options(toolkit)
            completed: subprocess.CompletedProcess[str] = subprocess.CompletedProcess(
                [], 0, stdout='\n'.join(noisy[:-1]) + '\n')
            with patch.dict(build_native.os.environ, {}, clear=True):
                with patch.object(build_native.subprocess, 'run', return_value=completed):
                    with self.assertRaises(RuntimeError):
                        build_native.select_own_runtime(windows, 1)
            # Settings the environment names in full are used; nothing is built.
            with patch.dict(build_native.os.environ, settings, clear=True):
                with patch.object(build_native.subprocess, 'run') as started:
                    build_native.select_own_runtime(windows, 1)
                    started.assert_not_called()
        mac: build_native.HostConfiguration = build_native.HostConfiguration(host='macos', architecture='arm64')
        with patch.object(build_native, 'host_configuration', return_value=mac):
            self.assertEqual(build_native.toolchain_options(toolkit),
                             ['-DCMAKE_TOOLCHAIN_FILE=' + build_native.TOOLCHAIN_FILE.as_posix()])


if __name__ == '__main__':
    unittest.main()
