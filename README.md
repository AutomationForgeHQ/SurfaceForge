<!-- kovati:header -->
<p align="center"><a href="https://kovati.dev/tools/surfaceforge/"><img src="https://raw.githubusercontent.com/AutomationForgeHQ/.github/main/profile/assets/surfaceforge.jpg" width="100%" alt="SurfaceForge, part of Kovati" /></a></p>

<p align="center">Part of <a href="https://kovati.dev"><b>Kovati</b></a>, production tools for Unreal games · <a href="https://kovati.dev/worldbuilding/">Worldbuilding</a><br />
<a href="https://kovati.dev/tools/surfaceforge/">Product page</a> · <a href="https://docs.kovati.dev">Documentation</a> · <a href="https://kovati.dev/download/">Install with the Kovati Hub</a> · <a href="https://kovati.dev/discord">Discord</a></p>
<!-- /kovati:header -->

# SurfaceForge

Build an Unreal material instance from local PBR maps, a photograph, or a provider-generated material. The input images and the material mapping determine how it tiles.

<!-- forge:version -->**Version 0.2.0. Experimental.**<!-- /forge:version --> Free and open source, Apache-2.0, like the toolset. The two
providers (SurfaceForgeLocal, SurfaceForgePatina) are free but closed-source — see their own
READMEs.

This is an experimental editor tool. Materials that use the supplied plugin master still need it.
For project-owned outputs, see *Surviving removal* below.

---

## The loop

```
describe it  ->  generate previews  ->  choose one  ->  graduate  ->  material
```

**Previews are base-colour swatches.** They do not show lighting response, normal direction,
physical scale, or seams.

**Graduation starts a separate full-map generation using the selected take's settings and seed.**
Different inference stages can change the pattern. It is not pixel-identical map extraction from
the approved swatch. Check the finished material on geometry before using it.

Both halves are the same subsystem whether a person or an agent drives them. The panel edits the
Surface Definition asset and asks the subsystem to work; the toolset calls the same functions. Neither
has a privileged path, so an agent and a person can work on the same surface without disagreeing.

## Where to find it

**Tools → Automation Forge → SurfaceForge**, or double-click any Surface Definition — the asset opens
the panel on itself rather than a details view of its fields.

New definitions live under **Add → Automation Forge → SurfaceForge**.

## Make a material

Open **Tools → Automation Forge → SurfaceForge**, choose **New Surface**, and set **Kind**. Use **Opaque** for a dielectric such as concrete or bark and **Metal** for bare metal.

| Starting point | In the panel | What the material uses |
|---|---|---|
| A measured or authored PBR set | Choose **From maps…** and select its base-color PNG. Put `normal.png` and `roughness.png` beside it. | Supplied maps at their decoded dimensions. Include `metallic.png` for metal. Optional siblings include `ao.png`, `height.png`, `specular.png`, `emissive.png` and `opacity.png`. Decals require opacity. |
| A photograph or a downloaded tile | Choose **From photo…**, then a PNG or JPEG up to 4096 pixels on each edge. | A local relief estimate. Brightness gradients supply normals. Opaque uses roughness 190/255 and metallic 0. Metal uses roughness 100/255 and metallic 1. For painted metal, weathering or mixed surfaces, supply authored roughness and metalness via **From maps…**. |
| A description or reference for a provider | Enter the brief or choose a Content Browser texture, choose a provider, check the estimate, and **Generate swatches**. | Choose a preview, then **Use exact swatch** for the same local relief estimate, or **Generate full maps** for provider inference. Full generation can change the pattern and incur a fee. |

**Use exact swatch** reads the frozen preview that the panel displayed. PNG input stays byte-identical in the take's base-color file. JPEG is decoded and stored as PNG. The child take records the preview ID. Photographed lighting and edge discontinuities remain in the source. Mixed reflectance needs authored masks.

**Material import settings → Placement** controls the next import. **Automatic** keeps the definition's custom master or the usual stock choice. **Mesh UV** selects the project UV master and exposes a repeat multiplier and offsets in tiles. **World** selects the project world master and exposes tile width and XYZ offsets in centimetres. Each explicit mode requires a compatible project master. Assign it in **Project Settings → Plugins → SurfaceForge → Graduation → Masters**, or install `M_SurfaceForge_MeshUV` and `M_SurfaceForge_World` under the configured `DeployMastersTo` folder. The UV master expects `UVTiling`, `UVOffsetU`, `UVOffsetV`. The world master expects `PhysicalWidthCm`, `UVTiling`, `WorldOffsetX`, `WorldOffsetY`, `WorldOffsetZ`.

