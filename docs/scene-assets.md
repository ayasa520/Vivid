# Scene resources

## Configure a resource library

Use **Settings → Scene Settings** in the WebUI. These settings apply to
all scene wallpapers. Video and web renderers do not use the scene library.

| Setting | Config key | Accepted values |
| --- | --- | --- |
| Shader source | `scene-shader-source` | `builtin` (default) or `library` |
| Resource directory | `scene-assets-directory` | Empty (automatic discovery) or one readable directory |

**Built-in** uses the shader programs and include files shipped with Vivid.
**Resource library** uses the selected directory's programs and includes.
Neither choice silently falls back to the other. Changing shader source or
the resolved directory reloads the affected scene workers.

The **Wallpaper Library** lists Steam libraries, local folders and video
files in the order they were added. The `wallpaper-sources` array stores
a `type` (`steam`, `folder` or `video`) and a `path` for each entry.
An empty array clears all sources.
Older configurations keep their single `change-wallpaper-directory-path`
until the first source edit.

When **Resource directory** is blank, Vivid looks for
`steamapps/common/wallpaper_engine/assets` in the configured Steam libraries
in order and then in the Steam library containing the current project.
It uses the first readable directory. A project
with all its required files can run without a shared directory.

To supply your own files, click **Choose directory** in the local WebUI
and confirm a folder in the system picker. Vivid checks and applies the
selection immediately. Cancelling leaves the current setting unchanged.
You can also enter an absolute path or a path beginning with `~/` and click
**Apply directory**. Choose the folder containing the resource subdirectories
or its parent if the folder is named `assets`.

For a folder that Flatpak cannot read directly, use **Choose directory**
to grant access through the desktop portal. Vivid saves the path returned
by the portal. Keep that path even if it starts with `/run/flatpak/doc/`
or `/run/user/…/doc/`. Typing a host path does not grant access. Reopen
the picker if access has been revoked.

The WebUI shows the resolved directory. A partial library is fine. Its
missing files are never filled from another library. An example layout follows.

```text
my-library/
  materials/
    effects/
    util/
  effects/
  fonts/
  models/
  particles/
  shaders/
    effects/
```

Keep project-relative names and capitalization. The directory must be
readable by the producer and its renderer processes, including inside a
sandbox. The WebUI accepts a path on the machine running Vivid.

## How a scene resolves a file

| Resource | Lookup order |
| --- | --- |
| Scene document | Project document or its package, selected by the project manifest |
| Shader program and includes | Project files, then the selected shader source |
| Textures, effects, materials, models, particle definitions and file-based fonts | Project files, then the selected resource directory |
| System font or font family requested by name | System font lookup via Fontconfig |
| Generated render targets and live inputs | Renderer state |

An effect can reference a short material or program path such as
`materials/effects/example.json`. The library can provide that path at its
root or under `effects/<name>/materials/effects/`. A root file takes
priority. If several effect folders claim the same short path, supply an
unambiguous file at the root. A project can replace an individual shader
stage. A new program needs both a vertex stage and a fragment stage.
A conditional include is required only when the preprocessor selects its branch.

A dialog identifies an unavailable resource by file path or shader name.
For example, a missing `/assets/materials/example.tex` refers to
`materials/example.tex` inside the project or resource directory. Check
the selected path and file permissions. If Vivid cannot handle a shader
variant, choose **Resource library** with a compatible program. Invalid
directory entries are rejected before saving. A saved library can still
lack a particular file. Correct it and apply the directory again to retry.
The WebUI also surfaces failed starts when reopened and reports script
errors that occur while the scene is running.

## Developer overrides

With no custom directory, `VIVID_SCENE_ASSETS_DIR` can specify an
existing resource directory before Steam discovery. For an isolated
test, `VIVID_SCENE_SHARED_ASSETS=0` disables the shared mount entirely,
including any configured custom directory. The paired comparison tool
sets its own policy for each run.

## Choosing an effect version

Several effect programs changed between asset releases. By default Vivid
uses the current behavior. If the shared effect library contains both
stages of the older fluid advection program without the cursor helper, Vivid selects
the older behavior for radial blur, parallax, ripples, scrolling and the
affected fluid simulation passes. Files supplied by the project retain
priority with either version.

For a project library without version markers, set
`WESCENE_EFFECTS_PROFILE=legacy` in the producer environment to select
the older programs. Set `WESCENE_EFFECTS_PROFILE=current` to force the
current programs, or leave the variable unset for automatic selection.

## Comparing the two rendering paths

Use a diagnostics-enabled direct-run build, a local source of shared assets
for the reference capture, and a Vulkan device with the validation layer
available. Set `VIVID_WORKSHOP_ROOT` to a directory of scene projects.
Building from source requires the renderer submodules, the CEF archive
used by direct-run, and GLib development tools including
`glib-compile-resources`.

```sh
tools/vivid.sh build direct-run
export VIVID_WORKSHOP_ROOT=/path/to/steamapps/workshop/content/431960
tools/vivid.sh golden assets --tier quick --require-local-shaders
tools/vivid.sh golden assets --effects all --require-local-shaders
tools/vivid.sh golden assets --tier quick --require-local-shaders \
    --candidate-assets-dir /path/to/limited-assets
```

The first capture uses library shaders. The second uses built-in shaders.
Both use the same project files and shared directory by default.
`--require-local-shaders` fails if the second capture reads a shader or header
from the shared directory. `--standalone` disables that directory entirely
for the second capture. Use it with self-contained projects. To test a
smaller directory containing only the
remaining dependencies, use `--candidate-assets-dir` in place of
`--standalone`. Keep the same relative paths inside the smaller directory.
The reference capture still uses the full shared directory. Use
`--render-node` to select the same GPU for both runs and `--scenario`
to exercise other inputs.

The `--effects` selection generates one checker layer per effect and
reads each effect from the selected library. The fixtures supply identical
procedural maps to both runs for effects that expect a project-local
normal or flow map.

The default `selfcheck` scenario runs 40 fixed steps with pointer, click and
audio inputs. For `--tier fixtures` each scene uses its declared scenario
unless `--scenario` overrides it. Both runs hold embedded videos at the first decoded frame to
isolate shader differences from decoder timing. The comparison checks the
sampled frames at full RGBA precision with zero tolerance and no masks.
The report under `.build/golden/runs/assets-*/assets.json` lists successful
shared reads, frame results and errors for each project. Adjacent capture
logs and manifests identify the selected asset source and inputs.
The accompanying `dependencies.json` groups the second capture's shared
files by path, with a read count for each project. It lists projects
that passed without shared reads and identifies failures separately.
The file list reflects the inputs exercised during this run. A different
setting or interaction may activate other resources.

These captures isolate resource changes within Vivid for the selected
inputs. Verifying playback timing, untested material combinations and
agreement with another renderer requires separate comparisons.
