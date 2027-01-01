/**
 * Copyright (C) 2023 Jeff Shee (jeffshee8969@gmail.com)
 * Copyright (C) 2022 Alynx Zhou (alynx.zhou@gmail.com)
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 2 of the License
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';
import Shell from 'gi://Shell';

import * as Main from 'resource:///org/gnome/shell/ui/main.js';

// This shader is copied from Mutter project.
// See <https://gitlab.gnome.org/GNOME/mutter/-/blob/main/src/compositor/meta-background-content.c>.
const fragmentShaderDeclarations = [
    'uniform vec4 bounds;           // x, y: top left; z, w: bottom right     \n',
    'uniform float clip_radius;                                               \n',
    'uniform vec2 pixel_step;                                                 \n',
    '                                                                         \n',
    'float                                                                    \n',
    'rounded_rect_coverage (vec2 p)                                           \n',
    '{                                                                        \n',
    '  float center_left  = bounds.x + clip_radius;                           \n',
    '  float center_right = bounds.z - clip_radius;                           \n',
    '  float center_x;                                                        \n',
    '                                                                         \n',
    '  if (p.x < center_left)                                                 \n',
    '    center_x = center_left;                                              \n',
    '  else if (p.x > center_right)                                           \n',
    '    center_x = center_right;                                             \n',
    '  else                                                                   \n',
    '    return 1.0; // The vast majority of pixels exit early here           \n',
    '                                                                         \n',
    '  float center_top    = bounds.y + clip_radius;                          \n',
    '  float center_bottom = bounds.w - clip_radius;                          \n',
    '  float center_y;                                                        \n',
    '                                                                         \n',
    '  if (p.y < center_top)                                                  \n',
    '    center_y = center_top;                                               \n',
    '  else if (p.y > center_bottom)                                          \n',
    '    center_y = center_bottom;                                            \n',
    '  else                                                                   \n',
    '    return 1.0;                                                          \n',
    '                                                                         \n',
    '  vec2 delta = p - vec2 (center_x, center_y);                            \n',
    '  float dist_squared = dot (delta, delta);                               \n',
    '                                                                         \n',
    '  // Fully outside the circle                                            \n',
    '  float outer_radius = clip_radius + 0.5;                                \n',
    '  if (dist_squared >= (outer_radius * outer_radius))                     \n',
    '    return 0.0;                                                          \n',
    '                                                                         \n',
    '  // Fully inside the circle                                             \n',
    '  float inner_radius = clip_radius - 0.5;                                \n',
    '  if (dist_squared <= (inner_radius * inner_radius))                     \n',
    '    return 1.0;                                                          \n',
    '                                                                         \n',
    '  // Only pixels on the edge of the curve need expensive antialiasing    \n',
    '  return outer_radius - sqrt (dist_squared);                             \n',
    '}                                                                        \n',
].join('');

const fragmentShaderCode = [
    'vec2 texture_coord;                                                      \n',
    '                                                                         \n',
    'texture_coord = cogl_tex_coord0_in.xy / pixel_step;                      \n',
    '                                                                         \n',
    'cogl_color_out *= rounded_rect_coverage (texture_coord);                 \n',
].join('');

// Shell 51 moved snippet-based effects to Clutter. Older Shell releases
// build a pipeline themselves and expose the hook enum in Shell or Cogl.
const RoundedCornersEffect = GObject.registerClass(
    {GTypeName: 'VividWallpaperRoundedCornersEffect'},
    Clutter.ShaderEffect.new_with_snippet
        ? class extends Clutter.ShaderEffect {
            vfunc_get_static_snippet() {
                return Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT,
                    fragmentShaderDeclarations, fragmentShaderCode);
            }
        }
        : class extends Shell.GLSLEffect {
            vfunc_build_pipeline() {
                this.add_glsl_snippet((Shell.SnippetHook ?? Cogl.SnippetHook).FRAGMENT,
                    fragmentShaderDeclarations, fragmentShaderCode, false);
            }
        }
);

/**
 * Shell addresses uniforms by location, Clutter by name.
 *
 * @param {Clutter.OffscreenEffect} effect - The active clipping effect
 * @param {string} name - Shader uniform name
 * @param {number[]} values - Components of the uniform
 */
function setUniform(effect, name, values) {
    const uniform = effect.get_uniform_location?.(name) ?? name;
    effect.set_uniform_float(uniform, values.length, values);
}

/**
 * Follow the background content's animated clip. Mutter only rounds the
 * content itself, so its live wallpaper child needs the same mask.
 *
 * @param {Meta.BackgroundActor} backgroundActor - Shell's background for this monitor
 * @param {Clutter.Actor} wallpaper - The widget containing the helper clone
 */
export function bindRoundedCorners(backgroundActor, wallpaper) {
    const {content, monitor: monitorIndex} = backgroundActor;
    let effect = null;

    const updateBounds = () => {
        if (!effect)
            return;

        const monitor = Main.layoutManager.monitors[monitorIndex];
        const {width, height} = wallpaper;
        if (!monitor || !width || !height)
            return;

        // The clone spans the full monitor, but panels and docks can inset
        // the visible work area on any side. Use the same monitor pixels as
        // the background content, including on fractionally scaled outputs.
        const area = Main.layoutManager.getWorkAreaForMonitor(monitorIndex);
        const scale = monitor.geometry_scale;
        const sx = monitor.width * scale / width;
        const sy = monitor.height * scale / height;

        // ClutterOffscreenEffect pads an integral actor allocation by two
        // units at the top/left and one at the bottom/right. Its texture
        // coordinates include this border even though the clone does not.
        const x = (area.x - monitor.x) * scale + 2 * sx;
        const y = (area.y - monitor.y) * scale + 2 * sy;
        setUniform(effect, 'pixel_step', [1 / ((width + 3) * sx), 1 / ((height + 3) * sy)]);
        setUniform(effect, 'bounds', [x, y, x + area.width * scale, y + area.height * scale]);
        effect.queue_repaint();
    };

    const updateRadius = () => {
        const radius = content.rounded_clip_radius;
        const monitor = Main.layoutManager.monitors[monitorIndex];
        if (!radius || !monitor) {
            if (effect) {
                wallpaper.remove_effect(effect);
                wallpaper.clip_to_allocation = false;
                effect = null;
            }
            return;
        }

        if (!effect) {
            // Older Clutter versions include the full-size clone source in
            // the paint volume unless it is clipped to the preview allocation.
            wallpaper.clip_to_allocation = true;
            effect = new RoundedCornersEffect();
            wallpaper.add_effect(effect);
            updateBounds();
        }
        setUniform(effect, 'clip_radius', [radius * monitor.geometry_scale]);
        effect.queue_repaint();
    };

    wallpaper.connect('notify::allocation', updateBounds);
    global.display.connectObject('workareas-changed', updateBounds, wallpaper);
    content.connectObject('notify::rounded-clip-radius', updateRadius, wallpaper);
    updateRadius();
}
