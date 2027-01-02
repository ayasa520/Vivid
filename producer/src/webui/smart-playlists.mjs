import {confirmAction, setSelectValue} from './vivid-controls.mjs';
import {createPlaylistLibrary, iconButton, labelButton, matchingProjects, node, uniqueTags} from './playlist-library.mjs';
import {workshopTag} from './workshop-filters.mjs';

export const playlistStrings = {
  en: {
    'playlist.queue': 'Playlist',
    'playlist.new': 'New',
    'playlist.configure': 'Configure',
    'playlist.switch': 'Choose a playlist',
    'playlist.manage': 'Manage playlists…',
    'playlist.addItem': 'Add to playlist',
    'playlist.removeItem': 'Remove from playlist',
    'playlist.removeTitle': 'Remove “{title}” from playlist',
    'playlist.addFavorite': 'Add to favorites',
    'playlist.removeFavorite': 'Remove from favorites',
    'playlist.more': 'More actions for {title}',
    'playlist.clear': 'Clear playlist',
    'playlist.clearConfirm': 'Clear “{name}”? The wallpapers will stay in your library.',
    'playlist.clearSmart': 'Clear “{name}” and turn off automatic additions? Favorites and tags will stay unchanged.',
    'playlist.play': 'Play',
    'playlist.matched': 'Matched “{name}”',
    'playlist.prefer': 'Play first',
    'playlist.priority': 'Move this playlist to the top and play it when its conditions match',
    'playlist.pause': 'Pause',
    'playlist.startAuto': 'Start automatic rotation',
    'playlist.stopAuto': 'Pause automatic rotation',
    'playlist.expand': 'Show wallpapers',
    'playlist.collapse': 'Hide wallpapers',
    'playlist.hint': 'Click + on a wallpaper or right-click to add it.',
    'playlist.autofill': 'Automatically add matching wallpapers',
    'playlist.fillHint': 'With no filters, all visible ratings are included. Manually added wallpapers stay first.',
    'playlist.restore': 'Restore removed matches ({count})',
    'playlist.mode': 'Playback order',
    'playlist.interval': 'Interval (minutes)',
    'playlist.shared': 'Order and interval apply to all playlists.',
    'playlist.manual': 'Manual',
    'playlist.system': 'System {appearance}',
    'playlist.title': 'Smart playlists',
    'playlist.favorites': 'Favorites',
    'playlist.favorite': 'Add {title} to favorites',
    'playlist.unfavorite': 'Remove {title} from favorites',
    'playlist.noFavorites': 'Click the heart on a wallpaper to add it to your favorites.',
    'playlist.editTags': 'Edit tags',
    'playlist.original': 'Author tags · {tags}',
    'playlist.personalHint': 'Personal tags are saved in Vivid. The original files stay unchanged.',
    'playlist.tagHint': 'Type a tag and press Enter',
    'playlist.addTag': 'Add tag',
    'playlist.removeTag': 'Remove {tag}',
    'playlist.onlyFavorites': 'Favorites only',
    'playlist.tagMode': 'Tag matching',
    'playlist.matchAny': 'Match any tag',
    'playlist.matchAll': 'Match all tags',
    'playlist.add': 'New playlist',
    'playlist.edit': 'Edit playlist',
    'playlist.name': 'Playlist name',
    'playlist.nameHint': 'Evening landscapes',
    'playlist.display': 'Display',
    'playlist.allDisplays': 'All displays',
    'playlist.appearance': 'Desktop appearance',
    'playlist.any': 'Light or dark',
    'playlist.light': 'Light',
    'playlist.dark': 'Dark',
    'playlist.schedule': 'Time range',
    'playlist.from': 'From',
    'playlist.until': 'Until',
    'playlist.overnight': 'Ends the next day',
    'playlist.localTime': 'Local time',
    'playlist.invalidTime': 'Choose two different times.',
    'playlist.allDay': 'All day',
    'playlist.matches': '{count} matching wallpaper{plural}',
    'playlist.ratingHint': 'Hidden content ratings are excluded.',
    'playlist.empty': 'With no playlists, automatic playback cycles through the library. Hidden content ratings are excluded.',
    'playlist.help': 'The first matching playlist with wallpapers plays. If none match, the current wallpaper stays on screen.',
    'playlist.next': 'Next wallpaper',
    'playlist.library': 'Whole library',
    'playlist.off': 'Automatic playback is off',
    'playlist.waiting': 'No matching playlist right now',
    'playlist.scan': 'Scanning library…',
    'playlist.scanFailed': 'Could not scan the library. Vivid will try again.',
    'playlist.enable': 'Enable {name}',
    'playlist.moveUp': 'Move {name} up',
    'playlist.moveDown': 'Move {name} down',
    'playlist.delete': 'Delete',
    'playlist.confirmDelete': 'Delete “{name}”?',
    'playlist.deleteLast': 'This will also stop automatic playback.',
    'playlist.save': 'Save',
    'playlist.tooLarge': 'These changes exceed the settings size limit. Remove some tags or playlists and try again.',
    'playlist.conflict': 'Another window changed these playlists. Refresh before editing them again.',
  },
  'zh-CN': {
    'playlist.queue': '播放列表',
    'playlist.new': '新建',
    'playlist.configure': '配置',
    'playlist.switch': '切换播放列表',
    'playlist.manage': '管理播放列表…',
    'playlist.addItem': '添加到播放列表',
    'playlist.removeItem': '从播放列表移除',
    'playlist.removeTitle': '从播放列表移除“{title}”',
    'playlist.addFavorite': '添加到收藏',
    'playlist.removeFavorite': '取消收藏',
    'playlist.more': '“{title}”的更多操作',
    'playlist.clear': '清空播放列表',
    'playlist.clearConfirm': '清空“{name}”？壁纸会保留在壁纸库中。',
    'playlist.clearSmart': '清空“{name}”并关闭自动添加？收藏和标签会保留。',
    'playlist.play': '播放',
    'playlist.matched': '已匹配“{name}”',
    'playlist.prefer': '优先播放',
    'playlist.priority': '将此列表移到首位，符合条件时优先播放',
    'playlist.pause': '暂停',
    'playlist.startAuto': '开始自动轮播',
    'playlist.stopAuto': '暂停自动轮播',
    'playlist.expand': '展开播放列表',
    'playlist.collapse': '收起播放列表',
    'playlist.hint': '点击壁纸上的 ＋ 或右键添加',
    'playlist.autofill': '自动添加符合条件的壁纸',
    'playlist.fillHint': '不选条件时会加入全部可见分级的壁纸。手动添加的排在前面。',
    'playlist.restore': '恢复已移除的匹配壁纸（{count}）',
    'playlist.mode': '播放顺序',
    'playlist.interval': '切换间隔（分钟）',
    'playlist.shared': '播放顺序和切换间隔适用于所有列表。',
    'playlist.manual': '手动添加',
    'playlist.system': '系统{appearance}',
    'playlist.title': '智能播放列表',
    'playlist.favorites': '收藏',
    'playlist.favorite': '收藏“{title}”',
    'playlist.unfavorite': '取消收藏“{title}”',
    'playlist.noFavorites': '点击壁纸卡片上的爱心，即可收藏壁纸。',
    'playlist.editTags': '编辑标签',
    'playlist.original': '作者标签 · {tags}',
    'playlist.personalHint': '自定义标签保存在 Vivid 中，壁纸原文件会保持不变。',
    'playlist.tagHint': '输入标签后按回车添加',
    'playlist.addTag': '添加标签',
    'playlist.removeTag': '移除“{tag}”',
    'playlist.onlyFavorites': '仅限收藏',
    'playlist.tagMode': '标签匹配方式',
    'playlist.matchAny': '匹配任一标签',
    'playlist.matchAll': '匹配全部标签',
    'playlist.add': '新建列表',
    'playlist.edit': '编辑播放列表',
    'playlist.name': '列表名称',
    'playlist.nameHint': '夜间风景',
    'playlist.display': '显示器',
    'playlist.allDisplays': '所有显示器',
    'playlist.appearance': '系统外观',
    'playlist.any': '深浅色均可',
    'playlist.light': '浅色',
    'playlist.dark': '深色',
    'playlist.schedule': '限定播放时段',
    'playlist.from': '开始时间',
    'playlist.until': '结束时间',
    'playlist.overnight': '次日结束',
    'playlist.localTime': '本地时间',
    'playlist.invalidTime': '开始和结束时间不能相同。',
    'playlist.allDay': '全天',
    'playlist.matches': '匹配 {count} 张壁纸',
    'playlist.ratingHint': '已隐藏的内容分级不会参与轮播。',
    'playlist.empty': '未创建列表时，自动更换会轮播整个壁纸库，跳过已隐藏的内容分级。',
    'playlist.help': '从上到下播放第一个符合条件且有壁纸的列表。没有匹配项时，保留当前壁纸。',
    'playlist.next': '下一张',
    'playlist.library': '整个壁纸库',
    'playlist.off': '自动更换已关闭',
    'playlist.waiting': '当前没有匹配的列表',
    'playlist.scan': '正在扫描壁纸库…',
    'playlist.scanFailed': '无法扫描壁纸库，稍后会自动重试。',
    'playlist.enable': '启用“{name}”',
    'playlist.moveUp': '上移“{name}”',
    'playlist.moveDown': '下移“{name}”',
    'playlist.delete': '删除',
    'playlist.confirmDelete': '确定删除“{name}”吗？',
    'playlist.deleteLast': '自动轮播也会关闭。',
    'playlist.save': '保存',
    'playlist.tooLarge': '设置容量不足，请减少标签或播放列表后重试。',
    'playlist.conflict': '其他窗口已修改播放列表，请刷新后再编辑。',
  },
};

