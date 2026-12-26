#!/usr/bin/env python3
"""Build a development distribution using native tools; never install services.

The toolkit is built by GUI.Forms' own tools/ci_build.py in the consumer layout
it defines (gui_forms/ beside .build/native-<platform>/gui-forms/), so every
compilation has the provider CI's configure options, toolchain file and paths,
and a restored provider cache can hit. The frontend is configured against the
installed SDK as the harness's example app is: on macOS and Linux with the
harness's harness/cmake/llvm.cmake and the LLVM runtime prefix in
FILE_MANAGER_LLVM_RUNTIME; on Windows, built as the SDK was, for
x86_64-pc-windows-msvc on STXlib's own runtime, with GUI.Forms'
cmake/llvm-windows-msvc.cmake, GUI_FORMS_MSVC_RUNTIME=OWN and the three own
runtime settings (gui_forms/tools/own_runtime.py build prints them).

--gui-forms-lockstep names the machine's lockstep record instead
(D:/malkuth/cache/lockstep/current-<target>.json, written by template_harness
harness/lockstep.py): GUI.Forms is then not built here. Its installed prefix,
source clone, toolchain file and fonts come from the record, which names one
GUI.Forms commit for every product built on this machine.
"""
from __future__ import annotations

from dataclasses import dataclass
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
from types import ModuleType
from native_build_support import ROOT, BuildValidation, git_output, record_source_state
from native_build_support import output, run, sdk_fingerprint, sha256
from backend_bundle import install_bundle
from fetch_build_inputs import FRONTEND_ONLY_PLATFORMS, HARNESS_TOOLS, MACOS_RUNTIME_LAYOUT, verify_source_pins
import build_environment
import linux_runtime_manifest

PROVIDER_TOOLS: Path = ROOT / 'gui_forms/tools'
# The harness tools read their product's names (environment variables, test
# prefixes, source root) from HARNESS_PROJECT. This script and the frontend
# configure it runs are File Manager's; the toolkit build it starts is
# GUI.Forms' own, run as GUI.Forms' CI runs it, in this same workspace.
FILE_MANAGER_PROJECT: Path = ROOT / 'template_harness/projects/file_manager.toml'
GUI_FORMS_PROJECT: Path = ROOT / 'template_harness/projects/gui_forms.toml'
# The frontend's toolchain file on macOS and Linux: the pinned harness's, as
# its example app configures with. It reads FILE_MANAGER_LLVM_RUNTIME.
TOOLCHAIN_FILE: Path = HARNESS_TOOLS / 'cmake/llvm.cmake'
# On Windows the SDK's own: a program links the SDK only when it is built as
# the SDK was (x86_64-pc-windows-msvc on STXlib's own runtime).
WINDOWS_TOOLCHAIN_FILE: Path = ROOT / 'gui_forms/cmake/llvm-windows-msvc.cmake'
# The Windows own runtime: GUI.Forms' tool that builds it (or reuses a build
# whose stamp matches), the three settings its toolchain reads, and where it
# goes, as the harness's projects/gui_forms.toml prepares it.
OWN_RUNTIME_TOOL: Path = PROVIDER_TOOLS / 'own_runtime.py'
OWN_RUNTIME_SETTINGS: tuple[str, ...] = ('GUI_FORMS_OWN_RUNTIME_SOURCE', 'GUI_FORMS_OWN_RUNTIME_PREFIX',
                                         'GUI_FORMS_LIBCXX_PREFIX')
OWN_RUNTIME_DIRECTORIES: dict[str, str] = {'x64': '.ci/own-runtime', 'arm64': '.ci/own-runtime-arm64'}
# The one frontend test the bootstrap's smoke build runs.
SMOKE_TEST: str = 'file_manager_frontend_model_tests'
# The lockstep record's layout (harness/lockstep.py); another schema is refused.
# The version a development build carries (frontend/CMakeLists.txt's default);
# CI's release builds on main pass --release-version 0.1.<run>.
DEVELOPMENT_VERSION: str = '0.1-dev'
RELEASE_VERSION_PATTERN: str = r'[0-9]+\.[0-9]+\.[0-9]+'
LOCKSTEP_SCHEMA: int = 1
LOCKSTEP_FIELDS: tuple[str, ...] = ('commit', 'target', 'features', 'compiler', 'prefix', 'package_dir',
                                    'source', 'toolchain_file', 'font_dir', 'llvm_runtime', 'lang')
