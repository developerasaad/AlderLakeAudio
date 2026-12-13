# Changelog

## 0.1.1

- Added a native Distribution XML installer with welcome, license, conclusion,
  local-system restriction, Sequoia requirement, and restart requirement.
- Added an installed scoped removal utility and removed the separate uninstall
  package from release output.
- Added build-time ad-hoc signing for AudioService and release-manifest output.
- Added version, payload, archive, and dependency-revision validation to the
  unified build.
- Added GitHub Actions build validation and version-tagged release publishing.

## 0.1.0

- Consolidated read-only jack observation and input routing into AudioService.
- Restricted AppleALC resources and pin configuration to ALC256 layout 200.
- Restricted the embedded firmware build to the pinned Alder Lake SOF image.
- Added native macOS userspace installation and scoped removal packages.
