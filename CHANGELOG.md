# SurfaceForge

Every released version of SurfaceForge, newest first. A release publishes **one** section of this
file — the one whose heading matches its tag — as its release notes; for an `open` plugin those
notes are posted to Discord `#releases` automatically. Write for someone who installs the plugin,
not for the commit log.

Headings are `## <x.y.z> — <date>`. Use `Added` / `Changed` / `Fixed` / `Compatibility` /
`Known issues`, only the ones that apply.

## 0.2.0 — 2026-12-01

### Added
- Review a material generated from a prompt or reference before creating Unreal material assets. The finished result is displayed in the NP24 editor preview.
- Keep approved source tiles available across editor restarts.

### Fixed
- Adds checks for unreadable, missing and incompatible texture maps before reporting a successful import. Preserves higher-bit-depth height data on the supported path and handles metallic and decal opacity separately.

### Compatibility and limits
- Preview candidate for UE 5.8 Windows. Use the matching Local, PATINA and Toolset builds; providers are optional.
- Validate the packaged import and reopened output under fixed lighting before a general release.

## 0.1.2 — 2026-10-04

### Changed
- Copyright and licence notices now name Bojan Andrejek / MetaWorx LLC. It is still Apache 2.0, and nothing about how you may use it changed.

## 0.1.1 — 2026-09-08
- Packaging fix: the release now carries everything the register allows. `BuildPlugin`'s filter excludes `Config/` and every `public_extra` path, so earlier zips shipped without them.

## 0.1.0 — 2026-09-07
- Scaffold SurfaceForge local-first material generation
- Package the SurfaceForge local runner with the plugin
- Make SurfaceForge limits and map provenance explicit
- Two defects the scaffold could only show by running, and the papers to match
- Masters that ship, so a graduation ends in a material rather than five textures
- Masters that compile, and an import that stops duplicating itself
- A tab, so a surface can be made by somebody who has not read the code
- A Surface Definition stops being an anonymous data asset
- The panel separates what is still being chosen from what was made
- The work on the left, the controls on the right
- Resolution means the size that is generated, and the price says which price
- The whole set goes open, the toolset catches up with the panel, and the papers say what is true
- SurfaceForgeLocal and SurfaceForgePatina ship free, not open