# Optional record fields: harness is the template_harness commit lockstep.py
# placed beside the source clone ("" when that GUI.Forms commit has no
# harness.lock); lockstep.py checks it, so it is only reported here.
LOCKSTEP_OPTIONAL_FIELDS: tuple[str, ...] = ('harness',)
# The lockstep feature set File Manager links: its native host, CPU Skia and
# the text stack, which only the whole toolkit ("all") provides.
LOCKSTEP_FEATURES: str = 'all'


@dataclass(frozen=True)
class HostConfiguration:
    host: str
    architecture: str


@dataclass(frozen=True)
class ToolkitSource:
    """Where the GUI.Forms pieces of a frontend build come from.

    `source` is a GUI.Forms source tree: its tools/ci_build.py supplies the
    configure record and sanitizer options, and tools/sanitizer/lsan.supp the
    leak baseline. `sdk` is an installed prefix to build against, or None to
    build one from the submodule with ci_build.py. `revision` is the GUI.Forms
    commit the consumption manifest records. `llvm_runtime` is the macOS
    runtime prefix the record names, empty when the environment decides.
    """
    source: Path
    toolchain_file: Path
    font_dir: Path
    revision: str
    sdk: Path | None
    llvm_runtime: str
    description: str


def host_configuration() -> HostConfiguration:
    """The platform name exactly as the provider's ci_build.py derives it, so both use one build directory.

    Anything but arm64/aarch64 is x64: on Windows platform.machine() reads
    PROCESSOR_ARCHITECTURE and is empty in a shell that does not carry it.
    """
    systems: dict[str, str] = {'Windows': 'windows', 'Darwin': 'macos', 'Linux': 'linux'}
    system: str = platform.system()
    machine: str = platform.machine().lower()
    host: str = systems[system]
    architecture: str = 'x64'
    if machine in ('arm64', 'aarch64'):
        architecture = 'arm64'
    result: HostConfiguration = HostConfiguration(host=host, architecture=architecture)
    return result


def submodule_source(supplied_sdk: Path | None) -> ToolkitSource:
    """The pinned gui_forms/ submodule, and an SDK built from it unless one is supplied."""
    revision: str = git_output('-C', str(ROOT / 'gui_forms'), 'rev-parse', 'HEAD')
    description: str = 'provider ci_build.py --install-only: native build, install and installed reference examples passed'
    sdk: Path | None = None
    if supplied_sdk is not None:
        sdk = supplied_sdk.resolve()
        description = 'externally supplied'
    toolchain_file: Path = TOOLCHAIN_FILE
    if host_configuration().host == 'windows':
        toolchain_file = WINDOWS_TOOLCHAIN_FILE
    result: ToolkitSource = ToolkitSource(
        source=ROOT / 'gui_forms', toolchain_file=toolchain_file, font_dir=ROOT / 'gui_forms/assets/fonts',
        revision=revision, sdk=sdk, llvm_runtime='', description=description)
    return result