**Packed UV** uses the built-in mesh-UV master for opaque dielectric and metal surfaces. Choose **Material import settings → Placement → Packed UV**, set the repeat multiplier and UV offsets, then import a map set. The output includes base color, a tangent-space normal and one linear mask texture. Red stores ambient occlusion, green stores roughness, and blue stores metalness. Missing AO defaults to white. An opaque dielectric can omit metallic for a black metallic channel. Metal still requires a metallic source. Packed UV consumes separate mask inputs, retains their originals in the take vault, and omits displacement from its shader. For a specular workflow, decals, emission or custom shading, choose a compatible master through **Automatic**.

Enable **Save new material and textures to disk** before importing to persist the generated assets. Save the Surface Definition in the Content Browser to retain candidate history across sessions. Use **Open material** to inspect the instance. **Reimport selected take** creates another instance from a completed take using the current finish and works offline with a complete project vault. Keep the vault with the project for future reimports. Check UV cuts and tile edges under a grazing light on the target mesh.

Agents call `ImportLocalSurface` with `bUseExistingMaps` true for map sets or false for photos. For a generated preview, call `FreezeSurfaceSwatch`, inspect its local file, then call `MakeMapsFromSwatch` with the same candidate ID. `SetSurfaceFinish` supplies the same placement and save settings as the panel. `ImportSurfaceCandidate` reimports an existing take.

## Masters, and why there are three

A graduation imports textures and then instances a **master material**. Three ship in this plugin's
own content, because the providers disagree about what a surface is:

| Master | For | Parameters |
|---|---|---|
| `M_SurfaceForge_Metalness` | StableMaterials, PATINA | basecolor, normal, roughness, metallic, height, ao |
| `M_SurfaceForge_Specular` | MatFuse — no metallic map | basecolor, normal, roughness, specular |
| `M_SurfaceForge_Decal` | the decal domain | basecolor, normal, roughness, opacity |

Which one is used is decided by **what came back**, not by which provider was asked: a set carrying
`specular` and no `metallic` is a specular workflow whoever produced it, and feeding that map to a
metallic input would be silently wrong rather than obviously wrong.

Their parameters are named for the importer's own slugs — `basecolor`, `normal`, `roughness`,
`metallic`, `height`, `ao`, `specular`, `opacity`. A custom master needs the matching required
texture parameters. Base colour, normal and roughness are required for complete material import;
metal and decal additionally require their corresponding metallic or opacity map. Optional maps
may use a valid master's defaults. Unsupported material kinds should use a reviewed custom master,
not a generic opaque shader.

The width setting is passed as `PhysicalWidthCm`. Its effect depends on the master's UV setup;
it is not a world-space size guarantee for arbitrary geometry. On the metalness master `height` drives a bump offset with a `HeightRatio`
to turn it down or off.

**A custom master is an explicit choice.** Verify that it exposes the required textures and uses the right shader domain.

## Surviving removal

Masters ship inside this plugin, which is convenient and not durable — an instance parented here
breaks if the plugin is uninstalled.

`DeployMastersTo` in the settings names a project folder, and **a copy of a master found there is
preferred over the plugin's own**. Use a project-owned parent and copy or replace all of its dependencies before expecting the
material to work without this plugin.

Copying them there is a manual step today. The resolution half is built; the button is not.

## What it writes, and where

| | |
|---|---|
| Definitions | `/Game/_Generated/SurfaceForge/Definitions` |
| Textures and material instances | `/Game/_Generated/SurfaceForge/Materials/<definition>` |
| Every graduated map, as PNG | `Forge/Library/SurfaceForge/<definition>/<take>` |

The library copy is never deleted automatically and never expires, which matters on a hosted provider
whose result URLs do. Reimport checks the local map cache before calling a provider. New imports
use fresh output names and leave existing materials and their callers unchanged.

## Providers

| | |
|---|---|
| [`SurfaceForgeLocal`](https://kovati.dev/plugins/surfaceforge/) | StableMaterials and MatFuse on your own GPU. No account, no fee |
| [`SurfaceForgePatina`](https://kovati.dev/plugins/surfaceforge/) | PATINA on fal.ai, metered, bring your own key |
| [`SurfaceForgeToolset`](https://github.com/AutomationForgeHQ/SurfaceForgeToolset) | the same actions as MCP tools |

## Known gaps

The current supplied providers do not emit opacity, so they cannot generate a cutout decal.
In-panel 3D material review and learned PBR decomposition of a frozen photograph remain open. Packed masks are available with the Packed UV master. OPEN_ITEMS.md records the original prototype findings. The
Colony NP24 desktop handoff is the current branch acceptance plan.

SCOPE.md is the plan this was built against, including what was deliberately deferred.
