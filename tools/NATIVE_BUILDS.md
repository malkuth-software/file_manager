# Native development archives

**GIVEN:** the owner requested Windows, macOS and Linux builds for download and
manual diagnostics on 2026-09-29. These are File Manager `0.001-alpha` dogfood
archives, not a Malkuth production release or installer promotion.

The GitHub Actions workflow `native-builds.yml` runs native Windows x64,
macOS arm64 and Ubuntu 24.04 x64 jobs. Each builds GUI.Forms from this checkout
with its `ci_build.py --install-only` (GUI.Forms' own tests run in
gui_forms_tests' CI), installs an isolated SDK and builds GUI.Forms' reference
examples against it, builds and tests the frontend, verifies
the pinned backend bundle, then packages and checks a generated-empty-
root startup. The jobs publish archives only after those steps pass. Failed job
test/configure logs are separate artifacts. A successful process-liveness check
does not establish rendering, interaction, search, accessibility or daily-root
acceptance. The exact build revision, dirty state, platform, packaged file hashes
and test/startup result travel in `build-receipt.json`.

The consumer gives its selected imported SDK ordinary include-path priority,
so an older global `/usr/local/include/gui_forms` cannot shadow the verified SDK.
The build fingerprints installed SDK headers, libraries, runtime, resources and
configuration. A changed or unknown fingerprint forces a clean frontend build:
installation can preserve header timestamps, so timestamp-only incremental
compilation is insufficient when a public C++ class layout changes. The
fingerprint is checked after tests and again before/after package verification;
an SDK replacement during the run rejects the package attempt.

The owner/source coordinator controls Git commits, pushes and release uploads.
This workflow uploads Actions artifacts and does not create a public release.

## Local reproduction

**Since 2026-10-26 the build copies the GUI.Forms method exactly** (its
`docs/building/fast-builds.md` and `reusing-ci-caches.md`): the LLVM 23.1.7
toolchain the pinned harness provides per platform, one layout, one `ccache`
configuration, and the provider's own `gui_forms/tools/ci_build.py` for the
toolkit. The workspace is this repository's root: `gui_forms/` sits beside
`.build/native-<platform>/` exactly as in provider CI, so a restored provider
cache hits here. The frontend is configured as the harness's example app is:
on macOS and Linux with the harness's `template_harness/harness/cmake/llvm.cmake`
and the LLVM runtime in `FILE_MANAGER_LLVM_RUNTIME`; on Windows with GUI.Forms'
`gui_forms/cmake/llvm-windows-msvc.cmake`, `GUI_FORMS_MSVC_RUNTIME=OWN` and
the own runtime's three settings, because a program links the SDK only when
it is built as the SDK was. Its CMake rejects any compiler other than Clang
23.1.x: SDK C++ objects are not ABI compatible across compilers.

**The harness (2026-10-27).** File Manager is a template_harness instance
(`projects/file_manager.toml` there; template_harness `docs/adopting.md`). The
generic CI tools (toolchain restore, Linux packages, compiler identity, macOS
runtimes, compiler-cache upkeep and the house-style checkers) run from the
harness commit `harness.lock` pins, checked out at `template_harness/` inside
this root (ignored). Locally:

```sh
python3 template_harness/harness/lock.py checkout template_harness   # needs the lock's commit
python3 tools/build_native.py --smoke    # the bootstrap smoke: toolkit, then the frontend model test
```

Once the `gui_forms` submodule carries its own `harness.lock` (GUI.Forms #408
and later), its tools run from this same checkout, so File Manager's lock
must name the submodule's harness commit or a later one; CI's
harness-checkout step fails otherwise. The two are made equal again at each
submodule move. GUI.Forms' own `ci_build.py`, `own_runtime.py`,
`package_notices.py` (the Windows import rules) and sanitizer suppressions are
still used from `gui_forms/tools/`.

**Local lockstep builds (owner direction, 2026-10-27).** On the shared
development machine every product builds against one local GUI.Forms commit,
built once by template_harness `harness/lockstep.py` and installed under
`D:/malkuth/cache/lockstep/`. Pass its record instead of building the
submodule:

```sh
python3 tools/build_native.py --gui-forms-lockstep D:/malkuth/cache/lockstep/current-windows-x64.json --skip-components
```

The record supplies the installed prefix, the source clone (its `ci_build.py`
configure record, sanitizer options and `lsan.supp`), the toolchain file, the
fonts and the macOS runtime. The build refuses a record of another schema or
target, a clone not at the recorded commit, or a `clang` on `PATH` other than
the recorded compiler, and sets `LANG` to the recorded locale, which ccache
hashes. The lockstep commit may be newer than the submodule pin, so such a
build can need API changes the pinned CI build does not; a File Manager
change that needs a GUI.Forms change waits until that change is merged and
pinned. CI keeps building the pinned submodule.

| Platform | Compiler | Notes |
|---|---|---|
| Windows x64 | LLVM 23.1.7, CMake, Ninja and ccache from their own release archives (`template_harness/harness/windows_toolchain.json`), for `x86_64-pc-windows-msvc` on STXlib's own runtime | restored under the workspace at `.toolchain/` (`harness/restore_local.py toolchain`); `tools/build_native.py` builds the own runtime with `gui_forms/tools/own_runtime.py build` into `.ci/own-runtime` (reused by its stamp) |
| macOS arm64 | the harness's pinned LLVM 23.1.7 (`harness/pinned_toolchain.py`), the patched `ld64.lld` (`harness/toolchain.lock`) and the macOS 14 runtime | the runtime arrives in the provider cache archive at `.build/toolchain/llvm-23.1.7-macos14` (`GUI_FORMS_LLVM_RUNTIME`, `FILE_MANAGER_LLVM_RUNTIME`); `harness/build_macos_runtimes.py` builds it otherwise |
| Linux x64 | the harness's pinned LLVM 23.1.7 release archive (`harness/linux_llvm.py`) and the static Linux runtime | the runtime at `.build/toolchain/llvm-23.1.7-linux-<arch>-<libc>` (`harness/build_linux_runtimes.py`); headless tests use `xvfb-run` |

A cache hit needs the producer's exact compiler binary, SDK and options;
`fetch_build_inputs.py` says after restoring whether the `clang` on `PATH` is
that binary. A miss is ordinary compilation. Never loosen `ccache` checks to
force hits. Before reusing an existing `.build/native-<platform>` tree built
by another compiler, move it aside: CMake caches compiler selection.

```powershell
. ./tools/Enter-WindowsToolchain.ps1     # the harness's pinned tools and CI's build environment
./tools/Build-Windows.ps1 -Jobs 6        # fetch pinned inputs, then build_native.py
```

```sh
# Set CC/CXX/OBJCXX, the three ccache launchers and CCACHE_* as in
# .github/workflows/native-builds.yml, with CCACHE_BASEDIR at this root.
python3 tools/fetch_build_inputs.py --platform macos-arm64   # or linux-x64
python3 tools/build_native.py --jobs 4                       # Linux: inside xvfb-run -a
python3 tools/build_native.py --sanitize --jobs 4            # frontend under ASan/UBSan/LSan
```

`--sanitize` builds `.build/native-<platform>/frontend-sanitize` with the
provider's sanitizer profile (`ci_build.sanitizer_options`) against the tested
Release SDK, runs every frontend test and fails on any report. CI runs it on
Linux. To reuse an already tested native SDK, pass `--gui-forms-sdk <prefix>`.

Linux arm64 is frontend-only until the pinned backend publishes an arm64
bundle: `fetch_build_inputs.py --platform linux-arm64 --skip-backend`, then
`build_native.py --skip-components`; both refuse that platform without the
flag. CI's `ubuntu-24.04-arm` job does the same.

Every pull request and push to main reports one check, **File Manager CI
summary**, which passes only when the house-style job and every platform
passed; branch protection requires it alone. The path-filtered JPEG research
workflow is not part of it.

## Releases

A push to main builds every platform as version `0.1.<run>` (the workflow
run number; `build_native.py --release-version`), and once the summary check
passes the `publish` job releases those tested archives as prerelease
`v0.1.<run>` with `tools/publish_release.py`: one archive and `.sha256` per
platform, named for that version and commit, never a dirty tree. It creates
a draft, uploads, publishes, then checks the tag names the tested commit; a
rerun completes a draft or leaves a published release alone. Every other
build carries `0.1-dev`. The version is single-sourced in
`frontend/CMakeLists.txt` (`FILE_MANAGER_VERSION`) and reaches About, the
status line, the macOS bundle and the archive name.

Every package also gets an installer built from the same verified folder
(`tools/native_installers.py`, after GUI.Forms' `package_programs.py`;
templates in `packaging/`): a per-user NSIS `-setup.exe` into
`%LOCALAPPDATA%\Programs\File Manager`, a macOS `.pkg` into
`/Applications/File Manager`, and a `.deb` into `/opt/file-manager` with a
`file-manager` launcher and desktop entry. The `.deb` and `.pkg`
are expanded and every file's hash compared before they are admitted; the
Windows installer is checked only with `--installer-install-check`, a silent
install into scratch and uninstall that CI runs (it touches the Start Menu
and HKCU meanwhile, so local builds leave it off). A release carries each
platform's archive and installer.

Build outputs remain under `.build/native-<platform>-<arch>/`. The independently
installed picker package is under `frontend-sdk/lib/cmake/FileManagerDocumentPicker`;
it still requires the matching GUI.Forms SDK. Distributable archives are under
`dist/` inside that platform directory. Packages are staged in a new folder on
each attempt, preserving earlier attempts. No existing running executable or
DLL is overwritten. `--skip-components` is an explicit frontend-only development
option, and the receipt then lists no bundled services.

The CMake install component `DocumentPicker` can install just the public picker
libraries, headers and package configuration after focused picker tests. It does
not install a potentially stale application executable:

```sh
cmake --install .build/native-windows-x64/frontend --component DocumentPicker
```

## Package boundaries

- macOS: complete `.app`, private dylib closure (GUI.Forms Application and
  Threading, and the LLVM 23.1.7 libc++/libc++abi/libunwind built for macOS 14)
  rewritten to bundle paths, fonts and notices, ad-hoc signature verified with
  `codesign`. No Developer ID or notarization claim. The arm64 build does not
  promise Intel compatibility.
- Windows: executable linking libc++ and STXlib's runtime statically (the
  own runtime toolchain, as in GUI.Forms' own programs), the two GUI.Forms
  DLLs, fonts and notices. The build and the package both reject any import
  other than a Windows system DLL or a packaged DLL, and any C or C++ runtime
  DLL (GUI.Forms' `package_notices.py` rules). Unsigned portable folder; no installer or
  system registration.
- Linux: executable, GUI.Forms `.so`, fonts and notices. Ubuntu 24.04/glibc
  baseline with system X11/ATK dependencies, checked by `ldd`; `xdg-utils` supplies
  default Open. Terminal Here remains unavailable pending an admitted terminal
  launch contract. This is not a
  universal musl/AppImage package. No native Wayland host is claimed.
- Engine and Orchestrator executables are included; extraction does not install,
  activate or assign roots to them. Windows packages include the separately
  invoked `launch_windows_search.ps1` and its instructions. The user must choose
  a root; catalogue creation requires a separate opt-in. The launcher owns and
  stops only its new processes, and retains private local state/logs for review.
  Live negotiation remains the source of capability availability. Compilation
  alone does not promote search or durable settings.
- Portsmouth remains owner-supplied evaluation font material; its production
  redistribution-rights gate remains open. Original attribution accompanies the
  requested development archives. No new license claim is made.

## Returning diagnostics

Extract the archive completely and run its `collect_diagnostics.py`:

```sh
python3 collect_diagnostics.py
python3 collect_diagnostics.py --launch
```

Windows can use `python` instead of `python3`. The default report records only
build identity, basic OS/architecture facts and package file hash comparisons.
The optional launch opens a separate five-second application instance on a
generated empty root and captures at most 64 KiB of startup output. It never
reads personal file contents or scans a personal root; known home, package and
fixture prefixes are redacted. Review the JSON before sharing, together with a
manual description of the observed behavior. There are no uploads, directory
listings, credential collection or automatic crash-log searches. Reports use
exclusive creation and never overwrite an existing report.

## First native execution evidence, 2026-09-29

**MEASURED:** [CI run 36673458473](https://github.com/falseywinchnet/file_manager/actions/runs/36673458473)
built source checkpoint `ddade5b2614b` on native hosted runners. This first run
did not produce a verified distribution. Its failures are retained here:

| Target | Passing evidence | Stopping result |
|---|---|---|
| macOS arm64 | GUI.Forms 72/72 CTests, 13.33 s | Frontend file-clock/system-clock duration conversion rejected by libc++; explicit `time_point_cast` required |
| Ubuntu 24.04 x64 | GUI.Forms 67/67 CTests, 4.29 s | Frontend structured-binding range loop copied pairs; GCC `-Werror=range-loop-construct` required a const reference |
| Windows x64 | GUI.Forms 64/65 CTests | API-reference Python fixture used locale-default text encoding for a Unicode lambda; explicit UTF-8 required |

**MEASURED:** the later local Shadow build from that revision plus working-tree
changes passed all 11 frontend CTests in 3.28 s after a clean SDK-bound rebuild.
SDK content fingerprint:
`bf3e9cf14dfab5aeefbff0bf7456bb57f7bdba9b3c41e6f4b87512072db00961`.
Its generated-root packaged startup stayed alive for five seconds and archive
CRC/file-hash readback passed. The dirty archive identity does not claim a clean
source release. A fresh native CI checkpoint remains necessary for Mac/Linux
application artifacts and a common source revision.

**OBSERVED and corrected build hazard:** a changed SDK could preserve header
timestamps, causing an incremental build to combine old TextBox allocations with
a new DLL. The mixed build failed the picker-view and application tests; the
clean rebuild passed. The SDK content stamp and automatic clean rule above retain
the cause and prevent that incremental route.

**MEASURED Mac baseline:** [CI run 36674658657](https://github.com/falseywinchnet/file_manager/actions/runs/36674658657)
source `21a89b51f89333ee1dd9626e1eeb15b9c8208fd4` produced a clean macOS arm64
archive. GUI.Forms passed 73/73 CTests in 13.46 s and the frontend passed 11/11 in
1.38 s. Ad-hoc signature verification, generated-empty-root five-second startup,
archive readback and an independent downloaded-archive check of all 42 receipt
file hashes passed. Archive SHA-256:
`0951e0c7048acdf957a2559fdf9753f2e90fbe54f5847bd0606ee68eb133cce6`.

**OBSERVED in those actual Mach-O bytes:** the application, GUI.Forms libraries
and Engine each declare macOS 26.0 in `LC_BUILD_VERSION`; Orchestrator declares
11.0. The plist has no `LSMinimumSystemVersion`. Every executable/library is
arm64. The package therefore requires **macOS 26 or later** and startup was
measured on **macOS 26.6.2**; earlier OS compatibility is not established. Later
packages record the load-command/plist minimum explicitly in their receipt.
This baseline predates the subsequent DPI and service-launcher corrections.

## Published three-platform dogfood snapshot

**MEASURED:** [native run 36679615538](https://github.com/falseywinchnet/file_manager/actions/runs/36679615538)
passed at `342c42a48bc18532995d9bd5cf5854625a45bf98`:

| Native target | GUI.Forms | Frontend |
|---|---:|---:|
| Windows x64 | 66/66, 9.32 s | 11/11, 1.59 s |
| macOS arm64 | 73/73, 28.78 s | 11/11, 1.74 s |
| Ubuntu 24.04 x64 | 68/68, 5.17 s | 10/10, 0.63 s |

The [published prerelease](https://github.com/falseywinchnet/file_manager/releases/tag/v0.001-alpha.20260930)
contains clean archives at that common source revision. Mac/Linux bytes come
from native CI; Windows bytes come from the clean Shadow build with the tested
local SDK. That Windows archive passed 11/11 frontend tests, all 44 extracted
file hashes, a five-second startup with only Windows system directories on
PATH, and both live/indexed explicit service-launch checks. Independent
archive checks matched 42 Mac files and 40 Linux files and preserved executable
permissions. Uploaded GitHub asset digests match these SHA-256 values:

| Archive | SHA-256 |
|---|---|
| Windows x64 | `49fb74b224d71a8d0f99db1849550996f524642c873baaa8da38e6660a2bc856` |
| macOS arm64 | `d0a1c571f2dc30ebed83e445b90b50b2ad5587195a53812089b582c87197fda9` |
| Linux x64 | `3235fd722b6d648d247516b0e712c4ea80d82936ebfc616251040855d9ec49fa` |

**OBSERVED / retained failure:** Windows CI's archive reported a dirty checkout
and was excluded, never relabeled. Checkout used Git for Windows with system
`core.autocrlf=true`; MSYS Git used a separate system configuration. On the same
pristine checkout, Git for Windows reported zero changed paths, MSYS Git
reported 3,038, and MSYS Git with the matching policy reported zero. An
ignore-EOL comparison found no content differences. With actual tooling edits,
both implementations under the matching policy reported those same dirty
paths. The build now runs on Git for Windows alone (Git Bash and the
harness's pinned tools; no MSYS2), so one Git implementation reads the
checkout. Build/package source-state JSON records the Git implementation, relevant
core policy, status and diff statistics; receipts retain a bounded status
summary. It does not suppress real modifications or query authentication
configuration. This follow-up does not change the published archive bytes.

**OBSERVED / corrected runtime gaps:** native Windows CI exposed MinGW's
incomplete symlink observation and unimplemented `read_symlink`. Operation-root
admission now observes native no-follow identity; link copying reads bounded
reparse data through a native handle and preserves dangling targets and
directory-link kind. Unknown reparse tags are refused explicitly. Unconditional
parser tests run without symlink privileges; the hosted runner passed the real
link-copy/collision/undo cases that Shadow's token cannot create. Linux tests
now reflect the admitted `/` root and explicitly unavailable Terminal Here;
default Open uses `xdg-open`.

These remain development archives, not production installers or general
mutation/platform-accessibility promotion. Mac minimum remains 26.0.

## House-style correction audit, 2026-09-30

**GIVEN:** the owner rejected the delegated implementation's failure to apply
`programming-house-style (2).md` and directed a complete correction within the
assigned build/export and API-reference tooling scope. This source correction
neither updates the published `342c42a` archives nor replaces the frozen
`dbe3766` SDKs. Their historical evidence above remains unchanged.

**OBSERVED baseline:** the seven original Python files (`build_native.py`,
`package_native.py`, `collect_diagnostics.py`, GUI.Forms `api_reference.py`,
`api_reference_render.py`, `verify_install.py`, and `api_reference_tests.py`)
contained 7 lambdas, 42 comprehensions/generator expressions and 43 procedure
interfaces without complete input/result annotations. Additional findings were
captured mutable maps in nested generator helpers, repeated header reads during
AST traversal, whole-member archive reads, child cleanup limited to the normal
timeout path, anonymous PowerShell filtering, and anonymous emitted JavaScript
search predicates. These are implementation findings, not merely formatting.

The correction gives synchronous command/JSON boundaries explicit types; moves
compiler extraction and reference rendering state onto named owners; preserves
UTF-8 byte-offset handling; uses named loops and bounded reusable hash scratch;
closes archive-member streams explicitly; and reaps only the acquired test child
on both normal and exceptional exits. PowerShell PATH selection now uses explicit
ordered collection traversal and named state. CI compiler-identity code lives in
a named script rather than an embedded untyped block. The new Python modules are
private tooling, not a new runtime or cross-project contract.

**MEASURED focused checks on Shadow:**

- `python -B tools/native_build_tests.py`: 8 tests passed. Generated fixtures
  cover fingerprint compatibility and changed bytes, bounded stream reads,
  ZIP/tar readback and negative hashes/permissions, diagnostic containment and
  exclusive report creation, timeout escalation, exception cleanup, and reaping
  a real owned Python child. No File Manager process or SDK was opened.
- `python -B gui_forms/tests/api_reference_tests.py`: 5 tests passed using the
  native Clang fixture. Against saved original generator source, the same fixture
  inventory and all 24 unchanged emitted artifacts were byte-identical, including
  reviewed contract sections and the UTF-8 source example. The checked-in golden
  hashes use canonical UTF-8 text/newlines so the fixture can run across hosts.
- `python -B gui_forms/tests/verify_install_tests.py`: 2 tests passed. Named
  command fakes verify configure/build/test/rejected-component order, relocation
  and emulator arguments. No consumer build or installed SDK write occurs.
- `node gui_forms/tests/api_reference_search_tests.js`: order, total match count,
  first-100 display bound, empty/no-match state, listener removal on page hide,
  reconnection on page show and final disposal passed in a generated DOM fixture.
- Both PowerShell files parse. Repeated toolchain entry preserves PATH and the
  explicitly selected compiler's precedence within the test shell.

**Authorized output delta:** the coordinator explicitly admitted rewriting only
emitted `search.js` to named behavior, explicit document-owned listener state and
bounded displayed-match storage. Inventory/HTML/CSS/search-data/coverage output
must otherwise match for an unchanged input fixture. Committed generated docs
are not rewritten until the coordinator confirms authoritative headers are
stable. Concurrent C++ header changes may legitimately change declarations;
fixture equivalence does not claim those live declarations are unchanged.

**Audit limits:** the owned Python source and tests have zero lambdas,
comprehensions/generator expressions or untyped procedure interfaces in the
focused AST inventory. That mechanical result is not a whole-project compliance
claim or a substitute for review of sequencing, ownership and bounds. No full
platform build, live GUI acceptance, native Mac signing execution or release
repackaging was performed for this correction. Full CI remains a coordinated
follow-up after source review. Existing negative CI and provenance results are
retained above.

**Regeneration boundary correction:** after the coordinator reported authoritative
headers stable, the compiler generator completed a full source extraction:
569 types, 5,061 members and 233 functions (5,920 symbols), with zero authored
contracts in its default destination. Inspection established that
`gui_forms/docs/reference/` had no tracked inventory or pages in this checkout;
`docs/library` is a different established projection. The new, verified-untracked
attempt was moved intact to `.build/house-style-tooling/reference-current`.
The coordinator explicitly declined admitting a new reference tree. No tracked
inventory, existing library atlas, SDK or published artifact was changed.

## Independent component consumption

ADR-021 moves provider ownership to `falseywinchnet/gui_forms` and
`falseywinchnet/backend`. `dependencies.lock.json` pins release assets, source
revisions and archive hashes. `gui_forms/` and `backend/` are source submodules;
the latter supplies the C++ wire client and fixtures, not a frontend-triggered
Go/Rust build. Normal native builds require the downloaded backend archive.

Ccache is enabled for C, C++ and Objective-C++ on CI, uses compiler-content
validation and a 500 MB bound, and retains statistics even after failures.
Provider seeds are optional; unavailable seeds fall back to ordinary compilation.
Consumer CTest and package verification always run. Toolkit development-only
profile tests now belong to the provider workflow. No linker policy or runtime
feature changed as a consequence of caching.

Every passing push to main also publishes File Manager's own compiler cache,
`file-manager-cache-<platform>.tar.gz` (the build's working set of toolkit and
frontend objects, its `cache-manifest.json` from template_harness
`harness/cache_manifest.py`, and on macOS the runtime), into the
`build-<commit>` pre-release, as GUI.Forms publishes its own: the native job
archives it after the eviction, and the `publish-cache` job publishes each
passing platform's archive with template_harness `harness/publish_cache.py`.
template_harness `projects/file_manager.toml` names it
(`ci.cache_asset_prefix`), so once `harness.lock` pins that project file a
fresh workspace (`restore_local.py cache`, and the harness's bootstrap proof)
restores it instead of compiling the toolkit and the frontend cold (owner,
2026-11-30: every CI job, cold ones included, under the 30-minute budget).
The `publish-cache` job then deletes the older `build-<commit>` pre-releases
(template_harness `harness/prune_cache_releases.py --keep 5`), keeping the
five newest and any revision `packaging/pinned_cache_revisions.json` pins.
Every job has a limit of 50 minutes or less: the native job took at most
20.9 minutes in the runs of 2026-10-27.
