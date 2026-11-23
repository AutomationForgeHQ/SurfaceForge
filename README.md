<!-- kovati:header -->
<p align="center"><a href="https://kovati.dev/tools/surfaceforge/"><img src="https://raw.githubusercontent.com/AutomationForgeHQ/.github/main/profile/assets/surfaceforge.jpg" width="100%" alt="SurfaceForge, part of Kovati" /></a></p>

<p align="center">Part of <a href="https://kovati.dev"><b>Kovati</b></a>, production tools for Unreal games · <a href="https://kovati.dev/worldbuilding/">Worldbuilding</a><br />
<a href="https://kovati.dev/tools/surfaceforge/">Product page</a> · <a href="https://docs.kovati.dev">Documentation</a> · <a href="https://kovati.dev/download/">Install with the Kovati Hub</a> · <a href="https://kovati.dev/discord">Discord</a></p>
<!-- /kovati:header -->

# SurfaceForge

Text or a photograph becomes a tiling PBR material in your project: generate a few, look at them,
keep one, get a material instance with every map wired into it.

<!-- forge:version -->**Version 0.1.2. Experimental.**<!-- /forge:version --> Free and open source, Apache-2.0, like the toolset. The two
providers (SurfaceForgeLocal, SurfaceForgePatina) are free but closed-source — see their own
READMEs.

Add-on only in the sense that matters: removing this plugin leaves the textures and materials it
made behind, and they keep working — see *Surviving removal* below.

---

## The loop

```
describe it  ->  generate previews  ->  choose one  ->  graduate  ->  material
```

**Previews are cheap and plural.** Base colour only, at the generation resolution, one per variant.
Each comes back with its own seed, which is the whole point: the one you choose can be reproduced
exactly rather than approximately.

**Graduation replays that seed** at full quality and fetches every map the provider offers. What you
picked is what you get, which is not true of "generate again and hope".

Both halves are the same subsystem whether a person or an agent drives them. The panel edits the
Surface Definition asset and asks the subsystem to work; the toolset calls the same functions. Neither
has a privileged path, so an agent and a person can work on the same surface without disagreeing.

## Where to find it

**Tools → Automation Forge → SurfaceForge**, or double-click any Surface Definition — the asset opens
the panel on itself rather than a details view of its fields.

New definitions live under **Add → Automation Forge → SurfaceForge**.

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
`metallic`, `height`, `ao`, `specular`, `opacity`. A master of your own must use those exact names or
it receives nothing. Maps a provider does not return fall back to the master's defaults: white for ao
and opacity, black for metallic and height, so an absent map reads as "no occlusion" rather than as a
black surface.

`PhysicalWidthCm` scales the UVs, so the same generated surface can be a floor plate or a wall panel
without regenerating it. On the metalness master `height` drives a bump offset with a `HeightRatio`
to turn it down or off.

**Point a definition at your own master and it wins.** Nothing here overrides a reviewed choice.

## Surviving removal

Masters ship inside this plugin, which is convenient and not durable — an instance parented here
breaks if the plugin is uninstalled.

`DeployMastersTo` in the settings names a project folder, and **a copy of a master found there is
preferred over the plugin's own**. Deploy the masters once and every later graduation parents to
project content, after which the generated materials work with this plugin deleted.

Copying them there is a manual step today. The resolution half is built; the button is not.

## What it writes, and where

| | |
|---|---|
| Definitions | `/Game/_Generated/SurfaceForge/Definitions` |
| Textures and material instances | `/Game/_Generated/SurfaceForge/Materials/<definition>` |
| Every graduated map, as PNG | `Forge/Library/SurfaceForge/<definition>/<take>` |

The library copy is never deleted automatically and never expires, which matters on a hosted provider
whose result URLs do. **A definition owns its outputs**: re-importing overwrites them rather than
producing a second set beside the first.

## Providers

| | |
|---|---|
| [`SurfaceForgeLocal`](https://kovati.dev/plugins/surfaceforge/) | StableMaterials and MatFuse on your own GPU. No account, no fee |
| [`SurfaceForgePatina`](https://kovati.dev/plugins/surfaceforge/) | PATINA on fal.ai, metered, bring your own key |
| [`SurfaceForgeToolset`](https://github.com/AutomationForgeHQ/SurfaceForgeToolset) | the same actions as MCP tools |

## Known gaps

OPEN_ITEMS.md is the register and is kept current. The two worth knowing before you
start: **no provider returns an opacity map**, so a decal has no cutout; and **provenance is one tier
of three** — artifacts are vaulted, but no ledger is written beside them, so a take can be recovered
and nothing about what it cost can be answered.

SCOPE.md is the plan this was built against, including what was deliberately deferred.