def lockstep_source(record_path: Path, configuration: HostConfiguration) -> ToolkitSource:
    """Read and check the lockstep record; nothing is changed if it is refused.

    The record must be schema 1 for this host's target and the whole feature
    set (features is part of the lockstep key), its source clone must
    be at the recorded commit, and the clang on PATH must be the recorded
    compiler, since SDK C++ objects are not ABI compatible across compilers.
    On success LANG is set to the recorded locale, which ccache hashes.
    """
    text: str = record_path.read_text(encoding='utf-8')
    record: dict[str, object] = json.loads(text)
    if record.get('schema') != LOCKSTEP_SCHEMA:
        raise RuntimeError(f'{record_path}: lockstep schema {record.get("schema")!r}, expected {LOCKSTEP_SCHEMA}')
    values: dict[str, str] = {}
    field: str
    for field in LOCKSTEP_FIELDS:
        value: object = record.get(field)
        if not isinstance(value, str):
            raise RuntimeError(f'{record_path}: field {field} is missing or not a string')
        values[field] = value
    for field in LOCKSTEP_OPTIONAL_FIELDS:
        optional: object = record.get(field, '')
        if not isinstance(optional, str):
            raise RuntimeError(f'{record_path}: field {field} is not a string')
        values[field] = optional
    target: str = configuration.host + '-' + configuration.architecture
    if values['target'] != target:
        raise RuntimeError(f'{record_path}: lockstep target {values["target"]}, this host is {target}')
    if values['features'] != LOCKSTEP_FEATURES:
        raise RuntimeError(f'{record_path}: lockstep features {values["features"]!r}; '
                           f'File Manager needs {LOCKSTEP_FEATURES!r}')
    source: Path = Path(values['source'])
    prefix: Path = Path(values['prefix'])
    if Path(values['package_dir']) != prefix / 'lib/cmake/GUIForms':
        raise RuntimeError(f'{record_path}: package_dir is not <prefix>/lib/cmake/GUIForms')
    head: str = git_output('-C', str(source), 'rev-parse', 'HEAD')
    if head != values['commit']:
        raise RuntimeError(f'{source} is at {head}, but the lockstep record names {values["commit"]}')
    located: str | None = shutil.which('clang')
    if located is None or not os.path.samefile(located, values['compiler']):
        raise RuntimeError(f'clang on PATH ({located}) is not the lockstep compiler {values["compiler"]}')
    if values['lang']:
        os.environ['LANG'] = values['lang']
    result: ToolkitSource = ToolkitSource(
        source=source, toolchain_file=Path(values['toolchain_file']), font_dir=Path(values['font_dir']),
        revision=values['commit'], sdk=prefix, llvm_runtime=values['llvm_runtime'],
        description='lockstep ' + values['commit'] + ' ' + values['features'] + ' harness '
        + (values['harness'] or 'none') + ' (' + str(record_path) + ')')
    return result


def provider_build_module(toolkit: ToolkitSource) -> ModuleType:
    """Import the toolkit source's ci_build.py; its configure and sanitizer rules stay single-sourced."""
    location: str = str(toolkit.source / 'tools')
    if location not in sys.path:
        sys.path.insert(0, location)
    import ci_build
    module: ModuleType = ci_build
    return module


def default_runtime(host: str) -> Path:
    """Where the harness puts this host's LLVM runtime in the workspace (restore_local.py runtime_target).

    macOS: the macOS 14 runtime, which the provider cache archive also
    carries (tools/fetch_build_inputs.py restores it). Linux: the static
    runtime for this host's C library and architecture.
    """
    if host == 'macos':
        return ROOT / MACOS_RUNTIME_LAYOUT
    name: str = linux_runtime_manifest.runtime_directory_name(linux_runtime_manifest.c_library(),
                                                              platform.machine())
    result: Path = ROOT / build_environment.RUNTIME_DIRECTORY / name
    return result


def select_runtime(host: str, toolkit: ToolkitSource) -> None:
    """Name the LLVM runtime both toolchain files link, and verify it with the harness's manifest check.

    macOS and Linux only; the Windows runtime is the own runtime
    (select_own_runtime). A lockstep record's runtime wins, then an explicit
    GUI_FORMS_LLVM_RUNTIME, then FILE_MANAGER_LLVM_RUNTIME (the harness's
    name for this project, which its bootstrap and native workflow set), then
    default_runtime. Both variables are set to the one prefix: GUI.Forms'
    cmake/llvm.cmake reads GUI_FORMS_LLVM_RUNTIME, the harness's
    FILE_MANAGER_LLVM_RUNTIME.
    """
    if host not in ('macos', 'linux'):
        return
    runtime: str = (toolkit.llvm_runtime or os.environ.get('GUI_FORMS_LLVM_RUNTIME', '')
                    or os.environ.get('FILE_MANAGER_LLVM_RUNTIME', '') or str(default_runtime(host)))
    os.environ['GUI_FORMS_LLVM_RUNTIME'] = runtime
    os.environ['FILE_MANAGER_LLVM_RUNTIME'] = runtime
    verifier: str = 'macos_runtime_manifest.py' if host == 'macos' else 'linux_runtime_manifest.py'
    run(sys.executable, HARNESS_TOOLS / verifier, runtime)


