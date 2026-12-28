# Building

The only compiled component is the Swift AudioService executable. No Lilu, AppleALC, IntelSSTDMIC, TGLDmic or HAL compilation is part of the build.

Use the manual **Build and release** GitHub Actions workflow on the service-only branch with publishing disabled. It runs the existing Swift tests, builds for Intel macOS, packages the service and verifies the archive. The branch is experimental and must not publish a release.

The macOS build script is `Scripts/build.sh`. It requires Swift, Xcode and the native macOS packaging tools. `Scripts/verify-release.sh` verifies the archive, package payload, installer resources and checksums. Driver versions in the manifest describe the tested external runtime dependencies, not bundled binaries.
