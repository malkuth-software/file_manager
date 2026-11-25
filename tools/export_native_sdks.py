"""Export matching installed SDKs after the native build's validation gates.

Each invocation owns a new staging directory. Existing SDKs are never modified.
The archive is published only after relocated consumer configure/link checks.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import tempfile

from build_native import PREBUILT_SDK, TOOLCHAIN_FILE, HostConfiguration, host_configuration
from native_build_support import ROOT, git_output, run, sdk_fingerprint, sha256


def require_validation(build: Path, revision: str, sdk: Path) -> None:
    receipt: dict[str, object] = json.loads(
        (build / 'build-validation.json').read_text(encoding='utf-8'))
    if receipt.get('source_revision') != revision:
        raise RuntimeError('Native build revision does not match this checkout')
    if receipt.get('frontend_ctest') != 'passed' or receipt.get('gui_forms_ctest') != 'passed':
        raise RuntimeError('Both SDKs must be built and tested together')
    fingerprint: str = sdk_fingerprint(sdk)
    if receipt.get('gui_forms_sdk_sha256') != fingerprint:
        raise RuntimeError('Validated GUI.Forms SDK changed after testing')


def sdk_record(sdk: Path) -> dict[str, object]:
    """The prebuilt SDK's own record (resolve_gui_forms.py fetch): its release, revision, asset and digest."""
    record: dict[str, object] = json.loads((sdk / 'devkit-sdk.json').read_text(encoding='utf-8'))
    return record


def verify_consumers(bundle: Path, scratch: Path, toolchain: Path) -> None:
    """Configure and link a copied, independent consumer against the relocated bundle.

    It uses the bundle's own toolchain file (and, on macOS, its runtime
    prefix), as a downstream consumer of the archive must. The picker's package
    finds GUI.Forms in the bundle, so the consumer also checks the relocated
    GUI.Forms SDK; the separate GUI.Forms example consumer
    (gui_forms/examples/paint_contract) is gone, because the prebuilt SDK does
    not install its examples and this export compiles no GUI.Forms source.
    """
    # Use copied, independent projects: no add_subdirectory into provider source.
    picker_source: Path = scratch / 'picker-consumer'
    shutil.copytree(ROOT / 'frontend/examples/document_picker_consumer', picker_source)
    prefix: str = str(bundle / 'gui-forms-sdk') + ';' + str(bundle / 'picker-sdk')
    run('cmake', '-S', picker_source, '-B', scratch / 'picker-build', '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_NO_SYSTEM_FROM_IMPORTED=ON',
        '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain), '-DCMAKE_PREFIX_PATH=' + prefix)
    run('cmake', '--build', scratch / 'picker-build', '--parallel', 2)

def export(build: Path, platform: str, revision: str) -> Path:
    require_validation(build, revision, PREBUILT_SDK)
    output: Path = build / 'sdk-dist'
    output.mkdir(exist_ok=True)
    archive_name: str = 'gui-forms-picker-' + platform + '-' + revision
    archive: Path = output / (archive_name + '.zip')
    if archive.exists():
        raise RuntimeError('Refusing to overwrite an existing SDK archive')
    scratch_name: str
    with tempfile.TemporaryDirectory(prefix='sdk-export-', dir=build) as scratch_name:
        scratch: Path = Path(scratch_name)
        bundle: Path = scratch / archive_name
        gui: Path = bundle / 'gui-forms-sdk'
        picker: Path = bundle / 'picker-sdk'
        # The prebuilt SDK the frontend was tested against, as fetched.
        shutil.copytree(PREBUILT_SDK, gui, symlinks=True)
        run('cmake', '--install', build / 'frontend', '--prefix', picker,
            '--component', 'DocumentPicker')
        licenses: Path = picker / 'share/licenses/FileManagerDocumentPicker'
        licenses.mkdir(parents=True)
        shutil.copy2(ROOT / 'LICENSE', licenses / 'LICENSE')
        # Consumers must compile with the SDK's compiler and toolchain file.
        toolchain: Path = bundle / 'cmake/llvm22.cmake'
        toolchain.parent.mkdir()
        shutil.copy2(TOOLCHAIN_FILE, toolchain)
        previous_runtime: str | None = os.environ.get('GUI_FORMS_LLVM_RUNTIME')
        if platform == 'macos-arm64':
            # The SDK's dylibs load @rpath/libc++.1.dylib; ship the matched
            # LLVM 22.1.8 macOS 14 runtime the toolchain file links.
            runtime: Path = bundle / 'llvm-runtime'
            shutil.copytree(os.environ['GUI_FORMS_LLVM_RUNTIME'], runtime, symlinks=True)
            os.environ['GUI_FORMS_LLVM_RUNTIME'] = str(runtime)
        try:
            verify_consumers(bundle, scratch, toolchain)
        finally:
            if previous_runtime is not None:
                os.environ['GUI_FORMS_LLVM_RUNTIME'] = previous_runtime
        manifest: dict[str, object] = {
            'schema': 1, 'provider_revision': revision, 'platform': platform,
            'gui_forms_source_revision': git_output('-C', str(ROOT / 'gui_forms'), 'rev-parse', 'HEAD'),
            'backend_source_revision': git_output('-C', str(ROOT / 'backend'), 'rev-parse', 'HEAD'),
            'gui_forms_sdk': sdk_record(PREBUILT_SDK),
            'gui_forms_sha256': sdk_fingerprint(gui),
            'picker_sha256': sdk_fingerprint(picker),
            'toolchain': 'LLVM 22.1.8; configure consumers with cmake/llvm22.cmake from this archive' +
                         ('; set GUI_FORMS_LLVM_RUNTIME to llvm-runtime/' if platform == 'macos-arm64' else ''),
            'validation': 'relocated independent picker consumer configure/link passed',
            'prepared_text_availability': 'not asserted by this packaging receipt'}
        (bundle / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
        temporary_archive: str = shutil.make_archive(str(scratch / 'verified-sdk'), 'zip', bundle)
        shutil.move(temporary_archive, archive)
    digest: str = sha256(archive)
    archive.with_suffix('.zip.sha256').write_text(digest + '  ' + archive.name + '\n', encoding='utf-8')
    return archive


def main() -> None:
    parser: argparse.ArgumentParser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    if git_output('status', '--porcelain'):
        raise RuntimeError('SDK export requires a clean provider checkout')
    configuration: HostConfiguration = host_configuration()
    platform: str = configuration.host + '-' + configuration.architecture
    revision: str = git_output('rev-parse', 'HEAD')
    build: Path = ROOT / '.build' / ('native-' + platform)
    archive: Path = export(build, platform, revision)
    print('Verified SDK archive: ' + str(archive))


if __name__ == '__main__':
    main()