def printed_settings(lines: list[str]) -> dict[str, str]:
    """The own runtime settings among `NAME=value` lines (own_runtime.py build prints them last)."""
    settings: dict[str, str] = {}
    line: str
    for line in lines:
        name: str
        separator: str
        value: str
        name, separator, value = line.strip().partition('=')
        if separator and name in OWN_RUNTIME_SETTINGS:
            settings[name] = value
    return settings


def select_own_runtime(configuration: HostConfiguration, jobs: int) -> None:
    """On Windows, put the own runtime's three settings in the environment for both builds.

    GUI.Forms' ci_build.py reads them from the environment and the frontend
    configure passes them on (own_runtime_options). When the environment
    already names all three they are used; otherwise own_runtime.py builds
    the runtime into OWN_RUNTIME_DIRECTORIES (fetching STXlib and the LLVM
    source; a build whose stamp matches is reused) and prints them.
    """
    if configuration.host != 'windows':
        return
    if all(os.environ.get(name, '') for name in OWN_RUNTIME_SETTINGS):
        return
    out: Path = ROOT / OWN_RUNTIME_DIRECTORIES[configuration.architecture]
    command: list[str] = [sys.executable, '-B', str(OWN_RUNTIME_TOOL), 'build', '--arch', configuration.architecture,
                          '--out', str(out), '--jobs', str(jobs)]
    print('+ ' + ' '.join(command), flush=True)
    completed: subprocess.CompletedProcess[str] = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE,
                                                                 text=True, check=False)
    sys.stdout.write(completed.stdout)
    if completed.returncode != 0:
        raise RuntimeError(f'{OWN_RUNTIME_TOOL.name} build failed with exit code {completed.returncode}')
    settings: dict[str, str] = printed_settings(completed.stdout.splitlines())
    missing: list[str] = [name for name in OWN_RUNTIME_SETTINGS if not settings.get(name, '')]
    if missing:
        raise RuntimeError(f'{OWN_RUNTIME_TOOL.name} build printed no ' + ', '.join(missing))
    os.environ.update(settings)


def toolchain_options(toolkit: ToolkitSource) -> list[str]:
    """The frontend's toolchain file and, on Windows, the own runtime it links (as the SDK was built)."""
    options: list[str] = ['-DCMAKE_TOOLCHAIN_FILE=' + toolkit.toolchain_file.as_posix()]
    if host_configuration().host != 'windows':
        return options
    options.append('-DGUI_FORMS_MSVC_RUNTIME=OWN')
    name: str
    for name in OWN_RUNTIME_SETTINGS:
        options.append(f'-D{name}=' + Path(os.environ[name]).as_posix())
    return options


def build_toolkit(jobs: int) -> None:
    """Build, install and check the SDK in .build/native-<platform>/gui-forms-sdk as the harness's GUI.Forms
    smoke build does (projects/gui_forms.toml [bootstrap]).

    --install-only: a consumer's build at a tested pin; GUI.Forms' tests
    live in gui_forms_tests and run in its own CI, and the installed
    reference examples are still built against the SDK. --defer-gates
    leaves GUI.Forms' source gates to its own CI. The stx package is built
    where GUI.Forms' CI keeps it (GUI_FORMS_STX_PACKAGE_DIR), so its include
    directories, and with them the cached objects, match the provider's.
    """
    environment: dict[str, str] = dict(os.environ)
    environment['HARNESS_PROJECT'] = str(GUI_FORMS_PROJECT)
    environment['HARNESS_WORKSPACE'] = str(ROOT)
    environment.setdefault('GUI_FORMS_STX_PACKAGE_DIR', (ROOT / '.ci/stx-package').as_posix())
    run(sys.executable, PROVIDER_TOOLS / 'ci_build.py', '--jobs', jobs, '--install-only', '--defer-gates',
        environment=environment)


