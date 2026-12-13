# Building AlderLakeAudio

Most users should install the official release; see [Installation.md](Installation.md). This document is for building from source and for maintaining releases.

## Requirements

- An Intel Mac running macOS Sequoia. The build produces x86_64 binaries only.
- Xcode 16.3. GitHub Actions uses `/Applications/Xcode_16.3.app` on the `macos-15-intel` runner. Select the same version locally with `sudo xcode-select --switch`.
- Command-line tools used by the build: `git`, `xcodebuild`, `make`, `swift`, `codesign`, `pkgbuild`, `productbuild`, `ditto`, `shasum`, `plutil` and `python3`. The build stops if one is missing.
- Network access to GitHub on the first build, to fetch the pinned dependencies.

## Build

```sh
./Scripts/build.sh
```

The script builds Lilu, AppleALC, TGLDmic and AudioService, runs the tests, signs AudioService, creates the package and the archive, and verifies the result. It writes to `release/`:

```text
release/AlderLakeAudio-<version>-Sequoia-x86_64.zip
release/AlderLakeAudio-<version>-Sequoia-x86_64.zip.sha256
release/AlderLakeAudio-<version>-Sequoia-x86_64/   (the extracted layout)
```

The archive contains `Kexts/AppleALC.kext`, `Kexts/TGLDmic.kext`, `AlderLakeAudio.pkg`, `Uninstall.sh`, `Installation.md`, `LICENSE`, `NOTICE`, `LICENSES/` and `RELEASE-MANIFEST.json`.

The tests that run during the build are:

- the AudioService Swift package tests (`swift test`);
- the TGLDmic Python tests in `TGLDmic/tests`;
- the TGLDmic C++ host tests, compiled and run by `TGLDmic/tests/run-host-tests.sh`. They use the NHLT table recorded on the MSI Modern 14 C12MO, in `TGLDmic/tests/fixtures/supported-hardware-nhlt.bin`.

`Scripts/verify-release.sh <archive>` checks a finished archive: its checksum, the exact archive layout, the executable `Uninstall.sh`, the manifest checksums, the package resources (the Welcome, License and Conclusion RTF files and their declared types), the package payload, and that the installed `uninstall.sh` equals `Uninstall.sh`. The build runs it automatically, and so does CI.

## Dependencies

Lilu and MacKernelSDK are built from fixed upstream revisions, recorded in `Dependencies.lock`. `Scripts/fetch-dependencies.sh` clones them, checks out the exact commits and verifies the result. The build calls it for you.

- The default location is `.dependencies/` in the repository root. It is ignored by Git.
- Set `ALDERLAKE_AUDIO_DEPS` to use another location. The path is resolved to an absolute path.
- All components use this one location. AppleALC and TGLDmic receive the Lilu and MacKernelSDK paths through Xcode build settings and the `SDK` make variable. The build does not create symbolic links, and it does not copy `Lilu.kext` or MacKernelSDK into a component directory.
- Lilu's Xcode project refers to its SDK through a path that breaks when the checkout path contains a space. During the Lilu build only, `build.sh` rewrites that one setting, then restores the file and checks that the checkout has no changes.
- Compiler paths are passed as relative, space-free paths. The build stops if the dependency directory cannot be expressed that way.

To change a dependency, edit its `commit` in `Dependencies.lock`, run the build and the tests, and commit the lock file.

## Versioning

`VERSION` holds the release version as `major.minor.patch`. `AudioService/Sources/audioservice/ProjectVersion.swift` must contain the same value as `let audioServiceVersion = "<version>"`, and the build fails if the two differ. Versions are never incremented automatically; change them by hand and commit them together.

Release tags are named `v<version>`. Do not create them by hand: the workflow creates the tag.

## GitHub Actions

`.github/workflows/build.yml`, **Build and release**, runs on `macos-15-intel` with the same `Scripts/build.sh`.

| Trigger | Result |
|---|---|
| Pull request to `main`, or push to `main` | Build and verify. Nothing is published. |
| Manual run with **publish** off | Build, verify and upload the archive as a workflow artifact. |
| Manual run with **publish** on | Build, verify, create the tag for the built commit, and publish the release. |
| Push to `main` that raises `VERSION` | Same as a manual publish. |

Publishing is done by a separate job that:

1. requires the built commit to be contained in `main`;
2. checks the archive checksum and that the manifest records the same version and source commit;
3. stops if a published release already exists for the version, or if the tag exists on a different commit;
4. creates an annotated tag at the exact built commit, using `GITHUB_TOKEN`;
5. creates a draft release, uploads the archive and its checksum, verifies both uploaded checksums, and then publishes.

If a run is interrupted after the draft was created, run the workflow again with publish on. It reuses the draft when the tag points to the same commit. A published release is never overwritten. The workflow permissions are read-only except for the publishing job.

## Release procedure

1. Update `VERSION` and `ProjectVersion.swift`, update `CHANGELOG.md`, and commit.
2. Push to `main`. Because `VERSION` increased, the workflow builds, tags and publishes. To publish a version whose `VERSION` was committed earlier, run the workflow manually with publish enabled.
3. Check the release page: the tag `v<version>`, the archive and the `.sha256` file. Download the archive and run `shasum -a 256 -c` on it.

The workflow checks the build, not the audio behavior. Test a release on the supported hardware before you publish it.

## Notes on the packages

- The package is signed only by the build: AudioService is ad-hoc signed with the identifier `com.asaadkhan.alderlakeaudio.service`. The package has no Developer ID signature and is not notarized.
- `Packaging/uninstall.sh` is the only uninstall implementation. The build copies it into the package payload and into the archive as `Uninstall.sh`.
- The installer text lives in `Packaging/Resources/*.rtf`, declared in `Packaging/Distribution.xml.in`. Keep these files ASCII-only RTF: write non-ASCII characters as RTF escapes such as `\'a9`.