function tagPicker(root, t, onChange) {
  const selected = node('div', 'tag-chips tag-selected');
  const choices = node('div', 'tag-chips tag-options');
  const row = node('div', 'tag-input');
  const input = node('input');
  input.type = 'text';
  input.maxLength = 100;
  const add = iconButton('M12 5v14M5 12h14', '');
  row.append(input, add);
  root.append(selected, row, choices);
  let values = [];
  let options = [];
  let personal = false;
  const labels = new Map();

  function label(tag) {
    const translated = personal ? tag : workshopTag(tag, t);
    return translated !== tag && labels.get(translated) > 1 ? translated + ' (' + tag + ')' : translated;
  }

  function chip(tag, checked) {
    const button = node('button', 'secondary-button', label(tag));
    button.type = 'button';
    button.setAttribute('aria-pressed', String(checked));
    if (checked) {
      const remove = node('span', '', '×');
      remove.setAttribute('aria-hidden', 'true');
      button.append(remove);
      labelButton(button, t('playlist.removeTag', {tag: label(tag)}));
    } else {
      button.title = tag;
    }
    button.addEventListener('click', () => {
      values = checked ? values.filter(value => value !== tag) : [...values, tag];
      input.value = '';
      render();
      input.focus({preventScroll: true});
      onChange();
    });
    return button;
  }

  function suggest() {
    const query = input.value.trim().toLowerCase();
    add.disabled = !query;
    const used = new Set(values.map(tag => tag.toLowerCase()));
    const available = options.filter(tag => !used.has(tag.toLowerCase()) &&
      (!query || tag.toLowerCase().includes(query) || label(tag).toLowerCase().includes(query)));
    choices.replaceChildren(...available.map(tag => chip(tag, false)));
  }

  function render() {
    selected.replaceChildren(...values.map(tag => chip(tag, true)));
    suggest();
  }

  function commit() {
    if (!input.value.trim())
      return;
    const typed = input.value.split(/[,，;；]/).map(text => text.trim()).map(text =>
      options.find(tag => tag.toLowerCase() === text.toLowerCase()) ??
      options.find(tag => label(tag).toLowerCase() === text.toLowerCase()) ?? text);
    values = uniqueTags([...values, ...typed]);
    input.value = '';
    render();
    onChange();
  }

  input.addEventListener('input', suggest);
  input.addEventListener('keydown', event => {
    if (!event.isComposing && event.key === 'Enter') {
      event.preventDefault();
      commit();
    }
  });
  add.addEventListener('click', () => {
    commit();
    input.focus();
  });
  return {
    get values() { return values; },
    commit,
    reset(initial, available, personalTags = false) {
      personal = personalTags;
      values = uniqueTags(initial);
      options = uniqueTags(available);
      labels.clear();
      for (const tag of uniqueTags([...options, ...values])) {
        const name = workshopTag(tag, t);
        labels.set(name, (labels.get(name) ?? 0) + 1);
      }
      options.sort((a, b) => label(a).localeCompare(label(b)));
      input.value = '';
      input.placeholder = t('playlist.tagHint');
      input.setAttribute('aria-label', t('filter.tags'));
      labelButton(add, t('playlist.addTag'));
      render();
    },
    focus() { input.focus(); },
  };
}