def toolchain_identity(toolkit: ToolkitSource) -> dict[str, str]:
    """The compiler that built this consumer; a cache hit needs this exact binary."""
    version_text: str = output('clang', '--version')
    first_line: str = version_text.splitlines()[0]
    located: str | None = shutil.which('clang')
    if located is None:
        raise RuntimeError('clang is missing from PATH')
    compiler_path: Path = Path(located)
    identity: dict[str, str] = {'clang_version': first_line, 'clang_sha256': sha256(compiler_path),
                                'toolchain_file': toolkit.toolchain_file.as_posix()}
    return identity


def configure_frontend(toolkit: ToolkitSource, frontend: Path, sdk: Path, build: Path, manifest: Path,
                       extra_options: list[str]) -> None:
    """Configure through the provider's configure record, which skips an unchanged reconfigure."""
    ci_build: ModuleType = provider_build_module(toolkit)
    configure: list[str] = [
        'cmake', '-S', str(ROOT / 'frontend'), '-B', str(frontend), '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release', *toolchain_options(toolkit),
        '-DCMAKE_NO_SYSTEM_FROM_IMPORTED=ON', '-DCMAKE_PREFIX_PATH=' + str(sdk),
        '-DGUIForms_DIR=' + str(sdk / 'lib/cmake/GUIForms'),
        '-DFILE_MANAGER_GUI_FORMS_MANIFEST=' + str(manifest),
        '-DCMAKE_INSTALL_PREFIX=' + str(build / 'frontend-sdk')]
    configure.extend(extra_options)
    ci_build.configure_tree(frontend, configure)


def build_sanitized_frontend(toolkit: ToolkitSource, host: str, build: Path, sdk: Path, manifest: Path,
                             jobs: int, test_jobs: int) -> None:
    """Build and test the frontend under the provider's sanitizer profile; install and package nothing.

    Only File Manager code is instrumented: the Release SDK is linked
    unchanged, as provider CI links its prebuilt Skia. Every report stops
    its test. Windows has no LeakSanitizer.
    """
    ci_build: ModuleType = provider_build_module(toolkit)
    # Provider sanitizer leak baseline (macOS framework allocations; see its building docs).
    leak_suppressions: Path = toolkit.source / 'tools/sanitizer/lsan.supp'
    options: list[str]
    environment: dict[str, str]
    options, environment = ci_build.sanitizer_options(host, leak_suppressions, 'lines')
    os.environ.update(environment)
    # The Windows sanitizer runtime is a DLL; this tree is tested, never packaged.
    options.append('-DFILE_MANAGER_CHECK_RUNTIME_IMPORTS=OFF')
    if host == 'windows':
        # Sanitized, the deprecated Web.Forms generator's make_native_form()
        # and button-recipe frames need about 1.1 MB, over Windows' 1 MB main
        # thread (gui_forms tools/stack_frames.py). Reserve the 8 MB Linux and
        # macOS give main, in this tree only, until the generator is replaced;
        # packaged programs keep the default (notes:planning/GUI_FORMS_0_2_CONSUMPTION_2026-10-26.md).
        # lld-link's spelling: the target is x86_64-pc-windows-msvc.
        options.append('-DCMAKE_EXE_LINKER_FLAGS=' + ci_build.SANITIZER_LINK_FLAGS + ' -Wl,/STACK:8388608')
    frontend: Path = build / 'frontend-sanitize'
    configure_frontend(toolkit, frontend, sdk, build, manifest, options)
    run('cmake', '--build', frontend, '--parallel', jobs)
    os.environ['GUI_FORMS_FONT_DIR'] = str(toolkit.font_dir)
    run('ctest', '--test-dir', frontend, '--output-on-failure', '--timeout', '900', '--parallel', test_jobs)


