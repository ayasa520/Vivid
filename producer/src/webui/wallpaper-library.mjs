export function wallpaperSources(response, state, previous = []) {
  const global = state.global ?? {};
  const sources = response.sources ?? global['wallpaper-sources'];
  if (Array.isArray(sources))
    return sources;

  // An older bridge can serve the new UI while still returning only one
  // libraryPath. It expands Steam libraries into project roots and leaves
  // individual local files and folders at the selected path.
  const path = response.libraryPath ?? global['change-wallpaper-directory-path'];
  if (!path)
    return [];

  // A legacy settings refresh has no roots, and the scene assets can live
  // outside Steam. Keep the classification from the last scan of this path.
  if (!response.roots && previous.length === 1 && previous[0].path === path)
    return previous;
  if (response.roots?.some(root => root !== path) ||
      state['resolved-scene-assets-directory'] === `${path}/steamapps/common/wallpaper_engine/assets`)
    return [{type: 'steam', path}];
  const type = /\.(mp4|m4v|mov|mkv|webm)$/i.test(path) ? 'video' : 'folder';
  return [{type, path}];
}