export function editedPlaylists(previous, index, rule) {
  // A newly scheduled playlist below an all-day list would never get a
  // turn. Insert it before the first unrestricted list, but respect any
  // priority the user has already assigned to existing scheduled lists.
  const scoped = item => item.start || item['display-key'] || (item.appearance && item.appearance !== 'any');
  const updated = [...previous];
  const destination = index < 0 ? updated.length : index;
  const fallback = updated.findIndex(item => !scoped(item));
  if (scoped(rule) && (index < 0 || !scoped(previous[index])) && fallback >= 0 && fallback < destination) {
    if (index >= 0)
      updated.splice(index, 1);
    updated.splice(fallback, 0, rule);
    return {updated, selected: fallback};
  }
  updated[destination] = rule;
  return {updated, selected: destination};
}

export function createSmartPlaylists({
  t, config, projects, ratings, displays, target, currentPath, preview, requestJson,
  setStatus, setLocalizedStatus, metadataChanged, rulesChanged, next, openSettings, cards, select, settings, report,
}) {
  const tr = (key, args) => t(`playlist.${key}`, args);
  const section = document.getElementById('smartPlaylists');
  const filters = document.getElementById('playlistFilters');
  const restore = document.getElementById('playlistRestore');
  const add = document.getElementById('playlistAdd');
  const list = document.getElementById('playlistRules');
  const status = document.getElementById('playlistStatus');
  const help = document.getElementById('playlistHelp');
  const skip = document.querySelectorAll('.playlist-next');
  const editor = document.getElementById('playlistDialog');
  const remove = document.getElementById('playlistDelete');
  const form = editor.querySelector('form');
  const fields = form.elements;
  const timeHint = document.getElementById('playlistTimeHint');
  const tagDialog = document.getElementById('tagsDialog');
  const tags = tagPicker(editor.querySelector('.tag-picker'), t, renderPreview);
  const custom = tagPicker(tagDialog.querySelector('.tag-picker'), t, () => {});
  const rules = () => config()['smart-playlists'] ?? [];
  const pending = new Set();
  let editIndex = -1;
  let editing;
  let editingRules;
  let writes = Promise.resolve();
  let skipping = false;
  let playback = {};
  let excluded = [];
  let groups = [];
  const matches = index => groups[index] ??= matchingProjects(projects(), rules()[index] ?? {}, ratings());
  const toggleFavorite = project => saveMetadata(project, {favorite: !project.favorite});
  const bar = createPlaylistLibrary({
    t, tr, config, rules, save: saveRules, edit: editRule, matches, cards, currentPath,
    preview, select, editTags, toggleFavorite, settings, report, refreshStatus: updateStatus,
    manage(index) {
      openSettings();
      section.scrollIntoView({block: 'start'});
      const item = list.children[index];
      (item?.querySelector('.playlist-edit') ?? add).focus({preventScroll: true});
      (item ?? add).scrollIntoView({block: 'nearest'});
    },
  });

  function errorMessage(error) {
    if (error.status === 413)
      return tr('tooLarge');
    if (error.status === 409)
      return tr('conflict');
    return error.message;
  }

  async function saveMetadata(project, patch) {
    const configId = project.configId;
    if (pending.has(configId))
      return;
    pending.add(configId);
    setLocalizedStatus('status.saving', 'working');
    try {
      const {metadata} = await requestJson('/api/wallpaper/metadata', {
        method: 'POST', body: JSON.stringify({configId, ...patch}),
      });
      const entries = config()['wallpaper-metadata'] ??= {};
      if (Object.keys(metadata).length)
        entries[configId] = metadata;
      else
        delete entries[configId];
      if (patch.tags)
        tagDialog.close();
      metadataChanged(configId);
      setLocalizedStatus('status.saved', 'ok');
    } catch (error) {
      setStatus(errorMessage(error), 'error');
    } finally {
      pending.delete(configId);
    }
  }

  function editTags(project) {
    editing = project;
    document.getElementById('tagsProject').textContent = project.title;
    const original = document.getElementById('tagsOriginal');
    original.hidden = !project.authorTags.length;
    original.textContent = tr('original', {tags: project.authorTags.join(', ')});
    custom.reset(project.customTags, projects().flatMap(item => item.customTags), true);
    tagDialog.showModal();
    custom.focus();
  }

  function readRule() {
    return {
      name: fields.title.value.trim(),
      items: editingRules[editIndex]?.items ?? [],
      excluded,
      'auto-fill': fields.autofill.checked,
      enabled: editingRules[editIndex]?.enabled !== false,
      'display-key': fields.display.value,
      'favorites-only': fields.favorites.checked,
      'match-all-tags': fields.match.value === 'all',
      tags: tags.values,
      appearance: fields.appearance.value,
      start: fields.scheduled.checked ? fields.start.value : '',
      end: fields.scheduled.checked ? fields.end.value : '',
    };
  }

  function renderPreview() {
    filters.hidden = !fields.autofill.checked;
    restore.hidden = !excluded.length;
    restore.textContent = tr('restore', {count: excluded.length});
    const rule = readRule();
    const matches = matchingProjects(projects(), rule, ratings());
    const count = matches.length;
    document.getElementById('playlistMatches').textContent = tr('matches', {count, plural: count === 1 ? '' : 's'});
    const thumbs = document.getElementById('playlistThumbnails');
    thumbs.replaceChildren(...matches.slice(0, 4).map(project => {
      const thumb = node('span', '', project.title.slice(0, 1));
      thumb.title = project.title;
      if (project.previewPath) {
        const image = node('img');
        image.src = preview(project);
        image.alt = project.title;
        thumb.replaceChildren(image);
      }
      return thumb;
    }));
  }

  function updateRange() {
    const {scheduled, start, end} = fields;
    start.disabled = end.disabled = !scheduled.checked;
    const invalid = scheduled.checked && start.value && start.value === end.value;
    end.setCustomValidity(invalid ? tr('invalidTime') : '');
    timeHint.textContent = tr(!scheduled.checked ? 'allDay' : invalid ? 'invalidTime'
      : start.value > end.value ? 'overnight' : 'localTime');
    timeHint.classList.toggle('is-error', Boolean(invalid));
  }

  function editRule(index, smart = true) {
    editingRules = rules();
    editIndex = index;
    const rule = editingRules[index] ?? {};
    document.getElementById('playlistDialogTitle').textContent = tr(index < 0 ? 'add' : 'edit');
    remove.hidden = index < 0;
    const nextName = tr('queue') + (editingRules.length ? ' ' + (editingRules.length + 1) : '');
    fields.title.value = rule.name ?? nextName;
    excluded = rule.excluded ?? [];
    fields.autofill.checked = index < 0 ? smart : rule['auto-fill'] !== false;
    setSelectValue(fields.mode, String(config()['change-wallpaper-mode']));
    fields.interval.value = config()['change-wallpaper-interval'];
    fields.title.setCustomValidity('');
    fields.favorites.checked = Boolean(rule['favorites-only']);
    setSelectValue(fields.match, rule['match-all-tags'] ? 'all' : 'any');
    setSelectValue(fields.appearance, rule.appearance ?? 'any');
    fields.scheduled.checked = Boolean(rule.start);
    fields.start.value = rule.start || '08:00';
    fields.end.value = rule.end || '18:00';
    updateRange();
    const display = rule['display-key'] || '';
    const options = displays();
    if (display && !options.some(([key]) => key === display))
      options.push([display, t('option.unavailable', {value: display})]);
    fields.display.replaceChildren(new Option(tr('allDisplays'), ''),
      ...options.map(([key, label]) => new Option(`${key} · ${label}`, key)));
    setSelectValue(fields.display, display);
    tags.reset(rule.tags ?? [], projects().flatMap(item => item.tags.length ? item.tags : ['Unspecified']));
    renderPreview();
    editor.showModal();
    editor.scrollTop = 0;
    if (index < 0)
      fields.title.select();
  }

  function saveRules(update, previous, settings = {}, selected) {
    // A user can add several cards before the first response. Apply each
    // change to the last acknowledged list, preserving click order. Dialog
    // edits keep their original snapshot for conflict detection.
    const write = () => {
      const before = previous ?? rules();
      return storeRules(typeof update === 'function' ? update(before) : update, before, settings, selected);
    };
    writes = writes.then(write, write);
    return writes;
  }

  async function storeRules(playlists, previous, settings, selected) {
    bar.busy(true);
    form.inert = true;
    list.inert = true;
    add.disabled = true;
    setLocalizedStatus('status.saving', 'working');
    try {
      await requestJson('/api/wallpaper/playlists', {
        method: 'POST', body: JSON.stringify({playlists, previous, ...settings}),
      });
      Object.assign(config(), settings, {'smart-playlists': playlists});
      editor.close();
      render(selected);
      rulesChanged(settings);
      setLocalizedStatus('status.saved', 'ok');
      return true;
    } catch (error) {
      render();
      setStatus(errorMessage(error), 'error');
    } finally {
      form.inert = false;
      list.inert = false;
      add.disabled = false;
      bar.busy(false);
    }
  }

  function ruleRow(rule, index) {
    const item = node('li');
    const check = node('input');
    check.type = 'checkbox';
    check.checked = rule.enabled !== false;
    check.setAttribute('aria-label', tr('enable', rule));
    check.addEventListener('change', () => {
      const updated = [...rules()];
      updated[index] = {...rule, enabled: check.checked};
      saveRules(updated);
    });
    const edit = node('button', 'secondary-button playlist-edit');
    edit.type = 'button';
    edit.setAttribute('aria-haspopup', 'dialog');
    const count = matches(index).length;
    const heading = node('span', 'playlist-name');
    heading.append(node('strong', '', rule.name), node('span', '', String(count)));
    const conditions = [rule.start ? `${rule.start} – ${rule.end}` : tr('allDay')];
    if (rule.appearance && rule.appearance !== 'any')
      conditions.push(tr(rule.appearance));
    if (rule['display-key'])
      conditions.push(rule['display-key']);
    if (rule['auto-fill'] === false)
      conditions.push(tr('manual'));
    else if (rule['favorites-only'])
      conditions.push(tr('onlyFavorites'));
    if (rule['auto-fill'] !== false && rule.tags?.length)
      conditions.push(rule.tags.map(tag => workshopTag(tag, t)).join(rule['match-all-tags'] ? ' + ' : ' / '));
    const summary = conditions.join(' · ');
    edit.title = `${tr('edit')} · ${rule.name}\n${summary}`;
    edit.append(heading, node('span', 'setting-note', summary));
    edit.addEventListener('click', () => editRule(index));
    item.append(check, edit);
    for (const delta of [-1, 1]) {
      const button = iconButton(delta < 0 ? 'm6 15 6-6 6 6' : 'm6 9 6 6 6-6',
        tr(delta < 0 ? 'moveUp' : 'moveDown', rule));
      const destination = index + delta;
      button.disabled = destination < 0 || destination >= rules().length;
      button.addEventListener('click', async () => {
        const updated = [...rules()];
        updated.splice(index, 1);
        updated.splice(destination, 0, rule);
        await saveRules(updated, rules(), {}, destination);
        list.children[destination]?.querySelector('.playlist-edit').focus();
      });
      item.append(button);
    }
    return item;
  }

  function updateStatus(value = playback) {
    playback = value ?? {};
    const enabled = config()['change-wallpaper'];
    const key = target();
    const active = enabled && playback.active?.[key];
    const name = rules()[active?.index]?.name;
    const text = !enabled ? tr('off') : !key ? t('display.empty') : playback.failed ? tr('scanFailed')
      : active ? (name ? tr('matched', {name}) : tr('library')) : playback.scanning ? tr('scan') : tr('waiting');
    const appearance = tr(playback.appearance === 'dark' ? 'dark' : 'light');
    const message = [tr('system', {appearance}), enabled && key, text].filter(Boolean).join(' · ');
    if (status.textContent !== message)
      status.textContent = message;
    bar.updateStatus(active, text, key);
    for (const [index, item] of [...list.children].entries()) {
      if (active?.index === index)
        item.setAttribute('aria-current', 'true');
      else
        item.removeAttribute('aria-current');
    }
    for (const button of skip) {
      button.hidden = !enabled && section.contains(button);
      button.disabled = skipping || !active || !active.count ||
        (active.count === 1 && matches(active.index)[0]?.path === currentPath());
    }
  }

  function render(index) {
    groups = [];
    bar.render(index);
    list.replaceChildren(...rules().map(ruleRow));
    help.textContent = tr(rules().length ? 'help' : 'empty');
    updateStatus();
  }

  for (const dialog of [tagDialog, editor]) {
    for (const button of dialog.querySelectorAll('.report-header button, .report-actions .secondary-button'))
      button.addEventListener('click', () => dialog.close());
    dialog.addEventListener('cancel', event => {
      if (dialog.querySelector('form').inert)
        event.preventDefault();
    });
  }
  tagDialog.querySelector('form').addEventListener('submit', async event => {
    event.preventDefault();
    custom.commit();
    const target = event.currentTarget;
    target.inert = true;
    await saveMetadata(editing, {tags: custom.values});
    target.inert = false;
  });
  fields.title.addEventListener('input', () => fields.title.setCustomValidity(''));
  fields.autofill.addEventListener('change', renderPreview);
  restore.addEventListener('click', () => {
    excluded = [];
    renderPreview();
  });
  fields.favorites.addEventListener('change', renderPreview);
  fields.match.addEventListener('change', renderPreview);
  for (const input of [fields.scheduled, fields.start, fields.end])
    input.addEventListener('input', updateRange);
  form.addEventListener('submit', event => {
    event.preventDefault();
    if (!fields.title.value.trim()) {
      fields.title.setCustomValidity(tr('name'));
      fields.title.reportValidity();
      return;
    }
    tags.commit();
    const {updated, selected} = editedPlaylists(editingRules, editIndex, readRule());
    const settings = {};
    if (Number(fields.mode.value) !== config()['change-wallpaper-mode'])
      settings['change-wallpaper-mode'] = Number(fields.mode.value);
    if (Number(fields.interval.value) !== config()['change-wallpaper-interval'])
      settings['change-wallpaper-interval'] = Number(fields.interval.value);
    saveRules(updated, editingRules, settings, selected);
  });
  remove.addEventListener('click', async () => {
    const last = editingRules.length === 1 && config()['change-wallpaper'];
    const message = tr('confirmDelete', editingRules[editIndex]) + (last ? '\n' + tr('deleteLast') : '');
    if (await confirmAction(tr('delete'), message))
      saveRules(editingRules.filter((_, i) => i !== editIndex), editingRules,
        last ? {'change-wallpaper': false} : {});
  });
  add.addEventListener('click', () => editRule(-1));
  for (const button of skip) {
    button.addEventListener('click', async () => {
      skipping = true;
      updateStatus();
      try {
        await next();
      } finally {
        skipping = false;
        updateStatus();
      }
    });
  }
  return {
    render, updateStatus, toggleFavorite,
    menu: bar.menu, toggle: bar.toggle, syncCard: bar.syncCard, dragCard: bar.dragCard,
  };
}