def main() -> None:
    parser: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--jobs', type=int, default=2)
    parser.add_argument('--test-jobs', type=int, default=1, help='tests ctest runs at once (default 1)')
    parser.add_argument('--gui-forms-sdk', type=Path, help='Reuse an already tested native SDK')
    parser.add_argument('--gui-forms-lockstep', type=Path, metavar='RECORD',
                        help="build against the machine's lockstep GUI.Forms "
                             '(D:/malkuth/cache/lockstep/current-<target>.json): prefix, source clone, toolchain '
                             'file and fonts from the record; GUI.Forms is not built here')
    parser.add_argument('--backend-bundle', type=Path, help='Pinned backend archive; defaults to .build/inputs/<platform>')
    parser.add_argument('--skip-components', action='store_true', help='Explicit frontend-only development package')
    parser.add_argument('--sanitize', action='store_true',
                        help='build and test the frontend in frontend-sanitize under ASan/UBSan (LSan on '
                             'Linux and macOS) against an already built SDK; no install or package')
    parser.add_argument('--smoke', action='store_true',
                        help='the harness bootstrap smoke build: the toolkit through the provider ci_build.py, '
                             'then only ' + SMOKE_TEST + '; no backend, install or package')
    parser.add_argument('--installer-install-check', action='store_true',
                        help='Windows: check the installer by installing it into scratch and uninstalling '
                             'it (a Start Menu shortcut and HKCU key exist meanwhile); CI passes it')
    parser.add_argument('--release-version', metavar='MAJOR.MINOR.PATCH',
                        help='build and package as this release version instead of ' + DEVELOPMENT_VERSION)
    arguments: argparse.Namespace = parser.parse_args()
    jobs: int = arguments.jobs
    test_jobs: int = arguments.test_jobs
    supplied_sdk: Path | None = arguments.gui_forms_sdk
    lockstep_record: Path | None = arguments.gui_forms_lockstep
    skip_components: bool = arguments.skip_components
    sanitize: bool = arguments.sanitize
    smoke: bool = arguments.smoke
    if jobs < 1 or test_jobs < 1:
        parser.error('--jobs and --test-jobs must be positive')
    if smoke and sanitize:
        parser.error('--smoke and --sanitize are separate builds')
    if smoke:
        # The smoke build needs no backend: it packages nothing.
        skip_components = True
    version: str = DEVELOPMENT_VERSION
    if arguments.release_version is not None:
        if re.fullmatch(RELEASE_VERSION_PATTERN, arguments.release_version) is None:
            parser.error('--release-version must be MAJOR.MINOR.PATCH, not ' + arguments.release_version)
        version = arguments.release_version
    if lockstep_record is not None and supplied_sdk is not None:
        parser.error('--gui-forms-lockstep names its own SDK; leave out --gui-forms-sdk')
    # CI's harness-checkout sets these; a local run gets the same identity
    # before the provider's ci_build module is imported.
    os.environ.setdefault('HARNESS_PROJECT', str(FILE_MANAGER_PROJECT))
    os.environ.setdefault('HARNESS_WORKSPACE', str(ROOT))
    configuration: HostConfiguration = host_configuration()
    host: str = configuration.host
    architecture: str = configuration.architecture
    if host + '-' + architecture in FRONTEND_ONLY_PLATFORMS and not skip_components and not sanitize:
        parser.error(host + '-' + architecture + ' has no pinned backend bundle; pass --skip-components')
    toolkit: ToolkitSource
    if lockstep_record is not None:
        toolkit = lockstep_source(lockstep_record.resolve(), configuration)
    else:
        toolkit = submodule_source(supplied_sdk)
    build: Path = ROOT / '.build' / f'native-{host}-{architecture}'
    build.mkdir(parents=True, exist_ok=True)
    record_source_state(build, 'before-build')
    lock: dict[str, dict[str, object]] = {}
    if not skip_components:
        lock = json.loads((ROOT / 'dependencies.lock.json').read_text(encoding='utf-8'))
        verify_source_pins(lock, ROOT)
    sdk: Path = build / 'gui-forms-sdk'
    toolkit_validation: str = 'passed'
    if toolkit.sdk is not None:
        sdk = toolkit.sdk
        toolkit_validation = 'externally supplied SDK: ' + toolkit.description
    os.environ['BUILD_JOBS'] = str(jobs)
    os.environ.setdefault('CC', 'clang')
    os.environ.setdefault('CXX', 'clang++')
    os.environ.setdefault('OBJCXX', 'clang++')
    select_runtime(host, toolkit)
    select_own_runtime(configuration, jobs)
    manifest: Path = build / 'gui-forms-consumption.json'
    if sanitize:
        if not (sdk / 'lib/cmake/GUIForms').is_dir() or not manifest.is_file():
            parser.error('--sanitize needs an SDK and consumption manifest from an earlier build')
        build_sanitized_frontend(toolkit, host, build, sdk, manifest, jobs, test_jobs)
        return
    if not skip_components:
        target: str = host + '-' + architecture
        backend: dict[str, object] = lock['backend']
        hashes: object = backend['sha256']
        if not isinstance(hashes, dict):
            raise RuntimeError('Backend hashes missing from dependency lock')
        bundle: Path = ROOT / '.build/inputs' / target / ('backend-' + target + '.tar.gz')
        if arguments.backend_bundle is not None:
            bundle = arguments.backend_bundle
        install_bundle(bundle, build / 'components', target,
                       str(backend['revision']), str(hashes[target]))
    if toolkit.sdk is None:
        build_toolkit(jobs)
    revision: str = git_output('rev-parse', 'HEAD')
    toolkit_revision: str = toolkit.revision
    manifest_record: dict[str, object] = {
        'identity': {'id': f'gui-forms-development-{host}-{architecture}-{toolkit_revision[:12]}',
                     'state': 'development', 'source_revision': toolkit_revision},
        'validation': {'sdk': toolkit.description},
        'toolchain': toolchain_identity(toolkit),
        'limits': ['No platform promotion or installed service claim; see package receipt']}
    manifest_text: str = json.dumps(manifest_record, indent=2) + '\n'
    manifest.write_text(manifest_text, encoding='utf-8')
    frontend: Path = build / 'frontend'
    sdk_identity: str = sdk_fingerprint(sdk)
    configure_frontend(toolkit, frontend, sdk, build, manifest, ['-DFILE_MANAGER_VERSION=' + version])
    sdk_stamp: Path = frontend / 'sdk-fingerprint.txt'
    previous_identity: str = ''
    if sdk_stamp.is_file():
        previous_text: str = sdk_stamp.read_text(encoding='utf-8')
        previous_identity = previous_text.strip()
    if previous_identity != sdk_identity:
        # Installed header mtimes alone cannot protect a changed public C++ layout.
        run('cmake', '--build', frontend, '--target', 'clean')
    if smoke:
        # ci_build.py has already built and installed the whole toolkit and
        # built its reference examples against the SDK (or the lockstep
        # prefix was checked where it was built); the frontend contributes
        # one test.
        run('cmake', '--build', frontend, '--target', SMOKE_TEST, '--parallel', jobs)
        os.environ['GUI_FORMS_FONT_DIR'] = str(toolkit.font_dir)
        run('ctest', '--test-dir', frontend, '--output-on-failure', '--timeout', '120',
            '--tests-regex', '^' + SMOKE_TEST + '$')
        sdk_stamp.write_text(sdk_identity + '\n', encoding='utf-8')
        return
    run('cmake', '--build', frontend, '--parallel', jobs)
    os.environ['GUI_FORMS_FONT_DIR'] = str(toolkit.font_dir)
    run('ctest', '--test-dir', frontend, '--output-on-failure', '--timeout', '120', '--parallel', test_jobs)
    tested_identity: str = sdk_fingerprint(sdk)
    if tested_identity != sdk_identity:
        raise RuntimeError('GUI.Forms SDK changed during frontend build/tests; rebuild against a stable SDK')
    sdk_stamp.write_text(sdk_identity + '\n', encoding='utf-8')
    run('cmake', '--install', frontend)
    validation: BuildValidation = {
        'source_revision': revision, 'frontend_ctest': 'passed',
        'gui_forms_sdk_sha256': sdk_identity, 'gui_forms_ctest': toolkit_validation}
    validation_path: Path = build / 'build-validation.json'
    validation_text: str = json.dumps(validation, indent=2) + '\n'
    validation_path.write_text(validation_text, encoding='utf-8')
    package_options: list[str] = []
    if skip_components:
        package_options.append('--skip-components')
    if arguments.installer_install_check:
        package_options.append('--installer-install-check')
    run(sys.executable, ROOT / 'tools/package_native.py', '--build', build,
        '--gui-forms-sdk', sdk, '--version', version, *package_options)


if __name__ == '__main__':
    main()
